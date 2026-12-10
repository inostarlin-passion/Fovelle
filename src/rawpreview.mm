#include "rawpreview.h"

#import <CoreImage/CoreImage.h>

#include <QScopeGuard>
#include <libraw/libraw.h>
#include <memory>
#include <strings.h>

CGImageRef copyEmbeddedRawThumbnail(CGImageSourceRef source, const int longestEdge)
{
    if (!source || longestEdge <= 0)
        return nullptr;
    NSDictionary *properties =
            [(NSDictionary *)CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr) autorelease];
    const int orientation = [properties[(id)kCGImagePropertyOrientation] intValue];
    const CGImageRef thumbnail = CGImageSourceCreateThumbnailAtIndex(
            source, 0, (CFDictionaryRef) @{
                (id)kCGImageSourceCreateThumbnailFromImageIfAbsent : @NO,
                (id)kCGImageSourceCreateThumbnailWithTransform : @NO,
                (id)kCGImageSourceThumbnailMaxPixelSize : @(longestEdge),
                (id)kCGImageSourceDecodeRequest : (id)kCGImageSourceDecodeToSDR,
            });
    if (!thumbnail || orientation <= 1 || orientation > 8)
        return thumbnail;
    CIImage *oriented = [[CIImage imageWithCGImage:thumbnail]
            imageByApplyingCGOrientation:(CGImagePropertyOrientation)orientation];
    CIContext *context = [CIContext contextWithOptions:@{kCIContextCacheIntermediates : @NO}];
    const auto transformed = [context createCGImage:oriented
                                           fromRect:oriented.extent
                                             format:kCIFormatRGBA8
                                         colorSpace:CGImageGetColorSpace(thumbnail)];
    CGImageRelease(thumbnail);
    return transformed;
}

CGImageRef copyEmbeddedRawJpeg(CFURLRef url)
{
    const auto decoder = std::make_unique<LibRaw>();
    NSURL *fileURL = (NSURL *)url;
    if (!fileURL.isFileURL || decoder->open_file(fileURL.fileSystemRepresentation) != LIBRAW_SUCCESS
        || decoder->unpack_thumb() != LIBRAW_SUCCESS)
        return nullptr;

    auto *preview = decoder->dcraw_make_mem_thumb();
    if (!preview)
        return nullptr;
    const auto releasePreview = qScopeGuard([preview] { LibRaw::dcraw_clear_mem(preview); });
    if (preview->type != LIBRAW_IMAGE_JPEG || !preview->data_size)
        return nullptr;
    const auto data = CFDataCreate(nullptr, preview->data, preview->data_size);
    if (!data)
        return nullptr;
    const auto releaseData = qScopeGuard([data] { CFRelease(data); });
    const auto source = CGImageSourceCreateWithData(data, nullptr);
    if (!source)
        return nullptr;
    const auto releaseSource = qScopeGuard([source] { CFRelease(source); });
    return CGImageSourceCreateImageAtIndex(source, 0, nullptr);
}

namespace {
template <typename OpenRaw>
CGImageRef developRaw(OpenRaw openRaw, bool halfSize, bool kodakOnly, bool highPrecision,
                      bool (*canceled)())
{
    constexpr uint64_t MaxRawPixels = 64 * 1000 * 1000;
    const auto isCanceled = [canceled] { return canceled && canceled(); };
    if (isCanceled())
        return nullptr;

    // LibRaw's decoder state exceeds the stack budget of thumbnail workers.
    const auto decoder = std::make_unique<LibRaw>();
    if (!openRaw(*decoder))
        return nullptr;
    const auto &size = decoder->imgdata.sizes;
    const auto &camera = decoder->imgdata.idata;
    if ((kodakOnly && strcasecmp(camera.normalized_make, "Kodak")) || !size.raw_width
        || !size.raw_height || uint64_t(size.raw_width) * size.raw_height > MaxRawPixels
        || isCanceled())
        return nullptr;

    auto &params = decoder->imgdata.params;
    params.half_size = halfSize;
    // Use Adobe RGB (1998) for a developed full-resolution image. Match the
    // transfer curve to its profile, and keep the existing sRGB thumbnails.
    params.output_color = highPrecision ? 2 : 1;
    params.gamm[0] = highPrecision ? 256.0 / 563.0 : 1.0 / 2.4;
    params.gamm[1] = highPrecision ? 0.0 : 12.92;
    params.use_camera_wb = 1;
    params.output_bps = highPrecision ? 16 : 8;
    if (decoder->unpack() != LIBRAW_SUCCESS || isCanceled()
        || decoder->dcraw_process() != LIBRAW_SUCCESS || isCanceled())
        return nullptr;

    auto *pixels = decoder->dcraw_make_mem_image();
    if (!pixels)
        return nullptr;
    const size_t stride = size_t(pixels->width) * 3 * (params.output_bps / 8);
    if (pixels->type != LIBRAW_IMAGE_BITMAP || pixels->colors != 3
        || pixels->bits != params.output_bps || !stride || !pixels->height
        || stride * pixels->height > pixels->data_size) {
        LibRaw::dcraw_clear_mem(pixels);
        return nullptr;
    }
    const auto releasePixels = [](void *info, const void *, size_t) {
        LibRaw::dcraw_clear_mem(static_cast<libraw_processed_image_t *>(info));
    };
    const auto provider = CGDataProviderCreateWithData(pixels, pixels->data,
                                                       stride * pixels->height, releasePixels);
    if (!provider) {
        LibRaw::dcraw_clear_mem(pixels);
        return nullptr;
    }
    const auto space = CGColorSpaceCreateWithName(highPrecision ? kCGColorSpaceAdobeRGB1998
                                                                : kCGColorSpaceSRGB);
    const auto layout = static_cast<CGBitmapInfo>(kCGImageAlphaNone
                                                  | (highPrecision ? kCGBitmapByteOrder16Host : 0));
    const auto image = space
            ? CGImageCreate(pixels->width, pixels->height, pixels->bits, pixels->bits * 3, stride,
                            space, layout, provider, nullptr, true, kCGRenderingIntentDefault)
            : nullptr;
    if (space)
        CGColorSpaceRelease(space);
    CGDataProviderRelease(provider);
    return image;
}

CGImageRef developRawFile(CFURLRef url, bool halfSize, bool kodakOnly, bool highPrecision,
                          bool (*canceled)())
{
    return developRaw(
            [url](LibRaw &decoder) {
                NSURL *fileURL = (NSURL *)url;
                return fileURL.isFileURL
                        && decoder.open_file(fileURL.fileSystemRepresentation) == LIBRAW_SUCCESS;
            },
            halfSize, kodakOnly, highPrecision, canceled);
}
} // namespace

CGImageRef copyDevelopedKodakRaw(CFURLRef url, const bool halfSize, bool (*canceled)())
{
    return developRawFile(url, halfSize, true, false, canceled);
}

CGImageRef copyDevelopedKodakRaw(const void *bytes, size_t length)
{
    return developRaw(
            [bytes, length](LibRaw &decoder) {
                return decoder.open_buffer(bytes, length) == LIBRAW_SUCCESS;
            },
            false, true, true, nullptr);
}

CGImageRef copyDevelopedRaw(CFURLRef url, const bool kodakOnly, bool (*canceled)())
{
    return developRawFile(url, false, kodakOnly, true, canceled);
}
