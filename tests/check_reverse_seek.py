"""Compare two instrumented macOS builds on the 1600-frame reverse seek fixtures."""

import argparse
import json
import os
from pathlib import Path
import re
from statistics import median
import subprocess


def measure(binary, path, log, plugin, serial):
    env = dict(os.environ, QT_QPA_PLATFORM="cocoa", FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1")
    env.pop("QT_PLUGIN_PATH", None)
    if plugin:
        env["QT_PLUGIN_PATH"] = str(plugin.resolve())
    if serial:
        case = "testHeldFrameKey"
        env.update(FOVELLE_TEST_SUITE="WindowBehaviorTests", FOVELLE_HOLD_IMAGE=str(path),
                   FOVELLE_HOLD_DIRECTION="-1", FOVELLE_HOLD_TURN="0", FOVELLE_HOLD_COUNT="128",
                   FOVELLE_HOLD_FROM="0", FOVELLE_HOLD_MS="17", FOVELLE_HOLD_SERIAL="1")
    else:
        case = "testReverseSeekCost"
        env.update(FOVELLE_TEST_SUITE="RemediationTests", FOVELLE_REPLAY_SAMPLE=str(path))
    proc = subprocess.run([binary.resolve(), case], env=env, text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=120)
    log.write_text(proc.stdout)
    if proc.returncode or "0 failed, 0 skipped" not in proc.stdout:
        raise RuntimeError(log)
    return analyze(proc.stdout, log, serial, path.suffix == ".webp" and not plugin)


def analyze(output, log, serial, expect_native):
    if serial:
        row, = [json.loads(s.split(" HELD ")[1]) for s in output.splitlines() if " HELD " in s]
        if row["count"] != 1600 or row["triggers"] != 128 or len(row["inputs"]) != 128:
            raise ValueError(log)

        def delays(name):
            if [(i, f) for i, f, t in row[name]] != [(i, 1600 - i) for i in range(1, 129)]:
                raise ValueError(log)
            return [(t - row["inputs"][i - 1]) / 1000 for i, f, t in row[name]]

        samples, paints, peak = delays("published"), delays("paints"), row["peak"]
    else:
        match = re.search(r"REPLAY_NS ([0-9,]+) PEAK (\d+) READS \d+ COUNT 1600 SIZE "
                          r"QSize\(512, 384\) NATIVE (true|false)", output)
        if not match or (match[3] == "true") != expect_native:
            raise ValueError(log)
        samples, peak = [int(t) / 1e6 for t in match[1].split(",")], int(match[2])
    if len(samples) != 128 or min(samples) < 0 or peak > 64 * 1024**2:
        raise ValueError(log)
    result = dict(total_ms=sum(samples), cold_ms=samples[0], p95_ms=sorted(samples)[121],
                  max_ms=max(samples), peak_bytes=peak)
    if serial:
        result.update(paint_ms=sum(paints), first_paint_ms=paints[0])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("before", "after", "samples", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--qt-plugins", type=Path)
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--serial", action="store_true", help="time actual window shortcuts")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    args.output.mkdir(parents=True, exist_ok=True)
    summary = {}
    cases = [("gif", "gif", None), ("native", "webp", None)]
    if args.qt_plugins:
        cases.append(("qt", "webp", args.qt_plugins))
    for name, ext, plugin in cases:
        runs = dict(before=[], after=[])
        path = args.samples.resolve() / ("mosaic." + ext)
        for i in range(args.rounds):
            order = ("after", "before") if i % 2 else ("before", "after")
            for variant in order:
                log = args.output / f"{name}-{variant}-{i+1}.log"
                result = measure(getattr(args, variant), path, log, plugin, args.serial)
                print(log.name, result, flush=True)
                runs[variant].append(result)
        stats = {v: {k: median(x[k] for x in rows) for k in rows[0]} for v, rows in runs.items()}
        ratio = stats["before"]["total_ms"] / stats["after"]["total_ms"]
        summary[name] = dict(runs=runs, medians=stats, speedup=ratio)
        print(name, ratio, flush=True)
    (args.output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    if any(case["speedup"] < 10 for case in summary.values()):
        raise SystemExit("Below 10x for the 128-step sequence")


if __name__ == "__main__":
    main()
