"""Compare visible animation strip load times in two instrumented Qt builds."""

import argparse
import json
import os
from pathlib import Path
import re
from statistics import median
import subprocess


def sample(log):
    records = re.findall(r" STRIP (\d+) (\d+) (\d+) (\d+)", log)
    if len(records) != 1 or "0 failed, 0 skipped" not in log:
        raise ValueError("Expected a single successful frame strip measurement")
    anchor, cells, first, ready = map(int, records[0])
    return dict(anchor=anchor, cells=cells, first_us=first, ready_us=ready)


def compare(before, after):
    if len({row["cells"] for row in before + after}) != 1:
        raise ValueError("Different visible cell counts")
    old = median(row["ready_us"] for row in before)
    new = median(row["ready_us"] for row in after)
    return dict(before=before, after=after, speedup=old / new, passed=old >= 2 * new)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("baseline", "candidate", "image", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--start", nargs="+", default=["0", "playing"])
    parser.add_argument("--runs", type=int, default=5)
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("At least one run is required")
    args.output.mkdir(parents=True, exist_ok=True)
    results = {}
    for start in args.start:
        env = dict(os.environ, QT_QPA_PLATFORM="cocoa", FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1",
                   FOVELLE_TEST_SUITE="WindowBehaviorTests", FOVELLE_HOLD_IMAGE=str(args.image.resolve()))
        env.pop("FOVELLE_STRIP_PLAYING", None)
        if start == "playing":
            env["FOVELLE_STRIP_PLAYING"] = "1"
        else:
            env["FOVELLE_HOLD_FROM"] = str(int(start))
        groups = {"baseline": [], "candidate": []}
        for i in range(args.runs):
            for name in groups:
                proc = subprocess.run([getattr(args, name).resolve(), "testFramePreviewLatency"],
                                      env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                (args.output / f"{start}-{name}-{i}.log").write_text(proc.stdout)
                proc.check_returncode()
                groups[name].append(sample(proc.stdout))
        result = compare(groups["baseline"], groups["candidate"])
        results[start] = result
        print(f"{start}  {result['speedup']:.2f}x")
    (args.output / "summary.json").write_text(json.dumps(results, indent=2) + "\n")
    if not all(result["passed"] for result in results.values()):
        raise SystemExit("Frame strip speedup below 2x. See summary.json.")


if __name__ == "__main__":
    main()
