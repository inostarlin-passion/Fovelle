#!/usr/bin/env python3
"""Alternate two Release builds of testGestureBursts and compare per-run quantiles."""
import argparse
import json
import os
from pathlib import Path
from statistics import median
import subprocess


def run(binary, baseline):
    env = dict(os.environ, QT_QPA_PLATFORM="cocoa", FOVELLE_TEST_SUITE="WindowBehaviorTests",
               FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1")
    result = subprocess.run([str(binary.resolve()), "testGestureBursts"], env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=90)
    lines = result.stdout.splitlines()
    failures = [line for line in lines if "FAIL!" in line]
    # The old view re-enables Qt paints after EndNativeGesture. Accept only that
    # specific regression on the baseline, after both timings have been emitted.
    if result.returncode and not (
        baseline and result.returncode == len(failures) == 2
        and all("Gesture completion changed" in line for line in failures)
        and all(any(f"testGestureBursts({name})" in line for line in failures)
                for name in ("sdr", "hdr"))
    ):
        raise RuntimeError(result.stdout)
    rows = [json.loads(line.split("GESTURE_BURST ", 1)[1]) for line in lines
            if "GESTURE_BURST " in line]
    metrics = {row["backend"] + "/" + row["operation"]: row for row in rows}
    expected = {f"{name}/{op}" for name in ("svg", "eps", "qt", "sdr", "hdr")
                for op in ("pan", "zoom")}
    if metrics.keys() != expected or len(rows) != len(expected):
        raise RuntimeError(result.stdout)
    return dict(metrics=metrics, failures=failures)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--rounds", type=int, default=6)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("at least one round is required")
    runs = []
    for i in range(args.rounds):
        order = ("baseline", "candidate")[::1 if i % 2 == 0 else -1]
        for name in order:
            print(i + 1, name, flush=True)
            runs.append(dict(version=name, **run(getattr(args, name), name == "baseline")))
            args.output.write_text(json.dumps(runs, indent=2) + "\n")
    print("case median_us improvement p95_us paints geometry frames")
    for key in runs[0]["metrics"]:
        records = [r["metrics"][key] for r in runs]
        if len({r["samples"] for r in records}) != 1:
            raise RuntimeError("sample counts differ")
        fields = []
        for metric in ("median_us", "p95_us", "paints", "geometry", "frames"):
            old, new = (median(r["metrics"][key][metric] for r in runs if r["version"] == v)
                        for v in ("baseline", "candidate"))
            fields.append(f"{old:g}→{new:g}")
            if metric == "median_us":
                fields.append(f"{1-new/old:.1%}")
        print(key, *fields)


if __name__ == "__main__":
    main()
