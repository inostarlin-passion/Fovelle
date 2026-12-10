"""Keep SVG preview and refinement on the shared prepared document."""

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class SvgSourceContract(unittest.TestCase):
    def test_shared_prepared_svg(self):
        loader = (ROOT / "src/qvimageloader.cpp").read_text()
        item = (ROOT / "src/qvgraphicsimageitem.cpp").read_text()
        self.assertRegex(loader, r"svgData\s*=\s*QvColor::prepareSvg\(")
        self.assertIn("svgRenderer.load(svgData)", loader)
        self.assertIn("vectorImage.encodedData = svgData", loader)
        self.assertIn("svgRenderer.render(&previewPainter", loader)
        worker = item.split("QSvgRenderer *cachedWorkerSvgRenderer", 1)[1].split(
            "\n}", 1
        )[0]
        self.assertIn("renderer->load(image.encodedData)", worker)
        self.assertIn("cachedWorkerSvgRenderer(request.vectorImage)", item)

    def test_ctest_registration(self):
        cmake = (ROOT / "tests/CMakeLists.txt").read_text()
        for gate in ("FovelleSvgCssStatic", "FovelleSvgCssDynamic"):
            self.assertRegex(cmake, re.compile(r"add_test\(NAME " + gate + r"\b"))
        for case in ("testSvgCssTheme", "testSvgCssZoomTile", "testSvgCssFallback",
                     "testSvgCssWideColor"):
            self.assertIn(case, cmake)


if __name__ == "__main__":
    unittest.main()
