"""Opt-in macOS foreground test with 120 Hz input, paint and screen observations."""

import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess


def gaps(times):
    return [i for i, (a, b) in enumerate(zip(times, times[1:])) if b - a > 12500]


def summarize(row):
    # A playing GIF can still change under the translucent strip after scrolling.
    changes = row["changes"][:120]
    assert row["moves"] == len(row["targets"]) == 120
    intervals = [b - a for a, b in zip(changes, changes[1:])]
    assert all(delta > 0 for delta in intervals)
    driver = gaps(row["targets"])
    screen = gaps(changes)
    paints = row["paintMoves"] if row["mode"] in ("strip", "eps") else None
    writes = row["writes"] if paints is None else None
    # PerformanceDisplayProbe::Status. A missing callback alone does not
    # distinguish a missed composition from an absent capture sample.
    names = ("changed", "repeated", "idle", "other")
    statuses = [[names[s] for t, s in row["samples"] if changes[i] < t < changes[i + 1]]
                for i in screen]
    return dict(changes=len(changes), first_us=changes[0] if changes else None,
                max_us=max(intervals, default=None), gap_samples=statuses,
                paint_moves=paints, native_writes=writes, driver_gaps=driver, screen_gaps=screen,
                hz=round(len(intervals) * 1e6 / sum(intervals), 2) if intervals else None,
                passed=len(changes) == 120 and not driver and not screen
                and paints in (None, 120) and writes in (None, 120))


def analyze(log, case):
    assert "0 failed, 0 skipped" in log
    if case == "step":
        result = {}
        for direction, name in ((1, "next"), (-1, "previous")):
            times = [float(line.split()[-1]) for line in log.splitlines()
                     if f" STEP {direction} " in line]
            assert len(times) == 16
            result[name] = dict(median_ms=statistics.median(times), max_ms=max(times),
                                first_ms=times[0])
        result["passed"] = all(result["previous"][k] <= result["next"][k]
                               for k in ("median_ms", "max_ms"))
        return result
    rows = [json.loads(line.split(" CADENCE ")[1]) for line in log.splitlines()
            if " CADENCE " in line]
    assert len(rows) == 3 and all(row["mode"] == case for row in rows)
    runs = [summarize(row) for row in rows]
    return dict(passed=all(r["passed"] for r in runs), runs=runs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("images", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    results = {}
    for case in ("eps", "strip", "pan", "zoom", "lift", "step", "touch-pan", "touch-lift"):
        env = dict(os.environ, QT_QPA_PLATFORM="cocoa", FOVELLE_TEST_SUITE="WindowBehaviorTests",
                   FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1", FOVELLE_CADENCE_IMAGES=str(args.images),
                   FOVELLE_CADENCE_CASE=case.split("-")[-1])
        for key in ("FOVELLE_TRACKPAD_PACING", "FOVELLE_PAN_PHASE_MS", "FOVELLE_PAN_GESTURE",
                    "FOVELLE_CADENCE_TOUCH", "FOVELLE_QT_TRACKPAD"):
            env.pop(key, None)
        if case.startswith("touch-"):
            env["FOVELLE_CADENCE_TOUCH"] = "1"
        process = subprocess.run([args.binary.resolve(), "testInteractionCadence"], env=env,
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        (args.output / (case + ".log")).write_text(process.stdout)
        process.check_returncode()
        results[case] = analyze(process.stdout, env["FOVELLE_CADENCE_CASE"])
        print(case, results[case], flush=True)
    (args.output / "summary.json").write_text(json.dumps(results, indent=2) + "\n")
    if not all(item["passed"] for item in results.values()):
        raise SystemExit("Cadence or frame-step requirements missed. See summary.json.")


if __name__ == "__main__":
    main()
