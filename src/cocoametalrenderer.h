#ifndef COCOAMETALRENDERER_H
#define COCOAMETALRENDERER_H

#include "imageresources.h"
#include "panmotion.h"
#include "thumbnailpresentation.h"
#include <QColor>
#include <QPolygonF>
#include <QTransform>
#include <QVector>

class QWidget;

namespace Qv {
enum class SmoothScalingMode;
}

namespace QVCocoaFunctions {
using ::ThumbnailTile;
using QvImage::HDRImage;
using QvImage::HDRImagePtr;
using QvImage::HDRMetadata;
using QvImage::SDRImage;
using QvImage::SDRImagePtr;

struct HDRTransitionSamples
{
    float firstHeadroom{ 1.0F };
    float firstBlend{ 0.0F };
    double elapsedMilliseconds{ 0.0 };
    double maximumBrightnessStep{ 0.0 };
    quint64 intermediateBrightness{ 0 };
    quint64 intermediateBlend{ 0 };
};

struct HDRRendererDiagnostics
{
    QString outputColorSpaceName;
    QRectF nativeViewportFrame;
    bool rendererAvailable{ false };
    bool imageActive{ false };
    bool sdrImageActive{ false };
    bool isRaw{ false };
    bool hasGainMap{ false };
    bool usesRGBA16Float{ false };
    bool usesExtendedLinearDisplayP3{ false };
    bool usesColorSync{ false };
    bool wantsExtendedDynamicRangeContent{ false };
    bool clearsEntireDrawableOpaque{ false };
    bool displayHeadroomOverridden{ false };
    bool displayCurrentHeadroomOverridden{ false };
    bool firstFrameSubmitted{ false };
    bool firstFramePresented{ false };
    bool hdrPreparationInFlight{ false };
    bool hdrPreparationFailed{ false };
    bool hdrPrepared{ false };
    bool usesCoreImageManagedIntermediates{ false };
    bool preparedGeometryActive{ false };
    bool bootstrappingEDR{ false };
    bool cachesIntermediates{ false };
    bool usesLayerContentsHeadroomTag{ false };
    bool usesCAMetalDisplayLink{ false };
    bool usesRecoveryDisplayLink{ false };
    bool displayLinkPaused{ true };
    bool panClockRunning{ false };
    bool panFramePending{ false };
    quint64 panFrameRequests{ 0 };
    double panArrival{ 0 };
    int panMomentumPhase{ 0 };
    bool panBatchEnded{ false };
    double panTarget{ 0 };
    double panPeriod{ 0 };
    double panSwitch{ 0 };
    double panWrite{ 0 };
    bool encodesMetalOffMainThread{ false };
    bool frameInFlight{ false };
    bool metalEncoding{ false };
    bool usesNativeNavigationOverlay{ false };
    bool nativeBoundaryHintVisible{ false };
    QRectF nativeBoundaryHintFrame;
    bool nativeThumbnailVisible{ false };
    quint64 thumbnailUploadCount{ 0 };
    bool firstVisibleFrameUsesFinalHeadroom{ false };
    bool usesDisplayLinkInteractionPacing{ false };
    bool usesPersistentHDRSurface{ false };
    bool persistentHDRSurfaceReady{ false };
    bool nativeSurfacePrepared{ false };
    bool usesMaterializedSDRTiles{ false };
    bool usesSDRFullSingleImage{ false };
    bool usesPersistentSDRTileSurface{ false };
    bool displayCanPresent240FPS{ false };
    bool presentationActiveRequested{ true };
    bool presentationAnimationInFlight{ false };
    bool holdingPreviousFrame{ false };
    float contentHeadroom{ 1.0F };
    float displayCurrentHeadroom{ 1.0F };
    float displayPotentialHeadroom{ 1.0F };
    float displayRenderingHeadroom{ 1.0F };
    float targetHeadroom{ 1.0F };
    float layerContentsHeadroom{ 0.0F };
    float requestedFrameRateMinimum{ 0.0F };
    float requestedFrameRateMaximum{ 0.0F };
    float requestedFrameRatePreferred{ 0.0F };
    int displayMaximumFramesPerSecond{ 0 };
    int backgroundRed{ 0 };
    int backgroundGreen{ 0 };
    int backgroundBlue{ 0 };
    quint64 backgroundUpdateCount{ 0 };
    float transitionProgress{ 0.0F };
    float presentedBrightnessProgress{ 0.0F };
    float presentedHeadroom{ 1.0F };
    float presentedHDRBlend{ 0.0F };
    HDRTransitionSamples presentedTransition;
    HDRTransitionSamples untimedTransition;
    int requestedDrawableWidth{ 0 };
    int requestedDrawableHeight{ 0 };
    int actualTextureWidth{ 0 };
    int actualTextureHeight{ 0 };
    bool drawableGeometryMatches{ false };
    QRectF firstPresentedImageBounds;
    QRectF submittedImageBounds;
    float layerOpacity{ 0.0F };
    quint64 geometryGeneration{ 0 };
    quint64 geometryResetCount{ 0 };
    quint64 renderRequestCount{ 0 };
    quint64 coalescedRenderRequestCount{ 0 };
    quint64 displayLinkCallbackCount{ 0 };
    quint64 displayLinkRebuildCount{ 0 };
    quint64 deferredDisplayLinkCallbackCount{ 0 };
    quint64 requestedRenderGeneration{ 0 };
    quint64 submittedRenderGeneration{ 0 };
    // Geometry acknowledgement includes compositor commits and drawable
    // callbacks without a display time. Only confirmed drawables count as frames.
    quint64 presentedRenderGeneration{ 0 };
    quint64 submittedFrameCount{ 0 };
    quint64 zeroPresentedTimeCount{ 0 };
    double lastSubmittedTimestamp{ 0 };
    double lastScheduledTimestamp{ 0 };
    double lastCallbackTimestamp{ 0 };
    double lastReportedPresentedTime{ 0 };
    quint64 presentedFrameCount{ 0 };
    quint64 missedTargetDeadlineCount{ 0 };
    quint64 navigationOverlayUpdateCount{ 0 };
    quint64 boundaryHintUpdateCount{ 0 };
    quint64 displayLinkInteractiveSubmissionCount{ 0 };
    quint64 compositorGeometryUpdateCount{ 0 };
    quint64 compositorInteractiveSubmissionCount{ 0 };
    quint64 presentationTransitionCount{ 0 };
    quint64 persistentHDRSurfaceBytes{ 0 };
    quint64 sdrAuthoritativePresentedFrameCount{ 0 };
    quint64 sdrMaterializedBytes{ 0 };
    int sdrTileCount{ 0 };
    int sdrSurfaceTileCount{ 0 };
    QSize sdrOverviewSize;
    bool usesSDROverview{ false };
    int sdrActiveTileCount{ 0 };
    int sdrVisibleTileCount{ 0 };
    int framesInFlight{ 0 };
    int nativeWindowNumber{ 0 };
    int nativeWindowGlobalX{ 0 };
    int nativeWindowGlobalY{ 0 };
    int nativeNavigationVisibleCount{ 0 };
    quint64 renderCount{ 0 };
    double lastRenderMilliseconds{ 0.0 };
    double lastGPUExecutionMilliseconds{ 0.0 };
    double persistentHDRSurfacePreparationMilliseconds{ 0.0 };
    double lastPresentedIntervalMilliseconds{ 0.0 };
    double lastRequestToPresentationMilliseconds{ 0.0 };
    double maximumInteractiveRenderMilliseconds{ 0.0 };
    double maximumInteractiveGPUExecutionMilliseconds{ 0.0 };
};

struct DisplayFrameRatePolicy
{
    qreal minimum{ 0.0 };
    qreal maximum{ 0.0 };
    qreal preferred{ 0.0 };
    bool displayCanPresent240FPS{ false };
};

class ComparisonDividerGuide
{
public:
    ComparisonDividerGuide();
    ~ComparisonDividerGuide();

    void show(QWidget *relativeTo, const QRectF &rect, const QColor &color);
    void hide();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

class HDRRenderer
{
public:
    explicit HDRRenderer(QWidget *viewport);
    ~HDRRenderer();

    HDRRenderer(const HDRRenderer &) = delete;
    HDRRenderer &operator=(const HDRRenderer &) = delete;

    bool isAvailable() const;
    bool canPacePan() const;
    bool setImage(const HDRImagePtr &image, bool retainPrevious = true);
    bool setSequenceFrame(const HDRImagePtr &image);
    bool setSDRImage(const SDRImagePtr &image, bool retainPrevious = true);
    void setPresentationActive(bool active);
    void setBackgroundColor(const QColor &color);
    void setCheckerboardBackground(bool enabled);
    void setSmoothScalingMode(Qv::SmoothScalingMode mode);
    void invalidateGeometry();
    void refreshViewportFrame();
    void clear();
    void render(const QSize &viewportSize, const QPolygonF &imageCorners, qreal transitionProgress,
                bool interactive = false, PanFrame pan = { });
    void setNavigationOverlay(int index, const QRectF &viewportRect, qreal opacity, bool previous,
                              bool hovered, bool pressed, bool enabled);
    void clearNavigationOverlays();
    void setBoundaryHintOverlay(const QRectF &viewportRect, const QImage &image);
    void setBoundaryHintOpacity(qreal opacity);
    void clearBoundaryHintOverlay();
    void setThumbnailContent(const QRectF &rect, const QImage &background, const QRectF &clip,
                             const QList<ThumbnailTile> &tiles);
    void setThumbnailSelection(const QRectF &rect, const QColor &color, qreal opacity);
    void setThumbnailOpacity(qreal opacity);
    void clearThumbnailSurface();
    HDRRendererDiagnostics diagnostics() const;
    QVector<float> probePreparedHDRPixels() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

// Request at least 240 Hz on capable displays and the display maximum otherwise.
DisplayFrameRatePolicy displayFrameRatePolicy(qreal displayMaximumFramesPerSecond);
} // namespace QVCocoaFunctions

namespace CocoaMetalRenderer = QVCocoaFunctions;

#endif
