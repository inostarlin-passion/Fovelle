import unittest

from compare_interaction_frames import evaluate, intervals
from check_sample_frames import check


class InteractionFrames(unittest.TestCase):
    def test_sample_frame_gate(self):
        times = [i * 8_333_333 for i in range(160)]
        row = dict(input_ns=times, capture_ns=times, hz=120, late=0, extra=0,
                   submissions=192, backend="hdr", operation="pan", motion_paints=0,
                   idle=[], repeated=[], other=[], duration_us=1333333)
        self.assertTrue(check(row)["passed"])
        self.assertTrue(check(dict(row, backend="vector", motion_paints=192))["passed"])
        for change in (dict(backend="other"), dict(backend="vector"), dict(hz=60),
                       dict(late=1), dict(extra=1), dict(submissions=191),
                       dict(duration_us=1600000), dict(capture_ns=times[:-1]),
                       dict(input_ns=times[1:]),
                       dict(capture_ns=times[:-1] + [times[-1] + 5_000_000])):
            self.assertFalse(check(dict(row, **change))["passed"])
        with self.assertRaises(ValueError):
            check(dict(row, capture_ns=times[::-1]))

    def test_missing_or_duplicate(self):
        for times in ([], [1], [1, 1], [2, 1]):
            with self.assertRaises(ValueError):
                intervals(times)

    def test_refresh_coverage_and_strict_rate(self):
        times = [i * 8_333_333 for i in range(160)]
        row = dict(input_ns=times, capture_ns=times, duration_us=1333333, hz=120)
        self.assertTrue(evaluate(row)["passed"])
        for missing in (0, 80, 159):
            result = evaluate(dict(row, capture_ns=times[:missing] + times[missing + 1:]))
            self.assertFalse(result["smooth"])
            self.assertEqual(result["capture"]["long"], int(missing == 80))
        slow = evaluate(dict(row, capture_ns=[i * 8_333_334 for i in range(160)]))
        self.assertTrue(slow["smooth"])
        self.assertFalse(slow["passed"])
        self.assertFalse(evaluate(dict(row, hz=60))["passed"])


if __name__ == "__main__":
    unittest.main()
