"""Evaluate PAN_START screen logs separately from deterministic Qt geometry tests."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
from statistics import median


def gaps(times):
    return sum(b - a > 12_500 for a, b in zip(times, times[1:]))


def read_log(path):
    cases = defaultdict(set)
    rows = []
    for line in path.read_text().splitlines():
        if "PAN_START " not in line:
            continue
        row = json.loads(line.split("PAN_START ", 1)[1])
        case = (row["moving_begin"], row["half"], row["direction"])
        seen = cases[row["backend"]]
        if case in seen or row["direction"] not in (-1, 1):
            raise ValueError(f"invalid or repeated case in {path}: {case}")
        seen.add(case)
        inputs = row["input_us"]
        captured = row["capture_us"]
        if len(inputs) != 12 or inputs[0] != 0 or not captured or captured[0] < 0:
            raise ValueError(f"invalid or missing timestamps in {path}")
        for times in (inputs, captured):
            if any(b <= a for a, b in zip(times, times[1:])):
                raise ValueError(f"non-increasing timestamps in {path}")
        rows.append(row)
    if not rows or any(len(seen) != 8 for seen in cases.values()):
        raise ValueError(f"incomplete capture in {path}")
    return rows


def passed(row):
    frames = row["capture_us"]
    return (row["first"] == -row["direction"] and row["moved"] == 12 and row["geometry"]
            and row["hz"] >= 120 and not gaps(row["input_us"]) and len(frames) == 12
            and frames[0] <= 2_000_000 / row["hz"] and not gaps(frames))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs="+", help="one complete run per file")
    rows = [row for path in parser.parse_args().logs for row in read_log(path)]
    print("backend case runs stationary_first median_ms within_2_ticks input_gaps capture_gaps passed")
    for name in sorted({r["backend"] for r in rows}) + ["all"]:
        group = [r for r in rows if name == "all" or r["backend"] == name]
        for label in ("+0.5", "-0.5", "whole", "all"):
            data = [r for r in group if label == "all" or
                    label == (f'{r["direction"] * 0.5:+g}' if r["half"] else "whole")]
            print(name, label, len(data), sum(r["first"] == 0 for r in data),
                  median(r["capture_us"][0] for r in data) / 1000,
                  sum(r["capture_us"][0] * r["hz"] <= 2_000_000 for r in data),
                  sum(gaps(r["input_us"]) for r in data),
                  sum(gaps(r["capture_us"]) for r in data), sum(map(passed, data)))
    return int(not all(map(passed, rows)))


if __name__ == "__main__":
    raise SystemExit(main())
