"""Check the initial General layout and the decision to enable scrolling."""
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]


class SettingsGeneralScrollbarTests(unittest.TestCase):
    def test_general_scroll_policy_uses_target_height(self):
        ui = ET.parse(ROOT / "src/qvoptionsdialog.ui")
        general = ui.find(".//widget[@name='generalScrollArea']")
        for axis in ("horizontal", "vertical"):
            with self.subTest(axis=axis):
                self.assertEqual(
                    general.findtext(f"property[@name='{axis}ScrollBarPolicy']/enum"),
                    "Qt::ScrollBarPolicy::ScrollBarAlwaysOff",
                )
        source = (ROOT / "src/qvoptionsdialog.cpp").read_text()
        resize = source.split("void QVOptionsDialog::resizeForCategory(", 1)[1].split(
            "QSize QVOptionsDialog::settingsAnimatedSize", 1
        )[0]
        self.assertRegex(
            resize,
            r"(?s)if \(categoryIndex == 0.*?generalScrollArea->setVerticalScrollBarPolicy\("
            r"\s*targetHeight < naturalHeight\s*\? Qt::ScrollBarAsNeeded"
            r"\s*:\s*Qt::ScrollBarAlwaysOff\).*?categorySizeAnimation->start\(\)",
        )


if __name__ == "__main__":
    unittest.main()
