"""Opt-in foreground smoke test for FovellePanTest. No external Python packages."""
import argparse
import csv
import json
from pathlib import Path
import subprocess
import tempfile


def check_files(folder):
    meta = json.loads((folder / "session.json").read_text())
    rows = [json.loads(line) for line in (folder / "timeline.jsonl").read_text().splitlines()]
    with (folder / "frames.csv").open() as data:
        frames = list(csv.DictReader(data))
    assert meta["loaded"] and rows[0]["kind"] == "ready" and rows[-1]["kind"] == "end"
    assert all(a > b for a, b in zip(rows[0]["bounds"][2:], rows[0]["viewport"]))
    assert len(frames) == meta["window_samples"]
    assert sum(f["status"] == "changed" for f in frames) == meta["window_changes"]
    assert [r["seq"] for r in rows] == list(range(1, len(rows) + 1))
    assert [r["ms"] for r in rows if r["kind"] == "mark"] == meta["markers_ms"]
    assert len([r for r in rows if r["kind"] == "tick"]) == meta["ticks"]
    assert (folder / "summary.txt").read_text().count(meta["image"]) == 1
    trace = (folder / "pan.log").read_text()
    writes = [r for r in rows if r["kind"] == "write"]
    assert len(writes) == trace.count("FOVELLE_PAN_FRAME")
    assert meta["unmatched_writes"] == 0
    for write in writes:
        event = rows[write["input_seq"] - 1]
        assert event["kind"] == "input" and event["ca_s"] == write["arrival_s"]
        assert event["requests"] == write["requests"]
        assert event["momentum"] == write["momentum"]
        # The layer reconstructs the size from transformed corners. Fractional
        # zoom can round the last few bits differently from the input rectangle.
        assert len(event["bounds"]) == len(write["bounds"]) == 4
        assert all(abs(a - b) < 1e-8 for a, b in zip(event["bounds"], write["bounds"]))
    return meta, rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path(
        "build/tests/FovellePanTest.app/Contents/MacOS/FovellePanTest"))
    parser.add_argument("--image", type=Path, help="override the default Muse on Pegasus PNG")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        base = [str(args.binary.resolve()), "--output", tmp]
        cmd = base.copy()
        if args.image:
            cmd.extend(["--image", str(args.image.resolve())])
        for bad in ("0", "181"):
            assert subprocess.run(cmd + ["--seconds", bad], timeout=5,
                                  stdout=subprocess.DEVNULL).returncode == 2
        assert not list(Path(tmp).iterdir())
        # The large PNG can take longer to decode than the old 15 s process limit.
        subprocess.run(cmd + ["--self-test"], timeout=190, check=True)
        folder, = Path(tmp).glob("synthetic-*")
        meta, rows = check_files(folder)
        assert meta["synthetic"] and meta["reason"] == "closed" and meta["limit_seconds"] == 180
        expected = args.image.name if args.image else "014 Muse on Pegasus - Odilon Redon 1907.png"
        assert meta["image"] == expected
        if not args.image:
            assert meta["backend"] == "SDR" and (meta["width"], meta["height"]) == (23094, 31390)
        if meta["backend"] == "HDR":
            assert meta["hdr_surface_ready_ms"] < next(r["ms"] for r in rows if r["kind"] == "input")
        assert meta["finger_events"] == meta["momentum_events"] == 8
        assert meta["finger_writes"] and meta["momentum_writes"] and meta["handoffs"] == 1
        assert meta["zoom_changes"] and len(meta["markers_ms"]) == 1
        assert any(r["kind"] == "gesture" and r["value"] > 0 for r in rows)
        assert any(r["kind"] == "attempt" and r["accepted"] and r["pending_seq"] for r in rows)
        assert not rows[-1]["pending"] and not rows[-1]["clock_running"]
        print("Close, input, handoff, zoom and mark verified. Window sampling:",
              meta["window_sampling"], meta["window_changes"], "changes")
        # The session limit includes loading. Use a small local override to
        # test the two-second timeout independently of external disk speed.
        small = Path(__file__).resolve().parent / "data" / "focus_transparency.png"
        subprocess.run(base + ["--image", str(small), "--seconds", "2", "--no-capture"],
                       timeout=10, check=True)
        folder, = Path(tmp).glob("pan-*")
        meta, _ = check_files(folder)
        assert meta["image"] == small.name
        assert meta["reason"] == "timeout" and 1999 <= meta["duration_ms"] < 3500
        assert not meta["synthetic"] and meta["window_sampling"] == "disabled"
        print("Timeout, separate folders and capture opt-out verified.")


if __name__ == "__main__":
    main()
