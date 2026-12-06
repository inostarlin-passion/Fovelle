"""Static checks for the native HDR presentation and measurement boundaries."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
RENDERER = (ROOT / "src/cocoametalrenderer.mm").read_text()
VIEW = (ROOT / "src/nativeimagepresentation.cpp").read_text()


class BrightnessSourceContracts(unittest.TestCase):
    def test_initial_frame_uses_the_managed_render_path(self):
        submit = RENDERER.split("bool renderToDrawable(", 1)[1]
        self.assertLess(submit.index("scheduleHDRPreparation("),
                        submit.index("revealAfterPresentation("))
        self.assertIn("state.targetHeadroom = 1.0F;", RENDERER)
        self.assertIn("CAToneMapModeNever", RENDERER)

    def test_superseded_preparation_and_reveal_are_ignored(self):
        self.assertIn("gate->surfaceSerial.load() != serial", RENDERER)
        self.assertIn("gate->generation != frameGeneration", RENDERER)
        self.assertIn("addPresentedHandler:", RENDERER)

    def test_prepared_source_is_independent_of_brightness(self):
        preparation = RENDERER.split("void scheduleHDRPreparation(", 1)[1].split(
            "void render(const QSize", 1)[0]
        self.assertIn("imageWithMTLTexture:", preparation)
        self.assertIn("dispatch_async(persistentSurfaceQueue", preparation)
        self.assertNotIn("displayTargetHeadroom()", preparation)

    def test_focus_changes_reuse_the_native_image(self):
        self.assertNotIn("CABasicAnimation", RENDERER)
        self.assertIn("requestHDRRendererUpdate();", VIEW.split(
            "void NativeImagePresentation::setHDRPresentationActive", 1)[1].split("}", 1)[0])

    def test_reported_samples_are_read_from_the_drawable(self):
        self.assertIn("copyFromTexture:texture", RENDERER)
        self.assertIn("const auto texture = encodedDrawable.texture", RENDERER)
        self.assertIn("presentedDrawable.presentedTime", RENDERER)


if __name__ == "__main__":
    unittest.main(verbosity=2)
