#include "qvgraphicsview.h"
#include "nativeimagepresentation.h"
#include "viewportpolicy.h"
#include "qvgraphicsimageitem.h"
#include "qvcomparison.h"
#include "qvapplication.h"
#include "qvinfodialog.h"
#include "qvmovie.h"
#include "qvcocoafunctions.h"
#include "cocoatrackpad.h"
#include <QWheelEvent>
#include <QGraphicsScene>
#include <QSettings>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopedValueRollback>
#include <QtMath>
#include <QGestureEvent>
#include <QScrollBar>
#include <QPainter>
#include <QCursor>
#include <QEventLoop>
#include <QCoreApplication>
#include <QDateTime>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace {
constexpr int constraintDelay = 500;

bool tracePan()
{
    static const bool enabled = qEnvironmentVariableIsSet("FOVELLE_PAN_TRACE");
    return enabled;
}

// Restarting a running QTimer unregisters it on every input. Keep one
// wakeup and recheck the quiet period against the most recent request.
void scheduleAfterInput(QTimer *timer, QElapsedTimer &lastInput)
{
    lastInput.start();
    if (!timer->isActive())
        timer->start();
}

bool inputHasSettled(QTimer *timer, const QElapsedTimer &lastInput, int delay)
{
    const auto remaining = delay - lastInput.elapsed();
    if (remaining > 0) {
        timer->start(int(remaining));
        return false;
    }
    timer->setInterval(delay);
    return true;
}

LogicalPixelFitter viewportFitter(qreal dpr, MainWindow::ViewportPosition position)
{
    return LogicalPixelFitter(dpr, QPoint(0, position.widgetY + position.obscuredHeight));
}

ImageCoreSettings imageCoreSettings(const SettingsManager &settings)
{
    ImageCoreSettings snapshot;
    snapshot.discoverFormatsOnScan = true;
    snapshot.colorSpaceConversion =
            settings.getEnum<Qv::ColorSpaceConversion>("colorspaceconversion");
    snapshot.allowMimeContentDetection = settings.getBoolean("allowmimecontentdetection");
    snapshot.skipHiddenFiles = settings.getBoolean("skiphidden");
    return snapshot;
}
} // namespace

QVGraphicsView::~QVGraphicsView() = default;

NativeImagePresentation &QVGraphicsView::nativePresentation()
{
    return *presentation;
}

const NativeImagePresentation &QVGraphicsView::nativePresentation() const
{
    return *presentation;
}

QVGraphicsView::QVGraphicsView(QWidget *parent)
    : QGraphicsView(parent),
      presentation(std::make_unique<NativeImagePresentation>(*this)),
      imageCore(imageCoreSettings(qvApp->getSettingsManager()), this, [this] {
          const auto *handle = window()->windowHandle();
          const auto profile =
                  handle ? QVCocoaFunctions::getIccProfileForWindow(handle) : QByteArray();
          return profile.isEmpty() ? QColorSpace() : QColorSpace::fromIccProfile(profile);
      })
{
    // GraphicsView setup
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    horizontalScrollBar()->setFocusPolicy(Qt::StrongFocus);
    verticalScrollBar()->setFocusPolicy(Qt::StrongFocus);
    setFrameShape(QFrame::NoFrame);
    setAlignment(Qt::AlignLeft | Qt::AlignTop);
    setTransformationAnchor(QGraphicsView::NoAnchor);
    viewport()->setAutoFillBackground(false);
    viewport()->setMouseTracking(true);

    // Keep the post-layout titlebar-safe-area adjustment observable.  A
    // member single-shot timer preserves the former zero-delay coalescing
    // behavior while allowing the zoom trajectory probe to include this
    // geometry writer in its terminal-state contract.
    verticalScrollBarGeometryTimer = new QTimer(this);
    verticalScrollBarGeometryTimer->setObjectName(QStringLiteral("verticalScrollBarGeometryTimer"));
    verticalScrollBarGeometryTimer->setSingleShot(true);
    verticalScrollBarGeometryTimer->setInterval(0);
    connect(verticalScrollBarGeometryTimer, &QTimer::timeout, this, [this]() {
        verticalScrollBarGeometryUpdatePending = false;
        refreshVerticalScrollBarGeometry();
        if (postLayoutZoomAnchorNeedsRestore) {
            restorePostLayoutZoomAnchor();
            postLayoutZoomAnchorNeedsRestore = false;
        }
        postLayoutZoomAnchorScene.reset();
        postLayoutZoomAnchorViewport.reset();
    });

    const auto scheduleScrollBarGeometryUpdate = [this](int, int) {
        // The zoom commit refreshes geometry and schedules any remaining anchor itself.
        if (!zoomCommitInProgress)
            scheduleVerticalScrollBarGeometry();
        // A range change can be the second half of an AsNeeded topology
        // transition and may arrive after commitZoomImmediately() returned.
        // Reconcile the same semantic scene point before the next paint.
        if (postLayoutZoomAnchorScene.has_value()) {
            postLayoutZoomAnchorNeedsRestore = true;
            restorePostLayoutZoomAnchor();
        }
    };
    connect(horizontalScrollBar(), &QScrollBar::rangeChanged, this,
            scheduleScrollBarGeometryUpdate);
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, scheduleScrollBarGeometryUpdate);
    connect(horizontalScrollBar(), &QScrollBar::sliderPressed, this,
            [this]() { cancelPostLayoutZoomAnchor(); });
    connect(verticalScrollBar(), &QScrollBar::sliderPressed, this,
            [this]() { cancelPostLayoutZoomAnchor(); });
    connect(horizontalScrollBar(), &QScrollBar::sliderMoved, this,
            [this](int) { cancelPostLayoutZoomAnchor(); });
    connect(verticalScrollBar(), &QScrollBar::sliderMoved, this,
            [this](int) { cancelPostLayoutZoomAnchor(); });
    connect(horizontalScrollBar(), &QScrollBar::actionTriggered, this,
            [this](int) { cancelPostLayoutZoomAnchor(); });
    connect(verticalScrollBar(), &QScrollBar::actionTriggered, this,
            [this](int) { cancelPostLayoutZoomAnchor(); });
    QWidget *barGeometryWidget = verticalScrollBar()->parentWidget();
    if (!barGeometryWidget || barGeometryWidget == this || barGeometryWidget == viewport())
        barGeometryWidget = verticalScrollBar();
    barGeometryWidget->installEventFilter(this);
    horizontalScrollBar()->installEventFilter(this);
    verticalScrollBar()->installEventFilter(this);
    QWidget *horizontalBarGeometryWidget = horizontalScrollBar()->parentWidget();
    if (!horizontalBarGeometryWidget || horizontalBarGeometryWidget == this
        || horizontalBarGeometryWidget == viewport())
        horizontalBarGeometryWidget = horizontalScrollBar();
    horizontalBarGeometryWidget->installEventFilter(this);

    // Scene setup
    auto *scene = new QGraphicsScene(this);
    // This view owns one image item.  Avoid maintaining/querying the BSP
    // index on every scroll; the linear walk is constant-time for this scene
    // and leaves the backing-store scroll path with less bookkeeping.
    scene->setItemIndexMethod(QGraphicsScene::NoIndex);
    setScene(scene);

    scrollHelper = new ScrollHelper(this, [this](ScrollHelper::Parameters &p) {
        // Use one titlebar measurement for both rectangles. A layout change
        // between inputs must still be picked up on the next move.
        const auto position = getMainWindow()->getViewportPosition(comparison ? this : nullptr);
        p.contentRect = getContentRectForZoomLevel(zoomLevel,
                                                   viewportFitter(devicePixelRatioF(), position));
        p.usableViewportRect = viewport()->rect();
        p.usableViewportRect.setTop(position.obscuredHeight);
        p.shouldConstrain = comparison || constrainImagePosition;
        p.shouldCenter = comparison || constrainToCenterWhenSmaller;
        p.useScrollbarLimits = comparison != nullptr;
    });

    connect(&imageCore, &QVImageCore::animatedFrameChanged, this,
            &QVGraphicsView::animatedFrameChanged);
    connect(&imageCore, &QVImageCore::histogramChanged, this, &QVGraphicsView::histogramChanged);
    connect(&imageCore, &QVImageCore::viewportMoving, this, &QVGraphicsView::histogramMotion);
    connect(&imageCore, &QVImageCore::fileChanging, this, &QVGraphicsView::beforeLoad);
    connect(&imageCore, &QVImageCore::fileChanged, this, &QVGraphicsView::postLoad);
    connect(&imageCore, &QVImageCore::folderInfoChanged, this, &QVGraphicsView::folderInfoChanged);
    connect(&imageCore, &QVImageCore::sortParametersChanged, this,
            [this] { emit sortParametersChanged(); });

    expensiveScaleTimer = new QTimer(this);
    expensiveScaleTimer->setObjectName(QStringLiteral("expensiveScaleTimer"));
    expensiveScaleTimer->setSingleShot(true);
    expensiveScaleTimer->setInterval(50);
    connect(expensiveScaleTimer, &QTimer::timeout, this, [this] { applyExpensiveScaling(); });

    vectorRefineTimer = new QTimer(this);
    vectorRefineTimer->setObjectName(QStringLiteral("vectorRefineTimer"));
    vectorRefineTimer->setSingleShot(true);
    vectorRefineTimer->setInterval(50);
    const int refineDelay = vectorRefineTimer->interval();
    connect(vectorRefineTimer, &QTimer::timeout, this, [this, refineDelay]() {
        if (!inputHasSettled(vectorRefineTimer, lastVectorInteraction, refineDelay))
            return;
        // A quiet interval can happen while the user still holds the mouse
        // (for example when vector rendering or event delivery stalls). Keep
        // full viewport repainting until the pan gesture is actually released.
        if (!isVectorMousePanActive)
            setVectorInteractionPresentation(false);
    });

    constrainBoundsTimer = new QTimer(this);
    constrainBoundsTimer->setObjectName(QStringLiteral("constrainBoundsTimer"));
    constrainBoundsTimer->setSingleShot(true);
    connect(constrainBoundsTimer, &QTimer::timeout, this, [this] {
        if (!inputHasSettled(constrainBoundsTimer, lastConstraintRequest,
                             disableDelayedConstraint ? 0 : constraintDelay))
            return;
        QScopedValueRollback<bool> internalUpdateGuard(fullScreenPanInternalUpdate, true);
        scrollHelper->constrain();
        restoreFullScreenPanPreservation();
    });

    hideCursorTimer = new QTimer(this);
    hideCursorTimer->setSingleShot(true);
    hideCursorTimer->setInterval(1000);
    connect(hideCursorTimer, &QTimer::timeout, this, [this] { setCursorVisible(false); });

    loadedPixmapItem = new QVGraphicsImageItem();
    scene->addItem(loadedPixmapItem);

    presentation->initialize();
    connect(scrollHelper, &ScrollHelper::fractionalOffsetChanged, this,
            &QVGraphicsView::updatePanOffset);
    const auto viewportScrollChanged = [this]() {
        // Keep fullscreen preservation tied to user-visible viewport changes,
        // but do not infer user input from valueChanged alone: QAbstractScrollArea
        // emits the same signal while it lays out AsNeeded scrollbars after a
        // zoom. Those internal changes must not cancel the pending zoom anchor.
        const bool isExternalViewportChange = !fullScreenPanInternalUpdate && !isUpdatingSceneRect;
        // During a fullscreen transition, a scrollbar change outside an
        // explicitly guarded geometry update is the newest user-visible pan
        // state. Capture it before a later resize or scene-rect rebuild can
        // replay the anchor from the transition's request boundary. This also
        // covers direct QScrollBar::setValue() calls used by the regression
        // test; QAbstractSlider emits valueChanged for every changed value.
        if (fullScreenPanPreservationActive && isExternalViewportChange)
            captureFullScreenPanState();
        if (!zoomCommitInProgress && !fullScreenPanInternalUpdate && !isUpdatingSceneRect
            && !isRestoringPostLayoutZoomAnchor && postLayoutZoomAnchorNeedsRestore) {
            restorePostLayoutZoomAnchor();
            postLayoutZoomAnchorNeedsRestore = false;
        }
        // Scrollbar values also change while opening/fitting a file. Treat
        // only changes after the native surface is fully active as an input
        // burst; otherwise cold open needlessly keeps the display link and
        // drawable pool busy for another 160 ms.
        if (presentation->hdrActivationCompleted)
            presentation->hdrScrollInteractionClock.restart();
        presentation->requestHDRRendererUpdate();
    };
    // Slider user actions are emitted before Qt propagates sliderPosition to value.
    for (auto *bar : { horizontalScrollBar(), verticalScrollBar() }) {
        connect(bar, &QScrollBar::actionTriggered, this, [this, bar](int) {
            if (!comparison)
                return;
            const int amount = bar->sliderPosition() - bar->value();
            panFromInput(bar == horizontalScrollBar() ? QPointF(amount, 0) : QPointF(0, amount));
        });
    }
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, viewportScrollChanged);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, viewportScrollChanged);
    const auto syncActivation = [this](Qt::ApplicationState state) {
        const bool active = state == Qt::ApplicationActive
                && (window()->isActiveWindow() || presentation->hasActiveTool());
        presentation->setHDRPresentationActive(active);
    };
    connect(qvApp, &QGuiApplication::applicationStateChanged, this, syncActivation);
    // Moving directly from a tool to another document does not deactivate
    // its owner a second time. Recheck after Qt has settled the focus change.
    connect(
            qvApp, &QGuiApplication::focusWindowChanged, this,
            [syncActivation] { syncActivation(QGuiApplication::applicationState()); },
            Qt::QueuedConnection);

    // Connect to settings signal
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, &imageCore,
            [this] { imageCore.applySettings(imageCoreSettings(qvApp->getSettingsManager())); });
    connect(qvApp, &QVApplication::folderListingsInvalidated, &imageCore,
            &QVImageCore::markFolderInfoDirty);
    connect(qvApp, &QVApplication::applicationBecameInactive, &imageCore,
            &QVImageCore::recheckUnwatchedListing);
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
            [this] { settingsUpdated(false); });
    settingsUpdated(true);
}

// Events

void QVGraphicsView::scrollContentsBy(const int dx, const int dy)
{
    if (!movingForPan && presentation)
        presentation->cancelQtPan();
    // QGraphicsView implements MinimalViewportUpdate by scrolling the
    // platform backing store and repainting only the newly exposed stripe.
    // That reuse is unsafe for an asynchronously refined transparent vector
    // tile on macOS: the old frame can remain visible until the worker result
    // arrives. Switch before the base implementation performs the scroll so
    // the first drag frame is a complete repaint.
    if ((dx != 0 || dy != 0) && getCurrentFileDetails().isVectorLoaded)
        setVectorInteractionPresentation(true);
    QGraphicsView::scrollContentsBy(dx, dy);
}

void QVGraphicsView::resizeEvent(QResizeEvent *event)
{
    presentation->cancelQtPan();
    zoomRemainder.reset();
    presentation->resumeProxyAfterPinch();
    const auto footprint =
            ImageDecoding::estimate(event->size() * viewport()->devicePixelRatioF(), 12, 256);
    if (!backingStoreResources)
        backingStoreResources = QvImage::reserveResources(footprint.bytes, true);
    else
        backingStoreResources->resize(footprint.bytes);
    if (const auto mainWindow = getMainWindow())
        if (mainWindow->getIsClosing())
            return;

    const auto schedulePresentation =
            qScopeGuard([this] { presentation->requestHDRRendererUpdate(); });
    if (getCurrentFileDetails().isPixmapLoaded) {
        const bool shouldRestoreCalculatedZoom = !calculatedZoomMode.has_value()
                && lastCalculatedZoomMode.has_value() && lastCalculatedZoomLevel.has_value()
                && ZoomPolicy::zoomLevelsEquivalent(zoomLevel, lastCalculatedZoomLevel.value());

        // A resize normally keeps the scene focal point fixed by moving the
        // scroll position by half of the viewport delta.  That is correct for
        // an interior position, but it is wrong once the user has panned an
        // image to an edge: shrinking the viewport then pulls the selected
        // edge back into the middle of the image.  Remember the old scroll
        // endpoints so a full-screen round trip can preserve a deliberately
        // selected corner as well as an ordinary resize preserves its focus.
        const bool preserveManualPanEdges =
                !calculatedZoomMode.has_value() && !shouldRestoreCalculatedZoom;
        const QScrollBar *horizontalBar = horizontalScrollBar();
        const QScrollBar *verticalBar = verticalScrollBar();
        const ScrollEdge horizontalPanEdge = fullScreenHorizontalPanEdge != ScrollEdge::None
                ? fullScreenHorizontalPanEdge
                : preserveManualPanEdges ? getScrollEdge(horizontalBar)
                                         : ScrollEdge::None;
        const ScrollEdge verticalPanEdge = fullScreenVerticalPanEdge != ScrollEdge::None
                ? fullScreenVerticalPanEdge
                : preserveManualPanEdges ? getScrollEdge(verticalBar)
                                         : ScrollEdge::None;
        const bool wasAtHorizontalMinimum =
                preserveManualPanEdges && horizontalPanEdge == ScrollEdge::Minimum;
        const bool wasAtHorizontalMaximum =
                preserveManualPanEdges && horizontalPanEdge == ScrollEdge::Maximum;
        const bool wasAtVerticalMinimum =
                preserveManualPanEdges && verticalPanEdge == ScrollEdge::Minimum;
        const bool wasAtVerticalMaximum =
                preserveManualPanEdges && verticalPanEdge == ScrollEdge::Maximum;

        {
            QScopedValueRollback<bool> internalUpdateGuard(fullScreenPanInternalUpdate, true);
            QGraphicsView::resizeEvent(event);
        }

        // setSceneRect() and the explicit zoom commit can synchronously resize
        // the viewport when an AsNeeded scrollbar changes state.  Neither
        // path may start a second fit/constrain pass: the zoom transaction has
        // already planned the final origin, and a nested resize is only a
        // layout implementation detail.
        if (isUpdatingSceneRect || zoomCommitInProgress) {
            refreshVerticalScrollBarGeometry();
            return;
        }

        if (shouldRestoreCalculatedZoom) {
            calculatedZoomMode = lastCalculatedZoomMode;
            emit calculatedZoomModeChanged();
        }

        const QSize sizeDelta = event->size() - event->oldSize();
        const QPointF resizeDelta(
                (wasAtHorizontalMinimum || wasAtHorizontalMaximum) ? 0.0 : -sizeDelta.width() / 2.0,
                (wasAtVerticalMinimum || wasAtVerticalMaximum) ? 0.0 : -sizeDelta.height() / 2.0);
        {
            QScopedValueRollback<bool> internalUpdateGuard(fullScreenPanInternalUpdate, true);
            scrollHelper->move(resizeDelta, ScrollHelper::Motion::Layout);
        }
        fitOrConstrainImage();

        // fitOrConstrainImage() may rebuild the explicit scene rect while the
        // titlebar inset changes during a native full-screen transition. Set
        // the endpoint after that rebuild so the new range, rather than the
        // old range, is used for the preserved image edge.
        if (preserveManualPanEdges) {
            QScopedValueRollback<bool> internalUpdateGuard(fullScreenPanInternalUpdate, true);
            if (wasAtHorizontalMinimum)
                horizontalScrollBar()->setValue(horizontalScrollBar()->minimum());
            else if (wasAtHorizontalMaximum)
                horizontalScrollBar()->setValue(horizontalScrollBar()->maximum());

            if (wasAtVerticalMinimum)
                verticalScrollBar()->setValue(verticalScrollBar()->minimum());
            else if (wasAtVerticalMaximum)
                verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        }
        logViewportState("resize");
        refreshVerticalScrollBarGeometry();
        // AppKit can present this resize before the coalesced frame timer runs.
        // Publish the final fit/pan geometry alongside the new native viewport.
        if (fullScreenPanPreservationActive)
            presentation->synchronizeNativeImageGeometryForFullScreenTransition();
    } else {
        QGraphicsView::resizeEvent(event);
        refreshVerticalScrollBarGeometry();
    }
}

void QVGraphicsView::paintEvent(QPaintEvent *event)
{
    static const bool sdrPerformanceLoggingEnabled =
            qEnvironmentVariableIsSet("FOVELLE_SDR_PERF_LOG");
    const bool logSDRPerformance = sdrPerformanceLoggingEnabled && !presentation->hdrRendererActive;
    QElapsedTimer paintTimer;
    if (logSDRPerformance)
        paintTimer.start();

    // This is the most reliable place to detect DPI changes. QWindow::screenChanged()
    // doesn't detect when the DPI is changed on the current monitor, for example.
    handleDpiAdjustmentChange();

    // Keep scene queries, comparison anchors and input at the logical
    // endpoint. Only the paint sees the pending part of the displacement.
    const auto offset = presentation->qtPanOffset;
    const auto origin = loadedPixmapItem->pos();
    if (!offset.isNull()) {
        const auto inverse = transform().inverted();
        loadedPixmapItem->setPos(origin + (inverse.map(offset) - inverse.map(QPointF())));
    }
#ifdef FOVELLE_PAN_TESTING
    if (auto *probe = CocoaPanObserver::active)
        probe->paint(this, imageViewportRect());
#endif
    QGraphicsView::paintEvent(event);
    if (!offset.isNull())
        loadedPixmapItem->setPos(origin);
    if (tracePan() && !presentation->hdrActivationCompleted)
        qInfo() << qSetRealNumberPrecision(16) << "FOVELLE_QT_PAINT" << this << imageViewportRect();
    const double paintMilliseconds =
            logSDRPerformance ? paintTimer.nsecsElapsed() / 1000000.0 : 0.0;

    if (qEnvironmentVariableIsSet("FOVELLE_VECTOR_PAINT_LOG")
        && getCurrentFileDetails().isVectorLoaded) {
        qint64 dirtyArea = 0;
        for (const QRect &rect : event->region())
            dirtyArea += static_cast<qint64>(rect.width()) * rect.height();
        const qint64 viewportArea = static_cast<qint64>(viewport()->width()) * viewport()->height();
        const QString updateMode = viewportUpdateMode() == QGraphicsView::FullViewportUpdate
                ? QStringLiteral("full")
                : viewportUpdateMode() == QGraphicsView::MinimalViewportUpdate
                ? QStringLiteral("minimal")
                : QStringLiteral("other");
        qInfo().noquote() << "FOVELLE_VECTOR_PAINT"
                          << "update_mode=" << updateMode << "dirty_area=" << dirtyArea
                          << "viewport_area=" << viewportArea
                          << "mouse_pan_active=" << isVectorMousePanActive << "dirty_ratio="
                          << (viewportArea > 0 ? static_cast<qreal>(dirtyArea) / viewportArea
                                               : 0.0);
    }

    if (logSDRPerformance) {
        qint64 dirtyArea = 0;
        for (const QRect &rect : event->region())
            dirtyArea += static_cast<qint64>(rect.width()) * rect.height();
        const qint64 viewportArea = static_cast<qint64>(viewport()->width()) * viewport()->height();
        qInfo().noquote() << "FOVELLE_SDR_PAINT"
                          << "duration_ms=" << paintMilliseconds
                          << "dirty_rects=" << event->region().rectCount()
                          << "dirty_area=" << dirtyArea << "viewport_area=" << viewportArea
                          << "dirty_ratio="
                          << (viewportArea > 0 ? static_cast<qreal>(dirtyArea) / viewportArea : 0.0)
                          << "dpr=" << devicePixelRatioF() << "viewport_opaque="
                          << viewport()->testAttribute(Qt::WA_OpaquePaintEvent)
                          << "zoom=" << zoomLevel
                          << "expensive_scale_zoom=" << appliedExpensiveScaleZoomLevel
                          << "pixmap_size=" << loadedPixmapItem->pixmap().size();
    }
    // setTransform can invalidate the parked Qt viewport even in
    // NoViewportUpdate mode. Do not resubmit geometry we just published.
    if (!presentation->hdrActivationCompleted || !presentation->hdrPendingGeometryValid
        || presentation->hdrPendingViewportSize != viewport()->size()
        || presentation->hdrPendingImageCorners != getHDRViewportCorners())
        presentation->requestHDRRendererUpdate();
}

void QVGraphicsView::drawBackground(QPainter *painter, const QRectF &rect)
{
    if (!painter || !viewport()->testAttribute(Qt::WA_OpaquePaintEvent))
        return;

    // The vector item paints its own background under transparent content.
    // Keep the viewport background only outside the page. Round inward so
    // that partially covered edge pixels still have a background.
    QRect coveredViewport;
    const QTransform sceneToViewport = painter->worldTransform();
    if (loadedPixmapItem && loadedPixmapItem->hasVectorImage() && loadedPixmapItem->isVisible()
        && loadedPixmapItem->effectiveOpacity() == 1.0
        && sceneToViewport.type() <= QTransform::TxScale) {
        const QRectF page = loadedPixmapItem->sceneBoundingRect();
        if (page.contains(rect))
            return;
        const QRectF covered = sceneToViewport.mapRect(page).intersected(viewport()->rect());
        if (!covered.isEmpty()) {
            const int left = qCeil(covered.left());
            const int top = qCeil(covered.top());
            coveredViewport = QRect(left, top, qFloor(covered.right()) - left,
                                    qFloor(covered.bottom()) - top);
        }
    }

    painter->save();
    painter->resetTransform();
    if (!coveredViewport.isEmpty()) {
        painter->setClipRegion(QRegion(viewport()->rect()).subtracted(coveredViewport),
                               Qt::IntersectClip);
    }
    const bool showCheckerboard = checkerboardBackground && getCurrentFileDetails().isPixmapLoaded;
    painter->fillRect(viewport()->rect(),
                      showCheckerboard ? checkerboardBackgroundBrush : viewportBackgroundBrush);
    painter->restore();
}

void QVGraphicsView::updateViewportOpacityContract()
{
    const auto &details = getCurrentFileDetails();
    // Do not opt SDR raster images into QWidget's accelerated backing-store
    // scroll on macOS. QCALayerBackingStore has to synchronize the unpainted
    // part of each IOSurface before presenting it, so repainting only the
    // newly exposed strip creates a hidden near-full-surface copy and can
    // exhaust the normal triple-buffer chain during a 120 Hz drag. Leaving
    // the raster viewport non-opaque makes Qt repaint the complete viewport,
    // which is the stable presentation path used by qView. Vector documents
    // retain an opaque background for idle/minimal paints; the interaction
    // presentation helper temporarily disables scroll reuse during gestures.
    // For movies drawBackground owns the complete background, including
    // transparent frame pixels. Avoid repainting the window underneath it
    // on every animation or translucent thumbnail update.
    const bool paintsOpaqueViewportBackground = details.isPixmapLoaded && !details.isNativeHDRLoaded
            && !details.isNativeSDRLoaded && (details.isVectorLoaded || details.isMovieLoaded);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent, paintsOpaqueViewportBackground);
    if (details.isVectorLoaded)
        setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
}

void QVGraphicsView::setVectorInteractionPresentation(const bool active)
{
    // EndNativeGesture is shared by all backends. Only a vector document
    // owns this mode switch. Native surfaces must keep NoViewportUpdate.
    if (!loadedPixmapItem || !getCurrentFileDetails().isVectorLoaded)
        return;

    if (active) {
        // FullViewportUpdate disables QGraphicsView's backing-store scroll
        // optimization. It is scoped to the vector interaction burst; the
        // idle path below restores MinimalViewportUpdate for bounded tile
        // refinement and ordinary static painting.
        if (!presentation->qtPanActive
            && viewportUpdateMode() != QGraphicsView::FullViewportUpdate) {
            setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
            if (qEnvironmentVariableIsSet("FOVELLE_VECTOR_PRESENTATION_LOG"))
                qInfo().noquote() << "FOVELLE_VECTOR_PRESENTATION active=true update_mode=full";
        }
        // Reloading the item's backing can reset refinement during the same
        // full-viewport update burst.
        loadedPixmapItem->setVectorInteractionActive(true);
        scheduleAfterInput(vectorRefineTimer, lastVectorInteraction);
        return;
    }

    loadedPixmapItem->setVectorInteractionActive(false);
    if (!presentation->qtPanActive)
        setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
    // The worker will invalidate the replacement tile when its pixels are ready.
    if (qEnvironmentVariableIsSet("FOVELLE_VECTOR_PRESENTATION_LOG"))
        qInfo().noquote() << "FOVELLE_VECTOR_PRESENTATION active=false update_mode=minimal";
}

namespace {
bool isLocalImagePath(const QUrl &url)
{
    return url.isLocalFile() && !url.toLocalFile().isEmpty();
}

bool canLoadDrop(const QMimeData *mime, const QVGraphicsView *view, QVComparison *comparison)
{
    const auto urls = mime->urls();
    if (comparison)
        return comparison->candidateView() == view && urls.size() == 1
                && isLocalImagePath(urls.first());
    return mime->hasImage() || std::any_of(urls.cbegin(), urls.cend(), isLocalImagePath);
}

void prepareImageDrop(QDropEvent *event, const QVGraphicsView *view, QVComparison *comparison)
{
    // A viewer never takes ownership of the original. Returning MoveAction
    // would authorize a cooperating drag source to remove it.
    event->ignore();
    const auto actions = event->possibleActions();
    if (!(actions & (Qt::CopyAction | Qt::LinkAction))
        || !canLoadDrop(event->mimeData(), view, comparison))
        return;
    event->setDropAction(actions.testFlag(Qt::CopyAction) ? Qt::CopyAction : Qt::LinkAction);
    event->accept();
}
} // namespace

void QVGraphicsView::dropEvent(QDropEvent *event)
{
    prepareImageDrop(event, this, comparison);
    if (!event->isAccepted())
        return;
    if (comparison)
        comparison->selectFile(event->mimeData()->urls().first().toLocalFile());
    else if (!loadMimeData(event->mimeData()))
        event->ignore();
}

void QVGraphicsView::dragEnterEvent(QDragEnterEvent *event)
{
    prepareImageDrop(event, this, comparison);
}

void QVGraphicsView::dragMoveEvent(QDragMoveEvent *event)
{
    prepareImageDrop(event, this, comparison);
}

void QVGraphicsView::dragLeaveEvent(QDragLeaveEvent *event)
{
    QGraphicsView::dragLeaveEvent(event);
    event->accept();
}

void QVGraphicsView::mousePressEvent(QMouseEvent *event)
{
    if (comparison) {
        comparison->activate(this);
        setFocus(Qt::MouseFocusReason);
    }
    const auto initializeDrag = [this, event](const Qv::ViewportDragAction action,
                                              const bool delayStart = false) {
        pressedMouseButton = event->button();
        mousePressModifiers = event->modifiers();
        isDelayingDrag = delayStart;
        isSystemWindowDragActive = false;
        isLastMousePosDubious = event->type() == QEvent::MouseButtonDblClick
                && QVApplication::isMouseEventSynthesized(event);
        lastMousePos = event->pos();
        lastMouseViewportPosition = event->pos();
        setCursorVisible(true);
        if (!isDelayingDrag)
            startDragAction(action);
    };

    // If a drag is in progress, ignore other button presses if the original button is still
    // pressed, otherwise we missed the button release and can end the original drag
    if (pressedMouseButton != Qt::NoButton) {
        if (event->button() != pressedMouseButton && event->buttons().testFlag(pressedMouseButton))
            return;

        resetDragState();
    }

    if (event->button() == Qt::LeftButton) {
        const bool isAltAction = event->modifiers().testFlag(Qt::ControlModifier);
        const Qv::ViewportDragAction action = isAltAction ? altDragAction : dragAction;
        const bool justGotFocus = lastFocusIn.isValid() && lastFocusIn.elapsed() < 100;
        const bool isNavRegionPress = !isAltAction && enableNavigationRegions && !justGotFocus
                && getNavigationRegion(event->pos()).has_value();
        if (action != Qv::ViewportDragAction::None || isNavRegionPress) {
            initializeDrag(action,
                           isNavRegionPress
                                   || (comparison && action == Qv::ViewportDragAction::Pan));
        }
        return;
    } else if (event->button() == Qt::MouseButton::MiddleButton) {
        const bool isAltAction = event->modifiers().testFlag(Qt::ControlModifier);
        if (middleButtonMode == Qv::ClickOrDrag::Click) {
            const Qv::ViewportClickAction action =
                    isAltAction ? altMiddleClickAction : middleClickAction;
            executeClickAction(action, event->position().toPoint());
        } else if (middleButtonMode == Qv::ClickOrDrag::Drag) {
            const Qv::ViewportDragAction action =
                    isAltAction ? altMiddleDragAction : middleDragAction;
            if (action != Qv::ViewportDragAction::None) {
                initializeDrag(action, comparison && action == Qv::ViewportDragAction::Pan);
            }
        }
        return;
    } else if (event->button() == Qt::MouseButton::BackButton) {
        goToFile(Qv::GoToFileMode::Previous);
        return;
    } else if (event->button() == Qt::MouseButton::ForwardButton) {
        goToFile(Qv::GoToFileMode::Next);
        return;
    }

    QGraphicsView::mousePressEvent(event);
}

void QVGraphicsView::mouseReleaseEvent(QMouseEvent *event)
{
    if (pressedMouseButton != Qt::NoButton) {
        // If some other button initiated the drag, ignore this button release
        if (event->button() != pressedMouseButton)
            return;

        if (isDelayingDrag && !comparison && pressedMouseButton == Qt::LeftButton) {
            const std::optional<Qv::GoToFileMode> navRegion = getNavigationRegion(lastMousePos);
            if (navRegion.has_value())
                goToFile(navRegion.value());
        }

        resetDragState(!comparison || !isDelayingDrag);
        return;
    }

    QGraphicsView::mouseReleaseEvent(event);
}

void QVGraphicsView::mouseMoveEvent(QMouseEvent *event)
{
    lastMouseViewportPosition = event->pos();
    setCursorVisible(true);

    if (pressedMouseButton != Qt::NoButton) {
        // If a drag is in progress and we missed the button release, cancel the drag
        if (!event->buttons().testFlag(pressedMouseButton)) {
            resetDragState();
            return;
        }

        const QPoint delta = event->pos() - lastMousePos;
        const bool isAltAction = mousePressModifiers.testFlag(Qt::ControlModifier);
        const Qv::ViewportDragAction action = pressedMouseButton == Qt::LeftButton
                ? (isAltAction ? altDragAction : dragAction)
                : pressedMouseButton == Qt::MiddleButton
                ? (isAltAction ? altMiddleDragAction : middleDragAction)
                : Qv::ViewportDragAction::None;
        if (isDelayingDrag) {
            if (isLastMousePosDubious) {
                // On the second press of a double tap on a touch screen, the position may
                // have been copied from the first press, so we can't rely on it
                isLastMousePosDubious = false;
                lastMousePos = event->pos();
                return;
            }
            if (qMax(qAbs(delta.x()), qAbs(delta.y())) < startDragDistance)
                return;
            isDelayingDrag = false;
            startDragAction(action);
        }
        bool isMovingWindow = false;
        executeDragAction(action, delta, isMovingWindow);
        if (!isMovingWindow)
            logViewportState("mouse-drag");
        if (!isMovingWindow)
            lastMousePos = event->pos();
        return;
    }

    QGraphicsView::mouseMoveEvent(event);
}

void QVGraphicsView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::MouseButton::LeftButton) {
        const bool isAltAction = event->modifiers().testFlag(Qt::ControlModifier);
        const bool isInNavRegion = !isAltAction && enableNavigationRegions
                && getNavigationRegion(lastMousePos).has_value();
        if (!isInNavRegion) {
            executeClickAction(isAltAction ? altDoubleClickAction : doubleClickAction,
                               event->position().toPoint());
            return;
        }
    }

    // Pass unhandled events to QWidget instead of QGraphicsView otherwise we won't
    // receive a press event for the second click of a double click
    QWidget::mouseDoubleClickEvent(event);
}

bool QVGraphicsView::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::Leave)
        lastMouseViewportPosition.reset();
    if (event->type() == QEvent::NativeGesture)
        return handleNativeGestureEvent(static_cast<QNativeGestureEvent *>(event));

    return QGraphicsView::viewportEvent(event);
}

bool QVGraphicsView::event(QEvent *event)
{
    if (comparison && event->type() == QEvent::ShortcutOverride) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->modifiers() == Qt::NoModifier
            && (key->key() == Qt::Key_Left || key->key() == Qt::Key_Right
                || key->key() == Qt::Key_Up || key->key() == Qt::Key_Down)) {
            event->accept();
            return true;
        }
    } else if (event->type() == QEvent::ShortcutOverride && !turboNavMode.has_value()) {
        const QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        const ActionManager &actionManager = qvApp->getActionManager();
        if (actionManager.wouldTriggerAction(keyEvent, "previousfile")
            || actionManager.wouldTriggerAction(keyEvent, "nextfile")
            || actionManager.wouldTriggerAction(keyEvent, "randomfile")) {
            // Accept event to override shortcut and deliver as key press instead
            event->accept();
            return true;
        }
    } else if (event->type() == QEvent::KeyRelease && turboNavMode.has_value()) {
        const QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        if (!keyEvent->isAutoRepeat()
            && (ActionManager::wouldTriggerAction(keyEvent, navPrevShortcuts)
                || ActionManager::wouldTriggerAction(keyEvent, navNextShortcuts)
                || ActionManager::wouldTriggerAction(keyEvent, navRandomShortcuts))) {
            cancelTurboNav();
        }
    }

    const bool result = QGraphicsView::event(event);
    if (event->type() == QEvent::LayoutRequest && !zoomCommitInProgress)
        scheduleVerticalScrollBarGeometry();
    return result;
}

bool QVGraphicsView::eventFilter(QObject *watched, QEvent *event)
{
    QWidget *verticalBarGeometryWidget =
            verticalScrollBar() ? verticalScrollBar()->parentWidget() : nullptr;
    if (!verticalBarGeometryWidget || verticalBarGeometryWidget == this
        || verticalBarGeometryWidget == viewport())
        verticalBarGeometryWidget = verticalScrollBar();
    QWidget *horizontalBarGeometryWidget =
            horizontalScrollBar() ? horizontalScrollBar()->parentWidget() : nullptr;
    if (!horizontalBarGeometryWidget || horizontalBarGeometryWidget == this
        || horizontalBarGeometryWidget == viewport())
        horizontalBarGeometryWidget = horizontalScrollBar();

    const bool watchedVerticalGeometry =
            watched == verticalBarGeometryWidget || watched == verticalScrollBar();
    const bool watchedScrollWidget = watchedVerticalGeometry
            || watched == horizontalBarGeometryWidget || watched == horizontalScrollBar();
    if (watchedScrollWidget && event->type() == QEvent::Wheel) {
        auto *wheel = static_cast<QWheelEvent *>(event);
        QPoint position = viewport()->mapFromGlobal(wheel->globalPosition().toPoint());
        const QRect usable = getUsableViewportRect();
        if (usable.isValid())
            position = { qBound(usable.left(), position.x(), usable.right()),
                         qBound(usable.top(), position.y(), usable.bottom()) };
        routeWheel(wheel, position);
        wheel->accept();
        return true;
    }
    if (watchedScrollWidget
        && (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Move
            || event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        if (!zoomCommitInProgress)
            scheduleVerticalScrollBarGeometry();

        // Qt delivers Move/Resize after it has assigned the new geometry but
        // before the next paint.  Repair the titlebar-safe top edge in this
        // same event turn so a frame cannot be painted at Qt's unadjusted
        // origin and then visibly jump when the zero-delay timer runs.
        if (watchedVerticalGeometry && event->type() != QEvent::LayoutRequest)
            refreshVerticalScrollBarGeometry();
    }

    return QGraphicsView::eventFilter(watched, event);
}

void QVGraphicsView::focusInEvent(QFocusEvent *event)
{
    lastFocusIn.start();
    if (comparison)
        comparison->activate(this);
    QGraphicsView::focusInEvent(event);
}

void QVGraphicsView::focusOutEvent(QFocusEvent *event)
{
    cancelTurboNav();

    QGraphicsView::focusOutEvent(event);
}

void QVGraphicsView::wheelEvent(QWheelEvent *event)
{
    routeWheel(event, event->position().toPoint());
}

void QVGraphicsView::routeWheel(QWheelEvent *event, const QPoint &viewportPosition)
{
    QVGraphicsView *target = comparison ? comparison->wheelTarget(this, event->phase()) : this;
    if (!target) {
        event->accept();
        return;
    }
    const QPoint position = target == this
            ? viewportPosition
            : target->viewport()->mapFromGlobal(event->globalPosition().toPoint());
    target->processWheel(event, position);
}

void QVGraphicsView::processWheel(QWheelEvent *event, const QPoint &eventPos)
{
    const QInputDevice *device = event->device();
    if (tracePan())
        qInfo() << "FOVELLE_QT_WHEEL ms=" << event->timestamp() << "pixels=" << event->pixelDelta()
                << "angles=" << event->angleDelta() << "phase=" << event->phase();
    logViewportState("wheel-before");
    if (qEnvironmentVariableIsSet("FOVELLE_DIAGNOSTIC_LOG")) {
        qInfo().noquote() << "FOVELLE_WHEEL"
                          << "deviceType=" << (device ? static_cast<int>(device->type()) : -1)
                          << "pixelDelta=" << event->pixelDelta()
                          << "angleDelta=" << event->angleDelta()
                          << "phase=" << static_cast<int>(event->phase())
                          << "source=" << static_cast<int>(event->source())
                          << "modifiers=" << static_cast<int>(event->modifiers());
    }

    const bool isTouchpad =
            device != nullptr && device->type() == QInputDevice::DeviceType::TouchPad;
    // Cocoa uses the same device type and source for scrolling gestures and
    // high-resolution wheels. Gesture scrolls also carry a phase.
    const bool preciseScroll = event->source() == Qt::MouseEventSynthesizedBySystem;
    if (event->phase() != Qt::NoScrollPhase && (isTouchpad || preciseScroll)) {
        const QPoint pixels = event->pixelDelta();
        const QPoint angles = event->angleDelta();
        // Qt Cocoa truncates both d and 2*d to integers for precise scrolling.
        // Recover half steps independently, including motion on the slower axis.
        const auto axis = [&](int pixel, int angle) -> qreal {
            if (pixels.isNull() || (preciseScroll && angle / 2 == pixel))
                return angle / 2.0;
            return pixel;
        };
        trackpadPan({ axis(pixels.x(), angles.x()), axis(pixels.y(), angles.y()) },
                    event->modifiers().testFlag(Qt::ShiftModifier));
        event->accept();
        logViewportState("wheel-trackpad-pan");
        return;
    }

    const bool isAltAction = event->modifiers().testFlag(Qt::ControlModifier);
    const Qv::ViewportScrollAction horizontalAction =
            isAltAction ? altHorizontalScrollAction : horizontalScrollAction;
    const Qv::ViewportScrollAction verticalAction =
            isAltAction ? altVerticalScrollAction : verticalScrollAction;
    const auto [effectiveAction, effectiveDelta] =
            ViewportInput::wheelAction(horizontalAction, verticalAction, event->angleDelta(),
                                       event->phase(), scrollAxisLocker);
    if (effectiveAction == Qv::ViewportScrollAction::None)
        return;
    const bool hasShiftModifier = event->modifiers().testFlag(Qt::ShiftModifier);

    if (effectiveAction == Qv::ViewportScrollAction::Pan)
        cancelPostLayoutZoomAnchor();
    executeScrollAction(effectiveAction, effectiveDelta, eventPos, hasShiftModifier, preciseScroll);
    event->accept();
    logViewportState("wheel-after");
}

void QVGraphicsView::keyPressEvent(QKeyEvent *event)
{
    if (!comparison && turboNavMode.has_value()) {
        if (ActionManager::wouldTriggerAction(event, navPrevShortcuts)
            || ActionManager::wouldTriggerAction(event, navNextShortcuts)
            || ActionManager::wouldTriggerAction(event, navRandomShortcuts)) {
            lastTurboNavKeyPress.start();
            return;
        }
    } else if (!comparison) {
        const ActionManager &actionManager = qvApp->getActionManager();
        const std::optional<Qv::GoToFileMode> triggeredNavMode =
                actionManager.wouldTriggerAction(event, "previousfile") ? Qv::GoToFileMode::Previous
                : actionManager.wouldTriggerAction(event, "nextfile")   ? Qv::GoToFileMode::Next
                : actionManager.wouldTriggerAction(event, "randomfile")
                ? Qv::GoToFileMode::Random
                : std::optional<Qv::GoToFileMode>();
        if (triggeredNavMode.has_value()) {
            if (event->isAutoRepeat()) {
                turboNavMode = triggeredNavMode;
                lastTurboNav.start();
                lastTurboNavKeyPress.start();
                // Remove keyboard shortcuts while turbo navigation is in progress to eliminate any
                // potential overhead. Especially important on macOS which seems to enforce
                // throttling for menu invocations caused by key repeats, which blocks the UI thread
                // (try setting the key repeat rate to max without unbinding the shortcuts - it's
                // really bad).
                navPrevShortcuts = actionManager.getAction("previousfile")->shortcuts();
                navNextShortcuts = actionManager.getAction("nextfile")->shortcuts();
                navRandomShortcuts = actionManager.getAction("randomfile")->shortcuts();
                actionManager.setActionShortcuts("previousfile", { });
                actionManager.setActionShortcuts("nextfile", { });
                actionManager.setActionShortcuts("randomfile", { });
            }
            goToFile(triggeredNavMode.value());
            return;
        }
    }

    if (event->modifiers() == Qt::NoModifier
        && (event->key() == Qt::Key_Home || event->key() == Qt::Key_End)) {
        cancelPostLayoutZoomAnchor();
        verticalScrollBar()->triggerAction(event->key() == Qt::Key_Home
                                                   ? QAbstractSlider::SliderToMinimum
                                                   : QAbstractSlider::SliderToMaximum);
        event->accept();
        return;
    }

    // The base class has logic to scroll in response to certain key presses, but we'll
    // handle that ourselves here instead to ensure any bounds constraints are enforced.
    const int scrollXSmallSteps = event->key() == Qt::Key_Left ? -1
            : event->key() == Qt::Key_Right                    ? 1
                                                               : 0;
    const int scrollYSmallSteps = event->key() == Qt::Key_Up ? -1
            : event->key() == Qt::Key_Down                   ? 1
                                                             : 0;
    const int scrollYLargeSteps = event == QKeySequence::MoveToPreviousPage ? -1
            : event == QKeySequence::MoveToNextPage                         ? 1
                                                                            : 0;
    if (scrollXSmallSteps != 0 || scrollYSmallSteps != 0 || scrollYLargeSteps != 0) {
        cancelPostLayoutZoomAnchor();
        const QPoint delta{ (horizontalScrollBar()->singleStep() * scrollXSmallSteps)
                                    * getRtlFlip(),
                            (verticalScrollBar()->singleStep() * scrollYSmallSteps)
                                    + (verticalScrollBar()->pageStep() * scrollYLargeSteps) };
        panFromInput(delta);
        scheduleAfterInput(constrainBoundsTimer, lastConstraintRequest);
        event->accept();
        return;
    }

    QGraphicsView::keyPressEvent(event);
}

void QVGraphicsView::contextMenuEvent(QContextMenuEvent *event)
{
    // contextMenuEvent fires regardless of whether the original mouse event was already
    // handled, hence this special case to suppress it if a drag is in progress
    if (pressedMouseButton != Qt::NoButton && event->reason() == QContextMenuEvent::Mouse)
        return;

    QGraphicsView::contextMenuEvent(event);
}

// Functions

void QVGraphicsView::executeClickAction(const Qv::ViewportClickAction action, const QPoint mousePos)
{
    if (comparison) {
        switch (action) {
        case Qv::ViewportClickAction::ZoomToFit:
            comparison->calculatedZoom(this, Qv::CalculatedZoomMode::ZoomToFit);
            return;
        case Qv::ViewportClickAction::FillWindow:
            comparison->calculatedZoom(this, Qv::CalculatedZoomMode::FillWindow);
            return;
        case Qv::ViewportClickAction::OriginalSize:
            comparison->calculatedZoom(this, Qv::CalculatedZoomMode::OriginalSize);
            return;
        default:
            break;
        }
    }
    if (action == Qv::ViewportClickAction::ZoomToFit) {
        setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    } else if (action == Qv::ViewportClickAction::FillWindow) {
        setCalculatedZoomMode(Qv::CalculatedZoomMode::FillWindow);
    } else if (action == Qv::ViewportClickAction::OriginalSize) {
        setCalculatedZoomMode(Qv::CalculatedZoomMode::OriginalSize, false, mousePos);
    } else if (action == Qv::ViewportClickAction::CenterImage) {
        centerImage();
    } else if (action == Qv::ViewportClickAction::ToggleFullScreen) {
        if (const auto mainWindow = getMainWindow())
            mainWindow->toggleFullScreen();
    } else if (action == Qv::ViewportClickAction::ToggleTitlebarHidden) {
        if (const auto mainWindow = getMainWindow())
            mainWindow->toggleTitlebarHidden();
    }
}

void QVGraphicsView::startDragAction(const Qv::ViewportDragAction action)
{
    if (action == Qv::ViewportDragAction::Pan) {
        if (getCurrentFileDetails().isVectorLoaded) {
            isVectorMousePanActive = true;
            setVectorInteractionPresentation(true);
        }
        viewport()->setCursor(Qt::ClosedHandCursor);
    } else if (action == Qv::ViewportDragAction::MoveWindow) {
        // Let the window manager handle the move if possible to get window snapping support etc.
        if (pressedMouseButton == Qt::LeftButton
            && !window()->windowState().testFlag(Qt::WindowFullScreen)) {
            // Avoid QWindow::startSystemMove due to QTBUG-141220
            isSystemWindowDragActive = QVCocoaFunctions::startWindowDrag(window()->windowHandle());
        }
    }
}

void QVGraphicsView::resetDragState(bool constrain)
{
    const bool endedVectorMousePan = isVectorMousePanActive;
    isVectorMousePanActive = false;
    if (endedVectorMousePan)
        setVectorInteractionPresentation(false);
    pressedMouseButton = Qt::NoButton;
    mousePressModifiers = Qt::NoModifier;
    isDelayingDrag = false;
    isSystemWindowDragActive = false;
    viewport()->setCursor(Qt::ArrowCursor);
    setCursorVisible(true);
    if (constrain)
        scrollHelper->constrain();
    if (presentation->hdrRendererActive)
        presentation->requestHDRRendererUpdate();
}

void QVGraphicsView::executeDragAction(const Qv::ViewportDragAction action, const QPoint delta,
                                       bool &isMovingWindow)
{
    if (action == Qv::ViewportDragAction::Pan) {
        cancelPostLayoutZoomAnchor();
        panFromInput(QPointF(-delta.x() * getRtlFlip(), -delta.y()));
    } else if (action == Qv::ViewportDragAction::MoveWindow) {
        const auto windowState = window()->windowState();
        if (isSystemWindowDragActive || windowState.testFlag(Qt::WindowFullScreen))
            return;
        window()->move(window()->pos() + delta);
        isMovingWindow = true;
    }
}

qreal QVGraphicsView::wheelZoomFactor(const int wheelDelta, const qreal zoomMultiplier,
                                      const bool useFractionalSteps)
{
    return ViewportInput::wheelZoomFactor(wheelDelta, zoomMultiplier, useFractionalSteps);
}

qreal QVGraphicsView::nativeGestureZoomFactor(const qreal value)
{
    return ViewportInput::nativeGestureZoomFactor(value);
}

qreal QVGraphicsView::boundedZoomLevel(const qreal requestedLevel)
{
    return ZoomPolicy::boundedZoomLevel(requestedLevel);
}

bool QVGraphicsView::usesVectorRendering() const
{
    return loadedPixmapItem && loadedPixmapItem->hasVectorImage();
}

Qv::VectorImageFormat QVGraphicsView::vectorImageFormat() const
{
    return loadedPixmapItem ? loadedPixmapItem->vectorImageFormat() : Qv::VectorImageFormat::None;
}

QSize QVGraphicsView::lastVectorRasterSize() const
{
    return loadedPixmapItem ? loadedPixmapItem->lastVectorRasterSize() : QSize();
}

quint64 QVGraphicsView::vectorRenderCount() const
{
    return loadedPixmapItem ? loadedPixmapItem->vectorRenderCount() : 0;
}

bool QVGraphicsView::hasPendingVectorRefinement() const
{
    return loadedPixmapItem && loadedPixmapItem->hasPendingVectorRefinement();
}

QPointF QVGraphicsView::nativeGesturePanScrollDelta(const QPointF &delta, const bool isRightToLeft)
{
    return ViewportInput::nativeGesturePanScrollDelta(delta, isRightToLeft);
}

QString QVGraphicsView::scrollBarStyleSheet(const Qv::Theme theme)
{
    const bool isDark = theme == Qv::Theme::Dark;
    const QString trackColor = isDark ? QStringLiteral("#2f2f2f") : QStringLiteral("#ededed");
    const QString handleColor = isDark ? QStringLiteral("#7d7d7d") : QStringLiteral("#808080");
    const QString handleHoverColor = isDark ? QStringLiteral("#a0a0a0") : QStringLiteral("#646464");
    const QString focusColor = isDark ? QStringLiteral("#ffffff") : QStringLiteral("#101010");

    return QStringLiteral("QScrollBar:vertical, QScrollBar:horizontal { border: none; background: "
                          "%1; margin: 0px; }"
                          // Do not set a fixed thickness here.  QGraphicsView calculates its
                          // viewport and scrollbar ranges from the platform style's
                          // PM_ScrollBarExtent.  A stylesheet thickness would be applied by
                          // QScrollBar while the view continues to use that native metric,
                          // leaving a stale strip in the range whenever the two differ.
                          "QScrollBar::handle:vertical, QScrollBar::handle:horizontal { "
                          "background: %2; border: none; border-radius: 5px; }"
                          "QScrollBar::handle:vertical { min-height: 24px; margin: 0px 1px; }"
                          "QScrollBar::handle:horizontal { min-width: 24px; margin: 1px 0px; }"
                          "QScrollBar::handle:hover, QScrollBar::handle:pressed { background: %3; }"
                          "QScrollBar::handle:focus { border: 2px solid %4; }"
                          "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical, "
                          "QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { "
                          "background: %1; }"
                          "QScrollBar::add-line, QScrollBar::sub-line { background: transparent; "
                          "border: none; width: 0px; height: 0px; }")
            .arg(trackColor, handleColor, handleHoverColor, focusColor);
}

bool QVGraphicsView::zoomLevelsEquivalent(const qreal lhs, const qreal rhs)
{
    return ZoomPolicy::zoomLevelsEquivalent(lhs, rhs);
}

bool QVGraphicsView::shouldDisplaySmallImageAtOneToOne(const QSizeF &imageSize,
                                                       const QSize &viewportSize,
                                                       const bool settingEnabled,
                                                       const Qv::WindowResizeMode windowResizeMode)
{
    return ZoomPolicy::shouldDisplaySmallImageAtOneToOne(imageSize, viewportSize, settingEnabled,
                                                         windowResizeMode);
}

bool QVGraphicsView::hdrViewportGeometryEquivalent(const QSize &lhsViewportSize,
                                                   const QPolygonF &lhsImageCorners,
                                                   const QSize &rhsViewportSize,
                                                   const QPolygonF &rhsImageCorners,
                                                   const qreal tolerance)
{
    if (lhsViewportSize != rhsViewportSize || lhsImageCorners.size() != rhsImageCorners.size())
        return false;

    const qreal safeTolerance = qMax(0.0, tolerance);
    for (qsizetype index = 0; index < lhsImageCorners.size(); ++index) {
        const QPointF delta = lhsImageCorners.at(index) - rhsImageCorners.at(index);
        if (qAbs(delta.x()) > safeTolerance || qAbs(delta.y()) > safeTolerance)
            return false;
    }
    return true;
}

bool QVGraphicsView::canReuseHDRPresentation(const bool firstFramePresented, const bool hdrPrepared)
{
    return firstFramePresented && hdrPrepared;
}

void QVGraphicsView::executeScrollAction(const Qv::ViewportScrollAction action, const QPoint delta,
                                         const QPoint mousePos, const bool hasShiftModifier,
                                         const bool useFractionalZoom)
{
    const int deltaPerWheelStep = 120;
    const int rtlFlip = getRtlFlip();

    const auto getUniAxisDelta = [delta, rtlFlip]() {
        return delta.x() != 0 && delta.y() == 0    ? delta.x() * rtlFlip
                : delta.x() == 0 && delta.y() != 0 ? delta.y()
                                                   : 0;
    };

    if (action == Qv::ViewportScrollAction::Pan) {
        const qreal scrollDivisor = 2.0; // To make scrolling less sensitive
        qreal scrollX = -delta.x() * rtlFlip / scrollDivisor;
        qreal scrollY = -delta.y() / scrollDivisor;

        if (hasShiftModifier)
            std::swap(scrollX, scrollY);

        panFromInput(QPointF(scrollX, scrollY));
        scheduleAfterInput(constrainBoundsTimer, lastConstraintRequest);
    } else if (action == Qv::ViewportScrollAction::Zoom) {
        if (!getCurrentFileDetails().isPixmapLoaded)
            return;

        // Precise wheels can report sub-steps or a large accelerated delta.
        const int zoomDelta = qBound(-deltaPerWheelStep, getUniAxisDelta(), deltaPerWheelStep);
        const qreal zoomFactor =
                ViewportInput::wheelZoomFactor(zoomDelta, zoomMultiplier, useFractionalZoom);

        if (isCursorVisible)
            setCursorVisible(true);

        zoomRelative(zoomFactor, mousePos);
    } else if (action == Qv::ViewportScrollAction::Navigate) {
        SwipeData swipeData = scrollAxisLocker.getCustomData().value<SwipeData>();
        if (swipeData.triggeredAction && scrollActionCooldown)
            return;
        swipeData.totalDelta += getUniAxisDelta();
        if (qAbs(swipeData.totalDelta) >= deltaPerWheelStep) {
            if (swipeData.totalDelta < 0)
                goToFile(Qv::GoToFileMode::Next);
            else
                goToFile(Qv::GoToFileMode::Previous);
            swipeData.triggeredAction = true;
            swipeData.totalDelta %= deltaPerWheelStep;
        }
        scrollAxisLocker.setCustomData(QVariant::fromValue(swipeData));
    }
}

namespace {
class SourceMimeData final : public QMimeData
{
public:
    explicit SourceMimeData(std::shared_ptr<void> source) : sourceLifetime(std::move(source)) { }
    const std::shared_ptr<void> sourceLifetime;
};
} // namespace

QMimeData *QVGraphicsView::getMimeData() const
{
    auto *mimeData = new SourceMimeData(imageCore.getSourceLifetime());
    if (!getCurrentFileDetails().isPixmapLoaded)
        return mimeData;

    const QString filePath = getCurrentFileDetails().fileInfo.absoluteFilePath();
    if (!filePath.isEmpty())
        mimeData->setUrls({ QUrl::fromLocalFile(filePath) });
    const QImage image = imageCore.clipboardImage();
    if (!image.isNull())
        mimeData->setImageData(image);
    return mimeData;
}

bool QVGraphicsView::loadMimeData(const QMimeData *mimeData)
{
    if (!mimeData)
        return false;

    QList<QUrl> urls = mimeData->urls();
    urls.removeIf([](const QUrl &url) { return !isLocalImagePath(url); });
    if (!urls.isEmpty()) {
        const auto *source = dynamic_cast<const SourceMimeData *>(mimeData);
        loadFile(urls.takeFirst().toLocalFile(), { }, source ? source->sourceLifetime : nullptr);
        for (const auto &url : std::as_const(urls))
            QVApplication::openFile(url.toString());
    } else {
        const QImage image = qvariant_cast<QImage>(mimeData->imageData());
        if (image.isNull())
            return false;
        imageCore.loadClipboardImage(image);
    }
    emit cancelSlideshow();
    return true;
}

void QVGraphicsView::loadFile(const QString &fileName, const QString &baseDir,
                              std::shared_ptr<void> sourceLifetime)
{
    imageCore.loadFile(fileName, false, baseDir, false, std::move(sourceLifetime));
}

void QVGraphicsView::reloadFile()
{
    imageCore.markFolderInfoDirty();

    const auto path = getCurrentFileDetails().fileInfo.absoluteFilePath();
    if (!path.isEmpty())
        imageCore.loadFile(path, true);
}

void QVGraphicsView::shutdownAsyncWork()
{
    imageCore.shutdownAsyncWork();
    if (loadedPixmapItem)
        loadedPixmapItem->shutdownAsyncWork();
}

void QVGraphicsView::beforeLoad()
{
    zoomRemainder.reset();
    scrollHelper->resetRounding();
    // fileChanging is delivered just before installing an accepted result,
    // after request-id filtering, so this reads the latest user zoom even if
    // the decode was in flight. Failed/obsolete requests cannot replace it.
    if (getCurrentFileDetails().isPixmapLoaded)
        lastSuccessfulZoom = zoomLevel;
    preservedLoadZoom =
            !navigationResetsZoom && !loadIsFromSessionRestore ? lastSuccessfulZoom : std::nullopt;
    if (preservedLoadZoom.has_value())
        calculatedZoomMode.reset();
    lastMouseViewportPosition.reset();

    isVectorMousePanActive = false;
    presentation->prepareImageChange();
    vectorRefineTimer->stop();
    setVectorInteractionPresentation(false);
    lastCalculatedZoomMode.reset();
    lastCalculatedZoomLevel.reset();

    // If a prior pixmap is still loaded, capture its content rect
    lastImageContentRect = getContentRect();
}

QvColor::Information QVGraphicsView::colorInformation() const
{
    QvColor::Information info;
    const auto &details = getCurrentFileDetails();
    if (!details.isPixmapLoaded || details.errorData.has_value())
        return info;
    info.hasOutput = true;
    info.source = details.sourceColor;
    const auto state = presentation->nativeMetalRendererDiagnostics();
    // Use the same visible-handoff predicate as the viewport. A prepared but
    // unpresented drawable must not replace the Qt proxy's color information.
    info.nativeOutput = presentation->hdrRendererActive && state.firstFramePresented
            && !loadedPixmapItem->isVisible();
    info.nativeHDR = info.nativeOutput && details.isNativeHDRLoaded;
    info.preview = (presentation->hdrRendererActive && !info.nativeOutput)
            || (details.hdrMetadata.usedRawPreview && !details.hdrMetadata.usesProcessedRawPreview);
    info.rawJpegPreview = details.hdrMetadata.usedRawJpegPreview;
    info.sequencePreview = details.hdrMetadata.sequencePreview;
    info.outputSpace = info.nativeOutput ? state.outputColorSpaceName
                                         : QvColor::spaceName(details.actualColorSpace);
    return info;
}

QvColor::Information QVGraphicsView::fileInfoColorInformation() const
{
    auto info = colorInformation();
    const auto &details = getCurrentFileDetails();
    const auto &hdr = details.hdrMetadata;
    info.gainMap = hdr.hasAppleGainMap || hdr.hasISOGainMap;
    info.gainMapSize = hdr.gainMapSize;
    const QString sourceTransfer =
            info.source.transfer.isEmpty() ? hdr.transferFunction : info.source.transfer;
    const bool explicitHdrTransfer = sourceTransfer == "PQ" || sourceTransfer == "HLG";
    info.hdrSource = info.gainMap || hdr.decodedToHDR || explicitHdrTransfer;
    if (explicitHdrTransfer)
        info.hdrEncoding = sourceTransfer;
    if (info.hdrSource && hdr.decodedToHDR && std::isfinite(hdr.contentHeadroom)
        && hdr.contentHeadroom >= 1)
        info.contentHeadroom = hdr.contentHeadroom;
    if (!info.hasOutput || !details.isNativeHDRLoaded || !presentation->hdrRendererActive
        || !presentation->renderer)
        return info;

    const auto state = presentation->nativeMetalRendererDiagnostics();
    // Only report the native output once this image has been presented.
    if (state.imageActive && state.firstFramePresented && !state.outputColorSpaceName.isEmpty()) {
        info.outputSpace = state.outputColorSpaceName;
        info.nativeOutput = true;
        info.nativeHDR = true;
        info.preview = false;
        if (std::isfinite(state.displayCurrentHeadroom) && state.displayCurrentHeadroom >= 1)
            info.displayHeadroom = state.displayCurrentHeadroom;
    }
    return info;
}

void QVGraphicsView::updateProxyTransform()
{
    loadedPixmapItem->setTransform(QTransform());
    const QSize fallbackSize = imageCore.getLoadedPixmap().size();
    const QSize sourceSize = getCurrentFileDetails().loadedPixmapSize;
    if ((getCurrentFileDetails().isNativeHDRLoaded || getCurrentFileDetails().isNativeSDRLoaded)
        && !fallbackSize.isEmpty() && !sourceSize.isEmpty()) {
        loadedPixmapItem->setTransform(QTransform::fromScale(
                static_cast<qreal>(sourceSize.width()) / fallbackSize.width(),
                static_cast<qreal>(sourceSize.height()) / fallbackSize.height()));
    }
}

void QVGraphicsView::postLoad()
{
    // Reset the transform before installing the incoming image.
    removeExpensiveScaling();
    const bool retainPrevious = !comparison || comparison->candidateView() != this;
    presentation->configureImage(retainPrevious);
    updateViewportOpacityContract();
    updateSceneRect();
    logViewportState("post-load-before-layout");
    // If we have a content rect for the prior pixmap, scroll the new pixmap to align their centers
    if (lastImageContentRect.isValid())
        matchContentCenter(lastImageContentRect);

    const auto &fileDetails = getCurrentFileDetails();
    if ((!comparison || comparison->candidateView() != this) && !getSourceLifetime()
        && !fileDetails.fileInfo.filePath().isEmpty() && !fileDetails.errorData.has_value())
        qvApp->getActionManager().addFileToRecentsList(fileDetails.fileInfo);

    const bool closedImage =
            !fileDetails.isPixmapLoaded && fileDetails.fileInfo.filePath().isEmpty();
    if (closedImage) {
        lastSuccessfulZoom.reset();
        preservedLoadZoom.reset();
        calculatedZoomMode = defaultCalculatedZoomMode;
        emit calculatedZoomModeChanged();
    }
    if (preservedLoadZoom.has_value()) {
        calculatedZoomMode.reset();
        lastCalculatedZoomMode.reset();
        lastCalculatedZoomLevel.reset();
        if (fileDetails.isPixmapLoaded) {
            // Do not call zoomAbsolute: equal values can early-return and
            // remembered fit values can reactivate calculated zoom.
            commitZoomImmediately(makeZoomPlan(*preservedLoadZoom, std::nullopt));
            centerImage();
        }
        zoomLevel = *preservedLoadZoom;
        emit calculatedZoomModeChanged();
        emit zoomLevelChanged();
    }
    emit fileChanged(loadIsFromSessionRestore);

    if (!loadIsFromSessionRestore && !preservedLoadZoom.has_value()) {
        if (navigationResetsZoom && calculatedZoomMode != defaultCalculatedZoomMode)
            setCalculatedZoomMode(defaultCalculatedZoomMode, true);
        else
            fitOrConstrainImage();
    }
    logViewportState("post-load-after-fit");
    // The fileChanged handlers may resize the window or restore a session.
    // Allow their layout and scrollbar updates to settle before revealing.
    presentation->commitImageChange();
    QTimer::singleShot(0, this, [this]() { logViewportState("post-load-next-turn"); });
    loadIsFromSessionRestore = false;
    preservedLoadZoom.reset();
    if (fileDetails.isPixmapLoaded)
        lastSuccessfulZoom = zoomLevel;

    expensiveScaleTimer->start();

    // Deterministic, opt-in system-test driver. It exercises the same public
    // zoom and scrollbar paths as user interaction without synthetic global
    // input or changes to persisted settings.
    const bool run120HzInteractionProbe =
            qEnvironmentVariableIsSet("FOVELLE_HDR_TEST_120HZ_INTERACTION");
    if (presentation->hdrRendererActive && !hdrInteractionTestScheduled
        && (qEnvironmentVariableIsSet("FOVELLE_HDR_TEST_INTERACTION")
            || run120HzInteractionProbe)) {
        hdrInteractionTestScheduled = true;
        QTimer::singleShot(2400, this, [this, run120HzInteractionProbe]() {
            if (!presentation->hdrRendererActive)
                return;
            presentation->hdrInteractionClock.start();
            QElapsedTimer zoomTimer;
            zoomTimer.start();
            zoomRelative(4.0, Qv::CalculateViewportCenterPos);
            fitOrConstrainImage();
            presentation->hdrInteractionZoomMilliseconds = zoomTimer.nsecsElapsed() / 1000000.0;
            presentation->hdrInteractionStep = 0;
            presentation->logHDRState("test-interaction-start");
            const auto probeStartDiagnostics = presentation->nativeMetalRendererDiagnostics();

            auto *panTimer = new QTimer(this);
            panTimer->setTimerType(Qt::PreciseTimer);
            panTimer->setInterval(run120HzInteractionProbe ? 8 : 12);
            panTimer->setProperty("step", 0);
            connect(panTimer, &QTimer::timeout, this,
                    [this, panTimer, run120HzInteractionProbe, probeStartDiagnostics]() {
                        const int step = panTimer->property("step").toInt();
                        horizontalScrollBar()->setValue(horizontalScrollBar()->value() + 11);
                        verticalScrollBar()->setValue(verticalScrollBar()->value() + 7);
                        presentation->hdrInteractionStep = step;
                        presentation->logHDRState("test-interaction-step");
                        if (step >= 47) {
                            panTimer->stop();
                            panTimer->deleteLater();
                            presentation->hdrInteractionStep = 48;
                            presentation->requestHDRRendererUpdate();
                            presentation->logHDRState("test-interaction-finished");
                            const qint64 interactionElapsed =
                                    presentation->hdrInteractionClock.elapsed();
                            if (run120HzInteractionProbe) {
                                // The verbose diagnostic stream perturbs an 8 ms test
                                // interval. Emit one compact record after the final
                                // coalesced geometry request instead, so the probe can
                                // run with FOVELLE_HDR_DIAGNOSTIC_LOG unset.
                                QTimer::singleShot(
                                        50, this,
                                        [this, interactionElapsed, probeStartDiagnostics]() {
                                            if (!presentation->hdrRendererActive
                                                || !presentation->renderer)
                                                return;
                                            const auto finalDiagnostics =
                                                    presentation->nativeMetalRendererDiagnostics();
                                            const double updatesPerSecond = interactionElapsed > 0
                                                    ? 48000.0 / interactionElapsed
                                                    : 0.0;
                                            const QJsonObject probe{
                                                { QStringLiteral("sample_count"), 48 },
                                                { QStringLiteral("elapsed_ms"),
                                                  interactionElapsed },
                                                { QStringLiteral("updates_per_second"),
                                                  updatesPerSecond },
                                                { QStringLiteral("persistent_surface_ready"),
                                                  finalDiagnostics.persistentHDRSurfaceReady },
                                                { QStringLiteral("compositor_updates"),
                                                  static_cast<qint64>(
                                                          finalDiagnostics
                                                                  .compositorGeometryUpdateCount
                                                          - probeStartDiagnostics
                                                                    .compositorGeometryUpdateCount) },
                                                { QStringLiteral("presentation_updates"),
                                                  static_cast<qint64>(
                                                          finalDiagnostics.presentedFrameCount
                                                          - probeStartDiagnostics
                                                                    .presentedFrameCount) },
                                                { QStringLiteral("last_geometry_update_ms"),
                                                  finalDiagnostics.lastRenderMilliseconds },
                                            };
                                            qInfo().noquote() << "FOVELLE_HDR_120HZ"
                                                              << QJsonDocument(probe).toJson(
                                                                         QJsonDocument::Compact);
                                        });
                            }
                            QTimer::singleShot(250, this, [this]() {
                                if (presentation->hdrRendererActive)
                                    presentation->logHDRState("test-interaction-settled");
                            });
                        } else {
                            panTimer->setProperty("step", step + 1);
                        }
                    });
            panTimer->start();
        });
    }

    // Opt-in deterministic theme driver for system tests. It does not mutate
    // QSettings: both calls use the production renderer update path while the
    // opened image and its completed HDR activation remain intact.
    if (presentation->hdrRendererActive && !hdrThemeTestScheduled
        && qEnvironmentVariableIsSet("FOVELLE_HDR_TEST_THEME_SWITCH")) {
        hdrThemeTestScheduled = true;
        presentation->applyHDRViewportBackground(Qv::Theme::Light);
        QTimer::singleShot(3000, this, [this]() {
            if (!presentation->hdrRendererActive)
                return;
            presentation->applyHDRViewportBackground(Qv::Theme::Dark);
            presentation->logHDRState("test-theme-dark");
        });
    }

    // Opt-in focus-transition probe. It drives the same production state
    // method as WindowDeactivate/ApplicationStateChange while leaving the
    // window onscreen, so presentation-layer opacity can be sampled at 16 ms.
    if (presentation->hdrRendererActive && !hdrFocusTransitionTestScheduled
        && qEnvironmentVariableIsSet("FOVELLE_HDR_TEST_FOCUS_TRANSITION")) {
        hdrFocusTransitionTestScheduled = true;
        QTimer::singleShot(100, this, [this]() {
            // Exercise source detail beyond the bounded 2048px cold-open
            // placeholder. The stable inactive image must retain the same
            // source detail as the native HDR renderer at this zoom.
            zoomAbsolute(zoomLevel * 2.0, Qv::CalculateViewportCenterPos);
        });
        // A process launched behind another app is not guaranteed to own the
        // initial key-window state. Start the probe on the same focused
        // renderer state before scheduling the corresponding deactivation.
        QTimer::singleShot(0, this, [this]() { presentation->setHDRPresentationActive(true); });
        QTimer::singleShot(1400, this, [this]() { presentation->setHDRPresentationActive(false); });
        QTimer::singleShot(2200, this, [this]() { presentation->setHDRPresentationActive(true); });
    }

    if (turboNavMode.has_value()) {
        const qint64 navDelay = qMax(turboNavInterval - lastTurboNav.elapsed(), 0LL);
        QTimer::singleShot(navDelay, this, [this]() {
            if (!turboNavMode.has_value())
                return;
            if (lastTurboNavKeyPress.elapsed()
                >= qMax(qvApp->keyboardAutoRepeatInterval() * 1.5, 250.0)) {
                // Backup mechanism in case we somehow stop receiving key presses and aren't
                // notified of it in some other way (e.g. key release, lost focus), as can happen
                // in macOS if the menu bar gets clicked on while navigation is in progress.
                cancelTurboNav();
                return;
            }
            lastTurboNav.start();
            goToFile(turboNavMode.value());
        });
    }
}

void QVGraphicsView::setComparison(QVComparison *owner)
{
    comparison = owner;
    scrollHelper->resetRounding();
}

qreal QVGraphicsView::minimumViewZoom() const
{
    // Fit can need a scale below the ordinary 1% floor for a long image.
    // Keep that scale available to relative zoom and zoom retained from another file.
    const qreal fit = calculateZoomLevelForMode(Qv::CalculatedZoomMode::ZoomToFit);
    return qMin(qMin(zoomLevel, Qv::MinimumZoomLevel), fit > 0 ? fit : Qv::MinimumZoomLevel);
}

qreal QVGraphicsView::boundedViewZoom(qreal level) const
{
    if (std::isfinite(level) && level < Qv::MinimumZoomLevel)
        return qMax(minimumViewZoom(), level);
    return ZoomPolicy::boundedZoomLevel(level);
}

QPointF QVGraphicsView::comparisonImageCenter() const
{
    const QRectF image = imageViewportRect();
    if (image.isEmpty())
        return { 0.5, 0.5 };
    const QPointF point = QPointF(getUsableViewportRect().center()) - image.topLeft();
    return { point.x() / image.width(), point.y() / image.height() };
}

void QVGraphicsView::restoreComparisonCenter(QPointF center)
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return;
    fitOrConstrainImage();
    if (!calculatedZoomMode.has_value()) {
        const QRectF image = imageViewportRect();
        const QPointF imagePoint =
                image.topLeft() + QPointF(center.x() * image.width(), center.y() * image.height());
        const QPointF scenePoint = mapViewportPointToScene(viewportTransform(), imagePoint);
        cancelPostLayoutZoomAnchor();
        applyZoomAnchor(scenePoint, getUsableViewportRect().center());
    }
    scrollHelper->resetRounding();
}

void QVGraphicsView::refreshComparisonPresentation()
{
    if (presentation->hdrRendererActive && presentation->renderer) {
        presentation->renderer->refreshViewportFrame();
        presentation->synchronizeNativeImageGeometryForFullScreenTransition();
        presentation->requestHDRRendererUpdate();
    }
}

void QVGraphicsView::cancelComparisonInput()
{
    zoomRemainder.reset();
    resetDragState();
    cancelTurboNav();
    constrainBoundsTimer->stop();
    scrollAxisLocker.reset();
    scrollHelper->resetRounding();
}

void QVGraphicsView::trackpadPan(QPointF delta, bool shift, CocoaPanClock *clock)
{
    if (delta.isNull())
        return;
    cancelPostLayoutZoomAnchor();
    panFromInput(ViewportInput::nativeGesturePanScrollDelta(shift ? delta.transposed() : delta,
                                                            isRightToLeft()),
                 clock);
    scheduleAfterInput(constrainBoundsTimer, lastConstraintRequest);
}

QPointF QVGraphicsView::panOffset() const
{
    static const bool integerPan = qEnvironmentVariableIsSet("FOVELLE_INTEGER_PAN");
    const auto r = scrollHelper->fractionalOffset();
    return integerPan ? QPointF() : QPointF(-r.x() * getRtlFlip(), -r.y());
}

void QVGraphicsView::updatePanOffset()
{
    // setPos moves the entire item, including its exposed rect and vector
    // tile grid. Map the viewport displacement through the linear part only.
    const auto inverse = transform().inverted();
    const auto offset = panOffset();
    loadedPixmapItem->setPos(QPointF(offset.x() * inverse.m11() + offset.y() * inverse.m21(),
                                     offset.x() * inverse.m12() + offset.y() * inverse.m22()));
    if (!presentation->hdrActivationCompleted) {
        setVectorInteractionPresentation(true);
        if (!presentation->qtPanActive)
            viewport()->update();
    } else {
        presentation->hdrScrollInteractionClock.restart();
        presentation->requestHDRRendererUpdate();
    }
}

void QVGraphicsView::panFromInput(QPointF delta, CocoaPanClock *clock)
{
    if (comparison)
        comparison->pan(this, delta, clock);
    else
        moveForPan(delta, clock);
}

QPointF QVGraphicsView::moveForPan(QPointF delta, CocoaPanClock *clock)
{
    zoomRemainder.reset();
    if (!clock)
        presentation->cancelQtPan();
    QScopedValueRollback<bool> guard(movingForPan, true);
    const QPointF used = scrollHelper->move(delta);
    // A fractional-only move has no scrollbar signal, but updatePanOffset
    // also arms the shared geometry request. Schedule once after both axes.
    if (!used.isNull() && clock)
        imageCore.noteViewportMotion();
    if (!used.isNull() && (clock || presentation->hdrActivationCompleted))
        presentation->submitInteractionGeometry(clock, { -used.x() * getRtlFlip(), -used.y() });
    if (tracePan())
        qInfo() << qSetRealNumberPrecision(16) << "FOVELLE_PAN" << this << "input=" << delta
                << "used=" << used << "position=" << scrollHelper->visualPosition()
                << "offset=" << panOffset();
    return used;
}

void QVGraphicsView::zoomIn()
{
    const std::optional<QPoint> cursorPosition = getCursorViewportPosition();
    zoomRelative(zoomMultiplier,
                 cursorPosition.has_value()
                         ? cursorPosition
                         : std::optional<QPoint>(Qv::CalculateViewportCenterPos));
}

void QVGraphicsView::zoomOut()
{
    const std::optional<QPoint> cursorPosition = getCursorViewportPosition();
    zoomRelative(qPow(zoomMultiplier, -1),
                 cursorPosition.has_value()
                         ? cursorPosition
                         : std::optional<QPoint>(Qv::CalculateViewportCenterPos));
}

QPointF QVGraphicsView::projectZoomAnchor(const QRectF &imageViewportRect,
                                          const QPointF &requestedViewportPoint)
{
    return ZoomPolicy::projectZoomAnchor(imageViewportRect, requestedViewportPoint);
}

QPointF QVGraphicsView::projectZoomAnchorForTarget(const QRectF &currentImageViewportRect,
                                                   const QSizeF &targetImageSize,
                                                   const QRectF &targetUsableViewportRect,
                                                   const QPointF &requestedViewportPoint,
                                                   const bool centerSmallerImage)
{
    return ZoomPolicy::projectZoomAnchorForTarget(currentImageViewportRect, targetImageSize,
                                                  targetUsableViewportRect, requestedViewportPoint,
                                                  centerSmallerImage);
}

QVGraphicsView::ZoomPlan QVGraphicsView::makeZoomPlan(const qreal targetZoom,
                                                      const std::optional<QPoint> &targetPos) const
{
    ZoomPlan plan;
    plan.targetZoom = boundedViewZoom(targetZoom);
    if (targetPos.has_value()) {
        plan.oldViewportTransform = viewportTransform();
        plan.oldImageSceneRect = loadedPixmapItem->sceneBoundingRect();
        plan.oldImageViewportRect = plan.oldViewportTransform.mapRect(plan.oldImageSceneRect);
    }
    if (getCurrentFileDetails().isPixmapLoaded) {
        const auto fitter = getPixelFitter();
        plan.targetContentSize = getContentRectForZoomLevel(plan.targetZoom, fitter).size();
        plan.currentContentSize = getContentRectForZoomLevel(zoomLevel, fitter).size();
    }
    plan.requestedViewport = targetPos;
    plan.hasAnchor = targetPos.has_value();
    return plan;
}

QRectF QVGraphicsView::imageViewportRect() const
{
    const QRectF image = loadedPixmapItem->sceneBoundingRect();
    return image.isEmpty() ? QRectF() : viewportTransform().mapRect(image);
}

QPointF QVGraphicsView::mapViewportPointToScene(const QTransform &sourceViewportTransform,
                                                const QPointF &viewportPoint) const
{
    bool invertible = false;
    const QTransform sceneTransform = sourceViewportTransform.inverted(&invertible);
    return invertible ? sceneTransform.map(viewportPoint) : mapToScene(viewportPoint.toPoint());
}

void QVGraphicsView::applyZoomAnchor(const QPointF &scenePoint, const QPointF &viewportPoint)
{
    QScopedValueRollback<bool> internalUpdateGuard(fullScreenPanInternalUpdate, true);
    // QScrollBar stores integer values. Two passes absorb the one-DIP
    // rounding residue without ever scheduling a later correction timer.
    for (int pass = 0; pass < 2; ++pass) {
        const QPointF mapped = viewportTransform().map(scenePoint);
        const QPointF delta = mapped - viewportPoint;
        if (qAbs(delta.x()) <= 0.01 && qAbs(delta.y()) <= 0.01)
            break;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value()
                                        + qRound(delta.x() * getRtlFlip()));
        verticalScrollBar()->setValue(verticalScrollBar()->value() + qRound(delta.y()));
    }
}

void QVGraphicsView::restorePostLayoutZoomAnchor()
{
    if (!postLayoutZoomAnchorScene.has_value() || !postLayoutZoomAnchorViewport.has_value()
        || isRestoringPostLayoutZoomAnchor)
        return;

    const QScopedValueRollback<bool> restoreGuard(isRestoringPostLayoutZoomAnchor, true);
    applyZoomAnchor(postLayoutZoomAnchorScene.value(), postLayoutZoomAnchorViewport.value());
}

void QVGraphicsView::cancelPostLayoutZoomAnchor()
{
    if (isRestoringPostLayoutZoomAnchor)
        return;
    postLayoutZoomAnchorScene.reset();
    postLayoutZoomAnchorViewport.reset();
    postLayoutZoomAnchorNeedsRestore = false;
}

void QVGraphicsView::settleTargetScrollAreaLayout()
{
    const Qt::ScrollBarPolicy horizontalPolicy = horizontalScrollBarPolicy();
    const Qt::ScrollBarPolicy verticalPolicy = verticalScrollBarPolicy();

    struct LayoutState
    {
        QRect viewport;
        int horizontalMinimum;
        int horizontalMaximum;
        int verticalMinimum;
        int verticalMaximum;
        bool operator==(const LayoutState &other) const
        {
            return viewport == other.viewport && horizontalMinimum == other.horizontalMinimum
                    && horizontalMaximum == other.horizontalMaximum
                    && verticalMinimum == other.verticalMinimum
                    && verticalMaximum == other.verticalMaximum;
        }
    };

    const auto state = [this]() {
        return LayoutState{ viewport()->rect(), horizontalScrollBar()->minimum(),
                            horizontalScrollBar()->maximum(), verticalScrollBar()->minimum(),
                            verticalScrollBar()->maximum() };
    };

    LayoutState previous = state();
    for (int pass = 0; pass < 4; ++pass) {
        // QAbstractScrollArea's public policy setters synchronously call its
        // layout routine when a policy changes. Toggle only AsNeeded policies
        // through AlwaysOff to force that fixed-point operation while all
        // widget updates are suppressed by the caller.
        if (horizontalPolicy == Qt::ScrollBarAsNeeded) {
            setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            setHorizontalScrollBarPolicy(horizontalPolicy);
        }
        if (verticalPolicy == Qt::ScrollBarAsNeeded) {
            setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            setVerticalScrollBarPolicy(verticalPolicy);
        }
        QCoreApplication::sendPostedEvents(this, QEvent::LayoutRequest);
        refreshVerticalScrollBarGeometry();
        const LayoutState current = state();
        if (current == previous)
            break;
        previous = current;
    }
}

void QVGraphicsView::commitZoomImmediately(const ZoomPlan &plan)
{
    // The active native layer consumes the final transform independently.
    // Re-enabling QWidget updates would invalidate its parked backing store.
    const bool paintsQtImage = !presentation->hdrRendererActive
            || !presentation->hdrActivationCompleted || viewportUpdateMode() != NoViewportUpdate;
    // A parent may temporarily suspend updates during a full-screen request.
    // Preserve explicit flags so inherited suspension cannot become permanent
    // when this nested zoom commit restores its children.
    const bool viewUpdatesEnabled = !testAttribute(Qt::WA_ForceUpdatesDisabled);
    const bool viewportUpdatesEnabled = !viewport()->testAttribute(Qt::WA_ForceUpdatesDisabled);
    const bool horizontalUpdatesEnabled =
            !horizontalScrollBar()->testAttribute(Qt::WA_ForceUpdatesDisabled);
    const bool verticalUpdatesEnabled =
            !verticalScrollBar()->testAttribute(Qt::WA_ForceUpdatesDisabled);
    // When both axes already scroll and both image sizes exceed the
    // scrollbar-free viewport, cross-axis layout cannot change bar visibility.
    const QSize maximumViewport = maximumViewportSize();
    const auto overflowsBothAxes = [&](const QSize &size) {
        return size.width() > maximumViewport.width() + 1
                && size.height() > maximumViewport.height() + 1;
    };
    const bool stableScrollLayout = !fullScreenPanPreservationActive
            && appliedExpensiveScaleZoomLevel == 0.0 && !postLayoutZoomAnchorNeedsRestore
            && horizontalScrollBar()->maximum() > horizontalScrollBar()->minimum()
            && verticalScrollBar()->maximum() > verticalScrollBar()->minimum()
            && overflowsBothAxes(plan.targetContentSize)
            && overflowsBothAxes(plan.currentContentSize);
    // FullViewportUpdate already prevents backing-store scroll reuse. With no
    // bar transition or layout flush, one queued repaint sees the final zoom.
    // On macOS our non-opaque Qt raster viewport also repaints in full.
    // Leave the native proxy and any layout transitions on the guarded path.
    const bool stableRaster = stableScrollLayout && !presentation->hdrRendererActive
            && !getCurrentFileDetails().isVectorLoaded
            && !viewport()->testAttribute(Qt::WA_OpaquePaintEvent);
    const bool suspendUpdates = paintsQtImage && !stableRaster
            && !(stableScrollLayout && viewportUpdateMode() == FullViewportUpdate);
    scrollHelper->resetRounding();
    const auto previous = std::exchange(zoomRemainder, std::nullopt);
    QScopedValueRollback<bool> commitGuard(zoomCommitInProgress, true);
    cancelPostLayoutZoomAnchor();

    // A pending pan constraint belongs to the previous interaction. It must
    // not wake up after this zoom and rewrite the newly committed position.
    constrainBoundsTimer->stop();
    verticalScrollBarGeometryTimer->stop();
    verticalScrollBarGeometryUpdatePending = false;
    if (suspendUpdates) {
        setUpdatesEnabled(false);
        viewport()->setUpdatesEnabled(false);
        horizontalScrollBar()->setUpdatesEnabled(false);
        verticalScrollBar()->setUpdatesEnabled(false);
    }

    // A high-resolution backing pixmap is a refinement, not a second zoom
    // writer. Rebase it before committing the target transform.
    expensiveScaleTimer->stop();
    if (appliedExpensiveScaleZoomLevel != 0.0)
        removeExpensiveScaling();

    zoomLevel = plan.targetZoom;
    if (getCurrentFileDetails().isPixmapLoaded) {
        setTransformScale(zoomLevel * appliedDpiAdjustment);
        updateSceneRect();
        if (!stableScrollLayout)
            settleTargetScrollAreaLayout();

        if (plan.hasAnchor && plan.requestedViewport.has_value()) {
            const QRectF targetImage = imageViewportRect();
            const QPointF targetAnchor = ZoomPolicy::projectZoomAnchorForTarget(
                    plan.oldImageViewportRect, targetImage.size(), QRectF(getUsableViewportRect()),
                    QPointF(plan.requestedViewport.value()), true);
            const QRectF targetSceneRect = loadedPixmapItem->sceneBoundingRect();
            const QPoint requested = *plan.requestedViewport;
            const bool sameBacking = targetSceneRect == plan.oldImageSceneRect
                    && !targetSceneRect.isEmpty() && !fullScreenPanPreservationActive;
            // A projected or clamped axis cannot preserve the requested point.
            // The other axis may still be freely scrollable (e.g. a panorama).
            const auto remainder = [&](const QPointF &error) {
                const auto keep = [](qreal target, int requested, qreal delta) {
                    return target == requested && qAbs(delta) <= 0.500001 ? delta : 0.0;
                };
                return QPointF(keep(targetAnchor.x(), requested.x(), error.x()),
                               keep(targetAnchor.y(), requested.y(), error.y()));
            };
            const QPointF sceneAnchor = [&]() {
                if (plan.oldImageSceneRect.isEmpty() || plan.oldImageViewportRect.isEmpty())
                    return mapViewportPointToScene(plan.oldViewportTransform, targetAnchor);

                // A normal zoom changes only the view transform, so mapping
                // through the captured transform preserves rotated/mirrored
                // scene coordinates exactly. An expensive backing replacement
                // changes the scene item's coordinate system; use normalized
                // image coordinates only in that case.
                if (targetSceneRect == plan.oldImageSceneRect) {
                    // Before inverting, undo the previous integer scrollbar rounding.
                    // An intervening pan or rotation breaks transform continuity.
                    QPointF point = targetAnchor;
                    if (sameBacking && previous && previous->requested == requested
                        && previous->committedTransform == plan.oldViewportTransform)
                        point += remainder(previous->offset);
                    return mapViewportPointToScene(plan.oldViewportTransform, point);
                }

                const QPointF uv((targetAnchor.x() - plan.oldImageViewportRect.left())
                                         / plan.oldImageViewportRect.width(),
                                 (targetAnchor.y() - plan.oldImageViewportRect.top())
                                         / plan.oldImageViewportRect.height());
                return QPointF(targetSceneRect.left() + uv.x() * targetSceneRect.width(),
                               targetSceneRect.top() + uv.y() * targetSceneRect.height());
            }();
            applyZoomAnchor(sceneAnchor, targetAnchor);
            if (sameBacking) {
                const auto committed = viewportTransform();
                zoomRemainder =
                        ZoomRemainder{ requested, committed,
                                       remainder(committed.map(sceneAnchor) - targetAnchor) };
            }
            // QAbstractScrollArea can still clamp a bar when its private
            // container materializes a newly visible cross-axis bar. Keep the
            // semantic point until that one topology transition is observed.
            if (!stableScrollLayout) {
                postLayoutZoomAnchorScene = sceneAnchor;
                postLayoutZoomAnchorViewport = targetAnchor;
                postLayoutZoomAnchorNeedsRestore = false;
            }
        } else if (!loadIsFromSessionRestore) {
            centerImage();
        }

        if (!plan.hasAnchor)
            scrollHelper->constrain();
        refreshVerticalScrollBarGeometry();
        if (postLayoutZoomAnchorScene.has_value()) {
            verticalScrollBarGeometryUpdatePending = true;
            verticalScrollBarGeometryTimer->start();
        } else {
            verticalScrollBarGeometryTimer->stop();
            verticalScrollBarGeometryUpdatePending = false;
        }
        handleSmoothScalingChange();
        if (presentation->hdrRendererActive)
            presentation->requestHDRRendererUpdate();
    }

    if (suspendUpdates) {
        setUpdatesEnabled(viewUpdatesEnabled);
        viewport()->setUpdatesEnabled(viewportUpdatesEnabled);
        horizontalScrollBar()->setUpdatesEnabled(horizontalUpdatesEnabled);
        verticalScrollBar()->setUpdatesEnabled(verticalUpdatesEnabled);
    }
    // Nested viewport resizes return early while this zoom transaction runs.
    // Its final anchor/constraint is now ready for the native image layer.
    if (fullScreenPanPreservationActive)
        presentation->synchronizeNativeImageGeometryForFullScreenTransition();
    if (paintsQtImage && (viewUpdatesEnabled || viewportUpdatesEnabled))
        viewport()->update();
}

void QVGraphicsView::zoomRelative(const qreal relativeLevel, const std::optional<QPoint> &mousePos)
{
    if (comparison) {
        comparison->relativeZoom(this, relativeLevel, mousePos);
        return;
    }
    const qreal absoluteLevel = boundedViewZoom(zoomLevel * relativeLevel);
    if (absoluteLevel == zoomLevel)
        return;
    const std::optional<QPoint> pos = !mousePos.has_value() ? std::nullopt
            : zoomToCursor && isCursorVisible               ? mousePos
                                                            : Qv::CalculateViewportCenterPos;
    zoomAbsolute(absoluteLevel, pos);
}

void QVGraphicsView::zoomAbsolute(const qreal absoluteLevel, const std::optional<QPoint> &targetPos,
                                  const bool isApplyingCalculation)
{
    presentation->cancelQtPan();
    const qreal requestedLevel = boundedViewZoom(absoluteLevel);
    const bool keepsCalculatedZoomMode = isApplyingCalculation && calculatedZoomMode.has_value()
            && Qv::calculatedZoomModeIsSticky(calculatedZoomMode.value());
    const bool shouldRestoreCalculatedZoom = !isApplyingCalculation
            && !calculatedZoomMode.has_value() && lastCalculatedZoomMode.has_value()
            && lastCalculatedZoomLevel.has_value()
            && ZoomPolicy::zoomLevelsEquivalent(requestedLevel, lastCalculatedZoomLevel.value());
    if (!keepsCalculatedZoomMode && calculatedZoomMode.has_value()) {
        calculatedZoomMode.reset();
        emit calculatedZoomModeChanged();
    }

    const bool isChanging = requestedLevel != zoomLevel;
    if (isChanging && !isApplyingCalculation) {
        if (getCurrentFileDetails().isVectorLoaded)
            setVectorInteractionPresentation(true);
        if (presentation->hdrActivationCompleted)
            presentation->hdrScrollInteractionClock.restart();
    }

    const bool requestedViewportCenter = targetPos == Qv::CalculateViewportCenterPos;
    std::optional<QPoint> pos = requestedViewportCenter
            ? std::optional<QPoint>(getUsableViewportRect().center())
            : targetPos;

    if (shouldRestoreCalculatedZoom) {
        calculatedZoomMode = lastCalculatedZoomMode;
        emit calculatedZoomModeChanged();
    }

    if (!isChanging) {
        if (requestedViewportCenter && !loadIsFromSessionRestore)
            centerImage();
        return;
    }

    commitZoomImmediately(makeZoomPlan(requestedLevel, pos));
    if (!isApplyingCalculation && presentation->hdrActivationCompleted)
        presentation->submitInteractionGeometry();
    emit zoomLevelChanged();
}

const std::optional<Qv::CalculatedZoomMode> &QVGraphicsView::getCalculatedZoomMode() const
{
    return calculatedZoomMode;
}

void QVGraphicsView::setCalculatedZoomMode(const std::optional<Qv::CalculatedZoomMode> &value,
                                           const bool isNavigating,
                                           const std::optional<QPoint> &mousePos)
{
    if (!value.has_value() || value == Qv::CalculatedZoomMode::OriginalSize) {
        lastCalculatedZoomMode.reset();
        lastCalculatedZoomLevel.reset();
    }

    if (calculatedZoomMode == value) {
        if (calculatedZoomMode.has_value())
            centerImage();
        return;
    }

    if (value == Qv::CalculatedZoomMode::OriginalSize && zoomLevel == 1 && !isNavigating
        && qvApp->getSettingsManager().getBoolean("originalsizeastoggle")) {
        setCalculatedZoomMode(defaultCalculatedZoomMode != Qv::CalculatedZoomMode::OriginalSize
                                      ? defaultCalculatedZoomMode
                                      : Qv::CalculatedZoomMode::ZoomToFit);
        return;
    }

    calculatedZoomMode = value;
    if (calculatedZoomMode == Qv::CalculatedZoomMode::OriginalSize && zoomToCursor
        && mousePos.has_value()) {
        zoomAbsolute(1.0, mousePos, true);
    } else if (calculatedZoomMode.has_value()) {
        recalculateZoom(mousePos);
    }

    emit calculatedZoomModeChanged();
}

void QVGraphicsView::setNavigationResetsZoom(const bool value)
{
    if (navigationResetsZoom == value)
        return;

    navigationResetsZoom = value;

    emit navigationResetsZoomChanged();
}

void QVGraphicsView::applyExpensiveScaling()
{
    if (!isExpensiveScalingRequested())
        return;

    // Timer and animated-frame callbacks run on the GUI thread. Keep pixel
    // resampling out of the native full-screen request/measurement/handoff;
    // the completion path schedules one refinement at the final geometry.
    if (fullScreenPanPreservationActive)
        return;

    // Calculate scaled resolution
    const QPoint scrollPosition(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const qreal dpiAdjustment = getDpiAdjustment();
    const QSizeF mappedSize = QSizeF(getCurrentFileDetails().loadedPixmapSize) * zoomLevel
            * dpiAdjustment * devicePixelRatioF();

    // Set image to scaled version
    loadedPixmapItem->setPixmap(imageCore.scaleExpensively(mappedSize));

    // Set appropriate scale factor
    qreal newTransformScale = 1.0 / devicePixelRatioF();
    if (calculatedZoomMode == Qv::CalculatedZoomMode::ZoomToFit) {
        const QSize fitViewport = getFitViewportSize(true);
        const QSizeF backingSize =
                getUnspecializedTransform().mapRect(loadedPixmapItem->boundingRect()).size();
        if (!fitViewport.isEmpty() && !backingSize.isEmpty()
            && zoomLevel
                    <= ZoomPolicy::containedFitScale(getEffectiveOriginalSize(), fitViewport)) {
            // Resampling rounds the backing dimensions to whole device
            // pixels, which can put an otherwise fitted image over the edge.
            newTransformScale = qMin(newTransformScale,
                                     ZoomPolicy::containedFitScale(backingSize, fitViewport));
        }
    }
    setTransformScale(newTransformScale);
    appliedDpiAdjustment = dpiAdjustment;
    appliedExpensiveScaleZoomLevel = zoomLevel;

    updateSceneRect(scrollPosition);
    logViewportState("expensive-scaling-applied");
}

void QVGraphicsView::removeExpensiveScaling()
{
    const bool wasExpensiveScalingApplied = appliedExpensiveScaleZoomLevel != 0.0;
    const QPoint scrollPosition(horizontalScrollBar()->value(), verticalScrollBar()->value());

    // Return to original size
    loadedPixmapItem->setPixmap(imageCore.getLoadedPixmap());
    if (getCurrentFileDetails().isVectorLoaded
        && !loadedPixmapItem->setVectorImage(imageCore.getLoadedVectorImage())) {
        qWarning() << "The validated vector document could not be attached to the scene";
    }

    updateProxyTransform();
    // Set appropriate scale factor
    const qreal dpiAdjustment = getDpiAdjustment();
    const qreal newTransformScale = zoomLevel * dpiAdjustment;
    setTransformScale(newTransformScale);
    appliedDpiAdjustment = dpiAdjustment;
    appliedExpensiveScaleZoomLevel = 0.0;
    if (wasExpensiveScalingApplied) {
        updateSceneRect(scrollPosition);
        logViewportState("expensive-scaling-removed");
    }
}

void QVGraphicsView::animatedFrameChanged(QRect rect)
{
    Q_UNUSED(rect)

    if (getLoadedMovie().currentNativeFrame()) {
        const bool sizeChanged = loadedPixmapItem->sceneBoundingRect().size()
                != QSizeF(getCurrentFileDetails().loadedPixmapSize);
        if (sizeChanged)
            presentation->prepareImageChange();
        if (sizeChanged || !presentation->hdrRendererActive) {
            loadedPixmapItem->setPixmap(imageCore.getLoadedPixmap());
            updateProxyTransform();
        }
        if (sizeChanged) {
            updateSceneRect();
            if (calculatedZoomMode)
                recalculateZoom();
        }
        if (sizeChanged) {
            presentation->configureImage(false);
            presentation->commitImageChange();
        } else {
            presentation->updateSequenceFrame();
        }
        return;
    }
    if (isExpensiveScalingRequested()) {
        applyExpensiveScaling();
    } else if (appliedExpensiveScaleZoomLevel != 0.0) {
        // A raw playback frame needs the view's zoom transform restored along with its pixmap.
        removeExpensiveScaling();
    } else {
        loadedPixmapItem->setPixmap(imageCore.getLoadedPixmap());
        updateSceneRect();
    }
}

void QVGraphicsView::recalculateZoom(const std::optional<QPoint> &zoomAnchor)
{
    if (!getCurrentFileDetails().isPixmapLoaded || !calculatedZoomMode.has_value())
        return;

    const qreal targetRatio = calculateZoomLevelForMode(calculatedZoomMode.value());
    if (targetRatio <= 0.0)
        return;

    lastCalculatedZoomMode = calculatedZoomMode;
    lastCalculatedZoomLevel = targetRatio;

    zoomAbsolute(targetRatio, zoomAnchor, true);
}

qreal QVGraphicsView::calculateZoomLevelForMode(const Qv::CalculatedZoomMode mode) const
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return 0.0;

    const QSizeF imageSize = getEffectiveOriginalSize();
    const QSize viewSize = getFitViewportSize(true);
    const QSize usableViewportSize = getFitViewportSize();
    if (viewSize.isEmpty() || imageSize.isEmpty())
        return 0.0;

    const auto windowResizeMode =
            qvApp->getSettingsManager().getEnum<Qv::WindowResizeMode>("windowresizemode");
    const bool keepSmallImageAtOneToOne = mode != Qv::CalculatedZoomMode::OriginalSize
            && ZoomPolicy::shouldDisplaySmallImageAtOneToOne(imageSize, usableViewportSize,
                                                             showSmallImagesAtOneToOne,
                                                             windowResizeMode);

    qreal targetRatio = 1.0;
    if (!keepSmallImageAtOneToOne && mode == Qv::CalculatedZoomMode::ZoomToFit) {
        targetRatio = ZoomPolicy::containedFitScale(imageSize, viewSize);
    } else if (!keepSmallImageAtOneToOne && mode == Qv::CalculatedZoomMode::FillWindow) {
        targetRatio = ZoomPolicy::fillScale(
                imageSize, usableViewportSize,
                style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this));
    }

    if (fitZoomLimit.has_value() && targetRatio > fitZoomLimit.value())
        targetRatio = fitZoomLimit.value();
    if (mode != Qv::CalculatedZoomMode::OriginalSize && targetRatio > 0
        && targetRatio < Qv::MinimumZoomLevel)
        return targetRatio;
    return ZoomPolicy::boundedZoomLevel(targetRatio);
}

std::optional<QPoint> QVGraphicsView::getCursorViewportPosition() const
{
    if (!viewport()->isVisible())
        return { };

    // The last viewport event is the authoritative position for an action
    // triggered from a menu or shortcut.  Unlike QCursor::pos(), it remains
    // deterministic for synthesized/native input and needs no global cursor
    // permission from the platform window server.
    if (lastMouseViewportPosition.has_value()
        && viewport()->rect().contains(lastMouseViewportPosition.value()))
        return lastMouseViewportPosition;

    if (!isCursorVisible)
        return { };
    const QPoint position = viewport()->mapFromGlobal(QCursor::pos());
    return viewport()->rect().contains(position) ? std::optional<QPoint>(position) : std::nullopt;
}

bool QVGraphicsView::isImageAtFit() const
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return false;

    const qreal fitLevel = calculateZoomLevelForMode(Qv::CalculatedZoomMode::ZoomToFit);
    if (qFuzzyIsNull(fitLevel) || !ZoomPolicy::zoomLevelsEquivalent(zoomLevel, fitLevel))
        return false;

    // A fit state is a geometry fact.  The target is committed synchronously,
    // so there is no intermediate displayed frame or stale virtual margin.
    // The fit target already includes the logical-pixel rounding policy.  A
    // QRect mapped through a fractional transform is one DIP wider on some
    // styles, so using its inclusive edge as a second predicate would turn a
    // valid fit into a false negative during the bar relayout turn.
    return horizontalScrollBar()->maximum() <= horizontalScrollBar()->minimum()
            && verticalScrollBar()->maximum() <= verticalScrollBar()->minimum();
}

void QVGraphicsView::toggleFitAnd100()
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return;

    const bool currentlyAtFit = isImageAtFit();
    if (currentlyAtFit) {
        // Fit -> 100% is the enlarging half of the Toggle contract, so use
        // the cursor just like Zoom In.  The reverse 100% -> fit path below
        // is the shrinking half and is centered in the usable viewport.
        const std::optional<QPoint> cursorPosition = getCursorViewportPosition();
        zoomAbsolute(1.0,
                     cursorPosition.has_value()
                             ? cursorPosition
                             : std::optional<QPoint>(Qv::CalculateViewportCenterPos));
        return;
    }

    const qreal fitLevel = calculateZoomLevelForMode(Qv::CalculatedZoomMode::ZoomToFit);
    if (qFuzzyIsNull(fitLevel))
        return;

    if (calculatedZoomMode != Qv::CalculatedZoomMode::ZoomToFit) {
        calculatedZoomMode = Qv::CalculatedZoomMode::ZoomToFit;
        emit calculatedZoomModeChanged();
    }

    // If fitting increases the current frame, preserve the cursor anchor.  A
    // fit that shrinks the frame is centered instead.
    const bool zoomingIn =
            fitLevel > zoomLevel && !ZoomPolicy::zoomLevelsEquivalent(fitLevel, zoomLevel);
    const std::optional<QPoint> anchor = zoomingIn
            ? getCursorViewportPosition()
            : std::optional<QPoint>(Qv::CalculateViewportCenterPos);
    recalculateZoom(anchor.has_value() ? anchor
                                       : std::optional<QPoint>(Qv::CalculateViewportCenterPos));
}

void QVGraphicsView::centerImage()
{
    cancelPostLayoutZoomAnchor();
    logViewportState("center-before");
    const QRect viewRect = getUsableViewportRect();
    const QRect contentRect = getDisplayedContentRect();
    const int hOffset = isRightToLeft() ? horizontalScrollBar()->minimum()
                    + horizontalScrollBar()->maximum() - contentRect.left()
                                        : contentRect.left();
    const int vOffset = contentRect.top() - viewRect.top();
    const int hOverflow = contentRect.width() - viewRect.width();
    const int vOverflow = contentRect.height() - viewRect.height();

    horizontalScrollBar()->setValue(hOffset + (hOverflow / (isRightToLeft() ? -2 : 2)));
    verticalScrollBar()->setValue(vOffset + (vOverflow / 2));

    logViewportState("center-after");
}

void QVGraphicsView::holdThumbnailCursor(const bool hold)
{
    if (thumbnailHoldsCursor == hold)
        return;
    thumbnailHoldsCursor = hold;
    setCursorVisible(true);
}

void QVGraphicsView::setCursorVisible(const bool visible)
{
    const bool autoHideCursor =
            isCursorAutoHideFullscreenEnabled && window()->isFullScreen() && !thumbnailHoldsCursor;
    if (visible) {
        if (autoHideCursor && pressedMouseButton == Qt::NoButton)
            hideCursorTimer->start();
        else
            hideCursorTimer->stop();

        if (isCursorVisible)
            return;

        window()->setCursor(Qt::ArrowCursor);
        viewport()->setCursor(Qt::ArrowCursor);
        isCursorVisible = true;
    } else {
        if (!isCursorVisible)
            return;

        window()->setCursor(Qt::BlankCursor);
        viewport()->setCursor(Qt::BlankCursor);
        isCursorVisible = false;
    }
}

const QJsonObject QVGraphicsView::getSessionState() const
{
    QJsonObject state;

    const QTransform transform = getUnspecializedTransform();
    const QJsonArray transformValues{ static_cast<int>(transform.m11()),
                                      static_cast<int>(transform.m22()),
                                      static_cast<int>(transform.m21()),
                                      static_cast<int>(transform.m12()) };
    state["transform"] = transformValues;

    state["zoomLevel"] = zoomLevel;

    state["hScroll"] = horizontalScrollBar()->value();
    state["vScroll"] = verticalScrollBar()->value();

    state["navResetsZoom"] = navigationResetsZoom;

    if (calculatedZoomMode.has_value())
        state["calcZoomMode"] = static_cast<int>(calculatedZoomMode.value());

    return state;
}

void QVGraphicsView::loadSessionState(const QJsonObject &state)
{
    lastCalculatedZoomMode.reset();
    lastCalculatedZoomLevel.reset();

    const QJsonArray transformValues = state["transform"].toArray();
    const QTransform transform{ static_cast<double>(transformValues.at(0).toInt()),
                                static_cast<double>(transformValues.at(3).toInt()),
                                static_cast<double>(transformValues.at(2).toInt()),
                                static_cast<double>(transformValues.at(1).toInt()),
                                0,
                                0 };
    setTransform(transform);

    const qreal savedZoom = state["zoomLevel"].toDouble();
    if (getCurrentFileDetails().isPixmapLoaded) {
        // The saved transform contains only orientation. A loaded view needs its
        // scale and scroll geometry rebuilt even when the recorded zoom is equal.
        const qreal targetZoom = boundedViewZoom(savedZoom);
        const bool zoomChanged = targetZoom != zoomLevel;
        commitZoomImmediately(makeZoomPlan(targetZoom, std::nullopt));
        if (zoomChanged)
            emit zoomLevelChanged();
    } else if (savedZoom >= 1.0 / std::numeric_limits<int>::max()
               && savedZoom < Qv::MinimumZoomLevel) {
        // The file has not loaded yet, so the viewport cannot recover its fit scale.
        // Keep a saved scale that could fit an image in Qt's integer size range.
        if (zoomLevel != savedZoom) {
            zoomLevel = savedZoom;
            emit zoomLevelChanged();
        }
    } else {
        zoomAbsolute(savedZoom);
    }

    horizontalScrollBar()->setValue(state["hScroll"].toInt());
    verticalScrollBar()->setValue(state["vScroll"].toInt());

    setNavigationResetsZoom(state["navResetsZoom"].toBool());

    calculatedZoomMode = state.contains("calcZoomMode")
            ? std::optional(static_cast<Qv::CalculatedZoomMode>(state["calcZoomMode"].toInt()))
            : std::nullopt;
    if (calculatedZoomMode.has_value()
        && Qv::calculatedZoomModeIsSticky(calculatedZoomMode.value())) {
        lastCalculatedZoomMode = calculatedZoomMode;
        lastCalculatedZoomLevel = zoomLevel;
    }
    emit calculatedZoomModeChanged();
}

void QVGraphicsView::setLoadIsFromSessionRestore(const bool value)
{
    loadIsFromSessionRestore = value;
}

void QVGraphicsView::goToFile(const Qv::GoToFileMode mode, const int index,
                              FileNavigation::Origin origin)
{
    if (comparison)
        return;

    imageCore.goToFile(mode, index, origin);
}

void QVGraphicsView::fitOrConstrainImage()
{
    QScopedValueRollback<bool> internalUpdateGuard(fullScreenPanInternalUpdate, true);
    // The explicit scene rect is also the scrollable range. Its titlebar
    // compensation depends on the current native contentLayoutRect, which
    // changes at the full-screen boundary even when the zoom transform does
    // not. Rebase it before every viewport fit/constraint pass so a padding
    // row from the previous window mode can never remain scrollable.
    updateSceneRect({ }, true);

    if (calculatedZoomMode.has_value())
        recalculateZoom();
    else
        scrollHelper->constrain();

    restoreFullScreenPanPreservation();
}

void QVGraphicsView::beginFullScreenPanPreservation()
{
    expensiveScaleTimer->stop();
    // A delayed constraint can otherwise write an old scroll value after the
    // transition has already established its new range.
    constrainBoundsTimer->stop();

    // MainWindow starts preservation before asking Qt/AppKit to change the
    // window state. The native will-enter/will-exit observer also calls this
    // method; that second call must not recapture an already-changing bar
    // value and erase the edge captured at the request boundary.
    if (fullScreenPanPreservationActive)
        return;

    fullScreenPanPreservationActive = true;
    fullScreenHorizontalPanEdge = ScrollEdge::None;
    fullScreenVerticalPanEdge = ScrollEdge::None;
    fullScreenPanAnchorScene.reset();

    if (calculatedZoomMode.has_value())
        return;

    captureFullScreenPanEdges();
    captureFullScreenPanAnchor();
}

void QVGraphicsView::refreshFullScreenPanPreservation()
{
    expensiveScaleTimer->stop();
    constrainBoundsTimer->stop();

    // Unlike begin(), this method is called at the exit request boundary. The
    // user may have dragged to a new edge while already in full screen, so the
    // current bars are the authoritative state even when preservation is
    // already active for the entry/exit animation.
    fullScreenPanPreservationActive = true;
    fullScreenHorizontalPanEdge = ScrollEdge::None;
    fullScreenVerticalPanEdge = ScrollEdge::None;
    fullScreenPanAnchorScene.reset();
    if (!calculatedZoomMode.has_value()) {
        captureFullScreenPanEdges();
        captureFullScreenPanAnchor();
    }
}

void QVGraphicsView::endFullScreenPanPreservation()
{
    const bool wasActive = fullScreenPanPreservationActive;
    constrainBoundsTimer->stop();
    restoreFullScreenPanPreservation();
    fullScreenPanPreservationActive = false;
    fullScreenHorizontalPanEdge = ScrollEdge::None;
    fullScreenVerticalPanEdge = ScrollEdge::None;
    fullScreenPanAnchorScene.reset();
    // Single-shot restart coalesces all intermediate sizes. Idempotent cancel
    // calls must not restart the delay or produce another full-image resize.
    if (wasActive && isExpensiveScalingRequested())
        expensiveScaleTimer->start(50);
}

void QVGraphicsView::restoreFullScreenPanPreservation()
{
    if (!fullScreenPanPreservationActive || calculatedZoomMode.has_value())
        return;

    QScopedValueRollback<bool> internalUpdateGuard(fullScreenPanInternalUpdate, true);

    const bool restoreHorizontalAnchor = fullScreenHorizontalPanEdge == ScrollEdge::None;
    const bool restoreVerticalAnchor = fullScreenVerticalPanEdge == ScrollEdge::None;

    if (fullScreenHorizontalPanEdge == ScrollEdge::Minimum)
        horizontalScrollBar()->setValue(horizontalScrollBar()->minimum());
    else if (fullScreenHorizontalPanEdge == ScrollEdge::Maximum)
        horizontalScrollBar()->setValue(horizontalScrollBar()->maximum());

    if (fullScreenVerticalPanEdge == ScrollEdge::Minimum)
        verticalScrollBar()->setValue(verticalScrollBar()->minimum());
    else if (fullScreenVerticalPanEdge == ScrollEdge::Maximum)
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());

    if (!fullScreenPanAnchorScene.has_value()
        || (!restoreHorizontalAnchor && !restoreVerticalAnchor))
        return;

    const QPoint anchorViewportPosition = getUsableViewportRect().center();
    const QPoint mappedAnchorPosition = mapFromScene(fullScreenPanAnchorScene.value());
    if (restoreHorizontalAnchor) {
        const int delta = (mappedAnchorPosition.x() - anchorViewportPosition.x()) * getRtlFlip();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() + delta);
    }
    if (restoreVerticalAnchor) {
        const int delta = mappedAnchorPosition.y() - anchorViewportPosition.y();
        verticalScrollBar()->setValue(verticalScrollBar()->value() + delta);
    }
}

bool QVGraphicsView::isSmoothScalingRequested() const
{
    return smoothScalingMode != Qv::SmoothScalingMode::Disabled
            && (!smoothScalingLimit.has_value() || zoomLevel < smoothScalingLimit.value());
}

bool QVGraphicsView::isExpensiveScalingRequested() const
{
    const auto &details = getCurrentFileDetails();
    if (details.isNativeHDRLoaded || details.isNativeSDRLoaded || details.isVectorLoaded
        || (details.isMovieLoaded && getLoadedMovie().state() == QVMovie::Running)
        || !details.isPixmapLoaded || !isSmoothScalingRequested())
        return false;
    // A bilinear paint samples at most two source pixels per axis. Reuse the
    // area resampler after deep reductions of static Qt-backed images.
    const bool deepMinification = zoomLevel * getDpiAdjustment() * devicePixelRatioF() < 0.5;
    if (smoothScalingMode != Qv::SmoothScalingMode::Expensive
        && (!deepMinification || details.isMovieLoaded))
        return false;

    // Don't go over the maximum scaling size (a small tolerance is added to cover rounding errors)
    const QSize contentSize = getContentRect().size();
    const QSize maxSize =
            getUsableViewportRect(true).size() * (expensiveScalingAboveWindowSize ? 3 : 1)
            + QSize(2, 2);
    return contentSize.width() <= maxSize.width() && contentSize.height() <= maxSize.height();
}

QSizeF QVGraphicsView::getEffectiveOriginalSize() const
{
    return getUnspecializedTransform()
                   .mapRect(QRectF(QPoint(), getCurrentFileDetails().loadedPixmapSize))
                   .size()
            * getDpiAdjustment();
}

LogicalPixelFitter QVGraphicsView::getPixelFitter() const
{
    return viewportFitter(devicePixelRatioF(),
                          getMainWindow()->getViewportPosition(comparison ? this : nullptr));
}

void QVGraphicsView::matchContentCenter(const QRect target)
{
    const QPointF delta = QRectF(getDisplayedContentRect()).center() - QRectF(target).center();
    scrollHelper->move(QPointF(delta.x() * getRtlFlip(), delta.y()), ScrollHelper::Motion::Layout);
}

std::optional<Qv::GoToFileMode> QVGraphicsView::getNavigationRegion(const QPoint mousePos) const
{
    if (comparison)
        return { };
    const int regionWidth = qMin(width() / 3, 150);
    const int regionMinY = height() / 4;
    const int regionMaxY = regionMinY + (height() / 2);
    if (mousePos.y() >= regionMinY && mousePos.y() < regionMaxY) {
        if (mousePos.x() < regionWidth)
            return isRightToLeft() ? Qv::GoToFileMode::Next : Qv::GoToFileMode::Previous;
        if (mousePos.x() >= width() - regionWidth)
            return isRightToLeft() ? Qv::GoToFileMode::Previous : Qv::GoToFileMode::Next;
    }
    return { };
}

QRect QVGraphicsView::getContentRect() const
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return { };

    return getContentRectForZoomLevel(zoomLevel, getPixelFitter());
}

QRect QVGraphicsView::getContentRectForZoomLevel(const qreal level,
                                                 const LogicalPixelFitter &fitter) const
{
    if (!getCurrentFileDetails().isPixmapLoaded)
        return { };

    // Avoid using loadedPixmapItem and the active transform because the pixmap may have expensive
    // scaling applied which introduces a rounding error to begin with, and even worse, the error
    // will be magnified if we're in the the process of zooming in and haven't re-applied the
    // expensive scaling yet. If that's the case, callers need to know what the content rect will be
    // once the dust settles rather than what's being temporarily displayed.
    const QSizeF pixmapSize = getCurrentFileDetails().loadedPixmapSize;
    const QRectF pixmapBoundingRect = QRectF(QPoint(), pixmapSize);
    const qreal pixmapScale = level * appliedDpiAdjustment;
    const QTransform pixmapTransform = normalizeTransformOrigin(
            getUnspecializedTransform().scale(pixmapScale, pixmapScale), pixmapSize);
    const QRectF contentRect = pixmapTransform.mapRect(pixmapBoundingRect);
    return QRect(contentRect.topLeft().toPoint(), fitter.snapSize(contentRect.size()));
}

QRect QVGraphicsView::getDisplayedContentRect() const
{
    return getContentRect();
}

QPoint QVGraphicsView::zoomAnchorViewportPoint(const QPoint &requestedPoint) const
{
    const QRect imageViewportRect =
            mapFromScene(loadedPixmapItem->sceneBoundingRect()).boundingRect();
    const QPointF projected =
            ZoomPolicy::projectZoomAnchor(QRectF(imageViewportRect), requestedPoint);
    return QPoint(qRound(projected.x()), qRound(projected.y()));
}

QRect QVGraphicsView::getUsableViewportRect(const bool addOverscan) const
{
    QRect rect = viewport()->rect();
    rect.setTop(getMainWindow()->getViewportPosition(comparison ? this : nullptr).obscuredHeight);
    if (addOverscan)
        rect.adjust(-fitOverscan, -fitOverscan, fitOverscan, fitOverscan);
    return rect;
}

QSize QVGraphicsView::getFitViewportSize(const bool addOverscan) const
{
    // QAbstractScrollArea::maximumViewportSize() is the documented viewport
    // size for an empty scrollbar range.  ZoomToFit necessarily ends with an
    // empty range, so using the current viewport here would make a visible
    // AsNeeded bar part of the target calculation and change the target again
    // when that same bar disappears near the end of the animation.
    QSize size = maximumViewportSize();
    if (const MainWindow *mainWindow = getMainWindow())
        size.rheight() = qMax(0,
                              size.height()
                                      - mainWindow->getViewportPosition(comparison ? this : nullptr)
                                                .obscuredHeight);
    if (addOverscan)
        size += QSize(fitOverscan * 2, fitOverscan * 2);
    return size;
}

void QVGraphicsView::setTransformScale(const qreal value)
{
    setTransformWithNormalization(getUnspecializedTransform().scale(value, value));
}

void QVGraphicsView::setTransformWithNormalization(const QTransform &matrix)
{
    presentation->cancelQtPan();
    setTransform(normalizeTransformOrigin(matrix, imageSceneRect().size()));
    if (!panOffset().isNull())
        updatePanOffset();
}

void QVGraphicsView::logViewportState(const char *phase) const
{
    if (!qEnvironmentVariableIsSet("FOVELLE_DIAGNOSTIC_LOG"))
        return;

    qInfo().noquote() << "FOVELLE_VIEW"
                      << "phase=" << phase << "zoom=" << zoomLevel << "sceneRect=" << sceneRect()
                      << "itemRect="
                      << ((getCurrentFileDetails().isNativeHDRLoaded
                           || getCurrentFileDetails().isNativeSDRLoaded)
                                  ? QRectF(QPointF(), getCurrentFileDetails().loadedPixmapSize)
                                  : loadedPixmapItem->sceneBoundingRect())
                      << "contentRect=" << getContentRect() << "viewportRect=" << viewport()->rect()
                      << "usableViewportRect=" << getUsableViewportRect()
                      << "panAnchorScene=" << mapToScene(getUsableViewportRect().center())
                      << "sceneOriginInViewport=" << mapFromScene(QPointF(0, 0))
                      << "viewportOriginInScene=" << mapToScene(QPoint(0, 0))
                      << "transform=" << transform() << "hbar=" << horizontalScrollBar()->value()
                      << horizontalScrollBar()->minimum() << horizontalScrollBar()->maximum()
                      << "vbar=" << verticalScrollBar()->value() << verticalScrollBar()->minimum()
                      << verticalScrollBar()->maximum();
}

QPolygonF QVGraphicsView::getHDRViewportCorners() const
{
    const QSize sourceSize = getCurrentFileDetails().loadedPixmapSize;
    if (sourceSize.isEmpty() || viewport()->size().isEmpty())
        return { };

    const QPolygonF sourceCorners{ QPointF(0.0, 0.0), QPointF(sourceSize.width(), 0.0),
                                   QPointF(sourceSize.width(), sourceSize.height()),
                                   QPointF(0.0, sourceSize.height()) };
    return viewportTransform().map(sourceCorners).translated(panOffset());
}

QTransform QVGraphicsView::getUnspecializedTransform() const
{
    // Returns a transform that represents the currently applied mirroring, flipping, and rotation
    // (only in increments of 90 degrees) operations, but with no scaling or translation.
    const QTransform t = transform();
    if (t.type() == QTransform::TxRotate)
        return { 0, t.m12() < 0 ? -1.0 : 1.0, t.m21() < 0 ? -1.0 : 1.0, 0, 0, 0 };
    else
        return { t.m11() < 0 ? -1.0 : 1.0, 0, 0, t.m22() < 0 ? -1.0 : 1.0, 0, 0 };
}

QTransform QVGraphicsView::normalizeTransformOrigin(const QTransform &matrix,
                                                    const QSizeF &pixmapSize) const
{
    // This applies translation to compensate for mirroring, flipping, and rotation to ensure that
    // a pixmap will have its resulting top left at 0, 0. In theory this shouldn't matter, but it
    // works around a glitch where Qt sometimes won't paint the last pixel on the right of the
    // viewport if an image is rotated 90 degrees and just touching the right edge.
    const int horizontalFactor = matrix.m11() < 0 ? -1 * getRtlFlip() : matrix.m12() < 0 ? -1 : 0;
    const int verticalFactor = matrix.m22() < 0 ? -1 : matrix.m21() < 0 ? -1 * getRtlFlip() : 0;
    QTransform t{ matrix.m11(), matrix.m12(), matrix.m21(), matrix.m22(), 0, 0 };
    return t.translate(pixmapSize.width() * horizontalFactor, pixmapSize.height() * verticalFactor);
}

qreal QVGraphicsView::getDpiAdjustment() const
{
    // Although inverting this potentially introduces a rounding error, it is inevitable. For
    // example with 1:1 pixel sizing @ 100% zoom, the transform's scale must be set to the
    // inverted value. Pre-inverting it here helps keep things consistent, e.g. so that the
    // content rect calculation has the same error that will happen during painting.
    return useOneToOnePixelSizing ? 1.0 / devicePixelRatioF() : 1.0;
}

void QVGraphicsView::handleDpiAdjustmentChange()
{
    if (appliedDpiAdjustment == getDpiAdjustment())
        return;

    removeExpensiveScaling();

    fitOrConstrainImage();

    expensiveScaleTimer->start();
}

void QVGraphicsView::handleSmoothScalingChange()
{
    loadedPixmapItem->setTransformationMode(isSmoothScalingRequested() ? Qt::SmoothTransformation
                                                                       : Qt::FastTransformation);

    if (isExpensiveScalingRequested())
        expensiveScaleTimer->start();
    else if (appliedExpensiveScaleZoomLevel != 0.0)
        removeExpensiveScaling();
    presentation->requestHDRRendererUpdate();
}

int QVGraphicsView::getRtlFlip() const
{
    return isRightToLeft() ? -1 : 1;
}

bool QVGraphicsView::handleNativeGestureEvent(QNativeGestureEvent *event)
{
    auto *target = comparison ? comparison->gestureTarget(this, event->gestureType()) : this;
    if (!target) {
        event->accept();
        return true;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint position = target == this
            ? event->position().toPoint()
            : target->viewport()->mapFromGlobal(event->globalPosition().toPoint());
#else
    const QPoint position = target == this ? event->localPos().toPoint()
                                           : target->viewport()->mapFromGlobal(event->globalPos());
#endif
    return target->processNativeGesture(event, position);
}

bool QVGraphicsView::processNativeGesture(QNativeGestureEvent *event, const QPoint &position)
{
    // Only direct manipulation uses the screen phase. Wheel packets have
    // their own clock and comparison panes must still move as one.
    const bool direct = !comparison
            && (event->gestureType() == Qt::ZoomNativeGesture
                || event->gestureType() == Qt::PanNativeGesture);
    QScopedValueRollback<bool> gesture(presentation->directGesture, direct);
    if (isVisible() && qApp->platformName() == "cocoa"
        && (event->gestureType() == Qt::BeginNativeGesture
            || event->gestureType() == Qt::ZoomNativeGesture
            || event->gestureType() == Qt::PanNativeGesture))
        CocoaPanClock::forWindow(window())->sustain();
    switch (event->gestureType()) {
    case Qt::BeginNativeGesture:
        zoomRemainder.reset();
        if (getCurrentFileDetails().isVectorLoaded)
            setVectorInteractionPresentation(true);
        break;
    case Qt::EndNativeGesture:
        zoomRemainder.reset();
        presentation->resumeProxyAfterPinch();
        vectorRefineTimer->stop();
        setVectorInteractionPresentation(false);
        scheduleAfterInput(constrainBoundsTimer, lastConstraintRequest);
        break;
    case Qt::ZoomNativeGesture: {
        if (getCurrentFileDetails().isPixmapLoaded) {
            const qreal relativeFactor = ViewportInput::nativeGestureZoomFactor(event->value());
            if (!qFuzzyCompare(relativeFactor, 1.0)) {
                imageCore.noteViewportMotion();
                if (comparison) {
                    comparison->relativeZoom(this, relativeFactor, position);
                } else {
                    presentation->pauseProxyForPinch();
                    zoomAbsolute(zoomLevel * relativeFactor, position);
                }
            }
        }
        break;
    }
    case Qt::PanNativeGesture: {
        if (getCurrentFileDetails().isPixmapLoaded && !event->delta().isNull()) {
            panFromInput(
                    ViewportInput::nativeGesturePanScrollDelta(event->delta(), isRightToLeft()));
            scheduleAfterInput(constrainBoundsTimer, lastConstraintRequest);
        }
        break;
    }
    case Qt::SwipeNativeGesture:
        if (event->value() != 0 && event->value() != 180)
            return false;
        goToFile((event->value() == 180) != isRightToLeft() ? Qv::GoToFileMode::Next
                                                            : Qv::GoToFileMode::Previous);
        break;
    default:
        return false;
    }

    event->accept();
    return true;
}

void QVGraphicsView::cancelTurboNav()
{
    if (!turboNavMode.has_value())
        return;

    const ActionManager &actionManager = qvApp->getActionManager();
    turboNavMode = { };
    actionManager.setActionShortcuts("previousfile", navPrevShortcuts);
    actionManager.setActionShortcuts("nextfile", navNextShortcuts);
    actionManager.setActionShortcuts("randomfile", navRandomShortcuts);
    navPrevShortcuts = { };
    navNextShortcuts = { };
    navRandomShortcuts = { };
}

MainWindow *QVGraphicsView::getMainWindow() const
{
    return qobject_cast<MainWindow *>(window());
}

void QVGraphicsView::scheduleVerticalScrollBarGeometry()
{
    if (verticalScrollBarGeometryUpdatePending)
        return;

    verticalScrollBarGeometryUpdatePending = true;
    verticalScrollBarGeometryTimer->start();
}

void QVGraphicsView::refreshVerticalScrollBarGeometry()
{
    if (isUpdatingVerticalScrollBarGeometry || !verticalScrollBar())
        return;

    // QAbstractScrollArea lays out the QScrollBar inside a private container.
    // Its layout knows about the viewport but not Fovelle's macOS full-size
    // titlebar overlap. Move that container's top edge after Qt lays it out;
    // the bottom edge remains owned by Qt so horizontal-bar corner handling is
    // unchanged. On Qt versions without a separate container, adjust the bar
    // itself instead.
    QWidget *barGeometryWidget = verticalScrollBar()->parentWidget();
    if (!barGeometryWidget || barGeometryWidget == this || barGeometryWidget == viewport())
        barGeometryWidget = verticalScrollBar();

    const auto *mainWindow = getMainWindow();
    const int obscuredHeight = mainWindow
            ? mainWindow->getViewportPosition(comparison ? this : nullptr).obscuredHeight
            : 0;
    // Qt's page step uses the full viewport, including the covered titlebar.
    verticalScrollBar()->setPageStep(qMax(0, viewport()->height() - obscuredHeight));

    const QRect geometry = barGeometryWidget->geometry();
    if (geometry.width() <= 0 || geometry.height() <= 0)
        return;
    const int adjustedTop = qMin(obscuredHeight, geometry.bottom() + 1);
    if (geometry.top() == adjustedTop)
        return;

    QScopedValueRollback<bool> updateGuard(isUpdatingVerticalScrollBarGeometry, true);
    QRect adjustedGeometry = geometry;
    adjustedGeometry.setTop(adjustedTop);
    barGeometryWidget->setGeometry(adjustedGeometry);
}

QVGraphicsView::ScrollEdge QVGraphicsView::getScrollEdge(const QScrollBar *scrollBar) const
{
    if (scrollBar->minimum() >= scrollBar->maximum())
        return ScrollEdge::None;
    if (scrollBar->value() == scrollBar->minimum())
        return ScrollEdge::Minimum;
    if (scrollBar->value() == scrollBar->maximum())
        return ScrollEdge::Maximum;
    return ScrollEdge::None;
}

void QVGraphicsView::captureFullScreenPanEdges()
{
    fullScreenHorizontalPanEdge = getScrollEdge(horizontalScrollBar());
    fullScreenVerticalPanEdge = getScrollEdge(verticalScrollBar());
}

void QVGraphicsView::captureFullScreenPanAnchor()
{
    const QRect usableViewport = getUsableViewportRect();
    if (!getCurrentFileDetails().isPixmapLoaded || usableViewport.isEmpty())
        return;

    fullScreenPanAnchorScene = mapToScene(usableViewport.center());
}

void QVGraphicsView::captureFullScreenPanState()
{
    fullScreenHorizontalPanEdge = ScrollEdge::None;
    fullScreenVerticalPanEdge = ScrollEdge::None;
    fullScreenPanAnchorScene.reset();
    captureFullScreenPanEdges();
    captureFullScreenPanAnchor();
}

void QVGraphicsView::updateSceneRect(const std::optional<QPoint> &restoreScrollPosition,
                                     const bool preserveScrollEdges)
{
    if (isUpdatingSceneRect)
        return;

    const auto &fileDetails = getCurrentFileDetails();
    if (!fileDetails.isPixmapLoaded || fileDetails.loadedPixmapSize.isEmpty()) {
        // A null view scene rect falls back to QGraphicsScene's historical bounds.
        constexpr qreal emptyExtent = 1.0 / Qv::MaximumZoomLevel;
        setSceneRect(QRectF(0, 0, emptyExtent, emptyExtent));
        refreshVerticalScrollBarGeometry();
        return;
    }

    // The pixmap can be temporarily rendered at a higher backing resolution
    // while the view transform is reduced by the matching factor. The scene
    // rectangle must follow that backing pixmap, otherwise QGraphicsView
    // centers the smaller logical scene while painting the larger item.
    const bool preserveViewport =
            restoreScrollPosition.has_value() || (sceneRect().isValid() && !sceneRect().isEmpty());
    const bool preserveManualPanEdges = preserveScrollEdges && !restoreScrollPosition.has_value()
            && !calculatedZoomMode.has_value();
    const QPoint scrollPosition = restoreScrollPosition.value_or(
            QPoint(horizontalScrollBar()->value(), verticalScrollBar()->value()));
    const int horizontalValue = scrollPosition.x();
    const int verticalValue = scrollPosition.y();
    const ScrollEdge horizontalPanEdge = fullScreenHorizontalPanEdge != ScrollEdge::None
            ? fullScreenHorizontalPanEdge
            : preserveManualPanEdges ? getScrollEdge(horizontalScrollBar())
                                     : ScrollEdge::None;
    const ScrollEdge verticalPanEdge = fullScreenVerticalPanEdge != ScrollEdge::None
            ? fullScreenVerticalPanEdge
            : preserveManualPanEdges ? getScrollEdge(verticalScrollBar())
                                     : ScrollEdge::None;
    const QRectF desiredSceneRect = getSceneRectForViewport();
    QScopedValueRollback<bool> sceneRectUpdateGuard(isUpdatingSceneRect, true);
    if (sceneRect() != desiredSceneRect)
        setSceneRect(desiredSceneRect);
    // setSceneRect() resets the bars while it recalculates their ranges.
    // Restore the visual viewport before the next paint; Qt clamps values if
    // the new range is genuinely smaller. During a native fullscreen transition,
    // restore the scene anchor here instead of replaying the old integer value;
    // deferring this to a queued callback would expose an observable frame at the
    // origin during zooming or fullscreen exit.
    const bool restoreFullScreenPanAnchor = preserveViewport && fullScreenPanPreservationActive
            && fullScreenPanAnchorScene.has_value() && !calculatedZoomMode.has_value();
    if (restoreFullScreenPanAnchor)
        restoreFullScreenPanPreservation();

    if (preserveViewport && !restoreFullScreenPanAnchor) {
        if (preserveManualPanEdges && horizontalPanEdge != ScrollEdge::None) {
            horizontalScrollBar()->setValue(horizontalPanEdge == ScrollEdge::Minimum
                                                    ? horizontalScrollBar()->minimum()
                                                    : horizontalScrollBar()->maximum());
        } else {
            horizontalScrollBar()->setValue(horizontalValue);
        }

        if (preserveManualPanEdges && verticalPanEdge != ScrollEdge::None) {
            verticalScrollBar()->setValue(verticalPanEdge == ScrollEdge::Minimum
                                                  ? verticalScrollBar()->minimum()
                                                  : verticalScrollBar()->maximum());
        } else {
            verticalScrollBar()->setValue(verticalValue);
        }
        logViewportState("scene-rect-viewport-restored");
    }
    refreshVerticalScrollBarGeometry();
}

QRectF QVGraphicsView::imageSceneRect() const
{
    const auto &details = getCurrentFileDetails();
    if (details.isNativeHDRLoaded || details.isNativeSDRLoaded)
        return QRectF(QPointF(), details.loadedPixmapSize);
    return loadedPixmapItem->boundingRect();
}

QRectF QVGraphicsView::getSceneRectForViewport() const
{
    const QRectF sceneRect = imageSceneRect();

    const MainWindow *mainWindow = getMainWindow();
    const int obscuredHeight = mainWindow
            ? mainWindow->getViewportPosition(comparison ? this : nullptr).obscuredHeight
            : 0;
    const QTransform displayTransform = transform();
    return ViewportLayout::sceneRect(
            sceneRect, displayTransform, maximumViewportSize(), obscuredHeight,
            style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this),
            horizontalScrollBarPolicy() == Qt::ScrollBarAsNeeded,
            verticalScrollBarPolicy() == Qt::ScrollBarAsNeeded);
}

void QVGraphicsView::applyScrollBarTheme(const Qv::Theme theme)
{
    const Qv::Theme resolvedTheme = QVCocoaFunctions::resolvedTheme(theme);
    const QString style = scrollBarStyleSheet(resolvedTheme);
    for (QScrollBar *scrollBar : { horizontalScrollBar(), verticalScrollBar() }) {
        scrollBar->setStyleSheet(style);
        scrollBar->setProperty("scrollBarTheme", static_cast<int>(resolvedTheme));
    }
}

void QVGraphicsView::settingsUpdated(const bool isInitialLoad)
{
    auto &settingsManager = qvApp->getSettingsManager();

    horizontalScrollBar()->setAccessibleName(tr("Horizontal scroll bar"));
    verticalScrollBar()->setAccessibleName(tr("Vertical scroll bar"));

    const Qv::Theme theme = settingsManager.getEnum<Qv::Theme>("theme");
    const Qv::Theme resolvedTheme = QVCocoaFunctions::resolvedTheme(theme);
    viewportBackgroundBrush = QBrush(Qv::viewportBackgroundColor(resolvedTheme));
    checkerboardBackground = settingsManager.getBoolean("checkerboardbackground");
    if (presentation->renderer)
        presentation->renderer->setCheckerboardBackground(checkerboardBackground);
    if (checkerboardBackground) {
        constexpr int checkerSize = 16;
        constexpr int tileSize = checkerSize * 2;
        const qreal dpr = qMax<qreal>(1.0, viewport()->devicePixelRatioF());
        QPixmap checkerboardTile(qRound(tileSize * dpr), qRound(tileSize * dpr));
        checkerboardTile.setDevicePixelRatio(dpr);
        checkerboardTile.fill(QColorConstants::White);
        QPainter tilePainter(&checkerboardTile);
        tilePainter.fillRect(0, 0, checkerSize, checkerSize, QColor(204, 204, 204));
        tilePainter.fillRect(checkerSize, checkerSize, checkerSize, checkerSize,
                             QColor(204, 204, 204));
        checkerboardBackgroundBrush = QBrush(checkerboardTile);
    }
    loadedPixmapItem->setVectorBackgroundBrush(checkerboardBackground ? checkerboardBackgroundBrush
                                                                      : viewportBackgroundBrush);
    viewport()->update();
    applyScrollBarTheme(resolvedTheme);
    presentation->applyHDRViewportBackground(theme);

    if (isInitialLoad
        || globalNavigationResetsZoom != settingsManager.getBoolean("navresetszoom")) {
        // nav resets zoom
        globalNavigationResetsZoom = settingsManager.getBoolean("navresetszoom");
        setNavigationResetsZoom(globalNavigationResetsZoom);
    }

    // smooth scaling
    smoothScalingMode = settingsManager.getEnum<Qv::SmoothScalingMode>("smoothscalingmode");

    // scaling two
    expensiveScalingAboveWindowSize = settingsManager.getBoolean("scalingtwoenabled");

    // smooth scaling limit
    smoothScalingLimit = settingsManager.getBoolean("smoothscalinglimitenabled")
            ? std::optional(settingsManager.getInteger("smoothscalinglimitpercent") / 100.0)
            : std::nullopt;

    // calculated zoom mode
    defaultCalculatedZoomMode =
            settingsManager.getEnum<Qv::CalculatedZoomMode>("calculatedzoommode");

    // scale factor
    zoomMultiplier = 1.0 + (settingsManager.getInteger("scalefactor") / 100.0);

    // fit zoom limit
    fitZoomLimit = settingsManager.getBoolean("fitzoomlimitenabled")
            ? std::optional(settingsManager.getInteger("fitzoomlimitpercent") / 100.0)
            : std::nullopt;

    // fit overscan
    fitOverscan = settingsManager.getInteger("fitoverscan");

    // cursor zoom
    zoomToCursor = settingsManager.getBoolean("cursorzoom");

    // one-to-one pixel sizing
    useOneToOnePixelSizing = settingsManager.getBoolean("onetoonepixelsizing");

    // small images at one-to-one
    showSmallImagesAtOneToOne = settingsManager.getBoolean("smallimageoneone");

    // constrained positioning
    constrainImagePosition = settingsManager.getBoolean("constrainimageposition");

    // constrained small centering
    constrainToCenterWhenSmaller = settingsManager.getBoolean("constraincentersmallimage");

    // disable delayed constraint
    disableDelayedConstraint = settingsManager.getBoolean("disabledelayedconstraint");
    if (constrainBoundsTimer->isActive())
        lastConstraintRequest.start();
    constrainBoundsTimer->setInterval(disableDelayedConstraint ? 0 : constraintDelay);

    // nav speed
    turboNavInterval = settingsManager.getInteger("navspeed");

    // mouse actions
    enableNavigationRegions = settingsManager.getBoolean("navigationregionsenabled");
    doubleClickAction =
            settingsManager.getEnum<Qv::ViewportClickAction>("viewportdoubleclickaction");
    altDoubleClickAction =
            settingsManager.getEnum<Qv::ViewportClickAction>("viewportaltdoubleclickaction");
    dragAction = settingsManager.getEnum<Qv::ViewportDragAction>("viewportdragaction");
    altDragAction = settingsManager.getEnum<Qv::ViewportDragAction>("viewportaltdragaction");
    middleButtonMode = settingsManager.getEnum<Qv::ClickOrDrag>("viewportmiddlebuttonmode");
    middleClickAction =
            settingsManager.getEnum<Qv::ViewportClickAction>("viewportmiddleclickaction");
    altMiddleClickAction =
            settingsManager.getEnum<Qv::ViewportClickAction>("viewportaltmiddleclickaction");
    middleDragAction = settingsManager.getEnum<Qv::ViewportDragAction>("viewportmiddledragaction");
    altMiddleDragAction =
            settingsManager.getEnum<Qv::ViewportDragAction>("viewportaltmiddledragaction");
    verticalScrollAction =
            settingsManager.getEnum<Qv::ViewportScrollAction>("viewportverticalscrollaction");
    horizontalScrollAction =
            settingsManager.getEnum<Qv::ViewportScrollAction>("viewporthorizontalscrollaction");
    altVerticalScrollAction =
            settingsManager.getEnum<Qv::ViewportScrollAction>("viewportaltverticalscrollaction");
    altHorizontalScrollAction =
            settingsManager.getEnum<Qv::ViewportScrollAction>("viewportalthorizontalscrollaction");
    scrollActionCooldown = settingsManager.getBoolean("scrollactioncooldown");

    // cursor auto-hiding
    isCursorAutoHideFullscreenEnabled =
            settingsManager.getBoolean("cursorautohidefullscreenenabled");
    hideCursorTimer->setInterval(settingsManager.getDouble("cursorautohidefullscreendelay")
                                 * 1000.0);

    // End of settings variables

    if (isInitialLoad) {
        setCalculatedZoomMode(defaultCalculatedZoomMode);
    }

    handleSmoothScalingChange();

    handleDpiAdjustmentChange();

    fitOrConstrainImage();

    setCursorVisible(true);
}

void QVGraphicsView::closeImage(const bool stayInDir)
{
    imageCore.closeImage(stayInDir);
}

void QVGraphicsView::jumpToNextFrame()
{
    imageCore.jumpToNextFrame();
}

void QVGraphicsView::jumpToPreviousFrame()
{
    imageCore.jumpToPreviousFrame();
}

void QVGraphicsView::setPaused(const bool &desiredState)
{
    imageCore.setPaused(desiredState);
}

void QVGraphicsView::setSpeed(const int &desiredSpeed)
{
    imageCore.setSpeed(desiredSpeed);
}

void QVGraphicsView::rotateImage(const int relativeAngle)
{
    const QRect oldRect = getDisplayedContentRect();
    const QTransform t = transform();
    const bool isMirroredOrFlipped =
            t.isRotating() ? ((t.m12() < 0) == (t.m21() < 0)) : ((t.m11() < 0) != (t.m22() < 0));
    setTransformWithNormalization(
            transform().rotate(relativeAngle * (isMirroredOrFlipped ? -1 : 1)));
    updateSceneRect();
    matchContentCenter(oldRect);
}

void QVGraphicsView::mirrorImage()
{
    const QRect oldRect = getDisplayedContentRect();
    const int rotateCorrection = transform().isRotating() ? -1 : 1;
    setTransformWithNormalization(transform().scale(-1 * rotateCorrection, 1 * rotateCorrection));
    updateSceneRect();
    matchContentCenter(oldRect);
}

void QVGraphicsView::flipImage()
{
    const QRect oldRect = getDisplayedContentRect();
    const int rotateCorrection = transform().isRotating() ? -1 : 1;
    setTransformWithNormalization(transform().scale(1 * rotateCorrection, -1 * rotateCorrection));
    updateSceneRect();
    matchContentCenter(oldRect);
}

void QVGraphicsView::resetTransformation()
{
    const QRect oldRect = getDisplayedContentRect();
    const QTransform t = transform();
    const qreal scale = qFabs(t.isRotating() ? t.m21() : t.m11());
    setTransformWithNormalization(QTransform::fromScale(scale, scale));
    updateSceneRect();
    matchContentCenter(oldRect);
}
