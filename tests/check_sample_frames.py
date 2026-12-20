"""Strict 120 Hz screen checks for the Fovelle gesture sample directory."""
import argparse
import json
import os
from pathlib import Path
import subprocess

from compare_interaction_frames import intervals


def check(row):
    inputs = intervals(row["input_ns"])
    capture = intervals(row["capture_ns"])
    expected = round(row["duration_us"] * 120 / 1e6)
    passed = (row["backend"] in ("hdr", "sdr", "qt", "vector")
              and row["hz"] == 120 and inputs["count"] == capture["count"] == expected == 160
              and not inputs["long"] and not capture["long"]
              and not row["late"] and not row["extra"]
              and (row["submissions"] == 192 if row["backend"] in ("hdr", "sdr")
                   else row["motion_paints"] > 0))
    return dict(operation=row["operation"], backend=row["backend"], inputs=inputs,
                capture=capture, passed=passed, submissions=row["submissions"],
                late=row["late"], extra=row["extra"], paints=row["motion_paints"],
                idle=len(row["idle"]), repeated=len(row["repeated"]), other=len(row["other"]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("samples", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--dual", action="store_true")
    parser.add_argument("--rounds", type=int, default=1)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    folder = args.samples.resolve()
    files = sorted(p for p in folder.iterdir() if p.is_file() and not p.name.startswith("."))
    if len(files) != 16 or args.rounds < 1:
        parser.error("Expected 16 image files and at least one round")
    env = dict(os.environ, QT_QPA_PLATFORM="cocoa", FOVELLE_TEST_SUITE="WindowBehaviorTests",
               FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1", FOVELLE_MEASURE_FRAMES="1",
               FOVELLE_TRACKPAD_PACING="display", FOVELLE_HDR_JPEG_SAMPLE=str(folder / "13.JPG"),
               FOVELLE_HDR_RAW_SAMPLE=str(folder / "06.DNG"))
    cases = ([(name, "testDualHDRInteraction:" + name) for name in ("dng", "jpeg-reactivated")]
             if args.dual else [(p.name, "testInteractionPerformance") for p in files])
    results = {}
    for n in range(1, args.rounds + 1):
        for name, test in cases:
            key = f"{n}-{name}"
            run = subprocess.run([str(args.binary.resolve()), test], timeout=60,
                                 env=dict(env, FOVELLE_PERFORMANCE_IMAGE=str(folder / name)),
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            (args.output / (key + ".log")).write_text(run.stdout)
            result = dict(exit_code=run.returncode, passed=False)
            try:
                rows = [check(json.loads(line.split("INTERACTION_FRAMES ")[1]))
                        for line in run.stdout.splitlines() if "INTERACTION_FRAMES " in line]
                result["rows"] = rows
                result["passed"] = (run.returncode == 0 and all(r["passed"] for r in rows)
                                    and [r["operation"] for r in rows] == ["pan", "zoom"])
            except (KeyError, ValueError) as error:
                result["error"] = str(error)
            results[key] = result
            print(key, result["passed"], [(r["capture"]["count"], r["capture"]["long"])
                                         for r in result.get("rows", [])], flush=True)
            (args.output / "summary.json").write_text(json.dumps(results, indent=2) + "\n")
    rows = [row for case in results.values() for row in case.get("rows", [])]
    print("Operations:", len(rows), "/", 2 * len(cases) * args.rounds,
          "changes:", sum(row["capture"]["count"] for row in rows),
          "long intervals:", sum(row["capture"]["long"] for row in rows))
    return int(not all(case["passed"] for case in results.values()))


if __name__ == "__main__":
    raise SystemExit(main())
