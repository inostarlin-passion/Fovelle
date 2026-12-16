#!/usr/bin/env python3
"""Compare changed WindowServer frames during continuous pan and pinch gestures."""
import argparse
import json
import math
import os
from pathlib import Path
from statistics import median
import subprocess


def intervals(times):
    if len(times) < 2:
        raise ValueError("insufficient frame timestamps")
    gaps = sorted(b - a for a, b in zip(times, times[1:]))
    if gaps[0] <= 0:
        raise ValueError("non-monotonic frame timestamps")
    return dict(count=len(times), fps=len(gaps) * 1e9 / (times[-1] - times[0]),
                p99_ms=gaps[math.ceil(.99 * len(gaps)) - 1] / 1e6,
                max_ms=gaps[-1] / 1e6, long=sum(t > 12_500_000 for t in gaps))


def evaluate(row):
    capture = intervals(row["capture_ns"])
    inputs = intervals(row["input_ns"])
    expected = round(row["duration_us"] * 120 / 1e6)
    smooth = (row["hz"] >= 120 and capture["count"] >= max(160, expected)
              and not capture["long"] and capture["p99_ms"] <= 8.5)
    return dict(capture=capture, inputs=inputs, expected=expected, smooth=smooth,
                passed=smooth and capture["fps"] >= 120)


BACKENDS = ("svg", "eps", "qt", "sdr", "hdr")


def run(binary, baseline, mode, backends=BACKENDS):
    env = dict(os.environ, QT_QPA_PLATFORM="cocoa", FOVELLE_TEST_SUITE="WindowBehaviorTests",
               FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1", FOVELLE_MEASURE_FRAMES="1",
               FOVELLE_TRACKPAD_PACING=mode)
    # A succession of SCStreams in one test process can affect later captures.
    # Isolate each renderer and use exactly the same order for both builds.
    rows = []
    for name in backends:
        result = subprocess.run([str(binary.resolve()), f"testInteractionFrames:{name}"], env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=50)
        if result.returncode and not (
            baseline and name in ("sdr", "hdr") and result.returncode == 1
            and result.stdout.count("FAIL!") == 1 and "Actual   (late)" in result.stdout
        ):
            raise RuntimeError(result.stdout)
        rows.extend(json.loads(line.split("INTERACTION_FRAMES ", 1)[1])
                    for line in result.stdout.splitlines() if "INTERACTION_FRAMES " in line)
    metrics = {row["backend"] + "/" + row["operation"]: row for row in rows}
    expected = {f"{name}/{op}" for name in backends for op in ("pan", "zoom")}
    if metrics.keys() != expected or len(rows) != len(expected):
        raise RuntimeError(f"unexpected results: {list(metrics)}")
    for key, row in metrics.items():
        row.update(evaluate(row))
        print(binary.name, key, row["capture"], "late", row["late"], flush=True)
    return metrics


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--mode", choices=("display", "timer"), default="display")
    parser.add_argument("--backend", choices=BACKENDS, action="append")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("at least one round is required")
    backends = args.backend or BACKENDS
    runs = []
    for i in range(args.rounds):
        pair = {}
        runs.append(pair)
        for label in ("baseline", "candidate")[::1 if i % 2 == 0 else -1]:
            pair[label] = run(getattr(args, label), label == "baseline", args.mode, backends)
            args.output.write_text(json.dumps(dict(mode=args.mode, runs=runs)) + "\n")
    print("case | median changed fps (before -> after) | long gaps | strict passes")
    for key in runs[0]["baseline"]:
        versions = [[pair[v][key] for pair in runs] for v in ("baseline", "candidate")]
        fps = [median(r["capture"]["fps"] for r in rows) for rows in versions]
        gaps = [sum(r["capture"]["long"] for r in rows) for rows in versions]
        passed = [sum(r["passed"] for r in rows) for rows in versions]
        print(f"{key} | {fps[0]:.5f} -> {fps[1]:.5f} | {gaps[0]} -> {gaps[1]} | "
              f"{passed[0]} -> {passed[1]} (of {args.rounds})")
    return int(any(not row["passed"] for pair in runs for row in pair["candidate"].values()))


if __name__ == "__main__":
    raise SystemExit(main())
