from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]
class HDRSurfaceMetadata(unittest.TestCase):
    def test_task_owned_metadata(self):
        source=(ROOT/'src/cocoametalrenderer.mm').read_text()
        schedule=source.split('void schedulePersistentSurfacePreparation()')[1].split('int maximumFramesPerSecondForCurrentDisplay')[0]
        for token in ('state.contentHeadroom', 'CGImageCreateCopyWithContentHeadroom(',
                      'CGImageRelease(surface)', 'gate->surfaceSerial.load() == serial'):
            self.assertIn(token, schedule)
        self.assertNotIn('state.displayRenderingHeadroom', schedule)
        present = source.split('void presentPersistentSurface()')[1].split('void installPersistentSurface(')[0]
        self.assertIn('CGImageGetContentHeadroom(persistentImage)', present)
        self.assertIn('persistentImageLayer.contents = reinterpret_cast<id>(persistentImage)', present)
        self.assertIn('updatePersistentSurfaceGeometry(latestViewportSize, latestCorners)', present)
        self.assertTrue('FovelleHDRSurfaceMetadataDynamic' in (ROOT/'tests/CMakeLists.txt').read_text())
if __name__=='__main__': unittest.main()
