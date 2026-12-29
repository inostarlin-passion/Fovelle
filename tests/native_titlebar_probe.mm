#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#include <QMenu>
#include <QWindow>
#include "native_titlebar_probe.h"

@interface FovelleTestFullScreenObserver : NSObject {
@public
    int entries;
    int exits;
}
- (void)didEnter:(NSNotification *)notification;
- (void)didExit:(NSNotification *)notification;
@end

@implementation FovelleTestFullScreenObserver
- (void)didEnter:(NSNotification *)notification
{
    Q_UNUSED(notification);
    ++entries;
}
- (void)didExit:(NSNotification *)notification
{
    Q_UNUSED(notification);
    ++exits;
}
- (void)dealloc
{
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [super dealloc];
}
@end

bool nativeTracksContextMenu(QMenu *menu, const std::function<void()> &open)
{
    NSMenu *native = menu->toNSMenu();
    bool shown = false;
    const auto observer =
            QObject::connect(menu, &QMenu::aboutToShow, menu, [&shown] { shown = true; });
    // Let AppKit enter its tracking loop before asking it to dismiss the menu.
    NSTimer *dismiss = [NSTimer timerWithTimeInterval:0.1
                                              repeats:YES
                                                block:^(__unused NSTimer *timer) {
                                                    [native cancelTrackingWithoutAnimation];
                                                }];
    [NSRunLoop.mainRunLoop addTimer:dismiss forMode:NSEventTrackingRunLoopMode];
    open();
    [dismiss invalidate];
    QObject::disconnect(observer);
    return shown;
}

NativeTitlebarSnapshot nativeTitlebarSnapshot(QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    NSWindow *nativeWindow = view.window;
    if (!nativeWindow)
        return { false, 0, 0 };
    static char observerKey;
    FovelleTestFullScreenObserver *observer = objc_getAssociatedObject(nativeWindow, &observerKey);
    if (!observer) {
        observer = [[FovelleTestFullScreenObserver alloc] init];
        NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
        [center addObserver:observer
                   selector:@selector(didEnter:)
                       name:NSWindowDidEnterFullScreenNotification
                     object:nativeWindow];
        [center addObserver:observer
                   selector:@selector(didExit:)
                       name:NSWindowDidExitFullScreenNotification
                     object:nativeWindow];
        objc_setAssociatedObject(nativeWindow, &observerKey, observer,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        [observer release];
    }
    // Read AppKit independently of the production Qt flag getter. The
    // notifications prevent Qt's requested state from ending sampling early.
    const bool hidden = nativeWindow.titleVisibility == NSWindowTitleHidden
            && nativeWindow.titlebarAppearsTransparent &&
            [nativeWindow standardWindowButton:NSWindowCloseButton].hidden;
    return { hidden, observer->entries, observer->exits };
}

QSize nativeWindowContentSize(QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    const NSSize size = view.window.contentView.bounds.size;
    return QSize(qRound(size.width), qRound(size.height));
}

bool nativeWindowHasFixedContentSize(QWindow *window, const QSize &size)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    const NSSize expected = NSMakeSize(size.width(), size.height());
    return NSEqualSizes(view.window.contentMinSize, expected)
            && NSEqualSizes(view.window.contentMaxSize, expected);
}

QRect nativeWindowFrame(QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    if (!view.window)
        return { };
    const NSRect frame = view.window.frame;
    const CGFloat desktopTop = NSMaxY(NSScreen.screens.firstObject.frame);
    return QRect(qRound(NSMinX(frame)), qRound(desktopTop - NSMaxY(frame)), qRound(NSWidth(frame)),
                 qRound(NSHeight(frame)));
}

QRect nativeAttachedSheetFrame(QWindow *window)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSWindow *sheet = view.window.attachedSheet;
    if (!sheet.visible)
        return { };
    const NSRect frame = sheet.frame;
    const CGFloat desktopTop = NSMaxY(NSScreen.screens.firstObject.frame);
    return QRect(qRound(NSMinX(frame)), qRound(desktopTop - NSMaxY(frame)), qRound(NSWidth(frame)),
                 qRound(NSHeight(frame)));
}

bool nativeAcceptAlert(QWindow *window)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSWindow *alertWindow = view.window.attachedSheet ?: NSApp.modalWindow;
    if (alertWindow == view.window)
        return false;
    NSButtonCell *button = alertWindow.defaultButtonCell;
    if (!button)
        return false;
    [button performClick:button.controlView];
    return true;
}

int nativeWindowNumber(QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    return static_cast<int>(view.window.windowNumber);
}

QStringList nativeSettingsPaneLabels(QWindow *window)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSToolbar *toolbar = view.window.toolbar;
    if (![toolbar.delegate respondsToSelector:@selector(toolbarSelectableItemIdentifiers:)])
        return { };
    NSArray *selectable = [toolbar.delegate toolbarSelectableItemIdentifiers:toolbar];
    QStringList labels;
    for (NSToolbarItem *item in toolbar.visibleItems) {
        if (!item.image || !item.enabled || ![selectable containsObject:item.itemIdentifier])
            return { };
        labels.append(QString::fromNSString(item.label));
    }
    return labels;
}

int nativeSelectedSettingsPane(QWindow *window)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSToolbar *toolbar = view.window.toolbar;
    int index = 0;
    for (NSToolbarItem *item in toolbar.visibleItems) {
        if ([item.itemIdentifier isEqualToString:toolbar.selectedItemIdentifier] &&
            [item.label isEqualToString:view.window.title])
            return index;
        ++index;
    }
    return -1;
}

bool nativeSelectSettingsPane(QWindow *window, int pane)
{
    auto *view = reinterpret_cast<NSView *>(window->winId());
    NSArray<NSToolbarItem *> *items = view.window.toolbar.visibleItems;
    if (pane < 0 || static_cast<NSUInteger>(pane) >= items.count)
        return false;
    NSToolbarItem *item = items[pane];
    return item.enabled && [NSApp sendAction:item.action to:item.target from:item];
}

void nativeActivateTestWindow(QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    [NSApp activate];
    [view.window makeKeyAndOrderFront:nil];
}

NativeNavigationArtwork nativeNavigationArtwork(QWindow *window, const bool previous)
{
    const NSView *view = reinterpret_cast<NSView *>(window->winId());
    const auto color = [](CGColorRef value) {
        if (!value || CGColorGetNumberOfComponents(value) != 4)
            return QColor();
        const CGFloat *rgba = CGColorGetComponents(value);
        return QColor::fromRgbF(rgba[0], rgba[1], rgba[2], rgba[3]).toRgb();
    };
    for (CALayer *overlay in view.layer.sublayers) {
        for (CALayer *button in overlay.sublayers) {
            if (button.hidden || button.sublayers.count != 2
                || (CGRectGetMidX(button.frame) < CGRectGetMidX(overlay.bounds)) != previous)
                continue;
            CALayer *tile = button.sublayers[0];
            CALayer *chevron = button.sublayers[1];
            if (![tile isKindOfClass:CAShapeLayer.class]
                || ![chevron isKindOfClass:CAShapeLayer.class])
                continue;
            CAShapeLayer *shape = static_cast<CAShapeLayer *>(chevron);
            if (!shape.path)
                continue;
            // For both directions the last point is on the side opposite the tip.
            const bool pointsLeft =
                    CGPathGetCurrentPoint(shape.path).x > CGRectGetMidX(shape.bounds);
            return { !overlay.hidden && !tile.hidden && !shape.hidden,
                     static_cast<bool>(button.allowsGroupOpacity),
                     pointsLeft,
                     button.opacity,
                     color(static_cast<CAShapeLayer *>(tile).fillColor),
                     color(shape.strokeColor) };
        }
    }
    return { };
}

NativeNavigationArtwork sampleNavigationGroupOpacity(QWindow *window, bool enabled)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    view.wantsLayer = YES;
    CALayer *overlay = [CALayer layer];
    overlay.frame = CGRectMake(0, 0, 100, 100);
    CALayer *button = [CALayer layer];
    button.frame = CGRectMake(70, 40, 20, 20);
    button.allowsGroupOpacity = enabled ? YES : NO;
    CAShapeLayer *chevron = [CAShapeLayer layer];
    CGMutablePathRef path = CGPathCreateMutable();
    CGPathMoveToPoint(path, nullptr, 5, 5);
    CGPathAddLineToPoint(path, nullptr, 15, 10);
    chevron.path = path;
    CGPathRelease(path);
    [button addSublayer:[CAShapeLayer layer]];
    [button addSublayer:chevron];
    [overlay addSublayer:button];
    [view.layer addSublayer:overlay];
    const auto artwork = nativeNavigationArtwork(window, false);
    [overlay removeFromSuperlayer];
    return artwork;
}

NativeFullScreenPresentation nativeFullScreenPresentation(QWindow *window, bool refreshTransaction)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    NSWindow *real = view.window;
    if (!real)
        return { };
    // Discover the visible auxiliary proxy by public AppKit properties. Do
    // not consult production association keys or its NSAnimation progress.
    for (NSWindow *candidate in NSApp.windows) {
        if (candidate == real || !candidate.visible || !candidate.ignoresMouseEvents
            || candidate.level != real.level + 1
            || !(candidate.collectionBehavior & NSWindowCollectionBehaviorFullScreenAuxiliary))
            continue;
        CALayer *layer = candidate.contentView.layer.sublayers.firstObject;
        // Presentation values are cached for the current CA transaction.
        // End the sampling transaction so reads during a deliberately paused
        // AppKit run loop use a fresh media time; this dispatches no UI events.
        // Paint-budget observers must not commit transactions from inside
        // paint delivery. Motion sampling explicitly requests a fresh clock.
        if (refreshTransaction)
            [CATransaction flush];
        CALayer *presentation = layer.presentationLayer;
        // Once the explicit trajectory is removed, a presentation tree may
        // disappear even though the proxy still covers the real window.
        // Sample its committed endpoint then; never use the model tree as
        // a substitute while animations are running.
        if (layer.animationKeys.count == 0)
            presentation = layer;
        CALayer *image = presentation.sublayers.firstObject;
        CALayer *modelImage = layer.sublayers.firstObject;
        if (!presentation || !image || !modelImage.contents)
            continue;
        const auto rect = [](CGRect r) {
            return QRectF(r.origin.x, r.origin.y, r.size.width, r.size.height);
        };
        return { true, rect(presentation.frame), rect(image.frame),
                 layer.animationKeys.count != 0 };
    }
    return { };
}

NativeFullScreenImageSnapshot nativeFullScreenImageSnapshot(QWindow *window)
{
    NSWindow *real = reinterpret_cast<NSView *>(window->winId()).window;
    for (NSWindow *candidate in NSApp.windows) {
        if (candidate == real || !candidate.visible || !candidate.ignoresMouseEvents
            || candidate.level != real.level + 1
            || !(candidate.collectionBehavior & NSWindowCollectionBehaviorFullScreenAuxiliary))
            continue;
        CALayer *image = candidate.contentView.layer.sublayers.firstObject.sublayers.firstObject;
        CGImageRef contents = reinterpret_cast<CGImageRef>(image.contents);
        if (!contents || CGRectIsEmpty(image.frame))
            continue;
        NativeFullScreenImageSnapshot result;
        result.active = true;
        result.sourceSize = QSize(CGImageGetWidth(contents), CGImageGetHeight(contents));
        result.orientedSize = QSizeF(image.frame.size.width, image.frame.size.height);
        result.sourcePreview = QImage(32, 32, QImage::Format_RGBA8888_Premultiplied);
        result.orientedPreview = QImage(32, 32, QImage::Format_RGBA8888_Premultiplied);
        const auto context = [contents](QImage &target) {
            target.fill(Qt::transparent);
            return CGBitmapContextCreate(target.bits(), target.width(), target.height(), 8,
                                         target.bytesPerLine(), CGImageGetColorSpace(contents),
                                         kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        };
        CGContextRef raw = context(result.sourcePreview);
        if (!raw)
            return { };
        CGContextSetInterpolationQuality(raw, kCGInterpolationNone);
        CGContextDrawImage(raw, CGRectMake(0, 0, 32, 32), contents);
        CGContextRelease(raw);

        // Preserve the actual model bounds, contents gravity and transform;
        // translate only the frame origin so the entire image is in the oracle.
        CALayer *root = [CALayer layer];
        root.bounds = CGRectMake(0, 0, image.frame.size.width, image.frame.size.height);
        CALayer *copy = [CALayer layer];
        copy.contents = image.contents;
        copy.contentsGravity = image.contentsGravity;
        copy.bounds = image.bounds;
        copy.anchorPoint = image.anchorPoint;
        copy.transform = image.transform;
        copy.position = CGPointMake(image.position.x - image.frame.origin.x,
                                    image.position.y - image.frame.origin.y);
        [root addSublayer:copy];
        CGContextRef oriented = context(result.orientedPreview);
        if (!oriented)
            return { };
        CGContextScaleCTM(oriented, 32.0 / image.frame.size.width, 32.0 / image.frame.size.height);
        [root renderInContext:oriented];
        CGContextRelease(oriented);
        return result;
    }
    return { };
}

bool nativeFullScreenUsesSystemAnimation(QWindow *window)
{
    NSWindow *native = reinterpret_cast<NSView *>(window->winId()).window;
    return native && native.alphaValue == 1.0
            && ![native.delegate
                    respondsToSelector:@selector(customWindowsToEnterFullScreenForWindow:)]
            && ![native.delegate
                    respondsToSelector:@selector(customWindowsToExitFullScreenForWindow:)];
}

void nativeToggleFullScreen(QWindow *window)
{
    [reinterpret_cast<NSView *>(window->winId()).window toggleFullScreen:nil];
}

NativeSDRBindings nativeSDRBindings(QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    for (CALayer *container in view.layer.sublayers) {
        if (!container.masksToBounds || container.hidden)
            continue;
        for (CALayer *image in container.sublayers) {
            if (image.hidden || image.sublayers.count == 0)
                continue;
            NativeSDRBindings result;
            for (CALayer *tile in image.sublayers) {
                result.contents.append(reinterpret_cast<quintptr>(tile.contents));
                if (!tile.hidden && tile.contents)
                    result.visibleFilters.append(QString::fromNSString(tile.minificationFilter));
            }
            if (!result.visibleFilters.isEmpty())
                return result;
        }
    }
    return { };
}

NativeSDRLayerGeometry nativeSDRLayerGeometry(QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    CALayer *root = view.layer;
    for (CALayer *container in root.sublayers) {
        if (!container.masksToBounds || container.hidden || container.opacity < 0.99)
            continue;
        for (CALayer *image in container.sublayers) {
            if (image.hidden || image.opacity < 0.99 || image.sublayers.count == 0)
                continue;
            bool hasPixels = false;
            for (CALayer *tile in image.sublayers)
                hasPixels |= tile.contents
                        && CFGetTypeID((CFTypeRef)tile.contents) == CGImageGetTypeID();
            if (!hasPixels)
                continue;
            const auto qtRect = [root, view](CGRect r) {
                return QRectF(r.origin.x,
                              root.geometryFlipped ? r.origin.y
                                                   : view.bounds.size.height - CGRectGetMaxY(r),
                              r.size.width, r.size.height);
            };
            CALayer *background = container.sublayers.firstObject;
            // Rasterize actual CGImage tiles and background at the native
            // viewport's bottom. This is an offscreen layer oracle, not FPS.
            QImage band(qRound(container.bounds.size.width), 8,
                        QImage::Format_RGBA8888_Premultiplied);
            band.fill(Qt::transparent);
            CGColorSpaceRef color = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CGContextRef context = CGBitmapContextCreate(
                    band.bits(), band.width(), band.height(), 8, band.bytesPerLine(), color,
                    kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
            CGColorSpaceRelease(color);
            if (context) {
                CGContextSetInterpolationQuality(context, kCGInterpolationNone);
                // renderInContext raster rows start at the layer's visual top.
                // Select the last eight rows, including a restored titlebar inset.
                CGContextTranslateCTM(context, 0, 8 - container.bounds.size.height);
                [container renderInContext:context];
                CGContextRelease(context);
            }
            CALayer *tile = image.sublayers.lastObject;
            return { true,
                     qtRect([container convertRect:container.bounds toLayer:root]),
                     qtRect([image convertRect:image.bounds toLayer:root]),
                     qtRect([background convertRect:background.bounds toLayer:root]),
                     band,
                     QString::fromNSString(tile.minificationFilter),
                     QString::fromNSString(tile.magnificationFilter) };
        }
    }
    return { };
}

@interface FovelleResizeProbe : NSObject {
@public
    std::function<void()> *callback;
}
- (void)didResize:(NSNotification *)notification;
@end
@implementation FovelleResizeProbe
- (void)didResize:(NSNotification *)notification
{
    Q_UNUSED(notification);
    if (callback && *callback)
        (*callback)();
}
- (void)dealloc
{
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    delete callback;
    [super dealloc];
}
@end
void nativeSetResizeProbe(QWindow *window, std::function<void()> callback)
{
    NSWindow *native = reinterpret_cast<NSView *>(window->winId()).window;
    static char key;
    FovelleResizeProbe *probe = objc_getAssociatedObject(native, &key);
    if (!probe) {
        probe = [[FovelleResizeProbe alloc] init];
        probe->callback = new std::function<void()>;
        [[NSNotificationCenter defaultCenter] addObserver:probe
                                                 selector:@selector(didResize:)
                                                     name:NSWindowDidResizeNotification
                                                   object:native];
        objc_setAssociatedObject(native, &key, probe, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        [probe release];
    }
    *probe->callback = std::move(callback);
}

NativeHDRLayerGeometry nativeHDRLayerGeometry(QWindow *window, const QRectF &expectedImage)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    CALayer *root = view.layer;
    for (CALayer *container in root.sublayers) {
        if (!container.masksToBounds || container.hidden || container.opacity < 0.99)
            continue;
        for (CALayer *image in container.sublayers) {
            if (image.hidden || image.opacity < 0.99 || !image.contents
                || CFGetTypeID((CFTypeRef)image.contents) != CGImageGetTypeID())
                continue;
            CGImageRef pixels = (CGImageRef)image.contents;
            if (CGImageGetBitsPerComponent(pixels) != 16
                || !(CGImageGetBitmapInfo(pixels) & kCGBitmapFloatComponents))
                continue;
            const auto qtRect = [root, view](CGRect r) {
                return QRectF(r.origin.x,
                              root.geometryFlipped ? r.origin.y
                                                   : view.bounds.size.height - CGRectGetMaxY(r),
                              r.size.width, r.size.height);
            };
            const QRectF actualImage = qtRect([image convertRect:image.bounds toLayer:root]);
            const QRectF viewport = qtRect([container convertRect:container.bounds toLayer:root]);
            CALayer *background = container.sublayers.firstObject;
            // Rasterize actual HDR pixels with the observed model transform.
            // Using the same color conversion for both strips avoids comparing
            // an attached EDR subtree with an unattached layer's tone mapping.
            const auto band = [container, image, background](CGAffineTransform transform) {
                QImage result(qRound(container.bounds.size.width), 8,
                              QImage::Format_RGBA8888_Premultiplied);
                result.fill(Qt::transparent);
                CGColorSpaceRef color = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                CGContextRef context = CGBitmapContextCreate(
                        result.bits(), result.width(), result.height(), 8, result.bytesPerLine(),
                        color, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
                CGColorSpaceRelease(color);
                if (!context)
                    return QImage();
                if (background.backgroundColor) {
                    CGContextSetFillColorWithColor(context, background.backgroundColor);
                    CGContextFillRect(context, CGRectMake(0, 0, result.width(), 8));
                }
                CGContextTranslateCTM(context, 0, 8 - container.bounds.size.height);
                CGContextConcatCTM(context, transform);
                CGContextDrawImage(context, image.bounds, (CGImageRef)image.contents);
                CGContextRelease(context);
                return result;
            };
            const CGRect actual = [image convertRect:image.bounds toLayer:container];
            const qreal targetY = root.geometryFlipped ? expectedImage.top() - viewport.top()
                                                       : viewport.bottom() - expectedImage.bottom();
            const CGFloat sx = expectedImage.width() / actual.size.width;
            const CGFloat sy = expectedImage.height() / actual.size.height;
            const CGAffineTransform normalize = CGAffineTransformMake(
                    sx, 0, 0, sy, expectedImage.left() - viewport.left() - actual.origin.x * sx,
                    targetY - actual.origin.y * sy);
            const CGAffineTransform expectedTransform =
                    CGAffineTransformConcat(image.affineTransform, normalize);
            return { true,
                     viewport,
                     actualImage,
                     qtRect([background convertRect:background.bounds toLayer:root]),
                     band(image.affineTransform),
                     band(expectedTransform) };
        }
    }
    return { };
}

QColor nativeWindowBackground(QWindow *window)
{
    NSColor *color = [reinterpret_cast<NSView *>(window->winId()).window.backgroundColor
            colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    return color ? QColor::fromRgbF(color.redComponent, color.greenComponent, color.blueComponent,
                                    color.alphaComponent)
                 : QColor();
}

void nativeSetContentHidden(QWindow *window, bool hidden)
{
    reinterpret_cast<NSView *>(window->winId()).window.contentView.hidden = hidden;
    [CATransaction flush];
}

NativeHDRSurfaceData nativeHDRSurfaceData(QWindow *window)
{
    NSView *view = reinterpret_cast<NSView *>(window->winId());
    CALayer *surfaceLayer = nil;
    const auto find = [&surfaceLayer](auto &&self, CALayer *layer) -> CGImageRef {
        if (layer.contents && CFGetTypeID((CFTypeRef)layer.contents) == CGImageGetTypeID()) {
            CGImageRef image = (CGImageRef)layer.contents;
            if (CGImageGetBitsPerComponent(image) == 16
                && (CGImageGetBitmapInfo(image) & kCGBitmapFloatComponents)) {
                surfaceLayer = layer;
                return image;
            }
        }
        for (CALayer *child in layer.sublayers)
            if (CGImageRef image = self(self, child))
                return image;
        return nullptr;
    };
    CGImageRef image = find(find, view.layer);
    if (!image)
        return { };
    CFDataRef bytes = CGDataProviderCopyData(CGImageGetDataProvider(image));
    if (!bytes)
        return { };
    NativeHDRSurfaceData result;
    result.identity = reinterpret_cast<quintptr>(image);
    if (@available(macOS 15.0, *))
        result.contentHeadroom = CGImageGetContentHeadroom(image);
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (@available(macOS 26.0, *))
        result.layerHeadroom = surfaceLayer.contentsHeadroom;
#endif
    result.pixels = QByteArray(reinterpret_cast<const char *>(CFDataGetBytePtr(bytes)),
                               CFDataGetLength(bytes));
    CFRelease(bytes);
    return result;
}

NativeComparisonGuide nativeComparisonGuide(QWindow *window)
{
    const auto *view = reinterpret_cast<NSView *>(window->winId());
    CALayer *root = view.layer;
    for (CALayer *layer in root.sublayers) {
        if (![layer.name isEqualToString:@"fovelle.comparison.divider"] || layer.hidden)
            continue;
        const CGRect frame = layer.frame;
        NativeComparisonGuide result;
        result.frame = QRectF(frame.origin.x, frame.origin.y, frame.size.width, frame.size.height);
        result.aboveOverlappingLayers = true;
        for (CALayer *other in root.sublayers) {
            if (other == layer || other.hidden || !CGRectIntersectsRect(frame, other.frame))
                continue;
            ++result.overlappingLayers;
            result.aboveOverlappingLayers &= layer.zPosition > other.zPosition;
        }
        return result;
    }
    return { };
}
