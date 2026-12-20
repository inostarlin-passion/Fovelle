"""Check retention and presentation-driven HDR brightness scheduling."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1] / "src"


class HDRNavigationContract(unittest.TestCase):
    def test_incoming_frame_replaces_retained_surface(self):
        renderer = (ROOT / "cocoametalrenderer.mm").read_text()
        replacement = renderer.split("bool setImageGraph(", 1)[1].split("void invalidateGeometry()", 1)[0]
        self.assertIn("holdingPreviousFrame", replacement)
        geometry = renderer.split("void invalidateGeometry()", 1)[1].split("void clearPreparedImages()", 1)[0]
        self.assertNotIn("resetForImage", geometry)
        self.assertNotIn("clearPreparedImages", geometry)
        present = renderer.split("void revealAfterPresentation(", 1)[1].split("void scheduleHDRPreparation(", 1)[0]
        self.assertLess(present.index("gate->generation != frameGeneration"),
                        present.index("owner->holdingPreviousFrame = false"))
        self.assertIn("addPresentedHandler:", present)

    def test_brightness_clock_and_presentation_measurement(self):
        renderer = (ROOT / "cocoametalrenderer.mm").read_text()
        # The display link predicts the next presentation. Measure the
        # actual one in the drawable callback, separately from ramp timing.
        self.assertIn("updateMetalHeadroom(CACurrentMediaTime())", renderer)
        self.assertIn("presentedDrawable.presentedTime", renderer)
        timing = (ROOT / "presentationtiming.h").read_text()
        self.assertIn("submittedFlow->record(presentedTime, callbackTime)", renderer)
        self.assertIn("lastPresentedTime.exchange(reported)", timing)
        self.assertIn("presentedTransition.record(presentedTime", renderer)
        self.assertIn("untimedTransition.record(callbackTime", renderer)
        self.assertIn("frameFlow->presentedHeadroom.load()", renderer)
        self.assertIn("frameFlow->lastPresentedTime.load()", renderer)
        self.assertIn("maximumBrightnessStep", renderer)


if __name__ == "__main__":
    unittest.main()
