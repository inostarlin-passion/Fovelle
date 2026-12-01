"""Source and build boundaries for the architecture acceptance criteria."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parent.parent


def read(path):
    return (ROOT / path).read_text()


class ArchitectureBoundaries(unittest.TestCase):
    def test_A01_window_controllers(self):
        window = read("src/mainwindow.cpp")
        for service in ("FileOperations", "WindowSession", "FileNavigation"):
            path = f"src/{service.lower()}.cpp"
            self.assertNotIn("mainwindow.h", read(path))
            self.assertIn(service + "::", window)

    def test_A05_viewport(self):
        view = read("src/qvgraphicsview.cpp")
        for interface in ("ZoomPolicy", "ViewportLayout", "ViewportInput"):
            self.assertIn(interface + "::", view)
        self.assertIn("fovelle_viewport", read("cmake/Components.cmake"))

    def test_A07_platform(self):
        for path, definition in {
            "cocoawindow.mm": "QVCocoaFunctions::setWindowTheme(",
            "cocoaimagedecoder.mm": "QVCocoaFunctions::readImageWithImageIO(",
            "cocoahdr.mm": "QVCocoaFunctions::effectiveHDRHeadroom(",
            "cocoametalrenderer.mm": "struct QVCocoaFunctions::HDRRenderer::Impl",
        }.items():
            self.assertIn(definition, read("src/" + path))

    def test_A09_core_configuration_and_data(self):
        for module in ("qvimagecore", "qvfileenumerator"):
            self.assertNotRegex(read(f"src/{module}.cpp"), r"\bqvApp\b|qvapplication\.h")
        for module in ("qvimagecore", "qvimageloader", "qvmovie"):
            self.assertNotRegex(read(f"src/{module}.h"), r"QVCocoaFunctions|qvcocoafunctions")
        self.assertIn("ImageCoreSettings", read("src/qvimagecore.h"))

    def test_A11_build_graph(self):
        components = read("cmake/Components.cmake")
        build = read("tests/CMakeLists.txt")
        for target in ("fovelle_core", "fovelle_platform", "fovelle_conversion",
                       "fovelle_viewport", "fovelle_ui"):
            self.assertRegex(components, rf"\b{target}\b")
        self.assertNotRegex(build, r"\.\./src/(?:mainwindow|imageconversion|qvimagecore|qvgraphicsview)\.cpp")
        self.assertIn("target_link_libraries(fovelle_tests PRIVATE fovelle_ui", build)
        for target in ("core", "platform", "conversion", "viewport", "thumbnail", "async"):
            self.assertRegex(build, rf"\b{target}\b")
        for consumer, forbidden in (("core", "ui"), ("platform", "ui"), ("conversion", "ui")):
            self.assertNotRegex(components, rf"target_link_libraries\(fovelle_{consumer}[^)]*fovelle_{forbidden}")
        self.assertRegex(components, r"target_link_libraries\(fovelle_conversion\s[^)]*\bPRIVATE\b[^)]*\bpng_static\b")

    def test_A14_delivery_and_shutdown(self):
        self.assertNotIn("QCoreApplication::instance", read("src/asyncwork.h"))
        self.assertIn("QObject &receiver", read("src/asyncwork.h"))
        self.assertIn("class Executor", read("src/asyncwork.h"))
        impl = read("src/asyncwork.cpp")
        self.assertIn("admissionMutex", impl)
        self.assertIn("remaining()", impl)
        self.assertIn("std::_Exit", impl)

    def test_A17_conversion(self):
        for path, definition in {
            "conversionplanning.cpp": "QJsonObject preflight(",
            "conversionexecution.cpp": "QJsonObject execute(",
            "conversionprotocol.cpp": "QJsonObject decode(",
            "conversionprocess.cpp": "QJsonObject callWorker(",
            "conversioncommand.cpp": "int runCommand(",
        }.items():
            self.assertIn(definition, read("src/" + path))
        self.assertIn('"conversioncommand.h"', read("src/main.cpp"))

    def test_A20_ui_boundaries(self):
        strip = read("src/qvthumbnailstrip.h") + read("src/qvthumbnailstrip.cpp")
        self.assertNotRegex(strip, r"MainWindow|QVGraphicsView|\bqvApp\b")
        self.assertIn("messageRequested", strip)
        view = read("src/qvgraphicsview.h")
        public = view.split("public:", 1)[1].split("signals:", 1)[0]
        self.assertNotRegex(public, r"setHDRPresentationActive|nativeMetalRendererDiagnostics|setHDRNavigationOverlay")
        self.assertIn("NativeImagePresentation &nativePresentation()", public)


if __name__ == "__main__":
    unittest.main()
