from pathlib import Path
import unittest
ROOT = Path(__file__).resolve().parents[1]
class HeadroomRestore(unittest.TestCase):
    def test_persistent_identity(self):
        source = (ROOT/'src/cocoametalrenderer.mm').read_text()
        monitor = source.split('QObject::connect(headroomMonitor')[1].split('headroomMonitor->start()')[0]
        self.assertIn('refreshDisplayHeadroom()', monitor)
        self.assertNotIn('discardPersistentSurface', monitor)
        schedule = source.split('void schedulePersistentSurfacePreparation()')[1].split('int maximumFramesPerSecondForCurrentDisplay')[0]
        self.assertNotIn('state.displayRenderingHeadroom', schedule)
        for term in ('maximumPersistentBytes', 'gate->surfaceSerial.load() == serial',
                     '#ifdef FOVELLE_HDR_SURFACE_TESTING'):
            self.assertIn(term, schedule)
        cmake=(ROOT/'tests/CMakeLists.txt').read_text()
        self.assertTrue('FovelleHDRHeadroomRestoreDynamic' in cmake)
        self.assertTrue('FOVELLE_HDR_SURFACE_TESTING' in (ROOT/'cmake/Components.cmake').read_text())
if __name__ == '__main__': unittest.main()
