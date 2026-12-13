#include "actionmanager.h"
#include "asyncwork.h"
#include "iconcache.h"
#include <QPointer>
#include "conversiondialog.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"
#include "openwith.h"
#include "qvmenu.h"

#include <QSettings>
#include <QActionGroup>
#include <QFileIconProvider>
#include <QKeyEvent>
#include <QDesktopServices>
#include <QDebug>
#include <QElapsedTimer>

#include <algorithm>

ActionManager::ActionManager(QObject *parent) : QObject(parent)
{
    QElapsedTimer constructionTimer;
    const bool traceConstruction = qEnvironmentVariableIsSet("FOVELLE_STARTUP_PERF");
    if (traceConstruction)
        constructionTimer.start();
    const auto markConstruction = [&](const char *phase) {
        if (traceConstruction)
            qInfo().noquote() << QStringLiteral("FOVELLE_ACTION_MANAGER phase=%1 elapsed_ms=%2")
                                         .arg(QString::fromLatin1(phase))
                                         .arg(constructionTimer.elapsed());
    };
    markConstruction("constructor-start");

    // Connect to settings signal
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
            &ActionManager::settingsUpdated);
    settingsUpdated();
    markConstruction("settings-ready");

    initializeActionLibrary();
    connect(&qvApp->getSettingsManager(), &SettingsManager::thumbnailHoverChanged, this,
            [this](bool enabled) {
                for (auto *action : getAllClonesOfAction("thumbnailhover"))
                    action->setChecked(enabled);
            });
    connect(&qvApp->getSettingsManager(), &SettingsManager::frameThumbnailHoverChanged, this,
            [this](bool enabled) {
                for (auto *action : getAllClonesOfAction("framethumbnailhover"))
                    action->setChecked(enabled);
            });
    markConstruction("actions-ready");

    recentsSaveTimer = new QTimer(this);
    recentsSaveTimer->setSingleShot(true);
    recentsSaveTimer->setInterval(500);
    connect(recentsSaveTimer, &QTimer::timeout, this, &ActionManager::saveRecentsList);

    loadRecentsList();
    markConstruction("recents-ready");

    windowMenu = new QMenu(tr("Window"));
    QVCocoaFunctions::setWindowMenu(
            windowMenu, [manager = QPointer<SettingsManager>(&qvApp->getSettingsManager())] {
                return manager ? manager->activeLanguage() : QString();
            });
    markConstruction("constructor-complete");
}

ActionManager::~ActionManager()
{
    qDeleteAll(actionLibrary);
}

void ActionManager::settingsUpdated()
{
    isSaveRecentsEnabled = qvApp->getSettingsManager().getBoolean("saverecents");

    auto const recentsMenus = menuCloneLibrary.values("recents");
    for (const auto &recentsMenu : recentsMenus) {
        recentsMenu->menuAction()->setVisible(isSaveRecentsEnabled);
    }
    if (!isSaveRecentsEnabled)
        clearRecentsList();
}

QAction *ActionManager::addCloneOfAction(QWidget *parent, const QString &key)
{
    if (auto action = getAction(key)) {
        const bool isContextMenu = parent->property("isContextMenu").toBool();
        auto newAction = new QAction(parent);
        if (isContextMenu ? qvApp->getShowContextMenuIcons() : qvApp->getShowMainMenuIcons())
            newAction->setIcon(action->icon());
        newAction->setData(action->data());
        newAction->setText(action->text());
        if (!isContextMenu)
            newAction->setMenuRole(action->menuRole());
        newAction->setCheckable(action->isCheckable());
        newAction->setEnabled(action->isEnabled());
        newAction->setShortcuts(action->shortcuts());
        newAction->setVisible(action->isVisible());
        actionCloneLibrary.insert(key, newAction);
        parent->addAction(newAction);
        return newAction;
    }

    return nullptr;
}

QAction *ActionManager::getAction(const QString &key) const
{
    if (auto action = actionLibrary.value(key))
        return action;

    return nullptr;
}

bool ActionManager::wouldTriggerAction(const QKeyEvent *event, const QString &key) const
{
    return wouldTriggerAction(event, getAction(key)->shortcuts());
}

void ActionManager::setActionShortcuts(const QString &key,
                                       const QList<QKeySequence> &shortcuts) const
{
    const auto &actions = getAllInstancesOfAction(key);
    for (const auto &action : actions) {
        action->setShortcuts(shortcuts);
    }
}

QList<QAction *> ActionManager::getAllInstancesOfAction(const QString &key) const
{
    QList<QAction *> listOfActions = getAllClonesOfAction(key);

    if (auto mainAction = getAction(key))
        listOfActions.append(mainAction);

    return listOfActions;
}

QList<QAction *> ActionManager::getAllClonesOfAction(const QString &key) const
{
    return actionCloneLibrary.values(key);
}

QList<QAction *> ActionManager::getAllClonesOfAction(const QString &key, QWidget *parent) const
{
    QList<QAction *> listOfChildActions;
    const auto &actions = getAllClonesOfAction(key);
    for (const auto &action : actions) {
        if (hasAncestor(action, parent)) {
            listOfChildActions.append(action);
        }
    }
    return listOfChildActions;
}

QList<QMenu *> ActionManager::getAllClonesOfMenu(const QString &key) const
{
    return menuCloneLibrary.values(key);
}

QList<QMenu *> ActionManager::getAllClonesOfMenu(const QString &key, QWidget *parent) const
{
    QList<QMenu *> listOfChildMenus;
    const auto &menus = getAllClonesOfMenu(key);
    for (const auto &menu : menus) {
        if (hasAncestor(menu->menuAction(), parent)) {
            listOfChildMenus.append(menu);
        }
    }
    return listOfChildMenus;
}

void ActionManager::untrackClonedActions(const QList<QAction *> &actions)
{
    for (const auto &action : actions) {
        if (auto menu = action->menu()) {
            QString key = action->data().toString();
            if (key.length() != 0)
                menuCloneLibrary.remove(key, menu);
        } else {
            QString key = action->data().toStringList().first();
            actionCloneLibrary.remove(key, action);
        }
    }
}

void ActionManager::untrackClonedActions(const QMenu *menu)
{
    untrackClonedActions(getAllNestedActions(menu->actions()));
}

void ActionManager::untrackClonedActions(const QMenuBar *menuBar)
{
    untrackClonedActions(getAllNestedActions(menuBar->actions()));
}

void ActionManager::hideAllInstancesOfAction(const QString &key)
{
    auto actions = getAllInstancesOfAction(key);
    for (auto &action : actions) {
        action->setVisible(false);
    }
}

QMenuBar *ActionManager::buildMenuBar(QWidget *parent)
{
    // Global menubar
    auto *menuBar = new QMenuBar(parent);

    // Beginning of file menu
    auto *fileMenu = new QVMenu(tr("&File"), menuBar);

    addCloneOfAction(fileMenu, "newwindow");
    addCloneOfAction(fileMenu, "open");
    addCloneOfAction(fileMenu, "openurl");
    fileMenu->addMenu(buildRecentsMenu(fileMenu));
    addCloneOfAction(fileMenu, "reloadfile");
    auto *convert = addCloneOfAction(fileMenu, "convertformat");
    addCloneOfAction(fileMenu, "batchconvert");
    connect(fileMenu, &QMenu::aboutToShow, fileMenu, [fileMenu, convert] {
        auto *window = qobject_cast<MainWindow *>(fileMenu->window());
        if (!window)
            window = qobject_cast<MainWindow *>(QApplication::activeWindow());
        convert->setEnabled(window && window->canConvertImage());
    });
    fileMenu->addSeparator();
    fileMenu->addSeparator();
    addCloneOfAction(fileMenu, "closewindow");
    addCloneOfAction(fileMenu, "closeallwindows");
    QVCocoaFunctions::setAlternate(fileMenu, fileMenu->actions().length() - 1);
    fileMenu->addSeparator();
    fileMenu->addMenu(buildOpenWithMenu(fileMenu));
    addCloneOfAction(fileMenu, "openwithplaceholder");
    addCloneOfAction(fileMenu, "opencontainingfolder");
    addCloneOfAction(fileMenu, "showfileinfo");
    fileMenu->addSeparator();
    addCloneOfAction(fileMenu, "quit");

    menuBar->addMenu(fileMenu);
    // End of file menu

    // Beginning of edit menu
    auto *editMenu = new QVMenu(tr("&Edit"), menuBar);

    addCloneOfAction(editMenu, "undo");
    editMenu->addSeparator();
    addCloneOfAction(editMenu, "copy");
    addCloneOfAction(editMenu, "paste");
    addCloneOfAction(editMenu, "rename");
    editMenu->addSeparator();
    addCloneOfAction(editMenu, "delete");
    addCloneOfAction(editMenu, "deletepermanent");
    QVCocoaFunctions::setAlternate(editMenu, editMenu->actions().length() - 1);

    const auto removeMacOSServiceItems = [editMenu]() {
        const QStringList unwantedItems{ QStringLiteral("AutoFill"),
                                         QStringLiteral("Start Dictation"),
                                         QStringLiteral("Emoji & Symbols"),
                                         QStringLiteral("Emoji and Symbols") };
        for (QAction *action : editMenu->actions()) {
            QString text = action->text();
            text.remove('&');
            if (std::any_of(unwantedItems.cbegin(), unwantedItems.cend(),
                            [&text](const QString &item) {
                                return text.contains(item, Qt::CaseInsensitive);
                            }))
                editMenu->removeAction(action);
        }
    };
    removeMacOSServiceItems();
    connect(editMenu, &QMenu::aboutToShow, editMenu, removeMacOSServiceItems);

    menuBar->addMenu(editMenu);
    // End of edit menu

    // Beginning of view menu
    menuBar->addMenu(buildViewMenu(menuBar));
    // End of view menu

    // Beginning of go menu
    auto *goMenu = new QVMenu(tr("&Go"), menuBar);

    addCloneOfAction(goMenu, "firstfile");
    addCloneOfAction(goMenu, "previousfile");
    addCloneOfAction(goMenu, "nextfile");
    addCloneOfAction(goMenu, "lastfile");
    addCloneOfAction(goMenu, "randomfile");

    menuBar->addMenu(goMenu);
    // End of go menu

    // Beginning of tools menu
    menuBar->addMenu(buildToolsMenu(menuBar));
    // End of tools menu

    // Beginning of window menu
    menuBar->addMenu(windowMenu);
    // End of window menu

    // Beginning of help menu
    menuBar->addMenu(buildHelpMenu(menuBar));
    // End of help menu

    return menuBar;
}

QMenu *ActionManager::buildViewMenu(QWidget *parent)
{
    const bool isContextMenu = parent->property("isContextMenu").toBool();
    auto *viewMenu = new QVMenu(tr("&View"), parent);
    viewMenu->menuAction()->setData("view");
    if (isContextMenu)
        viewMenu->setProperty("isContextMenu", true);
    if (isContextMenu && qvApp->getShowContextMenuIcons())
        viewMenu->setIcon(qvApp->iconFromFont(Qv::MaterialIcon::Visibility));

    addCloneOfAction(viewMenu, "zoomin");
    addCloneOfAction(viewMenu, "zoomout");
    addCloneOfAction(viewMenu, "zoomcustom");
    addCloneOfAction(viewMenu, "togglefitand100");
    addCloneOfAction(viewMenu, "fillwindow");
    viewMenu->addSeparator();
    addCloneOfAction(viewMenu, "rotateright");
    addCloneOfAction(viewMenu, "rotateleft");
    addCloneOfAction(viewMenu, "mirror");
    addCloneOfAction(viewMenu, "flip");
    addCloneOfAction(viewMenu, "resettransformation");
    viewMenu->addSeparator();
    addCloneOfAction(viewMenu, "windowontop");
    addCloneOfAction(viewMenu, "toggletitlebar");
    addCloneOfAction(viewMenu, "fullscreen");
    viewMenu->addSeparator();
    auto *hover = addCloneOfAction(viewMenu, "thumbnailhover");
    hover->setChecked(qvApp->getSettingsManager().getBoolean("thumbnailhoverenabled"));
    addCloneOfAction(viewMenu, "focusthumbnails")->setEnabled(false);
    auto *frameHover = addCloneOfAction(viewMenu, "framethumbnailhover");
    frameHover->setChecked(qvApp->getSettingsManager().getBoolean("framethumbnailhoverenabled"));
    addCloneOfAction(viewMenu, "focusframethumbnails")->setEnabled(false);
    viewMenu->addSeparator();
    addCloneOfAction(viewMenu, "compare");
    addCloneOfAction(viewMenu, "comparezoom");
    addCloneOfAction(viewMenu, "comparepan");
    addCloneOfAction(viewMenu, "compareswap");

    menuCloneLibrary.insert(viewMenu->menuAction()->data().toString(), viewMenu);
    return viewMenu;
}

QMenu *ActionManager::buildToolsMenu(QWidget *parent)
{
    const bool isContextMenu = parent->property("isContextMenu").toBool();
    auto *toolsMenu = new QVMenu(tr("&Tools"), parent);
    toolsMenu->menuAction()->setData("tools");
    if (isContextMenu)
        toolsMenu->setProperty("isContextMenu", true);
    if (isContextMenu && qvApp->getShowContextMenuIcons())
        toolsMenu->setIcon(qvApp->iconFromFont(Qv::MaterialIcon::Build));

    addCloneOfAction(toolsMenu, "saveframeas");
    addCloneOfAction(toolsMenu, "pause");
    addCloneOfAction(toolsMenu, "nextframe");
    addCloneOfAction(toolsMenu, "previousframe");
    toolsMenu->addSeparator();
    addCloneOfAction(toolsMenu, "decreasespeed");
    addCloneOfAction(toolsMenu, "resetspeed");
    addCloneOfAction(toolsMenu, "increasespeed");
    toolsMenu->addSeparator();
    addCloneOfAction(toolsMenu, "slideshow");
    addCloneOfAction(toolsMenu, "options");

    menuCloneLibrary.insert(toolsMenu->menuAction()->data().toString(), toolsMenu);
    return toolsMenu;
}

QMenu *ActionManager::buildHelpMenu(QWidget *parent)
{
    const bool isContextMenu = parent->property("isContextMenu").toBool();
    auto *helpMenu = new QVMenu(tr("&Help"), parent);
    helpMenu->menuAction()->setData("help");
    if (isContextMenu)
        helpMenu->setProperty("isContextMenu", true);
    if (isContextMenu && qvApp->getShowContextMenuIcons())
        helpMenu->setIcon(qvApp->iconFromFont(Qv::MaterialIcon::HelpOutline));

    addCloneOfAction(helpMenu, "about");
    helpMenu->addSeparator();
    addCloneOfAction(helpMenu, "projecthomepage");
    addCloneOfAction(helpMenu, "website");
    addCloneOfAction(helpMenu, "checkupdates");

    menuCloneLibrary.insert(helpMenu->menuAction()->data().toString(), helpMenu);
    return helpMenu;
}

QMenu *ActionManager::buildRecentsMenu(QWidget *parent)
{
    const bool isContextMenu = parent->property("isContextMenu").toBool();
    auto *recentsMenu = new QVMenu(tr("Open &Recent"), parent);
    recentsMenu->menuAction()->setData("recents");
    if (isContextMenu)
        recentsMenu->setProperty("isContextMenu", true);
    if (isContextMenu ? qvApp->getShowContextMenuIcons() : qvApp->getShowMainMenuIcons())
        recentsMenu->setIcon(qvApp->iconFromFont(Qv::MaterialIcon::WorkHistory));

    connect(recentsMenu, &QMenu::aboutToShow, this, [this] {
        // This list may already be up to date since we refresh it after opening a file, but
        // we force a refresh here in case another instance of our app opened a file recently.
        this->loadRecentsList();
    });

    for (int i = 0; i < recentsListMaxLength; i++) {
        auto action = new QAction(tr("Empty"), recentsMenu);
        action->setVisible(false);
        action->setIconVisibleInMenu(true);
        action->setData("recent" + QString::number(i));

        recentsMenu->addAction(action);
        actionCloneLibrary.insert(action->data().toStringList().first(), action);
    }

    recentsMenu->addSeparator();
    addCloneOfAction(recentsMenu, "clearrecents");

    menuCloneLibrary.insert(recentsMenu->menuAction()->data().toString(), recentsMenu);
    updateRecentsMenu();
    // update settings whenever recent menu is created so it can possibly be hidden
    settingsUpdated();
    return recentsMenu;
}

void ActionManager::loadRecentsList()
{
    // Prevents weird bugs when opening the recent menu while the save timer is still running
    if (recentsSaveTimer->isActive())
        return;

    QSettings settings;
    settings.beginGroup("recents");

    QVariantList variantListRecents = settings.value("recentFiles").toList();
    recentsList = variantListToRecentsList(variantListRecents);
    ++recentsGeneration;

    auditRecentsList();
}

void ActionManager::saveRecentsList()
{
    QSettings settings;
    settings.beginGroup("recents");

    auto variantList = recentsListToVariantList(recentsList);

    settings.setValue("recentFiles", variantList);
}

void ActionManager::addFileToRecentsList(const QFileInfo &file)
{
    recentsList.prepend({ file.fileName(), file.filePath() });
    ++recentsGeneration;
    auditRecentsList();
    recentsSaveTimer->start();
}

void ActionManager::auditRecentsList()
{
    // This function should be called whenever there is a change to recentsList,
    // and take care not to call any functions that call it.

    bool changedList = false;

    if (!isSaveRecentsEnabled && !recentsList.isEmpty()) {
        recentsList.clear();
        changedList = true;
    }

    int i = 0;
    while (i < recentsList.length() && i < recentsListMaxLength) {
        const auto recent = recentsList.value(i);

        // Check for duplicates
        for (int j = i + 1; j < recentsList.length(); j++) {
            if (recent == recentsList.value(j)) {
                recentsList.removeAt(j);
                changedList = true;
            }
        }

        i++;
    }

    while (recentsList.size() > recentsListMaxLength) {
        recentsList.removeLast();
        changedList = true;
    }

    updateRecentsMenu();
    if (changedList) {
        recentsSaveTimer->start();
    }
}

void ActionManager::auditMissingRecents(const QString &selectedPath)
{
    if (recentsList.isEmpty())
        return;
    QvAsync::run(
            *this,
            [selectedPath, recents = recentsList] {
                QSet<QString> missing;
                if (!selectedPath.isEmpty() && QFileInfo::exists(selectedPath))
                    return missing;
                for (const auto &recent : recents) {
                    if (QvAsync::isCanceled())
                        break;
                    if (recent.filePath == selectedPath || !QFileInfo::exists(recent.filePath))
                        missing.insert(recent.filePath);
                }
                return missing;
            },
            [this, generation = recentsGeneration](const QSet<QString> &missing) {
                if (generation != recentsGeneration || missing.isEmpty())
                    return;
                const auto end = std::remove_if(recentsList.begin(), recentsList.end(),
                                                [&missing](const SRecent &recent) {
                                                    return missing.contains(recent.filePath);
                                                });
                recentsList.erase(end, recentsList.end());
                ++recentsGeneration;
                updateRecentsMenu();
                recentsSaveTimer->start();
            },
            0, QvAsync::Lane::FileMetadata);
}

void ActionManager::clearRecentsList()
{
    ++recentsGeneration;
    recentsList.clear();
    saveRecentsList();
    updateRecentsMenu();
}

void ActionManager::updateRecentsMenu()
{
    for (int i = 0; i < recentsListMaxLength; i++) {
        const auto values = actionCloneLibrary.values("recent" + QString::number(i));
        for (const auto &action : values) {
            // If we are within the bounds of the recent list
            if (i < recentsList.length()) {
                auto recent = recentsList.value(i);

                action->setVisible(true);
                action->setIconVisibleInMenu(
                        false); // Hide icon temporarily to speed up updates in certain cases
                action->setText(recent.fileName);

                if (!qvApp->getShowSubmenuIcons())
                    continue;

                QFileInfo fileInfo(recent.filePath);
                QFileIconProvider provider;
                QIcon icon = provider.icon(fileInfo);
                // Workaround for native menu slowness
                if (!fileInfo.suffix().isEmpty())
                    icon = cacheableIcon("filetype:" + fileInfo.suffix(), icon);
                action->setIcon(icon);
                action->setIconVisibleInMenu(true);
            } else {
                action->setVisible(false);
            }
        }
    }
    emit recentsMenuUpdated();
}

QMenu *ActionManager::buildOpenWithMenu(QWidget *parent)
{
    const bool isContextMenu = parent->property("isContextMenu").toBool();
    auto *openWithMenu = new QVMenu(tr("Open With"), parent);
    openWithMenu->menuAction()->setData("openwith");
    if (isContextMenu)
        openWithMenu->setProperty("isContextMenu", true);
    if (isContextMenu ? qvApp->getShowContextMenuIcons() : qvApp->getShowMainMenuIcons())
        openWithMenu->setIcon(qvApp->iconFromFont(Qv::MaterialIcon::Launch));
    openWithMenu->setDisabled(true);

    // Enumerating Launch Services can be slow and is not needed until the
    // user opens this submenu. Resolve the owning window lazily so both the
    // per-window menu and the global macOS menu use the same request path.
    connect(openWithMenu, &QMenu::aboutToShow, openWithMenu, [openWithMenu]() {
        MainWindow *window = nullptr;
        for (QObject *owner = openWithMenu; owner; owner = owner->parent()) {
            if ((window = qobject_cast<MainWindow *>(owner)))
                break;
        }
        if (!window)
            window = qobject_cast<MainWindow *>(QApplication::activeWindow());
        if (window)
            window->requestPopulateOpenWithMenu();
    });

    for (int i = 0; i < openWithMaxLength; i++) {
        auto action = new QAction(tr("Empty"), openWithMenu);
        action->setVisible(false);
        action->setIconVisibleInMenu(true);
        action->setData(QVariantList({ "openwith" + QString::number(i), "" }));

        openWithMenu->addAction(action);
        actionCloneLibrary.insert(action->data().toStringList().first(), action);
        // Some madness that will show or hide separator if an item marked as default is in the
        // first position
        if (i == 0) {
            connect(action, &QAction::changed, action, [action, openWithMenu] {
                // If this menu item is default
                if (action->data().toList().at(1).value<OpenWith::OpenWithItem>().isDefault) {
                    if (!openWithMenu->actions().at(1)->isSeparator())
                        openWithMenu->insertSeparator(openWithMenu->actions().at(1));
                } else {
                    if (openWithMenu->actions().at(1)->isSeparator())
                        openWithMenu->removeAction(openWithMenu->actions().at(1));
                }
            });
        }
    }

    openWithMenu->addSeparator();
    addCloneOfAction(openWithMenu, "openwithother");

    menuCloneLibrary.insert(openWithMenu->menuAction()->data().toString(), openWithMenu);
    return openWithMenu;
}

void ActionManager::actionTriggered(QAction *triggeredAction)
{
    auto key = triggeredAction->data().toStringList().first();

    // For some actions, do not look for a relevant window
    QStringList windowlessActions = {
        "newwindow",    "quit",           "clearrecents",        "open",
        "about",        "options",        "projecthomepage",     "website",
        "checkupdates", "thumbnailhover", "framethumbnailhover", "batchconvert"
    };
    for (const auto &actionName : std::as_const(windowlessActions)) {
        if (key == actionName) {
            actionTriggered(triggeredAction, nullptr);
            return;
        }
    }

    // For implicit opens, keep the current image unless window reuse is enabled.
    const bool shouldBeEmpty = (key.startsWith("recent") || key == "openurl")
            && !qvApp->getSettingsManager().getBoolean("reusewindow");

    if (auto *window = qvApp->getMainWindow(shouldBeEmpty))
        actionTriggered(triggeredAction, window);
}

void ActionManager::actionTriggered(QAction *triggeredAction, MainWindow *relevantWindow)
{
    // Conditions that will work with a nullptr window passed
    auto key = triggeredAction->data().toStringList().first();

    if (key == "quit") {
        QCoreApplication::quit();
    } else if (key == "batchconvert") {
        ConversionDialog::showBatch(relevantWindow ? relevantWindow : qvApp->findMainWindow(false));
    } else if (key == "newwindow") {
        qvApp->newWindow();
    } else if (key == "open") {
        qvApp->pickFile(relevantWindow);
    } else if (key == "open") {
        qvApp->pickFile(relevantWindow);
    } else if (key == "closeallwindows") {
        const auto topLevelWindows = QApplication::topLevelWindows();
        for (auto *window : topLevelWindows) {
            window->close();
        }
    } else if (key == "options") {
        qvApp->openOptionsDialog(relevantWindow);
    } else if (key == "about") {
        qvApp->openAboutDialog(relevantWindow);
    } else if (key == "projecthomepage") {
        QDesktopServices::openUrl(
                QUrl(QStringLiteral("https://github.com/inostarlin-passion/Fovelle")));
    } else if (key == "website") {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://fovelle-viewer.onrender.com/")));
    } else if (key == "checkupdates") {
        qvApp->getUpdateChecker().check(true);
    } else if (key == "thumbnailhover" || key == "framethumbnailhover") {
        auto &settingsManager = qvApp->getSettingsManager();
        QSettings settings;
        const QString option = key + QStringLiteral("enabled");
        settings.setValue(QStringLiteral("options/") + option, !settingsManager.getBoolean(option));
        settingsManager.loadSettings();
    } else if (key == "clearrecents") {
        qvApp->getActionManager().clearRecentsList();
    }

    // The great filter
    if (!relevantWindow)
        return;

    // Conditions that require a valid window pointer
    if (key == "closewindow") {
        relevantWindow->close();
    } else if (key.startsWith("recent")) {
        QChar finalChar = key.at(key.length() - 1);
        relevantWindow->openRecent(finalChar.digitValue());
    } else if (key == "openwithother") {
        OpenWith::showOpenWithDialog(relevantWindow);
    } else if (key.startsWith("openwith")) {
        const auto &openWithItem =
                triggeredAction->data().toList().at(1).value<OpenWith::OpenWithItem>();
        relevantWindow->openWith(openWithItem);
    } else if (key == "openurl") {
        relevantWindow->pickUrl();
    } else if (key == "convertformat") {
        relevantWindow->convertImage();
    } else if (key == "reloadfile") {
        relevantWindow->reloadFile();
    } else if (key == "opencontainingfolder") {
        relevantWindow->openContainingFolder();
    } else if (key == "showfileinfo") {
        relevantWindow->showFileInfo();
    } else if (key == "delete") {
        relevantWindow->askDeleteFile();
    } else if (key == "deletepermanent") {
        relevantWindow->askDeleteFile(true);
    } else if (key == "undo") {
        relevantWindow->undoDelete();
    } else if (key == "copy") {
        relevantWindow->copy();
    } else if (key == "paste") {
        relevantWindow->paste();
    } else if (key == "rename") {
        relevantWindow->rename();
    } else if (key == "zoomin") {
        relevantWindow->zoomIn();
    } else if (key == "zoomout") {
        relevantWindow->zoomOut();
    } else if (key == "zoomcustom") {
        relevantWindow->zoomCustom();
    } else if (key == "togglefitand100") {
        relevantWindow->toggleFitAnd100();
    } else if (key == "fillwindow") {
        relevantWindow->setFillWindow(triggeredAction->isChecked());
    } else if (key == "rotateright") {
        relevantWindow->rotateRight();
    } else if (key == "rotateleft") {
        relevantWindow->rotateLeft();
    } else if (key == "mirror") {
        relevantWindow->mirror();
    } else if (key == "flip") {
        relevantWindow->flip();
    } else if (key == "resettransformation") {
        relevantWindow->resetTransformation();
    } else if (key == "matchimagesize") {
        relevantWindow->setWindowSize(true, true);
    } else if (key == "focusthumbnails") {
        relevantWindow->focusThumbnails();
    } else if (key == "focusframethumbnails") {
        relevantWindow->focusFrameThumbnails();
    } else if (key == "compare") {
        relevantWindow->toggleComparison();
    } else if (key == "comparezoom") {
        relevantWindow->setComparisonZoom(triggeredAction->isChecked());
    } else if (key == "comparepan") {
        relevantWindow->setComparisonPan(triggeredAction->isChecked());
    } else if (key == "compareswap") {
        relevantWindow->swapComparison();
    } else if (key == "windowontop") {
        relevantWindow->toggleWindowOnTop();
    } else if (key == "toggletitlebar") {
        relevantWindow->toggleTitlebarHidden();
    } else if (key == "fullscreen") {
        relevantWindow->toggleFullScreen();
    } else if (key == "firstfile") {
        relevantWindow->firstFile();
    } else if (key == "previousfile") {
        relevantWindow->previousFile();
    } else if (key == "nextfile") {
        relevantWindow->nextFile();
    } else if (key == "lastfile") {
        relevantWindow->lastFile();
    } else if (key == "randomfile") {
        relevantWindow->randomFile();
    } else if (key == "saveframeas") {
        relevantWindow->saveFrameAs();
    } else if (key == "pause") {
        relevantWindow->pause();
    } else if (key == "nextframe") {
        relevantWindow->nextFrame();
    } else if (key == "previousframe") {
        relevantWindow->previousFrame();
    } else if (key == "decreasespeed") {
        relevantWindow->decreaseSpeed();
    } else if (key == "resetspeed") {
        relevantWindow->resetSpeed();
    } else if (key == "increasespeed") {
        relevantWindow->increaseSpeed();
    } else if (key == "slideshow") {
        relevantWindow->toggleSlideshow();
    }
}

bool ActionManager::wouldTriggerAction(const QKeyEvent *event, const QList<QKeySequence> &shortcuts)
{
    const QKeySequence targetSequence =
            (event->modifiers() | event->key()) & ~(Qt::KeypadModifier | Qt::GroupSwitchModifier);
    return shortcuts.contains(targetSequence);
}

void ActionManager::initializeActionLibrary()
{
    auto *quitAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Logout), tr("&Quit"));
    quitAction->setMenuRole(QAction::QuitRole);
    actionLibrary.insert("quit", quitAction);

    auto *newWindowAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::WebAsset), tr("New Window"));
    actionLibrary.insert("newwindow", newWindowAction);

    auto *openAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::FileOpen), tr("&Open..."));
    actionLibrary.insert("open", openAction);

    auto *openUrlAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::CloudDownload), tr("Open &URL..."));
    actionLibrary.insert("openurl", openUrlAction);

    auto *reloadFileAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Refresh), tr("Re&load File"));
    reloadFileAction->setData({ "disable" });
    actionLibrary.insert("reloadfile", reloadFileAction);

    auto *convert = new QAction(tr("Convert Format…"));
    convert->setData({ "conversiondisable" });
    actionLibrary.insert("convertformat", convert);
    actionLibrary.insert("batchconvert", new QAction(tr("Batch Convert…")));

    auto *closeWindowAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Close), tr("Close Window"));
    actionLibrary.insert("closewindow", closeWindowAction);

    //: Close all windows, that is
    auto *closeAllWindowsAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::DisabledByDefault), tr("Close All"));
    actionLibrary.insert("closeallwindows", closeAllWindowsAction);

    auto *openContainingFolderAction = new QAction(
            qvApp->iconFromFont(Qv::MaterialIcon::FolderOpen), tr("Open Containing &Folder"));
    openContainingFolderAction->setText(tr("Show in &Finder"));
    openContainingFolderAction->setData({ "disable" });
    actionLibrary.insert("opencontainingfolder", openContainingFolderAction);

    auto *showFileInfoAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Ballot), tr("Show File &Info"));
    showFileInfoAction->setData({ "disable" });
    actionLibrary.insert("showfileinfo", showFileInfoAction);

    auto *deleteAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Delete), tr("&Move to Trash"));
    deleteAction->setData({ "disable" });
    actionLibrary.insert("delete", deleteAction);

    auto *deletePermanentAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::DeleteForever),
                                              tr("Delete Permanently"));
    deletePermanentAction->setData({ "disable" });
    actionLibrary.insert("deletepermanent", deletePermanentAction);

    auto *undoAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::RestoreFromTrash),
                                   tr("&Restore from Trash"));
    undoAction->setData({ "undodisable" });
    actionLibrary.insert("undo", undoAction);

    auto *copyAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::ContentCopy), tr("&Copy"));
    copyAction->setData({ "disable" });
    actionLibrary.insert("copy", copyAction);

    auto *pasteAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::ContentPaste), tr("&Paste"));
    actionLibrary.insert("paste", pasteAction);

    auto *renameAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::DriveFileRenameOutline),
                                     tr("R&ename..."));
    renameAction->setData({ "disable" });
    actionLibrary.insert("rename", renameAction);

    auto *zoomInAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::ZoomIn), tr("Zoom &In"));
    zoomInAction->setData({ "disable" });
    actionLibrary.insert("zoomin", zoomInAction);

    auto *zoomOutAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::ZoomOut), tr("Zoom &Out"));
    zoomOutAction->setData({ "disable" });
    actionLibrary.insert("zoomout", zoomOutAction);

    auto *zoomCustomAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Search), tr("Set Zoom &Level..."));
    zoomCustomAction->setData({ "disable" });
    actionLibrary.insert("zoomcustom", zoomCustomAction);

    auto *toggleFitAnd100Action = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::FitScreen),
                                              tr("Toggle Fit and 100%"));
    toggleFitAnd100Action->setData({ "disable" });
    actionLibrary.insert("togglefitand100", toggleFitAnd100Action);

    auto *fillWindowAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::SettingsOverscan),
                                         tr("Fill &Window"));
    fillWindowAction->setData({ "disable" });
    fillWindowAction->setCheckable(true);
    actionLibrary.insert("fillwindow", fillWindowAction);

    auto *rotateRightAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::RotateRight), tr("Rotate &Right"));
    rotateRightAction->setData({ "disable" });
    actionLibrary.insert("rotateright", rotateRightAction);

    auto *rotateLeftAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::RotateLeft), tr("Rotate &Left"));
    rotateLeftAction->setData({ "disable" });
    actionLibrary.insert("rotateleft", rotateLeftAction);

    auto *mirrorAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::SwapHoriz), tr("&Mirror"));
    mirrorAction->setData({ "disable" });
    actionLibrary.insert("mirror", mirrorAction);

    auto *flipAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::SwapVert), tr("&Flip"));
    flipAction->setData({ "disable" });
    actionLibrary.insert("flip", flipAction);

    auto *resetTransformationAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Replay), tr("Reset &Transformation"));
    resetTransformationAction->setData({ "disable" });
    actionLibrary.insert("resettransformation", resetTransformationAction);

    auto *matchImageSizeAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Wallpaper), tr("M&atch Image Size"));
    matchImageSizeAction->setData({ "disable" });
    actionLibrary.insert("matchimagesize", matchImageSizeAction);

    auto *thumbnailHover = new QAction(tr("Show Thumbnails on Hover"));
    thumbnailHover->setCheckable(true);
    actionLibrary.insert("thumbnailhover", thumbnailHover);

    auto *focusThumbnails = new QAction(tr("Open Thumbnails"));
    focusThumbnails->setData({ "thumbnaildisable" });
    actionLibrary.insert("focusthumbnails", focusThumbnails);

    auto *frameThumbnailHover = new QAction(tr("Show Frame Thumbnails on Hover"));
    frameThumbnailHover->setCheckable(true);
    actionLibrary.insert("framethumbnailhover", frameThumbnailHover);

    auto *focusFrameThumbnails = new QAction(tr("Open Frame Thumbnails"));
    focusFrameThumbnails->setData({ "thumbnaildisable" });
    actionLibrary.insert("focusframethumbnails", focusFrameThumbnails);

    const auto compareAction = [this](const QString &key, const QString &label, bool checkable) {
        auto *action = new QAction(label);
        action->setData({ "comparedisable" });
        action->setCheckable(checkable);
        actionLibrary.insert(key, action);
    };
    compareAction("compare", tr("Compare Images"), true);
    compareAction("comparezoom", tr("Sync Zoom"), true);
    compareAction("comparepan", tr("Sync Pan"), true);
    compareAction("compareswap", tr("Swap Sides"), false);

    auto *windowOnTopAction = new QAction(
            qvApp->iconFromFont(Qv::MaterialIcon::KeyboardDoubleArrowUp), tr("Window On To&p"));
    windowOnTopAction->setData({ "windowdisable" });
    windowOnTopAction->setCheckable(true);
    actionLibrary.insert("windowontop", windowOnTopAction);

    auto *toggleTitlebarAction = new QAction(
            qvApp->iconFromFont(Qv::MaterialIcon::VerticalAlignTop), tr("Hide Title&bar"));
    toggleTitlebarAction->setData({ "windowdisable" });
    actionLibrary.insert("toggletitlebar", toggleTitlebarAction);

    auto *fullScreenAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Fullscreen),
                                         tr("Enter F&ull Screen"));
    fullScreenAction->setMenuRole(QAction::NoRole);
    fullScreenAction->setData({ "windowdisable" });
    actionLibrary.insert("fullscreen", fullScreenAction);

    auto *firstFileAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::FirstPage), tr("&First File"));
    firstFileAction->setData({ "folderdisable" });
    actionLibrary.insert("firstfile", firstFileAction);

    auto *previousFileAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::NavigateBefore),
                                           tr("Previous Fi&le"));
    previousFileAction->setData({ "folderdisable" });
    actionLibrary.insert("previousfile", previousFileAction);

    auto *nextFileAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::NavigateNext), tr("&Next File"));
    nextFileAction->setData({ "folderdisable" });
    actionLibrary.insert("nextfile", nextFileAction);

    auto *lastFileAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::LastPage), tr("Las&t File"));
    lastFileAction->setData({ "folderdisable" });
    actionLibrary.insert("lastfile", lastFileAction);

    auto *randomFileAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Shuffle), tr("&Random File"));
    randomFileAction->setData({ "folderdisable" });
    actionLibrary.insert("randomfile", randomFileAction);

    auto *saveFrameAsAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Save), tr("Save Frame &As..."));
    saveFrameAsAction->setData({ "gifdisable" });
    actionLibrary.insert("saveframeas", saveFrameAsAction);

    auto *pauseAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Pause), tr("Pa&use"));
    pauseAction->setData({ "gifdisable" });
    actionLibrary.insert("pause", pauseAction);

    auto *nextFrameAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::SkipNext), tr("&Next Frame"));
    nextFrameAction->setData({ "gifdisable" });
    actionLibrary.insert("nextframe", nextFrameAction);

    auto *previousFrameAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::SkipPrevious), tr("&Previous Frame"));
    previousFrameAction->setData({ "gifdisable" });
    actionLibrary.insert("previousframe", previousFrameAction);

    auto *decreaseSpeedAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::FastRewind), tr("&Decrease Speed"));
    decreaseSpeedAction->setData({ "gifdisable" });
    actionLibrary.insert("decreasespeed", decreaseSpeedAction);

    auto *resetSpeedAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Replay), tr("&Reset Speed"));
    resetSpeedAction->setData({ "gifdisable" });
    actionLibrary.insert("resetspeed", resetSpeedAction);

    auto *increaseSpeedAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::FastForward), tr("&Increase Speed"));
    increaseSpeedAction->setData({ "gifdisable" });
    actionLibrary.insert("increasespeed", increaseSpeedAction);

    auto *slideshowAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Slideshow), tr("Start S&lideshow"));
    slideshowAction->setData({ "disable" });
    actionLibrary.insert("slideshow", slideshowAction);

    auto *optionsAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Settings), tr("&Settings"));
    if (QOperatingSystemVersion::current()
        < QOperatingSystemVersion(QOperatingSystemVersion::MacOS, 13)) {
        //: This is for the options dialog on older mac versions
        optionsAction->setText(tr("Preference&s..."));
    } else {
        optionsAction->setText(tr("Setting&s..."));
    }
    optionsAction->setMenuRole(QAction::PreferencesRole);
    actionLibrary.insert("options", optionsAction);

    auto *aboutAction = new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Info), tr("&About"));
    aboutAction->setText(tr("&About Fovelle"));
    aboutAction->setMenuRole(QAction::AboutRole);
    actionLibrary.insert("about", aboutAction);

    auto *projectHomepageAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Launch), tr("Project Homepage"));
    actionLibrary.insert("projecthomepage", projectHomepageAction);

    auto *websiteAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Launch), tr("Official Website"));
    actionLibrary.insert("website", websiteAction);

    auto *checkUpdatesAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Refresh), tr("Check for Updates"));
    actionLibrary.insert("checkupdates", checkUpdatesAction);

    //: This is for clearing the recents menu
    auto *clearRecentsAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::PlaylistRemove), tr("Clear &Menu"));
    actionLibrary.insert("clearrecents", clearRecentsAction);

    auto *openWithOtherAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Launch), tr("Other Application..."));
    openWithOtherAction->setText(tr("Other..."));
    actionLibrary.insert("openwithother", openWithOtherAction);

    // Qt's QCocoaMenu doesn't support disabling submenus (probably a bug) so we'll just use
    // a disabled menu item as a placeholder and swap it out with the real submenu later
    auto *openWithPlaceholderAction =
            new QAction(qvApp->iconFromFont(Qv::MaterialIcon::Launch), tr("Open With"));
    openWithPlaceholderAction->setEnabled(false);
    actionLibrary.insert("openwithplaceholder", openWithPlaceholderAction);

    // Set data values and disable actions
    const auto keys = actionLibrary.keys();
    for (const auto &key : keys) {
        auto *value = actionLibrary.value(key);
        auto data = value->data().toStringList();
        data.prepend(key);
        value->setData(data);

        if (data.last().contains("disable"))
            value->setEnabled(false);
    }
}

bool ActionManager::hasAncestor(QObject *object, QObject *ancestor)
{
    while (object) {
        if (object == ancestor)
            return true;
        object = object->parent();
    }
    return false;
}
