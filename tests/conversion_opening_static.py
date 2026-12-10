"""Verify that single-image preparation finishes before the editor is shown."""

from pathlib import Path
import unittest


class ConversionOpeningContract(unittest.TestCase):
    def test_opening_waits_for_plan_and_thumbnail(self):
        source = (Path(__file__).resolve().parents[1] / "src/conversiondialog.cpp").read_text()
        self.assertTrue("void presentPreparedSingle()" in source, "missing prepared presentation")
        present = source.split("void presentPreparedSingle()", 1)[1].split("\n    }", 1)[0]
        self.assertIn("!singleOpening->previewReady", present)
        self.assertIn("!singleOpening->thumbnailReady", present)
        self.assertLess(present.index("fitWindow();"), present.index("presentEditor();"))
        self.assertNotIn("windowFit.start(", present)
        preview = source.split("void finishPreview(", 1)[1].split("void updatePreviewFeedback()", 1)[0]
        self.assertLess(preview.index("revision != probeRevision"), preview.index("plan = incoming"))
        thumb = source.split("void requestThumbnail(", 1)[1].split("QLineEdit *dimension(", 1)[0]
        self.assertLess(thumb.index("generation != thumbnailGeneration"), thumb.index("thumbnailReady = true"))
        self.assertIn("QvAsync::Lane::ConversionPreview", source)


if __name__ == "__main__":
    unittest.main()
