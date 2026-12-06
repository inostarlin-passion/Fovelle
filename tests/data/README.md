# Regression fixtures

`remediation.gif` is an original four-frame 16×16 solid-color animation (red, green, blue, yellow), generated with Pillow and dedicated to the public domain under CC0-1.0. It exercises the Qt GIF reader separately from ImageIO APNG decoding.

`portable-hdr/` contains original encoded HDR/RAW signals, generator references, licensing and pinned hashes. See its README for the distinction between synthetic format coverage and vendor-camera coverage.

Existing `focus_transparency.png` remains unchanged.

`thumbnail-large-alpha.webp` is a synthetic 4200 × 2400 lossless WebP with an
opaque red upper half and a transparent lower half. It was generated with
`magick -size 4200x1200 xc:red -size 4200x1200 xc:none -append input.png`
and `cwebp -lossless input.png -o thumbnail-large-alpha.webp`.

`thumbnail-large-lossy-alpha.webp` uses the same source pixels with VP8X alpha.
Generate it with `cwebp -q 90 input.png -o thumbnail-large-lossy-alpha.webp`.

`thumbnail-42mp.webp` is a synthetic 7000 × 6000 lossless WebP. Its left half
is RGB (235, 35, 15) and its right half is RGB (15, 60, 215). It was encoded
with `cwebp -lossless` from a binary PPM.

`thumbnail-embedded-raw-prefix.bin` is an original DNG 1.4 test header and
128 × 64 RGB preview. Its raw SubIFD describes a 10000 × 6800, 16-bit
RGGB mosaic. The test appends the declared mosaic as a sparse zero-filled
tail. Orientation 6 rotates the preview's red-over-blue stripes into
blue-on-the-left and red-on-the-right.

## HDR HEIF and AVIF display

`heif-display/` contains synthetic 96 × 72 BT.2020 assets with 10-bit
channels. The three frames have blue, green, and red backgrounds and a
shared grayscale ramp. The PQ and HLG HEIF sequences play two passes at
400 ms and 200 ms per frame, respectively. The PQ AVIF sequence plays
three passes at 160, 440 and 700 ms. The two collections contain three
untimed PQ images each. The rotated AVIF uses the same sequence and
stores a 90-degree counterclockwise transform in the track header.

The source PNGs were generated from 16-bit RGB arrays with blue, green,
and red values of 26000, 36000 and 49000, respectively. In each image
rows 9 through 35 and columns 8 through 51 contain a 21000–50000 neutral
ramp. The assets were encoded with libheif 1.23.7 and x265 or libaom.
The AVIF sequence was encoded with avifenc 1.4.2 and libaom. The PQ
files use CICP 9/16/9 and the HLG file uses CICP 9/18/9.
