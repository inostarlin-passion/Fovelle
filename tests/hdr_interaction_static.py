"""Check the native HDR scheduling and brightness state boundaries."""
from pathlib import Path
import unittest

RENDERER = (Path(__file__).resolve().parents[1] / "src/cocoametalrenderer.mm").read_text()
KERNEL = (Path(__file__).resolve().parents[1] / "src/cocoahdr.mm").read_text()
BUDGET = (Path(__file__).resolve().parents[1] / "src/imagedecoding.cpp").read_text()
PRESENTATION = (Path(__file__).resolve().parents[1] / "src/nativeimagepresentation.cpp").read_text()


class HDRInteractionContracts(unittest.TestCase):
    def test_current_display_sets_hdr_cadence(self):
        policy = RENDERER.split("void configureDisplayLinkFrameRate", 1)[1].split(
            "CAMetalLayer *createMetalLayer", 1
        )[0]
        self.assertIn("displayFrameRatePolicy(displayMaximum)", policy)
        self.assertIn("CAFrameRateRangeMake(static_cast<float>(policy.minimum)", policy)

    def test_pan_does_not_wait_for_encoding_or_reinstall_surface(self):
        encode = RENDERER.split("bool renderToDrawable(", 1)[1].split(
            "HDRRendererDiagnostics diagnostics()", 1
        )[0]
        self.assertNotIn("dispatch_sync(renderQueue", encode)
        self.assertLess(encode.index("framesInFlight.fetch_add"), encode.index("dispatch_async(renderQueue"))
        self.assertIn("addScheduledHandler:", encode)
        geometry = RENDERER.split("void updatePersistentSurfaceGeometry(", 1)[1].split(
            "void presentPersistentSurface()", 1
        )[0]
        self.assertIn("persistentImageLayer.affineTransform = transform", geometry)
        self.assertNotIn("persistentImageLayer.bounds =", geometry)
        self.assertNotIn("setCompletionBlock:", geometry)

    def test_pan_paces_both_surfaces_at_display_rate(self):
        hold = RENDERER.split("void holdPanTransform(", 1)[1].split(
            "void updatePersistentSDRTileGeometry(", 1
        )[0]
        self.assertIn("hold.preferredFrameRateRange", hold)
        self.assertIn("state.requestedFrameRatePreferred", hold)
        self.assertIn("hold.calculationMode = kCAAnimationDiscrete", hold)
        # Both sides of the discrete switch must use the same time scale.
        # At S >= target + T/2, a write before target then ends after target + T.
        self.assertIn("constexpr double switchFraction = 0.5", hold)
        self.assertIn("motion.update(now, pan,", hold)
        self.assertIn("const double duration = (poses.back().time - now) / switchFraction", hold)
        self.assertIn("[times addObject:@((pose.time - now) / duration)]", hold)
        self.assertIn("[times addObject:@1]", hold)
        self.assertIn("hold.keyTimes = times", hold)
        self.assertIn("hold.duration = duration", hold)
        self.assertIn("hold.beginTime = [layer convertTime:now fromLayer:nil]", hold)
        self.assertIn("[layer removeAnimationForKey:key]", hold)
        for surface in ("persistentImageLayer", "persistentSDRTileLayer"):
            self.assertIn(f"holdPanTransform({surface}, transform, pan)", RENDERER)

    def test_idle_interaction_never_encodes_duplicate_geometry(self):
        callback = RENDERER.split("void renderDisplayLinkUpdate(", 1)[1].split(
            "void refreshDisplayHeadroom(", 1
        )[0]
        idle = callback.split("if (!renderPending)", 1)[1].split(
            "const int maximumFramesInFlight", 1
        )[0]
        self.assertIn("setDisplayLinkPaused(true);", idle)
        self.assertIn("return;", idle)
        self.assertLess(callback.index("if (!renderPending)"), callback.index("renderToDrawable("))

    def test_brightness_clock_and_generation_guards(self):
        brightness = RENDERER.split("struct HDRBrightnessRamp", 1)[1].split("};\n};", 1)[0]
        self.assertIn("advanceHDRBrightnessClock", brightness)
        self.assertIn("updateMetalHeadroom(CACurrentMediaTime())", RENDERER)
        self.assertIn("!presentationState->firstFramePresented || needsHDRBrightnessUpdate()", RENDERER)
        monitor = RENDERER.split("QObject::connect(headroomMonitor", 1)[1].split(
            "headroomMonitor->start()", 1
        )[0]
        update = RENDERER.split("bool needsHDRBrightnessUpdate() const", 1)[1].split(
            "void scheduleSettledHDRSurface(", 1
        )[0]
        self.assertIn("displayTargetHeadroom() - metalHeadroom.to", update)
        self.assertIn("needsHDRBrightnessUpdate()", monitor)
        self.assertIn("pendingRenderGeneration > frameFlow->presentedRenderGeneration.load()", monitor)
        retry = monitor.split("else if (lastDrawableWasDropped)", 1)[1].split("} else", 1)[0]
        self.assertIn("renderPending = true;", retry)
        self.assertIn("setDisplayLinkPaused(false);", retry)
        self.assertNotIn("render(", retry)
        recovery = RENDERER.split("void startRecoveryDisplayLink()", 1)[1].split(
            "void setDisplayLinkPaused(", 1
        )[0]
        self.assertIn("[displayLink invalidate]", recovery)
        self.assertIn("createMetalLayer(", recovery)
        self.assertIn("[presentationState setMetalLayer:metalLayer]", recovery)
        self.assertIn("gate->surfaceSerial.load() != serial", RENDERER)
        self.assertIn("gate->generation != frameGeneration", RENDERER)

    def test_sdr_endpoint_is_used_by_drawable_and_composited_surface(self):
        image = RENDERER.split("CIImage *imageForTexture(", 1)[1].split(
            "CIImage *tiledSDRImageForTexture(", 1
        )[0]
        self.assertIn("alignedSDRSource", image)
        self.assertIn("if (blend <= 0.0F)", KERNEL)
        self.assertIn("mix(sdr, hdr, blend)", KERNEL)
        self.assertNotIn("DimmedHDRImageGain", RENDERER)
        self.assertGreaterEqual(RENDERER.count("makeHDRPresentationImage("), 3)
        self.assertLess(image.index("makeHDRPresentationImage("), image.index("imageByCompositingOverImage"))
        focus = PRESENTATION.split("void NativeImagePresentation::setHDRPresentationActive", 1)[1]
        self.assertIn("renderer->setPresentationActive(active);", focus.split("\n}\n", 1)[0])

    def test_composited_surface_obeys_budget_and_only_yields_to_a_matching_frame(self):
        cache = RENDERER.split("void scheduleSettledHDRSurface(", 1)[1].split(
            "int maximumFramesPerSecondForCurrentDisplay(", 1
        )[0]
        self.assertIn("reservePresentationResources(cacheBytes)", cache)
        self.assertIn("reserveResources(cacheBytes, false)", cache)
        visible = BUDGET.split("QvImage::reservePresentationResources", 1)[1].split(
            "QvImage::ResourceLease::tryResize", 1
        )[0]
        self.assertIn("std::lock_guard lock(budget.mutex)", visible)
        self.assertIn("budget.presentationHeadroom()", visible)
        self.assertIn("headroom(limit / 8)", BUDGET)
        self.assertIn("gate->surfaceSerial.load() == serial", cache)
        reveal = RENDERER.split("void revealAfterPresentation(", 1)[1].split(
            "void scheduleHDRPreparation(", 1
        )[0]
        self.assertLess(reveal.index("owner->latestCorners != submittedCorners"),
                        reveal.index("owner->discardPersistentSurface(false)"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
