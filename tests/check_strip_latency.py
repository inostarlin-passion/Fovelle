"""Opt-in macOS A/B. Compare the same directory, versions, backend and pixels in fresh processes."""

import argparse
import json
import math
import os
from pathlib import Path
from statistics import median
import subprocess


def run(binary, mode, sample, result):
    env = dict(os.environ, QT_QPA_PLATFORM="cocoa", FOVELLE_TEST_SUITE="WindowBehaviorTests",
               FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1", FOVELLE_STRIP_SAMPLE=str(sample.resolve()),
               FOVELLE_STRIP_RESULT=str(result.resolve()))
    for k in ("FOVELLE_STRIP_COLD", "FOVELLE_STRIP_HOVER"):
        env.pop(k, None)
    if mode != "focus":
        env["FOVELLE_STRIP_" + mode.upper()] = "1"
    with result.with_suffix(".log").open("x") as log:
        subprocess.run([binary.resolve(), "testFolderStripLatency"], env=env,
                       stdout=log, stderr=subprocess.STDOUT, check=True, timeout=90)


def compare(directory, mode, count):
    data = [[], []]
    for i in range(count):
        pair = [json.loads((directory / f"{mode}-{i}-{v}.json").read_text()) for v in "AB"]
        for version, rows in enumerate(pair):
            expected = ["hover" if mode == "hover" else "focus", "reopen", "scroll"]
            if [r["mode"] for r in rows] != expected:
                raise ValueError(f"Incorrect sequence in pair {i}")
            for j, row in enumerate(rows):
                if len(row["cells"]) != 9 or any(row[k] != pair[0][j][k]
                                                for k in ("cells", "native", "dpr")):
                    raise ValueError(f"Mismatch in pair {i}, {row['mode']}")
                if any(not math.isfinite(row[k]) or row[k] <= 0
                       for k in ("load_ms", "submit_ms", "active_ms")):
                    raise ValueError(f"Bad timing in pair {i}")
            data[version].append(rows)
    summary = {"pairs": count, "matched_cells": count * 27}
    for j, name in enumerate((mode, "reopen", "scroll")):
        summary[name] = {}
        for key in ("load_ms", "submit_ms", "active_ms"):
            a, b = [sorted(rows[j][key] for rows in group) for group in data]
            tail = math.ceil(count * .95) - 1
            summary[name][key] = dict(p50=[median(a), median(b)], p95=[a[tail], b[tail]],
                                      speedup=median(a) / median(b))
        stats = summary[name]["load_ms"]
        summary[name]["pass"] = (stats["speedup"] >= (1 if j == 1 else 2)
                                 and stats["p95"][1] <= stats["p95"][0])
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("sample", type=Path)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--mode", choices=["focus", "cold", "hover"], default="focus")
    parser.add_argument("--pairs", type=int, default=30)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    if args.pairs <= 0:
        parser.error("Need at least one pair")
    args.directory.mkdir(exist_ok=True, parents=True)
    if not args.verify_only:
        for i in range(args.pairs):
            for version in ("BA" if i % 2 else "AB"):
                binary = args.before if version == "A" else args.after
                run(binary, args.mode, args.sample, args.directory / f"{args.mode}-{i}-{version}.json")
            print(args.mode, i + 1, flush=True)
    summary = compare(args.directory, args.mode, args.pairs)
    output = json.dumps(summary, indent=2)
    (args.directory / f"{args.mode}.json").write_text(output + "\n")
    print(output)
    if not all(summary[name]["pass"] for name in (args.mode, "reopen", "scroll")):
        raise SystemExit("Latency target missed")


if __name__ == "__main__":
    main()
