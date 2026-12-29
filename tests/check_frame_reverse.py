"""Check paired testFramePreviewReverse logs. All times are microseconds."""

import argparse
import json
from pathlib import Path
import re
from statistics import median


def parse(path):
    text = path.read_text()
    if "0 failed, 0 skipped" not in text or "PASS   : WindowBehaviorTests::testFramePreviewReverse()" not in text:
        raise ValueError(f"{path}: unsuccessful reverse test")
    rows = re.findall(r" LEFT_US (\d+) (\d+)", text)
    centers = [int(i) for i, _ in rows]
    if len(rows) != 8 or len(set(centers)) != 8:
        raise ValueError(f"{path}: expected eight distinct measured centers")
    if [a - b for a, b in zip(centers, centers[1:])] != [1, 1, 1, 1, 4, 9, 18]:
        raise ValueError(f"{path}: wrong trajectory")
    values = {key: int(us) for key, us in rows}
    opening = re.findall(r" OPEN_US (\d+)", text)
    if opening:
        values["open"] = int(opening[0])
    if min(values.values()) <= 0:
        raise ValueError(f"{path}: invalid elapsed time")
    return values


def compare(before, after):
    if not before or len(before) != len(after) or any(row.keys() != before[0].keys()
                                                     for row in before + after):
        raise ValueError("Different trial counts, centers or opening modes")
    results = {}
    for key in before[0]:
        old = [row[key] for row in before]
        new = [row[key] for row in after]
        results[key] = dict(before_us=median(old), after_us=median(new),
                            worst_ratio=max(new) / min(old), passed=10 * max(new) <= min(old))
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("baseline", "candidate"):
        parser.add_argument("--" + arg, type=Path, required=True, nargs="+")
    args = parser.parse_args()
    output = compare(list(map(parse, args.baseline)), list(map(parse, args.candidate)))
    print(json.dumps(output, indent=2))
    if not all(item["passed"] for item in output.values()):
        raise SystemExit("Worst candidate exceeded one tenth of best baseline")
