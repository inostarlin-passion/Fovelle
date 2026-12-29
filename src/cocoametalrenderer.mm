#include "cocoametalrenderer.h"
#include "presentationtiming.h"
#include "imagedecoding.h"
#include "cocoahdr.h"
#include "cocoaimagerendering_p.h"
#include "cocoaimageutils_p.h"
#include "cocoawindow.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QFloat16>
#include <QPainter>
#include <QPointer>
#include <QScopeGuard>
#include <QThread>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>

#import <Cocoa/Cocoa.h>
#import <IOSurface/IOSurface.h>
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
- (void)recoveryDisplayLinkDidFire:(CADisplayLink *)link;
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

- (void)recoveryDisplayLinkDidFire:(CADisplayLink *)link
{
    Q_UNUSED(link);
    if (updateHandler)
        updateHandler(nil);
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
constexpr float HDRHeadroomTolerance = 0.01F;
constexpr double HDRHeadroomObservationSeconds = 0.05;
constexpr float MaximumOpeningHeadroomGrowth = 1.05F;

struct HDRBrightnessRamp
{
    explicit HDRBrightnessRamp(float initial = 1.0F)
        : from(initial), to(initial), value(initial) { }

    void retarget(float target, double time)
    {
        from = value;
        to = target;
        lastTime = time;
        elapsedMilliseconds = 0.0;
        progress = from == to ? 1.0F : 0.0F;
    }

    void advance(double time)
    {
        if (progress >= 1.0F)
            return;
        QVCocoaFunctions::advanceHDRBrightnessClock(time, lastTime, elapsedMilliseconds);
        progress = QVCocoaFunctions::hdrBrightnessProgress(elapsedMilliseconds);
        value = progress >= 1.0F ? to : from + (to - from) * progress;
    }

    float from;
    float to;
    float value;
    float progress{ 1.0F };
    double lastTime{ 0.0 };
    double elapsedMilliseconds{ 0.0 };
};

template <typename Value>
void updateAtomicMaximum(std::atomic<Value> &destination,
                         const typename std::atomic<Value>::value_type value)
{
    Value previous = destination.load();
    while (value > previous && !destination.compare_exchange_weak(previous, value)) { }
}

// A virtual display can acknowledge every drawable without supplying a
// presentation time. Keep those samples in their own clock domain.
struct HDRTransitionHistory
{
    std::atomic<double> firstTime{ 0.0 };
    std::atomic<float> firstHeadroom{ 1.0F };
    std::atomic<float> firstBlend{ 0.0F };
    std::atomic<float> previousBrightness{ 0.0F };
    std::atomic<double> maximumBrightnessStep{ 0.0 };
    std::atomic<quint64> intermediateBrightness{ 0 };
    std::atomic<quint64> intermediateBlend{ 0 };

    void record(double time, float headroom, float blend, float brightness)
    {
        double empty = 0;
        const float previous = previousBrightness.exchange(brightness);
        if (firstTime.compare_exchange_strong(empty, time)) {
            firstHeadroom.store(headroom);
            firstBlend.store(blend);
        } else {
            updateAtomicMaximum(maximumBrightnessStep, std::abs(brightness - previous));
        }
        if (brightness > 0.01F && brightness < 0.99F)
            ++intermediateBrightness;
        if (blend > 0.0F && blend < 1.0F)
            ++intermediateBlend;
    }

    QVCocoaFunctions::HDRTransitionSamples samples(double lastTime) const
    {
        const double first = firstTime.load();
        return { firstHeadroom.load(),
                 firstBlend.load(),
                 first > 0.0 ? (lastTime - first) * 1000.0 : 0.0,
                 maximumBrightnessStep.load(),
                 intermediateBrightness.load(),
                 intermediateBlend.load() };
    }
};

struct HDRFrameFlowState : PresentationTiming
{
    std::atomic<int> framesInFlight{ 0 };
    std::atomic<bool> retired{ false };
    std::atomic<bool> metalEncoding{ false };
    std::atomic<double> lastScheduledTimestamp{ 0 };
    std::atomic<double> lastRenderMilliseconds{ 0 };
    std::atomic<quint64> renderCount{ 0 };
    std::atomic<quint64> presentedRenderGeneration{ 0 };
    std::atomic<quint64> missedTargetDeadlineCount{ 0 };
    std::atomic<float> presentedBrightnessProgress{ 0.0F };
    std::atomic<float> presentedHeadroom{ 1.0F };
    std::atomic<float> presentedHDRBlend{ 0.0F };
    HDRTransitionHistory presentedTransition;
    HDRTransitionHistory untimedTransition;
    std::atomic<double> lastGPUExecutionMilliseconds{ 0.0 };
    std::atomic<double> lastRequestToPresentationMilliseconds{ 0.0 };
    std::atomic<double> maximumInteractiveRenderMilliseconds{ 0.0 };
    std::atomic<double> maximumInteractiveGPUExecutionMilliseconds{ 0.0 };
    std::atomic<bool> firstVisibleFrameUsesFinalHeadroom{ false };
    std::atomic<quint64> sdrAuthoritativePresentedFrameCount{ 0 };
};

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
        renderQueue = dispatch_queue_create(
                "com.fovelle.hdr-render-encode",
                dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL,
                                                        QOS_CLASS_USER_INTERACTIVE, 0));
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
        persistentSDRTileLayer = createSDRTileContainer();

        // SDR sequences carry one already decoded CGImage per frame. HDR
        // sequences and stills use the Metal layer for highlight mapping.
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
        sdrRefinement.setSingleShot(true);
        sdrRefinement.setTimerType(Qt::PreciseTimer);
        sdrRefinement.setInterval(180);
        QObject::connect(&sdrRefinement, &QTimer::timeout, [this] {
            // Change only the sampler. In particular, do not resubmit a stale
            // transform or cancel the final inertial keyframes.
            updateImageLayerSampling();
        });
        headroomMonitor = new QTimer();
        headroomMonitor->setInterval(100);
        QObject::connect(headroomMonitor, &QTimer::timeout, [this]() {
#ifdef FOVELLE_HDR_SURFACE_TESTING
            if (qEnvironmentVariableIsSet("FOVELLE_TEST_PAUSE_HEADROOM_MONITOR"))
                return;
#endif
            if (!imageIsHDR)
                return;
            refreshDisplayHeadroom();
            const auto now = CACurrentMediaTime();
            if (!renderPending && !settledHDRSurfaceHandoff && now >= interactiveKeepAliveUntil)
                setDisplayLinkPaused(true);
            const bool canRetry = viewport->isVisible() && !latestViewportSize.isEmpty()
                    && frameFlow->framesInFlight.load() == 0 && now - lastDrawableProgress >= 0.25;
            if (canRetry && settledHDRSurfaceHandoff) {
                settledHDRSurfaceHandoff = false;
                renderPending = true;
            }
            if (renderPending && canRetry && !recoveryDisplayLink && !state.hdrPreparationFailed
                && !presentationState->hdrPreparationInFlight && !settledHDRSurfaceHandoff) {
                // The Metal link can stop vending drawables after a visibility
                // or focus change. Keep this renderer display-paced on recovery.
                if (!presentationState->firstFramePresented
                    && frameFlow->presentedFrameCount.load() == 0)
                    presentationState->firstFrameSubmitted = NO;
                startRecoveryDisplayLink();
                if (recoveryDisplayLink || rebuildDisplayLinkForDrawableResize(metalLayer))
                    setDisplayLinkPaused(false);
            } else if (renderPending && canRetry && recoveryDisplayLink
                       && !presentationState->hdrPreparationInFlight) {
                setDisplayLinkPaused(false);
            }
            const bool lastDrawableWasDropped = canRetry && !renderPending
                    && !persistentSurfaceReady && presentationState->firstFramePresented
                    && (pendingRenderGeneration > frameFlow->presentedRenderGeneration.load()
                        || state.transitionProgress > frameFlow->presentedBrightnessProgress.load()
                        || std::abs(state.targetHeadroom - frameFlow->presentedHeadroom.load())
                                >= HDRHeadroomTolerance
                        || std::abs(metalHDRBlend.value - frameFlow->presentedHDRBlend.load())
                                >= HDRHeadroomTolerance);
            if ((!renderPending && presentationState->firstFramePresented
                 && needsHDRBrightnessUpdate())
                || maximumFramesPerSecondForCurrentDisplay() != state.displayMaximumFramesPerSecond)
                render(latestViewportSize, latestCorners, 1.0, false);
            else if (lastDrawableWasDropped) {
                // Retry the same logical request if its drawable was discarded.
                renderPending = true;
                pendingRequestTimestamp = now;
                lastDrawableProgress = now;
                setDisplayLinkPaused(false);
            } else if (!renderPending && !recoveryLayerNeedsReveal
                       && presentationState->firstFramePresented
                       && pendingRenderGeneration == frameFlow->presentedRenderGeneration.load()) {
                scheduleSettledHDRSurface(frameFlow->presentedHeadroom.load(),
                                          frameFlow->presentedHDRBlend.load());
            }
        });
        headroomMonitor->start();
        setBackgroundColor(backgroundColor);
    }

    ~Impl()
    {
        delete headroomMonitor;
        persistentSurfaceGate->owner.store(nullptr);
        ++persistentSurfaceGate->surfaceSerial;
        [recoveryDisplayLink invalidate];
        [recoveryDisplayLink release];
        if (displayLink) {
            displayLink.paused = YES;
            displayLink.delegate = nil;
            [displayLink invalidate];
        }
        [displayLinkDelegate invalidate];
        frameFlow->retired = true;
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
        clearRetainedSDRTileLayer();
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
        if (renderQueue)
            dispatch_release(renderQueue);
        if (persistentSurfaceQueue)
            dispatch_release(persistentSurfaceQueue);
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
        const bool deep = layer == overviewLayer ? overviewNeedsPrefilter : deepMinification;
        const bool moving = layer != persistentImageLayer && sdrRefinement.isActive();
        const bool prefilter = smooth && !moving
                && (deep || smoothScalingMode == Qv::SmoothScalingMode::Expensive);
        layer.minificationFilter = prefilter ? kCAFilterTrilinear : layer.magnificationFilter;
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
        if (smoothScalingMode == Qv::SmoothScalingMode::Bilinear && !sdrRefinement.isActive())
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
        if (CGRectEqualToRect(presentationContainerLayer.frame, viewportFrame)
            && CGRectEqualToRect(presentationContainerLayer.bounds, viewportBounds)
            && CGRectEqualToRect(metalLayer.frame, viewportBounds))
            return;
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

    void showPresentationContainer()
    {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        presentationContainerLayer.hidden = NO;
        presentationContainerLayer.opacity = 1.0F;
        setExtendedDynamicRangeEnabled(imageIsHDR);
        [CATransaction commit];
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

    // CALayer can display a BGRA IOSurface directly. Supplying a CGImage here
    // makes the main thread render and color-convert new tiles at CA commit.
    bool uploadThumbnailImage(CALayer *layer, const QImage &image)
    {
        CFTypeRef contents = nullptr;
        if (image.format() == QImage::Format_ARGB32_Premultiplied
            && image.colorSpace() == QColorSpace::SRgb) {
            const auto srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            contents = copyBGRASurface(image, image.rect(), srgb);
            if (srgb)
                CGColorSpaceRelease(srgb);
        }
        if (!contents)
            contents = createNativeImageCGImage(image);
        if (!contents)
            return false;
        layer.contentsScale = image.devicePixelRatioF();
        layer.contents = (id)contents;
        ++state.thumbnailUploadCount;
        CFRelease(contents);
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
        const auto frame = thumbnailFrame(rect, CGRectGetHeight(navigationOverlayLayer.bounds));
        if (!CGRectEqualToRect(thumbnailLayer.frame, frame)) {
            thumbnailLayer.frame = frame;
            thumbnailContentLayer.frame = thumbnailLayer.bounds;
            thumbnailBackgroundLayer.frame = thumbnailContentLayer.bounds;
        }
        const auto localClip = clip.translated(-rect.topLeft());
        const auto cellsFrame = thumbnailFrame(localClip, rect.height());
        if (!CGRectEqualToRect(thumbnailCellsLayer.frame, cellsFrame))
            thumbnailCellsLayer.frame = cellsFrame;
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
            // Both visual elements use the flipped cells layer's local coordinates.
            const auto tileFrame = tile.rect.translated(-clip.topLeft()).toCGRect();
            if (!CGRectEqualToRect(layer.frame, tileFrame))
                layer.frame = tileFrame;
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
        const auto frame = rect.translated(-clipOrigin).toCGRect();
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
        state.nativeBoundaryHintFrame = QRectF::fromCGRect(boundaryHintLayer.frame);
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
        state.nativeBoundaryHintFrame = { };
        ++state.boundaryHintUpdateCount;
    }

    static CALayer *createSDRTileContainer()
    {
        auto *layer = [[CALayer layer] retain];
        layer.geometryFlipped = YES;
        layer.masksToBounds = NO;
        layer.hidden = YES;
        layer.opacity = 0.0F;
        return layer;
    }

    void clearRetainedSDRTileLayer()
    {
        [retainedSDRTileLayer removeFromSuperlayer];
        [retainedSDRTileLayer release];
        retainedSDRTileLayer = nil;
    }

    void clearPersistentSDRTileSurface()
    {
        persistentSDRTileSurfaceReady = false;
        overviewLayer = nil;
        blockedOverview = { };
        tileCoverage = CGRectNull;
        state.usesSDROverview = false;
        state.sdrOverviewSize = { };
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
            if (!persistentCheckerboardImage)
                return;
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

        if (viewportBackgroundLayer.contents == reinterpret_cast<id>(persistentCheckerboardImage)
            && viewportBackgroundLayer.contentsScale == scale)
            return;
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
        for (const NativeSDRGraph::Tile &tile : nativeImage.sourceTiles()) {
            if (!tile.layerImage || CGRectIsEmpty(tile.layerFrame)
                || CGRectIsEmpty(tile.layerContentsRect))
                continue;
            CALayer *tileLayer = [CALayer layer];
            tileLayer.frame = tile.layerFrame;
            tileLayer.contents = tile.surface ? (id)tile.surface : (id)tile.layerImage;
            if (tile.surface)
                ++state.sdrSurfaceTileCount;
            tileLayer.contentsRect = tile.layerContentsRect;
            tileLayer.contentsGravity = kCAGravityResize;
            tileLayer.contentsScale = 1.0;
            tileLayer.opaque = !nativeImage.hasAlpha();
            configureImageLayerSampling(tileLayer);
            tileLayer.allowsEdgeAntialiasing = NO;
            tileLayer.drawsAsynchronously = YES;
            [persistentSDRTileLayer addSublayer:tileLayer];
        }
        state.sdrActiveTileCount = state.sdrTileCount;
        // A contents swap can trigger a new import on every crossing. Keep
        // the immutable surfaces attached and switch only visibility.
        for (const auto &level : nativeImage.overviewLevels()) {
            auto *levelLayer = [CALayer layer];
            levelLayer.contents = (id)level.surface;
            levelLayer.frame = persistentSDRTileLayer.bounds;
            levelLayer.contentsGravity = kCAGravityResize;
            levelLayer.opaque = YES;
            levelLayer.hidden = YES;
            levelLayer.allowsEdgeAntialiasing = NO;
            configureImageLayerSampling(levelLayer);
            [persistentSDRTileLayer addSublayer:levelLayer];
        }
        [CATransaction commit];

        const auto layerCount = static_cast<NSUInteger>(nativeImage.sourceTiles().size())
                + nativeImage.overviewLevels().size();
        persistentSDRTileSurfaceReady = persistentSDRTileLayer.sublayers.count == layerCount;
        if (!persistentSDRTileSurfaceReady)
            clearPersistentSDRTileSurface();
        return persistentSDRTileSurfaceReady;
    }

    PanMotion tilePan, imagePan;

    void holdPanTransform(CALayer *layer, CGAffineTransform transform, PanFrame pan)
    {
        NSString *key = @"FovellePanTransform";
        auto &motion = layer == persistentSDRTileLayer ? tilePan : imagePan;
        const double now = pan.boundary > 0 ? CACurrentMediaTime() : 0;
        if (pan.boundary <= now) {
            motion.reset();
            [layer removeAnimationForKey:key];
            return;
        }

        // The model already contains the final transform. With a late
        // D + 1.5T switch, that transform may still be two updates ahead.
        const auto old = layer.affineTransform;
        const auto &poses =
                motion.update(now, pan, { old.tx, old.ty }, { transform.tx, transform.ty },
                              { old.a, old.b, old.c, old.d },
                              { transform.a, transform.b, transform.c, transform.d });
        if (poses.size() == 1) {
            // The enclosing transaction disables actions and assigns the
            // complete affine transform to the persistent GPU-backed layer.
            [layer removeAnimationForKey:key];
            return;
        }
        CAKeyframeAnimation *hold = [CAKeyframeAnimation animationWithKeyPath:@"transform"];
        hold.preferredFrameRateRange = CAFrameRateRangeMake(state.requestedFrameRateMinimum,
                                                            state.requestedFrameRateMaximum,
                                                            state.requestedFrameRatePreferred);
        hold.calculationMode = kCAAnimationDiscrete;
        // Keep the last pose active through the following refresh. Compute
        // key times from absolute boundaries, never from a sampled layer.
        constexpr double switchFraction = 0.5;
        const double duration = (poses.back().time - now) / switchFraction;
        auto *values = [NSMutableArray arrayWithCapacity:poses.size()];
        auto *times = [NSMutableArray arrayWithCapacity:poses.size() + 1];
        for (const auto &pose : poses) {
            const auto &[a, b, c, d] = pose.linear;
            const auto value =
                    CGAffineTransformMake(a, b, c, d, pose.position.x(), pose.position.y());
            [values addObject:[NSValue valueWithCATransform3D:CATransform3DMakeAffineTransform(
                                                                      value)]];
            [times addObject:@((pose.time - now) / duration)];
        }
        [times addObject:@1];
        hold.values = values;
        hold.keyTimes = times;
        hold.fillMode = kCAFillModeBackwards;
        hold.beginTime = [layer convertTime:now fromLayer:nil];
        hold.duration = duration;
        [layer addAnimation:hold forKey:key];
    }

    void selectSDROverview(const NativeSDRGraph &image, double width, double height)
    {
        // Never enlarge a reduced image. After crossing its limit, wait
        // for 2% clearance before re-entering that same level.
        const auto fits = [&](QSize size, double ratio) {
            return width <= ratio * size.width() && height <= ratio * size.height();
        };
        const NativeSDRGraph::Overview *selected = nullptr;
        if (smoothScalingMode != Qv::SmoothScalingMode::Disabled) {
            if (state.usesSDROverview && !fits(state.sdrOverviewSize, 1.))
                blockedOverview = state.sdrOverviewSize;
            if (!blockedOverview.isEmpty()
                && (fits(blockedOverview, .98) || !fits(blockedOverview, 1.02)))
                blockedOverview = { };
            for (const auto &level : image.overviewLevels()) {
                if (!fits(level.size, 1.))
                    break;
                if (level.size != blockedOverview)
                    selected = &level;
            }
        } else {
            blockedOverview = { };
        }
        const bool reduced = selected != nullptr;
        if (reduced != state.usesSDROverview) {
            if (!canWindowSDRTiles()) {
                auto layers = persistentSDRTileLayer.sublayers;
                for (int i = 0; i < state.sdrTileCount; ++i)
                    layers[i].hidden = reduced;
                state.sdrActiveTileCount = reduced ? 0 : state.sdrTileCount;
            }
            state.usesSDROverview = reduced;
        }
        const QSize size = selected ? selected->size : QSize();
        const bool changed = size != state.sdrOverviewSize;
        if (changed) {
            overviewLayer.hidden = YES;
            overviewLayer = nil;
            if (selected) {
                const auto index = selected - image.overviewLevels().constData();
                overviewLayer = persistentSDRTileLayer.sublayers[state.sdrTileCount + index];
                overviewLayer.hidden = NO;
            }
            state.sdrOverviewSize = size;
        }
        if (selected) {
            const bool deep = width < .5 * size.width() || height < .5 * size.height();
            if (deep != overviewNeedsPrefilter || changed) {
                overviewNeedsPrefilter = deep;
                configureImageLayerSampling(overviewLayer);
            }
        }
    }

    bool canWindowSDRTiles() const
    {
        // Only apply visibility culling to fully materialized IOSurfaces.
        // CGImage providers may import pixels lazily on first display.
        return state.sdrTileCount >= 3 && state.sdrTileCount == state.sdrSurfaceTileCount;
    }

    void updateSDRTileCoverage(const NativeSDRGraph &image, QSize viewportSize,
                               CGAffineTransform transform)
    {
        if (!canWindowSDRTiles())
            return;
        if (state.usesSDROverview) {
            if (!state.sdrActiveTileCount)
                return;
            tileCoverage = CGRectNull;
        } else {
            const CGRect viewport = CGRectMake(0, 0, viewportSize.width(), viewportSize.height());
            const auto inverseBounds = [&](CGAffineTransform t) {
                if (std::abs(t.a * t.d - t.b * t.c) < 1.e-12)
                    return CGRectInfinite;
                return CGRectApplyAffineTransform(viewport, CGAffineTransformInvert(t));
            };
            CGRect required = inverseBounds(transform);
            for (const auto &pose : tilePan.heldPoses()) {
                const auto &[a, b, c, d] = pose.linear;
                required = CGRectUnion(required,
                                       inverseBounds(CGAffineTransformMake(
                                               a, b, c, d, pose.position.x(), pose.position.y())));
            }
            // Reuse the padded region during small translations. Refresh it
            // on zoom-in too so a previous fit view cannot pin every tile.
            // One eighth of a 4096-pixel tile keeps a centred Retina
            // viewport from binding both neighbouring columns at 1:1.
            constexpr CGFloat padding = 512;
            if (CGRectContainsRect(tileCoverage, required)
                && tileCoverage.size.width <= required.size.width + 4 * padding
                && tileCoverage.size.height <= required.size.height + 4 * padding)
                return;
            tileCoverage = CGRectIsInfinite(required) ? required
                                                      : CGRectInset(required, -padding, -padding);
        }

        auto layers = persistentSDRTileLayer.sublayers;
        state.sdrActiveTileCount = 0;
        for (int i = 0; i < state.sdrTileCount; ++i) {
            const auto &tile = image.sourceTiles().at(i);
            CGRect rect = tile.layerFrame;
            rect.origin.y = image.pixelSize().height() - CGRectGetMaxY(rect);
            const bool active = CGRectIntersectsRect(rect, tileCoverage);
            CALayer *layer = layers[i];
            const bool hide = !active;
            if (layer.hidden != hide)
                layer.hidden = hide;
            state.sdrActiveTileCount += active;
        }
    }

    void updatePersistentSDRTileGeometry(const NativeSDRGraph &nativeImage,
                                         const QSize &viewportSize, const QPolygonF &corners,
                                         PanFrame pan)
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
        const CGFloat backingScale = nativeView.window.backingScaleFactor ?: 1.0;
        updateImageLayerMinification(transform, backingScale);
        if (!nativeImage.overviewLevels().isEmpty())
            selectSDROverview(
                    nativeImage,
                    std::hypot(transform.a, transform.b) * backingScale * sourceSize.width(),
                    std::hypot(transform.c, transform.d) * backingScale * sourceSize.height());
        holdPanTransform(persistentSDRTileLayer, transform, pan);
        updateSDRTileCoverage(nativeImage, viewportSize, transform);
        persistentSDRTileLayer.affineTransform = transform;
        state.submittedImageBounds = corners.boundingRect();
        ++state.compositorGeometryUpdateCount;
    }

    void revealPersistentSDRTileSurface(const QPolygonF &corners)
    {
        if (!persistentSDRTileSurfaceReady || !persistentSDRTileLayer.hidden)
            return;
        const bool firstReveal = !presentationState->firstFramePresented;

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (firstReveal && holdingPreviousFrame) {
            holdingPreviousFrame = false;
            discardPersistentSurface(false);
        }
        clearRetainedMetalLayer();
        clearRetainedSDRTileLayer();
        persistentSDRTileLayer.hidden = NO;
        persistentSDRTileLayer.opacity = 1.0F;
        persistentImageLayer.hidden = YES;
        persistentImageLayer.opacity = 0.0F;
        viewportBackgroundLayer.hidden = NO;
        metalLayer.opacity = 0.0F;
        metalLayer.hidden = YES;
        [CATransaction commit];
        if (firstReveal) {
            state.firstPresentedImageBounds = corners.boundingRect();
            presentationState->firstFrameSubmitted = YES;
            presentationState->firstFramePresented = YES;
            presentationState->hdrPrepared = YES;
            if (frameFlow)
                frameFlow->firstVisibleFrameUsesFinalHeadroom.store(true);
        }
        state.drawableGeometryMatches = true;
        if (firstReveal)
            showPresentationContainer();
        setDisplayLinkPaused(true);
    }

    void discardPersistentSurface(const bool keepVisible)
    {
        ++persistentSurfaceGate->surfaceSerial;
        persistentSurfaceReady = false;
        settledHDRSurfacePreparing = false;
        settledHDRSurfaceHandoff = false;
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

    void updatePersistentSurfaceGeometry(const QSize &viewportSize, const QPolygonF &corners,
                                         const quint64 geometryGeneration, PanFrame pan = { })
    {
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
        holdPanTransform(persistentImageLayer, transform, pan);
        persistentImageLayer.affineTransform = transform;
        [CATransaction commit];
        // Like the SDR tile path this acknowledges geometry, not scanout.
        updateAtomicMaximum(frameFlow->presentedRenderGeneration, geometryGeneration);
        state.submittedRenderGeneration = geometryGeneration;
        state.submittedImageBounds = corners.boundingRect();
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
            updatePersistentSurfaceGeometry(latestViewportSize, latestCorners,
                                            state.requestedRenderGeneration);
            return;
        }
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        persistentImageLayer.opaque = !imageIsHDR && !image->sequenceHasAlpha();
        if (@available(macOS 15.0, *))
            persistentImageLayer.toneMapMode =
                    imageIsHDR ? CAToneMapModeNever : CAToneMapModeAutomatic;
        // Only replacing the surface changes the layer's source rectangle.
        persistentImageLayer.bounds = CGRectMake(0, 0, CGImageGetWidth(persistentImage),
                                                 CGImageGetHeight(persistentImage));
        persistentImageLayer.anchorPoint = CGPointZero;
        persistentImageLayer.position = CGPointZero;
        persistentImageLayer.contents = reinterpret_cast<id>(persistentImage);
        state.layerContentsHeadroom = std::max(1.0F, CGImageGetContentHeadroom(persistentImage));
        state.targetHeadroom = state.layerContentsHeadroom;
        persistentImageLayer.contentsScale = 1.0;
        persistentImageLayer.hidden = NO;
        persistentImageLayer.opacity = 1.0F;
        clearRetainedMetalLayer();
        clearRetainedSDRTileLayer();
        viewportBackgroundLayer.hidden = NO;
        metalLayer.opacity = 0.0F;
        metalLayer.hidden = YES;
        updatePersistentSurfaceGeometry(latestViewportSize, latestCorners,
                                        state.requestedRenderGeneration);

        holdingPreviousFrame = false;
        presentationState->hdrPrepared = YES;
        state.drawableGeometryMatches = true;
        state.transitionProgress = 1.0F;
        if (firstReveal) {
            presentationState->firstFrameSubmitted = YES;
            state.firstPresentedImageBounds = latestCorners.boundingRect();
            presentationContainerLayer.hidden = NO;
            presentationContainerLayer.opacity = 1.0F;
            setExtendedDynamicRangeEnabled(imageIsHDR);
            const auto gate = persistentSurfaceGate;
            const auto generation = presentationState->generation;
            // The layer has submitted content. Keep the Qt proxy until Core
            // Animation completes the transaction for this image generation.
            [CATransaction setCompletionBlock:^{
                dispatch_async(dispatch_get_main_queue(), ^{
                    auto *owner = static_cast<Impl *>(gate->owner.load());
                    if (!owner || owner->presentationState->generation != generation)
                        return;
                    owner->presentationState->firstFramePresented = YES;
                    owner->frameFlow->firstVisibleFrameUsesFinalHeadroom.store(true);
                    owner->frameFlow->presentedBrightnessProgress.store(1.0F);
                });
            }];
        }
        [CATransaction commit];
        renderPending = false;
        setDisplayLinkPaused(true);
    }

    void installPersistentSurface(CGImageRef surface, const double preparationMilliseconds,
                                  QvImage::ResourceReservation reservation = { })
    {
        state.persistentHDRSurfacePreparationMilliseconds = preparationMilliseconds;
        if (!surface) {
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

    bool needsHDRBrightnessUpdate() const
    {
        return lastOpeningHeadroomRise || metalHDRBlend.value != desiredHDRBlend()
                || metalHeadroom.progress < 1.0F
                || (presentationActive
                    && std::abs(displayTargetHeadroom() - metalHeadroom.to)
                            >= HDRHeadroomTolerance);
    }

    void scheduleSettledHDRSurface(const float headroom, const float blend)
    {
        if (persistentSurfaceReady || settledHDRSurfacePreparing || settledHDRSurfaceUnavailable
            || !imageIsHDR || image->sequenceSurface() || !preparedHDRImage
            || latestViewportSize.isEmpty() || needsHDRBrightnessUpdate()
            || headroom != state.targetHeadroom || blend != metalHDRBlend.value)
            return;
#ifdef FOVELLE_HDR_SURFACE_TESTING
        if (qEnvironmentVariableIsSet("FOVELLE_TEST_HDR_FORCE_METAL")) {
            settledHDRSurfaceUnavailable = true;
            return;
        }
#endif

        // Focus selects the settled brightness, not whether the window can
        // pan. An inactive window can reuse its SDR endpoint in the same way.
        CIImage *source = preparedHDRImage;
        const CGRect extent = CGRectIntegral(source.extent);
        if (CGRectIsEmpty(extent) || !std::isfinite(extent.size.width)
            || !std::isfinite(extent.size.height) || extent.size.width > 16384
            || extent.size.height > 16384) {
            settledHDRSurfaceUnavailable = true;
            return;
        }
        const auto footprint =
                ImageDecoding::estimate(QSize(extent.size.width, extent.size.height), 8, 256);
        if (footprint.state != ImageDecoding::SizeState::Known) {
            settledHDRSurfaceUnavailable = true;
            return;
        }
        const quint64 cacheBytes = footprint.bytes * 2;
        // This surface backs visible interaction. Account for both copies
        // without making display depend on other windows' preload headroom.
        const auto reservation = QvImage::reserveResources(cacheBytes, true);
        if (!reservation) {
            settledHDRSurfaceUnavailable = true;
            return;
        }
        settledHDRSurfacePreparing = true;
        const auto gate = persistentSurfaceGate;
        const auto serial = gate->surfaceSerial.load();
        CIContext *surfaceContext = persistentContext;
        CGColorSpaceRef space = CGColorSpaceRetain(outputColorSpace);
        const float contentHeadroom = state.contentHeadroom;
        CIImage *sdr = blend < 1.0F ? alignedSDRSource(image->sdrCIImage(), source.extent) : nil;
        dispatch_async(persistentSurfaceQueue, ^{
            @autoreleasepool {
                if (gate->surfaceSerial.load() == serial) {
                    const double start = CACurrentMediaTime();
                    CIImage *mapped =
                            makeHDRPresentationImage(source, sdr, contentHeadroom, headroom, blend);
                    CGImageRef rendered = [surfaceContext createCGImage:mapped
                                                               fromRect:extent
                                                                 format:kCIFormatRGBAh
                                                             colorSpace:space
                                                               deferred:NO];
                    CGImageRef surface = rendered
                            ? CGImageCreateCopyWithContentHeadroom(headroom, rendered)
                            : nullptr;
                    if (rendered)
                        CGImageRelease(rendered);
                    [surfaceContext clearCaches];
                    const double milliseconds = (CACurrentMediaTime() - start) * 1000.0;
                    dispatch_async(dispatch_get_main_queue(), ^{
                        auto *owner = static_cast<Impl *>(gate->owner.load());
                        if (owner && gate->surfaceSerial.load() == serial) {
                            owner->settledHDRSurfacePreparing = false;
                            owner->refreshDisplayHeadroom();
                            if (!surface) {
                                if (qEnvironmentVariableIsSet("FOVELLE_HDR_DIAGNOSTIC_LOG"))
                                    qInfo() << "FOVELLE_HDR_SURFACE allocation" << bool(surface);
                                owner->settledHDRSurfaceUnavailable = true;
                            } else if (!owner->latestViewportSize.isEmpty()
                                       && !owner->needsHDRBrightnessUpdate()
                                       && owner->state.targetHeadroom == headroom
                                       && owner->metalHDRBlend.value == blend) {
                                owner->installPersistentSurface(surface, milliseconds, reservation);
                            }
                        }
                        if (surface)
                            CGImageRelease(surface);
                    });
                }
                CGColorSpaceRelease(space);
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
        const int displayMaximum = maximumFramesPerSecondForCurrentDisplay();
        state.displayMaximumFramesPerSecond = displayMaximum;
        const auto policy = QVCocoaFunctions::displayFrameRatePolicy(displayMaximum);
        const auto range = CAFrameRateRangeMake(static_cast<float>(policy.minimum),
                                                static_cast<float>(policy.maximum),
                                                static_cast<float>(policy.preferred));
        if (recoveryDisplayLink)
            recoveryDisplayLink.preferredFrameRateRange = range;
        else
            link.preferredFrameRateRange = range;
        state.requestedFrameRateMinimum = static_cast<float>(policy.minimum);
        state.requestedFrameRateMaximum = static_cast<float>(policy.maximum);
        state.requestedFrameRatePreferred = static_cast<float>(policy.preferred);
        state.displayCanPresent240FPS = policy.displayCanPresent240FPS;
    }

    void startRecoveryDisplayLink()
    {
        if (@available(macOS 14.0, *)) {
            recoveryDisplayLink = [[nativeView
                    displayLinkWithTarget:displayLinkDelegate
                                 selector:@selector(recoveryDisplayLinkDidFire:)] retain];
            if (!recoveryDisplayLink)
                return;
            recoveryDisplayLink.paused = YES;
            displayLink.delegate = nil;
            [displayLink invalidate];
            [presentationState setMetalDisplayLink:nil];
            [displayLink release];
            displayLink = nil;

            // AppKit forbids pulling drawables from a CAMetalDisplayLink layer.
            // Keep its visible frame until a separately owned layer presents.
            CAMetalLayer *replacement = createMetalLayer(state.wantsExtendedDynamicRangeContent);
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            replacement.frame = metalLayer.frame;
            replacement.drawableSize = metalLayer.drawableSize;
            replacement.contentsScale = metalLayer.contentsScale;
            replacement.hidden = NO;
            if (!retainedMetalLayer && !metalLayer.hidden && metalLayer.opacity >= 0.999F) {
                retainedMetalLayer = metalLayer;
                holdingPreviousFrame = true;
            } else {
                [metalLayer removeFromSuperlayer];
                [metalLayer release];
            }
            metalLayer = replacement;
            [presentationState setMetalLayer:metalLayer];
            [presentationContainerLayer addSublayer:metalLayer];
            updateDrawableHeadroom(state.targetHeadroom);
            [CATransaction commit];
            recoveryLayerNeedsReveal = presentationState->firstFramePresented;
            if (!recoveryLayerNeedsReveal)
                presentationState->firstFrameSubmitted = NO;
            configureDisplayLinkFrameRate(nil);
            [recoveryDisplayLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
            state.usesRecoveryDisplayLink = true;
        }
    }

    void setDisplayLinkPaused(const bool paused)
    {
        const bool pauseMetal = paused || recoveryDisplayLink;
        if (displayLink.paused != pauseMetal)
            displayLink.paused = pauseMetal;
        if (recoveryDisplayLink.paused != paused)
            recoveryDisplayLink.paused = paused;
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
            layer.toneMapMode = CAToneMapModeNever;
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
        if (recoveryDisplayLink)
            return true;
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

        if (imageIsHDR != graph->isHDR()) {
            const auto viewportSize = latestViewportSize;
            const auto corners = latestCorners;
            setImageGraph(graph, true);
            render(viewportSize, corners, 1.0, false);
            return true;
        }
        if (imageIsHDR && !presentationState->firstFramePresented)
            return true;

        image = graph;
        state.contentHeadroom = graph->rendererMetadata().contentHeadroom;
        state.hasGainMap = graph->rendererMetadata().hasISOGainMap
                || graph->rendererMetadata().hasAppleGainMap;
        if (imageIsHDR) {
            clearPreparedImages();
            preparedHDRImage = [graph->hdrCIImage() retain];
            render(latestViewportSize, latestCorners, 1.0, false);
        } else {
            installPersistentSurface(graph->sequenceSurface(), 0.0);
        }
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
        sdrRefinement.stop();
        overviewNeedsPrefilter = false;
        tilePan.reset();
        imagePan.reset();
        recoveryLayerNeedsReveal = false;
        const bool canHoldPrevious = retainPrevious && image && nativeImage
                && currentPresentationOpacity() >= 0.999F
                && (presentationState->firstFramePresented || holdingPreviousFrame);
        const bool keepMetal = canHoldPrevious
                && (retainedMetalLayer || (!metalLayer.hidden && metalLayer.opacity >= 0.999F));
        const bool keepPersistent = canHoldPrevious && persistentImage
                && !persistentImageLayer.hidden && persistentImageLayer.opacity >= 0.999F;
        const bool keepTiles = canHoldPrevious
                && (retainedSDRTileLayer
                    || (!persistentSDRTileLayer.hidden
                        && persistentSDRTileLayer.opacity >= 0.999F));
        const bool previousEDR = state.wantsExtendedDynamicRangeContent;
        holdingPreviousFrame = keepMetal || keepPersistent || keepTiles;
        setDisplayLinkPaused(true);
        renderPending = false;
        pendingViewportSize = { };
        pendingCorners.clear();
        pendingLinearProgress = 0.0;
        pendingRequestTimestamp = 0.0;
        pendingInteractive = false;
        interactiveKeepAliveUntil = 0.0;
        frameFlow->retired = true;
        frameFlow = std::make_shared<HDRFrameFlowState>();
        clearPreparedImages();
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (keepTiles && !retainedSDRTileLayer) {
            retainedSDRTileLayer = persistentSDRTileLayer;
            persistentSDRTileLayer = createSDRTileContainer();
            [presentationContainerLayer insertSublayer:persistentSDRTileLayer
                                                 above:retainedSDRTileLayer];
            persistentSDRTileSurfaceReady = false;
        } else {
            clearPersistentSDRTileSurface();
            if (!keepTiles)
                clearRetainedSDRTileLayer();
        }
        [CATransaction commit];
        metalHeadroom = HDRBrightnessRamp();
        metalHDRBlend = HDRBrightnessRamp(0.0F);
        candidateHeadroom.reset();
        candidateHeadroomSince = 0.0;
        lastOpeningHeadroomRise.reset();
        image = nativeImage;
        imageIsHDR = nativeImage && nativeImage->isHDR();
        [presentationState resetForImage];
        discardPersistentSurface(keepPersistent);
        settledHDRSurfaceUnavailable = false;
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
        state.hdrPreparationFailed = false;
        retryHDRWithoutTexture = false;
        state.preparedGeometryActive = false;
        state.bootstrappingEDR = false;
        state.requestedDrawableWidth = 0;
        state.requestedDrawableHeight = 0;
        state.actualTextureWidth = 0;
        state.actualTextureHeight = 0;
        state.drawableGeometryMatches = false;
        state.firstPresentedImageBounds = { };
        state.submittedImageBounds = { };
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
        state.presentationActiveRequested = image != nullptr;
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
        state.sdrSurfaceTileCount = 0;
        state.usesSDROverview = false;
        state.sdrOverviewSize = { };
        overviewLayer = nil;
        blockedOverview = { };
        state.sdrActiveTileCount = 0;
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
        setExtendedDynamicRangeEnabled(nativeImage
                                       && (imageIsHDR || (holdingPreviousFrame && previousEDR)));
        return nativeImage != nullptr && state.rendererAvailable;
    }

    void invalidateGeometry()
    {
        // Geometry and HDR preparation have independent lifetimes. Keep the
        // visible drawable and its brightness while the new layout settles.
        latestViewportSize = { };
        latestCorners.clear();
        renderPending = false;
        setDisplayLinkPaused(true);
    }

    void clearPreparedImages()
    {
        [preparedHDRImage release];
        preparedHDRImage = nil;
        preparedHDRResources.reset();
    }

    void syncPresentationDiagnostics()
    {
        state.firstFrameSubmitted = presentationState->firstFrameSubmitted;
        state.firstFramePresented = presentationState->firstFramePresented;
        state.hdrPreparationInFlight = presentationState->hdrPreparationInFlight;
        state.hdrPrepared = presentationState->hdrPrepared;
        state.framesInFlight = frameFlow ? frameFlow->framesInFlight.load() : 0;
        state.frameInFlight = state.framesInFlight > 0;
        state.metalEncoding = frameFlow->metalEncoding.load();
        state.lastScheduledTimestamp = frameFlow->lastScheduledTimestamp.load();
        state.renderCount = frameFlow->renderCount.load();
        state.lastRenderMilliseconds = frameFlow->lastRenderMilliseconds.load();
        state.submittedFrameCount = frameFlow ? frameFlow->submittedFrameCount.load() : 0;
        state.zeroPresentedTimeCount = frameFlow ? frameFlow->zeroPresentedTimeCount.load() : 0;
        state.lastSubmittedTimestamp = frameFlow ? frameFlow->lastSubmittedTimestamp.load() : 0;
        state.lastCallbackTimestamp = frameFlow ? frameFlow->lastCallbackTimestamp.load() : 0;
        state.lastReportedPresentedTime =
                frameFlow ? frameFlow->lastReportedPresentedTime.load() : 0;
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
        state.displayLinkPaused = recoveryDisplayLink ? recoveryDisplayLink.paused
                                                      : (!displayLink || displayLink.paused);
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
        state.presentedHeadroom = frameFlow->presentedHeadroom.load();
        state.presentedHDRBlend = frameFlow->presentedHDRBlend.load();
        state.presentedTransition =
                frameFlow->presentedTransition.samples(frameFlow->lastPresentedTime.load());
        state.untimedTransition = frameFlow->untimedTransition.samples(state.lastCallbackTimestamp);
        state.holdingPreviousFrame = holdingPreviousFrame;
        state.presentedBrightnessProgress =
                frameFlow ? frameFlow->presentedBrightnessProgress.load() : 0.0F;
        state.presentationActiveRequested = image && presentationActive;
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

    static CIImage *alignedSDRSource(CIImage *sdr, const CGRect target)
    {
        if (!sdr)
            return nil;
        const CGRect extent = sdr.extent;
        if (CGRectIsEmpty(extent) || CGRectIsInfinite(extent))
            return nil;
        if (CGRectEqualToRect(extent, target))
            return sdr;
        const CGFloat sx = CGRectGetWidth(target) / CGRectGetWidth(extent);
        const CGFloat sy = CGRectGetHeight(target) / CGRectGetHeight(extent);
        const auto placement = CGAffineTransformMake(
                sx, 0, 0, sy, CGRectGetMinX(target) - sx * CGRectGetMinX(extent),
                CGRectGetMinY(target) - sy * CGRectGetMinY(extent));
        return [sdr imageByApplyingTransform:placement];
    }

    CIImage *imageForTexture(CIImage *source, const QSize &viewportSize, const QPolygonF &corners,
                             const CGSize textureSize, float headroom = 1.0F)
    {
        if (!source)
            return nil;
        const auto transform =
                sourceToTextureTransform(source.extent, viewportSize, corners, textureSize);
        if (!transform)
            return nil;
        CIImage *sdr = imageIsHDR && metalHDRBlend.value < 1.0F
                ? alignedSDRSource(image->sdrCIImage(), source.extent)
                : nil;
        source = scaleImage(source, *transform);
        if (imageIsHDR)
            source = makeHDRPresentationImage(source, scaleImage(sdr, *transform),
                                              state.contentHeadroom, headroom, metalHDRBlend.value);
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
        if (CIImage *single = nativeImage.fullSingleCIImage()) {
            state.usesSDRFullSingleImage = true;
            state.sdrActiveTileCount = 0;
            state.sdrVisibleTileCount = 0;
            return imageForTexture(single, viewportSize, corners, textureSize);
        }
        state.usesSDRFullSingleImage = false;

        const QSize sourceSize = nativeImage.pixelSize();
        const CGRect sourceExtent = CGRectMake(0, 0, sourceSize.width(), sourceSize.height());
        const auto transform =
                sourceToTextureTransform(sourceExtent, viewportSize, corners, textureSize);
        if (!transform)
            return nil;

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
        const bool replacesCachedHDR = imageIsHDR && persistentSurfaceReady;
        const bool replacesRecoveryLayer = recoveryLayerNeedsReveal;
        const bool replacesVisibleFrame = replacesCachedHDR || replacesRecoveryLayer;
        if ((!replacesVisibleFrame && presentationState->firstFrameSubmitted)
            || (replacesVisibleFrame && settledHDRSurfaceHandoff) || !state.drawableGeometryMatches
            || (imageIsHDR && !presentationState->hdrPrepared))
            return;

        if (replacesVisibleFrame)
            settledHDRSurfaceHandoff = true;
        else
            presentationState->firstFrameSubmitted = YES;
        const NSUInteger frameGeneration = presentationState->generation;
        QVHDRPresentationState *gate = presentationState;
        CAMetalLayer *submittedLayer = metalLayer;
        const auto ownerGate = persistentSurfaceGate;
        const auto visibleFlow = frameFlow;
        const QSize submittedViewport = viewportSize;
        const QPolygonF submittedCorners = corners;
        void (^revealLayer)(void) = ^{
            auto *owner = static_cast<Impl *>(ownerGate->owner.load());
            if (!owner || gate->generation != frameGeneration || submittedLayer != gate->metalLayer
                || (!replacesVisibleFrame && gate->firstFramePresented))
                return;
            if (replacesVisibleFrame)
                owner->settledHDRSurfaceHandoff = false;
            if (owner->latestViewportSize != submittedViewport
                || owner->latestCorners != submittedCorners) {
                if (!replacesVisibleFrame)
                    gate->firstFrameSubmitted = NO;
                owner->render(owner->latestViewportSize, owner->latestCorners, 1.0, false);
                return;
            }
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            if (replacesCachedHDR)
                owner->discardPersistentSurface(false);
            if (replacesRecoveryLayer)
                owner->recoveryLayerNeedsReveal = false;
            gate->metalLayer.hidden = NO;
            gate->metalLayer.opacity = 1.0F;
            gate->firstFramePresented = YES;
            if (!replacesVisibleFrame) {
                owner->state.firstPresentedImageBounds = submittedCorners.boundingRect();
                if (visibleFlow)
                    visibleFlow->firstVisibleFrameUsesFinalHeadroom.store(finalHeadroom);
            }
            // The new opaque drawable now covers any retained surface.
            owner->holdingPreviousFrame = false;
            owner->clearRetainedMetalLayer();
            if (!owner->persistentSurfaceReady && owner->persistentImage)
                owner->discardPersistentSurface(false);
            owner->clearRetainedSDRTileLayer();
            owner->showPresentationContainer();
            [CATransaction commit];
            if (owner->imageIsHDR && !replacesRecoveryLayer)
                owner->render(owner->latestViewportSize, owner->latestCorners, 1.0, false);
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
                if (gate->generation != frameGeneration || submittedLayer != gate->metalLayer
                    || (!replacesVisibleFrame && gate->firstFramePresented))
                    return;
                auto *owner = static_cast<Impl *>(ownerGate->owner.load());
                if (owner) {
                    if (replacesVisibleFrame)
                        owner->settledHDRSurfaceHandoff = false;
                    else
                        gate->firstFrameSubmitted = NO;
                    owner->render(owner->latestViewportSize, owner->latestCorners, 1.0, false);
                }
            });
        }];
    }

    void scheduleHDRPreparation(const QSize &viewportSize, const QPolygonF &corners,
                                const CGSize textureSize)
    {
        if (presentationState->hdrPrepared || presentationState->hdrPreparationInFlight)
            return;

        @autoreleasepool {
            CIImage *source = image->hdrCIImage();
            if (!source)
                return;
            const auto transform =
                    sourceToTextureTransform(source.extent, viewportSize, corners, textureSize);
            if (!transform)
                return;

            MTLTextureDescriptor *descriptor = [MTLTextureDescriptor
                    texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
                                                 width:static_cast<NSUInteger>(textureSize.width)
                                                height:static_cast<NSUInteger>(textureSize.height)
                                             mipmapped:NO];
            descriptor.storageMode = MTLStorageModePrivate;
            descriptor.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite
                    | MTLTextureUsageRenderTarget;
            id<MTLTexture> target = [device newTextureWithDescriptor:descriptor];
            id<MTLCommandBuffer> command = [commandQueue commandBuffer];
            if (!target || !command) {
                [target release];
                state.hdrPreparationFailed = true;
                setDisplayLinkPaused(true);
                return;
            }

            const auto gate = persistentSurfaceGate;
            const auto serial = gate->surfaceSerial.load();
            const auto graph = image;
            const auto extent = CGRectIntegral(source.extent);
            const auto footprint = ImageDecoding::estimate(graph->rendererMetadata().pixelSize, 8);
            const bool canMaterialize = !retryHDRWithoutTexture && !graph->sequenceSurface()
                    && footprint.state == ImageDecoding::SizeState::Known && footprint.bytes > 0
                    && extent.size.width <= 16384 && extent.size.height <= 16384;
            const auto reservation = canMaterialize
                    ? QvImage::reserveResources(footprint.bytes, true)
                    : QvImage::ResourceReservation();
            id<MTLDevice> renderDevice = device;
            const float headroom = state.contentHeadroom;
            CIImage *sdr = alignedSDRSource(graph->sdrCIImage(), source.extent);
            const CGRect bounds = CGRectMake(0, 0, textureSize.width, textureSize.height);
            const bool nearest = smoothScalingMode == Qv::SmoothScalingMode::Disabled;
            const bool highQuality = smoothScalingMode == Qv::SmoothScalingMode::Expensive
                    || (smoothScalingMode == Qv::SmoothScalingMode::Bilinear
                        && needsMinificationPrefilter(*transform));
            CIImage *background =
                    backgroundImageForTexture(bounds, textureSize.width / viewportSize.width(),
                                              textureSize.height / viewportSize.height());
            CIContext *conversionContext = persistentContext;
            CIContext *renderContext = context;
            CGColorSpaceRef space = CGColorSpaceRetain(outputColorSpace);
            presentationState->hdrPreparationInFlight = YES;
            dispatch_async(persistentSurfaceQueue, ^{
                @autoreleasepool {
                    if (gate->surfaceSerial.load() == serial) {
                        QElapsedTimer elapsed;
                        elapsed.start();
                        CIImage *prepared = source;
                        quint64 retainedBytes = 0;
                        if (reservation) {
                            MTLTextureDescriptor *full = [MTLTextureDescriptor
                                    texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
                                                                 width:size_t(extent.size.width)
                                                                height:size_t(extent.size.height)
                                                             mipmapped:NO];
                            full.storageMode = MTLStorageModePrivate;
                            full.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite
                                    | MTLTextureUsageRenderTarget;
                            if (id<MTLTexture> texture =
                                        [renderDevice newTextureWithDescriptor:full]) {
                                CIImage *linear = [CIImage
                                        imageWithMTLTexture:texture
                                                    options:@{ kCIImageColorSpace : (id)space }];
                                if (linear) {
                                    const auto normalize = CGAffineTransformMakeTranslation(
                                            -extent.origin.x, -extent.origin.y);
                                    [conversionContext render:[source imageByApplyingTransform:
                                                                              normalize]
                                                 toMTLTexture:texture
                                                commandBuffer:command
                                                       bounds:CGRectMake(0, 0, extent.size.width,
                                                                         extent.size.height)
                                                   colorSpace:space];
                                    prepared = [linear
                                            imageByApplyingTransform:CGAffineTransformInvert(
                                                                             normalize)];
                                    retainedBytes = footprint.bytes;
                                }
                                [texture release];
                            }
                            reservation->resize(retainedBytes);
                        }
                        if (gate->surfaceSerial.load() == serial) {
                            CIImage *base = sdr ?: prepared;
                            if (nearest)
                                base = [base imageBySamplingNearest];
                            base = [base imageByApplyingTransform:*transform
                                            highQualityDownsample:highQuality];
                            CIImage *sample =
                                    [makeHDRPresentationImage(base, base, headroom, 1.0F, 0.0F)
                                            imageByCroppingToRect:bounds];
                            CIImage *frame = [sample imageByCompositingOverImage:background];
                            if (frame)
                                [renderContext render:frame
                                         toMTLTexture:target
                                        commandBuffer:command
                                               bounds:bounds
                                           colorSpace:space];
                            [command addCompletedHandler:^(id<MTLCommandBuffer> completed) {
                                const bool ready = frame
                                        && completed.status == MTLCommandBufferStatusCompleted;
                                const double ms = elapsed.nsecsElapsed() / 1000000.0;
                                dispatch_async(dispatch_get_main_queue(), ^{
                                    auto *owner = static_cast<Impl *>(gate->owner.load());
                                    if (!owner || gate->surfaceSerial.load() != serial)
                                        return;
                                    owner->presentationState->hdrPreparationInFlight = NO;
                                    if (ready) {
                                        owner->preparedHDRImage = [prepared retain];
                                        owner->preparedHDRResources = reservation;
                                        owner->state.persistentHDRSurfaceBytes = retainedBytes;
                                        owner->state.persistentHDRSurfacePreparationMilliseconds =
                                                ms;
                                        owner->presentationState->hdrPrepared = YES;
                                    } else if (retainedBytes > 0) {
                                        owner->retryHDRWithoutTexture = true;
                                    } else {
                                        owner->state.hdrPreparationFailed = true;
                                        return;
                                    }
                                    owner->render(owner->latestViewportSize, owner->latestCorners,
                                                  1.0, false);
                                });
                            }];
                            [command commit];
                        }
                    }
                    CGColorSpaceRelease(space);
                }
            });
            [target release];
        }
    }

    void traceGeometry(quint64 generation, const QPolygonF &corners) const
    {
        static const bool trace = qEnvironmentVariableIsSet("FOVELLE_PAN_TRACE");
        if (trace)
            qInfo() << qSetRealNumberPrecision(16) << "FOVELLE_COMMIT" << viewport
                    << "time=" << CACurrentMediaTime() << "generation=" << generation
                    << "origin=" << corners.first();
    }

    void render(const QSize &viewportSize, const QPolygonF &corners, const qreal linearProgress,
                const bool interactive, PanFrame pan = { })
    {
        if (!state.rendererAvailable || !image || state.hdrPreparationFailed
            || viewportSize.isEmpty() || corners.size() < 4)
            return;

        // The 100 ms headroom monitor already tracks both display properties
        // during steady HDR motion. Avoid synchronous NSScreen queries per delta.
        const bool steadyHDR = interactive && imageIsHDR && persistentSurfaceReady
                && presentationState->firstFramePresented && !settledHDRSurfaceHandoff
                && !needsHDRBrightnessUpdate() && pendingInteractive;
        if (!steadyHDR
            && maximumFramesPerSecondForCurrentDisplay() != state.displayMaximumFramesPerSecond)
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
            // Generating a trilinear mip chain on first use of a 16K tile
            // can stall the render server for many refreshes. Use the existing
            // prefiltered levels plus linear sampling during motion only.
            if ((interactive || pan.period > 0) && !nativeSDR->overviewLevels().isEmpty()
                && smoothScalingMode != Qv::SmoothScalingMode::Disabled) {
                const bool starting = !sdrRefinement.isActive();
                sdrRefinement.start();
                if (starting)
                    updateImageLayerSampling();
            }
            updatePersistentSDRTileGeometry(*nativeSDR, viewportSize, corners, pan);
            revealPersistentSDRTileSurface(corners);
            [CATransaction commit];
            const double elapsedMilliseconds = geometryTimer.nsecsElapsed() / 1000000.0;
            traceGeometry(geometryGeneration, corners);
            state.submittedRenderGeneration = geometryGeneration;
            frameFlow->lastRenderMilliseconds = elapsedMilliseconds;
            state.lastGPUExecutionMilliseconds = 0.0;
            ++frameFlow->renderCount;
            if (interactive)
                ++state.compositorInteractiveSubmissionCount;
            if (frameFlow) {
                // The transaction acknowledges geometry only. No drawable
                // exists from which to obtain a presentation timestamp.
                frameFlow->presentedRenderGeneration.store(geometryGeneration);
                if (interactive)
                    updateAtomicMaximum(frameFlow->maximumInteractiveRenderMilliseconds,
                                        elapsedMilliseconds);
            }
            renderPending = false;
            pendingInteractive = interactive;
            interactiveKeepAliveUntil = 0.0;
            setDisplayLinkPaused(true);
            return;
        }
        if (imageIsHDR && !steadyHDR)
            refreshDisplayHeadroom();
        if (!imageIsHDR && image->sequenceSurface() && !persistentSurfaceReady) {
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
            updatePersistentSurfaceGeometry(viewportSize, corners, geometryGeneration, pan);
            traceGeometry(geometryGeneration, corners);
            frameFlow->lastRenderMilliseconds = geometryTimer.nsecsElapsed() / 1000000.0;
            ++frameFlow->renderCount;
            if (interactive)
                ++state.compositorInteractiveSubmissionCount;
            if (!imageIsHDR || (!needsHDRBrightnessUpdate() && !settledHDRSurfaceHandoff)) {
                renderPending = false;
                pendingInteractive = interactive;
                interactiveKeepAliveUntil = 0.0;
                setDisplayLinkPaused(true);
                return;
            }
        }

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
        if (holdingPreviousFrame && !retainedMetalLayer && metalLayer.opacity >= 0.999F) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            retainVisibleMetalLayer(requestedSize);
            [CATransaction commit];
        }
        const bool drawableSizeChanged =
                std::abs(metalLayer.drawableSize.width - requestedSize.width) > 0.5
                || std::abs(metalLayer.drawableSize.height - requestedSize.height) > 0.5;
        if (drawableSizeChanged || metalLayer.contentsScale != backingScale || metalLayer.hidden) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            metalLayer.frame = presentationContainerLayer.bounds;
            metalLayer.contentsScale = backingScale;
            metalLayer.hidden = NO;
            if (drawableSizeChanged)
                metalLayer.drawableSize = requestedSize;
            [CATransaction commit];
        }
        if (drawableSizeChanged)
            rebuildDisplayLinkForDrawableResize(metalLayer);

        ++state.renderRequestCount;
        if (renderPending)
            ++state.coalescedRenderRequestCount;
        else
            lastDrawableProgress = CACurrentMediaTime();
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
        setDisplayLinkPaused(false);
    }

    void renderDisplayLinkUpdate(CAMetalDisplayLinkUpdate *update)
    {
        if (update && recoveryDisplayLink)
            return;
#ifdef FOVELLE_HDR_SURFACE_TESTING
        if (update && qEnvironmentVariableIsSet("FOVELLE_TEST_INTERRUPT_HDR_DISPLAY_LINK"))
            return;
#endif
        ++state.displayLinkCallbackCount;
        lastDisplayLinkUpdate = CACurrentMediaTime();
        static const bool trace = qEnvironmentVariableIsSet("FOVELLE_PAN_TRACE");
        if (trace)
            qInfo() << qSetRealNumberPrecision(16) << "FOVELLE_DISPLAY_LINK" << viewport
                    << "time=" << lastDisplayLinkUpdate << "target=" << update.targetTimestamp
                    << "pending=" << renderPending << "generation=" << pendingRenderGeneration
                    << "in_flight=" << frameFlow->framesInFlight.load();
        const bool keepAlive = interactiveKeepAliveUntil > lastDisplayLinkUpdate;
        if (!renderPending) {
            if (!keepAlive)
                setDisplayLinkPaused(true);
            return;
        }
        // Keep geometry latest-only. The HDR graph can use a full viewport of
        // intermediates, so limit it to one outstanding GPU submission.
        const int maximumFramesInFlight = imageIsHDR ? 1 : 3;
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
        id<CAMetalDrawable> drawable = update ? update.drawable : [metalLayer nextDrawable];
        const bool submitted =
                renderToDrawable(drawable, viewportSize, corners, linearProgress, renderGeneration,
                                 requestTimestamp, update.targetTimestamp, interactive);
        if (submitted && pendingRenderGeneration == renderGeneration) {
            if (interactive)
                ++state.displayLinkInteractiveSubmissionCount;
            renderPending = imageIsHDR && !persistentSurfaceReady
                    && (!presentationState->firstFramePresented || needsHDRBrightnessUpdate()
                        || candidateHeadroom);
            lastDrawableProgress = CACurrentMediaTime();
            if (renderPending)
                pendingRequestTimestamp = lastDrawableProgress;
            if (!renderPending && !keepAlive)
                setDisplayLinkPaused(true);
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

    float displayTargetHeadroom() const
    {
        const float available = QVCocoaFunctions::effectiveHDRHeadroom(
                state.contentHeadroom, state.displayRenderingHeadroom, 1.0);
        // AppKit can report sub-percent jitter around reference white while
        // the display switches into EDR. Keep that interval at unity.
        return available < 1.0F + HDRHeadroomTolerance ? 1.0F : available;
    }

    float desiredHDRBlend() const
    {
        return presentationActive && metalHeadroom.to > 1.0F ? 1.0F : 0.0F;
    }

    void followOpeningHeadroom(float target, double now)
    {
        if (!lastOpeningHeadroomRise)
            return;
        // The display can keep ramping beyond the SDR/HDR crossfade. Follow
        // that rise without starting another crossfade or caching a transient
        // surface. Bound each increase in case the screen reports a large step.
        const float delta = target - metalHeadroom.to;
        if (!presentationActive || delta <= -HDRHeadroomTolerance) {
            lastOpeningHeadroomRise.reset();
        } else if (delta >= HDRHeadroomTolerance) {
            metalHeadroom = HDRBrightnessRamp(
                    std::min(target, metalHeadroom.to * MaximumOpeningHeadroomGrowth));
            lastOpeningHeadroomRise = now;
        } else if (now - *lastOpeningHeadroomRise >= HDRHeadroomObservationSeconds) {
            metalHeadroom = HDRBrightnessRamp(target);
            lastOpeningHeadroomRise.reset();
        }
    }

    void updateMetalHeadroom(double presentationTime)
    {
        state.targetHeadroom = 1.0F;
        state.transitionProgress = imageIsHDR ? 0.0F : 1.0F;
        if (!imageIsHDR || !presentationState->firstFramePresented
            || frameFlow->lastCallbackTimestamp.load() <= 0.0)
            return;

        const float target = displayTargetHeadroom();
        const double now = presentationTime;
        followOpeningHeadroom(target, now);
        const bool opening = metalHeadroom.to == 1.0F && metalHDRBlend.value == 0.0F;
        // When EDR wakes up, the available range may increase every refresh.
        // Keep the observation start while it rises. A dip still restarts it.
        if (opening && candidateHeadroom && target > *candidateHeadroom)
            candidateHeadroom = target;
        if (!presentationActive) {
            candidateHeadroom.reset();
            // Freeze the HDR rendition underneath the fading SDR/HDR blend.
            if (metalHeadroom.progress < 1.0F)
                metalHeadroom.retarget(metalHeadroom.value, presentationTime);
        } else if (lastOpeningHeadroomRise
                   || std::abs(target - metalHeadroom.to) < HDRHeadroomTolerance) {
            candidateHeadroom.reset();
        } else if (!candidateHeadroom
                   || std::abs(target - *candidateHeadroom) >= HDRHeadroomTolerance) {
            candidateHeadroom = target;
            candidateHeadroomSince = now;
        } else if (now - candidateHeadroomSince >= HDRHeadroomObservationSeconds
                   && (metalHeadroom.progress >= 1.0F || target < metalHeadroom.to)) {
            if (metalHDRBlend.value == 0.0F) {
                metalHeadroom = HDRBrightnessRamp(target);
                if (opening)
                    lastOpeningHeadroomRise = now;
            } else {
                metalHeadroom.retarget(target, presentationTime);
            }
            candidateHeadroom.reset();
        }
        metalHeadroom.advance(presentationTime);
        const float blend = desiredHDRBlend();
        if (blend != metalHDRBlend.to)
            metalHDRBlend.retarget(blend, presentationTime);
        metalHDRBlend.advance(presentationTime);
        state.targetHeadroom = 1.0F + (metalHeadroom.value - 1.0F) * metalHDRBlend.value;
        state.transitionProgress = candidateHeadroom && metalHDRBlend.value == 0.0F
                ? 0.0F
                : std::min(metalHeadroom.progress, metalHDRBlend.progress);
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
            if (presentationState->hdrPreparationInFlight) {
                setDisplayLinkPaused(true);
                return false;
            }

            if (imageIsHDR)
                refreshDisplayHeadroom();
            // Don't queue a brighter drawable while the initial one is still
            // waiting to become visible.
            if (imageIsHDR && presentationState->firstFrameSubmitted
                && !presentationState->firstFramePresented)
                return false;
            if (settledHDRSurfaceHandoff)
                return false;
            const CGSize requestedSize =
                    CGSizeMake(state.requestedDrawableWidth, state.requestedDrawableHeight);

            if (holdingPreviousFrame && metalLayer.opacity > 0.0F) {
                // A replacement drawable pool could not be allocated.
                [CATransaction begin];
                [CATransaction setDisableActions:YES];
                metalLayer.opacity = 0.0F;
                presentationContainerLayer.hidden = YES;
                holdingPreviousFrame = false;
                [CATransaction commit];
            }

            if (imageIsHDR && !presentationState->hdrPrepared) {
                scheduleHDRPreparation(viewportSize, corners, requestedSize);
                setDisplayLinkPaused(presentationState->hdrPreparationInFlight
                                     || state.hdrPreparationFailed);
                return false;
            }
            if (!imageIsHDR)
                presentationState->hdrPrepared = YES;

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

            // Advance once per submitted frame using the host clock. Display
            // link estimates can repeat or move backward on virtual screens.
            if (!persistentSurfaceReady)
                updateMetalHeadroom(CACurrentMediaTime());
#ifdef FOVELLE_HDR_SURFACE_TESTING
            if (state.transitionProgress > 0.0F && state.transitionProgress < 1.0F
                && qEnvironmentVariableIsSet("FOVELLE_TEST_STALL_HDR_RAMP")) {
                qunsetenv("FOVELLE_TEST_STALL_HDR_RAMP");
                QThread::msleep(150);
            }
#endif
            const float taggedHeadroom = state.targetHeadroom;
            if (state.layerContentsHeadroom != taggedHeadroom || persistentSurfaceReady) {
                [CATransaction begin];
                [CATransaction setDisableActions:YES];
                updateDrawableHeadroom(taggedHeadroom);
                [CATransaction commit];
            }
            state.preparedGeometryActive = imageIsHDR && preparedHDRImage;
            CIImage *source = nil;
            const auto nativeSDR = dynamic_cast<const NativeSDRGraph *>(image.get());
            if (nativeSDR) {
                source = tiledSDRImageForTexture(*nativeSDR, viewportSize, corners, actualSize);
            } else {
                source = imageForTexture(preparedHDRImage, viewportSize, corners, actualSize,
                                         metalHeadroom.value);
            }
            const bool usesAuthoritativeSDRFrame = nativeSDR != nullptr;
            if (!source)
                return false;

            const CGRect destinationBounds = CGRectMake(0, 0, actualSize.width, actualSize.height);
            const float submittedBrightness = state.transitionProgress;
            const float submittedHeadroom = state.targetHeadroom;
            const float submittedHDRBlend = imageIsHDR ? metalHDRBlend.value : 0.0F;
            const bool finalHeadroom = submittedBrightness >= 0.999F;
            revealAfterPresentation(drawable, commandBuffer, finalHeadroom, viewportSize, corners);
            state.submittedRenderGeneration = renderGeneration;
            state.submittedImageBounds = corners.boundingRect();
            const auto submittedFlow = frameFlow;
#ifdef FOVELLE_HDR_SURFACE_TESTING
            const bool suppressDisplayTime =
                    qEnvironmentVariableIsSet("FOVELLE_TEST_UNTIMED_DRAWABLES");
            constexpr size_t sampleStride = 256;
            constexpr size_t sampleCount = 5;
            id<MTLBuffer> pixelSamples =
                    imageIsHDR && qEnvironmentVariableIsSet("FOVELLE_HDR_SAMPLE_PRESENTED_PIXELS")
                    ? [device newBufferWithLength:sampleCount * sampleStride
                                          options:MTLResourceStorageModeShared]
                    : nil;
            const auto releaseSamples = qScopeGuard([pixelSamples] { [pixelSamples release]; });
#endif
            const auto presentationCallTimestamp = std::make_shared<std::atomic<double>>(0.0);
            submittedFlow->framesInFlight.fetch_add(1);
            [commandBuffer addScheduledHandler:^(id<MTLCommandBuffer>) {
                // Callback delivery may lag scheduling. Keep it separate from
                // the CPU submission timestamp and the drawable display time.
                submittedFlow->lastScheduledTimestamp.store(CACurrentMediaTime());
            }];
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
                if (imageIsHDR && presentationState->firstFramePresented
                    && !recoveryLayerNeedsReveal && !persistentSurfaceReady
                    && !settledHDRSurfacePreparing && !settledHDRSurfaceUnavailable
                    && !image->sequenceSurface() && finalHeadroom && !needsHDRBrightnessUpdate()) {
                    const auto gate = persistentSurfaceGate;
                    const auto serial = gate->surfaceSerial.load();
                    [drawable addPresentedHandler:^(id<MTLDrawable>) {
                        dispatch_async(dispatch_get_main_queue(), ^{
                            auto *owner = static_cast<Impl *>(gate->owner.load());
                            if (owner && gate->surfaceSerial.load() == serial)
                                owner->scheduleSettledHDRSurface(submittedHeadroom,
                                                                 submittedHDRBlend);
                        });
                    }];
                }
                const bool presentationLogging =
                        qEnvironmentVariableIsSet("FOVELLE_HDR_DIAGNOSTIC_LOG")
                        || qEnvironmentVariableIsSet("FOVELLE_HDR_PRESENTATION_LOG")
                        || qEnvironmentVariableIsSet("FOVELLE_PAN_TRACE");
                [drawable addPresentedHandler:^(id<MTLDrawable> presentedDrawable) {
                    if (!submittedFlow)
                        return;
                    double presentedTime = presentedDrawable.presentedTime;
#ifdef FOVELLE_HDR_SURFACE_TESTING
                    if (suppressDisplayTime)
                        presentedTime = 0;
#endif
                    const double callbackTime = CACurrentMediaTime();
                    const quint64 presentedCount =
                            submittedFlow->record(presentedTime, callbackTime);
                    if (presentationLogging)
                        std::fprintf(stderr,
                                     "FOVELLE_DRAWABLE generation=%llu request=%.9f "
                                     "target=%.9f submit=%.9f callback=%.9f reported=%.9f\n",
                                     static_cast<unsigned long long>(renderGeneration),
                                     requestTimestamp, targetTimestamp,
                                     presentationCallTimestamp->load(), callbackTime,
                                     presentedTime);
                    // Recovery layers may acknowledge every drawable with a
                    // zero time. Keep lifecycle progress independent of FPS
                    // so the watchdog doesn't resubmit the same geometry forever.
                    updateAtomicMaximum(submittedFlow->presentedRenderGeneration, renderGeneration);
                    submittedFlow->presentedHeadroom.store(submittedHeadroom);
                    submittedFlow->presentedHDRBlend.store(submittedHDRBlend);
                    submittedFlow->presentedBrightnessProgress.store(submittedBrightness);
                    const bool missedDeadline = targetTimestamp > 0.0
                            && presentationCallTimestamp->load() > targetTimestamp;
                    if (missedDeadline)
                        submittedFlow->missedTargetDeadlineCount.fetch_add(1);
                    if (!presentedCount) {
                        submittedFlow->untimedTransition.record(callbackTime, submittedHeadroom,
                                                                submittedHDRBlend,
                                                                submittedBrightness);
                        return;
                    }
                    submittedFlow->presentedTransition.record(presentedTime, submittedHeadroom,
                                                              submittedHDRBlend,
                                                              submittedBrightness);
                    const double intervalMilliseconds =
                            submittedFlow->lastPresentedIntervalMilliseconds.load();
                    const double requestToPresentationMilliseconds =
                            std::max(0.0, (presentedTime - requestTimestamp) * 1000.0);
                    submittedFlow->lastRequestToPresentationMilliseconds.store(
                            requestToPresentationMilliseconds);
                    if (usesAuthoritativeSDRFrame)
                        submittedFlow->sdrAuthoritativePresentedFrameCount.fetch_add(1);
#ifdef FOVELLE_HDR_SURFACE_TESTING
                    if (pixelSamples) {
                        std::array<double, sampleCount> peak;
                        const auto *bytes = static_cast<const char *>(pixelSamples.contents);
                        for (size_t i = 0; i < peak.size(); ++i) {
                            qfloat16 pixel[4];
                            std::memcpy(pixel, bytes + i * sampleStride, sizeof(pixel));
                            peak[i] =
                                    std::max({ float(pixel[0]), float(pixel[1]), float(pixel[2]) });
                        }
                        std::fprintf(stderr,
                                     "FOVELLE_HDR_PIXELS {\"time\":%.6f,\"frame\":%llu,"
                                     "\"headroom\":%.5f,\"peaks\":[%.6f,%.6f,%.6f,%.6f,%.6f]}\n",
                                     presentedTime, static_cast<unsigned long long>(presentedCount),
                                     double(submittedHeadroom), peak[0], peak[1], peak[2], peak[3],
                                     peak[4]);
                    }
#endif
                    if (presentationLogging) {
                        std::fprintf(
                                stderr,
                                "FOVELLE_PRESENT {\"generation\":%llu,"
                                "\"presented_count\":%llu,\"interactive\":%s,"
                                "\"final_headroom\":%s,\"brightness\":%.4f,\"interval_ms\":%.3f,"
                                "\"headroom\":%.5f,\"hdr_blend\":%.5f,\"request_to_present_ms\":%."
                                "3f,"
                                "\"missed_target\":%s}\n",
                                static_cast<unsigned long long>(renderGeneration),
                                static_cast<unsigned long long>(presentedCount),
                                interactive ? "true" : "false", finalHeadroom ? "true" : "false",
                                double(submittedBrightness), intervalMilliseconds,
                                double(submittedHeadroom), double(submittedHDRBlend),
                                requestToPresentationMilliseconds,
                                missedDeadline ? "true" : "false");
                    }
                }];
            }
            // Reserve the in-flight slot before queueing. The copied block
            // owns the Objective-C objects and leases independently of Impl.
            const auto sourceGraph = image;
            const auto textureLease = preparedHDRResources;
            const auto drawableLease = drawableResources;
            CIImage *encodedSource = source;
            id<CAMetalDrawable> encodedDrawable = drawable;
            id<MTLCommandBuffer> encodedCommandBuffer = commandBuffer;
            CIContext *renderContext = context;
            CGColorSpaceRef renderColorSpace = CGColorSpaceRetain(outputColorSpace);
#ifdef FOVELLE_HDR_SURFACE_TESTING
            const bool slowEncode =
                    interactive && qEnvironmentVariableIsSet("FOVELLE_TEST_SLOW_METAL_ENCODE");
#endif
            dispatch_async(renderQueue, ^{
                @autoreleasepool {
                    Q_UNUSED(sourceGraph);
                    Q_UNUSED(textureLease);
                    Q_UNUSED(drawableLease);
                    const auto cleanup = qScopeGuard([&] {
                        submittedFlow->metalEncoding = false;
                        CGColorSpaceRelease(renderColorSpace);
                    });
                    submittedFlow->metalEncoding = true;
#ifdef FOVELLE_HDR_SURFACE_TESTING
                    if (slowEncode)
                        QThread::msleep(160);
#endif
                    if (submittedFlow->retired)
                        return;
                    QElapsedTimer timer;
                    timer.start();
                    [renderContext render:encodedSource
                             toMTLTexture:encodedDrawable.texture
                            commandBuffer:encodedCommandBuffer
                                   bounds:destinationBounds
                               colorSpace:renderColorSpace];
#ifdef FOVELLE_HDR_SURFACE_TESTING
                    if (pixelSamples) {
                        auto blit = [encodedCommandBuffer blitCommandEncoder];
                        const auto texture = encodedDrawable.texture;
                        for (size_t i = 0; i < sampleCount; ++i) {
                            const auto x =
                                    std::min(texture.width - 1,
                                             texture.width * (2 * i + 1) / (2 * sampleCount));
                            [blit copyFromTexture:texture
                                                 sourceSlice:0
                                                 sourceLevel:0
                                                sourceOrigin:MTLOriginMake(x, texture.height / 2, 0)
                                                  sourceSize:MTLSizeMake(1, 1, 1)
                                                    toBuffer:pixelSamples
                                           destinationOffset:i * sampleStride
                                      destinationBytesPerRow:sampleStride
                                    destinationBytesPerImage:sampleStride];
                        }
                        [blit endEncoding];
                    }
#endif
                    if (submittedFlow->retired)
                        return;
                    // Presentation is ordered after every Core Image command
                    // encoded in this command buffer. A drawable supplied by
                    // CAMetalDisplayLink must use ordinary present; targetTimestamp
                    // is the deadline by which present needs to be called, not a
                    // time to pass to a timed-presentation selector.
                    const double submittedAt = CACurrentMediaTime();
                    presentationCallTimestamp->store(submittedAt);
                    submittedFlow->lastSubmittedTimestamp.store(submittedAt);
                    ++submittedFlow->submittedFrameCount;
                    [encodedCommandBuffer presentDrawable:encodedDrawable];
                    [encodedCommandBuffer commit];
                    const double elapsedMilliseconds = timer.nsecsElapsed() / 1000000.0;
                    submittedFlow->lastRenderMilliseconds = elapsedMilliseconds;
                    ++submittedFlow->renderCount;
                    if (interactive)
                        updateAtomicMaximum(submittedFlow->maximumInteractiveRenderMilliseconds,
                                            elapsedMilliseconds);
                }
            });
            return true;
        }
        return false;
    }

    // Counting intersecting tiles is diagnostic work. Keep pan submission
    // independent of the number of source tiles.
    int visibleSDRTileCount(const NativeSDRGraph &nativeImage) const
    {
        const auto viewportSize = latestViewportSize;
        const auto sourceSize = nativeImage.pixelSize();
        const auto transform = persistentSDRTileLayer.affineTransform;
        const CGRect viewportBounds =
                CGRectMake(0.0, 0.0, viewportSize.width(), viewportSize.height());
        int visibleTileCount = 0;
        for (const NativeSDRGraph::Tile &tile : nativeImage.sourceTiles()) {
            CGRect viewportTile = tile.layerFrame;
            viewportTile.origin.y = sourceSize.height() - CGRectGetMaxY(tile.layerFrame);
            if (CGRectIntersectsRect(CGRectApplyAffineTransform(viewportTile, transform),
                                     viewportBounds))
                ++visibleTileCount;
        }
        return visibleTileCount;
    }

    HDRRendererDiagnostics diagnostics()
    {
        syncPresentationDiagnostics();
        if (persistentSDRTileSurfaceReady) {
            if (const auto *sdr = dynamic_cast<const NativeSDRGraph *>(image.get()))
                state.sdrVisibleTileCount = visibleSDRTileCount(*sdr);
        }
        return state;
    }

    QWidget *viewport{ nullptr };
    NSView *nativeView{ nil };
    CALayer *presentationContainerLayer{ nil };
    CALayer *viewportBackgroundLayer{ nil };
    CALayer *persistentSDRTileLayer{ nil };
    CGRect tileCoverage{ CGRectNull };
    QSize blockedOverview;
    CALayer *overviewLayer{ nil }; // Owned by the current tile container.
    CALayer *retainedSDRTileLayer{ nil };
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
    CADisplayLink *recoveryDisplayLink{ nil };
    bool recoveryLayerNeedsReveal{ false };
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
    bool settledHDRSurfacePreparing{ false };
    bool settledHDRSurfaceUnavailable{ false };
    bool settledHDRSurfaceHandoff{ false };
    QSize latestViewportSize;
    QPolygonF latestCorners;
    QvImage::ResourceReservation preparedHDRResources;
    CIImage *preparedHDRImage{ nil };
    std::shared_ptr<const NativeMetalImageGraph> image;
    QTimer sdrRefinement;
    bool overviewNeedsPrefilter = false;
    QTimer *headroomMonitor{ nullptr };
    bool imageIsHDR{ false };
    bool retryHDRWithoutTexture{ false };
    bool holdingPreviousFrame{ false };
    bool presentationActive{ true };
    HDRBrightnessRamp metalHeadroom;
    HDRBrightnessRamp metalHDRBlend{ 0.0F };
    std::optional<float> candidateHeadroom;
    double candidateHeadroomSince{ 0.0 };
    std::optional<double> lastOpeningHeadroomRise;
    bool renderPending{ false };
    QSize pendingViewportSize;
    QPolygonF pendingCorners;
    qreal pendingLinearProgress{ 0.0 };
    bool pendingInteractive{ false };
    CFTimeInterval pendingRequestTimestamp{ 0.0 };
    CFTimeInterval lastDrawableProgress{ 0.0 };
    CFTimeInterval lastDisplayLinkUpdate{ 0.0 };
    CFTimeInterval interactiveKeepAliveUntil{ 0.0 };
    quint64 pendingRenderGeneration{ 0 };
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

bool QVCocoaFunctions::HDRRenderer::canPacePan() const
{
    return impl
            && (impl->persistentSDRTileSurfaceReady
                || (impl->persistentSurfaceReady && !impl->settledHDRSurfaceHandoff
                    && !impl->needsHDRBrightnessUpdate()));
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

void QVCocoaFunctions::HDRRenderer::setPresentationActive(const bool active)
{
    if (impl)
        impl->presentationActive = active;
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
                                           const qreal transitionProgress, const bool interactive,
                                           PanFrame pan)
{
    if (impl)
        impl->render(viewportSize, imageCorners, transitionProgress, interactive, pan);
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

QVCocoaFunctions::DisplayFrameRatePolicy
QVCocoaFunctions::displayFrameRatePolicy(const qreal displayMaximumFramesPerSecond)
{
    constexpr qreal FallbackDisplayFramesPerSecond = 60.0;
    constexpr qreal RequiredFramesPerSecond = 240.0;
    const qreal displayMaximum =
            std::isfinite(displayMaximumFramesPerSecond) && displayMaximumFramesPerSecond > 0.0
            ? displayMaximumFramesPerSecond
            : FallbackDisplayFramesPerSecond;

    return { std::min(displayMaximum, RequiredFramesPerSecond), displayMaximum, displayMaximum,
             displayMaximum >= RequiredFramesPerSecond };
}

QVector<float> QVCocoaFunctions::HDRRenderer::probePreparedHDRPixels() const
{
    if (!impl)
        return { };
    @autoreleasepool {
        return sampleLinearHDRImage(impl->preparedHDRImage);
    }
}
