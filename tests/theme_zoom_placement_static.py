"""Check the affected theme, toolbar, and menu paths."""
from pathlib import Path
import unittest

root = Path(__file__).resolve().parents[1] / "src"


class ThemeZoomPlacementContracts(unittest.TestCase):
    def test_shortcut_palette_refresh(self):
        options = (root / "qvoptionsdialog.cpp").read_text()
        self.assertNotIn("shortcutSearch->setStyleSheet", options)
        self.assertNotIn("horizontalHeader()->setStyleSheet", options)
        colors = options.split("void QVOptionsDialog::refreshAppearance()", 1)[1].split(
            "void QVOptionsDialog::scheduleAppearanceRefresh()", 1)[0]
        self.assertIn("shortcutTable->setPalette", colors)
        for call in ("syncShortcuts()", "resizeForCategory(", "setCurrentCell("):
            self.assertNotIn(call, colors)

    def test_actual_size_guard(self):
        comparison = (root / "qvcomparison.cpp").read_text().split(
            "void QVComparison::zoomBoth(", 1)[1].split("QVComparison::InputSequence::target(", 1)[0]
        guard = comparison.index("view->getZoomLevel() == 1.0")
        skip = comparison.index("continue;")
        self.assertLess(guard, skip)
        self.assertLess(skip, comparison.index("view->zoomAbsolute(1.0"))
        self.assertLess(skip, comparison.index("rememberCenter(view)"))

    def test_conversion_owner(self):
        actions = (root / "actionmanager.cpp").read_text()
        self.assertIn(
            "ConversionDialog::showBatch(relevantWindow ? relevantWindow : qvApp->findMainWindow(false))",
            actions)
        single_entry = (root / "mainwindow.cpp").read_text().split(
            "void MainWindow::convertImage()", 1)[1].split("void MainWindow::saveFrameAs()", 1)[0]
        self.assertRegex(single_entry, r"ConversionDialog::showSingle\(details\.fileInfo\.absoluteFilePath\(\),"
                         r"\s*view->getSourceLifetime\(\),\s*this\);")


if __name__ == "__main__":
    unittest.main()
