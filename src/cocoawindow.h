#ifndef COCOAWINDOW_H
#define COCOAWINDOW_H

#include "openwith.h"
#include "qvnamespace.h"
#include <QImage>
#include <QMenu>
#include <QWindow>
#include <functional>

class QTabBar;

namespace Qv {
void alterWindowFlags(QWidget *window, std::function<Qt::WindowFlags(Qt::WindowFlags)> alterFlags);
}

namespace QVCocoaFunctions {
void showMenu(QMenu *menu);

void setUserDefaults();

void registerWillPowerOffObserver(QObject &owner, std::function<void()> onPowerOff);

// Ask AppKit to leave native full screen without publishing a premature
// Qt window state. Requests made during entry are delivered once AppKit's
// did-enter notification arrives; exit completion remains owned by the Qt
// Cocoa platform plugin.
bool requestFullScreenExit(QWindow *window);

void setFullSizeContentView(QWidget *window, const bool enable);

bool getTitlebarHidden(const QWidget *window);

void setTitlebarHidden(QWidget *window, const bool hide);

void setWindowCollectionBehaviorManaged(QWidget *window);

// Keep a modeless auxiliary window in the app-local ordering directly
// above its invoking main window. This uses AppKit's native child-window
// relationship rather than a global floating level.
bool attachWindowAbove(QWindow *child, QWindow *parent);

// Read-only counterpart used by the runtime contract tests.
bool isWindowChildOf(const QWindow *child, const QWindow *parent);

// Resolve the user-facing System option to a deterministic color theme.
// FOVELLE_SYSTEM_THEME is intentionally supported for repeatable tests;
// production builds use the current AppKit effective appearance.
Qv::Theme resolvedTheme(Qv::Theme theme);

// Apply the user-selected scheme at the application level.  Qt's Cocoa
// platform theme builds QWidget palettes from NSApp.effectiveAppearance,
// so a window-only override is insufficient for dialog contents.
void setApplicationTheme(Qv::Theme theme);

bool reduceThumbnailMotion();
bool reduceThumbnailTransparency();

void setWindowTheme(Qv::Theme theme, QWindow *window);

QString getWindowAppearanceName(const QWindow *window);
QString getActiveModalWindowAppearanceName();

// Install the system Settings toolbar used to switch the hidden Qt page
// model.  The AppKit toolbar supplies native layout, selection, vibrancy,
// accessibility, and automatic Light/Dark rendering.
void configureSettingsToolbar(QWindow *window, QTabBar *categoryTabs);

bool hasNativeSettingsToolbar(const QWindow *window);

int getObscuredHeight(QWindow *window);

bool startWindowDrag(QWindow *window);

void setWindowMenu(QMenu *menu, std::function<QString()> language);

// Resolve an AppKit Window-menu command using Fovelle's selected
// application language rather than the macOS login language. The public
// helper also gives localization tests the same path used by NSMenu.
QString localizedWindowMenuTitle(const QString &sourceTitle, bool submenuTitle = false);

void setAlternate(QMenu *menu, int index);

void setDockRecents(const QStringList &recentPathsList);

QList<OpenWith::OpenWithItem> getOpenWithItems(const QString &filePath, const bool loadIcons,
                                               const QString &defaultSuffix);

enum class FileAssociationState { Unknown, None, Partial, All };
struct FileAssociationStatus
{
    int associated{ 0 };
    int other{ 0 };
    int unknown{ 0 };
    FileAssociationState state() const;
};

struct FileAssociationAttempt
{
    QStringList failures;
    bool cancelled{ false };
};

FileAssociationStatus readFileAssociations(const QStringList &extensions);
bool isChangingFileAssociations();
using FileAssociationRequest =
        std::function<void(const QString &, std::function<void(QString, bool)>)>;
void associateAllSupportedFormats(const QStringList &extensions,
                                  std::function<void(FileAssociationAttempt)> completion,
                                  FileAssociationRequest request = { });
bool increaseSettingsContrast();
QImage settingsSwitchImage(const QWindow *window, bool checked, bool enabled,
                           qreal devicePixelRatio);

QByteArray getIccProfileForWindow(const QWindow *window);
} // namespace QVCocoaFunctions

namespace CocoaWindow = QVCocoaFunctions;

#endif
