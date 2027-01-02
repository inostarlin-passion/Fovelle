"""Check editor focus wiring and the configured CTest inventory."""

import argparse
import json
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[1]
LOCAL_TESTS = {
    "FovelleAboutPresentation",
    "FovelleAcceleration",
    "FovelleApplicationCliStartup",
    "FovelleApplicationEvents",
    "FovelleComparisonStability",
    "FovelleConversionDimensions",
    "FovelleConversionDock",
    "FovelleConversionDockStatic",
    "FovelleConversionOpening",
    "FovelleDefaultFitScrollBars",
    "FovelleDocumentState",
    "FovelleFileInfoLocalizationAudit",
    "FovelleFileOperationRegressions",
    "FovelleFillWindowScrollBars",
    "FovelleFrameThumbnails",
    "FovelleGestureBursts",
    "FovelleGoToolsRegressions",
    "FovelleHDRInteractionDynamic",
    "FovelleHDRInteractionStatic",
    "FovelleHDRNavigation",
    "FovelleHdrHeifDecoding",
    "FovelleHdrHeifPlayback",
    "FovelleHistogram",
    "FovelleImageLoaderLifecycle",
    "FovelleLocalWindows",
    "FovelleMovieSeek",
    "FovelleNativeZoomUpdateBudget",
    "FovelleNavigationHintViewport",
    "FovelleOpenUrlAudit",
    "FovellePanMotion",
    "FovellePanTiming",
    "FovellePerformanceCatalog",
    "FovellePerformanceContracts",
    "FovellePerformanceFrameStatistics",
    "FovellePerformanceVectorReuse",
    "FovellePreloadScenarios",
    "FovellePreloadVisible",
    "FovellePreloadWindow",
    "FovellePreviewRegressions",
    "FovelleRawSamples",
    "FovelleRefresh120Statistics",
    "FovelleResponsiveUi",
    "FovelleResponsiveUiStatic",
    "FovelleScrollBarSeparation",
    "FovelleScrollHelper",
    "FovelleSettingsFocus",
    "FovelleSettingsGeneralScrollbar",
    "FovelleSettingsShortcuts",
    "FovelleSvgCssDynamic",
    "FovelleSvgCssStatic",
    "FovelleThumbnailCacheBudget",
    "FovelleThumbnailTitleCorrections",
    "FovelleViewportInteraction",
    "FovelleWindowInteractionAudit",
    "fovelle_architecture_core",
}
PILLOW_TESTS = {"FovelleOutputEstimates", "FovelleSvgConversion", "FovelleAvifSequenceConversion"}
REGRESSION_TESTS = {
    "FovelleArchitectureBoundaries", "FovelleConversionBatchQueue",
    "FovellePortableHDR", "FovelleConversion", "FovelleThumbnailDynamic",
    "FovelleAboutUpdate",
}
UPDATE_TESTS = {"FovelleAboutUpdate", "FovelleUpdateInstall"}
COMPARISON_CASES = {
    "testCompareFirstLoadKeepsReference", "testCompareWheelOwnershipEnds", "testCompareZoomHeadersCoalesce",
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
    parser.add_argument("--update-install", action="store_true")
    parser.add_argument("--without-translations", action="store_true")
    args = parser.parse_args()
    check_focus()
    for workflow in ("build.yml", "release.yml"):
        source = (ROOT / ".github" / "workflows" / workflow).read_text()
        assert "-DFOVELLE_REGRESSION_TESTS=ON" in source, workflow
    listing = subprocess.check_output(
        [args.ctest, "--test-dir", args.build_directory, "--show-only=json-v1"], text=True)
    registrations = {test["name"]: test for test in json.loads(listing)["tests"]}
    names = set(registrations)
    expected = LOCAL_TESTS.copy()
    cache = (Path(args.build_directory) / "CMakeCache.txt").read_text()
    if "CMAKE_GENERATOR:INTERNAL=Ninja" in cache:
        expected.add("FovelleOffscreenIncrementalBuild")
    if "FOVELLE_ENABLE_NATIVE_DRAG_REPRODUCTION:BOOL=ON" in cache:
        expected.add("FovelleNativeDragReproduction")
    if args.regression or names & PILLOW_TESTS:
        expected |= PILLOW_TESTS
    if args.regression or args.extended:
        expected |= REGRESSION_TESTS
        if not args.without_translations:
            expected.add("FovelleUiCatalogAudit")
    if args.update_install:
        expected |= UPDATE_TESTS
    if args.extended:
        expected.add("FovelleTests")
        # Extended alone permits omitting Pillow and the portable HDR fixtures.
        expected -= {"FovelleConversion", "FovellePortableHDR"} - names
        if not args.update_install:
            expected.remove("FovelleAboutUpdate")
        assert expected <= names, sorted(expected - names)
    else:
        assert names == expected, sorted(names ^ expected)
    comparison = registrations["FovelleComparisonStability"]
    assert set(comparison["command"][1:]) == COMPARISON_CASES, comparison
    print(f"Editor focus, workflow options and {len(names)} CTest registrations verified.")


if __name__ == "__main__":
    main()
