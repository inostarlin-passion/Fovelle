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

    def test_brightness_clock_consumes_presented_time(self):
        renderer = (ROOT / "cocoametalrenderer.mm").read_text()
        self.assertIn("update.targetPresentationTimestamp", renderer)
        self.assertIn("frameFlow->presentedHeadroom.load()", renderer)
        self.assertIn("frameFlow->lastPresentedTime.load()", renderer)
        self.assertIn("maximumPresentedBrightnessStep", renderer)


if __name__ == "__main__":
    unittest.main()
