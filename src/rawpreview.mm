#include "rawpreview.h"

#import <CoreImage/CoreImage.h>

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

CGImageRef copyDevelopedKodakRaw(CFURLRef url, const bool halfSize, bool (*canceled)())
{
    constexpr uint64_t MaxRawPixels = 64 * 1000 * 1000;
    const auto isCanceled = [canceled] { return canceled && canceled(); };
    if (isCanceled())
        return nullptr;

    // LibRaw's decoder state exceeds the stack budget of thumbnail workers.
    const auto decoder = std::make_unique<LibRaw>();
    NSURL *fileURL = (NSURL *)url;
    if (!fileURL.isFileURL
        || decoder->open_file(fileURL.fileSystemRepresentation) != LIBRAW_SUCCESS)
        return nullptr;
    const auto &size = decoder->imgdata.sizes;
    const auto &camera = decoder->imgdata.idata;
    if (strcasecmp(camera.normalized_make, "Kodak") || !size.raw_width || !size.raw_height
        || uint64_t(size.raw_width) * size.raw_height > MaxRawPixels || isCanceled())
        return nullptr;

    auto &params = decoder->imgdata.params;
    params.half_size = halfSize;
    params.output_color = 1; // sRGB
    params.gamm[0] = 1.0 / 2.4;
    params.gamm[1] = 12.92;
    params.use_camera_wb = 1;
    params.output_bps = 8;
    if (decoder->unpack() != LIBRAW_SUCCESS || isCanceled()
        || decoder->dcraw_process() != LIBRAW_SUCCESS || isCanceled())
        return nullptr;

    auto *pixels = decoder->dcraw_make_mem_image();
    if (!pixels)
        return nullptr;
    const size_t stride = size_t(pixels->width) * 3;
    if (pixels->type != LIBRAW_IMAGE_BITMAP || pixels->colors != 3 || pixels->bits != 8 || !stride
        || !pixels->height || stride * pixels->height > pixels->data_size) {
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
    const auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    const auto image =
            CGImageCreate(pixels->width, pixels->height, 8, 24, stride, space, kCGImageAlphaNone,
                          provider, nullptr, true, kCGRenderingIntentDefault);
    CGColorSpaceRelease(space);
    CGDataProviderRelease(provider);
    return image;
}
