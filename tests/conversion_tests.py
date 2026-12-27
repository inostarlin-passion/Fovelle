#!/usr/bin/env python3
"""Conversion contracts exercised through the packaged application binary."""
from concurrent.futures import ThreadPoolExecutor
import gzip
import hashlib
import io
import json
import os
import random
import re
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

from PIL import Image, ImageChops, ImageCms, ImageSequence, ImageStat, features

ROOT = Path(__file__).resolve().parents[1]
APP = Path(sys.argv.pop(1)).resolve()


class ConversionTests(unittest.TestCase):
    def setUp(self):
        sandbox = tempfile.TemporaryDirectory(prefix="fovelle-conversion-")
        self.addCleanup(sandbox.cleanup)
        self.root = Path(sandbox.name)
        self.output = self.root / "out"
        self.output.mkdir()

    def conversion(self, sources, target, environment=None, *, file_input=False, **options):
        request = dict(sources=[str(path) for path in sources], target=target,
                       directory=str(self.output))
        request.update(options)
        result = self.run_conversion(json.dumps(request), environment, file_input=file_input)
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def run_conversion(self, payload, environment=None, *, file_input=False):
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", **(environment or {}))
        if qt_core := env.pop("FOVELLE_TEST_QT_CORE", None):
            library = Path(qt_core)
            framework = next((parent for parent in library.parents
                              if parent.suffix == ".framework"), None)
            if framework is None:
                env["DYLD_LIBRARY_PATH"] = str(library.parent)
            else:
                env["DYLD_FRAMEWORK_PATH"] = str(framework.parent)
        arguments = dict(text=True, env=env, capture_output=True, timeout=40)
        command = [str(APP), "--conversion-run"]
        if not file_input:
            return subprocess.run(command, input=payload, **arguments)
        with tempfile.TemporaryFile(mode="w+") as stream:
            stream.write(payload)
            stream.seek(0)
            return subprocess.run(command, stdin=stream, **arguments)

    def image(self, name="source.png", size=(8, 6), mode="RGB", color=(100, 20, 40)):
        path = self.root / name
        Image.new(mode, size, color).save(path)
        return path

    def outputs(self, result):
        return [Path(entry["path"]) for entry in result.get("results", [])
                if entry["status"] in ("published", "sync")]

    def test_worker_payload_excludes_batch_publication_state(self):
        source = self.image()
        original = source.read_bytes()
        # This parent-only field fits the command frame. The worker envelope
        # with duplicate source metadata would exceed the worker frame limit.
        request = dict(sources=[str(source)], target="png", directory=str(self.output),
                       approved=True, published={"history": ""})
        request["published"]["history"] = "x" * (8 * 1024 * 1024 - len(json.dumps(request)))
        result = self.conversion([source], "png", approved=True, published=request["published"],
                                 file_input=True)
        outputs = self.outputs(result)
        self.assertEqual(len(outputs), 1, str(result)[:2048])
        with Image.open(outputs[0]) as image:
            self.assertEqual(image.size, (8, 6))
            self.assertEqual(image.convert("RGB").getpixel((0, 0)), (100, 20, 40))
        self.assertEqual(source.read_bytes(), original)

    def test_command_reads_complete_bounded_pipe(self):
        source = self.image()
        result = self.conversion([source], "png", approved=True, padding="x" * (64 * 1024))
        self.assertEqual(len(self.outputs(result)), 1, result)
        request = dict(sources=[str(source)], target="png", directory=str(self.output), probe=True)
        payload = json.dumps(request).ljust(8 * 1024 * 1024 + 1)
        rejected = self.run_conversion(payload)
        self.assertEqual(rejected.returncode, 1)
        self.assertEqual(rejected.stdout, "")

    def test_cv01_wiring(self):
        actions = (ROOT / "src/actionmanager.cpp").read_text()
        for action in ("convertformat", "batchconvert"):
            self.assertGreaterEqual(actions.count(f'"{action}"'), 3)
        self.assertIn("--conversion-worker", (ROOT / "src/main.cpp").read_text())
        self.assertIn("RENAME_EXCL", (ROOT / "src/conversionexecution.cpp").read_text())
        self.assertIn("--conversion-run", (ROOT / "dist/scripts/smoke-release-artifact.py").read_text())
        for path in ("cmake/Components.cmake", "src/src.pri"):
            self.assertIn("conversionplanning.cpp", (ROOT / path).read_text())

    def test_accelerated_reduction_and_batch_order(self):
        a = Image.linear_gradient("L").resize((2048, 2048))
        b = a.rotate(90)
        source = self.root / "alpha.png"
        profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        Image.merge("RGBA", (a, b, a, b)).save(source, icc_profile=profile)
        copies = []
        for flag in ("FOVELLE_DISABLE_METAL_CONVERSION", "FOVELLE_FORCE_METAL_REDUCTION"):
            result = self.conversion([source], "jpg", {flag: "1"}, approved=True,
                                     width=640, quality=95)
            path, = self.outputs(result)
            with Image.open(path) as decoded:
                self.assertEqual(decoded.size, (640, 640))
                copies.append(decoded.convert("RGB"))
            path.unlink()
        stats = ImageStat.Stat(ImageChops.difference(*copies))
        self.assertLess(max(stats.mean), 3)
        self.assertLessEqual(max(high for low, high in stats.extrema), 12)
        oriented = self.root / "portrait.jpg"
        exif = Image.Exif()
        exif[274] = 6
        a.resize((2048, 1024)).convert("RGB").save(oriented, exif=exif)
        result = self.conversion([oriented], "jpg", approved=True, width=125)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.size, (125, 250))
            self.assertGreater(decoded.getpixel((0, 100))[0], 235)
            self.assertLess(decoded.getpixel((124, 100))[0], 20)
        files = [self.image(f"item-{i}.png", color=(10, i*20, 30)) for i in range(9)]
        result = self.conversion(files, "png", approved=True)
        self.assertEqual(len(self.outputs(result)), len(files))
        for i, path in enumerate(self.outputs(result)):
            with Image.open(path) as decoded:
                self.assertEqual(decoded.convert("RGB").getpixel((0, 0)), (10, i*20, 30))

    def test_cl01_batch_naming_reuses_preflight_geometry(self):
        engine = (ROOT / "src/conversionplanning.cpp").read_text()
        self.assertIn("QJsonObject replanBatchNames(", engine)
        naming = engine.split("QJsonObject replanBatchNames(", 1)[1].split(
            "int pendingSources(", 1)[0]
        self.assertIn("applyOutputNames", naming)
        for worker in ("preflight(", "prepare(", "callWorker(", "plannedSize("):
            self.assertNotIn(worker, naming)
        preflight = engine.split("QJsonObject preflight(", 1)[1].split(
            "QJsonObject replanBatchNames(", 1)[0]
        self.assertIn("applyOutputNames", preflight)
        panel = (ROOT / "src/conversiondialog.cpp").read_text()
        self.assertIn("ImageConversion::replanBatchNames", panel)
        self.assertIn("connect(name, &QLineEdit::textChanged, this, [this] { nameEdited(); });",
                      panel)
        feedback = panel.split("void updatePreviewFeedback()", 1)[1].split(
            "void updateControls()", 1)[0]
        self.assertNotIn("sourceList", feedback)

    def test_cl10_no_uniform_dimension_ceiling(self):
        for name in ("conversionlimits.h", "conversionlimits.cpp", "conversionplanning.cpp",
                     "conversionexecution.cpp", "imageconversioncodecs.mm", "conversiondialog.cpp"):
            text = (ROOT / "src" / name).read_text()
            for token in ("MaxSide", "MaxPixels", "64000000"):
                self.assertNotIn(token, text, name)
        codecs = (ROOT / "src/imageconversioncodecs.mm").read_text()
        self.assertIn("png_set_user_limits(png, rawSize.width(), rawSize.height())", codecs)
        self.assertNotIn("conversionMemoryBudget()", codecs)

    def test_cl11_wide_png_and_percentage(self):
        wide = self.image("wide.png", (40000, 16))
        slim = self.image("narrow.png", (32, 1))
        configs = (
            (wide, {"sizeMode": "original"}, (40000, 16)),
            (slim, {"sizeMode": "custom", "width": 40000, "height": 16, "lock": False},
             (40000, 16)),
            (slim, {"sizeMode": "percent", "percent": 2000, "limitEnlarge": False},
             (640, 20)),
        )
        for source, options, expected in configs:
            with self.subTest(options=options):
                result = self.conversion([source], "png", approved=True, **options)
                self.assertEqual(len(self.outputs(result)), 1, result)
                with Image.open(self.outputs(result)[0]) as decoded:
                    decoded.load()
                    self.assertEqual(decoded.size, expected)

    def test_cl12_output_above_old_pixel_ceiling(self):
        source = self.image("large.png", (8200, 8000))
        result = self.conversion([source], "png", approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            decoded.load()
            self.assertEqual(decoded.size, (8200, 8000))
            self.assertEqual(decoded.getpixel((8199, 7999)), (100, 20, 40))

    def test_cl13_encoder_and_numeric_limits(self):
        source = self.image()
        for target, width, height, error in (
            ("webp", 16384, 1, "dimension-limit"),
            ("png", 2147483648, 1, "dimension-invalid"),
            ("png", 2000000000, 2000000000, "dimension-invalid"),
        ):
            with self.subTest(error=error):
                plan = self.conversion([source], target, sizeMode="custom", width=width,
                                       height=height, lock=False, probe=True)
                self.assertEqual(plan["items"][0]["error"], error, plan)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_cl14_large_vector_viewport_at_small_output(self):
        source = self.root / "large-vector.svg"
        source.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="80000" height="80000">'
                          '<rect width="80000" height="80000" fill="red"/></svg>')
        result = self.conversion([source], "png", sizeMode="custom", width=16, approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            decoded.load()
            self.assertEqual(decoded.size, (16, 16))

    def test_cr01_removed_task_entry(self):
        for filename in ("actionmanager.cpp", "shortcutmanager.cpp", "conversiondialog.cpp",
                         "conversiondialog.h"):
            text = (ROOT / "src" / filename).read_text()
            if filename == "shortcutmanager.cpp":
                self.assertIn('QStringLiteral("conversiontasks")', text)
                self.assertEqual(text.count('"conversiontasks"'), 1)
            else:
                self.assertNotIn('"conversiontasks"', text)
            self.assertNotIn('"Conversion Tasks"', text)
            self.assertNotIn("showTasks(", text)
        for translations in (ROOT / "i18n").glob("*.ts"):
            self.assertNotIn("<source>Conversion Tasks</source>", translations.read_text())

    def test_cr02_standard_defaults(self):
        gif = self.root / "frames.gif"
        red = Image.new("RGB", (8, 6), "red")
        blue = Image.new("RGB", (8, 6), "blue")
        red.save(gif, save_all=True, append_images=[blue], duration=[30, 120], loop=0)
        for index in (-1, 1):
            result = self.conversion([gif], "png", standardDefaults=True, currentFrame=index,
                                     approved=True)
            self.assertEqual(len(self.outputs(result)), 1, result)
            with Image.open(self.outputs(result)[0]) as decoded:
                self.assertEqual(decoded.convert("RGB").getpixel((0, 0)), (255, 0, 0))
        result = self.conversion([gif], "webp", standardDefaults=True, approved=True)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.n_frames, 2)
            self.assertEqual(decoded.convert("RGB").getpixel((0, 0)), (255, 0, 0))
        tiff = self.root / "pages.tiff"
        red.save(tiff, save_all=True, append_images=[blue])
        result = self.conversion([tiff], "tiff", standardDefaults=True, approved=True)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.n_frames, 2)
            self.assertEqual(decoded.tag_v2[259], 5)
        located = self.root / "located.jpg"
        exif = Image.Exif()
        exif[34853] = {1: "N", 2: (30., 15., 0.), 3: "E", 4: (120., 0., 0.)}
        red.save(located, exif=exif)
        result = self.conversion([located], "png", standardDefaults=True, approved=True)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertNotIn(34853, decoded.getexif())

    def test_short_gif_timing_in_webp_and_static_gif_fallback(self):
        gif = self.root / "short-delay.gif"
        red = Image.new("RGB", (8, 6), "red")
        red.save(gif, save_all=True, append_images=[Image.new("RGB", red.size, "blue")],
                 duration=[10, 120], loop=0)
        for target in ("gif", "webp"):
            with self.subTest(target=target):
                plan = self.conversion([gif], target, probe=True, standardDefaults=True)
                self.assertEqual(plan["items"][0]["sequence"],
                                 "first" if target == "gif" else "preserve", plan)
                result = self.conversion([gif], target, approved=True, lossless=True,
                                         standardDefaults=True, currentFrame=1)
                self.assertEqual(len(self.outputs(result)), 1, result)
                with Image.open(self.outputs(result)[0]) as decoded:
                    self.assertEqual(decoded.n_frames, 1 if target == "gif" else 2)
                    self.assertEqual(decoded.convert("RGB").getpixel((0, 0)), (255, 0, 0))

    def test_cw01_preview_measurement_contract(self):
        parent = (ROOT / "src/conversionplanning.cpp").read_text() + (ROOT / "src/conversioncommand.cpp").read_text()
        worker = (ROOT / "src/imageconversioncodecs.mm").read_text()
        panel = (ROOT / "src/conversiondialog.cpp").read_text()
        self.assertIn('request.value("probe").toBool()', parent)
        self.assertIn('QJsonObject measureSizes(', parent)
        self.assertIn("openMeasurement()", worker)
        self.assertIn("unlink(", worker.split("openMeasurement()", 1)[1].split("bool add(", 1)[0])
        self.assertIn("File size estimate unavailable.", panel)
        self.assertNotIn("bytesPerPixel", parent)
        self.assertIn("startSizeMeasurement(items);", panel)
        self.assertIn("sizeMeasurementRevision != revision", panel)
        self.assertIn("sizeMeasureCancel->store(true)", panel)

    def test_cw03_webp_timeline_and_loop(self):
        path = self.root / "short.gif"
        frames = [Image.new("RGB", (10, 8), color) for color in ("red", "blue", "green")]
        frames[0].save(path, save_all=True, append_images=frames[1:], duration=[10, 30, 120], loop=2)
        result = self.conversion([path], "webp", approved=True, standardDefaults=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.n_frames, 3)
            self.assertEqual(decoded.info["loop"], 3)
            for index, duration in enumerate((10, 30, 120)):
                decoded.seek(index)
                self.assertEqual(decoded.convert("RGB").getpixel((4, 4)), frames[index].getpixel((4, 4)))
                self.assertEqual(decoded.info["duration"], duration)

    def test_cw03_single_play_and_loop_limit(self):
        first = Image.new("RGB", (8, 6), "red")
        second = Image.new("RGB", first.size, "blue")
        for container, loop in (("GIF", None), ("GIF", 0), ("GIF", 2), ("PNG", 1)):
            with self.subTest(container=container, loop=loop):
                path = self.root / ("play.gif" if container == "GIF" else "play.apng")
                timing = dict(loop=loop) if loop is not None else {}
                first.save(path, container, save_all=True, append_images=[second],
                           duration=[40, 80], **timing)
                result = self.conversion([path], "webp", standardDefaults=True, approved=True)
                with Image.open(self.outputs(result)[0]) as decoded:
                    expected = (1 if loop is None else 0 if loop == 0 else loop + 1) if container == "GIF" else loop
                    self.assertEqual(decoded.info["loop"], expected)
                if container == "GIF":
                    gif = self.conversion([path], "gif", standardDefaults=True, approved=True)
                    with Image.open(self.outputs(gif)[0]) as decoded:
                        self.assertEqual(decoded.info.get("loop"), loop)
        path = self.root / "large-loop.gif"
        first.save(path, save_all=True, append_images=[second], duration=[40, 80], loop=65535)
        for target in ("gif", "webp"):
            plan = self.conversion([path], target, standardDefaults=True, probe=True)
            self.assertEqual(plan["items"][0].get("error"), "animation-loops", plan)
        still = self.conversion([path], "png", standardDefaults=True, approved=True)
        with Image.open(self.outputs(still)[0]) as decoded:
            self.assertEqual(decoded.n_frames, 1)

    def test_cw04_repeated_visible_frames(self):
        for transparent in (False, True):
            with self.subTest(transparent=transparent):
                self.check_repeated_gif_frames(transparent)

    def check_repeated_gif_frames(self, transparent):
        path = self.root / "repeated.gif"
        if transparent:
            first = Image.new("RGBA", (12, 8))
            first.putpixel((2, 2), (255, 0, 0, 255))
            second = Image.new("RGBA", first.size)
            second.putpixel((3, 2), (0, 0, 255, 255))
        else:
            first = Image.new("RGB", (12, 8), "red")
            second = Image.new("RGB", first.size, "blue")
        first.save(path, save_all=True, append_images=[second], duration=[40, 80], loop=0,
                   disposal=2, optimize=False)
        data = path.read_bytes()
        start, next_frame = [m.start() for m in re.finditer(b"\x21\xf9\x04", data)]
        path.write_bytes(data[:next_frame] + data[start:next_frame] + data[next_frame:])
        def visible_pixels(frame):
            return Image.alpha_composite(Image.new("RGBA", frame.size), frame.convert("RGBA")).tobytes()

        with Image.open(path) as original:
            expected = [visible_pixels(frame) for frame in ImageSequence.Iterator(original)]
        self.assertEqual(len(expected), 3)
        self.assertEqual(expected[0], expected[1])
        for target, count in (("webp", 3), ("png", 1)):
            result = self.conversion([path], target, standardDefaults=True, approved=True)
            self.assertEqual(len(self.outputs(result)), 1, result)
            with Image.open(self.outputs(result)[0]) as decoded:
                self.assertEqual(decoded.n_frames, count)
                for index in range(count):
                    decoded.seek(index)
                    self.assertEqual(visible_pixels(decoded), expected[index])
                    if target == "webp":
                        self.assertEqual(decoded.info["duration"], (40, 40, 80)[index])

    def test_cw05_zero_gif_delay(self):
        path = self.root / "zero.gif"
        first = Image.new("RGB", (8, 6), "red")
        first.save(path, save_all=True, append_images=[Image.new("RGB", first.size, "blue")],
                   duration=[0, 50], loop=0)
        plan = self.conversion([path], "webp", standardDefaults=True, probe=True)
        self.assertIn("animation-delay-default", plan["items"][0]["impacts"])
        result = self.conversion([path], "webp", standardDefaults=True, approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.n_frames, 2)
            decoded.load()
            self.assertEqual(decoded.info["duration"], 100)

    def test_cw06_measured_output_bytes(self):
        size = (160, 100)
        flat = self.image("flat.png", size)
        noise = self.root / "noise.png"
        Image.frombytes("RGB", size, random.Random(17).randbytes(size[0] * size[1] * 3)).save(noise)
        gif = ROOT / "tests/data/remediation.gif"
        tiff = self.root / "pages.tiff"
        with Image.open(flat) as first, Image.open(noise) as second:
            first.save(tiff, save_all=True, append_images=[second])
        for target, sources in (("bmp", [flat]), ("png", [flat, noise]),
                                ("jpg", [flat, noise]), ("webp", [flat, noise, gif]),
                                ("gif", [gif]), ("tiff", [tiff])):
            for source in sources:
                with self.subTest(target=target, source=source.name):
                    options = dict(quality=71, sizeMode="percent", percent=85,
                                   standardDefaults=True, approved=True)
                    before = set(self.output.iterdir())
                    estimate = self.conversion([source], target, probe=True, **options)
                    self.assertEqual(set(self.output.iterdir()), before)
                    result = self.conversion([source], target, **options)
                    actual = [path.stat().st_size for path in self.outputs(result)]
                    self.assertTrue(actual, result)
                    self.assertEqual(estimate["items"][0].get("estimatedBytes"), sum(actual), estimate)
        estimates = []
        for quality in (35, 94):
            options = dict(quality=quality, width=96, sizeMode="custom", approved=True)
            plan = self.conversion([noise], "jpg", probe=True, **options)
            result = self.conversion([noise], "jpg", **options)
            actual = self.outputs(result)[0].stat().st_size
            self.assertEqual(plan["items"][0]["estimatedBytes"], actual)
            estimates.append(actual)
        self.assertLess(*estimates)
        options = dict(quality=83, icc=False, approved=True)
        plan = self.conversion([noise], "jpg", probe=True, **options)
        result = self.conversion([noise], "jpg", **options)
        self.assertEqual(plan["items"][0]["estimatedBytes"], self.outputs(result)[0].stat().st_size)

    def test_large_streaming_estimate(self):
        source = self.image("large.png", (4200, 4200))
        for target, options in (("png", dict(depth=16, compression=0)),
                                ("tiff", dict(uncompressed=True, depth=16))):
            with self.subTest(target=target):
                before = set(self.output.iterdir())
                plan = self.conversion([source], target, probe=True, **options)
                self.assertEqual(set(self.output.iterdir()), before)
                result = self.conversion([source], target, approved=True, **options)
                actual = self.outputs(result)[0].stat().st_size
                self.assertGreater(actual, 64 * 1024 * 1024)
                self.assertEqual(plan["items"][0].get("estimatedBytes"), actual)

    def test_cw07_estimate_limit_is_nonfatal(self):
        small = self.image()
        huge = self.root / "wide.svg"
        huge.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="7400" height="7400">'
                        '<rect width="7400" height="7400" fill="red"/></svg>')
        plan = self.conversion([small, huge], "png", probe=True, batch=True)
        self.assertEqual(plan["outputCount"], 2, plan)
        self.assertGreater(plan["items"][0]["estimatedBytes"], 0)
        self.assertNotIn("estimatedBytes", plan["items"][1])
        self.assertNotIn("error", plan["items"][1])
        self.assertEqual(list(self.output.iterdir()), [])
        result = self.conversion([huge], "png", sizeMode="custom", width=8, approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)

    def test_cr05_batch_destination(self):
        first = self.image("first.png")
        second = self.image("second.png")
        shared = self.conversion([first, second], "png", directory="", batch=True,
                                 approved=True)
        self.assertEqual([path.parent for path in self.outputs(shared)], [self.root] * 2, shared)
        mixed = self.output / "other.png"
        Image.new("RGB", (8, 6), "red").save(mixed)
        missing = self.conversion([first, mixed], "png", directory="", batch=True, probe=True)
        self.assertEqual(missing.get("error"), "destination-required")
        invalid = self.conversion([first, second], "png", directory=str(first), batch=True,
                                  probe=True)
        self.assertEqual(invalid.get("error"), "destination-unavailable")
        chosen = self.conversion([first, mixed], "png", batch=True, approved=True)
        self.assertEqual([path.parent for path in self.outputs(chosen)], [self.output] * 2, chosen)
        if os.geteuid() != 0:
            read_only = self.root / "read-only"
            read_only.mkdir()
            read_only.chmod(0o500)
            self.addCleanup(read_only.chmod, 0o700)
            blocked = self.conversion([first, second], "png", directory=str(read_only),
                                      batch=True, approved=True)
            self.assertEqual([row["error"] for row in blocked["results"]],
                             ["destination-write"] * 2, blocked)
            self.assertEqual(list(read_only.iterdir()), [])

    def test_fc01_removed_rename_output(self):
        for filename in ("conversiondialog.cpp", "conversionplanning.cpp", "conversionexecution.cpp", "conversionexecution.h"):
            source = (ROOT / "src" / filename).read_text()
            for token in ("Rename Output", "renameOutput(", "renameResult("):
                self.assertNotIn(token, source)
        for translations in (ROOT / "i18n").glob("*.ts"):
            self.assertNotIn("<source>Rename Output", translations.read_text())

    def test_fc02_preflight_naming_and_conflicts(self):
        source = self.image()
        existing = self.output / "selected.png"
        existing.write_bytes(b"keep")
        result = self.conversion([source], "png", name="selected.jpeg", approved=True)
        self.assertEqual([path.name for path in self.outputs(result)], ["selected-2.png"])
        self.assertEqual(existing.read_bytes(), b"keep")
        plan = self.conversion([source], "png", name="../escape", probe=True)
        self.assertEqual(plan["items"][0]["error"], "output-name")
        result = self.conversion([source], "png", name="selected", conflict="ask")
        self.assertEqual(result["results"][0]["error"], "name-conflict")
        self.assertEqual(existing.read_bytes(), b"keep")
        self.assertFalse((self.root / "escape.png").exists())

    def assert_custom_sizes(self, width, height, locks, expected):
        sources = [self.image(name, size) for name, size in (
            ("landscape.png", (12, 8)), ("portrait.png", (8, 12)), ("square.png", (10, 10)),
        )]
        for lock in locks:
            for batch in (False, True):
                groups = [(sources, expected)] if batch else [
                    ([source], [size]) for source, size in zip(sources, expected)
                ]
                for inputs, sizes in groups:
                    with self.subTest(lock=lock, batch=batch, inputs=inputs):
                        options = dict(sizeMode="custom", width=width, height=height,
                                       lock=lock, batch=batch, approved=True)
                        plan = self.conversion(inputs, "png", probe=True, **options)
                        self.assertEqual([item.get("dimensions") for item in plan["items"]],
                                         [[list(size)] for size in sizes], plan)
                        if not lock and width and height:
                            for item in plan["items"]:
                                src_w, src_h = item["sizes"][0]
                                self.assertEqual("stretch" in item["impacts"],
                                                 src_w * height != src_h * width)
                        result = self.conversion(inputs, "png", **options)
                        self.assertEqual(len(self.outputs(result)), len(inputs), result)
                        for path, size in zip(self.outputs(result), sizes):
                            with Image.open(path) as decoded:
                                self.assertEqual(decoded.size, size)

    def test_fc03_custom_auto(self):
        self.assert_custom_sizes(0, 0, (False, True), [(12, 8), (8, 12), (10, 10)])

    def test_fc04_custom_width(self):
        self.assert_custom_sizes(18, 0, (False, True), [(18, 12), (18, 27), (18, 18)])

    def test_fc05_custom_height(self):
        self.assert_custom_sizes(0, 18, (False, True), [(27, 18), (12, 18), (18, 18)])

    def test_fc06_custom_fit(self):
        self.assert_custom_sizes(18, 18, (True,), [(18, 12), (12, 18), (18, 18)])

    def test_fc07_custom_stretch(self):
        self.assert_custom_sizes(18, 18, (False,), [(18, 18)] * 3)

    def test_fc08_custom_orientation_rounding_and_limits(self):
        rotated = self.root / "rotated.jpg"
        exif = Image.Exif()
        exif[274] = 6
        Image.new("RGB", (8, 6), "red").save(rotated, exif=exif)
        slim = self.image("slim.png", (32, 1))
        half = self.image("half.png", (6, 15))
        for source, width, expected in ((rotated, 4, (4, 5)), (slim, 1, (1, 1)),
                                        (half, 49, (49, 123))):
            result = self.conversion([source], "png", sizeMode="custom", width=width,
                                     approved=True)
            self.assertEqual(len(self.outputs(result)), 1, result)
            with Image.open(self.outputs(result)[0]) as decoded:
                self.assertEqual(decoded.size, expected)
        result = self.conversion([slim], "png", sizeMode="custom", width=64,
                                 batch=True, limitEnlarge=True, approved=True)
        with Image.open(self.outputs(result)[0]) as decoded:
            self.assertEqual(decoded.size, (32, 1))
        plan = self.conversion([slim], "webp", sizeMode="custom", width=16384,
                               height=1, lock=False, probe=True)
        self.assertEqual(plan["items"][0]["error"], "dimension-limit", plan)

    @unittest.skipUnless(features.check("avif"), "Pillow AVIF encoder unavailable")
    def test_fc14_avif(self):
        portable = self.image("alpha.avif", (12, 8), "RGBA", (200, 40, 65, 92))
        sources = [(portable, (12, 8), (6, 4))]
        if sample := os.environ.get("FOVELLE_CONVERSION_AVIF"):
            sources.append((Path(sample), (1200, 1085), (600, 543)))
        for source, original, resized in sources:
            original_hash = hashlib.sha256(source.read_bytes()).digest()
            for mode, width, expected in (("original", 0, original),
                                          ("custom", original[0] // 2, resized)):
                with self.subTest(source=source, mode=mode):
                    result = self.conversion([source], "png", sizeMode=mode, width=width,
                                             approved=True)
                    self.assertEqual(len(self.outputs(result)), 1, result)
                    with Image.open(self.outputs(result)[0]) as decoded:
                        self.assertEqual(decoded.size, expected)
                        if source == portable:
                            self.assertAlmostEqual(decoded.convert("RGBA").getpixel((0, 0))[3],
                                                   92, delta=1)
            if source != portable:
                result = self.conversion([source], "jpg", sizeMode="custom", width=600,
                                         standardDefaults=True, approved=True)
                self.assertEqual(len(self.outputs(result)), 1, result)
                with Image.open(self.outputs(result)[0]) as decoded:
                    self.assertEqual((decoded.format, decoded.size), ("JPEG", resized))
            self.assertEqual(hashlib.sha256(source.read_bytes()).digest(), original_hash)

    def test_cf01_exclusive_publication_contract(self):
        source = (ROOT / "src/conversionexecution.cpp").read_text()
        self.assertIn("RENAME_EXCL", source)
        self.assertRegex(source, r"openat\(directory, destination\.constData\(\),\s*"
                                 r"O_WRONLY \| O_CREAT \| O_EXCL \| O_NOFOLLOW")
        self.assertNotIn("destination-no-exclusive-rename", source)
        panel = (ROOT / "src/conversiondialog.cpp").read_text()
        self.assertNotIn("Choose a folder that supports saving without replacing files.", panel)
        for translations in (ROOT / "i18n").glob("*.ts"):
            self.assertNotIn("<source>Choose a folder that supports saving without replacing files.",
                             translations.read_text())

    @unittest.skipUnless(os.environ.get("FOVELLE_CONVERSION_EXFAT"), "ExFAT mount unavailable")
    def test_cf02_exfat_output(self):
        source = self.image()
        inputs = [(source, (8, 6), 4, (4, 3))]
        if sample := os.environ.get("FOVELLE_CONVERSION_AVIF"):
            inputs.append((Path(sample), (1200, 1085), 600, (600, 543)))
        with tempfile.TemporaryDirectory(prefix="fovelle-conversion-test-",
                                         dir=os.environ["FOVELLE_CONVERSION_EXFAT"]) as folder:
            saved = set()
            for source, original, width, resized in inputs:
                digest = hashlib.sha256(source.read_bytes()).digest()
                for mode, value, expected in (("original", 0, original),
                                               ("custom", width, resized)):
                    with self.subTest(source=source, mode=mode):
                        options = dict(directory=folder, sizeMode=mode, width=value, approved=True)
                        plan = self.conversion([source], "png", probe=True, **options)
                        self.assertNotIn("error", plan)
                        self.assertEqual(plan["items"][0]["dimensions"], [list(expected)])
                        result = self.conversion([source], "png", **options)
                        self.assertEqual(len(self.outputs(result)), 1, result)
                        output = self.outputs(result)[0]
                        self.assertEqual(output.parent, Path(folder))
                        info = output.stat()
                        self.assertEqual(result["results"][0]["identity"],
                                         f"{info.st_dev}:{info.st_ino}")
                        with Image.open(output) as decoded:
                            decoded.load()
                            self.assertEqual(decoded.size, expected)
                        saved.add(output)
                self.assertEqual(hashlib.sha256(source.read_bytes()).digest(), digest)
            self.assertEqual(set(Path(folder).iterdir()), saved)

    @unittest.skipUnless(os.environ.get("FOVELLE_CONVERSION_EXFAT"), "ExFAT mount unavailable")
    def test_cf03_exfat_collisions_and_concurrency(self):
        source = self.image(size=(320, 240))
        with tempfile.TemporaryDirectory(prefix="fovelle-conversion-test-",
                                         dir=os.environ["FOVELLE_CONVERSION_EXFAT"]) as folder:
            sentinel = Path(folder) / "SOURCE-CONVERTED.PNG"
            sentinel.write_bytes(b"keep")
            options = dict(directory=folder, approved=True)
            skipped = self.conversion([source], "png", conflict="skip", **options)
            self.assertEqual(skipped["results"][0]["status"], "skipped", skipped)
            refused = self.conversion([source], "png", conflict="ask", **options)
            self.assertEqual(refused["results"][0]["error"], "name-conflict", refused)
            with ThreadPoolExecutor(max_workers=2) as threads:
                requests = [threads.submit(self.conversion, [source], "png", **options)
                            for _ in range(2)]
                outputs = [self.outputs(request.result()) for request in requests]
            expected = {"source-converted-2.png", "source-converted-3.png"}
            self.assertEqual({path.name for paths in outputs for path in paths}, expected)
            for paths in outputs:
                self.assertEqual(len(paths), 1)
                with Image.open(paths[0]) as decoded:
                    decoded.load()
                    self.assertEqual(decoded.size, (320, 240))
            self.assertEqual(sentinel.read_bytes(), b"keep")
            self.assertEqual({path.name for path in Path(folder).iterdir()},
                             expected | {sentinel.name})

    @unittest.skipUnless(os.environ.get("FOVELLE_CONVERSION_EXFAT"), "ExFAT mount unavailable")
    def test_cf11_exfat_copy_write_failure(self):
        hook = self.root / "fail_write.c"
        library = self.root / "fail_write.dylib"
        hook.write_text("""
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static ssize_t fail_output_write(int fd, const void *data, size_t length)
{
    static atomic_int writes;
    const char *output = getenv("FOVELLE_TEST_FAIL_OUTPUT_WRITE");
    char path[PATH_MAX];
    if (output && fcntl(fd, F_GETPATH, path) == 0 && strcmp(output, path) == 0) {
        if (atomic_fetch_add(&writes, 1) == 0)
            return write(fd, data, length > 4096 ? 4096 : length);
        errno = ENOSPC;
        return -1;
    }
    return write(fd, data, length);
}

__attribute__((used, section("__DATA,__interpose")))
static const struct {
    const void *replacement;
    const void *original;
} mapping = { (const void *)fail_output_write, (const void *)write };
""")
        subprocess.run(["/usr/bin/cc", "-dynamiclib", str(hook), "-o", str(library)],
                       check=True, capture_output=True, timeout=30)
        source = self.image("partial.png", (320, 240))
        with tempfile.TemporaryDirectory(prefix="fovelle-conversion-test-",
                                         dir=os.environ["FOVELLE_CONVERSION_EXFAT"]) as folder:
            directory = Path(folder).resolve()
            output = directory / "partial-converted.bmp"
            environment = dict(DYLD_INSERT_LIBRARIES=str(library),
                               FOVELLE_TEST_FAIL_OUTPUT_WRITE=str(output))
            result = self.conversion([source], "bmp", environment=environment,
                                     directory=folder, approved=True)
            self.assertEqual(result["results"][0]["error"], "destination-write", result)
            self.assertEqual(list(directory.iterdir()), [])
            retry = self.conversion([source], "bmp", directory=folder, approved=True)
            self.assertEqual(self.outputs(retry), [output], retry)
            with Image.open(output) as decoded:
                decoded.load()
                self.assertEqual(decoded.size, (320, 240))

    def test_cr07_custom_units(self):
        path = self.image()
        for unit, value, expected in (("in", 1, (96, 72)), ("cm", 2.54, (96, 72)),
                                      ("mm", 25.4, (96, 72)), ("px", 96, (96, 72)),
                                      ("percent", 150, (12, 9))):
            with self.subTest(unit=unit):
                result = self.conversion([path], "png", sizeMode="custom", unit=unit,
                                         width=value, limitEnlarge=False, approved=True)
                self.assertEqual(len(self.outputs(result)), 1, result)
                with Image.open(self.outputs(result)[0]) as decoded:
                    self.assertEqual(decoded.size, expected)
                    if unit in ("in", "cm", "mm"):
                        self.assertAlmostEqual(decoded.info["dpi"][0], 96, delta=0.1)
        for target in ("jpg", "tiff", "bmp"):
            with self.subTest(target=target):
                result = self.conversion([path], target, sizeMode="custom", unit="in", width=1,
                                         limitEnlarge=False, approved=True)
                with Image.open(self.outputs(result)[0]) as decoded:
                    self.assertEqual(decoded.size, (96, 72))
                    self.assertAlmostEqual(decoded.info["dpi"][0], 96, delta=0.1)

    def test_cr08_estimated_bytes(self):
        for size in ((3, 7), (48, 48)):
            path = self.image(f"size-{size[0]}.png", size)
            plan = self.conversion([path], "bmp", probe=True)
            estimated = plan["items"][0]["estimatedBytes"]
            width, height = size
            self.assertEqual(estimated, 54 + ((width * 3 + 3) // 4 * 4) * height)
            result = self.conversion([path], "bmp", approved=True)
            self.assertEqual(self.outputs(result)[0].stat().st_size, estimated)

    def test_bmp_estimate_staging_bound(self):
        source = self.image()
        pages = self.root / "pages.tiff"
        Image.new("RGB", (8, 6), "red").save(
            pages, save_all=True, append_images=[Image.new("RGB", (8, 6), "blue")])
        options = dict(sizeMode="custom", width=14001, height=14000, lock=False, probe=True)
        one = self.conversion([source], "bmp", **options)
        self.assertEqual(one["items"][0]["estimatedBytes"], 54 + 42004 * 14000)
        split = self.conversion([pages], "bmp", sequence="split", **options)
        large = self.conversion([source], "bmp", **dict(options, width=30000))
        for plan in (split, large):
            self.assertIn("error", plan["items"][0])
            self.assertNotIn("estimatedBytes", plan["items"][0])
        self.assertEqual(list(self.output.iterdir()), [])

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
        plan = self.conversion([source], "png", probe=True, sequence="split")
        result = self.conversion([source], "png", approved=True, sequence="split")
        self.assertEqual(plan["items"][0]["estimatedBytes"],
                         sum(path.stat().st_size for path in self.outputs(result)))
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

    def test_svg_static_contract(self):
        codecs = (ROOT / "src/imageconversioncodecs.mm").read_text()
        loader = (ROOT / "src/qvimageloader.cpp").read_text()
        command = (ROOT / "src/conversioncommand.cpp").read_text()
        source = codecs.split("void loadSvg()", 1)[1].split("void loadEps()", 1)[0]
        self.assertLess(source.index("staticSvg("), source.index("QvColor::prepareSvg("))
        self.assertIn("QvColor::prepareSvg(", loader)
        self.assertIn("canvas.setColorSpace(source.svgSpace)", codecs)
        self.assertIn("QGuiApplication", command)
        self.assertIn('qputenv("QT_QPA_PLATFORM", "offscreen")', command)
        self.assertIn("monitorSupervisor()", command)

    def test_svg_theme_and_text(self):
        source = self.root / "styled.svg"
        source.write_text("""<svg xmlns="http://www.w3.org/2000/svg" width="96" height="48"
                style="--background:#ffffff; --foreground:#000000; background:var(--background)">
            <style>@import url("https://example.invalid/font?a=1;b=2");
              svg { --node:color-mix(in srgb, #ff0000 50%, #0000ff); }
              .label { font-family:sans-serif; font-size:17px; fill:var(--foreground); }
            </style>
            <defs><linearGradient id="green"><stop stop-color="#00ff00"/></linearGradient></defs>
            <rect x="2" y="2" width="18" height="14" style="fill:var(--node)"/>
            <rect x="22" y="2" width="18" height="14" style="fill:url(#green)"/>
            <text class="label" x="2" y="37">Label<tspan> text</tspan></text>
        </svg>""")
        probe = self.conversion([source], "png", probe=True)
        self.assertEqual(probe["items"][0].get("dimensions"), [[96, 48]], probe)
        self.assertIn("rasterize", probe["items"][0]["impacts"])
        result = self.conversion([source], "png", approved=True)
        self.assertEqual(len(self.outputs(result)), 1, result)
        with Image.open(self.outputs(result)[0]) as decoded:
            rgb = decoded.convert("RGB")
            self.assertEqual(rgb.getpixel((95, 47)), (255, 255, 255))
            self.assertEqual(rgb.getpixel((6, 6)), (128, 0, 128))
            self.assertEqual(rgb.getpixel((25, 6)), (0, 255, 0))
            self.assertLess(rgb.crop((2, 20, 88, 43)).getextrema()[0][0], 64)

    def test_svgz_size_alpha_and_icc(self):
        markup = (b'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 16">'
                  b'<rect width="12" height="16" style="fill:color(display-p3 1 0 0)"/></svg>')
        images = []
        for name, data in (("vector.svg", markup), ("vector.svgz", gzip.compress(markup))):
            with self.subTest(source=name):
                source = self.root / name
                source.write_bytes(data)
                probe = self.conversion([source], "png", probe=True, sizeMode="original")
                self.assertEqual(probe["items"][0].get("dimensions"), [[24, 16]], probe)
                result = self.conversion([source], "png", approved=True, name=name + "-export",
                                         sizeMode="custom", width=48)
                self.assertEqual(len(self.outputs(result)), 1, result)
                with Image.open(self.outputs(result)[0]) as decoded:
                    rgba = decoded.convert("RGBA")
                    self.assertEqual(rgba.size, (48, 32))
                    self.assertEqual(rgba.getpixel((5, 5)), (255, 0, 0, 255))
                    self.assertEqual(rgba.getpixel((40, 5))[3], 0)
                    profile = decoded.info["icc_profile"]
                    cms = ImageCms.ImageCmsProfile(io.BytesIO(profile))
                    self.assertIn("P3", ImageCms.getProfileDescription(cms))
                    images.append((rgba.tobytes(), profile))
        self.assertEqual(len(images), 2)
        self.assertEqual(images[0], images[1])

    def test_svg_external_content_and_limits(self):
        opening = '<svg xmlns="http://www.w3.org/2000/svg" width="12" height="8">'
        rect = '<rect width="12" height="8" fill="#ff0000"/>'
        stylesheet = self.root / "canary.css"
        stylesheet.write_text("rect { fill: blue !important; }")
        source = self.root / "ignored-import.svg"
        source.write_text(opening + f'<style>@import "{stylesheet.as_uri()}";</style>'
                          + rect + "</svg>")
        converted = self.conversion([source], "png", approved=True)
        self.assertEqual(len(self.outputs(converted)), 1, converted)
        with Image.open(self.outputs(converted)[0]) as decoded:
            self.assertEqual(decoded.convert("RGB").getpixel((5, 5)), (255, 0, 0))
        self.outputs(converted)[0].unlink()

        forbidden = {
            "external-image": (opening + '<image href="file:///example.png"/></svg>').encode(),
            "external-use": (opening + '<use href="https://example.invalid/other.svg#x"/></svg>').encode(),
            "external-style-url": (opening + '<style>rect { fill: url(https://example.invalid/x); }'
                                   '</style>' + rect + '</svg>').encode(),
            "external-inline-url": (opening + '<rect style="fill:url(file:///example.svg#x)"/>'
                                    '</svg>').encode(),
            "css-animation": (opening + '<style>@keyframes fade { to { opacity: 0; } }</style>'
                              + rect + '</svg>').encode(),
            "event": (opening + '<g onclick="handle()"/>' + rect + '</svg>').encode(),
            "animation": (opening + '<animate attributeName="opacity" to="0" dur="1s"/>'
                          + rect + '</svg>').encode(),
            "foreign-object": (opening + '<foreignObject/>' + rect + '</svg>').encode(),
            "script": (opening + '<script/>' + rect + '</svg>').encode(),
            "processing-instruction": ('<?xml-stylesheet href="canary.css"?>' + opening
                                       + rect + '</svg>').encode(),
            "doctype": ('<!DOCTYPE svg [<!ENTITY test "unsafe">]>' + opening
                        + '<text>&test;</text></svg>').encode(),
            "malformed": (opening + rect).encode(),
            "deep": (opening + '<g>' * 64 + '</g>' * 64 + '</svg>').encode(),
            "oversized": gzip.compress(opening.encode() + b" " * (16 * 1024 * 1024)
                                       + rect.encode() + b"</svg>"),
            "trailing-gzip": gzip.compress((opening + rect + '</svg>').encode()) + b"extra",
        }
        for name, data in forbidden.items():
            with self.subTest(source=name):
                invalid = self.root / (name + (".svgz" if data.startswith(b"\x1f\x8b") else ".svg"))
                invalid.write_bytes(data)
                probe = self.conversion([invalid], "png", probe=True)
                self.assertEqual(probe["items"][0].get("error"), "vector-restricted", probe)
                result = self.conversion([invalid], "png", approved=True)
                self.assertFalse(self.outputs(result), result)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_svg_batch_publication(self):
        markup = (b'<svg xmlns="http://www.w3.org/2000/svg" width="24" height="16">'
                  b'<text x="2" y="12" style="fill:#123456">Text</text></svg>')
        svg, svgz = self.root / "diagram.svg", self.root / "compressed.svgz"
        svg.write_bytes(markup)
        svgz.write_bytes(gzip.compress(markup))
        sources = [svg, svgz, self.image()]
        original = [hashlib.sha256(path.read_bytes()).digest() for path in sources]
        options = dict(batch=True, approved=True, sizeMode="original")
        plan = self.conversion(sources, "png", probe=True, **options)
        self.assertEqual(plan["outputCount"], 3, plan)
        result = self.conversion(sources, "png", **options)
        outputs = self.outputs(result)
        self.assertEqual({path.name for path in outputs},
                         {"diagram-converted.png", "compressed-converted.png", "source-converted.png"},
                         result)
        for path, size in zip(outputs, ((24, 16), (24, 16), (8, 6)), strict=True):
            with Image.open(path) as decoded:
                self.assertEqual(decoded.size, size)
            path.unlink()
        self.assertEqual([hashlib.sha256(path.read_bytes()).digest() for path in sources], original)
        svg.write_bytes(markup.replace(b"Text", b"Changed"))
        result = self.conversion([svg], "png", expected=[plan["items"][0]["version"]], **options)
        self.assertFalse(self.outputs(result), result)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_avif_sequence_conversion(self):
        folder = ROOT / "tests/data/heif-display"
        for name, size in (("PQ.avifs", (96, 72)), ("PQ-rotated.avifs", (72, 96))):
            source = folder / name
            with self.subTest(source=name):
                probe = self.conversion([source], "png", probe=True)
                item = probe["items"][0]
                self.assertEqual(item.get("type"), "animation", item)
                self.assertEqual(item.get("sizes"), [list(size)] * 3, item)
                self.assertEqual(item["sequence"], "first")
                self.assertIn("hdr-to-sdr", item["impacts"])
                exported = self.conversion([source], "png", approved=True)
                self.assertEqual(len(self.outputs(exported)), 1, exported)
                with Image.open(self.outputs(exported)[0]) as decoded:
                    self.assertEqual(decoded.size, size)
                    self.assertEqual(getattr(decoded, "n_frames", 1), 1)
                    self.assertIsNotNone(decoded.convert("RGB").getbbox())
                for target in ("gif", "webp"):
                    result = self.conversion([source], target, approved=True, lossless=True)
                    self.assertEqual(len(self.outputs(result)), 1, result)
                    with Image.open(self.outputs(result)[0]) as decoded:
                        self.assertEqual(decoded.size, size)
                        self.assertEqual(decoded.n_frames, 3)
                        self.assertEqual(decoded.info["loop"], 2 if target == "gif" else 3)
                        for index, delay in enumerate((160, 440, 700)):
                            decoded.seek(index)
                            decoded.load()
                            self.assertEqual(decoded.info["duration"], delay)

        # The fixture stores three variable-length samples in one chunk.
        # Damage only the last sample. Even first-frame export must reject it.
        data = bytearray((folder / "PQ.avifs").read_bytes())
        sizes = struct.unpack_from(">3I", data, data.index(b"stsz") + 16)
        offset, = struct.unpack_from(">I", data, data.index(b"stco") + 12)
        start = offset + sum(sizes[:2])
        self.assertLessEqual(start + sizes[2], len(data))
        data[start:start + sizes[2]] = bytes(sizes[2])
        broken = self.root / "last-sample.avifs"
        broken.write_bytes(data)
        before = set(self.output.iterdir())
        result = self.conversion([broken], "png", approved=True)
        self.assertFalse(self.outputs(result), result)
        self.assertEqual(set(self.output.iterdir()), before)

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
            with self.subTest(profile_target=target):
                result = self.conversion([icc_source], target, approved=True)
                self.assertEqual(len(self.outputs(result)), 1, result)
                with Image.open(self.outputs(result)[0]) as decoded:
                    self.assertIn("icc_profile", decoded.info)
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
