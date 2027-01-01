#include "nativeimagepresentation.h"
#include "cocoatrackpad.h"
#include "qvgraphicsimageitem.h"
#include "qvgraphicsview.h"
#include "cocoawindow.h"

#include <QApplication>
#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>

NativeImagePresentation::NativeImagePresentation(QVGraphicsView &view) : view(view) { }

bool NativeImagePresentation::usesNativeSDRMetalRenderer() const
{
    return hdrRendererActive && view.getCurrentFileDetails().isNativeSDRLoaded && renderer
            && renderer->diagnostics().sdrImageActive;
}

QVCocoaFunctions::HDRRendererDiagnostics
NativeImagePresentation::nativeMetalRendererDiagnostics() const
{
    auto state = renderer ? renderer->diagnostics() : QVCocoaFunctions::HDRRendererDiagnostics{ };
    state.panClockRunning = panClock && panClock->running();
    state.panFramePending = panFramePending;
    state.panFrameRequests = panFrameRequests;
    if (panClock) {
        state.panArrival = panClock->lastArrival;
        state.panMomentumPhase = panClock->lastMomentumPhase;
        state.panBatchEnded = panClock->lastBatchEnded;
        state.panTarget = panClock->lastTarget;
        state.panPeriod = panClock->lastPeriod;
        state.panSwitch = panClock->lastSwitch;
        state.panWrite = panClock->lastWrite;
    }
    return state;
}

bool NativeImagePresentation::usesNativeHDRNavigationOverlay() const
{
    return hdrRendererActive && renderer && renderer->isAvailable();
}

bool NativeImagePresentation::hasActiveTool() const
{
    if (QApplication::applicationState() != Qt::ApplicationActive)
        return false;
    // A document tool (and its combo popup) can be key while its image
    // remains the active presentation. Exclude dialogs and other documents.
    auto *active = QApplication::activeWindow();
    while (active && active->windowType() == Qt::Popup)
        active = active->parentWidget() ? active->parentWidget()->window() : nullptr;
    return active && active->windowType() == Qt::Tool && active->isVisible()
            && active->parentWidget() == view.window();
}

void NativeImagePresentation::setHDRPresentationActive(const bool active)
{
    if (activeRequested == active)
        return;
    activeRequested = active;
    if (renderer)
        renderer->setPresentationActive(active);
    requestHDRRendererUpdate();
}

void NativeImagePresentation::setHDRNavigationOverlay(const int index, const QRectF &viewportRect,
                                                      const qreal opacity, const bool previous,
                                                      const bool hovered, const bool pressed,
                                                      const bool enabled)
{
    if (renderer)
        renderer->setNavigationOverlay(index, viewportRect, opacity, previous, hovered, pressed,
                                       enabled);
}

void NativeImagePresentation::clearHDRNavigationOverlays()
{
    if (renderer)
        renderer->clearNavigationOverlays();
}

void NativeImagePresentation::setHDRBoundaryHintOverlay(const QRectF &viewportRect,
                                                        const QImage &image)
{
    if (renderer)
        renderer->setBoundaryHintOverlay(viewportRect, image);
}

void NativeImagePresentation::setHDRBoundaryHintOpacity(const qreal opacity)
{
    if (renderer)
        renderer->setBoundaryHintOpacity(opacity);
}

void NativeImagePresentation::clearHDRBoundaryHintOverlay()
{
    if (renderer)
        renderer->clearBoundaryHintOverlay();
}

void NativeImagePresentation::synchronizeNativeImageGeometryForFullScreenTransition()
{
    if (imageChangePending || !hdrRendererActive || !renderer)
        return;

    const auto &details = view.getCurrentFileDetails();
    const bool hdrReady = details.isNativeHDRLoaded && renderer->diagnostics().firstFramePresented;
    if (!details.isNativeSDRLoaded && !hdrReady)
        return;

    // Refresh the native geometry in the same layout turn when a frame is
    // already visible. An opening image still waits for layout to settle.
    hdrFrameRequestTimer->stop();
    updateHDRRenderer();
}

void NativeImagePresentation::setNativeThumbnailContent(const QRect &rect, const QImage &background,
                                                        const QRectF &clip,
                                                        const QList<ThumbnailTile> &tiles)
{
    if (renderer)
        renderer->setThumbnailContent(rect, background, clip, tiles);
}

void NativeImagePresentation::setNativeThumbnailSelection(const QRectF &rect, const QColor &color,
                                                          qreal opacity)
{
    if (renderer)
        renderer->setThumbnailSelection(rect, color, opacity);
}

void NativeImagePresentation::setNativeThumbnailOpacity(const qreal opacity)
{
    if (renderer)
        renderer->setThumbnailOpacity(opacity);
}

void NativeImagePresentation::clearNativeThumbnailSurface()
{
    if (renderer)
        renderer->clearThumbnailSurface();
}

void NativeImagePresentation::initialize()
{
    pinchRepaintTimer = new QTimer(this);
    pinchRepaintTimer->setSingleShot(true);
    pinchRepaintTimer->setInterval(50);
    connect(pinchRepaintTimer, &QTimer::timeout, this,
            [this] { view.viewport()->setUpdatesEnabled(true); });

    hdrFrameRequestTimer = new QTimer(this);
    hdrFrameRequestTimer->setSingleShot(true);
    hdrFrameRequestTimer->setInterval(0);
    QObject::connect(hdrFrameRequestTimer, &QTimer::timeout, this, [this] {
        if (imageChangePending)
            finishImageChange();
        else
            updateHDRRenderer();
    });
    hdrPresentationTimer = new QTimer(this);
    hdrPresentationTimer->setInterval(16);
    QObject::connect(hdrPresentationTimer, &QTimer::timeout, this, [this]() {
        if (!hdrRendererActive || !renderer) {
            hdrPresentationTimer->stop();
            return;
        }
        const auto rendererState = renderer->diagnostics();
        if (rendererState.hdrPreparationFailed) {
            // The decode is still valid when the native surface cannot be
            // prepared. Make the compatibility rendition the final surface.
            hdrRendererActive = false;
            renderer->clear();
            hdrPresentationTimer->stop();
            updateQtProxyVisibility();
            view.viewport()->update();
            return;
        }
        if (rendererState.firstFramePresented
            && qEnvironmentVariableIsSet("FOVELLE_HDR_TRANSITION_LOG")) {
            qInfo().noquote()
                    << "FOVELLE_HDR_TRANSITION"
                    << QJsonDocument(
                               QJsonObject{
                                       { QStringLiteral("active_requested"),
                                         rendererState.presentationActiveRequested },
                                       { QStringLiteral("animation_in_flight"),
                                         rendererState.presentationAnimationInFlight },
                                       { QStringLiteral("fallback_visible"),
                                         view.loadedPixmapItem->isVisible() },
                                       { QStringLiteral("opacity"), rendererState.layerOpacity },
                                       { QStringLiteral("transition_count"),
                                         static_cast<qint64>(
                                                 rendererState.presentationTransitionCount) },
                                       { QStringLiteral("timestamp_ms"),
                                         QDateTime::currentMSecsSinceEpoch() },
                                       { QStringLiteral("wants_edr"),
                                         rendererState.wantsExtendedDynamicRangeContent },
                               })
                               .toJson(QJsonDocument::Compact);
        }
        const bool fullyVisible = nativeImageFullyVisible(rendererState);
        if (fullyVisible) {
            view.loadedPixmapItem->setVisible(false);
            hdrActivationCompleted = true;
            // Once the opaque native image surface is visible, repainting the
            // hidden QGraphicsScene only creates an additional Qt backing
            // store transaction for every scrollbar change. The native image layer
            // and its native navigation sublayers are now the sole viewport
            // presentation path, so leave the Qt pixels parked until the next
            // image load.
            view.setViewportUpdateMode(QGraphicsView::NoViewportUpdate);
            hdrPresentationTimer->stop();
            logHDRState("final-frame-visible");
            return;
        }
        view.setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
        updateQtProxyVisibility();
        hdrActivationCompleted = false;
    });
}

void NativeImagePresentation::ensureHDRRenderer()
{
    if (renderer)
        return;

    // The native layer tree and CAMetalDisplayLink are only useful for a
    // loaded image. Constructing them while an empty window is being created
    // promotes the Cocoa view hierarchy and adds needless launch latency.
    renderer = std::make_unique<QVCocoaFunctions::HDRRenderer>(view.viewport());
    renderer->setBackgroundColor(view.viewportBackgroundBrush.color());
    renderer->setCheckerboardBackground(view.checkerboardBackground);
}

void NativeImagePresentation::stageHDRGeometry(const QSize &viewportSize,
                                               const QPolygonF &imageCorners)
{
    // Native preparation is independent of the current pan or zoom.
    // Coalesce geometry on the event loop without restarting preparation.
    hdrPendingGeometryValid = true;
    hdrPendingViewportSize = viewportSize;
    hdrPendingImageCorners = imageCorners;
    if (!hdrActivationCompleted) {
        updateQtProxyVisibility();
        hdrPresentationTimer->start();
    }
    logHDRState(hdrActivationCompleted ? "geometry-reused" : "geometry-staged");
}

void NativeImagePresentation::updateHDRRenderer(PanFrame pan)
{
    // Any geometry update reads the current viewport and supersedes a queued pan.
    panFramePending = false;
    if (!hdrLayoutReady || imageChangePending || !hdrRendererActive || !renderer)
        return;

    const QSize viewportSize = view.viewport()->size();
    const QPolygonF viewportCorners = view.getHDRViewportCorners();
    if (viewportSize.isEmpty() || viewportCorners.size() < 4)
        return;

    if (!hdrPendingGeometryValid
        || !QVGraphicsView::hdrViewportGeometryEquivalent(
                hdrPendingViewportSize, hdrPendingImageCorners, viewportSize, viewportCorners)) {
        stageHDRGeometry(viewportSize, viewportCorners);
    }

    const bool interactive = view.pressedMouseButton != Qt::NoButton
            || (hdrScrollInteractionClock.isValid() && hdrScrollInteractionClock.elapsed() < 160)
            || (hdrInteractionClock.isValid() && hdrInteractionStep >= 0
                && hdrInteractionStep < 48);
    const auto scalingMode = view.isSmoothScalingRequested() ? view.smoothScalingMode
                                                             : Qv::SmoothScalingMode::Disabled;
    renderer->setSmoothScalingMode(scalingMode);
    renderer->render(viewportSize, viewportCorners, 1.0, interactive, pan);
    logHDRState("render");
}

void NativeImagePresentation::requestHDRRendererUpdate()
{
    if (imageChangePending ? !imageCommitRequested : !hdrRendererActive || !renderer)
        return;
    if (!hdrFrameRequestTimer->isActive())
        hdrFrameRequestTimer->start();
}

void NativeImagePresentation::pauseProxyForPinch()
{
    // setTransform invalidates even a NoViewportUpdate view. Only the
    // hidden Qt proxy can be suspended: the native layers live on the
    // window, and the scrollbars are siblings of the viewport.
    if (!hdrActivationCompleted || !hdrRendererActive || imageChangePending
        || view.viewportUpdateMode() != QGraphicsView::NoViewportUpdate)
        return;
    if (!pinchRepaintTimer->isActive()) {
        if (!view.viewport()->updatesEnabled())
            return;
        view.viewport()->setUpdatesEnabled(false);
    }
    // A cancelled gesture may never deliver EndNativeGesture.
    pinchRepaintTimer->start();
}

void NativeImagePresentation::resumeProxyAfterPinch()
{
    if (!pinchRepaintTimer || !pinchRepaintTimer->isActive())
        return;
    pinchRepaintTimer->stop();
    view.viewport()->setUpdatesEnabled(true);
}

bool NativeImagePresentation::canPacePan() const
{
    return hdrActivationCompleted && hdrRendererActive && !imageChangePending
            && !view.getCurrentFileDetails().isMovieLoaded && renderer && renderer->canPacePan();
}

bool NativeImagePresentation::canPaceQtPan() const
{
    return !hdrRendererActive && !imageChangePending && view.getCurrentFileDetails().isPixmapLoaded
            && view.loadedPixmapItem->isVisible();
}

void NativeImagePresentation::cancelQtPan(bool resetMotion)
{
    if (resetMotion)
        qtPan.reset();
    if (!qtPanActive)
        return;
    panFramePending = false;
    qtPanOffset = { };
    qtPanActive = false;
    view.setViewportUpdateMode(view.loadedPixmapItem->isVectorInteractionActive()
                                       ? QGraphicsView::FullViewportUpdate
                                       : QGraphicsView::MinimalViewportUpdate);
    // A tile or a movie frame may have changed during the last turn.
    view.viewport()->update();
}

bool NativeImagePresentation::advanceQtPan(double target, bool newFrame)
{
    if (!qtPanActive)
        return false;
    auto offset = qtPan.offsetAt(target);
    if (view.getCurrentFileDetails().isVectorLoaded && !offset.isNull()) {
        // Keep an aligned vector tile on its device pixel grid. Filtering
        // a whole viewport for a fractional intermediate pose can cost a
        // refresh. Preserve subpixel tails and every exact endpoint.
        const auto dpr = view.viewport()->devicePixelRatioF();
        const auto pixels = offset * dpr;
        if (std::max(std::abs(pixels.x()), std::abs(pixels.y())) >= 1)
            offset = QPointF(std::round(pixels.x()), std::round(pixels.y())) / dpr;
    }
    if (!newFrame && offset.isNull()) {
        // Empty turns are part of sparse momentum. Keep its history.
        cancelQtPan(false);
        return false;
    }
    qtPanOffset = offset;
    view.viewport()->update();
    return true;
}

void NativeImagePresentation::submitPanFrame(PanFrame frame, double now, double target)
{
    if (hdrRendererActive) {
        updateHDRRenderer(frame);
        return;
    }
    panFramePending = false;
    if (!canPaceQtPan() || !frame.boundary || target <= now) {
        cancelQtPan();
        return;
    }
    // QWidget::update posts a paint on this turn. There is no Core
    // Animation switch to wait for. Keep the scroll model at its endpoint.
    frame.boundary = target;
    const auto next = view.imageViewportRect().topLeft();
    qtPan.update(now, frame, next - pendingQtDelta, next);
    advanceQtPan(target + frame.period / 4, true);
}

void NativeImagePresentation::submitInteractionGeometry(CocoaPanClock *clock, QPointF move)
{
    // Scrollbars and scaling share a zero timer. Consume it only after both
    // axes and the zoom anchor are final, in time for this run-loop commit.
    const bool qt = clock && canPaceQtPan();
    if (!qt) {
        if (!hdrFrameRequestTimer->isActive() || imageChangePending || !hdrActivationCompleted
            || !hdrLayoutReady || !hdrRendererActive || !renderer)
            return;
        hdrFrameRequestTimer->stop();
    }
    if (clock && (qt || canPacePan())) {
        if (!clock->running())
            clock->wake();
        if (clock->running()) {
            ++panFrameRequests;
            // A lift and the first inertial packet can share this write.
            // Keep the actual, clipped finger movement separately per pane.
            if (!panFramePending || panClock != clock) {
                pendingFingerDelta = { };
                pendingQtDelta = { };
            }
            if (qt) {
                // A movie or a tile can invalidate the view between input
                // and admission. Hold the last painted pose until the turn.
                qtPanActive = true;
                view.setViewportUpdateMode(QGraphicsView::NoViewportUpdate);
                pendingQtDelta += move;
                qtPanOffset -= move;
            }
            if (!clock->eventSample.momentum)
                pendingFingerDelta += move;
            panClock = clock;
            panFramePending = true;
            // The window coalesces panes and tickets, but needs the latest
            // effective input even when this pane already has a pending move.
            clock->request(this);
            return;
        }
    }
    if (qt)
        return;
    updateHDRRenderer(directGesture && canPacePan()
                              ? CocoaPanClock::forWindow(view.window())->directGestureFrame()
                              : PanFrame{ });
}

void NativeImagePresentation::logHDRState(const char *phase) const
{
    if (!qEnvironmentVariableIsSet("FOVELLE_HDR_DIAGNOSTIC_LOG") || !renderer)
        return;

    const auto &fileDetails = view.getCurrentFileDetails();
    const auto &metadata = fileDetails.hdrMetadata;
    const auto diagnostics = renderer->diagnostics();
    const QPoint viewportGlobalOrigin = view.viewport()->mapToGlobal(QPoint(0, 0));
    QJsonArray imageCorners;
    for (const QPointF &corner : view.getHDRViewportCorners())
        imageCorners.append(QJsonArray{ corner.x(), corner.y() });
    QJsonObject object{
        { QStringLiteral("phase"), QString::fromLatin1(phase) },
        { QStringLiteral("timestamp_ms"), QDateTime::currentMSecsSinceEpoch() },
        { QStringLiteral("path"), fileDetails.fileInfo.absoluteFilePath() },
        { QStringLiteral("source_kind"), metadata.sourceKind },
        { QStringLiteral("type_identifier"), metadata.typeIdentifier },
        { QStringLiteral("color_space"), metadata.colorSpaceName },
        { QStringLiteral("transfer_function"), metadata.transferFunction },
        { QStringLiteral("pixel_width"), metadata.pixelSize.width() },
        { QStringLiteral("pixel_height"), metadata.pixelSize.height() },
        { QStringLiteral("bits_per_component"), metadata.bitsPerComponent },
        { QStringLiteral("is_raw"), metadata.isRaw },
        { QStringLiteral("has_apple_gain_map"), metadata.hasAppleGainMap },
        { QStringLiteral("has_iso_gain_map"), metadata.hasISOGainMap },
        { QStringLiteral("decoded_to_hdr"), metadata.decodedToHDR },
        { QStringLiteral("uses_raw_extended_dynamic_range"), metadata.usesRawExtendedDynamicRange },
        { QStringLiteral("used_raw_preview"), metadata.usedRawPreview },
        { QStringLiteral("uses_processed_raw_preview"), metadata.usesProcessedRawPreview },
        { QStringLiteral("content_headroom"), diagnostics.contentHeadroom },
        { QStringLiteral("decode_ms"), fileDetails.decodeMilliseconds },
        { QStringLiteral("renderer_available"), diagnostics.rendererAvailable },
        { QStringLiteral("image_active"), diagnostics.imageActive },
        { QStringLiteral("rgba16_float"), diagnostics.usesRGBA16Float },
        { QStringLiteral("extended_linear_display_p3"), diagnostics.usesExtendedLinearDisplayP3 },
        { QStringLiteral("color_sync"), diagnostics.usesColorSync },
        { QStringLiteral("wants_edr"), diagnostics.wantsExtendedDynamicRangeContent },
        { QStringLiteral("opaque_drawable_clear"), diagnostics.clearsEntireDrawableOpaque },
        { QStringLiteral("display_headroom_overridden"), diagnostics.displayHeadroomOverridden },
        { QStringLiteral("display_current_headroom_overridden"),
          diagnostics.displayCurrentHeadroomOverridden },
        { QStringLiteral("layout_ready"), hdrLayoutReady },
        { QStringLiteral("geometry_pending"), hdrPendingGeometryValid && !hdrLayoutReady },
        { QStringLiteral("fallback_visible"), view.loadedPixmapItem->isVisible() },
        { QStringLiteral("fallback_pixmap_width"), view.loadedPixmapItem->pixmap().width() },
        { QStringLiteral("fallback_pixmap_height"), view.loadedPixmapItem->pixmap().height() },
        { QStringLiteral("zoom_level"), view.zoomLevel },
        { QStringLiteral("viewport_global_x"), viewportGlobalOrigin.x() },
        { QStringLiteral("viewport_global_y"), viewportGlobalOrigin.y() },
        { QStringLiteral("window_global_x"), diagnostics.nativeWindowGlobalX },
        { QStringLiteral("window_global_y"), diagnostics.nativeWindowGlobalY },
        { QStringLiteral("native_window_number"), diagnostics.nativeWindowNumber },
        { QStringLiteral("viewport_logical_width"), view.viewport()->width() },
        { QStringLiteral("viewport_logical_height"), view.viewport()->height() },
        { QStringLiteral("viewport_device_pixel_ratio"), view.viewport()->devicePixelRatioF() },
        { QStringLiteral("first_frame_submitted"), diagnostics.firstFrameSubmitted },
        { QStringLiteral("first_frame_presented"), diagnostics.firstFramePresented },
        { QStringLiteral("hdr_preparation_in_flight"), diagnostics.hdrPreparationInFlight },
        { QStringLiteral("hdr_prepared"), diagnostics.hdrPrepared },
        { QStringLiteral("core_image_managed_intermediates"),
          diagnostics.usesCoreImageManagedIntermediates },
        { QStringLiteral("core_image_cache_intermediates"), diagnostics.cachesIntermediates },
        { QStringLiteral("prepared_geometry_active"), diagnostics.preparedGeometryActive },
        { QStringLiteral("bootstrapping_edr"), diagnostics.bootstrappingEDR },
        { QStringLiteral("hdr_activation_completed"), hdrActivationCompleted },
        { QStringLiteral("layer_opacity"), diagnostics.layerOpacity },
        { QStringLiteral("display_current_headroom"), diagnostics.displayCurrentHeadroom },
        { QStringLiteral("display_potential_headroom"), diagnostics.displayPotentialHeadroom },
        { QStringLiteral("display_rendering_headroom"), diagnostics.displayRenderingHeadroom },
        { QStringLiteral("target_headroom"), diagnostics.targetHeadroom },
        { QStringLiteral("layer_contents_headroom"), diagnostics.layerContentsHeadroom },
        { QStringLiteral("layer_contents_headroom_tag_supported"),
          diagnostics.usesLayerContentsHeadroomTag },
        { QStringLiteral("uses_metal_display_link"), diagnostics.usesCAMetalDisplayLink },
        { QStringLiteral("display_link_paused"), diagnostics.displayLinkPaused },
        { QStringLiteral("display_maximum_fps"), diagnostics.displayMaximumFramesPerSecond },
        { QStringLiteral("requested_minimum_fps"), diagnostics.requestedFrameRateMinimum },
        { QStringLiteral("requested_maximum_fps"), diagnostics.requestedFrameRateMaximum },
        { QStringLiteral("encodes_metal_off_main_thread"), diagnostics.encodesMetalOffMainThread },
        { QStringLiteral("display_link_interaction_pacing"),
          diagnostics.usesDisplayLinkInteractionPacing },
        { QStringLiteral("uses_persistent_hdr_surface"), diagnostics.usesPersistentHDRSurface },
        { QStringLiteral("persistent_hdr_surface_ready"), diagnostics.persistentHDRSurfaceReady },
        { QStringLiteral("presentation_active_requested"),
          diagnostics.presentationActiveRequested },
        { QStringLiteral("presentation_animation_in_flight"),
          diagnostics.presentationAnimationInFlight },
        { QStringLiteral("presentation_transition_count"),
          static_cast<qint64>(diagnostics.presentationTransitionCount) },
        { QStringLiteral("persistent_hdr_surface_bytes"),
          static_cast<qint64>(diagnostics.persistentHDRSurfaceBytes) },
        { QStringLiteral("persistent_hdr_surface_preparation_ms"),
          diagnostics.persistentHDRSurfacePreparationMilliseconds },
        { QStringLiteral("compositor_geometry_update_count"),
          static_cast<qint64>(diagnostics.compositorGeometryUpdateCount) },
        { QStringLiteral("display_link_interactive_submission_count"),
          static_cast<qint64>(diagnostics.displayLinkInteractiveSubmissionCount) },
        { QStringLiteral("frame_in_flight"), diagnostics.frameInFlight },
        { QStringLiteral("viewport_background_red"), diagnostics.backgroundRed },
        { QStringLiteral("viewport_background_green"), diagnostics.backgroundGreen },
        { QStringLiteral("viewport_background_blue"), diagnostics.backgroundBlue },
        { QStringLiteral("background_update_count"),
          static_cast<qint64>(diagnostics.backgroundUpdateCount) },
        { QStringLiteral("image_corners"), imageCorners },
        { QStringLiteral("transition_progress"), diagnostics.transitionProgress },
        { QStringLiteral("requested_drawable_width"), diagnostics.requestedDrawableWidth },
        { QStringLiteral("requested_drawable_height"), diagnostics.requestedDrawableHeight },
        { QStringLiteral("actual_texture_width"), diagnostics.actualTextureWidth },
        { QStringLiteral("actual_texture_height"), diagnostics.actualTextureHeight },
        { QStringLiteral("drawable_geometry_matches"), diagnostics.drawableGeometryMatches },
        { QStringLiteral("geometry_generation"),
          static_cast<qint64>(diagnostics.geometryGeneration) },
        { QStringLiteral("geometry_reset_count"),
          static_cast<qint64>(diagnostics.geometryResetCount) },
        { QStringLiteral("render_request_count"),
          static_cast<qint64>(diagnostics.renderRequestCount) },
        { QStringLiteral("coalesced_render_request_count"),
          static_cast<qint64>(diagnostics.coalescedRenderRequestCount) },
        { QStringLiteral("display_link_callback_count"),
          static_cast<qint64>(diagnostics.displayLinkCallbackCount) },
        { QStringLiteral("display_link_rebuild_count"),
          static_cast<qint64>(diagnostics.displayLinkRebuildCount) },
        { QStringLiteral("deferred_display_link_callback_count"),
          static_cast<qint64>(diagnostics.deferredDisplayLinkCallbackCount) },
        { QStringLiteral("requested_render_generation"),
          static_cast<qint64>(diagnostics.requestedRenderGeneration) },
        { QStringLiteral("submitted_render_generation"),
          static_cast<qint64>(diagnostics.submittedRenderGeneration) },
        { QStringLiteral("render_count"), static_cast<qint64>(diagnostics.renderCount) },
        { QStringLiteral("last_render_ms"), diagnostics.lastRenderMilliseconds },
        { QStringLiteral("last_gpu_execution_ms"), diagnostics.lastGPUExecutionMilliseconds },
        { QStringLiteral("interaction_step"), hdrInteractionStep },
        { QStringLiteral("interaction_elapsed_ms"),
          hdrInteractionClock.isValid() ? hdrInteractionClock.elapsed() : -1 },
        { QStringLiteral("interaction_zoom_ms"), hdrInteractionZoomMilliseconds },
        { QStringLiteral("first_visible_final_headroom"),
          diagnostics.firstVisibleFrameUsesFinalHeadroom },
        { QStringLiteral("submitted_frame_count"),
          static_cast<qint64>(diagnostics.submittedFrameCount) },
        { QStringLiteral("zero_presented_time_count"),
          static_cast<qint64>(diagnostics.zeroPresentedTimeCount) },
        { QStringLiteral("last_submitted_timestamp"), diagnostics.lastSubmittedTimestamp },
        { QStringLiteral("last_callback_timestamp"), diagnostics.lastCallbackTimestamp },
        { QStringLiteral("last_reported_presented_time"), diagnostics.lastReportedPresentedTime },
        { QStringLiteral("presented_frame_count"),
          static_cast<qint64>(diagnostics.presentedFrameCount) },
        { QStringLiteral("frames_in_flight"), diagnostics.framesInFlight },
        { QStringLiteral("last_presented_interval_ms"),
          diagnostics.lastPresentedIntervalMilliseconds },
        { QStringLiteral("last_request_to_present_ms"),
          diagnostics.lastRequestToPresentationMilliseconds },
        { QStringLiteral("missed_target_deadline_count"),
          static_cast<qint64>(diagnostics.missedTargetDeadlineCount) },
        { QStringLiteral("native_navigation_overlay"), diagnostics.usesNativeNavigationOverlay },
        { QStringLiteral("native_navigation_visible_count"),
          diagnostics.nativeNavigationVisibleCount },
        { QStringLiteral("navigation_overlay_update_count"),
          static_cast<qint64>(diagnostics.navigationOverlayUpdateCount) }
    };
    qInfo().noquote() << "FOVELLE_HDR" << QJsonDocument(object).toJson(QJsonDocument::Compact);
}

void NativeImagePresentation::applyHDRViewportBackground(const Qv::Theme theme)
{
    if (!renderer)
        return;
    renderer->setBackgroundColor(
            Qv::viewportBackgroundColor(QVCocoaFunctions::resolvedTheme(theme)));
    if (hdrRendererActive)
        requestHDRRendererUpdate();
}

bool NativeImagePresentation::nativeImageFullyVisible(
        const QVCocoaFunctions::HDRRendererDiagnostics &state) const
{
    return state.firstFramePresented && state.layerOpacity >= 0.999F;
}

void NativeImagePresentation::updateQtProxyVisibility()
{
    const bool useQt = !imageChangePending && !hdrRendererActive;
    if (useQt && view.getCurrentFileDetails().isMovieLoaded
        && view.imageCore.getLoadedMovie().currentNativeFrame()) {
        view.loadedPixmapItem->setPixmap(view.imageCore.getLoadedPixmap());
        view.updateProxyTransform();
    }
    view.loadedPixmapItem->setVisible(useQt && !view.imageCore.getLoadedPixmap().isNull());
}

void NativeImagePresentation::prepareImageChange()
{
    resumeProxyAfterPinch();
    cancelQtPan();
    panFramePending = false;
    panClock.clear();
    imageChangePending = true;
    imageCommitRequested = false;
    view.loadedPixmapItem->setVisible(false);
    hdrPresentationTimer->stop();
    // Resume Qt painting for layout changes and for non-native images.
    view.setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
    hdrLayoutReady = false;
    hdrActivationCompleted = false;
    hdrPendingGeometryValid = false;
    hdrFrameRequestTimer->stop();
    hdrInteractionClock.invalidate();
    hdrScrollInteractionClock.invalidate();
    hdrInteractionZoomMilliseconds = 0.0;
    hdrInteractionStep = -1;
}

void NativeImagePresentation::commitImageChange(bool geometryUnchanged)
{
    imageCommitRequested = true;
    if (geometryUnchanged)
        finishImageChange(true);
    else
        requestHDRRendererUpdate();
}

void NativeImagePresentation::finishImageChange(bool geometryUnchanged)
{
    if (!imageCommitRequested)
        return;

    if (!geometryUnchanged && view.getCurrentFileDetails().isPixmapLoaded) {
        const QSize viewportSize = view.viewport()->size();
        const auto corners = view.getHDRViewportCorners();
        if (viewportSize.isEmpty() || corners.size() != 4)
            return;
        if (!hdrPendingGeometryValid
            || !QVGraphicsView::hdrViewportGeometryEquivalent(
                    hdrPendingViewportSize, hdrPendingImageCorners, viewportSize, corners)) {
            hdrPendingViewportSize = viewportSize;
            hdrPendingImageCorners = corners;
            hdrPendingGeometryValid = true;
            // A synchronous resize can post scrollbar and titlebar layout.
            // Sample again after those events before publishing any pixels.
            hdrFrameRequestTimer->start();
            return;
        }
    }

    imageChangePending = false;
    imageCommitRequested = false;
    hdrLayoutReady = true;
    updateActivationForImage();
    updateHDRRenderer();
    view.viewport()->update();
}

void NativeImagePresentation::configureImage(bool retainPrevious)
{
    hdrLayoutReady = false;
    hdrActivationCompleted = false;
    hdrPendingGeometryValid = false;
    if (view.imageCore.getLoadedHDRImage() || view.imageCore.getLoadedSDRImage())
        ensureHDRRenderer();

    if (view.imageCore.getLoadedHDRImage())
        hdrRendererActive =
                renderer && renderer->setImage(view.imageCore.getLoadedHDRImage(), retainPrevious);
    else
        hdrRendererActive = renderer
                && renderer->setSDRImage(view.imageCore.getLoadedSDRImage(), retainPrevious);
}

void NativeImagePresentation::updateSequenceFrame()
{
    if (!renderer)
        return;
    if (!renderer->setSequenceFrame(view.imageCore.getLoadedHDRImage())) {
        hdrRendererActive = false;
        renderer->clear();
        hdrPresentationTimer->stop();
        updateQtProxyVisibility();
        view.viewport()->update();
        return;
    }
    requestHDRRendererUpdate();
}

void NativeImagePresentation::updateActivationForImage()
{
    activeRequested = view.window()->isActiveWindow() || hasActiveTool();
    if (hdrRendererActive) {
        renderer->setPresentationActive(activeRequested);
        hdrPresentationTimer->start();
    } else {
        hdrPresentationTimer->stop();
        if (renderer)
            renderer->clear();
    }
    updateQtProxyVisibility();
    requestHDRRendererUpdate();
}
