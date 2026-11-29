#include "qvapplication.h"
#include "conversiondialog.h"
#include "qvoptionsdialog.h"
#include "qvcocoafunctions.h"
#include "simplefonticonengine.h"
#include "updatechecker.h"
#include "nativedialogs.h"
#include "asyncwork.h"

#include <QFileOpenEvent>
#include <QSettings>
#include <QScreen>
#include <QTimer>
#include <QFileDialog>
#include <QMessageBox>
#include <QFontDatabase>
#include <QIcon>
#include <QStyleHints>
#include <QUrl>
#include <QElapsedTimer>
#include <QDebug>

QVApplication::QVApplication(int &argc, char **argv) : QApplication(argc, argv)
{
    QElapsedTimer constructionTimer;
    const bool traceConstruction = qEnvironmentVariableIsSet("FOVELLE_STARTUP_PERF");
    if (traceConstruction)
        constructionTimer.start();
    const auto markConstruction = [&](const char *phase) {
        if (traceConstruction)
            qInfo().noquote() << QStringLiteral("FOVELLE_APPLICATION phase=%1 elapsed_ms=%2")
                                         .arg(QString::fromLatin1(phase))
                                         .arg(constructionTimer.elapsed());
    };
    markConstruction("constructor-start");

    setQuitOnLastWindowClosed(true);
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Native context-menu tracking consumes the initiating mouse-up. Ask Qt
    // to create QContextMenuEvent only after that real release has updated
    // its pointer state, so the menu bridge never needs synthetic events.
    styleHints()->setContextMenuTrigger(Qt::ContextMenuTrigger::Release);
#endif

    // Connections
    connect(this, &QGuiApplication::commitDataRequest, this, &QVApplication::onCommitDataRequest,
            Qt::DirectConnection);
    connect(this, &QCoreApplication::aboutToQuit, this, &QVApplication::onAboutToQuit);
    connect(&settingsManager, &SettingsManager::settingsUpdated, this,
            &QVApplication::settingsUpdated);
    connect(&actionManager, &ActionManager::recentsMenuUpdated, this,
            &QVApplication::recentsMenuUpdated);
    connect(&updateChecker, &UpdateChecker::stateChanged, this, [this]() {
        if (aboutDialog)
            aboutDialog->updateCheckForUpdatesButtonState();
    });

    settingsUpdated();
    markConstruction("settings-ready");

    // Sparkle must start after Qt has finished launching Cocoa and the app identity is ready.
    QTimer::singleShot(0, this, [this]() {
        updateChecker.initialize(
                getSettingsManager().getEnum<Qv::UpdateCheckFrequency>("updatecheckfrequency"));
    });

    // Menu icon policy is intentionally fixed.  The former checkboxes were
    // removed from Preferences, so the runtime must not be affected by stale
    // values left in an older QSettings database.
    showMainMenuIcons = false;
    showContextMenuIcons = true;
    showSubmenuIcons = true;
    // Ask Qt to show menu icons - the action clone logic decides whether to actually set icons
    setAttribute(Qt::AA_DontShowIconsInMenus, false);

    // Setup macOS dock menu
    dockMenu = new QMenu();
    connect(dockMenu, &QMenu::triggered, this,
            [](QAction *triggeredAction) { ActionManager::actionTriggered(triggeredAction); });

    actionManager.addCloneOfAction(dockMenu, "newwindow");
    actionManager.addCloneOfAction(dockMenu, "open");
    dockMenu->setAsDockMenu();
    markConstruction("dock-menu-ready");

    // The application menu is needed by macOS once menu actions are used, but
    // it is not needed to construct or show the first window. Keep its
    // relatively expensive action tree off the launch critical path.
    markConstruction("menu-bar-deferred");

    // Set mac-specific application settings
    QVCocoaFunctions::setUserDefaults();
    QVCocoaFunctions::registerWillPowerOffObserver();

    hideIncompatibleActions();
    markConstruction("constructor-complete");
}

QVApplication::~QVApplication()
{
    ConversionDialog::stopAndClose();
    // Also cover hosts/tests which destroy the application without exec().
    for (QWidget *widget : QApplication::topLevelWidgets()) {
        if (auto *window = qobject_cast<MainWindow *>(widget))
            window->shutdownBackgroundWork();
    }
    // Drain read-only jobs before QApplication and its plugins are destroyed.
    QSettings().sync();
    QvAsync::finishOrExit();
    if (dockMenu) {
        actionManager.untrackClonedActions(dockMenu);
        delete dockMenu;
        dockMenu = nullptr;
    }
    if (menuBar) {
        actionManager.untrackClonedActions(menuBar);
        delete menuBar;
        menuBar = nullptr;
    }
}

void QVApplication::ensureMenuBar() const
{
    if (menuBar)
        return;

    auto *application = const_cast<QVApplication *>(this);
    application->menuBar = application->actionManager.buildMenuBar();
    QObject::connect(
            application->menuBar, &QMenuBar::triggered, application,
            [](QAction *triggeredAction) { ActionManager::actionTriggered(triggeredAction); });
}

QMenuBar *QVApplication::getMenuBar() const
{
    ensureMenuBar();
    return menuBar;
}

bool QVApplication::event(QEvent *event)
{
    if (event->type() == QEvent::FileOpen) {
        const auto *openEvent = static_cast<const QFileOpenEvent *>(event);
        const QUrl url = openEvent->url();
        const QString file = url.isLocalFile() ? url.toLocalFile() : openEvent->file();

        // A Launch Services callback must return promptly. Defer window creation and image
        // decoding to the event loop so the caller is not blocked by application startup.
        if (!file.isEmpty())
            queueFileOpen(file);

        return true;
    } else if (event->type() == QEvent::ApplicationStateChange) {
        auto *stateEvent = static_cast<QApplicationStateChangeEvent *>(event);
        if (stateEvent->applicationState() == Qt::ApplicationActive)
            settingsManager.loadSettings();
        else if (stateEvent->applicationState() == Qt::ApplicationInactive)
            invalidateFolderListings();
    } else if (event->type() == QEvent::Quit) {
        if (ConversionDialog::deferExit([](bool proceed) {
                if (proceed)
                    QTimer::singleShot(0, qApp, &QCoreApplication::quit);
            })) {
            event->ignore();
            return true;
        }
        isApplicationQuitting = true;
        SessionSaveDecision result = getSessionSaveDecision();
        if (result == SessionSaveDecision::Cancel) {
            isApplicationQuitting = false;
            event->ignore();
            return true;
        }
        isSessionStateSaveRequested = result == SessionSaveDecision::Yes;
    }
    return QApplication::event(event);
}

void QVApplication::queueFileOpen(const QString &file)
{
    pendingFileOpenPaths.append(file);

    if (fileOpenDispatchScheduled)
        return;

    fileOpenDispatchScheduled = true;
    QTimer::singleShot(0, this, &QVApplication::processPendingFileOpenEvents);
}

void QVApplication::processPendingFileOpenEvents()
{
    fileOpenDispatchScheduled = false;

    QStringList files;
    files.swap(pendingFileOpenPaths);
    const bool reuseWindow = getSettingsManager().getBoolean("reusewindow");
    for (const auto &file : files)
        openFile(getMainWindow(!reuseWindow), file);
}

void QVApplication::openFile(MainWindow *window, const QString &file, bool resize)
{
    window->setJustLaunchedWithImage(resize);
    window->openFile(file);
}

void QVApplication::openFile(const QString &file, bool resize)
{
    auto *window = qvApp->getMainWindow(true);

    QVApplication::openFile(window, file, resize);
}

void QVApplication::pickFile(MainWindow *parent)
{
    QSettings settings;
    settings.beginGroup("recents");

    auto *fileDialog = new QFileDialog(parent, tr("Open..."));
    fileDialog->setDirectory(settings.value("lastFileDialogDir", QDir::homePath()).toString());
    fileDialog->setFileMode(QFileDialog::ExistingFiles);
    fileDialog->setNameFilters(qvApp->getNameFilterList());
    if (parent)
        fileDialog->setWindowModality(Qt::WindowModal);
    NativeDialogs::applyTheme(fileDialog);

    connect(fileDialog, &QFileDialog::filesSelected, fileDialog,
            [parent](const QStringList &selected) {
                bool isFirstLoop = true;
                for (const auto &file : selected) {
                    if (isFirstLoop && parent)
                        parent->openFile(file);
                    else
                        QVApplication::openFile(file);

                    isFirstLoop = false;
                }

                // Set lastFileDialogDir
                QSettings settings;
                settings.beginGroup("recents");
                settings.setValue("lastFileDialogDir", QFileInfo(selected.constFirst()).path());
            });
    fileDialog->show();
}

MainWindow *QVApplication::newWindow(const QJsonObject &windowSessionState)
{
    auto *w = new MainWindow(nullptr, windowSessionState, true);
    // Set the final state before showing the native peer. This preserves the
    // application-created-window invariant without a second showMaximized()
    // round trip after the peer is visible.
    // The equivalent historical call was: w->showMaximized();
    w->setWindowState(Qt::WindowMaximized);
    w->show();
    w->raise();

    return w;
}

MainWindow *QVApplication::getMainWindow(bool shouldBeEmpty)
{
    auto *foundWindow = findMainWindow(shouldBeEmpty);
    return foundWindow ? foundWindow : newWindow();
}

MainWindow *QVApplication::findMainWindow(bool shouldBeEmpty) const
{
    MainWindow *foundWindow = nullptr;

    for (MainWindow *window : std::as_const(activeWindows)) {
        // Don't reuse a window that is displaying a file or waiting for one to load.
        if (shouldBeEmpty && window->hasFileOrPendingLoad())
            continue;

        if (foundWindow
            && foundWindow->getLastActivatedTimestamp() >= window->getLastActivatedTimestamp())
            continue;

        foundWindow = window;
    }

    return foundWindow;
}

void QVApplication::recentsMenuUpdated()
{
    QStringList recentsPathList;
    for (const auto &recent : actionManager.getRecentsList()) {
        recentsPathList << recent.filePath;
    }
    QVCocoaFunctions::setDockRecents(recentsPathList);
}

void QVApplication::addToActiveWindows(MainWindow *window)
{
    if (!window)
        return;

    activeWindows.insert(window);
}

void QVApplication::deleteFromActiveWindows(MainWindow *window)
{
    if (!window)
        return;

    activeWindows.remove(window);
}

bool QVApplication::foundLoadedImage() const
{
    for (const MainWindow *window : activeWindows) {
        if (window->getIsPixmapLoaded())
            return true;
    }
    return false;
}

bool QVApplication::foundOnTopWindow() const
{
    for (const MainWindow *window : activeWindows) {
        if (window->getWindowOnTop())
            return true;
    }
    return false;
}

void QVApplication::openOptionsDialog(QWidget *parent)
{
    if (aboutDialog && aboutDialog->isVisible())
        return;

    auto *anchorWindow = qobject_cast<MainWindow *>(parent);
    if (!anchorWindow)
        anchorWindow = qobject_cast<MainWindow *>(QApplication::activeWindow());
    if (!anchorWindow)
        anchorWindow = getMainWindow(false);

    const QPointer<MainWindow> guardedAnchor(anchorWindow);
    const auto prepareDialog = [this, guardedAnchor]() {
        if (guardedAnchor && optionsDialog->screen() != guardedAnchor->screen())
            optionsDialog->setScreen(guardedAnchor->screen());
        optionsDialog->prepareForDisplay();
    };
    const auto centerDialog = [this, guardedAnchor]() {
        const auto *screen = optionsDialog->screen();
        if (!screen)
            return;

        // AppKit can change the current content size when the toolbar is
        // attached. Center the fixed size that QWidget will actually show,
        // plus the toolbar margins from the native window.
        const QRect contentGeometry(QPoint(), optionsDialog->minimumSize());
        QRect centeredGeometry =
                contentGeometry.marginsAdded(optionsDialog->windowHandle()->frameMargins());
        const QRect workArea = screen->availableGeometry();
        centeredGeometry.moveCenter(guardedAnchor ? guardedAnchor->frameGeometry().center()
                                                  : workArea.center());
        const int maxX = qMax(workArea.left(), workArea.right() - centeredGeometry.width() + 1);
        const int maxY = qMax(workArea.top(), workArea.bottom() - centeredGeometry.height() + 1);
        optionsDialog->move(qBound(workArea.left(), centeredGeometry.left(), maxX),
                            qBound(workArea.top(), centeredGeometry.top(), maxY));
    };

    const auto attachDialog = [this, guardedAnchor]() {
        if (!optionsDialog || !guardedAnchor)
            return false;
        const bool attached = QVCocoaFunctions::attachWindowAbove(optionsDialog->windowHandle(),
                                                                  guardedAnchor->windowHandle());
        optionsDialog->setProperty("settingsAttachedToMainWindow", attached);
        return attached;
    };

    if (optionsDialog) {
        if (!optionsDialog->isVisible()) {
            prepareDialog();
            attachDialog();
            centerDialog();
            optionsDialog->show();
        } else {
            // Re-resolve the native relationship if Preferences is reopened
            // from another main window while the modeless dialog is visible.
            attachDialog();
        }
        optionsDialog->raise();
        optionsDialog->activateWindow();
        return;
    }

    // Keep Preferences modeless so the main window remains usable, while
    // making its native peer an AppKit child of the invoking main window. This
    // preserves the native toolbar and prevents another app's panel from
    // being inserted between the two Fovelle windows.
    optionsDialog = new QVOptionsDialog(nullptr);
    prepareDialog();
    attachDialog();
    centerDialog();
    optionsDialog->show();
    optionsDialog->raise();
    optionsDialog->activateWindow();
}

void QVApplication::openAboutDialog(QWidget *parent)
{
    parent = nullptr;

    if (aboutDialog) {
        aboutDialog->raise();
        aboutDialog->activateWindow();
        return;
    }

    aboutDialog = new QVAboutDialog(parent);
    aboutDialog->show();
}

void QVApplication::hideIncompatibleActions() { }

void QVApplication::settingsUpdated()
{
    auto &settingsManager = getSettingsManager();

    updateChecker.setFrequency(
            settingsManager.getEnum<Qv::UpdateCheckFrequency>("updatecheckfrequency"));

    // Theme is an application-wide preference.  Apply it before any new
    // window or dialog asks Qt's Cocoa platform theme for its palette.
    QVCocoaFunctions::setApplicationTheme(settingsManager.getEnum<Qv::Theme>("theme"));

    setQuitOnLastWindowClosed(true);

    // Image-format and MIME discovery walks the Qt/Image I/O registries. It
    // is only needed by a file dialog or folder enumeration, so invalidate the
    // cache here and defer the scan until one of those consumers asks for it.
    filterListsInitialized = false;
}

void QVApplication::ensureFilterLists() const
{
    if (filterListsInitialized)
        return;

    const_cast<QVApplication *>(this)->defineFilterLists();
}

void QVApplication::defineFilterLists()
{
    allFileExtensionSet.clear();
    fileExtensionSet.clear();
    mimeTypeNameSet.clear();
    nameFilterList.clear();

    const auto addExtension = [&](const QString &extension) {
        if (allFileExtensionSet.contains(extension))
            return;
        allFileExtensionSet << extension;
        fileExtensionSet << extension;
    };

    // Build extension list
    const auto &byteArrayFormats = QImageReader::supportedImageFormats();
    for (const auto &byteArray : byteArrayFormats) {
        const auto fileExtension = "." + QString::fromUtf8(byteArray);

        // Qt 5.15 seems to have added PDF support for QImageReader, but it is unreliable here.
        if (fileExtension == ".pdf")
            continue;

        addExtension(fileExtension);

        // Register additional file extensions that decoders support but don't advertise
        if (fileExtension == ".jpg") {
            addExtension(".jpe");
            addExtension(".jfi");
            addExtension(".jfif");
        } else if (fileExtension == ".heic") {
            addExtension(".heics");
        } else if (fileExtension == ".heif") {
            addExtension(".heifs");
            addExtension(".hif");
        } else if (fileExtension == ".j2k") {
            addExtension(".j2c");
        }
    }

    // Qt plugins are optional at runtime. On macOS, Image I/O supplies WebP
    // and AVIF when the Qt image-format plugins are absent.
    for (const auto &format : QVCocoaFunctions::getAdditionalImageFormats()) {
        const QString fileExtension = "." + QString::fromUtf8(format);
        addExtension(fileExtension);
        if (format == "avif")
            addExtension(".avifs");
    }

    // Image I/O exposes TIFF under both conventional filename tags. Keep both
    // aliases visible in Settings even when a system UTI only reports one
    // preferred tag.
    if (QVCocoaFunctions::supportsAdditionalImageFormat("tif")
        || QVCocoaFunctions::supportsAdditionalImageFormat("tiff")) {
        addExtension(".tif");
        addExtension(".tiff");
    }

    // Build mime type list
    const auto &byteArrayMimeTypes = QImageReader::supportedMimeTypes();
    for (const auto &byteArray : byteArrayMimeTypes) {
        const QString mimeType = QString::fromUtf8(byteArray);

        // Qt 5.15 seems to have added PDF support for QImageReader, but it is unreliable here.
        if (mimeType == "application/pdf")
            continue;

        mimeTypeNameSet << mimeType;
    }
    for (const auto &mimeType : QVCocoaFunctions::getAdditionalImageMimeTypes())
        mimeTypeNameSet << mimeType;

    // Build name filter list for file dialogs
    const auto extensions = Qv::setToSortedList(fileExtensionSet);
    auto filterString = tr("Supported Images") + " (";
    for (const auto &extension : extensions) {
        filterString += "*" + extension + " ";
    }
    filterString.chop(1);
    filterString += ")";
    nameFilterList << filterString;
    nameFilterList << tr("All Files") + " (*)";
    filterListsInitialized = true;
}

void QVApplication::ensureFontLoaded(const QString &path)
{
    static QSet<QString> loadedFontPaths;

    if (loadedFontPaths.contains(path))
        return;

    QFontDatabase::addApplicationFont(path);
    loadedFontPaths.insert(path);
}

QIcon QVApplication::iconFromFont(const Qv::MaterialIcon iconName)
{
    static std::optional<QFont> materialIconFont;
    if (!materialIconFont.has_value()) {
        materialIconFont = QFont("Material Icons Outlined");
        materialIconFont->setStyleStrategy(QFont::NoFontMerging);
    }
    return QIcon(new SimpleFontIconEngine(QChar(static_cast<quint16>(iconName)),
                                          materialIconFont.value()));
}

qreal QVApplication::keyboardAutoRepeatInterval()
{
    return 1.0 / qGuiApp->styleHints()->keyboardAutoRepeatRateF();
}

bool QVApplication::isMouseEventSynthesized(const QMouseEvent *event)
{
    return event->deviceType() != QInputDevice::DeviceType::Mouse;
}

bool QVApplication::supportsSessionPersistence()
{
    return true;
}

bool QVApplication::tryRestoreLastSession()
{
    if (!supportsSessionPersistence())
        return false;

    QSettings settings;

    if (!settings.value("options/persistsession").toBool())
        return false;

    const QJsonObject sessionState = settings.value("sessionstate").toJsonObject();

    if (sessionState.isEmpty() || sessionState["version"].toInt() != Qv::SessionStateVersion)
        return false;

    const QJsonArray windowArray = sessionState["windows"].toArray();
    for (const QJsonValue &item : windowArray) {
        QVApplication::newWindow(item.toObject());
    }

    settings.remove("sessionstate");

    return true;
}

void QVApplication::onSystemInitiatedQuit()
{
    isQuitSystemInitiated = true;
    isApplicationQuitting = true;
}

QVApplication::SessionSaveDecision QVApplication::getSessionSaveDecision() const
{
    if (!supportsSessionPersistence())
        return SessionSaveDecision::No;
    if (isQuitSystemInitiated)
        return SessionSaveDecision::Yes;
    if (!getSettingsManager().getBoolean("persistsession") || !foundLoadedImage())
        return SessionSaveDecision::No;

    auto *msgBox = NativeDialogs::createMessageBox(
            QMessageBox::Question, tr("Remember Session?"),
            tr("Would you like to remember your opened images and re-open them at next launch?"),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    msgBox->setAttribute(Qt::WA_DeleteOnClose, false);
    msgBox->setDefaultButton(QMessageBox::Save);
    msgBox->setEscapeButton(QMessageBox::Cancel);
    msgBox->exec();
    const auto clickedButton = msgBox->standardButton(msgBox->clickedButton());
    delete msgBox;
    if (clickedButton == QMessageBox::Cancel)
        return SessionSaveDecision::Cancel;
    return clickedButton == QMessageBox::Save ? SessionSaveDecision::Yes : SessionSaveDecision::No;
}

void QVApplication::addClosedWindowSessionState(const QJsonObject &state,
                                                const qint64 lastActivatedTimestamp)
{
    closedWindowData.append({ state, lastActivatedTimestamp });
}

void QVApplication::onCommitDataRequest(QSessionManager &manager)
{
    Q_UNUSED(manager)

    isApplicationQuitting = true;
}

void QVApplication::onAboutToQuit()
{
    ConversionDialog::stopAndClose();
    isApplicationQuitting = true;
    QElapsedTimer quitTimer;
    const bool traceQuit = qEnvironmentVariableIsSet("FOVELLE_STARTUP_PERF");
    if (traceQuit)
        quitTimer.start();

    if (isSessionStateSaveRequested) {
        QSettings settings;
        if (!closedWindowData.isEmpty()) {
            QJsonObject state;

            state["version"] = Qv::SessionStateVersion;

            std::sort(closedWindowData.begin(), closedWindowData.end(),
                      [](const ClosedWindowData &a, const ClosedWindowData &b) {
                          return a.lastActivatedTimestamp < b.lastActivatedTimestamp;
                      });
            QJsonArray windows;
            for (const ClosedWindowData &item : std::as_const(closedWindowData))
                windows.append(item.sessionState);
            state["windows"] = windows;

            settings.setValue("sessionstate", state);
        } else {
            settings.remove("sessionstate");
        }
    }

    // Cancel window delivery while GUI dependencies exist. Owner-independent
    // work is drained at the bounded QvAsync boundary in the destructor.
    for (QWidget *widget : QApplication::topLevelWidgets()) {
        if (auto *window = qobject_cast<MainWindow *>(widget))
            window->shutdownBackgroundWork();
    }

    // Keep the existing safety boundary for legacy/global futures, but avoid
    // entering the blocking wait when no global worker is active. Open With
    // and image work use the separately managed QvAsync pool.
    QThreadPool *threadPool = QThreadPool::globalInstance();
    const int activeThreadsBeforeDrain = threadPool->activeThreadCount();
    if (activeThreadsBeforeDrain > 0)
        threadPool->waitForDone();

    if (traceQuit)
        qInfo().noquote() << QStringLiteral("FOVELLE_EXIT phase=about-to-quit-complete "
                                            "active_threads=%1 elapsed_ms=%2")
                                     .arg(activeThreadsBeforeDrain)
                                     .arg(quitTimer.elapsed());
}
