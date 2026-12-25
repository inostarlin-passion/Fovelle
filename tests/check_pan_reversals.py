"""Validate native120 testTrackpadPan logs recorded with FOVELLE_PAN_GESTURE=reverse."""
import json
import math
import sys
from pathlib import Path


def p95(values):
    return sorted(values)[math.ceil(len(values) * .95) - 1]


def main(paths):
    first, reverse = [], []
    missed = gaps = intervals = 0
    for path in paths:
        lines = Path(path).read_text().splitlines()
        traces = [json.loads(line.split(" PAN_TIMELINE ")[1])
                  for line in lines if " PAN_TIMELINE {" in line]
        rows = [json.loads(line.split(" TRACKPAD_PAN ")[1])
                for line in lines if " TRACKPAD_PAN {" in line]
        if (len(traces) != 2 or [r["hdr"] for r in rows] != [False, True]
                or not any("0 failed, 0 skipped" in line for line in lines)):
            raise SystemExit(f"{path}: missing SDR/HDR data or failed QtTest")
        for trace, row in zip(traces, rows):
            events = trace["events"]
            period = row["period_p50_ms"] / 1000
            if not (row["capture_available"] and row["bounds_match"] and row["inputs_match"]
                    and row["geometry_writes"] == row["pan_requests"] == len(events) == 216
                    and row["paints"] == row["extra_submissions"] == 0 and not row["clock_running"]
                    and row["driver_hz"] == row["display_hz"] == 120):
                raise SystemExit(f"{path}: invalid capture or geometry")
            frames = [(time, value) for time, status, value in trace["frames"]
                      if status == 0 and time >= events[0][0]]
            # Establish the palette of the ten positions from the first stroke.
            palette = [row["initial_image"]] + [value for _, value in frames[:9]]
            if "0" in palette or len(set(palette)) != 10:
                raise SystemExit(f"{path}: ambiguous calibration")
            expected = [palette[9 - abs(9 - i % 18)] for i in range(1, 109)]
            if [value for _, value in frames[:108]] != expected:
                raise SystemExit(f"{path}: missing, repeated or out-of-order finger position")
            first.append((frames[0][0] - events[0][0]) / period)
            delays = []
            for i in range(9, 108, 9):
                edge = 9 if (i // 9) % 2 else 0
                back = 8 if edge else 1
                # Require an actual captured extremum followed by the first
                # returning position. Never pair across a missing screen sample.
                candidates = [(t - events[i][0]) / period
                              for (_, a), (t, b) in zip(frames, frames[1:])
                              if a == palette[edge] and b == palette[back]
                              and events[i][0] <= t < events[i][0] + 5 * period]
                delays.append(candidates[0] if len(candidates) == 1 else math.inf)
            reverse.extend(delays)
            missed += delays.count(math.inf)
            # Count all observed long intervals, even those with late input.
            contact = [t for t, _ in frames[:108]]
            long = sum(t - prev > 1.5 * period for prev, t in zip(contact, contact[1:]))
            gaps += long
            intervals += len(contact) - 1
            print(path, "HDR" if row["hdr"] else "SDR", "first_ms", round(first[-1]*period*1000, 3),
                  "reverse_ms", [round(d*period*1000, 3) for d in delays], "long", long)
    if not first or intervals <= 0:
        raise SystemExit("Provide reverse gesture logs")
    print(f"first n={len(first)} p95={p95(first):.4f}T, reversal n={len(reverse)} "
          f"p95={p95(reverse):.4f}T, unmatched={missed}, gaps={gaps}/{intervals}")
    if missed or max(p95(first), p95(reverse)) > 2 or gaps / intervals >= .01:
        raise SystemExit("Pan screen acceptance failed")


if __name__ == "__main__":
    main(sys.argv[1:])
