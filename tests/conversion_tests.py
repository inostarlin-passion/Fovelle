#!/usr/bin/env python3
"""Conversion contracts exercised through the packaged application binary."""
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

from PIL import Image, ImageCms

ROOT = Path(__file__).resolve().parents[1]
APP = Path(sys.argv.pop(1)).resolve()


class ConversionTests(unittest.TestCase):
    def setUp(self):
        sandbox = tempfile.TemporaryDirectory(prefix="fovelle-conversion-")
        self.addCleanup(sandbox.cleanup)
        self.root = Path(sandbox.name)
        self.output = self.root / "out"
        self.output.mkdir()

    def conversion(self, sources, target, **options):
        request = dict(sources=[str(path) for path in sources], target=target,
                       directory=str(self.output), **options)
        result = subprocess.run(
            [str(APP), "--conversion-run"], input=json.dumps(request), text=True,
            env=dict(os.environ, QT_QPA_PLATFORM="offscreen"), capture_output=True, timeout=40,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def image(self, name="source.png", size=(8, 6), mode="RGB", color=(100, 20, 40)):
        path = self.root / name
        Image.new(mode, size, color).save(path)
        return path

    def outputs(self, result):
        return [Path(entry["path"]) for entry in result.get("results", [])
                if entry["status"] in ("published", "sync")]

    def test_cv01_wiring(self):
        actions = (ROOT / "src/actionmanager.cpp").read_text()
        for action in ("convertformat", "batchconvert", "conversiontasks"):
            self.assertGreaterEqual(actions.count(f'"{action}"'), 3)
        self.assertIn("--conversion-worker", (ROOT / "src/main.cpp").read_text())
        self.assertIn("RENAME_EXCL", (ROOT / "src/imageconversion.cpp").read_text())
        self.assertIn("--conversion-run", (ROOT / "dist/scripts/smoke-release-artifact.py").read_text())
        for path in ("CMakeLists.txt", "src/src.pri"):
            self.assertIn("imageconversion.cpp", (ROOT / path).read_text())

    def test_cv02_static_formats(self):
        path = self.image()
        original = path.read_bytes()
        for target, format_name in dict(jpg="JPEG", png="PNG", bmp="BMP", gif="GIF",
                                        tiff="TIFF", webp="WEBP").items():
            with self.subTest(target=target):
                result = self.conversion([path], target, approved=True)
                self.assertEqual(len(self.outputs(result)), 1, result)
                output = self.outputs(result)[0]
                with Image.open(output) as decoded:
                    self.assertEqual((decoded.format, decoded.size), (format_name, (8, 6)))
                    decoded.load()
                if target == "bmp":
                    self.assertEqual(int.from_bytes(output.read_bytes()[28:30], "little"), 24)
        self.assertEqual(path.read_bytes(), original)

    def test_cv03_transparency(self):
        path = self.image(mode="RGBA", color=(0, 0, 0, 128))
        plan = self.conversion([path], "jpg", probe=True)
        self.assertIn("flatten", plan["items"][0]["impacts"])
        self.assertFalse(self.outputs(self.conversion([path], "jpg")))
        result = self.conversion([path], "jpg", approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertGreater(decoded.getpixel((0, 0))[0], 175)

    def test_cv04_dimension_bound(self):
        path = self.image(size=(16384, 32))
        plan = self.conversion([path], "webp", probe=True)
        self.assertIn("error", plan["items"][0])
        result = self.conversion([path], "webp", width=16383, height=32, approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.size, (16383, 32))

    def test_cv05_exclusive_publication(self):
        path = self.image()
        existing = self.output / "source-converted.png"
        existing.write_bytes(b"existing")
        link = self.output / "source-converted-2.png"
        link.symlink_to("missing")
        result = self.conversion([path], "png", approved=True)
        self.assertEqual([out.name for out in self.outputs(result)], ["source-converted-3.png"])
        result = self.conversion([path], "png", approved=True, conflict="skip")
        self.assertEqual(result["results"][0]["status"], "skipped")
        self.assertEqual(existing.read_bytes(), b"existing")
        self.assertEqual(os.readlink(link), "missing")

    def test_cv06_pages(self):
        source = self.root / "pages.tiff"
        Image.new("RGB", (8, 6), "red").save(
            source, save_all=True, append_images=[Image.new("RGB", (5, 10), "blue")])
        result = self.conversion([source], "tiff", approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.n_frames, 2)
            self.assertEqual(decoded.size, (8, 6))
            decoded.seek(1)
            self.assertEqual(decoded.size, (5, 10))
        result = self.conversion([source], "png", approved=True, sequence="split")
        names = [out.name for out in self.outputs(result)]
        self.assertEqual(names, ["pages-converted-page-0001.png", "pages-converted-page-0002.png"])
        for output, size in zip(self.outputs(result), [(8, 6), (5, 10)]):
            with Image.open(output) as decoded:
                self.assertEqual(decoded.size, size)

    def test_cv07_animation(self):
        source = self.root / "animated.gif"
        first = Image.new("RGBA", (8, 6))
        first.putpixel((0, 0), (255, 0, 0, 255))
        second = Image.new("RGBA", (8, 6))
        second.putpixel((1, 0), (0, 255, 0, 255))
        first.save(source, save_all=True, append_images=[second], duration=[30, 120],
                   loop=0, disposal=2)
        for target in ("gif", "webp"):
            with self.subTest(target=target):
                result = self.conversion([source], target, lossless=True, approved=True)
                self.assertEqual(len(self.outputs(result)), 1, result)
                with Image.open(self.outputs(result)[0]) as decoded:
                    self.assertEqual(decoded.n_frames, 2)
                    self.assertEqual(decoded.info.get("loop"), 0)
                    for frame, duration in enumerate((30, 120)):
                        decoded.seek(frame)
                        pixels = decoded.convert("RGBA")
                        self.assertEqual(pixels.getpixel((frame, 0))[3], 255)
                        self.assertEqual(pixels.getpixel((1 - frame, 0))[3], 0)
                        self.assertEqual(decoded.info.get("duration"), duration)

    def test_cv08_svg_and_raw(self):
        svg = self.root / "vector.svg"
        svg.write_text('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8 6">'
                       '<rect width="8" height="6" fill="red"/></svg>')
        result = self.conversion([svg], "png", width=16, height=12, approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.size, (16, 12))
        compressed = self.root / "vector.svgz"
        compressed.write_bytes(gzip.compress(svg.read_bytes()))
        result = self.conversion([compressed], "png", width=16, height=12, approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.size, (16, 12))
        bad = self.root / "external.svg"
        bad.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="8" height="6">'
                       '<image href="file:///external.png"/></svg>')
        self.assertFalse(self.outputs(self.conversion([bad], "png", approved=True)))
        dng = ROOT / "tests/data/portable-hdr/bayer.dng"
        result = self.conversion([dng], "png", approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.size, (512, 512))

    def test_cv09_source_version(self):
        path = self.image()
        plan = self.conversion([path], "png", probe=True)
        path.unlink()
        self.image(color=(0, 60, 0))
        result = self.conversion([path], "png", expected=[plan["items"][0]["version"]], approved=True)
        self.assertFalse(self.outputs(result))
        self.assertEqual(list(self.output.iterdir()), [])

    def test_cv10_mixed_sources(self):
        path = self.image()
        bad = self.root / "bad.png"
        bad.write_bytes(b"broken")
        plan = self.conversion([path, bad], "png", probe=True)
        self.assertIn("error", plan["items"][1])
        self.assertFalse(self.outputs(self.conversion([path, bad], "png", approved=True)))
        result = self.conversion([path, bad], "png", approved=True, exclude=True)
        self.assertEqual(len(self.outputs(result)), 1, result)

    def test_cv11_metadata(self):
        source = self.root / "located.jpg"
        exif = Image.Exif()
        exif[274] = 6
        exif[306] = "2026:11:28 00:00:00"
        exif[34853] = {1: "N", 2: (30., 15., 0.), 3: "E", 4: (120., 0., 0.)}
        Image.new("RGB", (8, 6), "red").save(source, exif=exif)
        for target in ("jpg", "png"):
            with self.subTest(target=target):
                default = self.conversion([source], target, approved=True)
                self.assertEqual(len(self.outputs(default)), 1, default)
                with Image.open(self.outputs(default)[0]) as decoded:
                    self.assertEqual(decoded.size, (6, 8))
                    self.assertNotIn(34853, decoded.getexif())
                gps = self.conversion([source], target, approved=True, gps=True, exif=False)
                self.assertEqual(len(self.outputs(gps)), 1, gps)
                with Image.open(self.outputs(gps)[0]) as decoded:
                    self.assertEqual(decoded.getexif().get_ifd(34853)[2], (30., 15., 0.))
                    self.assertNotIn(306, decoded.getexif())

    def test_cv12_high_depth(self):
        source = self.root / "step.png"
        image = Image.new("I;16", (3, 1))
        image.putdata([256, 20002, 60000])
        image.save(source)
        for target in ("png", "tiff"):
            with self.subTest(target=target):
                result = self.conversion([source], target, approved=True, uncompressed=True)
                self.assertEqual(len(self.outputs(result)), 1, result)
                output = self.outputs(result)[0]
                data = output.read_bytes()
                if target == "png":
                    self.assertEqual((data[24], data[25]), (16, 6))
                    compressed = []
                    offset = 8
                    while offset < len(data):
                        size, tag = struct.unpack_from(">I4s", data, offset)
                        if tag == b"IDAT":
                            compressed.append(data[offset + 8:offset + 8 + size])
                        offset += size + 12
                    raw = bytearray(zlib.decompress(b"".join(compressed)))
                    filter_type = raw.pop(0)
                    self.assertIn(filter_type, range(5))
                    # The single row has zero-valued neighbors above it.
                    for i in range(8, len(raw)):
                        left = raw[i - 8]
                        if filter_type == 3:
                            raw[i] = (raw[i] + left // 2) % 256
                        elif filter_type in (1, 4):
                            raw[i] = (raw[i] + left) % 256
                    samples = [struct.unpack_from(">H", raw, x * 8)[0] for x in range(3)]
                else:
                    with Image.open(output) as decoded:
                        self.assertTrue(all(bits == 16 for bits in decoded.tag_v2[258]))
                        self.assertEqual(decoded.tag_v2[259], 1)
                        offset = decoded.tag_v2[273][0]
                        stride = len(decoded.tag_v2[258]) * 2
                    order = "<" if data.startswith(b"II") else ">"
                    samples = [struct.unpack_from(order + "H", data, offset + x * stride)[0]
                               for x in range(3)]
                self.assertEqual(samples, [256, 20002, 60000])
        icc_source = self.root / "profile.png"
        profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        Image.new("RGB", (8, 6), "green").save(icc_source, icc_profile=profile)
        for target in ("png", "jpg"):
            result = self.conversion([icc_source], target, approved=True)
            self.assertEqual(len(self.outputs(result)), 1, result)
            with Image.open(self.outputs(result)[0]) as decoded:
                self.assertIn("sRGB", ImageCms.getProfileName(
                    ImageCms.ImageCmsProfile(io.BytesIO(decoded.info["icc_profile"]))))

    def test_cv16_lossless_low_alpha(self):
        source = self.root / "straight.png"
        values = [(203, 21, 127, 1), (19, 133, 69, 17), (27, 201, 11, 128),
                  (20, 30, 40, 255)]
        image = Image.new("RGBA", (4, 1))
        image.putdata(values)
        image.save(source)
        result = self.conversion([source], "png", approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            rgba = decoded.convert("RGBA")
            self.assertEqual([rgba.getpixel((x, 0)) for x in range(4)], values)

    def test_cv18_24mp_baseline(self):
        source = self.image("photo.jpg", (6000, 4000))
        durations = []
        runs = 30 if os.environ.get("FOVELLE_CONVERSION_BENCHMARK") else 1
        for _ in range(runs):
            start = time.monotonic()
            result = self.conversion([source], "jpg", quality=90, approved=True)
            durations.append(time.monotonic() - start)
            self.assertEqual(len(self.outputs(result)), 1, result)
            output = self.outputs(result)[0]
            with Image.open(output) as decoded:
                self.assertEqual(decoded.size, (6000, 4000))
            output.unlink()
        if runs > 1:
            p95 = sorted(durations)[28]
            print(json.dumps(dict(runs=runs, cli_p95_seconds=p95,
                                  fixture_sha256=hashlib.sha256(source.read_bytes()).hexdigest(),
                                  seconds=durations)))
            self.assertLessEqual(p95, 3)


if __name__ == "__main__":
    unittest.main(verbosity=2)
