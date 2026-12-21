"""Replay moving contact, steady pan and a real mixed-cadence lift on macOS at 120 Hz."""
import argparse
from collections import defaultdict
import csv
from pathlib import Path
import subprocess
import tempfile

from check_manual_pan import check_files
from check_pan_replay import FIXTURES


# The sample directory used by the viewer tests. Keep both axes away from
# the edge even on the smallest vector pages. Keep movie playback enabled.
ZOOMS = {"01.avif": 4, "02.jpeg": 2, "03.nef": 1, "04.eps": 48, "05.DNG": 1,
         "06.DNG": 1, "07.gif": 10, "08.png": 1, "09.tiff": 3, "10.svg": 48,
         "12.webp": 1, "13.JPG": 1, "14.ARW": 1, "15.gif": 10, "16.psd": 3, "17.jpeg": 2}
ORIGIN = (-2068, -200)
END = [-23, -835]


def trajectory():
    for i in range(48):
        ns = round(i * 1e9 / 120)
        yield ns, ns, 6, -2, 4 if i else 1, 0
    for row in (FIXTURES / "85.txt").read_text().splitlines()[1:]:
        arrival, stamp, x, y, phase, momentum = map(int, row.split())
        yield (arrival + 400000000, stamp + 400000000, x, y,
               4 if phase == 1 else phase, momentum)


def verify(folder, image):
    meta, rows = check_files(folder)
    assert meta["image"] == image and meta["replay"] and meta["display_sample"]
    assert meta["window_sampling"] == "recorded" and meta["max_hz"] == 120
    assert meta["initial_zoom"] == ZOOMS[image] and meta["handoffs"] == 1
    assert rows[0]["bounds"][:2] == list(ORIGIN)
    assert rows[-1]["bounds"][:2] == END and not rows[-1]["pending"] and not rows[-1]["clock_running"]
    inputs = [r for r in rows if r["kind"] == "input"]
    writes = [r for r in rows if r["kind"] == "write"]
    assert len(inputs) == 105 and writes
    x, y = ORIGIN
    turns = {}
    for e, (arrival, stamp, dx, dy, phase, momentum) in zip(inputs, trajectory()):
        assert (e["dx"], e["dy"], e["phase"], e["momentum"]) == (dx, dy, phase, momentum)
        assert abs((e["event_s"] - inputs[0]["event_s"]) * 1e9 - stamp) < 1000
        x, y = x + dx, y + dy
        assert e["bounds"][:2] == [x, y], e
        if dx or dy:
            turns[round(arrival * 120e-9)] = e["seq"]
    assert len(turns) == 102 and (set(range(104)) - turns.keys()) == {96, 102}
    cadence = [w["input_seq"] for w in writes] == list(turns.values()) and all(
        w["margin_ms"] > 0 and abs((w["switch_s"] - writes[0]["switch_s"]) * 120 - turn) < .25
        for w, turn in zip(writes, turns))
    qt = meta["backend"] == "Qt"
    positions = []
    if qt:
        assert meta["updates_restored"]
        paints = [r for r in rows if r["kind"] == "paint" and r["seq"] > inputs[0]["seq"]]
        for r in paints:
            point = r["bounds"][:2]
            if point != (positions[-1] if positions else list(ORIGIN)):
                positions.append(point)
        assert positions and positions[-1] == END
        assert all(b[0] >= a[0] and b[1] <= a[1] for a, b in zip(positions, positions[1:])), "reversal"
        if image.endswith(".gif"):
            assert meta["movie"] and len({p["movie_frame"] for p in paints
                                          if p["seq"] < inputs[-1]["seq"]}) > 1
        else:
            assert meta["vector"]
    # Use a fixed time base, never search for the best alignment. A native
    # layer switches half a turn before refresh. On this macOS Qt backing
    # store the screen sample follows the paint target by two refreshes.
    origin = writes[0]["switch_s"] + (2 if qt else .5) / 120
    slots = defaultdict(list)
    with (folder / "frames.csv").open() as data:
        for row in csv.DictReader(data):
            slots[round((float(row["ca_s"]) - origin) * 120)].append(row["status"])
    missing = [i for i in range(105) if not slots[i]]
    other = [i for i in range(105) if slots[i] and slots[i] != ["changed"]]
    print(image, meta["backend"], f"writes={len(writes)} cadence={cadence}",
          f"painted_positions={len(positions)}" if qt else "",
          f"missing={missing} repeated_or_multiple={other}", flush=True)
    if qt:
        assert len(positions) == 105, f"{len(positions)} distinct painted positions"
        assert positions[:55] == [e["bounds"][:2] for e in inputs[:55]], "finger position mismatch"
    assert cadence, "geometry write sequence, target or deadline mismatch"
    assert not missing and not other, "incomplete screen sequence"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--images", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--verify-only", type=Path)
    args = parser.parse_args()
    if not args.verify_only and not args.images:
        parser.error("specify --images or --verify-only")
    dest = args.verify_only or Path(tempfile.mkdtemp(dir=args.build, prefix="trackpad-formats-"))
    print("Logs in", dest, flush=True)
    binary = args.build / "tests/FovellePanTest.app/Contents/MacOS/FovellePanTest"
    failures = []
    for image, zoom in ZOOMS.items():
        out = dest / image
        if not args.verify_only:
            out.mkdir()
            trace = out / "path.txt"
            with trace.open("w") as f:
                print(zoom, *ORIGIN, file=f)
                for event in trajectory():
                    print(*event, file=f)
            with (out / "run.log").open("w") as log:
                subprocess.run([binary, "--image", args.images / image, "--output", out,
                                "--replay", trace, "--seconds", "12", "--display-sample"],
                               check=True, timeout=18, stdout=log, stderr=subprocess.STDOUT)
        folder, = out.glob("synthetic-*")
        try:
            verify(folder, image)
        except AssertionError as error:
            print(image, "failed", error, flush=True)
            failures.append(image)
    if failures:
        raise SystemExit(f"Failed {len(failures)}/{len(ZOOMS)}: {failures}")


if __name__ == "__main__":
    main()
