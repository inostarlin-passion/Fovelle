# Fovelle

Fovelle is a lightweight image viewer designed specifically for macOS. It is based on qView and keeps its focus on fast, minimal, and unobtrusive image viewing.

## Attribution

Fovelle incorporates portions of commits from [jdpurcell/qView](https://github.com/jdpurcell/qView) by jdpurcell.

## System Requirements

macOS 15.0 or later.

## Key Features

- Single-image and batch format conversion to BMP, GIF, JPEG, PNG, TIFF, and WebP, with resizing and quality controls. Still exports of animations use the first frame. GIF and WebP retain animation when the source timeline can be represented.
- Side-by-side comparison with linked or independent zoom and pan. Animated reference images pause during comparison, and animated candidates are shown as still frames.
- RAW and HDR viewing with smooth brightness transitions on supported displays.
- Vector rendering for EPS and SVG, with zoom up to 6400%.
- Smooth zoom and pan, with optional actual-size display and zoom retention between images.
- Adjacent-image preloading and an auto-hiding thumbnail strip for folder navigation.

## Additional Features

- Customizable keyboard and mouse shortcuts, including configurable Escape behavior.
- Light, dark, and system appearance modes, plus on-demand navigation buttons and scrollbars.
- Animation playback controls, frame stepping, and saving the current frame.
- Slideshow playback and opening images directly from URLs.
- Release builds include the AGPL Ghostscript runtime for EPS rendering.

## Light Appearance

![](docs/snapshot1.jpg)

## Dark Appearance

![](docs/snapshot2.jpg)

## Supported Formats

Available decoders depend on the macOS version, and RAW camera variants follow [Apple’s RAW support](https://support.apple.com/en-ie/120534). Conversion can rasterize vector files, export still frames or pages, and render HDR sources for SDR output.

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
