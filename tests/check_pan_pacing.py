"""Run the opt-in macOS trackpad screen tests with strict whole-gesture checks."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def crossed_deadline(timeline, early=False):
    # NSTimer can fire late. Check the actual arrivals against the window's
    # refresh grid, including samples served on the following tick.
    sides = []
    for decision, write in zip(timeline["decisions"], timeline["writes"]):
        target, period = write[:2]
        if period <= 0:
            return False
        if early:
            # A retry can also look early relative to its write target.
            # Require the original refresh, not a backdated switch.
            if not (target - period <= decision[0] <= write[3] < target
                    and abs(write[2] - target - period / 2) < 1e-9):
                return False
        phase = (decision[0] - target) % period
        sides.append(phase >= 2 * period / 3)
    # Require both directions during momentum for the early-start case.
    measured = sides[108:] if early else sides
    return len(sides) == 216 and sum(a != b for a, b in zip(measured, measured[1:])) >= 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--rounds", type=int, default=1)
    parser.add_argument("--stress", type=int, default=0,
                        help="minimum runs per backend for 60 Hz and independent timer")
    special = parser.add_mutually_exclusive_group()
    special.add_argument("--handoff-only", action="store_true",
                         help="compare a cold start with two delayed samples at finger lift")
    special.add_argument("--deadline-only", action="store_true",
                         help="cross the admission cutoff after early and late starts at 60 and 120 Hz")
    args = parser.parse_args()
    if args.rounds < 1 or args.stress < 0:
        parser.error("expected positive rounds and nonnegative stress")
    if (args.handoff_only or args.deadline_only) and args.stress:
        parser.error("--stress requires the full matrix")
    binary = args.build / "tests" / "fovelle_tests"
    dest = Path(tempfile.mkdtemp(prefix="pan-screen-", dir=args.build))
    print(f"Logs in {dest}", flush=True)
    environment = dict(os.environ, QT_QPA_PLATFORM="cocoa", FOVELLE_TEST_SUITE="WindowBehaviorTests",
                       FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1", FOVELLE_STRICT_PAN="1")
    runs = [("native120", 0), ("native60", 0)] * 3
    runs += [("native120", phase) for phase in (1, 2, 4, 6)] + [("nativeTimer", 0)]
    runs = [(mode, phase, "uniform") for mode, phase in runs]
    runs += [("native120", 0, gesture) for gesture in ("cold", "warm")]
    if args.handoff_only:
        runs = [("native120", 0, "cold"), ("native120", 1, "handoff")]
    if args.deadline_only:
        runs = [(mode, 0, gesture) for gesture in ("deadline", "earlyDeadline")
                for mode in ("native60", "native120")]
    runs *= args.rounds
    for mode in ("native60", "nativeTimer"):
        runs += [(mode, 0, "uniform")] * (args.stress - sum(m == mode for m, _, _ in runs))
    failed = []
    fingerprints = {}
    print("run backend changes gaps catch_ups input_gaps writes first_ms p50_ms p95_ms p99_ms "
          "max_gap_ms initial_image ordered_images plan_gaps plan_catch_ups")
    for index, (mode, phase, gesture) in enumerate(runs, 1):
        name = f"{index:02}-{mode}-{phase}-{gesture}"
        env = dict(environment, FOVELLE_TRACKPAD_PACING=mode, FOVELLE_PAN_PHASE_MS=str(phase),
                   FOVELLE_PAN_GESTURE=gesture)
        path = dest / f"{name}.log"
        with path.open("w") as log:
            result = subprocess.run([binary, "testTrackpadPan"], env=env, stdout=log,
                                    stderr=subprocess.STDOUT, timeout=60)
        lines = path.read_text().splitlines()
        rows = [json.loads(line.split(" TRACKPAD_PAN ", 1)[1])
                for line in lines if " TRACKPAD_PAN {" in line]
        valid = result.returncode == 0 and [row["hdr"] for row in rows] == [False, True]
        if args.deadline_only:
            traces = [json.loads(line.split(" PAN_TIMELINE ", 1)[1])
                      for line in lines if " PAN_TIMELINE {" in line]
            if len(traces) != 2 or not all(crossed_deadline(t, gesture == "earlyDeadline")
                                           for t in traces):
                print(name, "missing deadline crossings or missed early slot", flush=True)
                valid = False
        for row in rows:
            motion = row["motion"]
            plan = row["plan"]
            delays = [row.get(key) for key in ("first_change_ms", "ordered_capture_p50_ms",
                                                "ordered_capture_p95_ms", "ordered_capture_p99_ms")]
            print(name, "HDR" if row["hdr"] else "SDR", motion["intervals"] + 1,
                  motion["long_gaps"], motion["catch_ups"], row["input"]["long_gaps"], row["geometry_writes"],
                  *("-" if v is None else f"{v:.3f}" for v in delays),
                  round(motion.get("max_ms", 0), 3), row["initial_image"], row["ordered_images"],
                  plan["long_gaps"], plan["catch_ups"], flush=True)
            valid &= (row["driver_hz"] == (60 if mode == "native60" else 120)
                      and row["display_hz"] == 120 and row["timed_writes"] == 216
                      and row["bounds_match"] and row["inputs_match"]
                      and plan["intervals"] == 215 and not plan["gaps"]
                      and motion["catch_ups"] == 0
                      and not any(row[k] for k in ("late_update", "late_momentum", "paints",
                                                   "extra_submissions"))
                      and row["capture_available"] and not row["clock_running"]
                      and row["pan_requests"] == row["geometry_writes"] == 216
                      and motion["intervals"] == 215 and motion["long_gaps"] == 0
                      and row["input"]["long_gaps"] == 0 and None not in delays)
            if row["distinct_images"] == 216:
                key = (gesture in ("uniform", "deadline"), row["hdr"], row["initial_image"])
                valid &= row["initial_image"] != "0"
                reference = fingerprints.setdefault(key, row["ordered_images"])
                valid &= reference == row["ordered_images"]
            else:
                valid = False
            if (not phase or gesture == "handoff") and mode != "nativeTimer" and None not in delays:
                valid &= max(delays[:2]) < 1000 / 60 + 500 / row["driver_hz"]
        if not valid:
            failed.append(name)
    if failed:
        raise SystemExit(f"Failed screen tests: {', '.join(failed)}")


if __name__ == "__main__":
    main()
