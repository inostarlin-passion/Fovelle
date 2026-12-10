#!/usr/bin/env python3
"""Compare Fovelle's production viewport on identical image files."""
import argparse
import gzip
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from format_coverage import FORMATS, PLATFORM_FORMATS, ROOT, check_static, fixtures, write_avci


def additional_fixtures(folder, samples, image_module):
    source = folder / "pattern.png"
    pattern = image_module.new("RGB", (768, 512))
    pattern.putdata([
        ((x * 13 + y * 5) % 256, (x // 13 * 31 + y) % 256, (y // 11 * 7 + x) % 256)
        for y in range(pattern.height) for x in range(pattern.width)
    ])
    pattern.save(source)
    avci = folder / "pattern.avci"
    if write_avci(avci, source):
        samples["AVC Still Image"] = avci
    samples["Large SDR JPEG"] = folder / "large.jpg"
    pattern.resize((7200, 4800)).save(samples["Large SDR JPEG"], quality=83)

    for label, ext, command in (
        ("Adobe Photoshop", "psd", ["sips", "-s", "format", "psd", str(source), "--out"]),
        ("ASTC Textures", "astc", ["sips", "-s", "format", "astc", str(source), "--out"]),
        ("HEIF Image Sequence", "heics", None),
        ("JPEG XL", "jxl", ["cjxl", str(source)]),
        ("OpenEXR", "exr", ["sips", "-s", "format", "exr", str(source), "--out"]),
        ("PVRTC Textures", "pvr", ["sips", "-s", "format", "pvr", str(source), "--out"]),
        ("QuickDraw Picture", "pict", ["magick", str(source)]),
        ("Radiance HDR", "hdr", ["magick", str(source)]),
        ("Windows Cursor", "cur", ["magick", str(source), "-resize", "128x128"]),
    ):
        if command is None:
            samples[label] = ROOT / "tests/data/heif-display/PQ.heics"
            continue
        path = folder / f"generated.{ext}"
        if shutil.which(command[0]) and subprocess.run(
            [*command, str(path)], capture_output=True, timeout=30
        ).returncode == 0 and path.is_file():
            samples.setdefault(label, path)

    width, height = 192, 128
    colors = ("#b62767", "#305dd1", "#805b16")
    sample = folder / "pattern.svg"
    blocks = "".join(f'<rect x="{x}" y="{y}" width="16" height="16" '
                     f'fill="{colors[(x // 16 + y // 16) % 3]}"/>'
                     for x in range(0, width, 16) for y in range(0, height, 16))
    sample.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" '
                      f'height="{height}">{blocks}</svg>')
    samples["SVG"] = sample
    samples["Compressed SVG"].write_bytes(gzip.compress(sample.read_bytes(), mtime=0))
    samples["EPS"].write_text(
        "%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 2400 1600\n"
        "0.15 0.57 0.33 setrgbcolor 0 0 2400 1600 rectfill\n"
        "0.8 0.15 0.5 setrgbcolor 0 1 40 { 49 mul 300 16 900 rectfill } for showpage\n%%EOF\n"
    )
    samples["Portable FloatMap"].write_bytes(
        f"PF\n{width} {height}\n-1.0\n".encode()
        + b"".join(struct.pack("<3f", (x % 80) / 40, .23, (y % 50) / 30)
                   for y in range(height) for x in range(width))
    )
    samples["X11 Pixmap"].write_text(
        '/* XPM */\nstatic const char *sample[] = {\n'
        f'"{width} {height} 2 1",\n"a c #cc4020",\n"b c #20cc40",\n'
        + ",\n".join(f'"{("a" * 16 + "b" * 16 if y % 32 < 16 else "b" * 16 + "a" * 16) * 6}"'
                     for y in range(height))
        + "\n};\n"
    )


def run_one(binary, path, strict):
    environment = dict(os.environ, QT_QPA_PLATFORM="cocoa",
                       FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1",
                       FOVELLE_TEST_SUITE="WindowBehaviorTests",
                       FOVELLE_PERFORMANCE_IMAGE=str(path))
    if strict:
        environment["FOVELLE_REQUIRE_240HZ"] = "1"
    else:
        environment.pop("FOVELLE_REQUIRE_240HZ", None)
    process = subprocess.run([str(binary), "testInteractionPerformance"], env=environment,
                             capture_output=True, text=True, timeout=40)
    prefix = "FOVELLE_INTERACTION_METRICS "
    output = process.stdout + process.stderr
    metrics = next((json.loads(line.split(prefix, 1)[1]) for line in output.splitlines()
                    if prefix in line), None)
    if process.returncode == 0 and metrics:
        return dict(status="measured", metrics=metrics)
    return dict(status="failed", metrics=metrics,
                log="\n".join(line for line in output.splitlines()
                               if "FAIL" in line or "Loc:" in line or "fatal" in line.lower()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--candidate", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--label", action="append")
    parser.add_argument("--require-240", action="store_true")
    parser.add_argument("--check-catalog", action="store_true")
    parser.add_argument("--check-results", type=Path)
    parser.add_argument("--check-report", type=Path)
    args = parser.parse_args()
    labels = sorted(set(FORMATS + PLATFORM_FORMATS + ("HDR JPEG", "Large SDR JPEG")),
                    key=str.casefold)
    if args.check_catalog:
        check_static()
        assert len(labels) == len(set(labels))
        if args.check_results:
            rows = json.loads(args.check_results.read_text())
            assert set(rows) == set(labels)
            variants_in_run = set(next(iter(rows.values())))
            assert variants_in_run and variants_in_run <= {"baseline", "candidate"}
            for variants in rows.values():
                assert set(variants) == variants_in_run
                for entry in variants.values():
                    assert entry["status"] in {"missing_fixture", "measured", "failed"}
                    if entry["status"] == "measured":
                        metrics = entry["metrics"]
                        assert metrics["display_hz"] > 0
                        for operation in ("zoom", "pan"):
                            assert metrics[operation]["input_hz"] > 0
                            assert "display_capture_fps" in metrics[operation]
        if args.check_report:
            report = args.check_report.read_text()
            assert all(report.count(f"| {label} |") == 1 for label in labels)
        return 0
    if not args.output or not (args.baseline or args.candidate):
        parser.error("provide an output and at least one test executable")
    if args.require_240 and not args.candidate:
        parser.error("--require-240 needs a candidate")
    if args.label and not set(args.label) <= set(labels):
        parser.error("unknown --label")
    from PIL import Image

    rows = {}
    with tempfile.TemporaryDirectory(prefix="fovelle-interaction-") as tmp:
        folder = Path(tmp)
        assets = folder / "assets"
        assets.mkdir()
        samples = fixtures(assets, Image, (192, 128))
        additional_fixtures(assets, samples, Image)
        if alternate := os.environ.get("FOVELLE_FORMAT_SAMPLE_MANIFEST"):
            manifest = Path(alternate).resolve()
            for label, value in json.loads(manifest.read_text()).items():
                if label in labels:
                    samples[label] = (manifest.parent / value).resolve()
        for index, label in enumerate(label for label in labels
                                      if not args.label or label in args.label):
            rows[label] = {}
            for variant, binary in (("baseline", args.baseline), ("candidate", args.candidate)):
                if not binary:
                    continue
                if label not in samples or not samples[label].is_file():
                    rows[label][variant] = dict(status="missing_fixture")
                    continue
                isolated = folder / str(index)
                isolated.mkdir(exist_ok=True)
                path = isolated / samples[label].name
                if not path.exists():
                    path.symlink_to(samples[label].resolve())
                try:
                    rows[label][variant] = run_one(binary.resolve(), path,
                                                   args.require_240 and variant == "candidate")
                except subprocess.TimeoutExpired:
                    rows[label][variant] = dict(status="failed", log="process timeout")
            print(label, *(result["status"] for result in rows[label].values()), flush=True)
            args.output.write_text(json.dumps(rows, indent=2) + "\n")
    return int(args.require_240
               and any(entries.get("candidate", {}).get("status") != "measured"
                       for entries in rows.values()))


if __name__ == "__main__":
    raise SystemExit(main())
