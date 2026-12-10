#!/usr/bin/env python3
"""Check conversion startup and verify the deployed app without developer Qt paths."""
import argparse
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]


class DockContract(unittest.TestCase):
    def test_worker_platform(self):
        source = (ROOT / "src/conversioncommand.cpp").read_text()
        startup = source.split("if (workerMode) {", 1)[1].split("} else {", 1)[0]
        self.assertLess(startup.index('qputenv("QT_QPA_PLATFORM", "offscreen")'),
                        startup.index("std::make_unique<QGuiApplication>"))
        self.assertEqual(source.count("QT_QPA_PLATFORM"), 1)
        self.assertIn("std::make_unique<QCoreApplication>", source)
        self.assertIn("QVApplication app(argc, argv);", (ROOT / "src/main.cpp").read_text())

    def test_offscreen_plugin_is_packaged(self):
        cmake = (ROOT / "CMakeLists.txt").read_text()
        self.assertIn("Qt${QT_VERSION_MAJOR}::QOffscreenIntegrationPlugin", cmake)
        self.assertIn('$<TARGET_BUNDLE_DIR:${PROJECT_NAME}>/Contents/PlugIns/platforms', cmake)
        qmake = (ROOT / "qView.pro").read_text()
        self.assertIn("QT_INSTALL_PLUGINS", qmake)
        self.assertIn("offscreen_platform.path = Contents/PlugIns/platforms", qmake)
        self.assertIn("QMAKE_BUNDLE_DATA += offscreen_platform", qmake)
        verifier = (ROOT / "dist/scripts/verify-macos-bundle.py").read_text()
        for plugin in ("libqcocoa.dylib", "libqoffscreen.dylib"):
            self.assertIn(plugin, verifier)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--installed-bundle", type=Path)
    args = parser.parse_args()
    if args.installed_bundle:
        bundle = str(args.installed_bundle.resolve())
        commands = (
            ["/usr/bin/codesign", "--verify", "--deep", "--strict", bundle],
            [sys.executable, str(ROOT / "dist/scripts/verify-macos-bundle.py"), bundle],
            ["/usr/bin/xcrun", "swift", str(ROOT / "tests/conversion_dock_probe.swift"), bundle],
        )
        for command in commands:
            subprocess.run(command, check=True, timeout=90)
        print("PASS DD06 signed installed bundle, platform plugins, and AppKit checks")
        return 0
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(DockContract)
    return int(not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful())


if __name__ == "__main__":
    sys.exit(main())
