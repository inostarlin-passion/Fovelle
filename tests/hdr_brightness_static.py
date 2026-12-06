"""Static acceptance checks for native HDR brightness."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = "\n".join((ROOT / 'src' / path).read_text() for path in
                   ('cocoahdr.mm', 'cocoametalrenderer.mm', 'cocoaimageutils.mm'))
VIEW = (ROOT / 'src/nativeimagepresentation.cpp').read_text()

class BrightnessSourceContracts(unittest.TestCase):
    def test_BR01_opening_has_no_brightness_ramp(self):
        body = SOURCE.split('void presentPersistentSurface()')[1].split('void installPersistentSurface')[0]
        self.assertIn('state.transitionProgress = 1.0F;', body)
        self.assertIn('firstVisibleFrameUsesFinalHeadroom.store(true)', body)
        self.assertIn('applyPresentationTarget(false)', body)
        self.assertNotIn('FOVELLE_HDR_FADE_MS', SOURCE)

    def test_BR02_bezier(self):
        body = SOURCE.split('qreal QVCocoaFunctions::easedHDRTransition')[1].split('qreal QVCocoaFunctions::hdrBrightnessProgress')[0]
        for token in ('0.42', '0.58', 'x < bounded', '48'):
            self.assertIn(token, body)
    def test_BR03_legacy_metal_retargets_from_presented_headroom(self):
        body = SOURCE.split('void updateMetalHeadroom(')[1].split('void updateDrawableHeadroom')[0]
        self.assertIn('metalHeadroomFrom = frameFlow->presentedHeadroom.load()', body)
        self.assertIn('advanceHDRBrightnessClock(presentedAt', body)
        self.assertIn('if (!presentationState->firstFramePresented', body)

    def test_BR04_accessibility(self):
        self.assertRegex(SOURCE, r'if\s*\(reduceMotion\)\s*return\s+1\.0')
        self.assertIn('NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion', SOURCE)
    def test_BR05_highlights(self):
        body = SOURCE.split('static CIImage *hdrBrightnessImage')[1].split('QVector<float> sampleLinearHDRImage')[0]
        self.assertRegex(body, r'if\s*\(progress\s*>=\s*1\.0F\)\s*return\s+hdr;')
        for token in ('CIDissolveTransition',
                      'imageByApplyingGainMap', 'toneMapHeadroom'):
            self.assertIn(token, body)
        for token in ('smoothstep', 'ceiling /', 'max(high.r'):
            self.assertNotIn(token, body)
        self.assertIn('kCIContextWorkingColorSpace : (id)outputColorSpace', SOURCE)
    def test_BR06_current_headroom(self):
        body = SOURCE.split('qreal QVCocoaFunctions::displayHeadroomForRendering')[1].split('bool QVCocoaFunctions::isFinalHDRFrameReadyForReveal')[0]
        self.assertIn('Q_UNUSED(potentialHeadroom)', body)
        self.assertIn('std::isfinite(currentHeadroom)', body)
        self.assertIn('headroomMonitor->setInterval(100)', SOURCE)
    def test_BR07_lifecycle(self):
        self.assertIn('owner->applyPresentationTarget(false)', SOURCE)
        self.assertIn('(imageIsHDR && state.transitionProgress < 0.999F)', SOURCE)
        self.assertIn('state.firstFramePresented && state.presentationActiveRequested', VIEW)
        body = SOURCE.split('void revealAfterPresentation')[1].split('void scheduleHDRPreparation')[0]
        self.assertIn('!presentationState->hdrPrepared', body)
        self.assertIn('gate->generation != frameGeneration', body)
    def test_BR08_cache(self):
        body = SOURCE.split('void schedulePersistentSurfacePreparation')[1].split('int maximumFramesPerSecondForCurrentDisplay')[0]
        self.assertIn('image->hdrCIImage()', body)
        self.assertIn('gate->surfaceSerial.load() == serial', body)
        self.assertIn('if (owner && gate->surfaceSerial.load() == serial)', body)
        self.assertNotIn('state.displayRenderingHeadroom', body)


class ColorRegressionSourceContracts(unittest.TestCase):
    def test_CR01_endpoint_identity(self):
        body = SOURCE.split('static CIImage *hdrBrightnessImage')[1].split('static CIImage *hdrDisplayEndpoint')[0]
        self.assertRegex(body, r'if\s*\(progress\s*>=\s*1\.0F\)\s*return\s+hdr;')
        self.assertNotIn('smoothstep', body)
        self.assertNotIn('CIColorKernel', body)
    def test_CR02_platform_adaptation(self):
        body = SOURCE.split('static CIImage *hdrDisplayEndpoint')[1].split('QVector<float> sampleLinearHDRImage')[0]
        for value in ('headroom >= contentHeadroom', 'imageByApplyingGainMap', 'toneMapHeadroom'):
            self.assertIn(value, body)
        for value in ('CIToneMapHeadroom', 'inputSourceHeadroom', 'inputTargetHeadroom'):
            self.assertIn(value, SOURCE)
        self.assertIn('preparedDisplayImage(state.targetHeadroom)', SOURCE)

    def test_CR03_real_image_oracle(self):
        tests = (ROOT / 'tests/tst_qviewtests.cpp').read_text()
        self.assertIn('testHDRColorFidelity_data()', tests)
        self.assertIn('headroom, 1, true', tests)
        self.assertIn('mismatched_pixels=%3/4096', tests)
        for name in ('gain-map-jpeg', 'processed-dng', 'plain-dng', 'nef'):
            self.assertIn(name, tests)
    def test_CR04_materialized_cache(self):
        self.assertIn('[CIImage imageWithCGImage:impl->persistentImage]', SOURCE)
        tests = (ROOT / 'tests/tst_qviewtests.cpp').read_text()
        self.assertIn('renderer.probePersistentHDRPixels()', tests)
        self.assertIn('Materialized HDR layer changes decoded endpoint colors', tests)

if __name__ == '__main__':
    unittest.main(verbosity=2)
