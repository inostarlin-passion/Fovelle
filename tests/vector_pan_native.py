#!/usr/bin/env python3
"""Validate vector drag geometry and sampling with the native HID helper."""

import argparse
import math
import os
from pathlib import Path
import re
import statistics
import subprocess


def measure_drag(helper, app, image, label, vector_format):
    result = subprocess.run(
        [helper, "--app", app, "--image", image],
        env={**os.environ, "FOVELLE_SDR_PERF_LOG": "1"},
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=90,
    )
    print(result.stdout, end="")
    if result.returncode or "NATIVE_DRAG_RESULT passed=true" not in result.stdout:
        raise RuntimeError(f"{label} native drag geometry failed")

    log = re.search(r"^NATIVE_DRAG_LOG (.+)$", result.stdout, re.MULTILINE)
    if log is None:
        raise RuntimeError(f"{label} app log missing")
    frames = []
    durations = []
    zoom_durations = []
    zooming = False
    opaque_copies = 0
    lines = Path(log[1]).read_text().splitlines()
    for render, paint, timing in zip(lines, lines[1:], lines[2:]):
        if "FOVELLE_VIEW phase= wheel-after" in paint:
            zooming = True
        if "FOVELLE_VECTOR_PAINT" not in paint:
            continue
        match = re.search(r"FOVELLE_SDR_PAINT duration_ms= ([\d.]+)", timing)
        if match is None:
            raise RuntimeError(f"{label} vector paint timing missing")
        duration = float(match[1])
        if "mouse_pan_active= true" not in paint:
            if zooming:
                zoom_durations.append(duration)
            continue
        zooming = False
        if "update_mode= full" not in paint or not re.search(r"dirty_ratio= 1$", paint):
            raise RuntimeError(f"{label} drag paint did not cover the viewport")
        frames.append(f"format={vector_format}" in render and "sampling= nearest" in render)
        durations.append(duration)
        opaque_copies += "opaque_copy= true" in render
    if not frames:
        raise RuntimeError(f"{label} app recorded no drag frames")
    median = statistics.median(durations)
    p95 = sorted(durations)[math.ceil(0.95 * len(durations)) - 1]
    maximum = max(durations)
    zoom_maximum = max(zoom_durations) if zoom_durations else None
    print(
        f"VECTOR_NATIVE_PAN format={vector_format} {label} full_frames={len(frames)} aligned_frames={sum(frames)} "
        f"opaque_copies={opaque_copies} paint_p50_ms={median:.3f} paint_p95_ms={p95:.3f} "
        f"paint_max_ms={maximum:.3f}"
    )
    if zoom_maximum is not None:
        print(f"VECTOR_NATIVE_ZOOM format={vector_format} {label} frames={len(zoom_durations)} "
              f"paint_max_ms={zoom_maximum:.3f}")
    return sum(frames) > len(frames) // 2, opaque_copies, median, p95, maximum, zoom_maximum


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--helper", required=True, type=Path)
    parser.add_argument("--app", required=True, type=Path)
    parser.add_argument("--image", required=True, type=Path)
    parser.add_argument("--baseline-app", type=Path)
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--require-opaque-copy", action="store_true")
    parser.add_argument("--paint-budget-hz", type=float,
                        help="Require every sampled application paint to finish within 1000/Hz ms")
    args = parser.parse_args()

    vector_format = {".eps": "pdf", ".svg": "svg"}.get(args.image.suffix.lower())
    if vector_format is None or args.repeat < 1:
        parser.error("provide an EPS or SVG image and a positive repeat count")
    if args.paint_budget_hz is not None and (
        not math.isfinite(args.paint_budget_hz) or args.paint_budget_hz <= 0
    ):
        parser.error("provide a positive paint-budget rate")

    baseline = []
    candidate = []
    missed_budget = False
    try:
        for iteration in range(1, args.repeat + 1):
            if args.baseline_app:
                _, _, median, p95, _, _ = measure_drag(
                    args.helper, args.baseline_app, args.image, f"baseline-{iteration}", vector_format
                )
                baseline.append((median, p95))
            aligned, opaque_copies, median, p95, maximum, zoom_maximum = measure_drag(
                args.helper, args.app, args.image, f"candidate-{iteration}", vector_format
            )
            if not aligned:
                print(f"At most half of candidate drag frames used aligned {vector_format} tiles")
                return 1
            if args.require_opaque_copy and not opaque_copies:
                print("No candidate drag frames used the opaque tile copy")
                return 1
            if args.paint_budget_hz is not None:
                budget = 1000.0 / args.paint_budget_hz
                if zoom_maximum is None:
                    raise RuntimeError("Candidate app recorded no zoom frames")
                for operation, longest in (("pan", maximum), ("zoom", zoom_maximum)):
                    if longest > budget:
                        print(f"Candidate {operation} paint took {longest:.6f} ms "
                              f"with a {budget:.6f} ms budget")
                        missed_budget = True
            candidate.append((median, p95))
    except RuntimeError as error:
        print(error)
        return 1
    if baseline:
        old_median, old_p95 = map(statistics.median, zip(*baseline))
        median, p95 = map(statistics.median, zip(*candidate))
        print(
            f"VECTOR_NATIVE_PAN_COMPARISON trials={args.repeat} "
            f"p50_ms={old_median:.3f}->{median:.3f} p95_ms={old_p95:.3f}->{p95:.3f}"
        )
        if median >= old_median or p95 >= old_p95:
            print("Candidate median and p95 drag paint durations must improve")
            return 1
    return int(missed_budget)


if __name__ == "__main__":
    raise SystemExit(main())
