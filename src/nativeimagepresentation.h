#ifndef NATIVEIMAGEPRESENTATION_H
#define NATIVEIMAGEPRESENTATION_H

#include "cocoametalrenderer.h"
#include "thumbnailpresentation.h"
#include "qvnamespace.h"
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>

class CocoaPanClock;
class QVGraphicsView;
class QTimer;

class NativeImagePresentation final : public QObject, public ThumbnailPresentation
{
public:
    explicit NativeImagePresentation(QVGraphicsView &view);

    bool usesNativeSDRMetalRenderer() const;
    QVCocoaFunctions::HDRRendererDiagnostics nativeMetalRendererDiagnostics() const;
    bool usesNativeHDRNavigationOverlay() const override;
    bool hasActiveTool() const;
    void setHDRPresentationActive(bool active);
    void setHDRNavigationOverlay(int index, const QRectF &viewportRect, qreal opacity,
                                 bool previous, bool hovered, bool pressed, bool enabled);
    void clearHDRNavigationOverlays();
    void setHDRBoundaryHintOverlay(const QRectF &viewportRect, const QImage &image);
    void setHDRBoundaryHintOpacity(qreal opacity);
    void clearHDRBoundaryHintOverlay();
    void synchronizeNativeImageGeometryForFullScreenTransition();
    void setNativeThumbnailContent(const QRect &rect, const QImage &background, const QRectF &clip,
                                   const QList<ThumbnailTile> &tiles) override;
    void setNativeThumbnailSelection(const QRectF &rect, const QColor &color,
                                     qreal opacity) override;
    void setNativeThumbnailOpacity(qreal opacity) override;
    void clearNativeThumbnailSurface() override;

private:
    friend class QVGraphicsView;
    friend class CocoaPanClock;
    friend class CocoaTrackpad;

    QPointer<CocoaPanClock> panClock;
    bool panFramePending = false;
    bool directGesture = false;
    QPointF pendingFingerDelta;
    quint64 panFrameRequests = 0;
    bool canPacePan() const;
    bool canPaceQtPan() const;
    PanMotion qtPan;
    bool qtPanActive = false;
    QPointF qtPanOffset, pendingQtDelta;
    void cancelQtPan(bool resetMotion = true);
    bool advanceQtPan(double target, bool newFrame = false);
    void submitPanFrame(PanFrame frame, double now, double target);

    QTimer *pinchRepaintTimer{ nullptr };
    QTimer *hdrPresentationTimer;
    QTimer *hdrFrameRequestTimer;
    QElapsedTimer hdrInteractionClock;
    QElapsedTimer hdrScrollInteractionClock;
    qreal hdrInteractionZoomMilliseconds{ 0.0 };
    int hdrInteractionStep{ -1 };
    bool hdrActivationCompleted{ false };
    bool hdrRendererActive{ false };
    bool hdrLayoutReady{ false };
    bool imageChangePending{ false };
    bool imageCommitRequested{ false };
    bool hdrPendingGeometryValid{ false };
    QSize hdrPendingViewportSize;
    QPolygonF hdrPendingImageCorners;
    void ensureHDRRenderer();
    void stageHDRGeometry(const QSize &viewportSize, const QPolygonF &imageCorners);
    void updateHDRRenderer(PanFrame pan = { });
    void requestHDRRendererUpdate();
    void submitInteractionGeometry(CocoaPanClock *clock = nullptr, QPointF move = { });
    void pauseProxyForPinch();
    void resumeProxyAfterPinch();
    void logHDRState(const char *phase) const;
    void applyHDRViewportBackground(Qv::Theme theme);
    void initialize();
    void prepareImageChange();
    void commitImageChange(bool geometryUnchanged = false);
    void finishImageChange(bool geometryUnchanged = false);
    void configureImage(bool retainPrevious);
    void updateSequenceFrame();
    void updateActivationForImage();
    bool nativeImageFullyVisible(const QVCocoaFunctions::HDRRendererDiagnostics &state) const;
    void updateQtProxyVisibility();

    QVGraphicsView &view;
    std::unique_ptr<QVCocoaFunctions::HDRRenderer> renderer;
    bool activeRequested = true;
};

#endif
