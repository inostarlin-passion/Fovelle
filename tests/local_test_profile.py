"""Check editor focus wiring and the configured CTest inventory."""

import argparse
import json
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[1]
ARCHITECTURE_TESTS = {
    "FovelleArchitectureBoundaries", "FovelleImageLoaderLifecycle", "FovelleScrollHelper",
    *(f"fovelle_architecture_{component}"
      for component in ("async", "core", "platform", "viewport", "thumbnail", "conversion")),
}
GENERAL_SCROLLBAR_TESTS = {
    "FovelleSettingsGeneralScrollbar", "FovelleSettingsGeneralScrollbarStatic",
}
SCROLL_CONVERSION_TESTS = {
    "FovelleConversionBatchQueue", "FovelleScrollBarCoverage", "FovelleScrollConversionStatic",
}
LOCAL_TESTS = {
    "FovelleConversionOpening", "FovelleConversionOpeningStatic", "FovelleLocalWindows",
    "FovelleLocalGraphics", "FovelleLocalImageCore", "FovelleLocalFileInfo",
    "FovelleLocalAbout", "FovelleLocalContracts", "FovelleHDRNavigationStatic",
    "FovelleComparisonStability", "FovelleFormatContracts", "FovelleConversionAndComparisonFollowup",
}
REGRESSION_TESTS = {
    "FovelleFastTests", "FovelleComparison16KHDR", "FovelleThumbnailDynamic",
    "FovelleSettingsLayout", "FovelleConversionLifecycle", "FovelleRegressionContracts",
    "FovelleHDRNavigation", "FovelleHDRNavigationStatic", "FovelleComparisonStability",
    "FovelleFormatContracts", "FovelleConversionAndComparisonFollowup",
}
COMPARISON_CASES = {
    "testCompareCommandSpacing", "testCompareFileSpacing", "testCompareFirstLoadKeepsReference",
    "testCompareReplacementKeepsReference", "testCompareDividerRefitsReference",
}


def check_focus():
    source = (ROOT / "src" / "conversiondialog.cpp").read_text()
    assert "setFocusPolicy(Qt::ClickFocus)" in source, "Missing neutral panel focus"
    present = source.split("void presentEditor()", 1)[1].split("\n    }", 1)[0]
    assert present.index("setFocus(Qt::OtherFocusReason)") < present.index("bringForward();")
    for opening in ("void configure(", "void presentPreparedSingle()"):
        body = source.split(opening, 1)[1].split("\n    }", 1)[0]
        assert "presentEditor();" in body


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ctest")
    parser.add_argument("build_directory")
    profile = parser.add_mutually_exclusive_group()
    profile.add_argument("--regression", action="store_true")
    profile.add_argument("--extended", action="store_true")
    args = parser.parse_args()
    check_focus()
    for workflow in ("build.yml", "release.yml", "release-compatibility.yml"):
        source = (ROOT / ".github" / "workflows" / workflow).read_text()
        assert "-DFOVELLE_REGRESSION_TESTS=ON" in source, workflow
    listing = subprocess.check_output(
        [args.ctest, "--test-dir", args.build_directory, "--show-only=json-v1"], text=True)
    registrations = {test["name"]: test for test in json.loads(listing)["tests"]}
    names = set(registrations)
    required = GENERAL_SCROLLBAR_TESTS | ARCHITECTURE_TESTS
    assert required <= names, sorted(required - names)
    if args.extended or args.regression:
        assert SCROLL_CONVERSION_TESTS <= names, sorted(SCROLL_CONVERSION_TESTS - names)
    if args.extended:
        assert {"FovelleTests", "FovelleComparisonDynamic"} <= names, names
        assert "FovelleLocalWindows" not in names and "FovelleFastTests" not in names
    elif args.regression:
        assert REGRESSION_TESTS <= names, sorted(REGRESSION_TESTS - names)
        assert "FovelleLocalWindows" not in names
    else:
        expected = LOCAL_TESTS | required
        assert names == expected, sorted(names ^ expected)
    comparison = registrations["FovelleComparisonStability"]
    assert set(comparison["command"][1:]) == COMPARISON_CASES, comparison
    print(f"Editor focus, workflow options and {len(names)} CTest registrations verified.")


if __name__ == "__main__":
    main()
