#include "cocoametalrenderer.h"
#include "imagedecoding.h"
#include "cocoahdr.h"
#include "cocoaimagerendering_p.h"
#include "cocoaimageutils_p.h"
#include "cocoawindow.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QPainter>
#include <QPointer>
#include <QScopeGuard>
#include <QThread>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

using namespace CocoaImageInternal;

static void releaseNativeImageProvider(void *info, __unused const void *data, __unused size_t size)
{
    delete static_cast<QImage *>(info);
}

static CGImageRef createNativeImageCGImage(const QImage &source)
{
    if (source.isNull())
        return nullptr;

    auto *image = new QImage(source.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
    if (image->isNull()) {
        delete image;
        return nullptr;
    }

    const size_t dataSize =
            static_cast<size_t>(image->bytesPerLine()) * static_cast<size_t>(image->height());
    CGDataProviderRef provider = CGDataProviderCreateWithData(image, image->constBits(), dataSize,
                                                              releaseNativeImageProvider);
    if (!provider) {
        delete image;
        return nullptr;
    }

    CGColorSpaceRef colorSpace = nullptr;
    const QByteArray iccProfile = image->colorSpace().iccProfile();
    if (!iccProfile.isEmpty()) {
        CFDataRef profileData = CFDataCreate(
                kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(iccProfile.constData()),
                iccProfile.size());
        if (profileData) {
            colorSpace = CGColorSpaceCreateWithICCData(profileData);
            CFRelease(profileData);
        }
    }
    // An untagged QImage is displayed by Qt as sRGB. Keep the native image
    // in that same explicit space instead of letting the active display choose
    // the meaning of otherwise identical RGB component values.
    if (!colorSpace)
        colorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!colorSpace) {
        CGDataProviderRelease(provider);
        return nullptr;
    }
    CGImageRef result =
            CGImageCreate(static_cast<size_t>(image->width()), static_cast<size_t>(image->height()),
                          8, 32, static_cast<size_t>(image->bytesPerLine()), colorSpace,
                          kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big, provider,
                          nullptr, true, kCGRenderingIntentDefault);
    CGColorSpaceRelease(colorSpace);
    CGDataProviderRelease(provider);
    return result;
}

@interface QVHDRPresentationState : NSObject {
@public
    NSUInteger generation;
    BOOL firstFrameSubmitted;
    BOOL firstFramePresented;
    BOOL hdrPreparationInFlight;
    BOOL hdrPrepared;
    CAMetalLayer *metalLayer;
    CAMetalDisplayLink *displayLink;
}

- (instancetype)initWithMetalLayer:(CAMetalLayer *)layer;
- (void)resetForImage;
- (void)setMetalLayer:(CAMetalLayer *)layer;
- (void)setMetalDisplayLink:(CAMetalDisplayLink *)link;
- (void)invalidate;
@end

@implementation QVHDRPresentationState

- (instancetype)initWithMetalLayer:(CAMetalLayer *)layer
{
    self = [super init];
    if (self)
        metalLayer = [layer retain];
    return self;
}

- (void)resetForImage
{
    ++generation;
    firstFrameSubmitted = NO;
    firstFramePresented = NO;
    hdrPreparationInFlight = NO;
    hdrPrepared = NO;
}

- (void)setMetalLayer:(CAMetalLayer *)layer
{
    [metalLayer release];
    metalLayer = [layer retain];
}

- (void)setMetalDisplayLink:(CAMetalDisplayLink *)link
{
    if (displayLink == link)
        return;
    [displayLink release];
    displayLink = [link retain];
}

- (void)invalidate
{
    [self resetForImage];
    [self setMetalDisplayLink:nil];
    [metalLayer release];
    metalLayer = nil;
}

- (void)dealloc
{
    [metalLayer release];
    [displayLink release];
    [super dealloc];
}

@end

@interface QVHDRDisplayLinkDelegate : NSObject <CAMetalDisplayLinkDelegate> {
    void (^updateHandler)(CAMetalDisplayLinkUpdate *update);
}

- (instancetype)initWithUpdateHandler:(void (^)(CAMetalDisplayLinkUpdate *update))handler;
- (void)invalidate;
@end

@implementation QVHDRDisplayLinkDelegate

- (instancetype)initWithUpdateHandler:(void (^)(CAMetalDisplayLinkUpdate *update))handler
{
    self = [super init];
    if (self)
        updateHandler = [handler copy];
    return self;
}

- (void)metalDisplayLink:(CAMetalDisplayLink *)link needsUpdate:(CAMetalDisplayLinkUpdate *)update
{
    Q_UNUSED(link);
    if (updateHandler)
        updateHandler(update);
}

- (void)invalidate
{
    [updateHandler release];
    updateHandler = nil;
}

- (void)dealloc
{
    [self invalidate];
    [super dealloc];
}

@end

namespace {
struct HDRFrameFlowState
{
    std::atomic<int> framesInFlight{ 0 };
    std::atomic<quint64> presentedFrameCount{ 0 };
    std::atomic<quint64> presentedRenderGeneration{ 0 };
    std::atomic<quint64> missedTargetDeadlineCount{ 0 };
    std::atomic<double> lastPresentedTime{ 0.0 };
    std::atomic<float> presentedBrightnessProgress{ 0.0F };
    std::atomic<float> presentedHeadroom{ 1.0F };
    std::atomic<double> maximumPresentedBrightnessStep{ 0.0 };
    std::atomic<quint64> presentedIntermediateBrightnessFrames{ 0 };
    std::atomic<double> lastGPUExecutionMilliseconds{ 0.0 };
    std::atomic<double> lastPresentedIntervalMilliseconds{ 0.0 };
    std::atomic<double> lastRequestToPresentationMilliseconds{ 0.0 };
    std::atomic<double> maximumInteractiveRenderMilliseconds{ 0.0 };
    std::atomic<double> maximumInteractiveGPUExecutionMilliseconds{ 0.0 };
    std::atomic<bool> firstVisibleFrameUsesFinalHeadroom{ false };
    std::atomic<quint64> sdrAuthoritativePresentedFrameCount{ 0 };
};

void updateAtomicMaximum(std::atomic<double> &destination, const double value)
{
    double previous = destination.load();
    while (value > previous && !destination.compare_exchange_weak(previous, value)) { }
}
// Background full-resolution renders resolve ownership through this gate.
struct HDRPersistentSurfaceGate
{
    std::atomic<void *> owner{ nullptr };
    std::atomic<quint64> surfaceSerial{ 0 };
};
} // namespace
namespace {
constexpr CGFloat NavigationOverlayZ = 1000.0;

CGRect nativeFrameForWidget(const QWidget *widget, const NSView *nativeView, const QRectF &rect)
{
    const QRectF frame = rect.translated(widget->mapTo(widget->window(), QPoint()));
    const CGFloat y = nativeView.layer.geometryFlipped
            ? frame.y()
            : CGRectGetHeight(nativeView.bounds) - frame.y() - frame.height();
    return CGRectMake(frame.x(), y, frame.width(), frame.height());
}
} // namespace

struct QVCocoaFunctions::ComparisonDividerGuide::Impl
{
    CALayer *layer = [[CALayer alloc] init];

    ~Impl()
    {
        [layer removeFromSuperlayer];
        [layer release];
    }
};

QVCocoaFunctions::ComparisonDividerGuide::ComparisonDividerGuide() = default;
QVCocoaFunctions::ComparisonDividerGuide::~ComparisonDividerGuide() = default;

void QVCocoaFunctions::ComparisonDividerGuide::show(QWidget *relativeTo, const QRectF &rect,
                                                    const QColor &color)
{
    // Only use the existing top-level peer. A native child would split the Qt backing store.
    auto *nativeView = reinterpret_cast<NSView *>(relativeTo->window()->internalWinId());
    if (!nativeView)
        return;
    nativeView.wantsLayer = YES;
    if (!impl)
        impl = std::make_unique<Impl>();
    CALayer *layer = impl->layer;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer.name = @"fovelle.comparison.divider";
    layer.zPosition = NavigationOverlayZ + 1.0;
    layer.backgroundColor = [NSColor colorWithSRGBRed:color.redF()
                                                green:color.greenF()
                                                 blue:color.blueF()
                                                alpha:color.alphaF()]
                                    .CGColor;
    layer.frame = nativeFrameForWidget(relativeTo, nativeView, rect);
    if (layer.superlayer != nativeView.layer)
        [nativeView.layer addSublayer:layer];
    [CATransaction commit];
}

void QVCocoaFunctions::ComparisonDividerGuide::hide()
{
    if (!impl)
        return;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [impl->layer removeFromSuperlayer];
    [CATransaction commit];
}

struct QVCocoaFunctions::HDRRenderer::Impl
{
    explicit Impl(QWidget *viewportWidget)
    {
        if (!viewportWidget)
            return;

        viewport = viewportWidget;
        // A QWidget::winId() call on the QGraphicsView viewport promotes the
        // complete QAbstractScrollArea ancestry to native child windows. That
        // splits SDR dragging across several independent Cocoa backing stores.
        // The top-level widget is native already, so host the HDR-only CALayer
        // subtree there and clip it to the alien viewport's mapped rectangle.
        // The platform window can release its QNSView as soon as a QWidget is
        // closed even when the QWidget itself deliberately remains alive.
        // Diagnostics and presentation timers belong to that QWidget, so keep
        // their native host valid until this renderer is destroyed.
        nativeView = [reinterpret_cast<NSView *>(viewportWidget->window()->winId()) retain];
        device = MTLCreateSystemDefaultDevice();
        if (!nativeView || !device)
            return;

        commandQueue = [device newCommandQueue];
        renderQueue = dispatch_queue_create("com.fovelle.hdr-render-encode", DISPATCH_QUEUE_SERIAL);
        persistentSurfaceQueue =
                dispatch_queue_create("com.fovelle.hdr-persistent-surface",
                                      dispatch_queue_attr_make_with_qos_class(
                                              DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
        outputColorSpace = colorSyncDisplayP3ColorSpace(true);
        backgroundColorSpace = colorSyncSrgbColorSpace();
        if (!commandQueue || !renderQueue || !persistentSurfaceQueue || !outputColorSpace
            || !backgroundColorSpace)
            return;

        NSDictionary *contextOptions = @{
            (id)kCIContextUseSoftwareRenderer : @NO,
            (id)kCIContextWorkingColorSpace : (id)outputColorSpace,
            (id)kCIContextOutputColorSpace : (id)outputColorSpace,
            (id)kCIContextWorkingFormat : @(kCIFormatRGBAh),
            // This renderer repeatedly displays one RAW graph. Apple
            // recommends caching intermediates for that interactive use case;
            // disabling it is intended for one-shot exports and allowed RAW
            // tiles to be recomputed after they had already been revealed.
            (id)kCIContextCacheIntermediates : @YES
        };
        context = [[CIContext contextWithMTLDevice:device options:contextOptions] retain];
        persistentContext = [[CIContext contextWithMTLDevice:device options:contextOptions] retain];
        if (!context || !persistentContext)
            return;

        nativeView.wantsLayer = YES;
        presentationContainerLayer = [[CALayer layer] retain];
        presentationContainerLayer.frame = CGRectZero;
        presentationContainerLayer.autoresizingMask = kCALayerNotSizable;
        // Do not snapshot QNSView's AppKit-managed backing-layer flag here.
        // During attachment it can still be YES and later settle to NO, which
        // leaves this standalone subtree in the opposite coordinate system.
        presentationContainerLayer.geometryFlipped =
                QVCocoaFunctions::persistentHDRLayerGeometryFlipped();
        presentationContainerLayer.masksToBounds = YES;
        presentationContainerLayer.opacity = 0.0F;
        presentationContainerLayer.hidden = YES;
        viewportBackgroundLayer = [[CALayer layer] retain];
        viewportBackgroundLayer.opaque = YES;
        viewportBackgroundLayer.frame = CGRectZero;
        viewportBackgroundLayer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
        viewportBackgroundLayer.hidden = YES;

        // SDR pixels are decoded once into bounded CGImage tiles, then owned
        // by a persistent Core Animation subtree. Pan and zoom subsequently
        // mutate one affine transform instead of re-importing every visible
        // tile into a new Core Image command buffer on every display tick.
        persistentSDRTileLayer = [[CALayer layer] retain];
        persistentSDRTileLayer.geometryFlipped = YES;
        persistentSDRTileLayer.masksToBounds = NO;
        persistentSDRTileLayer.hidden = YES;
        persistentSDRTileLayer.opacity = 0.0F;

        // The high-frequency path is a materialized half-float CGImage in a
        // regular Core Animation layer.  Once ready, pan/zoom changes only
        // this layer's affine geometry; they don't consume a new drawable.
        // Large images that exceed the bounded cache budget stay on the
        // viewport-sized CAMetalLayer fallback below.
        persistentImageLayer = [[CALayer layer] retain];
        persistentImageLayer.opaque = YES;
        persistentImageLayer.contentsFormat = kCAContentsFormatRGBA16Float;
        persistentImageLayer.contentsGravity = kCAGravityResize;
        configureImageLayerSampling(persistentImageLayer);
        persistentImageLayer.wantsExtendedDynamicRangeContent = YES;
        persistentImageLayer.hidden = YES;
        persistentImageLayer.opacity = 0.0F;
        if (@available(macOS 15.0, *))
            persistentImageLayer.toneMapMode = CAToneMapModeAutomatic;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *))
            persistentImageLayer.preferredDynamicRange = CADynamicRangeHigh;
#endif

        metalLayer = createMetalLayer(true);

        // UI which overlaps HDR pixels must belong to the same native layer
        // tree as the drawable. A transparent QWidget is composited from Qt's
        // separate SDR backing store; its nominally transparent corners then
        // reveal that rectangular store instead of the Metal image below.
        navigationOverlayLayer = [[CALayer layer] retain];
        navigationOverlayLayer.geometryFlipped = YES;
        navigationOverlayLayer.frame = CGRectZero;
        navigationOverlayLayer.autoresizingMask = kCALayerNotSizable;
        navigationOverlayLayer.zPosition = NavigationOverlayZ;
        for (int index = 0; index < 2; ++index) {
            navigationButtonLayers[index] = [CALayer layer];
            // Flatten the translucent bottom and opaque chevron before the
            // container opacity is applied. Without group opacity, Core
            // Animation applies opacity to overlapping children separately.
            navigationButtonLayers[index].allowsGroupOpacity = YES;
            navigationButtonLayers[index].hidden = YES;
            navigationBackgroundLayers[index] = [CAShapeLayer layer];
            navigationBackgroundLayers[index].hidden = YES;
            navigationChevronLayers[index] = [CAShapeLayer layer];
            navigationChevronLayers[index].hidden = YES;
            navigationChevronLayers[index].fillColor = nil;
            navigationChevronLayers[index].lineWidth = 4.0;
            navigationChevronLayers[index].lineCap = kCALineCapRound;
            navigationChevronLayers[index].lineJoin = kCALineJoinRound;
            [navigationOverlayLayer addSublayer:navigationButtonLayers[index]];
            [navigationButtonLayers[index] addSublayer:navigationBackgroundLayers[index]];
            [navigationButtonLayers[index] addSublayer:navigationChevronLayers[index]];
        }
        thumbnailLayer = [[CALayer layer] retain];
        thumbnailLayer.geometryFlipped = YES;
        thumbnailLayer.hidden = YES;
        thumbnailLayer.zPosition = 5.0;
        thumbnailLayer.allowsGroupOpacity = YES;
        thumbnailSelectionLayer = [CALayer layer];
        thumbnailSelectionLayer.zPosition = 1;
        thumbnailSelectionLayer.borderWidth = 2;
        thumbnailSelectionLayer.cornerRadius = 4;
        thumbnailSelectionLayer.hidden = YES;
        thumbnailContentLayer = [CALayer layer];
        thumbnailContentLayer.geometryFlipped = YES;
        thumbnailContentLayer.allowsGroupOpacity = YES;
        thumbnailBackgroundLayer = [CALayer layer];
        thumbnailCellsLayer = [CALayer layer];
        thumbnailCellsLayer.geometryFlipped = YES;
        thumbnailCellsLayer.masksToBounds = YES;
        [thumbnailContentLayer addSublayer:thumbnailBackgroundLayer];
        [thumbnailContentLayer addSublayer:thumbnailCellsLayer];
        [thumbnailCellsLayer addSublayer:thumbnailSelectionLayer];
        [thumbnailLayer addSublayer:thumbnailContentLayer];
        [navigationOverlayLayer addSublayer:thumbnailLayer];
        boundaryHintLayer = [[CALayer layer] retain];
        boundaryHintLayer.geometryFlipped = YES;
        boundaryHintLayer.hidden = YES;
        boundaryHintLayer.zPosition = 10.0;
        boundaryHintLayer.contentsGravity = kCAGravityResize;
        [navigationOverlayLayer addSublayer:boundaryHintLayer];
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        metalLayer.frame = CGRectZero;
        metalLayer.hidden = YES;
        metalLayer.opacity = 0.0F;
        [nativeView.layer addSublayer:presentationContainerLayer];
        [presentationContainerLayer addSublayer:viewportBackgroundLayer];
        [presentationContainerLayer addSublayer:persistentSDRTileLayer];
        [presentationContainerLayer addSublayer:persistentImageLayer];
        [presentationContainerLayer addSublayer:metalLayer];
        // Keep controls fixed in viewport coordinates while the persistent
        // HDR image layer moves underneath them.
        [nativeView.layer addSublayer:navigationOverlayLayer];
        [CATransaction commit];
        syncViewportLayerGeometry();
        presentationState = [[QVHDRPresentationState alloc] initWithMetalLayer:metalLayer];
        persistentSurfaceGate->owner.store(this);

        if (@available(macOS 14.0, *)) {
            Impl *renderer = this;
            displayLinkDelegate = [[QVHDRDisplayLinkDelegate alloc]
                    initWithUpdateHandler:^(CAMetalDisplayLinkUpdate *update) {
                        renderer->renderDisplayLinkUpdate(update);
                    }];
            displayLink = [[CAMetalDisplayLink alloc] initWithMetalLayer:metalLayer];
            displayLink.delegate = displayLinkDelegate;
            displayLink.preferredFrameLatency = 1.0F;
            configureDisplayLinkFrameRate(displayLink);
            displayLink.paused = YES;
            [displayLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
            [presentationState setMetalDisplayLink:displayLink];
        }

        // CAMetalDisplayLink supplies the drawable at display cadence. On
        // older macOS releases the native HDR overlay stays unavailable and
        // the existing SDR proxy remains the compatible presentation path.
        state.rendererAvailable = presentationState != nil && displayLink != nil;
        state.outputColorSpaceName = CFEqual(metalLayer.colorspace, outputColorSpace)
                ? QStringLiteral("Extended Linear Display P3")
                : QString();
        state.usesRGBA16Float = true;
        state.usesExtendedLinearDisplayP3 = CGColorSpaceUsesExtendedRange(outputColorSpace);
        state.usesColorSync = true;
        state.wantsExtendedDynamicRangeContent = metalLayer.wantsExtendedDynamicRangeContent;
        state.clearsEntireDrawableOpaque = metalLayer.opaque;
        state.usesCoreImageManagedIntermediates = true;
        state.cachesIntermediates = true;
        state.usesCAMetalDisplayLink = displayLink != nil;
        state.encodesMetalOffMainThread = renderQueue != nullptr;
        state.usesDisplayLinkInteractionPacing = displayLink != nil;
        state.usesNativeNavigationOverlay = navigationOverlayLayer != nil;
        state.usesPersistentHDRSurface = persistentImageLayer != nil;
        headroomMonitor = new QTimer();
        headroomMonitor->setInterval(100);
        QObject::connect(headroomMonitor, &QTimer::timeout, [this]() {
#ifdef FOVELLE_HDR_SURFACE_TESTING
            if (qEnvironmentVariableIsSet("FOVELLE_TEST_PAUSE_HEADROOM_MONITOR"))
                return;
#endif
            if (!imageIsHDR || !presentationActiveRequested)
                return;
            const float previous = state.displayRenderingHeadroom;
            refreshDisplayHeadroom();
            if (!persistentSurfaceReady && !persistentSurfacePreparationInFlight
                && !compositorMapsMetalHDR()
                && std::abs(state.displayRenderingHeadroom - previous) >= 0.001F)
                render(latestViewportSize, latestCorners, 1.0, false);
        });
        headroomMonitor->start();
        setBackgroundColor(backgroundColor);
    }

    ~Impl()
    {
        delete headroomMonitor;
        persistentSurfaceGate->owner.store(nullptr);
        ++persistentSurfaceGate->surfaceSerial;
        if (displayLink) {
            displayLink.paused = YES;
            displayLink.delegate = nil;
            [displayLink invalidate];
        }
        [displayLinkDelegate invalidate];
        if (renderQueue)
            dispatch_sync(renderQueue, ^{ });
        if (persistentSurfaceQueue)
            dispatch_sync(persistentSurfaceQueue, ^{ });
        [presentationState setMetalDisplayLink:nil];
        [presentationState invalidate];
        clearPreparedImages();
        clearPersistentSDRTileSurface();
        persistentImageLayer.contents = nil;
        if (persistentImage)
            CGImageRelease(persistentImage);
        if (persistentCheckerboardImage)
            CGImageRelease(persistentCheckerboardImage);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [navigationOverlayLayer removeFromSuperlayer];
        clearRetainedMetalLayer();
        [presentationContainerLayer removeFromSuperlayer];
        [CATransaction commit];
        [presentationState release];
        [displayLink release];
        [displayLinkDelegate release];
        [navigationOverlayLayer release];
        [thumbnailLayer release];
        [boundaryHintLayer release];
        [presentationContainerLayer release];
        [metalLayer release];
        [persistentImageLayer release];
        [persistentSDRTileLayer release];
        [viewportBackgroundLayer release];
        [context release];
        [persistentContext release];
        [commandQueue release];
#if !OS_OBJECT_USE_OBJC
        if (renderQueue)
            dispatch_release(renderQueue);
        if (persistentSurfaceQueue)
            dispatch_release(persistentSurfaceQueue);
#endif
        [device release];
        if (outputColorSpace)
            CGColorSpaceRelease(outputColorSpace);
        if (backgroundColorSpace)
            CGColorSpaceRelease(backgroundColorSpace);
        [nativeView release];
    }

    void setBackgroundColor(const QColor &newColor)
    {
        if (!newColor.isValid())
            return;

        backgroundColor = newColor.toRgb();
        state.backgroundRed = backgroundColor.red();
        state.backgroundGreen = backgroundColor.green();
        state.backgroundBlue = backgroundColor.blue();
        ++state.backgroundUpdateCount;

        if (!metalLayer || !backgroundColorSpace)
            return;
        const CGFloat components[]{ backgroundColor.redF(), backgroundColor.greenF(),
                                    backgroundColor.blueF(), 1.0 };
        CGColorRef layerColor = CGColorCreate(backgroundColorSpace, components);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        metalLayer.backgroundColor = layerColor;
        viewportBackgroundLayer.backgroundColor = layerColor;
        [CATransaction commit];
        if (layerColor)
            CGColorRelease(layerColor);
    }

    void setCheckerboardBackground(const bool enabled)
    {
        if (checkerboardBackground == enabled)
            return;
        checkerboardBackground = enabled;
        if (image && !imageIsHDR) {
            updatePersistentSDRBackground(latestViewportSize);
            renderPending = true;
        }
    }

    void configureImageLayerSampling(CALayer *layer) const
    {
        const bool smooth = smoothScalingMode != Qv::SmoothScalingMode::Disabled;
        layer.magnificationFilter = smooth ? kCAFilterLinear : kCAFilterNearest;
        layer.minificationFilter = smooth
                        && (deepMinification
                            || smoothScalingMode == Qv::SmoothScalingMode::Expensive)
                ? kCAFilterTrilinear
                : layer.magnificationFilter;
    }

    void setSmoothScalingMode(Qv::SmoothScalingMode mode)
    {
        if (smoothScalingMode == mode)
            return;
        smoothScalingMode = mode;
        updateImageLayerSampling();
    }

    void updateImageLayerSampling()
    {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        configureImageLayerSampling(persistentImageLayer);
        for (CALayer *tile in persistentSDRTileLayer.sublayers)
            configureImageLayerSampling(tile);
        [CATransaction commit];
    }

    static bool needsMinificationPrefilter(const CGAffineTransform &transform,
                                           const CGFloat backingScale = 1.0)
    {
        // At this scale an output pixel spans more than two source pixels.
        // A single bilinear sample cannot suppress texture above Nyquist.
        return std::min(std::hypot(transform.a, transform.b), std::hypot(transform.c, transform.d))
                * backingScale
                < 0.5;
    }

    void updateImageLayerMinification(const CGAffineTransform &transform,
                                      const CGFloat backingScale)
    {
        const bool minifying = needsMinificationPrefilter(transform, backingScale);
        if (deepMinification == minifying)
            return;
        deepMinification = minifying;
        if (smoothScalingMode == Qv::SmoothScalingMode::Bilinear)
            updateImageLayerSampling();
    }

    CGRect viewportFrameInNativeView() const
    {
        if (!viewport || !nativeView)
            return CGRectZero;

        return nativeFrameForWidget(viewport, nativeView, QRectF(viewport->rect()));
    }

    void syncViewportLayerGeometry()
    {
        if (!presentationContainerLayer || !navigationOverlayLayer || !viewportBackgroundLayer
            || !metalLayer)
            return;

        const CGRect viewportFrame = viewportFrameInNativeView();
        state.nativeViewportFrame = QRectF(viewportFrame.origin.x, viewportFrame.origin.y,
                                           viewportFrame.size.width, viewportFrame.size.height);
        const CGRect viewportBounds =
                CGRectMake(0.0, 0.0, viewportFrame.size.width, viewportFrame.size.height);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        presentationContainerLayer.frame = viewportFrame;
        presentationContainerLayer.bounds = viewportBounds;
        viewportBackgroundLayer.frame = viewportBounds;
        metalLayer.frame = viewportBounds;
        navigationOverlayLayer.frame = viewportFrame;
        navigationOverlayLayer.bounds = viewportBounds;
        [CATransaction commit];
    }

    float currentPresentationOpacity() const
    {
        if (!presentationContainerLayer || presentationContainerLayer.hidden)
            return 0.0F;
        CALayer *presented = presentationContainerLayer.presentationLayer;
        return std::clamp<float>(presented ? presented.opacity : presentationContainerLayer.opacity,
                                 0.0F, 1.0F);
    }

    void setExtendedDynamicRangeEnabled(const bool enabled)
    {
        metalLayer.wantsExtendedDynamicRangeContent = enabled;
        persistentImageLayer.wantsExtendedDynamicRangeContent = enabled;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *)) {
            const CADynamicRange range = enabled ? CADynamicRangeHigh : CADynamicRangeStandard;
            metalLayer.preferredDynamicRange = range;
            persistentImageLayer.preferredDynamicRange = range;
        }
#endif
        state.wantsExtendedDynamicRangeContent = enabled;
    }

    void finishPresentationTransition(const quint64 transitionGeneration,
                                      const NSUInteger imageGeneration)
    {
        if (transitionGeneration != presentationTransitionGeneration
            || imageGeneration != presentationState->generation)
            return;

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [presentationContainerLayer removeAnimationForKey:@"fovelle.hdr.presentation"];
        presentationContainerLayer.opacity = presentationActiveRequested ? 1.0F : 0.0F;
        presentationContainerLayer.hidden = !presentationActiveRequested;
        [CATransaction commit];
        if (!presentationActiveRequested || !imageIsHDR)
            setExtendedDynamicRangeEnabled(false);
        presentationAnimationInFlight = false;
        state.presentationAnimationInFlight = false;
        state.layerOpacity = presentationActiveRequested ? 1.0F : 0.0F;
    }

    void applyPresentationTarget(const bool animated)
    {
        state.presentationActiveRequested = presentationActiveRequested;
        // Enable EDR before fading the HDR surface in.  While fading it out,
        // keep EDR enabled until the surface is fully transparent; disabling
        // it here would clamp the still-visible HDR pixels in a single frame.
        if (presentationActiveRequested && !holdingPreviousFrame)
            setExtendedDynamicRangeEnabled(imageIsHDR);
        if (!image || !presentationState->firstFramePresented) {
            if (!presentationActiveRequested) {
                holdingPreviousFrame = false;
                [CATransaction begin];
                [CATransaction setDisableActions:YES];
                presentationContainerLayer.opacity = 0.0F;
                presentationContainerLayer.hidden = YES;
                [CATransaction commit];
                setExtendedDynamicRangeEnabled(false);
                state.layerOpacity = 0.0F;
            }
            return;
        }

        const float targetOpacity = presentationActiveRequested ? 1.0F : 0.0F;
        const float startOpacity = currentPresentationOpacity();
        const float distance = std::abs(targetOpacity - startOpacity);
        const quint64 transitionGeneration = ++presentationTransitionGeneration;
        const NSUInteger imageGeneration = presentationState->generation;

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [presentationContainerLayer removeAnimationForKey:@"fovelle.hdr.presentation"];
        presentationContainerLayer.hidden = NO;
        presentationContainerLayer.opacity = targetOpacity;

        if (!animated || !imageIsHDR || distance <= 0.001F
            || NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) {
            [CATransaction commit];
            finishPresentationTransition(transitionGeneration, imageGeneration);
            return;
        }

        constexpr CFTimeInterval fullTransitionDuration = 0.45;
        const CFTimeInterval duration =
                std::max<CFTimeInterval>(0.08, fullTransitionDuration * distance);
        CABasicAnimation *animation = [CABasicAnimation animationWithKeyPath:@"opacity"];
        animation.fromValue = @(startOpacity);
        animation.toValue = @(targetOpacity);
        animation.duration = duration;
        animation.timingFunction =
                [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
        [presentationContainerLayer addAnimation:animation forKey:@"fovelle.hdr.presentation"];
        [CATransaction commit];
        presentationAnimationInFlight = true;
        state.presentationAnimationInFlight = true;
        state.layerOpacity = startOpacity;
        ++state.presentationTransitionCount;

        const auto gate = persistentSurfaceGate;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                     static_cast<int64_t>((duration + 0.03) * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
                           auto *owner = static_cast<Impl *>(gate->owner.load());
                           if (owner)
                               owner->finishPresentationTransition(transitionGeneration,
                                                                   imageGeneration);
                       });
    }

    void setPresentationActive(const bool active, const bool animated)
    {
        if (presentationActiveRequested == active)
            return;
        presentationActiveRequested = active;
        if (persistentSurfaceReady && !presentationState->firstFramePresented) {
            ++presentationTransitionGeneration;
            presentationState->firstFrameSubmitted = NO;
            if (active) {
                presentPersistentSurface();
                return;
            }
        }
        applyPresentationTarget(animated);
    }

    CGColorRef navigationColor(const QColor &color) const
    {
        const QColor rgb = color.toRgb();
        const CGFloat components[]{ rgb.redF(), rgb.greenF(), rgb.blueF(), rgb.alphaF() };
        return CGColorCreate(backgroundColorSpace, components);
    }

    void setNavigationOverlay(const int index, const QRectF &viewportRect, const qreal opacity,
                              const bool previous, const bool hovered, const bool pressed,
                              const bool enabled)
    {
        if (!navigationOverlayLayer || index < 0 || index >= 2)
            return;

        syncViewportLayerGeometry();

        CALayer *buttonLayer = navigationButtonLayers[index];
        CAShapeLayer *backgroundLayer = navigationBackgroundLayers[index];
        CAShapeLayer *chevronLayer = navigationChevronLayers[index];
        const CGFloat boundedOpacity = std::clamp<CGFloat>(opacity, 0.0, 1.0);
        const CGFloat frameWidth = std::max<qreal>(0.0, viewportRect.width());
        const CGFloat frameHeight = std::max<qreal>(0.0, viewportRect.height());
        // The CAMetalLayer subtree is composited in Core Animation's
        // bottom-left coordinate system even though Qt supplies viewport
        // geometry from the top-left. `geometryFlipped` does not change the
        // interpretation of an already assigned sublayer frame here, so map
        // the Y coordinate explicitly. This keeps the native paint surface
        // aligned with the invisible QWidget used for hit testing.
        const CGFloat frameY =
                CGRectGetHeight(navigationOverlayLayer.bounds) - viewportRect.y() - frameHeight;
        const CGRect frame = CGRectMake(viewportRect.x(), frameY, frameWidth, frameHeight);
        const bool artworkVisible =
                boundedOpacity > 0.001 && frame.size.width > 0.0 && frame.size.height > 0.0;
        const bool highlighted = hovered || pressed;

        QColor background(128, 128, 128, highlighted ? 235 : 220);
        if (!enabled)
            background.setAlpha(100);

        QColor foreground(48, 48, 48);
        if (!enabled)
            foreground.setAlpha(90);

        CGPathRef backgroundPath = CGPathCreateWithRoundedRect(
                CGRectMake(1.0, 1.0, std::max<CGFloat>(0.0, frame.size.width - 2.0),
                           std::max<CGFloat>(0.0, frame.size.height - 2.0)),
                10.0, 10.0, nullptr);
        CGMutablePathRef chevronPath = CGPathCreateMutable();
        const CGFloat centerX = frame.size.width / 2.0;
        const CGFloat centerY = frame.size.height / 2.0;
        const CGFloat direction = previous ? -1.0 : 1.0;
        CGPathMoveToPoint(chevronPath, nullptr, centerX - direction * 5.0, centerY - 12.0);
        CGPathAddLineToPoint(chevronPath, nullptr, centerX + direction * 7.0, centerY);
        CGPathAddLineToPoint(chevronPath, nullptr, centerX - direction * 5.0, centerY + 12.0);

        CGColorRef backgroundCGColor = navigationColor(background);
        CGColorRef foregroundCGColor = navigationColor(foreground);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        // The old implementation drove two sibling shape layers with the
        // same numeric opacity. Their independent compositor surfaces still
        // produced different perceived fade curves because the rounded fill
        // has translucent color while the chevron is opaque. A single button
        // container is now the only animated surface; its children stay at
        // full opacity and therefore enter/leave in one compositor step.
        buttonLayer.frame = frame;
        buttonLayer.opacity = boundedOpacity;
        buttonLayer.hidden = !artworkVisible;
        backgroundLayer.frame = CGRectMake(0.0, 0.0, frameWidth, frameHeight);
        backgroundLayer.path = backgroundPath;
        backgroundLayer.fillColor = backgroundCGColor;
        backgroundLayer.opacity = 1.0F;
        backgroundLayer.hidden = !artworkVisible;
        chevronLayer.frame = CGRectMake(0.0, 0.0, frameWidth, frameHeight);
        chevronLayer.path = chevronPath;
        chevronLayer.strokeColor = foregroundCGColor;
        chevronLayer.opacity = 1.0F;
        chevronLayer.hidden = !artworkVisible;
        [CATransaction commit];

        if (backgroundPath)
            CGPathRelease(backgroundPath);
        if (chevronPath)
            CGPathRelease(chevronPath);
        if (backgroundCGColor)
            CGColorRelease(backgroundCGColor);
        if (foregroundCGColor)
            CGColorRelease(foregroundCGColor);
        ++state.navigationOverlayUpdateCount;
        state.nativeNavigationVisibleCount = 0;
        for (int layerIndex = 0; layerIndex < 2; ++layerIndex) {
            if (!navigationButtonLayers[layerIndex].hidden
                && navigationButtonLayers[layerIndex].opacity > 0.001F)
                ++state.nativeNavigationVisibleCount;
        }
    }

    void clearNavigationOverlays()
    {
        if (!navigationOverlayLayer)
            return;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        for (int index = 0; index < 2; ++index) {
            navigationButtonLayers[index].hidden = YES;
        }
        [CATransaction commit];
        state.nativeNavigationVisibleCount = 0;
        ++state.navigationOverlayUpdateCount;
    }

    static CGRect thumbnailFrame(const QRectF &rect, qreal parentHeight)
    {
        return CGRectMake(rect.x(), parentHeight - rect.y() - rect.height(), rect.width(),
                          rect.height());
    }

    bool uploadThumbnailImage(CALayer *layer, const QImage &image)
    {
        CGImageRef cgImage = createNativeImageCGImage(image);
        if (!cgImage)
            return false;
        layer.contentsScale = image.devicePixelRatioF();
        layer.contents = (id)cgImage;
        ++state.thumbnailUploadCount;
        CGImageRelease(cgImage);
        return true;
    }

    void setThumbnailContent(const QRectF &rect, const QImage &background, const QRectF &clip,
                             const QList<ThumbnailTile> &tiles)
    {
        if (!thumbnailLayer || background.isNull())
            return;
        syncViewportLayerGeometry();
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        thumbnailLayer.frame = thumbnailFrame(rect, CGRectGetHeight(navigationOverlayLayer.bounds));
        thumbnailContentLayer.frame = thumbnailLayer.bounds;
        thumbnailBackgroundLayer.frame = thumbnailContentLayer.bounds;
        const auto localClip = clip.translated(-rect.topLeft());
        thumbnailCellsLayer.frame = thumbnailFrame(localClip, rect.height());
        if (thumbnailBackgroundKey != background.cacheKey()
            && uploadThumbnailImage(thumbnailBackgroundLayer, background))
            thumbnailBackgroundKey = background.cacheKey();

        QSet<qint64> visible;
        for (const auto &tile : tiles) {
            const auto key = tile.image.cacheKey();
            visible.insert(key);
            auto *layer = thumbnailCellLayers.value(key, nil);
            if (!layer) {
                layer = [CALayer layer];
                if (!uploadThumbnailImage(layer, tile.image))
                    continue;
                [thumbnailCellsLayer addSublayer:layer];
                thumbnailCellLayers.insert(key, layer);
            }
            layer.frame = thumbnailFrame(tile.rect.translated(-clip.topLeft()), clip.height());
        }
        for (auto it = thumbnailCellLayers.begin(); it != thumbnailCellLayers.end();) {
            if (visible.contains(it.key())) {
                ++it;
            } else {
                [it.value() removeFromSuperlayer];
                it = thumbnailCellLayers.erase(it);
            }
        }
        [CATransaction commit];
    }

    void setThumbnailSelection(const QRectF &rect, const QColor &color, qreal opacity)
    {
        if (!thumbnailSelectionLayer)
            return;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (thumbnailSelectionColor != color) {
            thumbnailSelectionColor = color;
            thumbnailSelectionLayer.borderColor = [NSColor colorWithSRGBRed:color.redF()
                                                                      green:color.greenF()
                                                                       blue:color.blueF()
                                                                      alpha:color.alphaF()]
                                                          .CGColor;
        }
        const auto clip = thumbnailCellsLayer.frame;
        const qreal panelHeight = CGRectGetHeight(thumbnailLayer.bounds);
        const QPointF clipOrigin(clip.origin.x, panelHeight - CGRectGetMaxY(clip));
        const auto frame = thumbnailFrame(rect.translated(-clipOrigin), clip.size.height);
        if (!CGRectEqualToRect(thumbnailSelectionLayer.frame, frame))
            thumbnailSelectionLayer.frame = frame;
        thumbnailSelectionLayer.hidden = rect.isEmpty();
        thumbnailSelectionLayer.opacity = std::clamp<CGFloat>(opacity, 0.0, 1.0);
        [CATransaction commit];
    }

    void setThumbnailOpacity(const qreal opacity)
    {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        thumbnailLayer.opacity = std::clamp<CGFloat>(opacity, 0.0, 1.0);
        thumbnailLayer.hidden = opacity <= 0.001 || !thumbnailBackgroundLayer.contents;
        state.nativeThumbnailVisible = !thumbnailLayer.hidden;
        [CATransaction commit];
    }

    void clearThumbnailSurface()
    {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        thumbnailLayer.hidden = YES;
        for (auto *layer : std::as_const(thumbnailCellLayers))
            [layer removeFromSuperlayer];
        thumbnailCellLayers.clear();
        thumbnailBackgroundKey = 0;
        thumbnailBackgroundLayer.contents = nil;
        thumbnailSelectionLayer.hidden = YES;
        state.nativeThumbnailVisible = false;
        [CATransaction commit];
    }

    void setBoundaryHintOverlay(const QRectF &viewportRect, const QImage &image)
    {
        if (!navigationOverlayLayer || !boundaryHintLayer || image.isNull())
            return;

        syncViewportLayerGeometry();
        CGImageRef cgImage = createNativeImageCGImage(image);
        if (!cgImage)
            return;

        const CGFloat frameWidth = std::max<qreal>(0.0, viewportRect.width());
        const CGFloat frameHeight = std::max<qreal>(0.0, viewportRect.height());
        const CGFloat frameY =
                CGRectGetHeight(navigationOverlayLayer.bounds) - viewportRect.y() - frameHeight;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        boundaryHintLayer.frame = CGRectMake(viewportRect.x(), frameY, frameWidth, frameHeight);
        boundaryHintLayer.contentsScale = image.devicePixelRatioF();
        boundaryHintLayer.contents = (id)cgImage;
        boundaryHintLayer.hidden = NO;
        [CATransaction commit];
        CGImageRelease(cgImage);
        state.nativeBoundaryHintVisible = boundaryHintLayer.opacity > 0.001F;
        ++state.boundaryHintUpdateCount;
    }

    void setBoundaryHintOpacity(const qreal opacity)
    {
        if (!boundaryHintLayer)
            return;
        const CGFloat boundedOpacity = std::clamp<CGFloat>(opacity, 0.0, 1.0);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        boundaryHintLayer.opacity = boundedOpacity;
        boundaryHintLayer.hidden = boundedOpacity <= 0.001F;
        [CATransaction commit];
        state.nativeBoundaryHintVisible = boundedOpacity > 0.001F;
        ++state.boundaryHintUpdateCount;
    }

    void clearBoundaryHintOverlay()
    {
        if (!boundaryHintLayer)
            return;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        boundaryHintLayer.opacity = 0.0F;
        boundaryHintLayer.hidden = YES;
        boundaryHintLayer.contents = nil;
        [CATransaction commit];
        state.nativeBoundaryHintVisible = false;
        ++state.boundaryHintUpdateCount;
    }

    void clearPersistentSDRTileSurface()
    {
        persistentSDRTileSurfaceReady = false;
        if (!persistentSDRTileLayer)
            return;

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        persistentSDRTileLayer.hidden = YES;
        persistentSDRTileLayer.opacity = 0.0F;
        NSArray<CALayer *> *oldTileLayers = [persistentSDRTileLayer.sublayers copy];
        for (CALayer *tileLayer in oldTileLayers) {
            tileLayer.contents = nil;
            [tileLayer removeFromSuperlayer];
        }
        [oldTileLayers release];
        [CATransaction commit];
    }

    void updatePersistentSDRBackground(const QSize &viewportSize)
    {
        if (!viewportBackgroundLayer)
            return;
        if (!checkerboardBackground || viewportSize.isEmpty()) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            viewportBackgroundLayer.contents = nil;
            [CATransaction commit];
            if (persistentCheckerboardImage) {
                CGImageRelease(persistentCheckerboardImage);
                persistentCheckerboardImage = nullptr;
            }
            persistentCheckerboardPixelSize = { };
            return;
        }

        NSScreen *screen = nativeView.window.screen ?: NSScreen.mainScreen;
        const CGFloat scale = nativeView.window ? nativeView.window.backingScaleFactor
                                                : (screen ? screen.backingScaleFactor : 1.0);
        const QSize pixelSize(std::max(1, qRound(viewportSize.width() * scale)),
                              std::max(1, qRound(viewportSize.height() * scale)));
        if (!persistentCheckerboardImage || persistentCheckerboardPixelSize != pixelSize) {
            const size_t width = static_cast<size_t>(pixelSize.width());
            const size_t height = static_cast<size_t>(pixelSize.height());
            CGContextRef bitmap = CGBitmapContextCreate(
                    nullptr, width, height, 8, width * 4, backgroundColorSpace,
                    static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big));
            if (!bitmap)
                return;
            CGContextSetRGBFillColor(bitmap, 1.0, 1.0, 1.0, 1.0);
            CGContextFillRect(bitmap, CGRectMake(0.0, 0.0, width, height));
            CGContextSetRGBFillColor(bitmap, 0.8, 0.8, 0.8, 1.0);
            const int tile = std::max(1, qRound(16.0 * scale));
            for (int y = 0; y < pixelSize.height(); y += tile) {
                for (int x = 0; x < pixelSize.width(); x += tile) {
                    if (((x / tile) + (y / tile)) % 2 == 0)
                        continue;
                    CGContextFillRect(bitmap,
                                      CGRectMake(x, y, std::min(tile, pixelSize.width() - x),
                                                 std::min(tile, pixelSize.height() - y)));
                }
            }
            CGImageRef checkerboard = CGBitmapContextCreateImage(bitmap);
            CGContextRelease(bitmap);
            if (!checkerboard)
                return;
            if (persistentCheckerboardImage)
                CGImageRelease(persistentCheckerboardImage);
            persistentCheckerboardImage = checkerboard;
            persistentCheckerboardPixelSize = pixelSize;
        }

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        viewportBackgroundLayer.contents = reinterpret_cast<id>(persistentCheckerboardImage);
        viewportBackgroundLayer.contentsScale = scale;
        viewportBackgroundLayer.contentsGravity = kCAGravityResize;
        [CATransaction commit];
    }

    bool installPersistentSDRTileSurface(const NativeSDRGraph &nativeImage)
    {
        clearPersistentSDRTileSurface();
        if (!persistentSDRTileLayer || nativeImage.pixelSize().isEmpty()
            || nativeImage.sourceTiles().isEmpty())
            return false;

        const QSize sourceSize = nativeImage.pixelSize();
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        persistentSDRTileLayer.bounds =
                CGRectMake(0.0, 0.0, sourceSize.width(), sourceSize.height());
        persistentSDRTileLayer.anchorPoint = CGPointZero;
        persistentSDRTileLayer.position = CGPointZero;
        persistentSDRTileLayer.affineTransform = CGAffineTransformIdentity;
        const CGImageRef preview = nativeImage.layerPreview();
        if (preview) {
            CALayer *previewLayer = [CALayer layer];
            previewLayer.frame = persistentSDRTileLayer.bounds;
            previewLayer.contents = reinterpret_cast<id>(preview);
            previewLayer.contentsGravity = kCAGravityResize;
            previewLayer.opaque = !nativeImage.hasAlpha();
            configureImageLayerSampling(previewLayer);
            [persistentSDRTileLayer addSublayer:previewLayer];
        }
        for (const NativeSDRGraph::Tile &tile : nativeImage.sourceTiles()) {
            if (!tile.layerImage || CGRectIsEmpty(tile.layerFrame)
                || CGRectIsEmpty(tile.layerContentsRect))
                continue;
            CALayer *tileLayer = [CALayer layer];
            tileLayer.frame = tile.layerFrame;
            if (!preview)
                tileLayer.contents = reinterpret_cast<id>(tile.layerImage);
            tileLayer.contentsRect = tile.layerContentsRect;
            tileLayer.contentsGravity = kCAGravityResize;
            tileLayer.contentsScale = 1.0;
            tileLayer.opaque = !nativeImage.hasAlpha();
            configureImageLayerSampling(tileLayer);
            tileLayer.allowsEdgeAntialiasing = NO;
            tileLayer.drawsAsynchronously = YES;
            [persistentSDRTileLayer addSublayer:tileLayer];
        }
        [CATransaction commit];

        const auto layerCount =
                static_cast<NSUInteger>(nativeImage.sourceTiles().size()) + (preview ? 1 : 0);
        persistentSDRTileSurfaceReady = persistentSDRTileLayer.sublayers.count == layerCount;
        if (!persistentSDRTileSurfaceReady)
            clearPersistentSDRTileSurface();
        return persistentSDRTileSurfaceReady;
    }

    void updatePersistentSDRTileGeometry(const NativeSDRGraph &nativeImage,
                                         const QSize &viewportSize, const QPolygonF &corners)
    {
        if (!persistentSDRTileSurfaceReady || viewportSize.isEmpty() || corners.size() < 4)
            return;

        updatePersistentSDRBackground(viewportSize);
        const QSize sourceSize = nativeImage.pixelSize();
        const QTransform qtTransform =
                QVCocoaFunctions::persistentHDRLayerTransform(sourceSize, corners);
        const CGAffineTransform transform =
                CGAffineTransformMake(qtTransform.m11(), qtTransform.m12(), qtTransform.m21(),
                                      qtTransform.m22(), qtTransform.dx(), qtTransform.dy());
        const CGRect viewportBounds =
                CGRectMake(0.0, 0.0, viewportSize.width(), viewportSize.height());
        const CGImageRef preview = nativeImage.layerPreview();
        const CGFloat backingScale = nativeView.window.backingScaleFactor ?: 1.0;
        updateImageLayerMinification(transform, backingScale);
        const bool needsSourceTiles = !preview
                || std::hypot(transform.a, transform.b) * sourceSize.width() * backingScale
                        > CGImageGetWidth(preview)
                || std::hypot(transform.c, transform.d) * sourceSize.height() * backingScale
                        > CGImageGetHeight(preview);
        NSArray<CALayer *> *layers = preview ? persistentSDRTileLayer.sublayers : nil;
        NSUInteger tileIndex = 1; // The preview is below the full-resolution tiles.
        int visibleTileCount = 0;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        for (const NativeSDRGraph::Tile &tile : nativeImage.sourceTiles()) {
            // Sublayers are placed in the flipped tile container, while the
            // viewport transform takes top-left image coordinates.
            CGRect viewportTile = tile.layerFrame;
            viewportTile.origin.y = sourceSize.height() - CGRectGetMaxY(tile.layerFrame);
            const CGRect output = CGRectIntersection(
                    CGRectApplyAffineTransform(viewportTile, transform), viewportBounds);
            const bool visible = !CGRectIsNull(output) && !CGRectIsEmpty(output);
            if (visible && needsSourceTiles)
                ++visibleTileCount;
            if (preview) {
                CALayer *tileLayer = layers[tileIndex++];
                id contents =
                        visible && needsSourceTiles ? reinterpret_cast<id>(tile.layerImage) : nil;
                if (tileLayer.contents != contents)
                    tileLayer.contents = contents;
            }
        }

        viewportBackgroundLayer.frame = presentationContainerLayer.bounds;
        persistentSDRTileLayer.bounds =
                CGRectMake(0.0, 0.0, sourceSize.width(), sourceSize.height());
        persistentSDRTileLayer.anchorPoint = CGPointZero;
        persistentSDRTileLayer.position = CGPointZero;
        persistentSDRTileLayer.affineTransform = transform;
        [CATransaction commit];
        state.sdrVisibleTileCount = visibleTileCount;
        ++state.compositorGeometryUpdateCount;
    }

    void revealPersistentSDRTileSurface()
    {
        if (!persistentSDRTileSurfaceReady)
            return;
        const bool firstReveal = !presentationState->firstFramePresented;

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (firstReveal && holdingPreviousFrame) {
            holdingPreviousFrame = false;
            discardPersistentSurface(false);
        }
        clearRetainedMetalLayer();
        persistentSDRTileLayer.hidden = NO;
        persistentSDRTileLayer.opacity = 1.0F;
        persistentImageLayer.hidden = YES;
        persistentImageLayer.opacity = 0.0F;
        viewportBackgroundLayer.hidden = NO;
        metalLayer.opacity = 0.0F;
        metalLayer.hidden = YES;
        [CATransaction commit];
        if (firstReveal) {
            presentationState->firstFrameSubmitted = YES;
            presentationState->firstFramePresented = YES;
            presentationState->hdrPrepared = YES;
            if (frameFlow)
                frameFlow->firstVisibleFrameUsesFinalHeadroom.store(true);
        }
        state.drawableGeometryMatches = true;
        if (firstReveal)
            applyPresentationTarget(false);
        if (displayLink)
            displayLink.paused = YES;
    }

    void discardPersistentSurface(const bool keepVisible)
    {
        persistentSurfacePreparationInFlight = false;
        ++persistentSurfaceGate->surfaceSerial;
        persistentSurfaceReady = false;
        state.persistentHDRSurfaceReady = false;
        state.persistentHDRSurfaceBytes = 0;
        state.persistentHDRSurfacePreparationMilliseconds = 0.0;
        if (keepVisible)
            return;

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        persistentImageLayer.contents = nil;
        persistentImageLayer.hidden = YES;
        persistentImageLayer.opacity = 0.0F;
        viewportBackgroundLayer.hidden = YES;
        [CATransaction commit];
        if (persistentImage) {
            CGImageRelease(persistentImage);
            persistentImage = nullptr;
        }
        persistentResources.reset();
    }

    void updatePersistentSurfaceGeometry(const QSize &viewportSize, const QPolygonF &corners)
    {
        latestViewportSize = viewportSize;
        latestCorners = corners;
        syncViewportLayerGeometry();
        if (!persistentSurfaceReady || !persistentImage || viewportSize.isEmpty()
            || corners.size() < 4)
            return;

        const CGFloat sourceWidth = CGImageGetWidth(persistentImage);
        const CGFloat sourceHeight = CGImageGetHeight(persistentImage);
        if (sourceWidth <= 0.0 || sourceHeight <= 0.0)
            return;

        const QTransform qtTransform = QVCocoaFunctions::persistentHDRLayerTransform(
                QSizeF(sourceWidth, sourceHeight), corners);
        const CGAffineTransform transform =
                CGAffineTransformMake(qtTransform.m11(), qtTransform.m12(), qtTransform.m21(),
                                      qtTransform.m22(), qtTransform.dx(), qtTransform.dy());
        updateImageLayerMinification(transform, nativeView.window.backingScaleFactor ?: 1.0);
        if (image && image->sequenceSurface())
            updatePersistentSDRBackground(viewportSize);

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        viewportBackgroundLayer.frame = presentationContainerLayer.bounds;
        persistentImageLayer.bounds = CGRectMake(0.0, 0.0, sourceWidth, sourceHeight);
        persistentImageLayer.anchorPoint = CGPointZero;
        persistentImageLayer.position = CGPointZero;
        persistentImageLayer.affineTransform = transform;
        [CATransaction commit];
        if (qEnvironmentVariableIsSet("FOVELLE_HDR_DIAGNOSTIC_LOG")) {
            const CGRect viewBounds = nativeView.bounds;
            const CGRect rootBounds = nativeView.layer.bounds;
            const CGRect containerFrame = presentationContainerLayer.frame;
            const CGRect containerBounds = presentationContainerLayer.bounds;
            const CGRect imageFrame = persistentImageLayer.frame;
            qInfo().nospace() << "FOVELLE_HDR_LAYER view_flipped=" << nativeView.isFlipped
                              << " root_flipped=" << nativeView.layer.geometryFlipped
                              << " container_flipped=" << presentationContainerLayer.geometryFlipped
                              << " viewport=" << viewportSize.width() << "x"
                              << viewportSize.height() << " view_bounds=" << viewBounds.origin.x
                              << "," << viewBounds.origin.y << "," << viewBounds.size.width << ","
                              << viewBounds.size.height << " root_bounds=" << rootBounds.origin.x
                              << "," << rootBounds.origin.y << "," << rootBounds.size.width << ","
                              << rootBounds.size.height
                              << " container_frame=" << containerFrame.origin.x << ","
                              << containerFrame.origin.y << "," << containerFrame.size.width << ","
                              << containerFrame.size.height
                              << " container_bounds=" << containerBounds.origin.x << ","
                              << containerBounds.origin.y << "," << containerBounds.size.width
                              << "," << containerBounds.size.height
                              << " image_frame=" << imageFrame.origin.x << ","
                              << imageFrame.origin.y << "," << imageFrame.size.width << ","
                              << imageFrame.size.height;
        }
        ++state.compositorGeometryUpdateCount;
    }

    void presentPersistentSurface()
    {
        if (!persistentSurfaceReady || latestViewportSize.isEmpty() || latestCorners.size() < 4)
            return;

        const bool firstReveal = !presentationState->firstFrameSubmitted;
        if (!firstReveal && !presentationState->firstFramePresented) {
            updatePersistentSurfaceGeometry(latestViewportSize, latestCorners);
            return;
        }
        if (firstReveal && imageIsHDR)
            refreshDisplayHeadroom();
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        persistentImageLayer.opaque = !image->sequenceHasAlpha();
        persistentImageLayer.contents = reinterpret_cast<id>(persistentImage);
        state.targetHeadroom = std::max(1.0F, CGImageGetContentHeadroom(persistentImage));
        state.layerContentsHeadroom = state.targetHeadroom;
        // The CGImage already carries its source headroom. The compositor uses
        // the same tagged surface as the current display's headroom changes.
        persistentImageLayer.contentsScale = 1.0;
        persistentImageLayer.hidden = NO;
        persistentImageLayer.opacity = 1.0F;
        clearRetainedMetalLayer();
        if (holdingPreviousFrame && !persistentSDRTileLayer.hidden)
            clearPersistentSDRTileSurface();
        viewportBackgroundLayer.hidden = NO;
        metalLayer.opacity = 0.0F;
        metalLayer.hidden = YES;
        updatePersistentSurfaceGeometry(latestViewportSize, latestCorners);

        holdingPreviousFrame = false;
        presentationState->hdrPrepared = YES;
        state.drawableGeometryMatches = true;
        state.transitionProgress = 1.0F;
        if (firstReveal && presentationActiveRequested) {
            presentationState->firstFrameSubmitted = YES;
            presentationContainerLayer.hidden = NO;
            presentationContainerLayer.opacity = 1.0F;
            setExtendedDynamicRangeEnabled(imageIsHDR);
            const auto gate = persistentSurfaceGate;
            const auto generation = presentationState->generation;
            const auto transition = presentationTransitionGeneration;
            // The layer has submitted content. Keep the Qt proxy until Core
            // Animation completes the transaction for this image generation.
            [CATransaction setCompletionBlock:^{
                dispatch_async(dispatch_get_main_queue(), ^{
                    auto *owner = static_cast<Impl *>(gate->owner.load());
                    if (!owner || owner->presentationState->generation != generation
                        || owner->presentationTransitionGeneration != transition
                        || !owner->presentationActiveRequested)
                        return;
                    owner->presentationState->firstFramePresented = YES;
                    owner->frameFlow->firstVisibleFrameUsesFinalHeadroom.store(true);
                    owner->frameFlow->presentedBrightnessProgress.store(1.0F);
                });
            }];
        } else {
            setExtendedDynamicRangeEnabled(
                    imageIsHDR && (presentationActiveRequested || presentationAnimationInFlight));
        }
        [CATransaction commit];
        renderPending = false;
        displayLink.paused = YES;
    }

    void installPersistentSurface(CGImageRef surface, const double preparationMilliseconds,
                                  QvImage::ResourceReservation reservation = { })
    {
        persistentSurfacePreparationInFlight = false;
        state.persistentHDRSurfacePreparationMilliseconds = preparationMilliseconds;
        if (!surface) {
            persistentSurfaceUnavailable = true;
            render(latestViewportSize, latestCorners, 1.0, false);
            return;
        }

        const auto previous = persistentImage;
        persistentImage = CGImageRetain(surface);
        if (previous)
            CGImageRelease(previous);
        persistentSurfaceReady = true;
        state.persistentHDRSurfaceBytes =
                static_cast<quint64>(CGImageGetBytesPerRow(surface)) * CGImageGetHeight(surface);
        if (reservation)
            reservation->resize(state.persistentHDRSurfaceBytes * 2);
        else
            reservation = QvImage::reserveResources(state.persistentHDRSurfaceBytes * 2, true);
        persistentResources = std::move(reservation);
        presentPersistentSurface();
    }

    void schedulePersistentSurfacePreparation()
    {
        if (persistentSurfacePreparationInFlight || persistentSurfaceUnavailable)
            return;
#ifdef FOVELLE_HDR_SURFACE_TESTING
        if (qEnvironmentVariableIsSet("FOVELLE_TEST_HDR_FORCE_METAL")) {
            persistentSurfaceUnavailable = true;
            return;
        }
#endif

        CIImage *source = image->hdrCIImage();
        const CGRect extent = CGRectIntegral(source.extent);
        constexpr quint64 maximumPersistentBytes = 512ULL * 1024ULL * 1024ULL;
        if (!source || !persistentContext || !persistentSurfaceQueue || CGRectIsEmpty(extent)
            || !std::isfinite(extent.size.width) || !std::isfinite(extent.size.height)
            || extent.size.width > 16384 || extent.size.height > 16384
            || extent.size.width * extent.size.height > maximumPersistentBytes / 8ULL) {
            persistentSurfaceUnavailable = true;
            return;
        }

        const auto footprint =
                ImageDecoding::estimate(image->rendererMetadata().pixelSize, 24, 256);
        const auto reservation = QvImage::reserveResources(footprint.bytes, true);
        persistentSurfacePreparationInFlight = true;
        const auto gate = persistentSurfaceGate;
        const quint64 serial = ++gate->surfaceSerial;
        const float contentHeadroom = std::max(1.0F, state.contentHeadroom);
        [source retain];
        CIContext *surfaceContext = [persistentContext retain];
        CGColorSpaceRef surfaceColorSpace = CGColorSpaceRetain(outputColorSpace);
#ifdef FOVELLE_HDR_SURFACE_TESTING
        const int testDelay = qBound(
                0, qEnvironmentVariableIntValue("FOVELLE_TEST_PERSISTENT_SURFACE_DELAY_MS"), 2000);
#endif
        dispatch_async(persistentSurfaceQueue, ^{
            @autoreleasepool {
                if (gate->surfaceSerial.load() == serial) {
#ifdef FOVELLE_HDR_SURFACE_TESTING
                    QThread::msleep(static_cast<unsigned long>(testDelay));
#endif
                    if (gate->surfaceSerial.load() == serial) {
                        const CFTimeInterval started = CACurrentMediaTime();
                        CGImageRef surface = [surfaceContext createCGImage:source
                                                                  fromRect:extent
                                                                    format:kCIFormatRGBAh
                                                                colorSpace:surfaceColorSpace
                                                                  deferred:NO];
                        CGImageRef tagged = surface
                                ? CGImageCreateCopyWithContentHeadroom(contentHeadroom, surface)
                                : nullptr;
                        if (surface)
                            CGImageRelease(surface);
                        [surfaceContext clearCaches];
                        const double elapsed = (CACurrentMediaTime() - started) * 1000.0;
                        dispatch_async(dispatch_get_main_queue(), ^{
                            auto *owner = static_cast<Impl *>(gate->owner.load());
                            if (owner && gate->surfaceSerial.load() == serial)
                                owner->installPersistentSurface(tagged, elapsed, reservation);
                            if (tagged)
                                CGImageRelease(tagged);
                        });
                    }
                }
                [source release];
                [surfaceContext release];
                CGColorSpaceRelease(surfaceColorSpace);
            }
        });
    }

    int maximumFramesPerSecondForCurrentDisplay() const
    {
        NSScreen *screen = nativeView.window.screen ?: NSScreen.mainScreen;
        if (!screen)
            return 60;
        return std::max<NSInteger>(1, screen.maximumFramesPerSecond);
    }

    void configureDisplayLinkFrameRate(CAMetalDisplayLink *link)
    {
        if (!link)
            return;

        const int displayMaximum = maximumFramesPerSecondForCurrentDisplay();
        state.displayMaximumFramesPerSecond = displayMaximum;
        if (imageIsHDR) {
            const float maximum = std::min<float>(120.0F, displayMaximum);
            const float minimum = std::min<float>(80.0F, maximum);
            link.preferredFrameRateRange = CAFrameRateRangeMake(minimum, maximum, maximum);
            state.requestedFrameRateMinimum = minimum;
            state.requestedFrameRateMaximum = maximum;
            state.requestedFrameRatePreferred = maximum;
            state.displayCanPresent180FPS = false;
            return;
        }

        const auto policy = QVCocoaFunctions::sdrFrameRatePolicy(displayMaximum);
        link.preferredFrameRateRange = CAFrameRateRangeMake(static_cast<float>(policy.minimum),
                                                            static_cast<float>(policy.maximum),
                                                            static_cast<float>(policy.preferred));
        state.requestedFrameRateMinimum = static_cast<float>(policy.minimum);
        state.requestedFrameRateMaximum = static_cast<float>(policy.maximum);
        state.requestedFrameRatePreferred = static_cast<float>(policy.preferred);
        state.displayCanPresent180FPS = policy.displayCanPresent180FPS;
    }

    CAMetalLayer *createMetalLayer(const bool edrEnabled)
    {
        CAMetalLayer *layer = [[CAMetalLayer layer] retain];
        layer.device = device;
        layer.pixelFormat = MTLPixelFormatRGBA16Float;
        layer.framebufferOnly = NO;
        layer.opaque = YES;
        layer.colorspace = outputColorSpace;
        layer.wantsExtendedDynamicRangeContent = edrEnabled;
        layer.presentsWithTransaction = NO;
        layer.allowsNextDrawableTimeout = YES;
        layer.maximumDrawableCount = 3;
        layer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
        if (@available(macOS 15.0, *))
            layer.toneMapMode =
                    compositorMapsMetalHDR() ? CAToneMapModeAutomatic : CAToneMapModeNever;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *))
            layer.preferredDynamicRange = edrEnabled ? CADynamicRangeHigh : CADynamicRangeStandard;
#endif
        layer.hidden = YES;
        layer.opacity = 0.0F;
        return layer;
    }

    bool rebuildDisplayLinkForDrawableResize(CAMetalLayer *layer)
    {
        if (!displayLink || !displayLinkDelegate)
            return false;
        if (@available(macOS 14.0, *)) {
            CAMetalDisplayLink *replacement = [[CAMetalDisplayLink alloc] initWithMetalLayer:layer];
            if (!replacement)
                return false;

            CAMetalDisplayLink *previous = displayLink;
            previous.paused = YES;
            previous.delegate = nil;
            [previous invalidate];

            replacement.delegate = displayLinkDelegate;
            replacement.preferredFrameLatency = 1.0F;
            configureDisplayLinkFrameRate(replacement);
            replacement.paused = YES;
            [replacement addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
            displayLink = replacement;
            [presentationState setMetalDisplayLink:displayLink];
            [previous release];
            ++state.displayLinkRebuildCount;
            return true;
        }
        return false;
    }

    void retainVisibleMetalLayer(const CGSize newDrawableSize)
    {
        // The visible drawable and its metadata stay together while the new
        // Metal layer prepares and presents the incoming image.
        CAMetalLayer *replacement = createMetalLayer(state.wantsExtendedDynamicRangeContent);
        replacement.drawableSize = newDrawableSize;
        if (!rebuildDisplayLinkForDrawableResize(replacement)) {
            [replacement release];
            return;
        }
        retainedMetalLayer = metalLayer;
        metalLayer = replacement;
        [presentationState setMetalLayer:metalLayer];
        [presentationContainerLayer addSublayer:metalLayer];
    }

    void clearRetainedMetalLayer()
    {
        [retainedMetalLayer removeFromSuperlayer];
        [retainedMetalLayer release];
        retainedMetalLayer = nil;
    }

    bool setImage(const HDRImagePtr &newImage, bool retainPrevious)
    {
        return setImageGraph(std::dynamic_pointer_cast<const NativeMetalImageGraph>(newImage),
                             retainPrevious);
    }

    bool setSequenceFrame(const HDRImagePtr &newImage)
    {
        const auto graph = std::dynamic_pointer_cast<const NativeMetalImageGraph>(newImage);
        if (!image || !image->sequenceSurface() || !graph || !graph->sequenceSurface())
            return false;

        image = graph;
        imageIsHDR = graph->isHDR();
        state.imageActive = true;
        state.sdrImageActive = !imageIsHDR;
        state.contentHeadroom = graph->rendererMetadata().contentHeadroom;
        state.hasGainMap = graph->rendererMetadata().hasISOGainMap
                || graph->rendererMetadata().hasAppleGainMap;
        installPersistentSurface(graph->sequenceSurface(), 0.0);
        return true;
    }

    bool setSDRImage(const SDRImagePtr &newImage, bool retainPrevious)
    {
        return setImageGraph(std::dynamic_pointer_cast<const NativeSDRGraph>(newImage),
                             retainPrevious);
    }

    bool setImageGraph(const std::shared_ptr<const NativeMetalImageGraph> &nativeImage,
                       bool retainPrevious)
    {
        const bool canHoldPrevious = retainPrevious && presentationActiveRequested && image
                && nativeImage && currentPresentationOpacity() >= 0.999F
                && (presentationState->firstFramePresented || holdingPreviousFrame);
        const bool keepMetal = canHoldPrevious
                && (retainedMetalLayer || (!metalLayer.hidden && metalLayer.opacity >= 0.999F));
        const bool keepPersistent = canHoldPrevious && persistentImage
                && !persistentImageLayer.hidden && persistentImageLayer.opacity >= 0.999F;
        const bool keepTiles = canHoldPrevious && nativeImage->isHDR()
                && !persistentSDRTileLayer.hidden && persistentSDRTileLayer.opacity >= 0.999F;
        const bool previousEDR = state.wantsExtendedDynamicRangeContent;
        holdingPreviousFrame = keepMetal || keepPersistent || keepTiles;
        if (displayLink)
            displayLink.paused = YES;
        if (renderQueue)
            dispatch_sync(renderQueue, ^{ });
        renderPending = false;
        pendingViewportSize = { };
        pendingCorners.clear();
        pendingLinearProgress = 0.0;
        pendingRequestTimestamp = 0.0;
        pendingInteractive = false;
        interactiveKeepAliveUntil = 0.0;
        frameFlow = std::make_shared<HDRFrameFlowState>();
        clearPreparedImages();
        if (keepTiles)
            persistentSDRTileSurfaceReady = false;
        else
            clearPersistentSDRTileSurface();
        // The context is intentionally long-lived for one interactive view,
        // but intermediates from the previous source are no longer reusable.
        // Release them only on image replacement, never on zoom or pan.
        if (context)
            [context clearCaches];
        metalHeadroomFrom = 1.0F;
        metalHeadroomTo = 1.0F;
        metalHeadroomPresentedAt = 0.0;
        metalHeadroomElapsed = 0.0;
        persistentSurfaceUnavailable = false;
        image = nativeImage;
        imageIsHDR = nativeImage && nativeImage->isHDR();
        // SDR requests 180...240 Hz only when the window's display can
        // physically present it. Lower-refresh displays use their exact maximum
        // instead of advertising an impossible cadence. HDR keeps its separate
        // sustainable 80...120 Hz graph budget.
        configureDisplayLinkFrameRate(displayLink);
        [presentationState resetForImage];
        ++presentationTransitionGeneration;
        presentationAnimationInFlight = false;
        discardPersistentSurface(keepPersistent);
        latestViewportSize = { };
        latestCorners.clear();
        state.imageActive = nativeImage != nullptr;
        if (!nativeImage) {
            drawableResources.reset();
            accountedDrawableSize = { };
        }
        state.sdrImageActive = nativeImage != nullptr && !imageIsHDR;
        state.firstFrameSubmitted = false;
        state.firstFramePresented = false;
        state.hdrPreparationInFlight = false;
        state.hdrPrepared = false;
        state.preparedGeometryActive = false;
        state.bootstrappingEDR = false;
        state.requestedDrawableWidth = 0;
        state.requestedDrawableHeight = 0;
        state.actualTextureWidth = 0;
        state.actualTextureHeight = 0;
        state.drawableGeometryMatches = false;
        state.layerOpacity = 0.0F;
        state.geometryGeneration = presentationState->generation;
        state.geometryResetCount = 0;
        state.renderRequestCount = 0;
        state.coalescedRenderRequestCount = 0;
        state.displayLinkCallbackCount = 0;
        state.displayLinkRebuildCount = 0;
        state.deferredDisplayLinkCallbackCount = 0;
        state.requestedRenderGeneration = 0;
        state.submittedRenderGeneration = 0;
        state.presentedRenderGeneration = 0;
        state.presentedFrameCount = 0;
        state.missedTargetDeadlineCount = 0;
        state.framesInFlight = 0;
        state.displayLinkInteractiveSubmissionCount = 0;
        state.compositorGeometryUpdateCount = 0;
        state.compositorInteractiveSubmissionCount = 0;
        state.firstVisibleFrameUsesFinalHeadroom = false;
        state.presentationActiveRequested = presentationActiveRequested;
        state.presentationAnimationInFlight = false;
        state.transitionProgress = 0.0F;
        state.displayCurrentHeadroom = 1.0F;
        state.displayPotentialHeadroom = 1.0F;
        state.displayRenderingHeadroom = 1.0F;
        state.displayHeadroomOverridden = false;
        state.displayCurrentHeadroomOverridden = false;
        state.usesLayerContentsHeadroomTag = false;
        state.layerContentsHeadroom = 0.0F;
        state.targetHeadroom = 1.0F;
        state.renderCount = 0;
        state.lastRenderMilliseconds = 0.0;
        state.lastGPUExecutionMilliseconds = 0.0;
        state.lastPresentedIntervalMilliseconds = 0.0;
        state.lastRequestToPresentationMilliseconds = 0.0;
        state.maximumInteractiveRenderMilliseconds = 0.0;
        state.maximumInteractiveGPUExecutionMilliseconds = 0.0;
        state.usesMaterializedSDRTiles = false;
        state.usesSDRFullSingleImage = false;
        state.usesPersistentSDRTileSurface = false;
        state.sdrAuthoritativePresentedFrameCount = 0;
        state.sdrMaterializedBytes = 0;
        state.sdrTileCount = 0;
        state.sdrVisibleTileCount = 0;
        pendingRenderGeneration = 0;
        if (nativeImage) {
            const HDRMetadata &metadata = nativeImage->rendererMetadata();
            state.isRaw = metadata.isRaw;
            state.hasGainMap = metadata.hasAppleGainMap || metadata.hasISOGainMap;
            state.contentHeadroom = metadata.contentHeadroom;
            if (const auto nativeSDR =
                        std::dynamic_pointer_cast<const NativeSDRGraph>(nativeImage)) {
                state.usesMaterializedSDRTiles = true;
                state.sdrMaterializedBytes = nativeSDR->materializedBytes();
                state.sdrTileCount = nativeSDR->sourceTiles().size();
                state.usesSDRFullSingleImage = nativeSDR->fullSingleCIImage() != nil;
                state.usesPersistentSDRTileSurface = installPersistentSDRTileSurface(*nativeSDR);
            }
        } else {
            state.isRaw = false;
            state.hasGainMap = false;
            state.contentHeadroom = 1.0F;
        }

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [presentationContainerLayer removeAnimationForKey:@"fovelle.hdr.presentation"];
        presentationContainerLayer.hidden = !holdingPreviousFrame;
        presentationContainerLayer.opacity = holdingPreviousFrame ? 1.0F : 0.0F;
        metalLayer.hidden = nativeImage == nullptr;
        metalLayer.opacity = keepMetal && !retainedMetalLayer ? 1.0F : 0.0F;
        if (!keepMetal)
            clearRetainedMetalLayer();
        if (keepTiles)
            viewportBackgroundLayer.hidden = NO;
        if (!nativeImage) {
            viewportBackgroundLayer.hidden = YES;
            persistentSDRTileLayer.hidden = YES;
            persistentSDRTileLayer.opacity = 0.0F;
            persistentImageLayer.hidden = YES;
            persistentImageLayer.opacity = 0.0F;
        }
        [CATransaction commit];
        state.layerOpacity = holdingPreviousFrame ? 1.0F : 0.0F;
        setExtendedDynamicRangeEnabled(nativeImage && presentationActiveRequested
                                       && (imageIsHDR || (holdingPreviousFrame && previousEDR)));
        if (imageIsHDR && !image->sequenceSurface() && state.rendererAvailable)
            schedulePersistentSurfacePreparation();
        return nativeImage != nullptr && state.rendererAvailable;
    }

    void invalidateGeometry()
    {
        if (!image)
            return;

        if (image->sequenceSurface() || !persistentSurfaceUnavailable) {
            // Materialization is independent of the viewport. Its callback
            // will wait for the next valid geometry before publishing.
            latestViewportSize = { };
            latestCorners.clear();
            return;
        }

        renderPending = false;
        interactiveKeepAliveUntil = 0.0;
        if (displayLink)
            displayLink.paused = YES;
        if (renderQueue)
            dispatch_sync(renderQueue, ^{ });
        clearPreparedImages();
        [presentationState resetForImage];
        if (!holdingPreviousFrame)
            discardPersistentSurface(false);
        state.firstFrameSubmitted = false;
        state.firstFramePresented = false;
        state.hdrPreparationInFlight = false;
        state.hdrPrepared = false;
        state.preparedGeometryActive = false;
        state.transitionProgress = 0.0F;
        state.geometryGeneration = presentationState->generation;
        ++state.geometryResetCount;

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [presentationContainerLayer removeAnimationForKey:@"fovelle.hdr.presentation"];
        if (!holdingPreviousFrame) {
            presentationContainerLayer.hidden = YES;
            presentationContainerLayer.opacity = 0.0F;
            metalLayer.hidden = NO;
            metalLayer.opacity = 1.0F;
        }
        [CATransaction commit];
        ++presentationTransitionGeneration;
        presentationAnimationInFlight = false;
        state.layerOpacity = holdingPreviousFrame ? 1.0F : 0.0F;
    }

    void clearPreparedImages()
    {
        [preparedHDRImage release];
        [preparedSDRImage release];
        [preparationTexture release];
        preparedHDRImage = nil;
        preparedSDRImage = nil;
        preparationTexture = nil;
    }

    CIImage *preparedDisplayImage(const float targetHeadroom)
    {
        return hdrBrightnessDisplayImage(*image, preparedSDRImage, preparedHDRImage, targetHeadroom,
                                         1.0F);
    }

    void syncPresentationDiagnostics()
    {
        state.firstFrameSubmitted = presentationState->firstFrameSubmitted;
        state.firstFramePresented = presentationState->firstFramePresented;
        state.hdrPreparationInFlight =
                persistentSurfacePreparationInFlight || presentationState->hdrPreparationInFlight;
        state.hdrPrepared = presentationState->hdrPrepared;
        state.framesInFlight = frameFlow ? frameFlow->framesInFlight.load() : 0;
        state.frameInFlight = state.framesInFlight > 0;
        state.presentedFrameCount = frameFlow ? frameFlow->presentedFrameCount.load() : 0;
        state.presentedRenderGeneration =
                frameFlow ? frameFlow->presentedRenderGeneration.load() : 0;
        state.missedTargetDeadlineCount =
                frameFlow ? frameFlow->missedTargetDeadlineCount.load() : 0;
        state.lastPresentedIntervalMilliseconds =
                frameFlow ? frameFlow->lastPresentedIntervalMilliseconds.load() : 0.0;
        state.lastGPUExecutionMilliseconds =
                frameFlow ? frameFlow->lastGPUExecutionMilliseconds.load() : 0.0;
        state.maximumInteractiveRenderMilliseconds =
                frameFlow ? frameFlow->maximumInteractiveRenderMilliseconds.load() : 0.0;
        state.maximumInteractiveGPUExecutionMilliseconds =
                frameFlow ? frameFlow->maximumInteractiveGPUExecutionMilliseconds.load() : 0.0;
        state.lastRequestToPresentationMilliseconds =
                frameFlow ? frameFlow->lastRequestToPresentationMilliseconds.load() : 0.0;
        state.firstVisibleFrameUsesFinalHeadroom =
                frameFlow && frameFlow->firstVisibleFrameUsesFinalHeadroom.load();
        state.sdrAuthoritativePresentedFrameCount =
                frameFlow ? frameFlow->sdrAuthoritativePresentedFrameCount.load() : 0;
        state.displayLinkPaused = displayLink ? displayLink.paused : true;
        NSWindow *window = nativeView.window;
        state.nativeWindowNumber = window ? static_cast<int>(window.windowNumber) : 0;
        if (window) {
            // NSWindow uses a bottom-left Cocoa global coordinate system,
            // while screencapture window bounds and Qt global points use the
            // primary display's top-left. Convert the full frame (including
            // title bar), because `screencapture -l` captures that frame.
            const NSRect frame = window.frame;
            NSScreen *primaryScreen = NSScreen.screens.firstObject;
            const CGFloat primaryTop = primaryScreen ? NSMaxY(primaryScreen.frame) : NSMaxY(frame);
            state.nativeWindowGlobalX = static_cast<int>(std::lround(NSMinX(frame)));
            state.nativeWindowGlobalY = static_cast<int>(std::lround(primaryTop - NSMaxY(frame)));
        } else {
            state.nativeWindowGlobalX = 0;
            state.nativeWindowGlobalY = 0;
        }
        state.layerOpacity = currentPresentationOpacity();
        state.holdingPreviousFrame = holdingPreviousFrame;
        state.presentedBrightnessProgress =
                frameFlow ? frameFlow->presentedBrightnessProgress.load() : 0.0F;
        state.maximumPresentedBrightnessStep =
                frameFlow ? frameFlow->maximumPresentedBrightnessStep.load() : 0.0;
        state.presentedIntermediateBrightnessFrames =
                frameFlow ? frameFlow->presentedIntermediateBrightnessFrames.load() : 0;
        state.presentationActiveRequested = presentationActiveRequested;
        state.presentationAnimationInFlight = presentationAnimationInFlight ||
                [presentationContainerLayer animationForKey:@"fovelle.hdr.presentation"] != nil;
        state.nativeSurfacePrepared = persistentSurfaceReady || persistentSDRTileSurfaceReady
                || presentationState->hdrPrepared;
        state.persistentHDRSurfaceReady =
                persistentSurfaceReady && presentationState->firstFramePresented;
    }

    std::optional<CGAffineTransform> sourceToTextureTransform(const CGRect sourceExtent,
                                                              const QSize &viewportSize,
                                                              const QPolygonF &corners,
                                                              const CGSize textureSize) const
    {
        if (viewportSize.isEmpty() || corners.size() < 4 || textureSize.width <= 0
            || textureSize.height <= 0 || CGRectIsEmpty(sourceExtent)
            || sourceExtent.size.width <= 0 || sourceExtent.size.height <= 0)
            return std::nullopt;

        // A drawable can briefly belong to the previous CAMetalLayer pool
        // after a resize. Derive coordinates from the texture that will
        // actually receive the pixels, never from an assumed Retina scale.
        const CGFloat scaleX = textureSize.width / viewportSize.width();
        const CGFloat scaleY = textureSize.height / viewportSize.height();
        const auto destinationPoint = [&](const QPointF &point) {
            return CGPointMake(point.x() * scaleX, (viewportSize.height() - point.y()) * scaleY);
        };
        const CGPoint destinationBottomLeft = destinationPoint(corners.at(3));
        const CGPoint destinationBottomRight = destinationPoint(corners.at(2));
        const CGPoint destinationTopLeft = destinationPoint(corners.at(0));
        const CGFloat a =
                (destinationBottomRight.x - destinationBottomLeft.x) / sourceExtent.size.width;
        const CGFloat b =
                (destinationBottomRight.y - destinationBottomLeft.y) / sourceExtent.size.width;
        const CGFloat c =
                (destinationTopLeft.x - destinationBottomLeft.x) / sourceExtent.size.height;
        const CGFloat d =
                (destinationTopLeft.y - destinationBottomLeft.y) / sourceExtent.size.height;
        const CGFloat tx =
                destinationBottomLeft.x - a * sourceExtent.origin.x - c * sourceExtent.origin.y;
        const CGFloat ty =
                destinationBottomLeft.y - b * sourceExtent.origin.x - d * sourceExtent.origin.y;
        return CGAffineTransformMake(a, b, c, d, tx, ty);
    }

    CIImage *backgroundImageForTexture(const CGRect destinationBounds, const CGFloat scaleX,
                                       const CGFloat scaleY) const
    {
        // QColor stores these constants in sRGB. Keep that source tag so
        // ColorSync converts the exact Qt theme color into extended-linear P3
        // instead of interpreting gamma-encoded components as linear values.
        CIImage *clearImage = nil;
        if (checkerboardBackground && !imageIsHDR) {
            CIFilter *checkerboard = [CIFilter filterWithName:@"CICheckerboardGenerator"];
            CIColor *white = [CIColor colorWithRed:1.0
                                             green:1.0
                                              blue:1.0
                                             alpha:1.0
                                        colorSpace:backgroundColorSpace];
            CIColor *gray = [CIColor colorWithRed:0.8
                                            green:0.8
                                             blue:0.8
                                            alpha:1.0
                                       colorSpace:backgroundColorSpace];
            [checkerboard setValue:[CIVector vectorWithX:0.0 Y:0.0] forKey:kCIInputCenterKey];
            [checkerboard setValue:white forKey:@"inputColor0"];
            [checkerboard setValue:gray forKey:@"inputColor1"];
            [checkerboard setValue:@(16.0 * std::max(scaleX, scaleY)) forKey:kCIInputWidthKey];
            [checkerboard setValue:@1.0 forKey:kCIInputSharpnessKey];
            clearImage = [checkerboard.outputImage imageByCroppingToRect:destinationBounds];
        }
        if (!clearImage) {
            CIColor *clearColor = [CIColor colorWithRed:backgroundColor.redF()
                                                  green:backgroundColor.greenF()
                                                   blue:backgroundColor.blueF()
                                                  alpha:1
                                             colorSpace:backgroundColorSpace];
            clearImage =
                    [[CIImage imageWithColor:clearColor] imageByCroppingToRect:destinationBounds];
        }
        return clearImage;
    }

    CIImage *scaleImage(CIImage *source, const CGAffineTransform &transform) const
    {
        if (smoothScalingMode == Qv::SmoothScalingMode::Disabled)
            source = [source imageBySamplingNearest];
        const bool highQuality = smoothScalingMode == Qv::SmoothScalingMode::Expensive
                || (smoothScalingMode == Qv::SmoothScalingMode::Bilinear
                    && needsMinificationPrefilter(transform));
        return [source imageByApplyingTransform:transform highQualityDownsample:highQuality];
    }

    CIImage *imageForTexture(CIImage *source, const QSize &viewportSize, const QPolygonF &corners,
                             const CGSize textureSize)
    {
        if (!source)
            return nil;
        const auto transform =
                sourceToTextureTransform(source.extent, viewportSize, corners, textureSize);
        if (!transform)
            return nil;
        source = scaleImage(source, *transform);
        const CGRect destinationBounds = CGRectMake(0, 0, textureSize.width, textureSize.height);
        const CGFloat scaleX = textureSize.width / viewportSize.width();
        const CGFloat scaleY = textureSize.height / viewportSize.height();
        CIImage *clearImage = backgroundImageForTexture(destinationBounds, scaleX, scaleY);
        return [[source imageByCroppingToRect:destinationBounds]
                imageByCompositingOverImage:clearImage];
    }

    CIImage *tiledSDRImageForTexture(const NativeSDRGraph &nativeImage, const QSize &viewportSize,
                                     const QPolygonF &corners, const CGSize textureSize)
    {
        const QSize sourceSize = nativeImage.pixelSize();
        const CGRect sourceExtent = CGRectMake(0, 0, sourceSize.width(), sourceSize.height());
        const auto transform =
                sourceToTextureTransform(sourceExtent, viewportSize, corners, textureSize);
        if (!transform)
            return nil;

        if (nativeImage.fullSingleCIImage()) {
            state.usesSDRFullSingleImage = true;
            state.sdrVisibleTileCount = 0;
            return imageForTexture(nativeImage.fullSingleCIImage(), viewportSize, corners,
                                   textureSize);
        }
        state.usesSDRFullSingleImage = false;

        const CGRect destinationBounds = CGRectMake(0, 0, textureSize.width, textureSize.height);
        const CGFloat scaleX = textureSize.width / viewportSize.width();
        const CGFloat scaleY = textureSize.height / viewportSize.height();
        CIImage *composite = backgroundImageForTexture(destinationBounds, scaleX, scaleY);
        int visibleTileCount = 0;
        for (const NativeSDRGraph::Tile &tile : nativeImage.sourceTiles()) {
            const CGRect transformedCore = CGRectApplyAffineTransform(tile.coreRect, *transform);
            const CGRect outputRect = CGRectIntersection(transformedCore, destinationBounds);
            if (CGRectIsNull(outputRect) || CGRectIsEmpty(outputRect))
                continue;

            // SamplingBorder pixels live outside coreRect. They remain
            // available to Core Image's affine sampler, then output is clipped
            // back to the nonoverlapping core so adjacent tiles cannot create
            // translucent seams or double-composite alpha.
            CIImage *placed = [tile.image imageByApplyingTransform:CGAffineTransformMakeTranslation(
                                                                           tile.dataRect.origin.x,
                                                                           tile.dataRect.origin.y)];
            CIImage *transformed = scaleImage(placed, *transform);
            transformed = [transformed imageByCroppingToRect:outputRect];
            composite = [transformed imageByCompositingOverImage:composite];
            ++visibleTileCount;
        }
        state.sdrVisibleTileCount = visibleTileCount;
        return composite;
    }

    void revealAfterPresentation(id<CAMetalDrawable> drawable, id<MTLCommandBuffer> commandBuffer,
                                 const bool finalHeadroom, const QSize &viewportSize,
                                 const QPolygonF &corners)
    {
        if (presentationState->firstFrameSubmitted || !state.drawableGeometryMatches
            || (imageIsHDR && (!presentationState->hdrPrepared || !finalHeadroom)))
            return;

        presentationState->firstFrameSubmitted = YES;
        const NSUInteger frameGeneration = presentationState->generation;
        QVHDRPresentationState *gate = presentationState;
        const auto ownerGate = persistentSurfaceGate;
        const auto visibleFlow = frameFlow;
        const QSize submittedViewport = viewportSize;
        const QPolygonF submittedCorners = corners;
        void (^revealLayer)(void) = ^{
            auto *owner = static_cast<Impl *>(ownerGate->owner.load());
            if (!owner || gate->generation != frameGeneration || !gate->metalLayer)
                return;
            if (owner->latestViewportSize != submittedViewport
                || owner->latestCorners != submittedCorners) {
                gate->firstFrameSubmitted = NO;
                owner->render(owner->latestViewportSize, owner->latestCorners, 1.0, false);
                return;
            }
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            gate->metalLayer.hidden = NO;
            gate->metalLayer.opacity = 1.0F;
            gate->firstFramePresented = YES;
            if (visibleFlow)
                visibleFlow->firstVisibleFrameUsesFinalHeadroom.store(finalHeadroom);
            // The new opaque drawable now covers any retained surface.
            owner->holdingPreviousFrame = false;
            owner->clearRetainedMetalLayer();
            if (!owner->persistentSurfaceReady && owner->persistentImage)
                owner->discardPersistentSurface(false);
            if (!owner->persistentSDRTileSurfaceReady && !owner->persistentSDRTileLayer.hidden)
                owner->clearPersistentSDRTileSurface();
            owner->applyPresentationTarget(false);
            [CATransaction commit];
        };

        if ([drawable respondsToSelector:@selector(addPresentedHandler:)]) {
            [drawable addPresentedHandler:^(id<MTLDrawable>) {
                dispatch_async(dispatch_get_main_queue(), revealLayer);
            }];
        } else {
            [commandBuffer addCompletedHandler:^(id<MTLCommandBuffer>) {
                dispatch_async(dispatch_get_main_queue(), revealLayer);
            }];
        }

        [commandBuffer addCompletedHandler:^(id<MTLCommandBuffer> completedBuffer) {
            if (completedBuffer.status != MTLCommandBufferStatusError)
                return;
            dispatch_async(dispatch_get_main_queue(), ^{
                if (gate->generation != frameGeneration || gate->firstFramePresented)
                    return;
                gate->firstFrameSubmitted = NO;
                auto *owner = static_cast<Impl *>(ownerGate->owner.load());
                if (owner)
                    owner->render(owner->latestViewportSize, owner->latestCorners, 1.0, false);
            });
        }];
    }

    void scheduleHDRPreparation(const QSize &viewportSize, const QPolygonF &corners,
                                const CGSize textureSize)
    {
        if (presentationState->hdrPrepared || presentationState->hdrPreparationInFlight)
            return;

        if (!imageIsHDR) {
            presentationState->hdrPrepared = YES;
            return;
        }

        CIImage *sdrSource = image->sdrCIImage();
        CIImage *hdrSource = image->hdrCIImage();
        if (!sdrSource || !hdrSource)
            return;

        clearPreparedImages();
        MTLTextureDescriptor *descriptor = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
                                             width:static_cast<NSUInteger>(textureSize.width)
                                            height:static_cast<NSUInteger>(textureSize.height)
                                         mipmapped:NO];
        descriptor.storageMode = MTLStorageModePrivate;
        descriptor.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite
                | MTLTextureUsageRenderTarget;
        preparationTexture = [device newTextureWithDescriptor:descriptor];
        id<MTLCommandBuffer> preparationBuffer = [commandQueue commandBuffer];
        if (!preparationTexture || !preparationBuffer) {
            clearPreparedImages();
            return;
        }

        // Cache the high-precision source graphs, before viewport transforms
        // and crops. Caching the final viewport image makes Core Image's
        // intermediate ROI geometry-dependent: after zooming or panning a
        // later evaluation can expose only the tiles resolved for an earlier
        // crop (visible as black bands or stale pixels). The source-space
        // intermediate remains valid while every visible frame is freshly
        // transformed and composited across the entire drawable.
        if (image->rendererMetadata().usesProcessedRawPreview) {
            // The DNG HDR graph already contains a half-resolution auxiliary
            // gain map.  Inserting an intermediate *after* applying that map
            // can freeze Core Image's first reduced ROI (4032x3024) into an
            // otherwise 8064x6048 extent, so the next viewport evaluation has
            // valid pixels only in one quadrant.  Both source images were
            // loaded with kCIImageCacheImmediately; retain their complete
            // public representations and let Core Image evaluate the gain-map
            // graph for the current ROI.
            preparedSDRImage = [sdrSource retain];
            preparedHDRImage = [hdrSource retain];
        } else {
            preparedSDRImage = [[sdrSource imageByInsertingIntermediate:YES] retain];
            preparedHDRImage = [[hdrSource imageByInsertingIntermediate:YES] retain];
        }
        if (!preparedSDRImage || !preparedHDRImage) {
            clearPreparedImages();
            return;
        }
        presentationState->hdrPreparationInFlight = YES;
        const NSUInteger preparationGeneration = presentationState->generation;
        QVHDRPresentationState *gate = presentationState;
        const CGRect bounds = CGRectMake(0, 0, textureSize.width, textureSize.height);
        CIImage *finalDisplayImage = compositorMapsMetalHDR()
                ? preparedHDRImage
                : preparedDisplayImage(displayTargetHeadroom());
        CIImage *preparedHDRFrame =
                imageForTexture(finalDisplayImage, viewportSize, corners, textureSize);
        if (!preparedHDRFrame) {
            clearPreparedImages();
            presentationState->hdrPreparationInFlight = NO;
            return;
        }

        // Compile the opening ROI and several representative 4x interaction
        // ROIs on the renderer queue. Complete source preparation prevents
        // shader compilation and full-texture reads from blocking AppKit or
        // exposing a partially evaluated source frame. RAW
        // gain-map graphs can specialize their ROI on first evaluation; a
        // small cross-shaped warm set prevents the first few drag samples from
        // paying that compilation cost after the user zooms.
        QPolygonF interactionWarmCorners = corners;
        const QPointF viewportCenter(viewportSize.width() / 2.0, viewportSize.height() / 2.0);
        for (QPointF &corner : interactionWarmCorners)
            corner = viewportCenter + (corner - viewportCenter) * 4.0 + QPointF(11.0, 7.0);
        NSMutableArray *interactionWarmFrames = [[NSMutableArray alloc] initWithCapacity:5];
        const QPointF warmOffsets[] = {
            QPointF(0.0, 0.0),
            QPointF(viewportSize.width() * 0.25, 0.0),
            QPointF(-viewportSize.width() * 0.25, 0.0),
            QPointF(0.0, viewportSize.height() * 0.25),
            QPointF(0.0, -viewportSize.height() * 0.25),
        };
        for (const QPointF &offset : warmOffsets) {
            QPolygonF sampleCorners = interactionWarmCorners;
            for (QPointF &corner : sampleCorners)
                corner += offset;
            CIImage *warmFrame =
                    imageForTexture(finalDisplayImage, viewportSize, sampleCorners, textureSize);
            if (warmFrame)
                [interactionWarmFrames addObject:warmFrame];
        }
        NSArray *retainedWarmFrames = [interactionWarmFrames copy];
        [interactionWarmFrames release];

        CIImage *openingFrame = [preparedHDRFrame retain];
        id<MTLTexture> targetTexture = [preparationTexture retain];
        id<MTLCommandBuffer> retainedBuffer = [preparationBuffer retain];
        CIContext *renderContext = [context retain];
        CGColorSpaceRef renderColorSpace = CGColorSpaceRetain(outputColorSpace);
        dispatch_async(renderQueue, ^{
            [renderContext render:openingFrame
                     toMTLTexture:targetTexture
                    commandBuffer:retainedBuffer
                           bounds:bounds
                       colorSpace:renderColorSpace];
            for (CIImage *warmFrame in retainedWarmFrames) {
                [renderContext render:warmFrame
                         toMTLTexture:targetTexture
                        commandBuffer:retainedBuffer
                               bounds:bounds
                           colorSpace:renderColorSpace];
            }
            [retainedBuffer addCompletedHandler:^(id<MTLCommandBuffer> completedBuffer) {
                const BOOL completed = completedBuffer.status == MTLCommandBufferStatusCompleted;
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (gate->generation != preparationGeneration)
                        return;
                    gate->hdrPreparationInFlight = NO;
                    gate->hdrPrepared = completed;
                    if (gate->displayLink)
                        gate->displayLink.paused = NO;
                });
            }];
            [retainedBuffer commit];
            [openingFrame release];
            [retainedWarmFrames release];
            [targetTexture release];
            [retainedBuffer release];
            [renderContext release];
            CGColorSpaceRelease(renderColorSpace);
        });
    }

    void render(const QSize &viewportSize, const QPolygonF &corners, const qreal linearProgress,
                const bool interactive)
    {
        if (!state.rendererAvailable || !image || viewportSize.isEmpty() || corners.size() < 4)
            return;

        if (maximumFramesPerSecondForCurrentDisplay() != state.displayMaximumFramesPerSecond)
            configureDisplayLinkFrameRate(displayLink);

        syncViewportLayerGeometry();
        latestViewportSize = viewportSize;
        latestCorners = corners;
        if (persistentSDRTileSurfaceReady && !imageIsHDR) {
            const auto nativeSDR = std::dynamic_pointer_cast<const NativeSDRGraph>(image);
            if (!nativeSDR)
                return;

            QElapsedTimer geometryTimer;
            geometryTimer.start();
            ++state.renderRequestCount;
            const quint64 geometryGeneration = ++state.requestedRenderGeneration;
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            updatePersistentSDRTileGeometry(*nativeSDR, viewportSize, corners);
            revealPersistentSDRTileSurface();
            [CATransaction commit];
            const double elapsedMilliseconds = geometryTimer.nsecsElapsed() / 1000000.0;
            const double now = CACurrentMediaTime();
            state.submittedRenderGeneration = geometryGeneration;
            state.lastRenderMilliseconds = elapsedMilliseconds;
            state.lastGPUExecutionMilliseconds = 0.0;
            state.lastRequestToPresentationMilliseconds = elapsedMilliseconds;
            ++state.renderCount;
            if (interactive)
                ++state.compositorInteractiveSubmissionCount;
            if (frameFlow) {
                const double previous = frameFlow->lastPresentedTime.exchange(now);
                frameFlow->lastPresentedIntervalMilliseconds.store(
                        previous > 0.0 ? (now - previous) * 1000.0 : 0.0);
                frameFlow->lastRequestToPresentationMilliseconds.store(elapsedMilliseconds);
                frameFlow->lastGPUExecutionMilliseconds.store(0.0);
                frameFlow->presentedRenderGeneration.store(geometryGeneration);
                frameFlow->presentedFrameCount.fetch_add(1);
                if (!nativeSDR->layerPreview() || state.sdrVisibleTileCount > 0)
                    frameFlow->sdrAuthoritativePresentedFrameCount.fetch_add(1);
                if (interactive)
                    updateAtomicMaximum(frameFlow->maximumInteractiveRenderMilliseconds,
                                        elapsedMilliseconds);
            }
            renderPending = false;
            pendingInteractive = interactive;
            interactiveKeepAliveUntil = 0.0;
            if (displayLink)
                displayLink.paused = YES;
            syncPresentationDiagnostics();
            return;
        }
        if (imageIsHDR)
            refreshDisplayHeadroom();
        if (image->sequenceSurface() && !persistentSurfaceReady) {
            installPersistentSurface(image->sequenceSurface(), 0.0);
            return;
        }
        if (persistentSurfaceReady) {
            if (!presentationState->firstFramePresented) {
                presentPersistentSurface();
                return;
            }
            QElapsedTimer geometryTimer;
            geometryTimer.start();
            ++state.renderRequestCount;
            const quint64 geometryGeneration = ++state.requestedRenderGeneration;
            updatePersistentSurfaceGeometry(viewportSize, corners);
            state.submittedRenderGeneration = geometryGeneration;
            state.lastRenderMilliseconds = geometryTimer.nsecsElapsed() / 1000000.0;
            ++state.renderCount;
            renderPending = false;
            pendingInteractive = interactive;
            interactiveKeepAliveUntil = 0.0;
            if (displayLink)
                displayLink.paused = YES;
            return;
        }

        if (persistentSurfacePreparationInFlight)
            return;

        // Resize the CAMetalLayer on the AppKit/Qt thread that observed the
        // viewport change, before CAMetalDisplayLink vends its next drawable.
        // Mutating drawableSize from inside needsUpdate can leave the link
        // waiting on the old drawable pool after scrollbars resize a viewport.
        NSScreen *screen = nativeView.window.screen ?: NSScreen.mainScreen;
        const CGFloat backingScale = nativeView.window ? nativeView.window.backingScaleFactor
                                                       : (screen ? screen.backingScaleFactor : 1.0);
        const CGSize requestedSize =
                CGSizeMake(std::max<CGFloat>(1.0, viewportSize.width() * backingScale),
                           std::max<CGFloat>(1.0, viewportSize.height() * backingScale));
        state.requestedDrawableWidth = static_cast<int>(std::lround(requestedSize.width));
        state.requestedDrawableHeight = static_cast<int>(std::lround(requestedSize.height));
        const QSize drawablePixels(state.requestedDrawableWidth, state.requestedDrawableHeight);
        if (drawablePixels != accountedDrawableSize) {
            const auto memory = ImageDecoding::estimate(drawablePixels, 40, 256);
            if (!drawableResources)
                drawableResources = QvImage::reserveResources(memory.bytes, true);
            else
                drawableResources->resize(memory.bytes);
            accountedDrawableSize = drawablePixels;
        }
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (holdingPreviousFrame && !retainedMetalLayer && metalLayer.opacity >= 0.999F)
            retainVisibleMetalLayer(requestedSize);
        const bool drawableSizeChanged =
                std::abs(metalLayer.drawableSize.width - requestedSize.width) > 0.5
                || std::abs(metalLayer.drawableSize.height - requestedSize.height) > 0.5;
        metalLayer.frame = presentationContainerLayer.bounds;
        metalLayer.contentsScale = backingScale;
        metalLayer.hidden = NO;
        if (metalLayer.opacity == 0.0F && compositorMapsMetalHDR())
            updateDrawableHeadroom(imageIsHDR ? std::max(1.0F, state.contentHeadroom) : 1.0F);
        if (drawableSizeChanged)
            metalLayer.drawableSize = requestedSize;
        [CATransaction commit];
        if (drawableSizeChanged)
            rebuildDisplayLinkForDrawableResize(metalLayer);

        ++state.renderRequestCount;
        if (renderPending)
            ++state.coalescedRenderRequestCount;
        renderPending = true;
        pendingViewportSize = viewportSize;
        pendingCorners = corners;
        pendingLinearProgress = linearProgress;
        pendingInteractive = interactive;
        pendingRequestTimestamp = CACurrentMediaTime();
        // Keep CAMetalDisplayLink running for the short interaction window.
        // Pausing immediately after the first interactive submission creates
        // a pause/wake race: Qt can enqueue many latest-only geometry updates
        // while the link is still parked, leaving one stale frame on screen.
        // The deadline is refreshed by every input sample and expires shortly
        // after the final sample, so idle images still use one-shot rendering.
        interactiveKeepAliveUntil = interactive ? pendingRequestTimestamp + 0.16 : 0.0;
        pendingRenderGeneration = ++state.requestedRenderGeneration;
        if (displayLink && displayLink.paused)
            displayLink.paused = NO;
    }

    void renderDisplayLinkUpdate(CAMetalDisplayLinkUpdate *update)
    {
        ++state.displayLinkCallbackCount;
        syncPresentationDiagnostics();
        const bool keepAlive =
                pendingInteractive && interactiveKeepAliveUntil > CACurrentMediaTime();
        if (!renderPending && !keepAlive)
            return;
        // Do not pause from an idle callback: that callback can race a request
        // that has just resumed the link. A successful submission below pauses
        // atomically with consuming its exact pending generation; the next Qt
        // request then performs the only wake-up.
        // Match CAMetalLayer's three-drawable pool so CPU encoding, GPU work
        // and WindowServer scanout can overlap without starving a 120 Hz
        // display link. Pending geometry remains latest-only, so this does not
        // turn input events into an unbounded frame queue.
        const int maximumFramesInFlight = imageIsHDR && !compositorMapsMetalHDR() ? 1
                : imageIsHDR                                                      ? 2
                                                                                  : 3;
        if (frameFlow && frameFlow->framesInFlight.load() >= maximumFramesInFlight) {
            ++state.deferredDisplayLinkCallbackCount;
            return;
        }

        const QSize viewportSize = pendingViewportSize;
        const QPolygonF corners = pendingCorners;
        const qreal linearProgress = pendingLinearProgress;
        const bool interactive = pendingInteractive;
        const CFTimeInterval requestTimestamp = pendingRequestTimestamp;
        const quint64 renderGeneration = pendingRenderGeneration;
        const bool submitted = renderToDrawable(update.drawable, viewportSize, corners,
                                                linearProgress, renderGeneration, requestTimestamp,
                                                update.targetTimestamp, interactive);
        if (submitted && pendingRenderGeneration == renderGeneration) {
            if (interactive)
                ++state.displayLinkInteractiveSubmissionCount;
            if ((imageIsHDR && state.transitionProgress < 0.999F) || keepAlive
                || (pendingInteractive && interactiveKeepAliveUntil > CACurrentMediaTime())) {
                // A display-link callback must receive a drawable on every
                // cadence while interaction is active. Re-submit the latest
                // geometry until the keep-alive deadline, refreshing the
                // telemetry timestamp so repeated presents are measured as
                // independent frames rather than one growing request.
                renderPending = true;
                pendingRequestTimestamp = CACurrentMediaTime();
                displayLink.paused = NO;
            } else {
                renderPending = false;
                displayLink.paused = YES;
            }
        }
    }

    void refreshDisplayHeadroom()
    {
        NSScreen *screen = nativeView.window.screen ?: NSScreen.mainScreen;
        const qreal current = screen ? screen.maximumExtendedDynamicRangeColorComponentValue : 1.0;
        const qreal potential =
                screen ? screen.maximumPotentialExtendedDynamicRangeColorComponentValue : 1.0;
        const float override =
                qgetenv("FOVELLE_TEST_DISPLAY_HEADROOM").toFloat(&state.displayHeadroomOverridden);
        const float currentOverride = qgetenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM")
                                              .toFloat(&state.displayCurrentHeadroomOverridden);
        const qreal sampledCurrent = state.displayCurrentHeadroomOverridden ? currentOverride
                : state.displayHeadroomOverridden                           ? override
                                                                            : current;
        state.displayCurrentHeadroom = QVCocoaFunctions::displayHeadroomForRendering(
                sampledCurrent, potential, state.contentHeadroom);
        state.displayPotentialHeadroom =
                state.displayHeadroomOverridden ? std::max(1.0F, override) : potential;
        state.displayRenderingHeadroom = state.displayCurrentHeadroom;
    }

    bool compositorMapsMetalHDR() const
    {
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *))
            return true;
#endif
        return false;
    }

    float displayTargetHeadroom() const
    {
        return QVCocoaFunctions::effectiveHDRHeadroom(state.contentHeadroom,
                                                      state.displayRenderingHeadroom, 1.0);
    }

    void updateMetalHeadroom(const bool compositorMaps)
    {
        state.transitionProgress = 1.0F;
        if (!imageIsHDR) {
            state.targetHeadroom = 1.0F;
            return;
        }
        if (compositorMaps) {
            state.targetHeadroom = std::max(1.0F, state.contentHeadroom);
            return;
        }

        // macOS 15 has no explicit content headroom tag for a drawable.
        // Only a real change in the available range starts a transition.
        const float target = displayTargetHeadroom();
        const double presentedAt = frameFlow->lastPresentedTime.load();
        if (!presentationState->firstFramePresented
            || NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) {
            metalHeadroomFrom = metalHeadroomTo = target;
            metalHeadroomPresentedAt = presentedAt;
            metalHeadroomElapsed = 0.0;
        } else if (std::abs(target - metalHeadroomTo) >= 0.001F) {
            metalHeadroomFrom = frameFlow->presentedHeadroom.load();
            metalHeadroomTo = target;
            metalHeadroomPresentedAt = presentedAt;
            metalHeadroomElapsed = 0.0;
        }
        if (metalHeadroomFrom != metalHeadroomTo) {
            QVCocoaFunctions::advanceHDRBrightnessClock(presentedAt, metalHeadroomPresentedAt,
                                                        metalHeadroomElapsed);
            const qreal progress =
                    QVCocoaFunctions::easedHDRTransition(metalHeadroomElapsed / 250.0);
            state.transitionProgress = progress >= 0.999 ? 1.0F : static_cast<float>(progress);
        }
        state.targetHeadroom = state.transitionProgress == 1.0F ? metalHeadroomTo
                                                                : metalHeadroomFrom
                        + (metalHeadroomTo - metalHeadroomFrom) * state.transitionProgress;
    }

    void updateDrawableHeadroom(const float headroom)
    {
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
        if (@available(macOS 26.0, *)) {
            // Tag the pixels in the drawable with their content range.
            metalLayer.contentsHeadroom = std::max<CGFloat>(1.0, headroom);
            state.layerContentsHeadroom = static_cast<float>(metalLayer.contentsHeadroom);
            state.usesLayerContentsHeadroomTag = true;
            return;
        }
#endif
        // Earlier systems infer range from the pixels and the EDR layer.
        state.layerContentsHeadroom = headroom;
        state.usesLayerContentsHeadroomTag = false;
    }

    bool renderToDrawable(id<CAMetalDrawable> drawable, const QSize &viewportSize,
                          const QPolygonF &corners, const qreal linearProgress,
                          const quint64 renderGeneration, const CFTimeInterval requestTimestamp,
                          const CFTimeInterval targetTimestamp, const bool interactive)
    {
        if (!state.rendererAvailable || !image || !drawable || viewportSize.isEmpty()
            || corners.size() < 4)
            return false;

        @autoreleasepool {
            syncPresentationDiagnostics();
            if (presentationState->hdrPreparationInFlight) {
                displayLink.paused = YES;
                return false;
            }

            if (imageIsHDR)
                refreshDisplayHeadroom();
            const bool compositorMaps = imageIsHDR && compositorMapsMetalHDR();
            updateMetalHeadroom(compositorMaps);

            const CGSize requestedSize =
                    CGSizeMake(state.requestedDrawableWidth, state.requestedDrawableHeight);

            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            if (holdingPreviousFrame && metalLayer.opacity > 0.0F) {
                // A replacement drawable pool could not be allocated.
                metalLayer.opacity = 0.0F;
                presentationContainerLayer.hidden = YES;
                holdingPreviousFrame = false;
            }
            metalLayer.hidden = NO;
            updateDrawableHeadroom(state.targetHeadroom);
            [CATransaction commit];

            const bool needsManagedPreparation = imageIsHDR;
            const bool preparedEndpointsAvailable =
                    presentationState->hdrPrepared && preparedSDRImage && preparedHDRImage;

            // A full-resolution RAW or adaptive-HDR graph may evaluate its
            // tiles lazily. Never reveal that first evaluation: it can contain
            // only the already-resolved top-left tiles even though its extent
            // and drawable dimensions are correct. Warm the source-space
            // intermediates before making a drawable visible.
            if (needsManagedPreparation && !preparedEndpointsAvailable) {
                if (presentationState->hdrPrepared) {
                    clearPreparedImages();
                    presentationState->hdrPrepared = NO;
                }
                scheduleHDRPreparation(viewportSize, corners, requestedSize);
                displayLink.paused = presentationState->hdrPreparationInFlight;
                syncPresentationDiagnostics();
                return false;
            }
            if (!needsManagedPreparation && !presentationState->hdrPrepared)
                scheduleHDRPreparation(viewportSize, corners, requestedSize);

            id<MTLCommandBuffer> commandBuffer = [commandQueue commandBuffer];
            if (!commandBuffer)
                return false;
            const CGSize actualSize = CGSizeMake(drawable.texture.width, drawable.texture.height);
            state.actualTextureWidth = static_cast<int>(drawable.texture.width);
            state.actualTextureHeight = static_cast<int>(drawable.texture.height);
            state.drawableGeometryMatches = state.actualTextureWidth == state.requestedDrawableWidth
                    && state.actualTextureHeight == state.requestedDrawableHeight;
            if (!state.drawableGeometryMatches)
                return false;

            const bool preparedEndpointsActive =
                    presentationState->hdrPrepared && preparedSDRImage && preparedHDRImage;
            state.preparedGeometryActive = preparedEndpointsActive;
            if (needsManagedPreparation && !preparedEndpointsActive)
                return false;
            CIImage *source = nil;
            const auto nativeSDR =
                    !imageIsHDR ? dynamic_cast<const NativeSDRGraph *>(image.get()) : nullptr;
            if (nativeSDR) {
                source = tiledSDRImageForTexture(*nativeSDR, viewportSize, corners, actualSize);
            } else {
                source = compositorMaps ? preparedHDRImage
                                        : preparedDisplayImage(state.targetHeadroom);
                source = imageForTexture(source, viewportSize, corners, actualSize);
            }
            const bool usesAuthoritativeSDRFrame = nativeSDR != nullptr;
            if (!source)
                return false;

            const CGRect destinationBounds = CGRectMake(0, 0, actualSize.width, actualSize.height);
            const float submittedBrightness = state.transitionProgress;
            const float submittedHeadroom = state.targetHeadroom;
            const bool finalHeadroom = submittedBrightness >= 0.999F;
            revealAfterPresentation(drawable, commandBuffer, finalHeadroom, viewportSize, corners);
            state.submittedRenderGeneration = renderGeneration;
            const auto submittedFlow = frameFlow;
            const auto presentationCallTimestamp = std::make_shared<std::atomic<double>>(0.0);
            if (submittedFlow)
                submittedFlow->framesInFlight.fetch_add(1);
            [commandBuffer addCompletedHandler:^(id<MTLCommandBuffer> completedBuffer) {
                if (submittedFlow) {
                    const double gpuStart = completedBuffer.GPUStartTime;
                    const double gpuEnd = completedBuffer.GPUEndTime;
                    if (gpuEnd >= gpuStart && gpuStart > 0.0) {
                        const double gpuMilliseconds = (gpuEnd - gpuStart) * 1000.0;
                        submittedFlow->lastGPUExecutionMilliseconds.store(gpuMilliseconds);
                        if (interactive)
                            updateAtomicMaximum(
                                    submittedFlow->maximumInteractiveGPUExecutionMilliseconds,
                                    gpuMilliseconds);
                    }
                    submittedFlow->framesInFlight.fetch_sub(1);
                }
            }];
            if ([drawable respondsToSelector:@selector(addPresentedHandler:)]) {
                const bool presentationLogging =
                        qEnvironmentVariableIsSet("FOVELLE_HDR_DIAGNOSTIC_LOG")
                        || qEnvironmentVariableIsSet("FOVELLE_HDR_PRESENTATION_LOG");
                [drawable addPresentedHandler:^(id<MTLDrawable> presentedDrawable) {
                    if (!submittedFlow)
                        return;
                    const double reportedPresentedTime = presentedDrawable.presentedTime;
                    // Some CAMetalDrawable implementations report zero even
                    // inside addPresentedHandler. The handler invocation itself
                    // is the documented post-presentation observation point,
                    // so use its monotonic timestamp as the auditable fallback.
                    const double presentedTime = reportedPresentedTime > 0.0 ? reportedPresentedTime
                                                                             : CACurrentMediaTime();
                    submittedFlow->presentedHeadroom.store(submittedHeadroom);
                    const double previousTime =
                            submittedFlow->lastPresentedTime.exchange(presentedTime);
                    const double intervalMilliseconds =
                            previousTime > 0.0 ? (presentedTime - previousTime) * 1000.0 : 0.0;
                    const double requestToPresentationMilliseconds =
                            std::max(0.0, (presentedTime - requestTimestamp) * 1000.0);
                    submittedFlow->lastPresentedIntervalMilliseconds.store(intervalMilliseconds);
                    submittedFlow->lastRequestToPresentationMilliseconds.store(
                            requestToPresentationMilliseconds);
                    const quint64 presentedCount =
                            submittedFlow->presentedFrameCount.fetch_add(1) + 1;
                    submittedFlow->presentedRenderGeneration.store(renderGeneration);
                    const float previousBrightness =
                            submittedFlow->presentedBrightnessProgress.exchange(
                                    submittedBrightness);
                    if (presentedCount > 1)
                        updateAtomicMaximum(submittedFlow->maximumPresentedBrightnessStep,
                                            std::abs(submittedBrightness - previousBrightness));
                    if (submittedBrightness > 0.01F && submittedBrightness < 0.99F)
                        submittedFlow->presentedIntermediateBrightnessFrames.fetch_add(1);
                    if (usesAuthoritativeSDRFrame)
                        submittedFlow->sdrAuthoritativePresentedFrameCount.fetch_add(1);
                    const double presentationCallTime = presentationCallTimestamp->load();
                    const bool missedDeadline =
                            targetTimestamp > 0.0 && presentationCallTime > targetTimestamp;
                    if (missedDeadline)
                        submittedFlow->missedTargetDeadlineCount.fetch_add(1);
                    if (presentationLogging) {
                        std::fprintf(
                                stderr,
                                "FOVELLE_PRESENT {\"generation\":%llu,"
                                "\"presented_count\":%llu,\"interactive\":%s,"
                                "\"final_headroom\":%s,\"brightness\":%.4f,\"interval_ms\":%.3f,"
                                "\"request_to_present_ms\":%.3f,"
                                "\"missed_target\":%s}\n",
                                static_cast<unsigned long long>(renderGeneration),
                                static_cast<unsigned long long>(presentedCount),
                                interactive ? "true" : "false", finalHeadroom ? "true" : "false",
                                double(submittedBrightness), intervalMilliseconds,
                                requestToPresentationMilliseconds,
                                missedDeadline ? "true" : "false");
                    }
                }];
            }
            // Complete encoding, present, and commit before returning from the
            // display-link callback. Running the CI work synchronously on the
            // dedicated serial queue keeps it off the AppKit thread without
            // introducing the post-callback scheduling bubble that misses the
            // display link's targetTimestamp deadline.
            CIImage *encodedSource = source;
            id<CAMetalDrawable> encodedDrawable = drawable;
            id<MTLCommandBuffer> encodedCommandBuffer = commandBuffer;
            CIContext *renderContext = context;
            CGColorSpaceRef renderColorSpace = CGColorSpaceRetain(outputColorSpace);
            dispatch_sync(renderQueue, ^{
                QElapsedTimer timer;
                timer.start();
                [renderContext render:encodedSource
                         toMTLTexture:encodedDrawable.texture
                        commandBuffer:encodedCommandBuffer
                               bounds:destinationBounds
                           colorSpace:renderColorSpace];
                // Presentation is ordered after every Core Image command
                // encoded in this command buffer. A drawable supplied by
                // CAMetalDisplayLink must use ordinary present; targetTimestamp
                // is the deadline by which present needs to be called, not a
                // time to pass to a timed-presentation selector.
                presentationCallTimestamp->store(CACurrentMediaTime());
                [encodedCommandBuffer presentDrawable:encodedDrawable];
                [encodedCommandBuffer commit];
                const double elapsedMilliseconds = timer.nsecsElapsed() / 1000000.0;
                {
                    const std::lock_guard<std::mutex> lock(telemetryMutex);
                    state.lastRenderMilliseconds = elapsedMilliseconds;
                    ++state.renderCount;
                }
                if (interactive && submittedFlow)
                    updateAtomicMaximum(submittedFlow->maximumInteractiveRenderMilliseconds,
                                        elapsedMilliseconds);
                CGColorSpaceRelease(renderColorSpace);
            });
            syncPresentationDiagnostics();
            return true;
        }
        return false;
    }

    HDRRendererDiagnostics diagnostics()
    {
        const std::lock_guard<std::mutex> lock(telemetryMutex);
        syncPresentationDiagnostics();
        return state;
    }

    QWidget *viewport{ nullptr };
    NSView *nativeView{ nil };
    CALayer *presentationContainerLayer{ nil };
    CALayer *viewportBackgroundLayer{ nil };
    CALayer *persistentSDRTileLayer{ nil };
    CALayer *persistentImageLayer{ nil };
    CAMetalLayer *metalLayer{ nil };
    CAMetalLayer *retainedMetalLayer{ nil };
    CALayer *navigationOverlayLayer{ nil };
    CALayer *boundaryHintLayer{ nil };
    CALayer *thumbnailLayer{ nil };
    CALayer *thumbnailSelectionLayer{ nil };
    QColor thumbnailSelectionColor;
    CALayer *thumbnailContentLayer{ nil };
    CALayer *thumbnailBackgroundLayer{ nil };
    CALayer *thumbnailCellsLayer{ nil };
    QHash<qint64, CALayer *> thumbnailCellLayers;
    qint64 thumbnailBackgroundKey = 0;
    CALayer *navigationButtonLayers[2]{ nil, nil };
    CAShapeLayer *navigationBackgroundLayers[2]{ nil, nil };
    CAShapeLayer *navigationChevronLayers[2]{ nil, nil };
    CAMetalDisplayLink *displayLink{ nil };
    QVHDRDisplayLinkDelegate *displayLinkDelegate{ nil };
    id<MTLDevice> device{ nil };
    id<MTLCommandQueue> commandQueue{ nil };
    dispatch_queue_t renderQueue{ nullptr };
    dispatch_queue_t persistentSurfaceQueue{ nullptr };
    CIContext *context{ nil };
    CIContext *persistentContext{ nil };
    CGColorSpaceRef outputColorSpace{ nullptr };
    CGColorSpaceRef backgroundColorSpace{ nullptr };
    QColor backgroundColor{ Qv::viewportBackgroundColor(Qv::Theme::Light) };
    bool checkerboardBackground{ false };
    bool deepMinification{ false };
    Qv::SmoothScalingMode smoothScalingMode{ Qv::SmoothScalingMode::Bilinear };
    QVHDRPresentationState *presentationState{ nil };
    std::shared_ptr<HDRFrameFlowState> frameFlow{ std::make_shared<HDRFrameFlowState>() };
    std::shared_ptr<HDRPersistentSurfaceGate> persistentSurfaceGate{
        std::make_shared<HDRPersistentSurfaceGate>()
    };
    QvImage::ResourceReservation persistentResources;
    QvImage::ResourceReservation drawableResources;
    QSize accountedDrawableSize;
    CGImageRef persistentImage{ nullptr };
    CGImageRef persistentCheckerboardImage{ nullptr };
    QSize persistentCheckerboardPixelSize;
    bool persistentSDRTileSurfaceReady{ false };
    bool persistentSurfaceReady{ false };
    bool persistentSurfacePreparationInFlight{ false };
    bool presentationActiveRequested{ true };
    bool presentationAnimationInFlight{ false };
    quint64 presentationTransitionGeneration{ 0 };
    bool persistentSurfaceUnavailable{ false };
    QSize latestViewportSize;
    QPolygonF latestCorners;
    id<MTLTexture> preparationTexture{ nil };
    CIImage *preparedSDRImage{ nil };
    CIImage *preparedHDRImage{ nil };
    std::shared_ptr<const NativeMetalImageGraph> image;
    QTimer *headroomMonitor{ nullptr };
    bool imageIsHDR{ false };
    bool holdingPreviousFrame{ false };
    float metalHeadroomFrom{ 1.0F };
    float metalHeadroomTo{ 1.0F };
    double metalHeadroomPresentedAt{ 0.0 };
    double metalHeadroomElapsed{ 0.0 };
    bool renderPending{ false };
    QSize pendingViewportSize;
    QPolygonF pendingCorners;
    qreal pendingLinearProgress{ 0.0 };
    bool pendingInteractive{ false };
    CFTimeInterval pendingRequestTimestamp{ 0.0 };
    CFTimeInterval interactiveKeepAliveUntil{ 0.0 };
    quint64 pendingRenderGeneration{ 0 };
    std::mutex telemetryMutex;
    HDRRendererDiagnostics state;
};

QVCocoaFunctions::HDRRenderer::HDRRenderer(QWidget *viewport)
    : impl(std::make_unique<Impl>(viewport))
{
}

QVCocoaFunctions::HDRRenderer::~HDRRenderer() = default;

bool QVCocoaFunctions::HDRRenderer::isAvailable() const
{
    return impl && impl->state.rendererAvailable;
}

bool QVCocoaFunctions::HDRRenderer::setImage(const HDRImagePtr &image, bool retainPrevious)
{
    return impl && impl->setImage(image, retainPrevious);
}

bool QVCocoaFunctions::HDRRenderer::setSequenceFrame(const HDRImagePtr &image)
{
    return impl && impl->setSequenceFrame(image);
}

bool QVCocoaFunctions::HDRRenderer::setSDRImage(const SDRImagePtr &image, bool retainPrevious)
{
    return impl && impl->setSDRImage(image, retainPrevious);
}

void QVCocoaFunctions::HDRRenderer::setBackgroundColor(const QColor &color)
{
    if (impl)
        impl->setBackgroundColor(color);
}

void QVCocoaFunctions::HDRRenderer::setCheckerboardBackground(const bool enabled)
{
    if (impl)
        impl->setCheckerboardBackground(enabled);
}

void QVCocoaFunctions::HDRRenderer::setSmoothScalingMode(const Qv::SmoothScalingMode mode)
{
    if (impl)
        impl->setSmoothScalingMode(mode);
}

void QVCocoaFunctions::HDRRenderer::setPresentationActive(const bool active, const bool animated)
{
    if (impl)
        impl->setPresentationActive(active, animated);
}

void QVCocoaFunctions::HDRRenderer::invalidateGeometry()
{
    if (impl)
        impl->invalidateGeometry();
}

void QVCocoaFunctions::HDRRenderer::refreshViewportFrame()
{
    if (impl)
        impl->syncViewportLayerGeometry();
}

void QVCocoaFunctions::HDRRenderer::clear()
{
    if (impl)
        impl->setImage({ }, false);
}

void QVCocoaFunctions::HDRRenderer::render(const QSize &viewportSize, const QPolygonF &imageCorners,
                                           const qreal transitionProgress, const bool interactive)
{
    if (impl)
        impl->render(viewportSize, imageCorners, transitionProgress, interactive);
}

void QVCocoaFunctions::HDRRenderer::setNavigationOverlay(const int index,
                                                         const QRectF &viewportRect,
                                                         const qreal opacity, const bool previous,
                                                         const bool hovered, const bool pressed,
                                                         const bool enabled)
{
    if (impl)
        impl->setNavigationOverlay(index, viewportRect, opacity, previous, hovered, pressed,
                                   enabled);
}

void QVCocoaFunctions::HDRRenderer::clearNavigationOverlays()
{
    if (impl)
        impl->clearNavigationOverlays();
}

void QVCocoaFunctions::HDRRenderer::setBoundaryHintOverlay(const QRectF &viewportRect,
                                                           const QImage &image)
{
    if (impl)
        impl->setBoundaryHintOverlay(viewportRect, image);
}

void QVCocoaFunctions::HDRRenderer::setBoundaryHintOpacity(const qreal opacity)
{
    if (impl)
        impl->setBoundaryHintOpacity(opacity);
}

void QVCocoaFunctions::HDRRenderer::clearBoundaryHintOverlay()
{
    if (impl)
        impl->clearBoundaryHintOverlay();
}

void QVCocoaFunctions::HDRRenderer::setThumbnailContent(const QRectF &rect,
                                                        const QImage &background,
                                                        const QRectF &clip,
                                                        const QList<ThumbnailTile> &tiles)
{
    if (impl)
        impl->setThumbnailContent(rect, background, clip, tiles);
}

void QVCocoaFunctions::HDRRenderer::setThumbnailSelection(const QRectF &rect, const QColor &color,
                                                          qreal opacity)
{
    if (impl)
        impl->setThumbnailSelection(rect, color, opacity);
}

void QVCocoaFunctions::HDRRenderer::setThumbnailOpacity(const qreal opacity)
{
    if (impl)
        impl->setThumbnailOpacity(opacity);
}

void QVCocoaFunctions::HDRRenderer::clearThumbnailSurface()
{
    if (impl)
        impl->clearThumbnailSurface();
}

QVCocoaFunctions::HDRRendererDiagnostics QVCocoaFunctions::HDRRenderer::diagnostics() const
{
    return impl ? impl->diagnostics() : HDRRendererDiagnostics{ };
}

QVCocoaFunctions::SDRFrameRatePolicy
QVCocoaFunctions::sdrFrameRatePolicy(const qreal displayMaximumFramesPerSecond)
{
    constexpr qreal FallbackDisplayFramesPerSecond = 60.0;
    constexpr qreal RequiredFramesPerSecond = 180.0;
    constexpr qreal MaximumRequestedFramesPerSecond = 240.0;
    const qreal displayMaximum =
            std::isfinite(displayMaximumFramesPerSecond) && displayMaximumFramesPerSecond > 0.0
            ? displayMaximumFramesPerSecond
            : FallbackDisplayFramesPerSecond;

    SDRFrameRatePolicy policy;
    policy.displayCanPresent180FPS = displayMaximum >= RequiredFramesPerSecond;
    if (!policy.displayCanPresent180FPS) {
        policy.minimum = displayMaximum;
        policy.maximum = displayMaximum;
        policy.preferred = displayMaximum;
        return policy;
    }

    policy.minimum = RequiredFramesPerSecond;
    policy.maximum = std::min(displayMaximum, MaximumRequestedFramesPerSecond);
    policy.preferred = policy.maximum;
    return policy;
}

QVector<float> QVCocoaFunctions::HDRRenderer::probePersistentHDRPixels() const
{
    if (!impl || !impl->persistentSurfaceReady || !impl->persistentImage)
        return { };
    @autoreleasepool {
        CIImage *source = [CIImage imageWithCGImage:impl->persistentImage];
        return sampleLinearHDRImage(source);
    }
}
