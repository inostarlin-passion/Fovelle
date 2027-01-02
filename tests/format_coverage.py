#!/usr/bin/env python3
"""Exercise README format coverage with the production conversion and comparison entry points."""
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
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
PLATFORM_FORMATS = ("Apple Texture", "AVC Still Image", "AVIF Image Sequence", "DICOM", "KTX 2 Textures")
SVG_EXAMPLES = {"Mermaid SVG": (1724, 1358), "Styled Badge SVG": (119, 40)}


def check_static():
    readme = (ROOT / "README.md").read_text()
    section = readme.split("## Supported Formats\n", 1)[1].split("\n## ", 1)[0]
    formats = [line[2:] for line in section.splitlines() if line.startswith("- ")]
    assert formats == sorted(FORMATS, key=str.casefold), formats
    features = readme.split("### Image Conversion\n", 1)[1].split("\n### ", 1)[0]
    assert "single-image and batch conversion" in features.lower(), features
    for target in OUTPUTS.values():
        assert target in features or target.title() in features or (target == "WEBP" and "WebP" in features)
    src = ROOT / "src"
    planning = (src / "conversionplanning.cpp").read_text()
    target_list = planning.split("QStringList formats()", 1)[1].split("}", 1)[0]
    assert set(re.findall(r'"([a-z]+)"', target_list)) == set(OUTPUTS)
    assert set(PLATFORM_FORMATS).isdisjoint(FORMATS) and len(set(PLATFORM_FORMATS)) == len(PLATFORM_FORMATS)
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


def write_dicom(path):
    """A synthetic explicit-VR monochrome image with an 8-bit grayscale ramp."""
    def element(group, number, vr, value):
        header = struct.pack("<HH2s", group, number, vr)
        length = struct.pack("<HI", 0, len(value)) if vr in (b"OB", b"OW") else struct.pack("<H", len(value))
        return header + length + value

    def us(number):
        return struct.pack("<H", number)

    image_type = b"1.2.840.10008.5.1.4.1.1.7\0"
    instance = b"1.2.826.0.1.3680043.10.1.1\0"
    meta = b"".join((
        element(2, 1, b"OB", b"\0\1"),
        element(2, 2, b"UI", image_type),
        element(2, 3, b"UI", instance),
        element(2, 16, b"UI", b"1.2.840.10008.1.2.1\0"),
        element(2, 18, b"UI", b"1.2.826.0.1.3680043.10.1\0"),
    ))
    body = b"".join((
        element(8, 22, b"UI", image_type),
        element(8, 24, b"UI", instance),
        element(0x28, 2, b"US", us(1)),
        element(0x28, 4, b"CS", b"MONOCHROME2 "),
        element(0x28, 16, b"US", us(32)),
        element(0x28, 17, b"US", us(32)),
        element(0x28, 0x100, b"US", us(8)),
        element(0x28, 0x101, b"US", us(8)),
        element(0x28, 0x102, b"US", us(7)),
        element(0x28, 0x103, b"US", us(0)),
        element(0x7FE0, 0x10, b"OB", bytes(range(0, 256, 8)) * 32),
    ))
    path.write_bytes(bytes(128) + b"DICM" + element(2, 0, b"UL", struct.pack("<I", len(meta))) + meta + body)


def write_avci(path, source=None):
    """Wrap a single FFmpeg AVC sample as a HEIF primary image item."""
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        return False
    width = height = 64
    input_options = (["-i", str(source), "-vf", "scale=64:64"] if source
                     else ["-f", "lavfi", "-i", "color=c=orange:s=64x64"])
    encoded = subprocess.run(
        [ffmpeg, "-v", "error", *input_options,
         "-frames:v", "1", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-f", "mp4",
         "-movflags", "frag_keyframe+empty_moov", "pipe:1"],
        capture_output=True, timeout=30)
    if encoded.returncode:
        return False

    def box(kind, payload):
        return struct.pack(">I4s", len(payload) + 8, kind) + payload

    def extract(kind):
        start = encoded.stdout.index(kind) - 4
        return encoded.stdout[start + 8:start + struct.unpack_from(">I", encoded.stdout, start)[0]]

    try:
        config = extract(b"avcC")
        sample = extract(b"mdat")
    except (ValueError, struct.error):
        return False
    zero = bytes(4)
    ftyp = box(b"ftyp", b"avci" + zero + b"avcimif1")
    hdlr = box(b"hdlr", zero * 2 + b"pict" + zero * 3 + b"\0")
    pitm = box(b"pitm", zero + struct.pack(">H", 1))
    infe = box(b"infe", b"\x02\0\0\0" + struct.pack(">HH", 1, 0) + b"avc1Still\0")
    iinf = box(b"iinf", zero + struct.pack(">H", 1) + infe)
    ispe = box(b"ispe", zero + struct.pack(">II", width, height))
    ipco = box(b"ipco", ispe + box(b"avcC", config) + box(b"pixi", zero + b"\x03\x08\x08\x08"))
    ipma = box(b"ipma", zero + struct.pack(">IHB", 1, 1, 3) + b"\x81\x82\x03")
    iprp = box(b"iprp", ipco + ipma)

    def meta(offset):
        iloc = box(b"iloc", zero + struct.pack(">BBHHHHII", 0x44, 0, 1, 1, 0, 1, offset, len(sample)))
        return box(b"meta", zero + hdlr + pitm + iloc + iinf + iprp)

    path.write_bytes(ftyp + meta(len(ftyp) + len(meta(0)) + 8) + box(b"mdat", sample))
    return True


def fixtures(folder, image, size=(40, 24)):
    samples = {}

    def fixture(label, filename):
        path = folder / filename
        samples[label] = path
        return path

    solid = image.new("RGB", size, (190, 80, 30))
    second = image.new("RGB", solid.size, (30, 190, 80))
    if size != (40, 24):
        solid.putdata([((x * 13 + y) % 256, (x + y // 3 * 31) % 256, (x ^ y) % 256)
                       for y in range(size[1]) for x in range(size[0])])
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
    # The comparison pane must be able to pan at the 64x zoom limit.
    rows = ['"' + "".join("ab"[(x + y) % 2] for x in range(width)) + '"'
            for y in range(height)]
    fixture("X11 Pixmap", "sample.xpm").write_text(
        '/* XPM */\nstatic char *sample[] = {\n'
        f'"{width} {height} 2 1",\n"a c #cc4020",\n"b c #20cc40",\n'
        + ",\n".join(rows) + '\n};\n')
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
    for label, extension in (("Apple Texture", "atx"), ("KTX 2 Textures", "ktx2")):
        path = fixture(label, f"sample.{extension}")
        encoded = subprocess.run(["/usr/bin/sips", "-s", "format", extension, str(samples["PNG"]),
                                  "--out", str(path)], capture_output=True)
        if encoded.returncode or not path.is_file():
            samples.pop(label)
    write_dicom(fixture("DICOM", "sample.dcm"))
    if not write_avci(fixture("AVC Still Image", "sample.avci")):
        samples.pop("AVC Still Image")
    samples["AVIF Image Sequence"] = ROOT / "tests/data/heif-display/PQ.avifs"
    external = os.environ.get("FOVELLE_FORMAT_SAMPLE_MANIFEST")
    if external:
        manifest = Path(external).resolve()
        for label, value in json.loads(manifest.read_text()).items():
            assert label in (*FORMATS, *PLATFORM_FORMATS, *SVG_EXAMPLES, "HDR JPEG"), label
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
        missing = sorted(set(FORMATS + PLATFORM_FORMATS) - samples.keys(), key=str.casefold)
        errors = []
        output = root / "output"
        output.mkdir()

        def checked_output(source, target, plan, result, expected_pixel=None, source_label=None):
            outputs = [Path(row["path"]) for row in result.get("results", [])
                       if row.get("status") in ("published", "sync")]
            assert len(outputs) == 1, result
            with Image.open(outputs[0]) as decoded:
                assert decoded.format == OUTPUTS[target], decoded.format
                assert list(decoded.size) == plan["items"][0]["dimensions"][0], plan
                decoded.load()
                rgb = decoded.convert("RGB")
                assert rgb.getbbox(), (source, target, rgb.getextrema())
                if expected_pixel is not None:
                    assert getattr(decoded, "n_frames", 1) == 1, result
                    actual = rgb.getpixel((10, 10))
                    assert max(abs(a - b) for a, b in zip(actual, expected_pixel)) <= 4, (actual, expected_pixel)
                if source_label == "Mermaid SVG" and target == "png":
                    assert rgb.getpixel((2, 2)) == (255, 255, 255)
                    assert (248, 250, 252) in rgb.getdata(), "missing Mermaid node theme"
                    assert (30, 41, 59) in rgb.getdata(), "missing Mermaid foreground theme"
                if source_label == "Styled Badge SVG" and target == "png":
                    assert sum(pixel == (255, 255, 255) for pixel in rgb.getdata()) > 20
                    assert rgb.getpixel((60, 35)) == (0, 0, 0)
            outputs[0].unlink()

        for source_label, source in sorted(samples.items()):
            with source.open("rb") as stream:
                before = hashlib.file_digest(stream, "sha256").digest()
            for target in OUTPUTS:
                try:
                    opts = {}
                    if source.stat().st_size > 2 * 1024 * 1024:
                        opts.update(sizeMode="percent", percent=20)
                    probe = conversion(source, output, target, probe=True, **opts)
                    assert not probe["items"][0].get("error"), probe["items"][0]
                    if source_label in ("HDR JPEG", "Portable FloatMap", "AVIF Image Sequence"):
                        assert "hdr-to-sdr" in probe["items"][0]["impacts"], probe
                    if source_label == "Kodak RAW":
                        assert "raw-develop" in probe["items"][0]["impacts"], probe
                    if source_label in SVG_EXAMPLES:
                        assert probe["items"][0]["dimensions"] == [list(SVG_EXAMPLES[source_label])], probe
                    checked_output(source, target, probe, conversion(source, output, target, **opts),
                                   source_label=source_label)
                    print(f"PASS export {source_label} → {target}", flush=True)
                except (AssertionError, OSError, KeyError, IndexError, subprocess.TimeoutExpired) as exc:
                    errors.append(f"{source_label} → {target}: {exc}")
                    print(f"FAIL export {errors[-1]}", flush=True)
            with source.open("rb") as stream:
                assert hashlib.file_digest(stream, "sha256").digest() == before, source

        first_rgb, second_rgb = (190, 80, 30), (30, 190, 80)
        first = Image.new("RGB", (40, 24), first_rgb)
        second = Image.new("RGB", first.size, second_rgb)
        poster = Image.new("RGB", first.size, (20, 30, 210))
        animation_gif = root / "timeline.gif"
        animation_apng = root / "timeline.apng"
        for path, encoding in ((animation_gif, "GIF"), (animation_apng, "PNG")):
            first.save(path, encoding, save_all=True, append_images=[second],
                       duration=[80, 160], loop=0)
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
        for source in (animation_gif, animation_apng, poster_apng, animation_webp):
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
