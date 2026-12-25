#!/usr/bin/env python3
"""Static acceptance checks for image-boundary hints and focus-safe rendering."""

from __future__ import annotations

import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


def check(identifier: str, passed: bool, detail: str) -> bool:
    print(f"{'PASS' if passed else 'FAIL'} {identifier}: {detail}")
    return passed


def main() -> int:
    qv_view = read("src/qvgraphicsview.cpp")
    presentation = read("src/nativeimagepresentation.cpp")
    policy = read("src/filenavigation.cpp")
    qv_view_h = read("src/qvgraphicsview.h")
    image_core = read("src/qvimagecore.cpp")
    mainwindow = read("src/mainwindow.cpp")
    mainwindow_h = read("src/mainwindow.h")
    cocoa = read("src/cocoametalrenderer.mm")
    cocoa_h = read("src/cocoametalrenderer.h")
    test_cpp = read("tests/tst_qviewtests.cpp")

    cases: list[bool] = []
    navigation = image_core.split("QVImageCore::GoToFileResult QVImageCore::goToFile(", 1)[1]
    navigation = navigation.split("bool QVImageCore::hasPreviousFile()", 1)[0]
    cases.append(check(
        "S01",
        "FileNavigation::destination(" in navigation
        and bool(re.search(
            r"case Mode::Previous:.*?if \(!currentInFolder \|\| current == 0\).*?return \{.*?-1, !wrap \};"
            r".*?case Mode::Next:.*?if \(current == fileCount - 1\).*?return \{.*?1, !wrap \};",
            policy, re.S,
        ))
        and navigation.index("return GoToFileResult::Unavailable;", navigation.index("if (destination.reachedEnd"))
            < navigation.index("QvAsync::run"),
        "Previous and Next return the boundary result before searching for a file",
    ))
    cases.append(check(
        "S02",
        bool(re.search(
            r"const bool hasCurrentPath = !currentFileDetails\.fileInfo\.filePath\(\)\.isEmpty\(\);"
            r".*?\(hasCurrentPath && newIndex == loadedIndex\).*?return GoToFileResult::Unchanged;"
            r".*?QvAsync::run.*?\(hasCurrentPath && candidate == loadedIndex\).*?break;",
            navigation,
            re.S,
        )),
        "Navigation skips the current index only if a file is open",
    ))
    single = "Only one image available"
    cases.append(check(
        "AC-NAV-HINT-SINGLE",
        "GoToFileResult::SingleImage" in qv_view
        and "navigationBoundaryReached(mode)" in qv_view
        and "origin == FileNavigation::Origin::User" in navigation
        and "fileList.size() == 1" in navigation
        and "thumbnailListingReady()" in navigation
        and f'tr("{single}")' in mainwindow
        and "testNavigationBoundaryHintFeedbackAndAppearance" in test_cpp,
        "Only a confirmed single image can cause a manual navigation hint",
    ))

    expected_translations = {
        "qview_zh_Hans.ts": "当前只有一张图片",
        "qview_zh_Hant.ts": "目前只有一張圖片",
        "qview_es.ts": "Solo hay una imagen disponible",
        "qview_ja.ts": "画像は1枚だけです",
    }
    localization_ok = True
    for filename, expected in expected_translations.items():
        catalog = ET.parse(ROOT / "i18n" / filename).getroot()
        messages = [
            message.findtext("translation")
            for context in catalog.findall("context")
            if context.findtext("name") == "MainWindow"
            for message in context.findall("message")
            if message.findtext("source") == single
            and message.find("translation").get("type") is None
        ]
        localization_ok &= messages == [expected]
    cases.append(check(
        "AC-NAV-HINT-LOCALIZED",
        localization_ok and "QAccessible::Alert" in mainwindow,
        "All four catalogs translate the shared accessible single-image message",
    ))

    appearance = (
        "QVCocoaFunctions::resolvedTheme(configuredTheme)" in mainwindow
        and 'QColor(242, 242, 242, 238)' in mainwindow
        and 'QColor(34, 34, 34, 232)' in mainwindow
        and "NavigationBoundaryHintAnimationDuration = 180" in mainwindow_h
        and "NavigationBoundaryHintDisplayDuration = 4000" in mainwindow_h
        and "viewport->height() - hintSize.height() - 24" in mainwindow
        and "setHDRBoundaryHintOverlay" in presentation
        and "boundaryHintLayer" in cocoa
        and "setBoundaryHintOverlay" in cocoa_h
        and "hintAppearance" in test_cpp
    )
    cases.append(check(
        "AC-NAV-HINT-APPEARANCE-ANIMATION",
        appearance and "testNavigationBoundaryHintFeedbackAndAppearance" in test_cpp,
        "Light/Dark theme, bottom placement, 180 ms fades, four-second dwell, and native HDR overlay are covered",
    ))

    focus_test = test_cpp.partition(
        "void WindowBehaviorTests::testViewportImageRemainsSharpAfterFocusLoss()"
    )[2].partition("\n}\n")[0]
    focus = (
        "renderer->setPresentationActive(active);" in presentation
        and "if (active != presentation->activeRequested)" in qv_view
        and "QEvent::WindowDeactivate" in mainwindow
        and "setHDRPresentationActive(false)" in mainwindow
        and "screen->grabWindow" in focus_test
        and "informationWindow.isActiveWindow()" in focus_test
        and "!window.isActiveWindow()" in focus_test
        and "!rendererState().presentationActiveRequested" in focus_test
        and "inactive.copy(contentRect) == focused.copy(contentRect)" in focus_test
    )
    cases.append(check(
        "AC-VIEWPORT-FOCUS-SHARP",
        focus,
        "a real top-level window deactivates the image window and screen pixels are compared, not QWidget::render output",
    ))

    native_visibility = presentation.partition(
        "bool NativeImagePresentation::nativeImageFullyVisible("
    )[2].partition("\n}\n")[0]
    sdr_reveal = cocoa.partition(
        "void revealPersistentSDRTileSurface("
    )[2].partition("\n    }\n")[0]
    transparent_background = (
        (ROOT / "tests/data/focus_transparency.png").is_file()
        and "fixture.hasAlphaChannel()" in focus_test
        and "usesNativeSDRMetalRenderer()" in focus_test
        and "state.usesPersistentSDRTileSurface" in focus_test
        and "QGraphicsView::NoViewportUpdate" in focus_test
        and "transparentBackgroundSample(inactive), focusedBackdrop" in focus_test
        and "state.firstFramePresented && state.layerOpacity >= 0.999F" in native_visibility
        and "if (persistentSDRTileSurfaceReady && !imageIsHDR)" in cocoa
        and "persistentSDRTileLayer.hidden = NO;" in sdr_reveal
        and "viewportBackgroundLayer.hidden = NO;" in sdr_reveal
        and "viewportBackgroundLayer.backgroundColor = layerColor;" in cocoa
    )
    cases.append(check(
        "AC-TRANSPARENT-RASTER-BACKGROUND",
        transparent_background,
        "transparent PNG pixels use a persistent native SDR layer with its opaque viewport background while inactive",
    ))

    return 0 if all(cases) else 1


if __name__ == "__main__":
    sys.exit(main())
