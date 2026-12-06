from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]
class HDRSurfaceMetadata(unittest.TestCase):
    def test_task_owned_metadata(self):
        source=(ROOT/'src/cocoametalrenderer.mm').read_text()
        preparation = source.split('void scheduleHDRPreparation(')[1].split(
            'void render(const QSize')[0]
        for token in ('state.contentHeadroom', 'imageWithMTLTexture',
                      'gate->surfaceSerial.load() != serial'):
            self.assertIn(token, preparation)
        self.assertNotIn('state.displayRenderingHeadroom', preparation)
        render = source.split('bool renderToDrawable(')[1].split('void set', 1)[0]
        self.assertIn('const float taggedHeadroom = state.targetHeadroom', render)
        self.assertIn('updateDrawableHeadroom(taggedHeadroom)', render)
        self.assertIn('presentedHeadroom.store(submittedHeadroom)', render)
        self.assertTrue('FovelleHDRSurfaceMetadataDynamic' in (ROOT/'tests/CMakeLists.txt').read_text())
if __name__=='__main__': unittest.main()
