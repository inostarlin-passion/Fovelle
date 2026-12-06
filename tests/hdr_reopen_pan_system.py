#!/usr/bin/env python3
"""Repeat opening and pan telemetry on a real macOS display.

Run sequentially with a visible unlocked desktop. An optional baseline folder
holds three before-N.log files from an identical run of the original app.
"""
import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess


def summarize(path):
    presentations = []
    probe = None
    for line in path.read_text().splitlines():
        if line.startswith("FOVELLE_PRESENT "):
            presentations.append(json.loads(line.split(" ", 1)[1]))
        elif line.startswith("FOVELLE_HDR_120HZ "):
            probe = json.loads(line.split(" ", 1)[1])
    opening = [frame for frame in presentations if not frame["interactive"]]
    pan = [frame for frame in presentations if frame["interactive"]]
    elapsed = 0.0
    started = None
    above = []
    for frame in opening:
        elapsed += frame["interval_ms"]
        if frame["headroom"] > 1.01 and started is None:
            started = elapsed
        if started is not None:
            above.append(frame["headroom"])
    final = max((frame["headroom"] for frame in opening), default=1.0)
    blends = [frame["hdr_blend"] for frame in opening if "hdr_blend" in frame]
    final_at = None
    elapsed = 0.0
    for frame in opening:
        elapsed += frame["interval_ms"]
        if frame["headroom"] == final:
            final_at = elapsed
            break
    return {
        "sample_count": probe["sample_count"] if probe else 0,
        "presented_during_pan": probe["presentation_updates"] if probe else 0,
        "compositor_updates": probe["compositor_updates"] if probe else 0,
        "persistent_surface_ready": probe["persistent_surface_ready"] if probe else False,
        "unique_pan_generations": len({frame["generation"] for frame in pan}),
        "pan_interval_median_ms": statistics.median(
            [frame["interval_ms"] for frame in pan[1:]]
        ) if len(pan) > 1 else None,
        "pan_latency_median_ms": statistics.median(
            [frame["request_to_present_ms"] for frame in pan]
        ) if pan else None,
        "first_headroom": opening[0]["headroom"] if opening else None,
        "first_rise_ms": started,
        "first_endpoint_ms": final_at,
        "endpoint": final,
        "dropped_to_reference_white": any(value <= 1.01 for value in above),
        "monotone_opening": all(right["headroom"] >= left["headroom"] - 0.0001
                                for left, right in zip(opening, opening[1:])),
        "opens_from_sdr": bool(blends) and blends[0] == 0.0 and max(blends) == 1.0
        and all(right >= left - 0.0001 for left, right in zip(blends, blends[1:]))
        and any(0.0 < blend < 1.0 for blend in blends),
    }


def launch(app, image, environment, log):
    with log.open("w") as output:
        process = subprocess.Popen(
            [app.resolve(), image.resolve()], env=environment,
            stdout=output, stderr=subprocess.STDOUT,
        )
        try:
            process.wait(timeout=6)
        except subprocess.TimeoutExpired:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)

    return summarize(log)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--image", type=Path, action="append", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--record-baseline", action="store_true")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    environment = {
        **os.environ,
        "QT_QPA_PLATFORM": "cocoa",
        "FOVELLE_DISABLE_AUTO_UPDATE_CHECK": "1",
        "FOVELLE_HDR_PRESENTATION_LOG": "1",
        "FOVELLE_HDR_TEST_120HZ_INTERACTION": "1",
    }
    for name in ("FOVELLE_TEST_DISPLAY_HEADROOM", "FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM",
                 "FOVELLE_HDR_DIAGNOSTIC_LOG"):
        environment.pop(name, None)
    prefix = "before" if args.record_baseline else "after"
    if len(args.image) > 1:
        matrix = {}
        for image in args.image:
            log = args.output / f"{prefix}-{image.name}.log"
            matrix[image.name] = launch(args.app, image, environment, log)
        passed = all(row["sample_count"] == 48 and row["compositor_updates"] >= 45
                     and row["persistent_surface_ready"] and row["presented_during_pan"] == 0
                     and row["opens_from_sdr"] for row in matrix.values())
        serialized = json.dumps({"runs": matrix, "passed": passed}, indent=2) + "\n"
        (args.output / f"{prefix}-matrix.json").write_text(serialized)
        print(serialized, end="")
        return 0 if args.record_baseline or passed else 1
    results = [launch(args.app, args.image[0], environment, args.output / f"{prefix}-{i}.log")
               for i in range(1, 4)]
    endpoints = [row["endpoint"] for row in results]
    baseline = [summarize(args.baseline / f"before-{run}.log")
                for run in range(1, 4)] if args.baseline else []
    output = {
        "runs": results,
        "baseline": baseline,
        "checks": {
            "all_pan_inputs": all(row["sample_count"] == 48 for row in results),
            "opening_stable": min(endpoints) > 1.01 and max(endpoints) - min(endpoints) < 0.01
            and all(row["first_headroom"] == 1.0 and not row["dropped_to_reference_white"]
                    and row["monotone_opening"] and row["opens_from_sdr"]
                    for row in results),
        },
    }
    if baseline:
        output["checks"]["pan_geometry_submission_improvement"] = (
            statistics.median(row["compositor_updates"] for row in results)
            >= 1.25 * statistics.median(row["presented_during_pan"] for row in baseline)
        )
        output["checks"]["settled_pan_reuses_composited_surface"] = all(
            row["persistent_surface_ready"] and row["presented_during_pan"] == 0 for row in results
        )
    serialized = json.dumps(output, indent=2) + "\n"
    (args.output / f"{prefix}-summary.json").write_text(serialized)
    print(serialized, end="")
    return 0 if args.record_baseline or all(output["checks"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
