#include "cocoawindow.h"
#include "cocoaimageutils_p.h"
#include "iconcache.h"

#include <QByteArray>
#include <QCollator>
#include <QCoreApplication>
#include <QDebug>
#include <QFileIconProvider>
#include <QGuiApplication>
#include <QPointer>
#include <QStyleHints>
#include <QTabBar>
#include <QTimer>
#include <QUrl>
#include <QWidget>
#include <algorithm>
#include <atomic>

#import <Cocoa/Cocoa.h>
#import <CoreServices/CoreServices.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <objc/runtime.h>

using namespace CocoaImageInternal;

static constexpr char SettingsToolbarAssociationKey = 0;
static constexpr char FullScreenTransitionCompleteAssociationKey = 0;
static constexpr char FullScreenExitPendingAssociationKey = 0;
static constexpr char FullScreenLifecycleHandlerAssociationKey = 0;

typedef void (^FovelleFullScreenLifecycleHandler)(bool transitioning);

static void notifyFullScreenLifecycle(NSWindow *window, const bool transitioning)
{
    FovelleFullScreenLifecycleHandler handler =
            objc_getAssociatedObject(window, &FullScreenLifecycleHandlerAssociationKey);
    if (handler)
        handler(transitioning);
}

// Qt's Cocoa platform plugin looks these strings up in this exact context
// when it refreshes the native Fovelle application menu. Keeping the markers
// in application source makes lupdate retain the self-contained catalogs.
[[maybe_unused]] static const char *const MacApplicationMenuTranslationSources[] = {
    QT_TRANSLATE_NOOP("MAC_APPLICATION_MENU", "About %1"),
    QT_TRANSLATE_NOOP("MAC_APPLICATION_MENU", "Preferences..."),
    QT_TRANSLATE_NOOP("MAC_APPLICATION_MENU", "Services"),
    QT_TRANSLATE_NOOP("MAC_APPLICATION_MENU", "Hide %1"),
    QT_TRANSLATE_NOOP("MAC_APPLICATION_MENU", "Hide Others"),
    QT_TRANSLATE_NOOP("MAC_APPLICATION_MENU", "Show All"),
    QT_TRANSLATE_NOOP("MAC_APPLICATION_MENU", "Quit %1")
};

[[maybe_unused]] static const char *const MacWindowMenuTranslationSources[] = {
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Minimize"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Minimize All"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Zoom"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Zoom All"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Fill"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Center"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Move & Resize"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Full Screen Tile"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Remove Window from Set"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Halves"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Left"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Right"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Top"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Bottom"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Quarters"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Top Left"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Top Right"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Bottom Left"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Bottom Right"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Arrange"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Left & Right"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Left & Quarters"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Right & Left"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Right & Quarters"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Top & Bottom"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Top & Quarters"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Bottom & Top"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Bottom & Quarters"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Return to Previous Size"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Left of Screen"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Right of Screen"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Bring All to Front"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Arrange in Front"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Enter Full Screen"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Exit Full Screen"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Make Window Full Screen"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Tile Window to Left of Screen"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Tile Window to Right of Screen"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Move Window to Left Side of Screen"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Move Window to Right Side of Screen"),
    QT_TRANSLATE_NOOP("MAC_WINDOW_MENU", "Cycle Through Windows")
};

@interface FovelleSettingsToolbarController : NSObject <NSToolbarDelegate> {
@private
    QPointer<QTabBar> *_categoryTabs;
    NSSegmentedControl *_tabs;
}

- (instancetype)initWithCategoryTabs:(QTabBar *)categoryTabs;
- (void)selectPane:(NSSegmentedControl *)sender;
- (void)syncSelection:(NSInteger)index;
- (void)windowWillMove:(NSNotification *)notification;
@end

@implementation FovelleSettingsToolbarController

- (instancetype)initWithCategoryTabs:(QTabBar *)categoryTabs
{
    self = [super init];
    if (!self)
        return nil;

    _categoryTabs = new QPointer<QTabBar>(categoryTabs);
    auto *labels = [NSMutableArray<NSString *> array];
    for (int index = 0; index < categoryTabs->count(); ++index)
        [labels addObject:categoryTabs->tabText(index).toNSString()];

    _tabs = [[NSSegmentedControl segmentedControlWithLabels:labels
                                               trackingMode:NSSegmentSwitchTrackingSelectOne
                                                     target:self
                                                     action:@selector(selectPane:)] retain];
    _tabs.segmentStyle = NSSegmentStyleRounded;
    _tabs.segmentDistribution = NSSegmentDistributionFit;
    const NSArray<NSString *> *symbols = @[ @"gearshape", @"keyboard", @"computermouse" ];
    auto *configuration =
            [NSImageSymbolConfiguration configurationWithPointSize:13 weight:NSFontWeightRegular];
    for (NSUInteger index = 0; index < symbols.count && index < labels.count; ++index) {
        NSImage *image = [NSImage imageWithSystemSymbolName:symbols[index]
                                   accessibilityDescription:labels[index]];
        [_tabs setImage:[image imageWithSymbolConfiguration:configuration] forSegment:index];
    }
    [_tabs sizeToFit];
    return self;
}

- (void)dealloc
{
    [NSNotificationCenter.defaultCenter removeObserver:self];
    delete _categoryTabs;
    [_tabs release];
    [super dealloc];
}

- (NSArray<NSToolbarItemIdentifier> *)toolbarDefaultItemIdentifiers:(NSToolbar *)toolbar
{
    Q_UNUSED(toolbar);
    return @[ @"io.github.inostarlin-passion.Fovelle.settings.panes" ];
}

- (NSArray<NSToolbarItemIdentifier> *)toolbarAllowedItemIdentifiers:(NSToolbar *)toolbar
{
    return [self toolbarDefaultItemIdentifiers:toolbar];
}

- (NSToolbarItem *)toolbar:(NSToolbar *)toolbar
            itemForItemIdentifier:(NSToolbarItemIdentifier)itemIdentifier
        willBeInsertedIntoToolbar:(BOOL)flag
{
    Q_UNUSED(toolbar);
    Q_UNUSED(flag);
    auto *item = [[[NSToolbarItem alloc] initWithItemIdentifier:itemIdentifier] autorelease];
    item.view = _tabs;
    return item;
}

- (void)selectPane:(NSSegmentedControl *)sender
{
    if (!_categoryTabs || _categoryTabs->isNull() || sender.selectedSegment < 0)
        return;
    (*_categoryTabs)->setCurrentIndex(static_cast<int>(sender.selectedSegment));
}

- (void)syncSelection:(NSInteger)index
{
    if (!_categoryTabs || _categoryTabs->isNull() || index < 0
        || index >= (*_categoryTabs)->count())
        return;

    _tabs.selectedSegment = index;
    QWidget *settingsWindow = (*_categoryTabs)->window();
    if (settingsWindow)
        settingsWindow->setWindowTitle((*_categoryTabs)->tabText(static_cast<int>(index)));
}

- (void)windowWillMove:(NSNotification *)notification
{
    auto *window = static_cast<NSWindow *>(notification.object);
    NSWindow *parent = window.parentWindow;
    if (!parent || !(NSEvent.pressedMouseButtons & 1))
        return;

    // AppKit throttles the live movement of child windows. Let the window
    // server drag Settings independently, then restore its stacking order.
    [parent removeChildWindow:window];
    NSTimer *timer = [NSTimer timerWithTimeInterval:1.0 / 60.0 repeats:YES block:^(NSTimer *poll) {
        if (NSEvent.pressedMouseButtons & 1)
            return;
        [poll invalidate];
        if (window.visible && parent.visible && !window.parentWindow)
            [parent addChildWindow:window ordered:NSWindowAbove];
    }];
    // AppKit can consume mouse-up during a window drag.
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
}

@end

namespace {
std::function<QString()> configuredMenuLanguage;

QString selectedMacMenuLocalization()
{
    QString language = configuredMenuLanguage ? configuredMenuLanguage() : QString();

    if (language == QStringLiteral("zh_Hans"))
        return QStringLiteral("zh-CN");
    if (language == QStringLiteral("zh_Hant"))
        return QStringLiteral("zh-TW");
    if (language == QStringLiteral("es") || language == QStringLiteral("ja"))
        return language;
    return { };
}

QString appKitMenuCommandTranslation(const QString &sourceTitle, const QString &tableKey)
{
    const QString localization = selectedMacMenuLocalization();
    if (localization.isEmpty())
        return sourceTitle;

    // macOS 15.4 introduced an explicit-localization lookup. It is important
    // here because Fovelle's chosen UI language can differ from AppleLanguages.
    if (@available(macOS 15.4, *)) {
        CFBundleRef appKitBundle = CFBundleGetBundleWithIdentifier(CFSTR("com.apple.AppKit"));
        if (appKitBundle) {
            const auto key = static_cast<CFStringRef>(tableKey.toNSString());
            const auto fallback = static_cast<CFStringRef>(sourceTitle.toNSString());
            const auto locale = static_cast<CFStringRef>(localization.toNSString());
            const void *localeValues[] = { locale };
            CFArrayRef locales =
                    CFArrayCreate(kCFAllocatorDefault, localeValues, 1, &kCFTypeArrayCallBacks);
            CFStringRef translated = CFBundleCopyLocalizedStringForLocalizations(
                    appKitBundle, key, fallback, CFSTR("MenuCommands"), locales);
            CFRelease(locales);
            const QString result = QStringFromCFString(translated);
            if (translated)
                CFRelease(translated);
            if (!result.isEmpty() && result != sourceTitle)
                return result;
        }
    }

    // 15.0-15.3, or a future AppKit table change, uses the catalogs shipped
    // with Fovelle. Unknown/dynamic window titles intentionally pass through.
    return QCoreApplication::translate("MAC_WINDOW_MENU", sourceTitle.toUtf8().constData());
}

void localizeNativeWindowMenu(NSMenu *menu)
{
    if (!menu)
        return;

    for (NSMenuItem *item in menu.itemArray) {
        if (item.separatorItem)
            continue;

        const QString sourceTitle = QString::fromNSString(item.title);
        const bool isSubmenuTitle = item.submenu != nil;
        const QString translated =
                QVCocoaFunctions::localizedWindowMenuTitle(sourceTitle, isSubmenuTitle);
        if (!translated.isEmpty() && translated != sourceTitle)
            item.title = translated.toNSString();
        if (item.submenu)
            localizeNativeWindowMenu(item.submenu);
    }
}

} // namespace

static void hideMenuShortcuts(QMenu *menu)
{
    for (QAction *action : menu->actions()) {
        action->setShortcutVisibleInContextMenu(false);
        if (action->menu())
            hideMenuShortcuts(action->menu());
    }
}

static void popUpNativeContextMenuAfterRelease(QMenu *menu, const NSPoint screenPoint)
{
    if (!menu)
        return;
    if (QGuiApplication::mouseButtons().testFlag(Qt::RightButton)) {
        // Qt < 6.8 has no configurable release trigger. Keep that build
        // compatible by waiting for its real release instead of manufacturing
        // one. On Qt 6.8+ the release trigger makes this branch unnecessary.
        QTimer::singleShot(8, menu, [menu, screenPoint]() {
            popUpNativeContextMenuAfterRelease(menu, screenPoint);
        });
        return;
    }
    [menu->toNSMenu() popUpMenuPositioningItem:nil atLocation:screenPoint inView:nil];
}

void QVCocoaFunctions::showMenu(QMenu *menu)
{
    if (!menu)
        return;
    hideMenuShortcuts(menu);
    const NSPoint screenPoint = NSEvent.mouseLocation;
    popUpNativeContextMenuAfterRelease(menu, screenPoint);
}

bool QVCocoaFunctions::reduceThumbnailMotion()
{
    return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

bool QVCocoaFunctions::reduceThumbnailTransparency()
{
    return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency;
}

void QVCocoaFunctions::setUserDefaults()
{
    [[NSUserDefaults standardUserDefaults] setBool:NO forKey:@"NSFullScreenMenuItemEverywhere"];

    // QWindow publishes its requested FullScreen state before AppKit finishes
    // the Space transition. Track the native completion boundary so an Escape
    // or View command issued during entry can be delivered exactly once after
    // the NSWindow becomes actionable.
    static dispatch_once_t fullScreenObserversOnce;
    dispatch_once(&fullScreenObserversOnce, ^{
        NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
        static int menuTrackingDepth = 0;
        [center addObserverForName:NSMenuDidBeginTrackingNotification
                            object:nil
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification *) {
                            if (++menuTrackingDepth == 1) {
                                if (auto *application = QCoreApplication::instance())
                                    application->setProperty("fovelleNativeMenuTracking", true);
                            }
                        }];
        [center addObserverForName:NSMenuDidEndTrackingNotification
                            object:nil
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification *) {
                            if (menuTrackingDepth > 0 && --menuTrackingDepth == 0) {
                                if (auto *application = QCoreApplication::instance())
                                    application->setProperty("fovelleNativeMenuTracking", false);
                            }
                        }];
        [NSWorkspace.sharedWorkspace.notificationCenter
                addObserverForName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                            object:nil
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification *) {
                            if (auto *application = QCoreApplication::instance()) {
                                const auto revision =
                                        application->property("fovelleAccessibilityDisplayRevision")
                                                .toUInt();
                                application->setProperty("fovelleAccessibilityDisplayRevision",
                                                         revision + 1);
                            }
                        }];
        [center addObserverForName:NSWindowWillEnterFullScreenNotification
                            object:nil
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification *notification) {
                            NSWindow *window = notification.object;
                            notifyFullScreenLifecycle(window, true);
                            objc_setAssociatedObject(window,
                                                     &FullScreenTransitionCompleteAssociationKey,
                                                     @NO, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                        }];
        [center addObserverForName:NSWindowDidEnterFullScreenNotification
                            object:nil
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification *notification) {
                            NSWindow *window = notification.object;
                            notifyFullScreenLifecycle(window, false);
                            objc_setAssociatedObject(window,
                                                     &FullScreenTransitionCompleteAssociationKey,
                                                     @YES, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                            NSNumber *pending = objc_getAssociatedObject(
                                    window, &FullScreenExitPendingAssociationKey);
                            if (pending.boolValue) {
                                objc_setAssociatedObject(window,
                                                         &FullScreenExitPendingAssociationKey, @NO,
                                                         OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                                // Let all did-enter observers finish before starting exit.
                                dispatch_async(dispatch_get_main_queue(), ^{
                                    if (window.styleMask & NSWindowStyleMaskFullScreen)
                                        [window toggleFullScreen:nil];
                                });
                            }
                        }];
        [center addObserverForName:NSWindowWillExitFullScreenNotification
                            object:nil
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification *notification) {
                            NSWindow *window = notification.object;
                            notifyFullScreenLifecycle(window, true);
                            objc_setAssociatedObject(window,
                                                     &FullScreenTransitionCompleteAssociationKey,
                                                     @NO, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                        }];
        [center addObserverForName:NSWindowDidExitFullScreenNotification
                            object:nil
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification *notification) {
                            NSWindow *window = notification.object;
                            objc_setAssociatedObject(window,
                                                     &FullScreenTransitionCompleteAssociationKey,
                                                     @NO, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                            objc_setAssociatedObject(window, &FullScreenExitPendingAssociationKey,
                                                     @NO, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                            // Qt also handles this notification and resets the native style
                            // mask. Complete our geometry handoff after all observers run,
                            // so a later Qt style update cannot grow the restored window.
                            dispatch_async(dispatch_get_main_queue(),
                                           ^{ notifyFullScreenLifecycle(window, false); });
                        }];
    });
}

void QVCocoaFunctions::registerWillPowerOffObserver(QObject &owner,
                                                    std::function<void()> onPowerOff)
{
    NSNotificationCenter *center = [[NSWorkspace sharedWorkspace] notificationCenter];
    id token =
            [center addObserverForName:NSWorkspaceWillPowerOffNotification
                                object:nil
                                 queue:[NSOperationQueue mainQueue]
                            usingBlock:^(__unused NSNotification *notification) { onPowerOff(); }];
    QObject::connect(&owner, &QObject::destroyed,
                     [center, token] { [center removeObserver:token]; });
}

bool QVCocoaFunctions::requestFullScreenExit(QWindow *window)
{
    if (!window)
        return false;

    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSWindow *nativeWindow = view.window;
    if (!nativeWindow)
        return false;

    const bool nativeFullScreen = nativeWindow.styleMask & NSWindowStyleMaskFullScreen;
    if (!nativeFullScreen && window->windowState() != Qt::WindowFullScreen)
        return false;

    NSNumber *transitionComplete =
            objc_getAssociatedObject(nativeWindow, &FullScreenTransitionCompleteAssociationKey);
    if (!transitionComplete && nativeFullScreen) {
        // Compatibility fallback for a native full-screen window created
        // before observer installation.
        [nativeWindow toggleFullScreen:nil];
        return true;
    }
    if (!transitionComplete.boolValue) {
        objc_setAssociatedObject(nativeWindow, &FullScreenExitPendingAssociationKey, @YES,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        return true;
    }

    // This is the same AppKit action used by Escape and by a native View →
    // Exit Full Screen menu item. QCocoaWindow observes the asynchronous
    // completion notification and publishes the final Qt state itself.
    [nativeWindow toggleFullScreen:nil];
    return true;
}

// Preserve native geometry when enabling full-size content; repeated calls
// also refresh the guarded lifecycle handler.
void QVCocoaFunctions::setFullSizeContentView(QWidget *window, const bool enable)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSWindow *nativeWindow = view.window;
    // Observe lifecycle only. Qt's delegate and AppKit own animation, frame
    // restoration and Space changes, as in qView; never install custom
    // animation selectors on Qt's shared native delegate class.
    const QPointer<QWidget> guardedWindow(window);
    FovelleFullScreenLifecycleHandler handler = ^(const bool transitioning) {
        if (!guardedWindow)
            return;
        QMetaObject::invokeMethod(guardedWindow.data(),
                                  transitioning ? "beginNativeFullScreenTransition"
                                                : "endNativeFullScreenTransition",
                                  Qt::DirectConnection);
    };
    objc_setAssociatedObject(nativeWindow, &FullScreenLifecycleHandlerAssociationKey, handler,
                             OBJC_ASSOCIATION_COPY_NONATOMIC);

    // Make sure the requested state isn't already in effect
    if (enable == (nativeWindow.styleMask & NSWindowStyleMaskFullSizeContentView))
        return;

    // Enable only if this Qt and macOS version combination is already using layer-backed view
    if (enable && !view.wantsLayer)
        return;

    // Changing the style mask causes the window to resize, so snapshot the original size
    NSRect originalFrame = nativeWindow.frame;

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    Qv::alterWindowFlags(window, [&](Qt::WindowFlags f) {
        return f.setFlag(Qt::ExpandedClientAreaHint, enable);
    });
#else
    if (enable)
        nativeWindow.styleMask |= NSWindowStyleMaskFullSizeContentView;
    else
        nativeWindow.styleMask &= ~NSWindowStyleMaskFullSizeContentView;
#endif

    // Restore original size after style mask change
    [nativeWindow setFrame:originalFrame display:YES];
}

bool QVCocoaFunctions::getTitlebarHidden(const QWidget *window)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    return window->windowFlags().testFlags(Qt::NoTitleBarBackgroundHint);
#else
    auto *view = reinterpret_cast<NSView *>(window->winId());
    return view.window.titleVisibility == NSWindowTitleHidden;
#endif
}

void QVCocoaFunctions::setTitlebarHidden(QWidget *window, const bool hide)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    Qv::alterWindowFlags(window, [&](Qt::WindowFlags f) {
        return f.setFlag(Qt::NoTitleBarBackgroundHint, hide);
    });
#else
    view.window.titlebarAppearsTransparent = hide;
#endif
    view.window.titleVisibility = hide ? NSWindowTitleHidden : NSWindowTitleVisible;
}

void QVCocoaFunctions::setWindowCollectionBehaviorManaged(QWidget *window)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
    view.window.collectionBehavior =
            (view.window.collectionBehavior | NSWindowCollectionBehaviorManaged)
            & ~(NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorStationary);
}

bool QVCocoaFunctions::attachWindowAbove(QWindow *child, QWindow *parent)
{
    if (!child || !parent || child == parent)
        return false;

    auto *childView = reinterpret_cast<NSView *>(child->winId());
    auto *parentView = reinterpret_cast<NSView *>(parent->winId());
    NSWindow *childWindow = childView.window;
    NSWindow *parentWindow = parentView.window;
    if (!childWindow || !parentWindow || childWindow == parentWindow)
        return false;

    // Removing a previous relationship is important when the user opens
    // Preferences from a different Fovelle window while it is already open.
    // AppKit then maintains the new child-above-parent ordering on subsequent
    // ordering operations involving either window.
    NSWindow *existingParent = childWindow.parentWindow;
    if (existingParent != parentWindow) {
        if (existingParent)
            [existingParent removeChildWindow:childWindow];
        [parentWindow addChildWindow:childWindow ordered:NSWindowAbove];
    }

    return childWindow.parentWindow == parentWindow;
}

bool QVCocoaFunctions::isWindowChildOf(const QWindow *child, const QWindow *parent)
{
    if (!child || !parent || child == parent)
        return false;

    auto *childView = reinterpret_cast<NSView *>(child->winId());
    auto *parentView = reinterpret_cast<NSView *>(parent->winId());
    NSWindow *childWindow = childView.window;
    NSWindow *parentWindow = parentView.window;
    return childWindow && parentWindow && childWindow != parentWindow
            && childWindow.parentWindow == parentWindow;
}

static NSAppearanceName closestStandardAppearanceName(NSAppearance *appearance)
{
    if (!appearance)
        return nil;

    NSArray *candidates = @[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ];
    return [appearance bestMatchFromAppearancesWithNames:candidates];
}

Qv::Theme QVCocoaFunctions::resolvedTheme(const Qv::Theme theme)
{
    if (theme != Qv::Theme::System)
        return theme;

    const QByteArray override = qgetenv("FOVELLE_SYSTEM_THEME").toLower();
    if (override == "dark")
        return Qv::Theme::Dark;
    if (override == "light")
        return Qv::Theme::Light;

    NSAppearance *appearance =
            NSApp ? NSApp.effectiveAppearance : [NSAppearance currentDrawingAppearance];
    if (!appearance)
        return Qv::Theme::Light;

    const NSAppearanceName match = closestStandardAppearanceName(appearance);
    return [match isEqualToString:NSAppearanceNameDarkAqua] ? Qv::Theme::Dark : Qv::Theme::Light;
}

void QVCocoaFunctions::setApplicationTheme(const Qv::Theme theme)
{
    const QByteArray systemOverride = qgetenv("FOVELLE_SYSTEM_THEME").toLower();
    const bool hasControlledSystemTheme =
            theme == Qv::Theme::System && (systemOverride == "light" || systemOverride == "dark");
    const bool followsSystem = theme == Qv::Theme::System && !hasControlledSystemTheme;
    const Qv::Theme effectiveTheme = followsSystem ? Qv::Theme::System : resolvedTheme(theme);

    NSAppearanceName requestedAppearanceName = nil;
    if (effectiveTheme == Qv::Theme::Light)
        requestedAppearanceName = NSAppearanceNameAqua;
    else if (effectiveTheme == Qv::Theme::Dark)
        requestedAppearanceName = NSAppearanceNameDarkAqua;

    // settingsUpdated() runs for every preference, not just Theme.  Avoid a
    // needless application-wide palette rebuild when the scheme is already
    // the requested one.
    NSAppearance *explicitAppearance = NSApp.appearance;
    if ((!requestedAppearanceName && !explicitAppearance)
        || (requestedAppearanceName &&
            [explicitAppearance.name isEqualToString:requestedAppearanceName]))
        return;

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    Qt::ColorScheme colorScheme = Qt::ColorScheme::Unknown;
    if (effectiveTheme == Qv::Theme::Light)
        colorScheme = Qt::ColorScheme::Light;
    else if (effectiveTheme == Qv::Theme::Dark)
        colorScheme = Qt::ColorScheme::Dark;

    // On Cocoa, Qt maps this public API to NSApp.appearance.  Its platform
    // theme observer then invalidates the cached system/role palettes and
    // sends ApplicationPaletteChange to every QWidget.
    QGuiApplication::styleHints()->setColorScheme(colorScheme);
#else
    NSApp.appearance =
            requestedAppearanceName ? [NSAppearance appearanceNamed:requestedAppearanceName] : nil;
#endif
}

void QVCocoaFunctions::setWindowTheme(const Qv::Theme theme, QWindow *window)
{
    if (!window)
        return;

    // Theme is application-wide.  Keep this compatibility entry point for
    // existing callers, but make every window inherit NSApp rather than
    // creating a second, potentially stale per-window appearance override.
    setApplicationTheme(theme);
    auto *view = reinterpret_cast<NSView *>(window->winId());
    [view.window setAppearance:nil];

    // AppKit can expose the window background while native fullscreen content
    // is handed back to Qt. Appearance inheritance does not set this color;
    // match the canvas even when its backing store/layers are not covering it.
    const QColor background = Qv::viewportBackgroundColor(resolvedTheme(theme));
    view.window.backgroundColor = [NSColor colorWithSRGBRed:background.redF()
                                                      green:background.greenF()
                                                       blue:background.blueF()
                                                      alpha:1.0];
}

QString QVCocoaFunctions::getWindowAppearanceName(const QWindow *window)
{
    if (!window)
        return { };

    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSString *name = closestStandardAppearanceName(view.window.effectiveAppearance);
    if ([name isEqualToString:NSAppearanceNameAqua])
        return QStringLiteral("Aqua");
    if ([name isEqualToString:NSAppearanceNameDarkAqua])
        return QStringLiteral("DarkAqua");
    return name ? QString::fromUtf8(name.UTF8String) : QString();
}

QString QVCocoaFunctions::getActiveModalWindowAppearanceName()
{
    NSString *name = closestStandardAppearanceName(NSApp.modalWindow.effectiveAppearance);
    if ([name isEqualToString:NSAppearanceNameAqua])
        return QStringLiteral("Aqua");
    if ([name isEqualToString:NSAppearanceNameDarkAqua])
        return QStringLiteral("DarkAqua");
    return name ? QString::fromUtf8(name.UTF8String) : QString();
}

void QVCocoaFunctions::configureSettingsToolbar(QWindow *window, QTabBar *categoryTabs)
{
    if (!window || !categoryTabs || categoryTabs->count() == 0)
        return;

    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSWindow *nativeWindow = view.window;
    if (!nativeWindow)
        return;

    auto *controller = static_cast<FovelleSettingsToolbarController *>(
            objc_getAssociatedObject(nativeWindow, &SettingsToolbarAssociationKey));
    if (controller) {
        [controller syncSelection:categoryTabs->currentIndex()];
        return;
    }

    controller = [[FovelleSettingsToolbarController alloc] initWithCategoryTabs:categoryTabs];
    auto *toolbar = [[NSToolbar alloc]
            initWithIdentifier:@"io.github.inostarlin-passion.Fovelle.settings.toolbar"];
    toolbar.delegate = controller;
    toolbar.allowsUserCustomization = NO;
    toolbar.autosavesConfiguration = NO;
    toolbar.allowsExtensionItems = NO;
    toolbar.visible = YES;

    nativeWindow.toolbarStyle = NSWindowToolbarStyleUnifiedCompact;
    nativeWindow.titleVisibility = NSWindowTitleHidden;
    nativeWindow.titlebarSeparatorStyle = NSTitlebarSeparatorStyleLine;
    nativeWindow.tabbingMode = NSWindowTabbingModeDisallowed;
    nativeWindow.toolbar = toolbar;
    [NSNotificationCenter.defaultCenter addObserver:controller
                                           selector:@selector(windowWillMove:)
                                               name:NSWindowWillMoveNotification
                                             object:nativeWindow];

    // Settings windows don't need Dock minimization or zooming; this also
    // produces the standard dimmed yellow/green controls used by Preview.
    [[nativeWindow standardWindowButton:NSWindowMiniaturizeButton] setEnabled:NO];
    [[nativeWindow standardWindowButton:NSWindowZoomButton] setEnabled:NO];

    objc_setAssociatedObject(nativeWindow, &SettingsToolbarAssociationKey, controller,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [toolbar release];
    [controller release];

    QPointer<QWindow> guardedWindow(window);
    QObject::connect(
            categoryTabs, &QTabBar::currentChanged, categoryTabs, [guardedWindow](const int index) {
                if (!guardedWindow)
                    return;
                auto *nativeView = reinterpret_cast<NSView *>(guardedWindow->winId());
                auto *toolbarController =
                        static_cast<FovelleSettingsToolbarController *>(objc_getAssociatedObject(
                                nativeView.window, &SettingsToolbarAssociationKey));
                [toolbarController syncSelection:index];
            });
    [static_cast<FovelleSettingsToolbarController *>(
            objc_getAssociatedObject(nativeWindow, &SettingsToolbarAssociationKey))
            syncSelection:categoryTabs->currentIndex()];
}

bool QVCocoaFunctions::hasNativeSettingsToolbar(const QWindow *window)
{
    if (!window)
        return false;

    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSToolbar *toolbar = view.window.toolbar;
    return toolbar &&
            [toolbar.identifier
                    isEqualToString:@"io.github.inostarlin-passion.Fovelle.settings.toolbar"]
            && view.window.toolbarStyle == NSWindowToolbarStyleUnifiedCompact;
}

int QVCocoaFunctions::getObscuredHeight(QWindow *window)
{
    if (!window)
        return 0;

    auto *view = reinterpret_cast<NSView *>(window->winId());

    if (view.window.titlebarAppearsTransparent)
        return 0;

    int visibleHeight = view.window.contentLayoutRect.size.height;
    int totalHeight = view.window.contentView.frame.size.height;

    return totalHeight - visibleHeight;
}

bool QVCocoaFunctions::startWindowDrag(QWindow *window)
{
    if ((NSEvent.pressedMouseButtons & 1) == 0)
        return false;
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    NSPoint startPoint = view.window.mouseLocationOutsideOfEventStream;
    NSEvent *event = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                        location:startPoint
                                   modifierFlags:0
                                       timestamp:0
                                    windowNumber:view.window.windowNumber
                                         context:nil
                                     eventNumber:0
                                      clickCount:1
                                        pressure:1];
    [view.window performWindowDragWithEvent:event];
    return true;
}

void QVCocoaFunctions::setWindowMenu(QMenu *menu, std::function<QString()> language)
{
    configuredMenuLanguage = std::move(language);
    NSMenu *nativeMenu = menu->toNSMenu();
    [nativeMenu addItemWithTitle:@"Minimize"
                          action:@selector(performMiniaturize:)
                   keyEquivalent:@"m"];

    [nativeMenu addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [[NSApplication sharedApplication] setWindowsMenu:nativeMenu];

    // AppKit augments this menu after windows are registered and again while
    // opening its nested Move & Resize / Full Screen Tile menus. Translate at
    // both lifecycle points, always starting from the native menu's titles.
    const auto localizeMenu = [menu]() { localizeNativeWindowMenu(menu->toNSMenu()); };
    QObject::connect(menu, &QMenu::aboutToShow, menu, localizeMenu);
    QTimer::singleShot(0, menu, localizeMenu);
}

QString QVCocoaFunctions::localizedWindowMenuTitle(const QString &sourceTitle,
                                                   const bool submenuTitle)
{
    QString tableKey = sourceTitle;
    if (sourceTitle == QStringLiteral("Quarters"))
        tableKey = submenuTitle ? QStringLiteral("Quarters_Header")
                                : QStringLiteral("Quarters_MenuItem");
    return appKitMenuCommandTranslation(sourceTitle, tableKey);
}

void QVCocoaFunctions::setAlternate(QMenu *menu, int index)
{
    NSMenu *nativeMenu = menu->toNSMenu();
    [[nativeMenu.itemArray objectAtIndex:index] setAlternate:true];
}

void QVCocoaFunctions::setDockRecents(const QStringList &recentPathsList)
{
    NSDocumentController *documentController = [NSDocumentController sharedDocumentController];

    [documentController clearRecentDocuments:nil];

    if (recentPathsList.length() == 0)
        return;

    // The dispatch_async wrapper is a workaround for the first document not getting added after a
    // call to clear the documents. We just introduce a slight processing delay which is enough to
    // fix it.
    const QStringList paths = recentPathsList;
    dispatch_async(dispatch_get_main_queue(), ^{
        for (int i = paths.size() - 1; i >= 0; i--) {
            const auto &path = paths[i];
            auto url = QUrl::fromLocalFile(path);
            [documentController noteNewRecentDocumentURL:url.toNSURL()];
        }
    });
}

QList<OpenWith::OpenWithItem> QVCocoaFunctions::getOpenWithItems(const QString &filePath,
                                                                 const bool loadIcons,
                                                                 const QString &defaultSuffix)
{
    auto fileUrl = QUrl(filePath);
    fileUrl.setScheme("file");

    NSString *utiType = nil;
    NSError *error = nil;
    BOOL success = [fileUrl.toNSURL() getResourceValue:&utiType
                                                forKey:NSURLTypeIdentifierKey
                                                 error:&error];

    if (!success) {
        NSLog(@"getResourceValue:forKey:error: returned error == %@", error);
        return QList<OpenWith::OpenWithItem>();
    }

    NSArray *supportedApplications =
            [(NSArray *)LSCopyAllRoleHandlersForContentType((CFStringRef)utiType, kLSRolesAll)
                    autorelease];
    NSString *defaultApplication =
            [(NSString *)LSCopyDefaultRoleHandlerForContentType((CFStringRef)utiType, kLSRolesAll)
                    autorelease];

    QList<OpenWith::OpenWithItem> listOfOpenWithItems;
    for (NSString *appId in supportedApplications) {
        if ([appId isEqualToString:@"io.github.inostarlin-passion.Fovelle"] ||
            [appId isEqualToString:@""])
            continue;

        OpenWith::OpenWithItem openWithItem;
        openWithItem.exec = "open";
        openWithItem.args.append({ "-b", QString::fromNSString(appId) });

        NSURL *appURL = [[NSWorkspace sharedWorkspace] URLForApplicationWithBundleIdentifier:appId];
        if (!appURL)
            continue;
        NSString *absolutePath = appURL.path;

        NSString *appName = [[NSFileManager defaultManager] displayNameAtPath:absolutePath];
        openWithItem.name = QString::fromNSString(appName);

        if (loadIcons) {
            QFileIconProvider fiProvider;
            QIcon icon = fiProvider.icon(QFileInfo(QString::fromNSString(absolutePath)));
            openWithItem.icon = cacheableIcon("application:" + QString::fromNSString(appId), icon);
        }

        // If the program is the default program, save it to add to the beginning after sorting
        if ([appId isEqualToString:defaultApplication]) {
            openWithItem.isDefault = true;
            openWithItem.name += defaultSuffix;
        }

        listOfOpenWithItems.append(openWithItem);
    }

    return listOfOpenWithItems;
}

namespace {
enum class DefaultViewer { Unknown, Fovelle, Other };

struct AssociationTarget
{
    QString extension;
    QString identifier;
    DefaultViewer viewer;
};

QList<AssociationTarget> associationTargets(const QStringList &extensions)
{
    QList<AssociationTarget> targets;
    QSet<QByteArray> seen;
    QHash<QString, DefaultViewer> viewers;
    NSString *bundleID = NSBundle.mainBundle.bundleIdentifier;
    for (const QString &extension : extensions) {
        const QByteArray normalized = normalizedExtension(extension.trimmed().toUtf8());
        if (normalized.isEmpty() || seen.contains(normalized))
            continue;
        seen.insert(normalized);

        UTType *type =
                [UTType typeWithFilenameExtension:QString::fromUtf8(normalized).toNSString()];
        const QString identifier = type ? QString::fromNSString(type.identifier) : QString();
        DefaultViewer viewer = viewers.value(identifier, DefaultViewer::Unknown);
        if (!identifier.isEmpty() && !viewers.contains(identifier)) {
            NSURL *url = [NSWorkspace.sharedWorkspace URLForApplicationToOpenContentType:type];
            NSString *handlerID = url ? [NSBundle bundleWithURL:url].bundleIdentifier : nil;
            if (handlerID.length && bundleID.length)
                viewer = [handlerID isEqualToString:bundleID] ? DefaultViewer::Fovelle
                                                              : DefaultViewer::Other;
            else if (!url && type.declared)
                viewer = DefaultViewer::Other;
            viewers.insert(identifier, viewer);
        }
        targets.append({ QString::fromUtf8(normalized), identifier, viewer });
    }
    return targets;
}

constexpr auto AssociationProgressProperty = "fovelleFileAssociationInProgress";

struct AssociationChange
{
    QList<QPair<QString, QStringList>> pending;
    QVCocoaFunctions::FileAssociationAttempt result;
    std::function<void(QVCocoaFunctions::FileAssociationAttempt)> completion;
    QVCocoaFunctions::FileAssociationRequest request;
    qsizetype next{ 0 };
};

void continueAssociation(const std::shared_ptr<AssociationChange> &change)
{
    if (change->result.cancelled || change->next == change->pending.size()) {
        if (auto *app = QCoreApplication::instance())
            app->setProperty(AssociationProgressProperty, false);
        change->completion(std::move(change->result));
        return;
    }

    const auto &target = change->pending.at(change->next++);
    const QStringList extensions = target.second;
    change->request(target.first, [change, extensions](QString reason, bool cancelled) {
        if (cancelled)
            change->result.cancelled = true;
        else if (!reason.isEmpty())
            change->result.failures.append(extensions.join(", ") + ": " + reason);
        continueAssociation(change);
    });
}

void requestDefaultViewer(const QString &identifier, std::function<void(QString, bool)> completion)
{
    @autoreleasepool {
        UTType *type = [UTType typeWithIdentifier:identifier.toNSString()];
        [NSWorkspace.sharedWorkspace
                setDefaultApplicationAtURL:NSBundle.mainBundle.bundleURL
                         toOpenContentType:type
                         completionHandler:^(NSError *error) {
                             const bool cancelled = error
                                     && (([error.domain isEqualToString:NSCocoaErrorDomain]
                                          && error.code == NSUserCancelledError)
                                         || ([error.domain isEqualToString:NSOSStatusErrorDomain]
                                             && error.code == userCanceledErr));
                             const QString reason = error
                                     ? QString::fromNSString(error.localizedDescription)
                                     : QString();
                             dispatch_async(dispatch_get_main_queue(),
                                            ^{ completion(reason, cancelled); });
                         }];
    }
}
} // namespace

QVCocoaFunctions::FileAssociationState QVCocoaFunctions::FileAssociationStatus::state() const
{
    if (associated && other)
        return FileAssociationState::Partial;
    if (unknown || (!associated && !other))
        return FileAssociationState::Unknown;
    return associated ? FileAssociationState::All : FileAssociationState::None;
}

QVCocoaFunctions::FileAssociationStatus
QVCocoaFunctions::readFileAssociations(const QStringList &extensions)
{
    @autoreleasepool {
        FileAssociationStatus status;
        for (const auto &target : associationTargets(extensions)) {
            switch (target.viewer) {
            case DefaultViewer::Fovelle:
                ++status.associated;
                break;
            case DefaultViewer::Other:
                ++status.other;
                break;
            case DefaultViewer::Unknown:
                ++status.unknown;
                break;
            }
        }
        return status;
    }
}

bool QVCocoaFunctions::isChangingFileAssociations()
{
    const auto *app = QCoreApplication::instance();
    return app && app->property(AssociationProgressProperty).toBool();
}

void QVCocoaFunctions::associateAllSupportedFormats(
        const QStringList &extensions, std::function<void(FileAssociationAttempt)> completion,
        FileAssociationRequest request)
{
    auto *app = QCoreApplication::instance();
    if (!app || isChangingFileAssociations())
        return;

    @autoreleasepool {
        auto change = std::make_shared<AssociationChange>();
        change->completion = std::move(completion);
        const bool canRequest = request || NSBundle.mainBundle.bundleIdentifier.length;
        change->request = request ? std::move(request) : requestDefaultViewer;
        QMap<QString, QStringList> missing;
        for (const auto &target : associationTargets(extensions)) {
            if (target.viewer == DefaultViewer::Fovelle)
                continue;
            if (target.identifier.isEmpty() || !canRequest)
                change->result.failures.append(target.extension);
            else
                missing[target.identifier].append(target.extension);
        }
        for (auto entry = missing.cbegin(); entry != missing.cend(); ++entry)
            change->pending.append({ entry.key(), entry.value() });
        app->setProperty(AssociationProgressProperty, true);
        continueAssociation(change);
    }
}

bool QVCocoaFunctions::increaseSettingsContrast()
{
    return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast;
}

QImage QVCocoaFunctions::settingsSwitchImage(const QWindow *window, bool checked, bool enabled,
                                             qreal dpr)
{
    @autoreleasepool {
        auto *control = [[[NSSwitch alloc] initWithFrame:NSZeroRect] autorelease];
        control.controlSize = NSControlSizeMini;
        control.state = checked ? NSControlStateValueOn : NSControlStateValueOff;
        control.enabled = enabled;
        auto *view = window ? reinterpret_cast<NSView *>(window->winId()) : nil;
        control.appearance = view.window.effectiveAppearance ?: NSApp.effectiveAppearance;
        const NSSize size = control.fittingSize;
        control.frame = NSMakeRect(0, 0, size.width, size.height);
        const auto draw = ^{
            auto *bitmap =
                    [[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                             pixelsWide:qCeil(size.width * dpr)
                                                             pixelsHigh:qCeil(size.height * dpr)
                                                          bitsPerSample:8
                                                        samplesPerPixel:4
                                                               hasAlpha:YES
                                                               isPlanar:NO
                                                         colorSpaceName:NSDeviceRGBColorSpace
                                                            bytesPerRow:0
                                                           bitsPerPixel:0] autorelease];
            bitmap.size = size;
            [control cacheDisplayInRect:control.bounds toBitmapImageRep:bitmap];
            QImage image = imageFromCGImage(bitmap.CGImage);
            image.setDevicePixelRatio(dpr);
            return image;
        };
        __block QImage result;
        [control.effectiveAppearance performAsCurrentDrawingAppearance:^{ result = draw(); }];
        return result;
    }
}

QByteArray QVCocoaFunctions::getIccProfileForWindow(const QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    NSColorSpace *nsColorSpace = view.window.colorSpace;
    if (nsColorSpace) {
        NSData *iccProfileData = nsColorSpace.ICCProfileData;
        if (iccProfileData) {
            return QByteArray::fromNSData(iccProfileData);
        }
    }
    return { };
}

void Qv::alterWindowFlags(QWidget *window,
                          std::function<Qt::WindowFlags(Qt::WindowFlags)> alterFlags)
{
    const Qt::WindowFlags newFlags = alterFlags(window->windowFlags());
    window->overrideWindowFlags(newFlags);
    window->windowHandle()->setFlags(newFlags);
}
