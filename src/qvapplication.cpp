#include "qvapplication.h"
#include "conversiondialog.h"
#include "qvoptionsdialog.h"
#include "cocoawindow.h"
#include "cocoatrackpad.h"
#include "imageformats.h"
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
#include <QImageWriter>
#include <QSaveFile>
#include <QStyleHints>
#include <QUrl>
#include <QElapsedTimer>
#include <QDebug>
#include <QWindow>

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
    CocoaTrackpad::install(*this);
    QVCocoaFunctions::registerWillPowerOffObserver(*this, [this] { onSystemInitiatedQuit(); });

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
            emit applicationBecameInactive();
    } else if (event->type() == QEvent::Quit) {
        if (pendingFrameExports > 0) {
            quitAfterFrameExports = true;
            event->ignore();
            return true;
        }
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

void QVApplication::saveAnimationFrame(const QImage &frame, const QString &fileName, QWidget *owner)
{
    ++pendingFrameExports;
    const auto ticket = QvAsync::run(
            *this,
            [frame, fileName]() -> QString {
                const auto format = QFileInfo(fileName).suffix().toLatin1().toLower();
                if (format.isEmpty() || !QImageWriter::supportedImageFormats().contains(format))
                    return MainWindow::tr("Unsupported image format: %1")
                            .arg(QString::fromLatin1(format));

                QSaveFile output(fileName);
                if (!output.open(QIODevice::WriteOnly))
                    return output.errorString();
                QImageWriter writer(&output, format);
                writer.setQuality(100);
                if (!writer.write(frame)) {
                    output.cancelWriting();
                    return writer.errorString();
                }
                return output.commit() ? QString() : output.errorString();
            },
            [this, fileName, owner = QPointer<QWidget>(owner)](const QString &error) {
                --pendingFrameExports;
                if (error.isEmpty()) {
                    invalidateFolderListings();
                } else {
                    NativeDialogs::showMessage(QMessageBox::Critical,
                                               MainWindow::tr("Could not save %1:\n%2")
                                                       .arg(QFileInfo(fileName).fileName(), error),
                                               { }, QMessageBox::Ok,
                                               owner && owner->isVisible() ? owner.data()
                                                                           : activeWindow());
                }
                if (pendingFrameExports == 0 && std::exchange(quitAfterFrameExports, false))
                    QTimer::singleShot(0, this, &QCoreApplication::quit);
            },
            0, QvAsync::Lane::FrameExport);
    if (ticket->canceled.load())
        --pendingFrameExports;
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
    openFiles(files);
}

void QVApplication::openFiles(const QStringList &files, MainWindow *firstWindow)
{
    if (files.isEmpty())
        return;

    if (firstWindow) {
        firstWindow->openFile(files.constFirst());
    } else {
        const bool reuseWindow = qvApp->getSettingsManager().getBoolean("reusewindow");
        openFile(qvApp->getMainWindow(!reuseWindow), files.constFirst());
    }
    for (qsizetype index = 1; index < files.size(); ++index)
        openFile(files.at(index));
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
                if (selected.isEmpty())
                    return;
                openFiles(selected, parent);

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
    // Geometry restoration can leave the hidden native window at a stale
    // frame. Apply the widget's geometry before requesting maximization so
    // Cocoa can report any resulting state change before the first show.
    if (auto *handle = w->windowHandle(); handle && handle->geometry() != w->geometry())
        handle->setGeometry(w->geometry());
    w->showMaximized();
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

void QVApplication::openOptionsDialog(QWidget *parent)
{
    if (aboutDialog && aboutDialog->isVisible())
        return;

    if (optionsDialog && optionsDialog->isVisible()) {
        optionsDialog->raise();
        optionsDialog->activateWindow();
        return;
    }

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

    if (!optionsDialog)
        optionsDialog = new QVOptionsDialog;
    prepareDialog();
    centerDialog();
    optionsDialog->show();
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
    auto catalog = ImageFormats::discover();
    allFileExtensionSet = catalog.extensions;
    fileExtensionSet = std::move(catalog.extensions);
    mimeTypeNameSet = std::move(catalog.mimeTypes);
    nameFilterList.clear();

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

    if (traceQuit)
        qInfo().noquote() << QStringLiteral("FOVELLE_EXIT phase=about-to-quit-complete "
                                            "elapsed_ms=%1")
                                     .arg(quitTimer.elapsed());
}
