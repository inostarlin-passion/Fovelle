"""Check the source contracts for conversion rows and the main view's layout."""

from pathlib import Path
import re
import unittest


SRC = Path(__file__).resolve().parents[1] / "src"


class ScrollConversionWindowContracts(unittest.TestCase):
    def test_thumbnail_rows_reserve_the_logical_icon_height(self):
        source = (SRC / "conversiondialog.cpp").read_text()
        self.assertIn("sourceList->setUniformRowHeights(true)", source)
        installation = r"setItemDelegateForColumn\(\s*ThumbnailColumn,\s*new SourceThumbnailDelegate"
        self.assertIsNotNone(re.search(installation, source), "thumbnail column has no delegate")
        delegate = source.split("class SourceThumbnailDelegate", 1)[1].split("\n};", 1)[0]
        self.assertIn("QStyledItemDelegate::sizeHint(option, index)", delegate)
        self.assertRegex(delegate, r"qMax\(hint\.height\(\), option\.decorationSize\.height\(\) \+ \d+\)")

    def test_main_view_centers_only_within_the_available_scroll_area(self):
        source = (SRC / "qvgraphicsview.cpp").read_text()
        padding = source.split("QRectF QVGraphicsView::getSceneRectForViewport()", 1)[1]
        padding = padding.split("\nvoid QVGraphicsView::applyScrollBarTheme", 1)[0]
        self.assertIn("setAlignment(Qt::AlignLeft | Qt::AlignTop)", source)
        self.assertIn("ViewportLayout::sceneRect(", padding)
        self.assertIn("maximumViewportSize()", padding)
        padding = (SRC / "viewportpolicy.cpp").read_text().split("namespace ViewportLayout {", 1)[1]
        padding = padding.split("} // namespace ViewportLayout", 1)[0]
        self.assertIn("available.rheight() -= obscuredHeight", padding)
        self.assertRegex(padding, r"image.width\(\) > available.width\(\)[\s\S]*?available.rheight\(\) -= extent")
        self.assertRegex(padding, r"image.height\(\) > available.height\(\)[\s\S]*?available.rwidth\(\) -= extent")
        self.assertIn("inverse.map(-leadingPadding) - inverse.map(QPointF())", padding)


if __name__ == "__main__":
    unittest.main()
