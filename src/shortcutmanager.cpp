#include "shortcutmanager.h"
#include "qvapplication.h"
#include "actionmanager.h"

#include <QSettings>
#include <QDebug>
#include <QElapsedTimer>

ShortcutManager::ShortcutManager(QObject *parent) : QObject(parent)
{
    QElapsedTimer constructionTimer;
    const bool traceConstruction = qEnvironmentVariableIsSet("FOVELLE_STARTUP_PERF");
    if (traceConstruction)
        constructionTimer.start();
    const auto markConstruction = [&](const char *phase) {
        if (traceConstruction)
            qInfo().noquote() << QStringLiteral("FOVELLE_SHORTCUT_MANAGER phase=%1 elapsed_ms=%2")
                                         .arg(QString::fromLatin1(phase))
                                         .arg(constructionTimer.elapsed());
    };
    markConstruction("constructor-start");

    initializeShortcutsList();
    markConstruction("library-ready");
    updateShortcuts();
    markConstruction("shortcuts-ready");
    hideShortcuts();
    markConstruction("constructor-complete");
}

void ShortcutManager::updateShortcuts()
{
    QSettings settings;
    settings.beginGroup("shortcuts");

    // These actions are no longer configurable shortcuts. Remove their old
    // persisted values so an upgrade cannot leave an invisible binding or a
    // stale Original Size shortcut in the user's profile.
    for (const QString &removedShortcut :
         { QStringLiteral("originalsize"), QStringLiteral("zoomtofit"),
           QStringLiteral("navresetszoom"), QStringLiteral("conversiontasks") }) {
        settings.remove(removedShortcut);
    }

    // Set all shortcuts to the user-set shortcut or the default
    for (auto &shortcut : shortcutsList) {
        const QStringList configuredShortcuts =
                settings.value(shortcut.name, shortcut.defaultShortcuts).toStringList();
        shortcut.shortcuts = withoutReservedEscape(configuredShortcuts);
        if (shortcut.shortcuts != configuredShortcuts && settings.contains(shortcut.name))
            settings.setValue(shortcut.name, shortcut.shortcuts);
    }

    // An existing binding (including a multi-key sequence) takes precedence.
    if (!settings.contains("togglehistogram")) {
        for (auto &histogram : shortcutsList) {
            if (histogram.name != "togglehistogram")
                continue;
            for (const auto &other : std::as_const(shortcutsList)) {
                if (other.name == histogram.name)
                    continue;
                for (const auto &sequence : stringListToKeySequenceList(other.shortcuts))
                    if (QKeySequence(Qt::Key_H).matches(sequence) != QKeySequence::NoMatch)
                        histogram.shortcuts.clear();
            }
        }
    }

    // Set all action shortcuts now that the shortcuts have changed
    const auto &actionManager = qvApp->getActionManager();
    for (const auto &shortcut : getShortcutsList()) {
        actionManager.setActionShortcuts(shortcut.name,
                                         stringListToKeySequenceList(shortcut.shortcuts));
    }

    hideShortcuts();

    emit shortcutsUpdated();
}

void ShortcutManager::initializeShortcutsList()
{
    shortcutsList.append({ tr("Open"), "open", keyBindingsToStringList(QKeySequence::Open), { } });
    shortcutsList.append({ tr("Open URL"),
                           "openurl",
                           QStringList(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O).toString()),
                           { } });
    shortcutsList.append({ tr("Reload File"),
                           "reloadfile",
                           keyBindingsToStringList(QKeySequence::Refresh),
                           { } });
    shortcutsList.append({ tr("Convert Format…"), "convertformat", { }, { } });
    shortcutsList.append({ tr("Batch Convert…"), "batchconvert", { }, { } });
    shortcutsList.append({ tr("Show in Finder"), "opencontainingfolder", { }, { } });
    shortcutsList.append({ tr("Show File Info"),
                           "showfileinfo",
                           QStringList(QKeySequence(Qt::Key_I).toString()),
                           { } });
    shortcutsList.append(
            { tr("Restore from Trash"), "undo", keyBindingsToStringList(QKeySequence::Undo), { } });
    shortcutsList.append({ tr("Copy"), "copy", keyBindingsToStringList(QKeySequence::Copy), { } });
    shortcutsList.append(
            { tr("Paste"), "paste", keyBindingsToStringList(QKeySequence::Paste), { } });
    shortcutsList.append(
            { tr("Rename"), "rename", QStringList(QKeySequence(Qt::Key_F2).toString()), { } });
    // ctrl+r for renaming, unless it conflicts with refresh (i.e. reload file)
    if (!QKeySequence::keyBindings(QKeySequence::Refresh)
                 .contains(QKeySequence(Qt::CTRL | Qt::Key_R)))
        shortcutsList.last().defaultShortcuts << QKeySequence(Qt::CTRL | Qt::Key_R).toString();
    // cmd+enter
    shortcutsList.last().defaultShortcuts.prepend(
            QKeySequence(Qt::CTRL | Qt::Key_Return).toString());

    shortcutsList.append(
            { tr("Move to Trash"), "delete", keyBindingsToStringList(QKeySequence::Delete), { } });
    // cmd+backspace
    shortcutsList.last().defaultShortcuts.prepend(
            QKeySequence(Qt::CTRL | Qt::Key_Backspace).toString());
    shortcutsList.append({ tr("Delete Permanently"),
                           "deletepermanent",
                           QStringList(QKeySequence(Qt::SHIFT | Qt::Key_Delete).toString()),
                           { } });
    // cmd+option+backspace
    shortcutsList.last().defaultShortcuts.prepend(
            QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Backspace).toString());
    shortcutsList.append({ tr("First File"),
                           "firstfile",
                           QStringList(QKeySequence(Qt::ALT | Qt::Key_Home).toString()),
                           { } });
    shortcutsList.append({ tr("Previous File"),
                           "previousfile",
                           QStringList(QKeySequence(Qt::ALT | Qt::Key_Left).toString()),
                           { } });
    shortcutsList.append({ tr("Next File"),
                           "nextfile",
                           QStringList(QKeySequence(Qt::ALT | Qt::Key_Right).toString()),
                           { } });
    shortcutsList.append({ tr("Last File"),
                           "lastfile",
                           QStringList(QKeySequence(Qt::ALT | Qt::Key_End).toString()),
                           { } });
    shortcutsList.append({ tr("Random File"),
                           "randomfile",
                           QStringList(QKeySequence(Qt::Key_R).toString()),
                           { } });
    shortcutsList.append(
            { tr("Zoom In"), "zoomin", keyBindingsToStringList(QKeySequence::ZoomIn), { } });
    // Allow zooming with Ctrl + plus like a regular person (without holding shift)
    if (!shortcutsList.last().defaultShortcuts.contains(
                QKeySequence(Qt::CTRL | Qt::Key_Equal).toString()))
        shortcutsList.last().defaultShortcuts << QKeySequence(Qt::CTRL | Qt::Key_Equal).toString();

    shortcutsList.append(
            { tr("Zoom Out"), "zoomout", keyBindingsToStringList(QKeySequence::ZoomOut), { } });
    shortcutsList.append({ tr("Set Zoom Level"), "zoomcustom", { }, { } });
    shortcutsList.append({ tr("Compare Images"), "compare", { }, { } });
    shortcutsList.append({ tr("Sync Zoom"), "comparezoom", { }, { } });
    shortcutsList.append({ tr("Sync Pan"), "comparepan", { }, { } });
    shortcutsList.append({ tr("Swap Sides"), "compareswap", { }, { } });
    shortcutsList.append({ tr("Toggle Fit and 100%"),
                           "togglefitand100",
                           QStringList(QKeySequence(Qt::Key_Z).toString()),
                           { } });
    shortcutsList.append({ tr("Fill Window"),
                           "fillwindow",
                           QStringList(QKeySequence(Qt::CTRL | Qt::Key_8).toString()),
                           { } });
    shortcutsList.append({ tr("Rotate Right"),
                           "rotateright",
                           QStringList(QKeySequence(Qt::ALT | Qt::Key_Up).toString()),
                           { } });
    shortcutsList.append({ tr("Rotate Left"),
                           "rotateleft",
                           QStringList(QKeySequence(Qt::ALT | Qt::Key_Down).toString()),
                           { } });
    shortcutsList.append(
            { tr("Mirror"), "mirror", QStringList(QKeySequence(Qt::Key_F).toString()), { } });
    shortcutsList.append({ tr("Flip"),
                           "flip",
                           QStringList(QKeySequence(Qt::CTRL | Qt::Key_F).toString()),
                           { } });
    shortcutsList.append({ tr("Reset Transformation"),
                           "resettransformation",
                           QStringList(QKeySequence(Qt::Key_T).toString()),
                           { } });
    shortcutsList.append({ tr("Match Image Size"), "matchimagesize", { }, { } });
    const auto &actions = qvApp->getActionManager();
    for (const auto &key :
         { QStringLiteral("focusthumbnails"), QStringLiteral("focusframethumbnails") })
        shortcutsList.append({ actions.getAction(key)->text(), key, { }, { } });
    shortcutsList.append({ tr("Window On Top"), "windowontop", { }, { } });
    shortcutsList.append({ tr("Show or Hide Title Bar"), "toggletitlebar", { }, { } });
    shortcutsList.append({ tr("Full Screen"),
                           "fullscreen",
                           QStringList(QKeySequence(Qt::Key_Return).toString()),
                           { } });
    shortcutsList.append({ tr("Show or Hide Histogram"), "togglehistogram", { "H" }, { } });
    shortcutsList.append({ tr("Save Frame As"),
                           "saveframeas",
                           keyBindingsToStringList(QKeySequence::Save),
                           { } });
    shortcutsList.append(
            { tr("Pause"), "pause", QStringList(QKeySequence(Qt::Key_P).toString()), { } });
    shortcutsList.append({ tr("Next Frame"),
                           "nextframe",
                           QStringList(QKeySequence(Qt::Key_Period).toString()),
                           { } });
    shortcutsList.append({ tr("Previous Frame"),
                           "previousframe",
                           QStringList(QKeySequence(Qt::Key_Comma).toString()),
                           { } });
    shortcutsList.append({ tr("Decrease Speed"),
                           "decreasespeed",
                           QStringList(QKeySequence(Qt::Key_BracketLeft).toString()),
                           { } });
    shortcutsList.append({ tr("Reset Speed"),
                           "resetspeed",
                           QStringList(QKeySequence(Qt::Key_Backslash).toString()),
                           { } });
    shortcutsList.append({ tr("Increase Speed"),
                           "increasespeed",
                           QStringList(QKeySequence(Qt::Key_BracketRight).toString()),
                           { } });
    shortcutsList.append({ tr("Toggle Slideshow"), "slideshow", { }, { } });
    shortcutsList.append(
            { tr("Settings"), "options", keyBindingsToStringList(QKeySequence::Preferences), { } });
    shortcutsList.append(
            { tr("New Window"), "newwindow", keyBindingsToStringList(QKeySequence::New), { } });
    shortcutsList.append({ tr("Close Window"),
                           "closewindow",
                           QStringList(QKeySequence(Qt::CTRL | Qt::Key_W).toString()),
                           { } });
    shortcutsList.append({ tr("Close All"),
                           "closeallwindows",
                           QStringList(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_W).toString()),
                           { } });
    shortcutsList.append({ tr("Quit"), "quit", keyBindingsToStringList(QKeySequence::Quit), { } });
}

void ShortcutManager::hideShortcuts()
{
    QMutableListIterator<SShortcut> i(shortcutsList);
    while (i.hasNext()) {
        if (hiddenShortcuts.contains(i.next().name)) {
            i.remove();
        }
    }
}

void ShortcutManager::setShortcutHidden(const QString &shortcut)
{
    hiddenShortcuts.append(shortcut);
    hideShortcuts();
}

void ShortcutManager::setShortcutsHidden(const QStringList &shortcuts)
{
    hiddenShortcuts.append(shortcuts);
    hideShortcuts();
}
