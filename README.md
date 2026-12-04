# Fovelle

Fovelle is a lightweight image viewer designed specifically for macOS. It is based on qView and keeps its focus on fast, minimal, and unobtrusive image viewing.

## Attribution

Fovelle incorporates portions of commits from [jdpurcell/qView](https://github.com/jdpurcell/qView) by jdpurcell.

## System Requirements

macOS 15.0 or later.

## Install on macOS

1. Download the Universal `.dmg` from [GitHub Releases](https://github.com/inostarlin-passion/Fovelle/releases/latest).
2. Double-click the disk image and drag **Fovelle** onto **Applications**.
3. Open Fovelle from Applications and eject the disk image.

To upgrade manually, quit Fovelle, drag the new copy to Applications, and choose **Replace** when Finder prompts. You can also use **Fovelle → Check for Updates**.

## Key Features

- Single-image and batch format conversion to BMP, GIF, JPEG, PNG, TIFF, and WebP, with resizing and quality controls. Still-image exports use the first frame, and GIF and WebP can retain animation when the output supports the source timing.
- Side-by-side comparison with linked or independent zoom and pan.
- RAW and HDR viewing with smooth brightness transitions on supported displays.
- Vector rendering for EPS and SVG, with zoom up to 6400%.
- Smooth zoom and pan, with optional actual-size display and zoom retention between images.
- Adjacent-image preloading and an auto-hiding thumbnail strip for folder navigation.

## Additional Features

- Customizable keyboard and mouse shortcuts.
- Light, dark, and system appearance modes, plus on-demand navigation buttons and scrollbars.
- Animation playback controls, frame stepping, and saving the current frame.
- Slideshow playback and opening images directly from URLs.

## Screenshots

### Dark Appearance

![](docs/dark_appearance.jpg)

### Light Appearance

![](docs/light_appearance.jpg)

### Side-by-side Comparison

![](docs/comparison.jpg)

### Thumbnail Strip

![](docs/thumbnail_strip.jpg)

### Format Conversion

![](docs/format_conversion.jpg)

### File Info

![](docs/file_info.jpg)

### Settings

![](docs/settings.jpg)

## Supported Formats

Available decoders depend on the macOS version, and RAW camera variants follow [Apple’s RAW support](https://support.apple.com/en-ie/120534).

- Adobe Photoshop
- APNG
- Apple Icon
- ASTC Textures
- AVIF
- Canon CR2 RAW
- Canon CR3 RAW
- Canon CRW RAW
- Canon TIF RAW
- Compressed SVG
- DDS Textures
- DNG
- DxO RAW
- EPS
- Epson RAW
- Fuji RAW
- GIF
- Hasselblad 3FR RAW
- Hasselblad FFF RAW
- HEIF
- HEIF Image Sequence
- JPEG
- JPEG 2000
- JPEG XL
- Kodak RAW
- KTX Textures
- Leaf RAW
- Leica RAW
- Leica RWL RAW
- Minolta RAW
- Multiple Picture Object
- Nikon NEF RAW
- Nikon NEFX RAW
- Nikon NRW RAW
- Olympus ORF RAW
- OpenEXR
- Panasonic RAW
- Panasonic RW2 RAW
- Pentax RAW
- Phase One RAW
- PNG
- Portable Bitmap
- Portable FloatMap
- Portable Graymap
- Portable Pixmap
- PVRTC Textures
- QuickDraw Picture
- Radiance HDR
- Samsung RAW
- Silicon Graphics
- Sony ARW RAW
- Sony AXR RAW
- Sony SR2 RAW
- Sony SRF RAW
- SVG
- TGA
- TIFF
- WebP
- Windows Bitmap
- Windows Cursor
- Windows Icon
- X11 Bitmap
- X11 Pixmap

## Supported Languages

- English
- Simplified Chinese
- Traditional Chinese
- Spanish
- Japanese
