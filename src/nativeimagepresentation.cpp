#include "nativeimagepresentation.h"
#include "qvgraphicsimageitem.h"
#include "qvgraphicsview.h"
#include "cocoawindow.h"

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
    return renderer ? renderer->diagnostics() : QVCocoaFunctions::HDRRendererDiagnostics{ };
}

bool NativeImagePresentation::usesNativeHDRNavigationOverlay() const
{
    return hdrRendererActive && renderer && renderer->isAvailable();
}

void NativeImagePresentation::setHDRPresentationActive(const bool active)
{
    if (activeRequested == active) {
        if (active && hdrRendererActive && renderer)
            hdrPresentationTimer->start();
        return;
    }
    activeRequested = active;
    const quint64 generation = ++requestGeneration;
    if (!hdrRendererActive || !renderer)
        return;

    if (view.getCurrentFileDetails().isNativeSDRLoaded) {
        // Native SDR does not need the HDR focus fallback. Its persistent
        // layer also supplies the opaque viewport backdrop behind alpha PNGs;
        // hiding it on deactivation would expose the window beneath.
        renderer->setPresentationActive(true, false);
        hdrPresentationTimer->start();
        return;
    }

    // The SDR proxy must be committed behind the native HDR container before
    // a fade-out begins. Re-enable viewport updates now, then begin that fade
    // on the next display interval so there is no empty intermediate frame.
    view.setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
    view.loadedPixmapItem->setVisible(true);
    view.viewport()->update();
    hdrActivationCompleted = false;
    hdrPresentationTimer->start();
    QTimer::singleShot(active ? 0 : 16, this, [this, active, generation]() {
        if (generation != requestGeneration || !hdrRendererActive || !renderer)
            return;
        // Keep the aligned SDR proxy underneath the HDR surface throughout the
        // reversible fade. On deactivation it becomes the crisp final image;
        // on activation it remains the crisp base while the HDR brightness
        // rises. Both directions use the renderer's same 450 ms opacity curve.
        renderer->setPresentationActive(active, true);
        // A timer tick before this queued handoff can observe the previous
        // inactive renderer and stop polling. Wake it after applying the
        // target so the HDR reveal can always finish.
        hdrPresentationTimer->start();
        logHDRState(active ? "window-activated" : "window-deactivated");
    });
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
    if (!hdrRendererActive || !renderer)
        return;

    const auto &details = view.getCurrentFileDetails();
    const bool persistentHDRReady =
            details.isNativeHDRLoaded && renderer->diagnostics().persistentHDRSurfaceReady;
    if (!details.isNativeSDRLoaded && !persistentHDRReady)
        return;

    // Native full-screen resize delivery cannot wait for a zero-delay frame
    // timer: the container may already have the new viewport while its image
    // still has the old transform. Update the persistent image geometry in this
    // layout transaction; the native backend reuses existing SDR tiles or the
    // prepared half-float HDR image. Unprepared HDR keeps its reveal policy.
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
    hdrFrameRequestTimer = new QTimer(this);
    hdrFrameRequestTimer->setSingleShot(true);
    hdrFrameRequestTimer->setInterval(0);
    QObject::connect(hdrFrameRequestTimer, &QTimer::timeout, this, [this] { updateHDRRenderer(); });
    hdrPresentationTimer = new QTimer(this);
    hdrPresentationTimer->setInterval(16);
    QObject::connect(hdrPresentationTimer, &QTimer::timeout, this, [this]() {
        if (!hdrRendererActive || !renderer) {
            hdrPresentationTimer->stop();
            return;
        }
        const auto rendererState = renderer->diagnostics();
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
        const bool nativeSDRPresentation = view.getCurrentFileDetails().isNativeSDRLoaded;
        const bool fullyVisible = (activeRequested || nativeSDRPresentation)
                && rendererState.firstFramePresented
                && (nativeSDRPresentation || rendererState.transitionProgress >= 0.999F)
                && rendererState.presentationActiveRequested
                && !rendererState.presentationAnimationInFlight
                && rendererState.layerOpacity >= 0.999F;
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
        view.loadedPixmapItem->setVisible(true);
        hdrActivationCompleted = false;
        if (rendererState.firstFramePresented && !rendererState.presentationActiveRequested
            && !rendererState.presentationAnimationInFlight) {
            hdrPresentationTimer->stop();
            logHDRState("inactive-sdr-visible");
        }
    });
    hdrGeometryTimer = new QTimer(this);
    hdrGeometryTimer->setSingleShot(true);
    hdrGeometryTimer->setInterval(34);
    QObject::connect(hdrGeometryTimer, &QTimer::timeout, this,
                     [this] { finishHDRGeometryStabilization(); });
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
    const auto rendererState =
            renderer ? renderer->diagnostics() : QVCocoaFunctions::HDRRendererDiagnostics{ };
    const bool nativeSDR = view.getCurrentFileDetails().isNativeSDRLoaded;
    const bool reuseVisibleHDR = nativeSDR
            ? rendererState.firstFramePresented
            : QVGraphicsView::canReuseHDRPresentation(rendererState.firstFramePresented,
                                                      rendererState.hdrPrepared);
    const bool invalidateUnpresentedGeometry = !nativeSDR && hdrLayoutReady && !reuseVisibleHDR;
    // SDR has no gain-map/EDR preparation phase. Publish its latest geometry
    // immediately and let CAMetalDisplayLink coalesce it; waiting two display
    // intervals (and resetting an already submitted drawable) only adds cold-
    // open latency without protecting any SDR invariant.
    hdrLayoutReady = nativeSDR || reuseVisibleHDR;
    hdrPendingGeometryValid = true;
    hdrPendingViewportSize = viewportSize;
    hdrPendingImageCorners = imageCorners;
    const bool presentationFullyVisible = activeRequested
            && rendererState.presentationActiveRequested
            && !rendererState.presentationAnimationInFlight && rendererState.layerOpacity >= 0.999F;
    view.loadedPixmapItem->setVisible(!reuseVisibleHDR || !presentationFullyVisible);

    if (invalidateUnpresentedGeometry && renderer)
        renderer->invalidateGeometry();

    // Before the first prepared HDR frame, keep the complete Qt proxy visible
    // while layout settles. Afterwards the source-space cached endpoints can
    // be transformed directly for every zoom/pan geometry. Keep the last HDR
    // drawable visible until its replacement is presented: returning to the
    // SDR proxy would cause the reported brightness dip and restart.
    if (nativeSDR)
        hdrGeometryTimer->stop();
    else
        hdrGeometryTimer->start();
    if (!hdrActivationCompleted)
        hdrPresentationTimer->start();
    // The last prepared Metal frame deliberately remains visible while an
    // interactive replacement is pending.  Repainting the hidden Qt proxy at
    // this point adds a second window surface update without changing any
    // visible pixel.
    if (!reuseVisibleHDR)
        view.viewport()->update();
    logHDRState(reuseVisibleHDR ? "geometry-reused" : "geometry-staged");
}

void NativeImagePresentation::finishHDRGeometryStabilization()
{
    if (!hdrRendererActive || !renderer)
        return;

    const QSize viewportSize = view.viewport()->size();
    const QPolygonF imageCorners = view.getHDRViewportCorners();
    if (viewportSize.isEmpty() || imageCorners.size() < 4)
        return;

    if (!hdrPendingGeometryValid
        || !QVGraphicsView::hdrViewportGeometryEquivalent(
                hdrPendingViewportSize, hdrPendingImageCorners, viewportSize, imageCorners)) {
        stageHDRGeometry(viewportSize, imageCorners);
        return;
    }

    hdrLayoutReady = true;
    requestHDRRendererUpdate();
    logHDRState("geometry-stable");
}

void NativeImagePresentation::updateHDRRenderer()
{
    if (!hdrRendererActive || !renderer)
        return;

    const QSize viewportSize = view.viewport()->size();
    const QPolygonF viewportCorners = view.getHDRViewportCorners();
    if (viewportSize.isEmpty() || viewportCorners.size() < 4)
        return;

    if (!hdrPendingGeometryValid
        || !QVGraphicsView::hdrViewportGeometryEquivalent(
                hdrPendingViewportSize, hdrPendingImageCorners, viewportSize, viewportCorners)) {
        stageHDRGeometry(viewportSize, viewportCorners);
        if (!hdrLayoutReady)
            return;
    }

    if (!hdrLayoutReady)
        return;

    const auto beforeRender = renderer->diagnostics();

    if ((activeRequested || view.getCurrentFileDetails().isNativeSDRLoaded)
        && beforeRender.firstFramePresented && beforeRender.drawableGeometryMatches
        && beforeRender.presentationActiveRequested && !beforeRender.presentationAnimationInFlight
        && beforeRender.layerOpacity >= 0.999F)
        view.loadedPixmapItem->setVisible(false);

    // The renderer owns a presentation-clock-driven linear-light highlight ramp.
    // Geometry requests never reset that clock.
    const bool interactive = view.pressedMouseButton != Qt::NoButton
            || (hdrScrollInteractionClock.isValid() && hdrScrollInteractionClock.elapsed() < 160)
            || (hdrInteractionClock.isValid() && hdrInteractionStep >= 0
                && hdrInteractionStep < 48);
    const auto scalingMode = view.isSmoothScalingRequested() ? view.smoothScalingMode
                                                             : Qv::SmoothScalingMode::Disabled;
    renderer->setSmoothScalingMode(scalingMode);
    renderer->render(viewportSize, viewportCorners, 1.0, interactive);
    logHDRState("render");
}

void NativeImagePresentation::requestHDRRendererUpdate()
{
    if (!hdrRendererActive || !renderer || hdrFrameRequestTimer->isActive())
        return;
    // All geometry and paint events publish only a dirty request. Qt collapses
    // them on the next event-loop turn. CAMetalDisplayLink consumes only the
    // newest state at a sustainable display cadence; Core Image encoding stays
    // off-main and no GPU-completion callback gates the next request.
    hdrFrameRequestTimer->start();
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

void NativeImagePresentation::prepareImageChange()
{
    // A native HDR presentation may have parked Qt viewport painting.  The
    // SDR proxy for the next file must be paintable while its renderer is
    // decoded and prepared.
    view.setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
    hdrLayoutReady = false;
    hdrActivationCompleted = false;
    hdrPendingGeometryValid = false;
    hdrGeometryTimer->stop();
    hdrFrameRequestTimer->stop();
    hdrInteractionClock.invalidate();
    hdrScrollInteractionClock.invalidate();
    hdrInteractionZoomMilliseconds = 0.0;
    hdrInteractionStep = -1;
}

void NativeImagePresentation::configureImage(bool retainPrevious)
{
    hdrLayoutReady = false;
    hdrActivationCompleted = false;
    hdrPendingGeometryValid = false;
    hdrGeometryTimer->stop();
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
    hdrRendererActive = renderer->setImage(view.imageCore.getLoadedHDRImage(), true);
    if (!hdrRendererActive)
        return;
    const bool visible = activeRequested || view.getCurrentFileDetails().isNativeSDRLoaded;
    renderer->setPresentationActive(visible, false);
    requestHDRRendererUpdate();
}

void NativeImagePresentation::updateActivationForImage()
{
    activeRequested = view.window()->isActiveWindow();
    if (hdrRendererActive) {
        // Native SDR content and its opaque backdrop remain valid while the
        // app is inactive; only HDR needs to follow the activation state.
        const bool presentationActive =
                activeRequested || view.getCurrentFileDetails().isNativeSDRLoaded;
        renderer->setPresentationActive(presentationActive, true);
        hdrPresentationTimer->start();
    } else {
        hdrPresentationTimer->stop();
        hdrGeometryTimer->stop();
        if (renderer)
            renderer->clear();
    }
}
