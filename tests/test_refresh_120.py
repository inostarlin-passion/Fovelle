"""Regression cases for the screen-cadence acceptance gate."""

import json
import unittest

from check_refresh_120 import check, evaluate


def sample(n=120):
    times = [round(i * 1_000_000 / 120) for i in range(n)]
    screen = [t + 16667 for t in times]
    return dict(mode='zoom', run=0, backend='sdr', width=1920, moves=n, writes=n, paintMoves=0,
                changes=screen, samples=[[t, 0] for t in screen], window=list(screen),
                targets=[t + 8300 for t in times], input_us=[500] * n, arrivals=times)


class TestRefresh120(unittest.TestCase):
    def test_complete(self):
        for n in (120, 720):
            for kind in ('sdr', 'hdr', 'svg', 'eps', 'large'):
                row = sample(n)
                row['backend'] = 'sdr' if kind == 'large' else kind
                if kind in ('svg', 'eps'):
                    row.update(writes=0, paintMoves=n)
                self.assertTrue(evaluate(row, kind, 'zoom', n, 1920, 0)['passed'])

    def test_matrix_rows_and_hdr_evidence(self):
        rows = [json.dumps(dict(sample(), backend='hdr', run=i)) for i in range(3)]
        log = (' CADENCE_SOURCE QSize(8064, 6048)\n CADENCE_BACKEND "hdr" 7.94 390168576 0\n'
               + ''.join(' CADENCE ' + row + '\n' for row in rows)
               + 'Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted')
        self.assertTrue(check(log, 'hdr', 'zoom', 120, 1920)['passed'])
        for bad in ('7.94 0', '1 390168576'):
            with self.assertRaises(ValueError):
                check(log.replace('7.94 390168576', bad), 'hdr', 'zoom', 120, 1920)
        with self.assertRaises(ValueError):
            check(log.replace('8064', '4616'), 'hdr', 'zoom', 120, 1920)

    def test_count_alone_is_insufficient(self):
        for channel in ('targets', 'changes'):
            row = sample()
            row[channel][68] += 6000
            row['samples'] = [[t, 0] for t in row['changes']]
            result = evaluate(row, 'sdr', 'zoom', 120, 1920, 0)
            self.assertFalse(result['passed'])
            self.assertEqual(result['drive' if channel == 'targets' else 'screen']['gaps'], [67])

    def test_truncation_profile_wrong_path_and_extra_frames(self):
        for field, value in [('moves', 119), ('writes', 119), ('samples', []),
                             ('profileOnly', True), ('mode', 'pan'), ('backend', 'other'),
                             ('window', []), ('arrivals', []), ('input_us', [9000] * 120)]:
            with self.subTest(field=field):
                row = sample()
                row[field] = value
                self.assertFalse(evaluate(row, 'sdr', 'zoom', 120, 1920, 0)['passed'])
        for frames in (119, 121):
            row = sample()
            row.update({k: sample(frames)[k] for k in ('samples', 'changes', 'window')})
            self.assertFalse(evaluate(row, 'sdr', 'zoom', 120, 1920, 0)['passed'])
        with self.assertRaises(ValueError):
            check('Totals: 3 passed, 0 failed, 0 skipped', 'sdr', 'zoom', 120, 1920)

    def test_slow_start_and_phase_drift(self):
        for offset, step in ((34000, 0), (16667, 100)):
            row = sample()
            row['changes'] = [t + offset + step * i for i, t in enumerate(row['arrivals'])]
            row['samples'] = [[t, 0] for t in row['changes']]
            self.assertFalse(evaluate(row, 'sdr', 'zoom', 120, 1920, 0)['passed'])


if __name__ == '__main__':
    unittest.main()
