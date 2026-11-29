"""Check the initial General layout and the decision to enable scrolling."""
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]


class SettingsGeneralScrollbarTests(unittest.TestCase):
    def test_general_preserves_designer_layout(self):
        ui = ET.parse(ROOT / "src/qvoptionsdialog.ui")
        layout = ui.find(".//layout[@name='generalContentLayout']")
        self.assertEqual(layout.findtext("property[@name='spacing']/number"), "16")
        sections = layout.findall("./item/widget/layout")
        self.assertEqual(len(sections), 6)
        for section in sections:
            self.assertEqual(section.findtext("property[@name='spacing']/number"), "5")
        window_layout = ui.find(".//layout[@name='verticalLayout']")
        self.assertEqual(window_layout.findtext("property[@name='topMargin']/number"), "12")
        self.assertEqual(window_layout.findtext("property[@name='bottomMargin']/number"), "14")

        source = (ROOT / "src/qvoptionsdialog.cpp").read_text()
        self.assertNotRegex(source, r"CompactGeneral|generalContentLayout->setSpacing")
        self.assertIn("invalidateFormGeometry(ui->generalContent);", source)
        self.assertIn("const int targetHeight = qMin(naturalHeight, maximumHeight);", source)

    def test_settings_are_positioned_before_show(self):
        app = (ROOT / "src/qvapplication.cpp").read_text()
        opening = app.split("void QVApplication::openOptionsDialog(", 1)[1].split(
            "void QVApplication::openAboutDialog(", 1
        )[0]
        self.assertIn("guardedAnchor->screen()", opening)
        self.assertIn("availableGeometry()", opening)
        self.assertLess(opening.rindex("centerDialog();"), opening.rindex("optionsDialog->show();"))

    def test_general_uses_tab_transition_without_animating_initial_layout(self):
        source = (ROOT / "src/qvoptionsdialog.cpp").read_text()
        tab_change = source.split("connect(ui->categoryTabs, &QTabBar::currentChanged", 1)[1]
        tab_change = tab_change.split("ui->stackedWidget->setCurrentIndex", 1)[0]
        self.assertIn("resizeForCategory(currentIndex);", tab_change)
        self.assertIn("resizeForCategory(ui->categoryTabs->currentIndex(), false);", source)
        self.assertIn("!QVCocoaFunctions::reduceThumbnailMotion()", source)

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

    def test_persistent_scrollbar_style_is_scoped_to_general(self):
        source = (ROOT / "src/qvoptionsdialog.cpp").read_text()
        self.assertRegex(
            source,
            r"(?s)class GeneralScrollBarStyle .*?SH_ScrollBar_Transient\)\s*return 0;"
            r"\s*return QProxyStyle::styleHint\(hint, option, widget, data\);",
        )
        self.assertRegex(
            source,
            r"(?s)auto \*bar = ui->generalScrollArea->verticalScrollBar\(\);"
            r"\s*auto \*barStyle = new GeneralScrollBarStyle;"
            r"\s*barStyle->setParent\(bar\);\s*bar->setStyle\(barStyle\);",
        )
        self.assertEqual(source.count("new GeneralScrollBarStyle;"), 1)


if __name__ == "__main__":
    unittest.main()
