#!/usr/bin/env python3
"""Check the navigation, file admission, and single-source renderer contracts."""
from format_coverage import ROOT


def source(name):
    return (ROOT / "src" / name).read_text()


def main():
    core = source("qvimagecore.cpp")
    loader = source("qvimageloader.cpp")
    native = source("cocoaimagedecoder.mm")
    metal = source("cocoametalrenderer.mm")
    assert "discardPreloadsExcept(path)" in core
    assert "consecutiveNavigationSteps >= 2" in core
    assert "seenPaths.contains" in core
    assert "seenPaths.insert" in core
    discard = loader.split("void QVImageLoader::discardPreloadsExcept", 1)[1].split(
        "void QVImageLoader::", 1
    )[0]
    assert "it->priority > 0" in discard and "detach(*it)" in discard
    assert "it.key() != target" in discard
    assert 'CFEqual(type, CFSTR("public.svg-image"))' in native
    admission = loader.split("QVImageLoader::preloadAdmissionForFile", 1)[1].split(
        "QVImageLoader::Result", 1
    )[0]
    assert "if (!native.recognized || needsFallbackSize)" in admission
    assert admission.index("if (!native.recognized || needsFallbackSize)") < admission.index(
        "ImageDecoding::Reader reader"
    )
    sdr = metal.split("CIImage *tiledSDRImageForTexture(", 1)[1].split(
        "void revealAfterPresentation(", 1
    )[0]
    assert sdr.index("if (CIImage *single") < sdr.index("sourceToTextureTransform")
    assert sdr.index("return imageForTexture(single") < sdr.index("sourceToTextureTransform")
    zoom = source("qvgraphicsview.cpp").split(
        "void QVGraphicsView::commitZoomImmediately", 1
    )[1].split("void QVGraphicsView::zoomRelative", 1)[0]
    zoom = " ".join(zoom.split())
    assert "viewportUpdateMode() != NoViewportUpdate" in zoom
    assert "const bool suspendUpdates = paintsQtImage" in zoom
    assert "stableScrollLayout && viewportUpdateMode() == FullViewportUpdate" in zoom
    assert zoom.count("if (suspendUpdates)") == 2
    assert "if (paintsQtImage &&" in zoom
    assert "overflowsBothAxes(plan.targetContentSize)" in zoom
    assert "if (!stableScrollLayout)" in zoom
    print("PASS navigation, admission, Metal and native viewport performance contracts")


if __name__ == "__main__":
    main()
