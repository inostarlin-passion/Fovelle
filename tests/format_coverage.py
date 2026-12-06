#!/usr/bin/env python3
"""Exercise README format coverage with the production conversion and comparison entry points."""
import gzip
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
FORMATS = tuple("""APNG
ASTC Textures
AVIF
Adobe Photoshop
Apple Icon
Canon CR2 RAW
Canon CR3 RAW
Canon CRW RAW
Canon TIF RAW
Compressed SVG
DDS Textures
DNG
DxO RAW
EPS
Epson RAW
Fuji RAW
GIF
HEIF
HEIF Image Sequence
Hasselblad 3FR RAW
Hasselblad FFF RAW
JPEG
JPEG 2000
JPEG XL
KTX Textures
Kodak RAW
Leaf RAW
Leica RAW
Leica RWL RAW
Minolta RAW
Multiple Picture Object
Nikon NEF RAW
Nikon NEFX RAW
Nikon NRW RAW
Olympus ORF RAW
OpenEXR
PNG
PVRTC Textures
Panasonic RAW
Panasonic RW2 RAW
Pentax RAW
Phase One RAW
Portable Bitmap
Portable FloatMap
Portable Graymap
Portable Pixmap
QuickDraw Picture
Radiance HDR
SVG
Samsung RAW
Silicon Graphics
Sony ARW RAW
Sony AXR RAW
Sony SR2 RAW
Sony SRF RAW
TGA
TIFF
WebP
Windows Bitmap
Windows Cursor
Windows Icon
X11 Bitmap
X11 Pixmap
""".splitlines())
OUTPUTS = {"bmp": "BMP", "gif": "GIF", "jpg": "JPEG", "png": "PNG", "tiff": "TIFF", "webp": "WEBP"}


def check_static():
    readme = (ROOT / "README.md").read_text()
    section = readme.split("## Supported Formats\n", 1)[1].split("\n## ", 1)[0]
    formats = [line[2:] for line in section.splitlines() if line.startswith("- ")]
    assert formats == sorted(FORMATS, key=str.casefold), formats
    features = readme.split("## Key Features\n", 1)[1].split("\n## ", 1)[0]
    assert "format conversion" in features.lower() and "batch" in features.lower(), features
    for target in OUTPUTS.values():
        assert target in features or target.title() in features or (target == "WEBP" and "WebP" in features)
    assert "the first frame" in features.lower() and "retain animation" in features.lower(), features
    src = ROOT / "src"
    codecs = (src / "imageconversioncodecs.mm").read_text()
    assert 'const QStringList raster' not in codecs and 'return failure("hdr-unavailable")' not in codecs
    for contract in ("CGImageSourceCreateWithData", "QImageReader", "readPortableFloatmap",
                     "renderPDFVectorTile", "checkVersion(version)"):
        assert contract in codecs, contract
    assert 'supportsAnimation()' not in (src / "qvimageloader.cpp").read_text().split(
        "QVImageLoader::readComparisonImage", 1)[1].split("QVImageLoader::readFile", 1)[0]
    image_core = (src / "qvimagecore.cpp").read_text()
    assert "!comparisonImage && readData.playback.animated" in image_core
    assert "loadedMovie.setPreparedFileName" in image_core
    assert "resultList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff)" in (
        src / "conversiondialog.cpp").read_text()
    assert "-dSAFER" in (src / "cocoaimagedecoder.mm").read_text()
    assert "<string>pfm</string>" in (ROOT / "dist/mac/Info.plist.in").read_text()
    print("FCOV01–FCOV02 passed")


def fixtures(folder, image):
    samples = {}

    def fixture(label, filename):
        path = folder / filename
        samples[label] = path
        return path

    solid = image.new("RGB", (40, 24), (190, 80, 30))
    second = image.new("RGB", solid.size, (30, 190, 80))
    for label, ext, encoding in (("AVIF", "avif", "AVIF"), ("JPEG", "jpg", "JPEG"),
                                 ("JPEG 2000", "jp2", "JPEG2000"), ("PNG", "png", "PNG"),
                                 ("Silicon Graphics", "sgi", "SGI"), ("TGA", "tga", "TGA"),
                                 ("WebP", "webp", "WEBP"), ("Windows Bitmap", "bmp", "BMP"),
                                 ("Windows Icon", "ico", "ICO"), ("DDS Textures", "dds", "DDS"),
                                 ("Apple Icon", "icns", "ICNS")):
        try:
            solid.save(fixture(label, f"sample.{ext}"), encoding)
        except (KeyError, OSError):
            samples.pop(label)
    for label, ext in (("APNG", "apng"), ("GIF", "gif"), ("TIFF", "tiff")):
        solid.save(fixture(label, f"sequence.{ext}"), "PNG" if ext == "apng" else ext.upper(),
                   save_all=True, append_images=[second], duration=[80, 160], loop=0)
    solid.save(fixture("Multiple Picture Object", "sample.mpo"), "MPO",
               save_all=True, append_images=[second])
    # Khronos KTX 1.0. One uncompressed GL_RGBA8 mip level.
    width, height = solid.size
    rgba = solid.convert("RGBA").tobytes()
    fixture("KTX Textures", "sample.ktx").write_bytes(
        b"\xabKTX 11\xbb\r\n\x1a\n"
        + struct.pack("<13I", 0x04030201, 0x1401, 1, 0x1908, 0x8058, 0x1908,
                      width, height, 0, 0, 1, 1, 0)
        + struct.pack("<I", len(rgba)) + rgba)
    solid.convert("1").save(fixture("Portable Bitmap", "sample.pbm"), "PPM")
    solid.convert("L").save(fixture("Portable Graymap", "sample.pgm"), "PPM")
    solid.save(fixture("Portable Pixmap", "sample.ppm"), "PPM")
    solid.convert("1").save(fixture("X11 Bitmap", "sample.xbm"), "XBM")
    fixture("X11 Pixmap", "sample.xpm").write_text(
        '/* XPM */\nstatic char *sample[] = {\n"4 2 2 1",\n"a c #cc4020",\n"b c #20cc40",\n'
        '"aaba",\n"abaa"\n};\n')
    fixture("Portable FloatMap", "sample.pfm").write_bytes(
        b"PF\n# linear test pattern\n4 2\n-2.0\n" + struct.pack("<24f", *([0.2, 0.4, 0.8] * 8)))
    svg = b'<svg xmlns="http://www.w3.org/2000/svg" width="40" height="24"><rect width="40" height="24" fill="#be501e"/></svg>'
    fixture("SVG", "sample.svg").write_bytes(svg)
    fixture("Compressed SVG", "sample.svgz").write_bytes(gzip.compress(svg))
    fixture("EPS", "sample.eps").write_text(
        "%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 40 24\n"
        "0.75 0.31 0.12 setrgbcolor 0 0 40 24 rectfill showpage\n%%EOF\n")
    samples["DNG"] = ROOT / "tests/data/portable-hdr/bayer.dng"
    samples["HDR JPEG"] = ROOT / "tests/data/portable-hdr/gain-map.jpg"
    fixture("HEIF", "sample.heic")
    heif = subprocess.run(["/usr/bin/sips", "-s", "format", "heic", str(samples["PNG"]),
                           "--out", str(samples["HEIF"])], capture_output=True)
    if heif.returncode or not samples["HEIF"].is_file():
        samples.pop("HEIF")
    external = os.environ.get("FOVELLE_FORMAT_SAMPLE_MANIFEST")
    if external:
        manifest = Path(external).resolve()
        for label, value in json.loads(manifest.read_text()).items():
            assert label in FORMATS or label == "HDR JPEG", label
            path = (manifest.parent / value).resolve()
            assert path.is_file(), (label, path)
            samples[label] = path
    return samples


def run_matrix(app, test_app):
    from PIL import Image

    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", FOVELLE_DISABLE_AUTO_UPDATE_CHECK="1")
    if qt_core := env.get("FOVELLE_TEST_QT_CORE"):
        library = Path(qt_core)
        framework = next((parent for parent in library.parents if parent.suffix == ".framework"), None)
        if framework:
            env["DYLD_FRAMEWORK_PATH"] = str(framework.parent)
        else:
            env["DYLD_LIBRARY_PATH"] = str(library.parent)

    def conversion(source, output, target, **options):
        request = dict(sources=[str(source)], directory=str(output), target=target,
                       standardDefaults=True, approved=True, sizeMode="original")
        request.update(options)
        process = subprocess.run([str(app), "--conversion-run"], input=json.dumps(request),
                                 env=env, capture_output=True, text=True, timeout=180)
        assert process.returncode == 0, process.stderr
        return json.loads(process.stdout)

    with tempfile.TemporaryDirectory(prefix="fovelle-format-coverage-") as directory:
        root = Path(directory)
        samples = fixtures(root, Image)
        missing = sorted(set(FORMATS) - samples.keys(), key=str.casefold)
        errors = []
        output = root / "output"
        output.mkdir()

        def checked_output(source, target, plan, result, expected_pixel=None):
            outputs = [Path(row["path"]) for row in result.get("results", [])
                       if row.get("status") in ("published", "sync")]
            assert len(outputs) == 1, result
            with Image.open(outputs[0]) as decoded:
                assert decoded.format == OUTPUTS[target], decoded.format
                assert list(decoded.size) == plan["items"][0]["dimensions"][0], plan
                decoded.load()
                rgb = decoded.convert("RGB")
                assert rgb.getbbox(), (source, target)
                if expected_pixel is not None:
                    assert getattr(decoded, "n_frames", 1) == 1, result
                    actual = rgb.getpixel((10, 10))
                    assert max(abs(a - b) for a, b in zip(actual, expected_pixel)) <= 4, (actual, expected_pixel)
            outputs[0].unlink()

        for label, source in sorted(samples.items()):
            with source.open("rb") as stream:
                before = hashlib.file_digest(stream, "sha256").digest()
            for target in OUTPUTS:
                try:
                    opts = {}
                    if source.stat().st_size > 2 * 1024 * 1024:
                        opts.update(sizeMode="percent", percent=20)
                    probe = conversion(source, output, target, probe=True, **opts)
                    assert not probe["items"][0].get("error"), probe["items"][0]
                    if label in ("HDR JPEG", "Portable FloatMap"):
                        assert "hdr-to-sdr" in probe["items"][0]["impacts"], probe
                    checked_output(source, target, probe, conversion(source, output, target, **opts))
                    print(f"PASS export {label} → {target}", flush=True)
                except (AssertionError, OSError, KeyError, IndexError, subprocess.TimeoutExpired) as exc:
                    errors.append(f"{label} → {target}: {exc}")
                    print(f"FAIL export {errors[-1]}", flush=True)
            with source.open("rb") as stream:
                assert hashlib.file_digest(stream, "sha256").digest() == before, source

        first_rgb, second_rgb = (190, 80, 30), (30, 190, 80)
        first = Image.new("RGB", (40, 24), first_rgb)
        second = Image.new("RGB", first.size, second_rgb)
        poster = Image.new("RGB", first.size, (20, 30, 210))
        poster_apng = root / "poster.apng"
        poster.save(poster_apng, "PNG", save_all=True, default_image=True,
                    append_images=[first, second], duration=[80, 160], loop=0)
        # A partial frame blended over the initially transparent animation canvas.
        def png_chunk(name, value):
            return struct.pack(">I", len(value)) + name + value + struct.pack(">I", zlib.crc32(name + value))

        partial = root / "partial-poster.apng"
        partial.write_bytes(b"\x89PNG\r\n\x1a\n" + b"".join((
            png_chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 6, 0, 0, 0)),
            png_chunk(b"acTL", struct.pack(">II", 1, 0)),
            png_chunk(b"IDAT", zlib.compress((b"\0" + bytes((20, 30, 210, 255)) * 4) * 4)),
            png_chunk(b"fcTL", struct.pack(">IIIIIHHBB", 0, 2, 2, 1, 1, 80, 1000, 0, 1)),
            png_chunk(b"fdAT", struct.pack(">I", 1)
                      + zlib.compress((b"\0" + bytes((190, 80, 30, 255)) * 2) * 2)),
            png_chunk(b"IEND", b""),
        )))
        result = conversion(partial, output, "png")
        path = Path(result["results"][0]["path"])
        with Image.open(path) as decoded:
            rgba = decoded.convert("RGBA")
            assert rgba.size == (4, 4) and rgba.getpixel((0, 0))[3] == 0, result
            assert rgba.getpixel((1, 1)) == (*first_rgb, 255), result
        path.unlink()
        print("PASS first frame of the partial APNG over a transparent canvas", flush=True)
        animation_webp = root / "animation.webp"
        first.save(animation_webp, save_all=True, append_images=[second], duration=[80, 160],
                   loop=0, lossless=True)
        for source in (samples["GIF"], samples["APNG"], poster_apng, animation_webp):
            for target in OUTPUTS:
                representations = ({}, dict(sequence="selected", index=1, batch=True),
                                   dict(sequence="split", batch=True))
                if target in ("gif", "webp"):
                    representations = (dict(sequence="selected", index=1),)
                for opts in representations:
                    try:
                        opts = dict(opts, currentFrame=1, lossless=True)
                        probe = conversion(source, output, target, probe=True, **opts)
                        item = probe["items"][0]
                        assert item.get("sequence") == "first" and item.get("first") == 0, item
                        assert "animation-timeline" in item["impacts"], item
                        checked_output(source, target, probe, conversion(source, output, target, **opts),
                                       first_rgb)
                        print(f"PASS first frame {source.name} → {target} ({opts.get('sequence', 'default')})",
                              flush=True)
                    except (AssertionError, KeyError, IndexError) as exc:
                        errors.append(f"First frame {source.name} → {target} {opts}: {exc}")
            for target in ("gif", "webp"):
                try:
                    result = conversion(source, output, target, lossless=True)
                    path = Path(result["results"][0]["path"])
                    with Image.open(path) as decoded:
                        assert decoded.n_frames == 2, result
                        for index, (duration, rgb) in enumerate(zip((80, 160), (first_rgb, second_rgb))):
                            decoded.seek(index)
                            decoded.load()
                            assert decoded.info.get("duration") == duration, decoded.info
                            assert decoded.convert("RGB").getpixel((10, 10)) == rgb, result
                    path.unlink()
                    print(f"PASS preserved timeline {source.name} → {target}", flush=True)
                except (AssertionError, KeyError, IndexError) as exc:
                    errors.append(f"Timeline {source.name} → {target}: {exc}")
        grayscale = root / "rows.pfm"
        grayscale.write_bytes(b"Pf\n2 2\n2.0\n" + struct.pack(">4f", .1, .1, .4, .4))
        result = conversion(grayscale, output, "png")
        with Image.open(result["results"][0]["path"]) as decoded:
            assert decoded.size == (2, 2)
            upper = decoded.convert("RGB").getpixel((0, 0))[0]
            lower = decoded.convert("RGB").getpixel((0, 1))[0]
            assert upper > lower, (upper, lower)
        invalid = root / "truncated.pfm"
        invalid.write_bytes(b"PF\n20 10\n-1\n")
        result = conversion(invalid, output, "png")
        assert not any(row["status"] in ("sync", "published") for row in result.get("results", [])), result
        manifest = root / "fixtures.json"
        manifest.write_text(json.dumps({label: str(path) for label, path in samples.items()}))
        env.update(QT_QPA_PLATFORM="cocoa", FOVELLE_TEST_SUITE="WindowBehaviorTests",
                   FOVELLE_FORMAT_FIXTURES=str(manifest))
        compare = subprocess.run([str(test_app), "testCompareFormatCoverage",
                                  "testCompareAnimatedReference", "testCompareAnimatedCandidate"], env=env)
        print("Missing representative fixtures: " + ", ".join(missing), flush=True)
        for error in errors:
            print(error, file=sys.stderr)
        require_all = os.environ.get("FOVELLE_REQUIRE_ALL_FORMAT_FIXTURES") == "1"
        return int(bool(compare.returncode or errors or (require_all and missing)))


if __name__ == "__main__":
    if sys.argv[1:] == ["--static"]:
        check_static()
    else:
        sys.exit(run_matrix(*map(Path, sys.argv[1:])))
