"""Opt-in foreground replay of the recorded 120 Hz trackpad gestures on macOS."""
import argparse
import csv
import json
from pathlib import Path
import subprocess
import tempfile

from check_manual_pan import check_files


FIXTURES = Path(__file__).resolve().parent / "data" / "pan"
# First-to-last momentum write in turns, final origin after clipping.
EXPECTED = {101: (144, [-2534, -3668]), 102: (143, [-3311, -1425]),
            33: (96, [-2624, -1316]), 11: (51, [0, -1289]), 68: (62, [-3862, -2130]),
            3: (72, [-949, -1158]), 85: (49, [-23, -1562])}


# First-to-last effective momentum write (inclusive), final viewport origin.
# Nine marker-adjacent gestures, three preceding flicks, one late-start
# control and four isolated gaps found in the rest of the DNG recording.
HDR = {
    7: (137, [-1801, -2635]), 61: (143, [-2865, -2064]), 85: (139, [-1789, -1410]),
    88: (147, [-1789, -3639]), 114: (151, [-1047, -2892]), 119: (140, [0, -1423]),
    168: (135, [-1530, -2453]), 170: (130, [-806, -1750]), 186: (148, [-356, -3309]),
    118: (59, [-2000, -313]), 169: (76, [-1519, -755]), 185: (62, [-3156, -2404]),
    62: (59, [-1611, -2651]), 131: (40, [-4694, -2322]), 132: (64, [-2083, -3124]),
    133: (56, [-4024, -1849]), 172: (58, [-1824, -1699]),
}


def fixture_path(number, hdr):
    return (FIXTURES / "hdr" if hdr else FIXTURES) / f"{number}.txt"


def fixture(number, hdr):
    lines = fixture_path(number, hdr).read_text().splitlines()
    return [list(map(float, line.split())) for line in lines]


def verify_source(folder, hdr=False):
    assert not json.loads((folder / "session.json").read_text())["synthetic"]
    segments = []
    for line in (folder / "timeline.jsonl").read_text().splitlines():
        e = json.loads(line)
        if e["kind"] != "input":
            continue
        if e["phase"] == 1:
            segments.append([])
        if segments and (e["dx"] or e["dy"] or e["phase"] == 8 or e["momentum"] == 8):
            segments[-1].append(e)
    for number, (_, endpoint) in (HDR if hdr else EXPECTED).items():
        events = segments[number - 1]
        first = events[0]
        data = [[first["zoom"], first["bounds"][0] - first["dx"], first["bounds"][1] - first["dy"]]]
        for e in events:
            assert not e["shift"]
            data.append([round((e["ms"] - first["ms"]) * 1e6),
                         round((e["event_s"] - first["event_s"]) * 1e9),
                         e["dx"], e["dy"], e["phase"], e["momentum"]])
        assert data == fixture(number, hdr) and events[-1]["bounds"][:2] == endpoint, number
    print(f"Verified {len(HDR if hdr else EXPECTED)} gestures against {folder}")


def verify(folder, number, late, display=False, hdr=False):
    meta, rows = check_files(folder)
    assert meta["replay"] and meta["synthetic"] and meta["late_start"] == late
    assert meta["display_sample"] is display, "wrong sampling mode"
    assert meta["reason"] == "closed" and meta["window_sampling"] == "recorded"
    assert meta["max_hz"] == 120
    if hdr:
        assert meta["image"] == "2.DNG" and meta["backend"] == "HDR"
        assert (meta["width"], meta["height"]) == (8064, 6048)
        assert 0 < meta["hdr_surface_ready_ms"] < next(e["ms"] for e in rows if e["kind"] == "input")
    else:
        assert meta["image"] == "HZuOutKaMAAHTUC.jpeg"
    assert not rows[-1]["pending"] and not rows[-1]["clock_running"]
    inputs = [r for r in rows if r["kind"] == "input"]
    writes = [r for r in rows if r["kind"] == "write"]
    (zoom, x, y), *events = fixture(number, hdr)
    assert len(inputs) == len(events) and rows[0]["bounds"][:2] == [x, y]
    assert meta["initial_zoom"] == zoom and meta["handoffs"] == 1
    # Derive the expected turns from the recording, independently of the
    # observed write count. Coalesced inputs own just one geometry write.
    origin = events[1][0]
    # #131 starts against the right edge and slides along it.
    min_x = x if hdr and number == 131 else float("-inf")
    turns = {}
    for e, (arrival, stamp, dx, dy, phase, inertia) in zip(inputs, events):
        assert (e["dx"], e["dy"], e["phase"], e["momentum"]) == (dx, dy, phase, inertia)
        assert abs((e["event_s"] - inputs[0]["event_s"]) * 1e9 - stamp) < 1000
        before = x, y
        x, y = max(min_x, min(0, x + dx)), y + dy
        assert e["bounds"][:2] == [x, y], f"native position diverged at event {e['seq']}"
        # Three horizontal packets in #119 have no remaining travel.
        if (x, y) != before:
            turns[round((arrival - origin) * 120e-9) + round(origin * 120e-9)] = e["seq"]
    assert len(writes) == len(turns), (len(writes), len(turns))
    for w, (turn, seq) in zip(writes, turns.items()):
        assert w["input_seq"] == seq and w["margin_ms"] > 0, w
        assert abs((w["switch_s"] - writes[0]["switch_s"]) * 120 - turn) < .25, w
        offset = (w["switch_s"] - w["target_s"]) / w["period_s"]
        assert abs(offset - (1.5 if late else .5)) < 1e-5, f"wrong slot D + {offset:.3f}T"
    expected, endpoint = (HDR if hdr else EXPECTED)[number]
    assert writes[-1]["bounds"][:2] == rows[-1]["bounds"][:2] == endpoint
    momentum = [w for w in writes if w["momentum"]]
    start = momentum[0]["switch_s"]
    assert round((momentum[-1]["switch_s"] - start) * 120) + 1 == expected
    # Check the whole scheduled tail as well. JPEG #3 ends with a
    # four-position taper. The other interrupted flicks have one step left.
    tail = {169: 1, 185: 1} if hdr else {3: 3, 85: 1}
    expected += tail.get(number, 0)
    # A display sample is timestamped at the refresh following the
    # half-period animation switch. Evaluate it on that refresh grid.
    if display:
        start += momentum[0]["period_s"] / 2
    samples = [[] for _ in range(expected)]
    initial = None
    with (folder / "frames.csv").open() as data:
        for frame in csv.DictReader(data):
            time = float(frame["ca_s"])
            if time < inputs[0]["ca_s"] and frame["hash"] != "0":
                initial = frame["hash"]
            index = round((time - start) * 120)
            if 0 <= index < expected:
                samples[index].append(frame)
    assert initial, "no image sampled before the first input"
    bad = [(i, [f["status"] for f in frames]) for i, frames in enumerate(samples)
           if len(frames) != 1 or frames[0]["status"] != "changed"]
    assert not bad, f"{len(bad)} missing, repeated or multiple samples, first cases {bad[:5]}"
    hashes = [frames[0]["hash"] for frames in samples]
    assert len(set(hashes)) == expected, "revisited an earlier image"
    print(f"#{number} D + {1.5 if late else .5}T  {len(momentum)} writes  "
          f"{expected} changes  final {endpoint}  min margin {min(w['margin_ms'] for w in writes):.2f} ms")
    return initial, hashes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--session", type=Path, help="also verify against the original human session")
    parser.add_argument("--verify-only", type=Path, metavar="FOLDER",
                        help="check saved replay rounds without launching the app")
    parser.add_argument("--dng", type=Path, metavar="2.DNG",
                        help="run the recorded HDR suite against the specified 2.DNG")
    parser.add_argument("--rounds", type=int, default=1)
    parser.add_argument("--display-sample", action="store_true",
                        help="sample the on-screen viewport center instead of the isolated window")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("expected positive rounds")
    hdr = args.dng is not None
    cases = HDR if hdr else EXPECTED
    control = 114 if hdr else 33
    late_cases = {62} if hdr else {11, 68}
    runs = [(n, n in late_cases) for n in cases]
    runs.insert(list(cases).index(control) + 1, (control, True))
    if args.session:
        verify_source(args.session, hdr)
    binary = args.build / "tests/FovellePanTest.app/Contents/MacOS/FovellePanTest"
    dest = args.verify_only or Path(tempfile.mkdtemp(prefix="pan-replay-", dir=args.build))
    print(f"Logs in {dest}", flush=True)
    failures = []
    reference = {}
    compared = set()
    for iteration in range(args.rounds):
        early_control = None
        for number, late in runs:
            name = f"{iteration + 1:02}-{number}-{'late' if late else 'early'}"
            path = dest / name
            if not args.verify_only:
                cmd = [binary, "--output", path, "--seconds", "12" if hdr else "7",
                       "--replay", fixture_path(number, hdr)]
                if hdr:
                    cmd.extend(["--image", args.dng.resolve()])
                if late:
                    cmd.append("--late-start")
                if args.display_sample:
                    cmd.append("--display-sample")
                with (dest / f"{name}.log").open("w") as log:
                    subprocess.run(cmd, check=True, timeout=15, stdout=log, stderr=subprocess.STDOUT)
            folders = list(path.glob("synthetic-*"))
            if len(folders) != 1:
                parser.error(f"expected one replay under {path}")
            try:
                initial, hashes = verify(folders[0], number, late, args.display_sample, hdr)
                # Match the existing screen matrix: compare pixel hashes
                # only for identical pre-input images. Always require the
                # paired early/late control to start from the same image.
                if number == control:
                    if not late:
                        early_control = initial
                    else:
                        assert early_control is not None, "early control did not pass"
                        assert early_control == initial, "different early/late control images"
                key = number, initial
                if key in reference:
                    assert reference[key] == hashes, "changed image order"
                    compared.add(number)
                else:
                    reference[key] = hashes
                    print(f"Reference #{number} initial image {initial}")
            except AssertionError as error:
                print(f"FAIL {name}  {error or 'trace mismatch'}")
                failures.append(name)
    if args.rounds > 1 and set(cases) - compared:
        failures.append(f"no matching image pair for {sorted(set(cases) - compared)}")
    if failures:
        raise SystemExit(f"Failed replays: {', '.join(failures)}")


if __name__ == "__main__":
    main()
