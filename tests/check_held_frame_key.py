"""Drive actual Qt shortcuts on the foreground window without waiting for a decoder."""

import argparse
import json
import math
import os
from pathlib import Path
import subprocess


def analyze(log):
    lines = [s for s in log.splitlines() if " HELD " in s]
    if len(lines) != 1:
        return dict(passed=False, error="Expected one HELD record. See the Qt test log.")
    row = json.loads(lines[0].split(" HELD ")[1])
    inputs = row["inputs"]
    limit = row["period"] * 1500  # 1.5 repeat periods, in microseconds
    result = dict(inputs=len(inputs), triggers=row["triggers"], peak_bytes=row["peak"])
    ok = ("0 failed, 0 skipped" in log and row["triggers"] == len(inputs)
          and row["peak"] <= 64 * 1024 * 1024)
    turn = row.get("turn", 0)
    # Each key has its own intentional initial repeat delay. Include the
    # interval across the direction change and the full wait after each delay.
    first_repeats = (2, turn + 2) if turn else (2,)
    result["input_gaps"] = sum(b - a > limit for i, (a, b) in
                               enumerate(zip(inputs, inputs[1:]), 2) if i not in first_repeats)

    def target(index):
        delta = 2 * turn - index if turn and index > turn else index
        return (row["start"] + delta * row["direction"]) % row["count"]

    for name in ("published", "paints"):
        samples = row[name]
        gaps = []
        for a, b in zip(samples, samples[1:]):
            start, when = a[0], a[2]
            for repeat in first_repeats:
                if start < repeat <= b[0]:
                    start, when = repeat, inputs[repeat - 1]
            gaps.append((start, b[0], (b[2] - when) / 1000))
        stalls = [g for g in gaps if g[2] > limit / 1000]
        delays = sorted((time - inputs[index - 1]) / 1000 for index, frame, time in samples
                        if frame == target(index))
        result[name] = dict(frames=len(samples), stalls=len(stalls),
                            max_gap_ms=max((g[2] for g in gaps), default=None),
                            p95_ms=delays[math.ceil(.95 * len(delays)) - 1] if delays else None,
                            max_ms=max(delays, default=None), long_intervals=stalls)
        ok &= (len(samples) == len(inputs) == len(delays) and not stalls
               and all(s[0] == i for i, s in enumerate(samples, 1)))
    result["passed"] = ok and result["input_gaps"] == 0
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("image", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--period", type=int, nargs="+", default=[33, 17])
    parser.add_argument("--start", type=int, default=0)
    parser.add_argument("--count", type=int, default=900)
    parser.add_argument("--turn", type=int, default=0,
                        help="Release Previous after this many presses and hold Next")
    args = parser.parse_args()
    if args.turn and not 2 <= args.turn <= args.count - 2:
        parser.error("Leave at least two presses on both sides of the turn.")
    if min(args.period) <= 0 or args.start < 0 or args.count < 3:
        parser.error("Use positive periods, a non-negative start and at least three presses.")
    args.output.mkdir(parents=True, exist_ok=True)
    results = {}
    for period in args.period:
        for direction in ((-1,) if args.turn else (-1, 1)):
            case = f"{period}-{'previous' if direction < 0 else 'next'}"
            if args.turn:
                case += f"-{args.turn}-next"
            env = dict(os.environ, QT_QPA_PLATFORM="cocoa", FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1",
                       FOVELLE_HOLD_TURN=str(args.turn),
                       FOVELLE_TEST_SUITE="WindowBehaviorTests", FOVELLE_HOLD_MS=str(period),
                       FOVELLE_HOLD_DIRECTION=str(direction), FOVELLE_HOLD_FROM=str(args.start),
                       FOVELLE_HOLD_COUNT=str(args.count), FOVELLE_HOLD_IMAGE=str(args.image.resolve()))
            proc = subprocess.run([args.binary.resolve(), "testHeldFrameKey"], env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            (args.output / (case + ".log")).write_text(proc.stdout)
            result = analyze(proc.stdout)
            result["passed"] &= proc.returncode == 0
            results[case] = result
            print(case, result, flush=True)
    (args.output / "summary.json").write_text(json.dumps(results, indent=2) + "\n")
    if not all(r["passed"] for r in results.values()):
        raise SystemExit("Held-key cadence or frame sequence failed. See summary.json.")


if __name__ == "__main__":
    main()
