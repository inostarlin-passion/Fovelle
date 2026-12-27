#include "heifsequence_p.h"
#include "heifpacking_p.h"
#include "imagedecoding.h"
#include "videotrack_p.h"
#include "asyncwork.h"
#include "cocoaimagerendering_p.h"
#include "cocoaimageutils_p.h"

#include <QFile>
#include <QScopeGuard>
#include <QtEndian>

#include <libheif/heif.h>
#include <libheif/heif_sequences.h>

#include <algorithm>
#include <cmath>

extern "C" uint32_t fovelle_heif_track_sample_count(const heif_track *track);
extern "C" void fovelle_heif_track_display_matrix(const heif_track *track, double *matrix);

namespace CocoaImageInternal {
bool isHeifSequence(CFStringRef type)
{
    return type && (CFEqual(type, CFSTR("public.heics")) || CFEqual(type, CFSTR("public.avis")));
}

bool isHeifContainer(CFStringRef type)
{
    return type
            && (isHeifSequence(type) || CFEqual(type, CFSTR("public.heic"))
                || CFEqual(type, CFSTR("public.heif")) || CFEqual(type, CFSTR("public.avif")));
}

namespace {
class SequenceSurface final : public QvImage::HDRImage, public NativeMetalImageGraph
{
public:
    SequenceSurface(CGImageRef pixels, const QImage &base, QvImage::HDRMetadata metadata,
                    bool alpha)
        : pixels(CGImageRetain(pixels)), base(base), details(std::move(metadata)), alpha(alpha)
    {
    }
    ~SequenceSurface() override { CGImageRelease(pixels); }
    const QvImage::HDRMetadata &metadata() const override { return details; }
    const QvImage::HDRMetadata &rendererMetadata() const override { return details; }
    quint64 retainedBytes() const override
    {
        // The shared QImage endpoint is charged once by MovieFrame.
        return quint64(CGImageGetBytesPerRow(pixels)) * CGImageGetHeight(pixels);
    }
    CIImage *hdrCIImage() const override { return [CIImage imageWithCGImage:pixels]; }
    CIImage *sdrCIImage() const override
    {
        // Rebuild the lightweight CI wrapper only when a blend needs SDR.
        auto *owner = new QImage(base);
        NSData *bytes = [[[NSData alloc]
                initWithBytesNoCopy:const_cast<uchar *>(base.constBits())
                             length:base.sizeInBytes()
                        deallocator:^(void *, NSUInteger) { delete owner; }] autorelease];
        const auto space = colorSyncDisplayP3ColorSpace(false);
        if (!space)
            return nil;
        auto *result = [CIImage imageWithBitmapData:bytes
                                        bytesPerRow:base.bytesPerLine()
                                               size:CGSizeMake(base.width(), base.height())
                                             format:kCIFormatRGBA8
                                         colorSpace:space];
        CGColorSpaceRelease(space);
        return result;
    }
    CIImage *gainMapCIImage() const override { return nil; }
    bool isHDR() const override { return details.decodedToHDR; }
    CGImageRef sequenceSurface() const override { return pixels; }
    bool sequenceHasAlpha() const override { return alpha; }

private:
    CGImageRef pixels;
    QImage base;
    QvImage::HDRMetadata details;
    bool alpha;
};

QvImage::MovieFrame makeFrame(CIImage *source, int bits, int delay, CFStringRef type, bool alpha,
                              bool sdrOnly, QSize limit,
                              QvImage::MovieFrameInfo *inspection = nullptr)
{
    if (!source || !source.colorSpace)
        return { };
    const CGRect extent = CGRectIntegral(source.extent);
    const double area = extent.size.width * extent.size.height;
    if (!std::isfinite(area) || area <= 0.0 || area > 64 * 1000 * 1000 || extent.size.width > 16384
        || extent.size.height > 16384)
        return { };

    const auto sourceSpace = source.colorSpace;
    float headroom = source.contentHeadroom;
    const bool hdr = CGColorSpaceIsHDR(sourceSpace) || headroom > 1.0F
            || CGColorSpaceUsesExtendedRange(sourceSpace);
    // Validate every compressed sample, but do not materialize presentation
    // surfaces or tone-map pixels to learn the frame geometry and timeline.
    if (inspection) {
        *inspection = { QSize(int(extent.size.width), int(extent.size.height)), delay, hdr };
        return { };
    }
    const auto working = colorSyncDisplayP3ColorSpace(true);
    const auto sdrSpace = colorSyncDisplayP3ColorSpace(false);
    const auto releaseSpaces = qScopeGuard([&] {
        if (working)
            CGColorSpaceRelease(working);
        if (sdrSpace)
            CGColorSpaceRelease(sdrSpace);
    });
    if (!working || !sdrSpace)
        return { };
    // Measure the peak in the same linear RGB space as the presented pixels.
    // Reducing channels before a color-space conversion can combine unrelated
    // extrema and overstate a frame's headroom.
    static CIContext *context = [[CIContext contextWithOptions:@{
        kCIContextCacheIntermediates : @NO,
        kCIContextWorkingColorSpace : (id)working,
        kCIContextWorkingFormat : @(kCIFormatRGBAh)
    }] retain];
    if (!context)
        return { };

    if (hdr) {
        float peak = 1.0F;
        if (maximumCIImageRGBComponent(source, context, working, peak))
            headroom = std::max(1.0F, peak);
    }
    headroom = std::max(1.0F, headroom);
    CIImage *base = toneMapHeadroom(source, headroom, 1.0F);
    if (!base)
        return { };
    CGRect outputExtent = extent;
    if (!limit.isEmpty()
        && (extent.size.width > limit.width() || extent.size.height > limit.height())) {
        const auto size = QSize(int(extent.size.width), int(extent.size.height))
                                  .scaled(limit, Qt::KeepAspectRatio)
                                  .expandedTo(QSize(1, 1));
        base = [base imageByApplyingTransform:CGAffineTransformMakeTranslation(-extent.origin.x,
                                                                               -extent.origin.y)];
        base = [base imageByApplyingTransform:CGAffineTransformMakeScale(
                                                      size.width() / extent.size.width,
                                                      size.height() / extent.size.height)
                        highQualityDownsample:YES];
        outputExtent = CGRectMake(0, 0, size.width(), size.height());
    }
    const auto sdr = [context createCGImage:base
                                   fromRect:outputExtent
                                     format:kCIFormatRGBA8
                                 colorSpace:sdrSpace
                                   deferred:NO];
    if (!sdr)
        return { };
    const auto releaseSdr = qScopeGuard([sdr] { CGImageRelease(sdr); });

    auto proxy = imageFromCGImage(sdr);
    if (proxy.isNull())
        return { };
    if (sdrOnly)
        return { std::move(proxy), { }, delay, false, hdr };
    const auto image = [context createCGImage:source
                                     fromRect:extent
                                       format:kCIFormatRGBAh
                                   colorSpace:working
                                     deferred:NO];
    if (!image)
        return { };
    const auto releaseImage = qScopeGuard([image] { CGImageRelease(image); });
    const auto tagged = CGImageCreateCopyWithContentHeadroom(headroom, image);
    if (!tagged)
        return { };
    const auto releaseTagged = qScopeGuard([tagged] { CGImageRelease(tagged); });
    QvImage::HDRMetadata metadata;
    metadata.pixelSize = QSize(int(extent.size.width), int(extent.size.height));
    metadata.bitsPerComponent = bits;
    metadata.decodedToHDR = hdr;
    metadata.contentHeadroom = headroom;
    metadata.colorSpaceName = colorSpaceName(sourceSpace);
    metadata.typeIdentifier = QStringFromCFString(type);
    metadata.transferFunction = CGColorSpaceIsPQBased(sourceSpace) ? QStringLiteral("PQ")
            : CGColorSpaceIsHLGBased(sourceSpace)                  ? QStringLiteral("HLG")
                                                                   : QString();
    // Retain the materialized SDR endpoint, rather than the source decoder's
    // intermediate buffers, in the movie's bounded frame cache.
    auto surface = std::make_shared<SequenceSurface>(tagged, proxy, std::move(metadata), alpha);
    return { std::move(proxy), std::move(surface), delay, false, hdr };
}

bool hasAlpha(CGImageRef image)
{
    switch (CGImageGetAlphaInfo(image)) {
    case kCGImageAlphaPremultipliedLast:
    case kCGImageAlphaPremultipliedFirst:
    case kCGImageAlphaLast:
    case kCGImageAlphaFirst:
    case kCGImageAlphaOnly:
        return true;
    default:
        return false;
    }
}

CGColorSpaceRef trackColorSpace(const heif_image *pixels)
{
    const size_t iccSize = heif_image_get_raw_color_profile_size(pixels);
    if (iccSize) {
        if (iccSize > 16 * 1024 * 1024)
            return nullptr;
        NSMutableData *icc = [NSMutableData dataWithLength:iccSize];
        if (heif_image_get_raw_color_profile(pixels, icc.mutableBytes).code != heif_error_Ok)
            return nullptr;
        return CGColorSpaceCreateWithICCData((CFDataRef)icc);
    }

    heif_color_profile_nclx *profile = nullptr;
    if (heif_image_get_nclx_color_profile(pixels, &profile).code != heif_error_Ok)
        return CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    const auto releaseProfile = qScopeGuard([&] { heif_nclx_color_profile_free(profile); });
    const int primaries = profile->color_primaries;
    const int transfer = profile->transfer_characteristics;
    const bool bt2020 = primaries == 9;
    const bool p3 = primaries == 12;
    const bool bt709 = primaries == 1 || primaries == 2;
    if (!bt2020 && !p3 && !bt709)
        return nullptr;
    if (transfer == 16)
        return CGColorSpaceCreateWithName(bt2020 ? kCGColorSpaceITUR_2100_PQ
                                                  : p3 ? kCGColorSpaceDisplayP3_PQ
                                                       : kCGColorSpaceITUR_709_PQ);
    if (transfer == 18)
        return CGColorSpaceCreateWithName(bt2020 ? kCGColorSpaceITUR_2100_HLG
                                                  : p3 ? kCGColorSpaceDisplayP3_HLG
                                                       : kCGColorSpaceITUR_709_HLG);
    if (transfer == 8)
        return CGColorSpaceCreateWithName(bt2020 ? kCGColorSpaceLinearITUR_2020
                                                  : p3 ? kCGColorSpaceLinearDisplayP3
                                                       : kCGColorSpaceLinearSRGB);
    if (transfer == 13 || transfer == 2)
        return CGColorSpaceCreateWithName(bt2020 ? kCGColorSpaceITUR_2020_sRGBGamma
                                                  : p3 ? kCGColorSpaceDisplayP3
                                                       : kCGColorSpaceSRGB);
    if (bt2020 && (transfer == 1 || transfer == 14 || transfer == 15))
        return CGColorSpaceCreateWithName(kCGColorSpaceITUR_2020);
    if (bt709 && (transfer == 1 || transfer == 6))
        return CGColorSpaceCreateWithName(kCGColorSpaceITUR_709);
    return nullptr;
}

CGImageRef trackImage(heif_image *decoded)
{
    const int width = heif_image_get_width(decoded, heif_channel_R);
    const int height = heif_image_get_height(decoded, heif_channel_R);
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384
        || quint64(width) * height > 64ULL * 1000 * 1000)
        return nullptr;
    const bool alpha = heif_image_has_channel(decoded, heif_channel_Alpha);
    constexpr heif_channel channelIds[] = { heif_channel_R, heif_channel_G, heif_channel_B,
                                            heif_channel_Alpha };
    Plane planes[4];
    for (int c = 0; c < (alpha ? 4 : 3); ++c) {
        auto &plane = planes[c];
        const auto id = channelIds[c];
        const int bits = heif_image_get_bits_per_pixel_range(decoded, id);
        if (bits < 8 || bits > 16 || heif_image_get_width(decoded, id) != width
            || heif_image_get_height(decoded, id) != height)
            return nullptr;
        plane.data = heif_image_get_plane_readonly2(decoded, id, &plane.stride);
        plane.wide = bits > 8;
        plane.peak = (1U << bits) - 1;
        if (!plane.data || plane.stride < size_t(width) * (plane.wide ? 2 : 1))
            return nullptr;
    }
    const size_t rowBytes = size_t(width) * 8;
    NSMutableData *buffer = [NSMutableData dataWithLength:rowBytes * height];
    if (!buffer)
        return nullptr;
    auto *output = static_cast<quint16 *>(buffer.mutableBytes);
    packPlanes(planes, output, width, height);
    const auto space = trackColorSpace(decoded);
    if (!space)
        return nullptr;
    const auto provider = CGDataProviderCreateWithCFData((CFDataRef)buffer);
    const auto alphaInfo = !alpha                        ? kCGImageAlphaNoneSkipLast
            : heif_image_is_premultiplied_alpha(decoded) ? kCGImageAlphaPremultipliedLast
                                                         : kCGImageAlphaLast;
    const auto info = CGBitmapInfo(kCGBitmapByteOrder16Host | alphaInfo);
    const auto image = provider ? CGImageCreate(width, height, 16, 64, rowBytes, space, info,
                                                provider, nullptr, true, kCGRenderingIntentDefault)
                                : nullptr;
    if (provider)
        CGDataProviderRelease(provider);
    CGColorSpaceRelease(space);
    return image;
}

class HeifFrames final : public QvImage::AnimatedImage
{
public:
    HeifFrames(QString path, QByteArray data, CGImageSourceRef source, bool allowHardware)
        : path(std::move(path)),
          data(std::move(data)),
          source(source),
          type(CGImageSourceGetType(source)),
          count(int(CGImageSourceGetCount(source))),
          primary(int(CGImageSourceGetPrimaryImageIndex(source)))
    {
        CFRetain(source);
        timed = openTrack();
        if (allowHardware && timed && count > 0
            && heif_context_number_of_sequence_tracks(context) == 1)
            hardware = VideoTrack::open(this->path, this->data, trackId, count,
                                        heif_track_get_timescale(track));
        if (!timed && !isHeifSequence(type)) {
            // Count only top-level images. If the two parsers disagree on
            // item indexing, the primary remains safe to expose.
            const auto topLevel =
                    context ? heif_context_get_number_of_top_level_images(context) : 0;
            if (count != topLevel)
                count = 1;
        }
    }

    ~HeifFrames() override
    {
        if (track)
            heif_track_release(track);
        if (context)
            heif_context_free(context);
        CFRelease(source);
    }

    bool isValid() const override { return timed || (!isHeifSequence(type) && count > 1); }
    bool isTimed() const override { return timed; }
    bool hasNativeFrames() const override { return true; }
    int frameCount() const override { return count; }
    int loopCount() const override { return repeats; }
    int frameDelay(int index) const override { return presentationFrame(index).delay; }
    QImage frame(int index) const override { return presentationFrame(index).image; }
    QvImage::MovieFrame presentationFrame(int index) const override
    {
        return readFrame(index, false, { });
    }
    QvImage::MovieFrame sdrFrame(int index, QSize limit) const override
    {
        return readFrame(index, true, limit);
    }
    QvImage::MovieFrameInfo inspectFrame(int index) const override
    {
        if (!timed)
            return AnimatedImage::inspectFrame(index);
        QvImage::MovieFrameInfo info;
        readFrame(index, true, { }, &info);
        return info;
    }

private:
    QvImage::MovieFrame readFrame(int index, bool sdrOnly, QSize limit,
                                  QvImage::MovieFrameInfo *inspection = nullptr) const
    {
        @autoreleasepool {
            if (index < 0 || QvAsync::isCanceled())
                return { };
            if (count > 0 && index >= count)
                return { { }, { }, 0, true };
            if (!inspection && index == lastIndex && lastLimit == limit
                && bool(lastFrame.surface) == !sdrOnly && !lastFrame.image.isNull())
                return lastFrame;
            if (lastLimit != limit)
                lastFrame = { };
            lastLimit = limit;
            if (!timed) {
                lastIndex = index;
                lastFrame = indexedFrame(index, sdrOnly, limit);
                return lastFrame;
            }
            if (hardware) {
                int depth = 0, delay = 0;
                if (auto *graph = hardware->decode(index, depth, delay)) {
                    graph = CGAffineTransformIsIdentity(trackTransform)
                            ? orient(graph, index)
                            : [graph imageByApplyingTransform:trackTransform];
                    auto frame =
                            makeFrame(graph, depth, delay, type, false, sdrOnly, limit, inspection);
                    if (!frame.image.isNull() || (inspection && inspection->size.isValid())) {
                        if (qEnvironmentVariableIsSet("FOVELLE_TRACE_ACCELERATION"))
                            qInfo("VideoToolbox frame %d depth %d", index, depth);
                        lastIndex = index;
                        lastFrame = std::move(frame);
                        return lastFrame;
                    }
                }
                // The libheif reader has never advanced. Replay to this index.
                hardware.reset();
                lastIndex = -1;
                lastFrame = { };
                if (QvAsync::isCanceled())
                    return { };
            }
            if (index <= lastIndex && !openTrack())
                return { };
            if (!track || count <= 0)
                return { };

            auto *options = heif_decoding_options_alloc();
            if (!options)
                return { };
            options->output_image_nclx_profile_passthrough = 1;
            options->ignore_sequence_editlist = 1;
            if (!QvImage::underMemoryPressure())
                options->num_codec_threads = 2;
            const auto releaseOptions =
                    qScopeGuard([options] { heif_decoding_options_free(options); });
            while (lastIndex < index) {
                if (QvAsync::isCanceled())
                    return { };
                heif_image *decoded = nullptr;
                if (qEnvironmentVariableIsSet("FOVELLE_TRACE_ACCELERATION"))
                    qInfo("libheif frame %d", lastIndex + 1);
                const auto error = heif_track_decode_next_image(
                        track, &decoded, heif_colorspace_RGB, heif_chroma_444, options);
                if (error.code == heif_error_End_of_sequence) {
                    count = lastIndex + 1;
                    return { { }, { }, 0, true };
                }
                if (error.code != heif_error_Ok)
                    return { };
                const auto releaseDecoded = qScopeGuard([decoded] { heif_image_release(decoded); });
                ++lastIndex;
                lastFrame = { };
                if (lastIndex != index)
                    continue;
                const int bits = heif_image_get_bits_per_pixel_range(decoded, heif_channel_R);
                const auto image = trackImage(decoded);
                if (!image)
                    return { };
                const auto releaseImage = qScopeGuard([image] { CGImageRelease(image); });
                const auto timescale = heif_track_get_timescale(track);
                if (!timescale)
                    return { };
                const auto milliseconds =
                        qBound(1.0, 1000.0 * heif_image_get_duration(decoded) / timescale,
                               double(INT_MAX));
                CIImage *graph = [CIImage imageWithCGImage:image];
                uint32_t horizontal = 1, vertical = 1;
                heif_image_get_pixel_aspect_ratio(decoded, &horizontal, &vertical);
                if (horizontal > 0 && vertical > 0 && horizontal != vertical)
                    graph = [graph
                            imageByApplyingTransform:CGAffineTransformMakeScale(
                                                             double(horizontal) / vertical, 1.0)];
                // The track matrix has precedence over item-level EXIF. Its
                // coordinates run downwards, whereas Core Image's run upwards.
                graph = CGAffineTransformIsIdentity(trackTransform)
                        ? orient(graph, index)
                        : [graph imageByApplyingTransform:trackTransform];
                lastFrame = makeFrame(graph, bits, qRound(milliseconds), type, hasAlpha(image),
                                      sdrOnly, limit, inspection);
            }
            return lastFrame;
        }
    }

    bool openTrack() const
    {
        if (track)
            heif_track_release(track);
        track = nullptr;
        if (context)
            heif_context_free(context);
        context = heif_context_alloc();
        lastIndex = -1;
        lastFrame = { };
        if (!context)
            return false;
        const auto opened = data.isEmpty()
                ? heif_context_read_from_file(context, QFile::encodeName(path).constData(), nullptr)
                : heif_context_read_from_memory_without_copy(context, data.constData(),
                                                             size_t(data.size()), nullptr);
        if (opened.code != heif_error_Ok)
            return false;
        if (trackId != 0) {
            track = heif_context_get_track(context, trackId);
        } else {
            const int tracks = heif_context_number_of_sequence_tracks(context);
            if (tracks <= 0)
                return false;
            QVector<uint32_t> ids(tracks);
            heif_context_get_track_ids(context, ids.data());
            for (const auto id : ids) {
                auto *candidate = heif_context_get_track(context, id);
                if (!candidate)
                    continue;
                const auto handler = heif_track_get_track_handler_type(candidate);
                if (handler == heif_track_type_image_sequence
                    || (isHeifSequence(type) && handler == heif_track_type_video)) {
                    track = candidate;
                    trackId = id;
                    break;
                }
                heif_track_release(candidate);
            }
        }
        if (!track)
            return false;
        const auto samples = fovelle_heif_track_sample_count(track);
        double matrix[9];
        fovelle_heif_track_display_matrix(track, matrix);
        // The viewport can apply an affine track transform to one image.
        // A projective transform or a collapsed track needs a preview.
        trackTransform = CGAffineTransformMake(matrix[0], -matrix[1], -matrix[3], matrix[4], 0, 0);
        const auto determinant = matrix[0] * matrix[4] - matrix[1] * matrix[3];
        const bool affine = matrix[2] == 0 && matrix[5] == 0 && matrix[8] == 1 && determinant != 0;
        count = affine && samples <= uint32_t(INT_MAX) ? int(samples) : 0;
        const auto plays = heif_track_get_number_of_repetitions(track);
        repeats = plays == heif_sequence_track_number_of_repetitions_infinite ? -1
                : plays > 1 ? int(std::min(plays - 1, uint32_t(INT_MAX)))
                            : 0;
        return true;
    }

    QvImage::MovieFrame indexedFrame(int index, bool sdrOnly, QSize limit) const
    {
        const int item = index == 0 ? primary : index <= primary ? index - 1 : index;
        const auto options = @{ (id)kCGImageSourceDecodeRequest : (id)kCGImageSourceDecodeToHDR };
        const auto image = CGImageSourceCreateImageAtIndex(source, item, (CFDictionaryRef)options);
        if (!image)
            return { };
        const auto release = qScopeGuard([image] { CGImageRelease(image); });
        CIImage *graph = orient([CIImage imageWithCGImage:image], item);
        return makeFrame(graph, int(CGImageGetBitsPerComponent(image)), 0, type, hasAlpha(image),
                         sdrOnly, limit);
    }

    CIImage *orient(CIImage *graph, int index) const
    {
        const NSDictionary *properties =
                [(NSDictionary *)CGImageSourceCopyPropertiesAtIndex(source, index, nullptr)
                        autorelease];
        const auto orientation = [properties[(id)kCGImagePropertyOrientation] intValue];
        if (orientation > 1 && orientation <= 8)
            graph = [graph imageByApplyingCGOrientation:CGImagePropertyOrientation(orientation)];
        return graph;
    }

    QString path;
    QByteArray data;
    CGImageSourceRef source;
    CFStringRef type;
    mutable int count;
    int primary;
    bool timed = false;
    mutable std::unique_ptr<VideoTrack> hardware;
    mutable heif_context *context = nullptr;
    mutable heif_track *track = nullptr;
    mutable uint32_t trackId = 0;
    mutable CGAffineTransform trackTransform = CGAffineTransformIdentity;
    mutable int repeats = 0;
    mutable int lastIndex = -1;
    mutable QSize lastLimit;
    mutable QvImage::MovieFrame lastFrame;
};
std::unique_ptr<QvImage::AnimatedImage> openFrames(const QString &path, const QByteArray &data,
                                                   CGImageSourceRef source, bool allowHardware)
{
    if (!source || !isHeifContainer(CGImageSourceGetType(source))
        || CGImageSourceGetCount(source) > size_t(INT_MAX))
        return { };
    auto frames = std::make_unique<HeifFrames>(path, data, source, allowHardware);
    if (!frames->isValid())
        return { };
    return frames;
}
} // namespace

std::unique_ptr<QvImage::AnimatedImage> openHeifFrames(const QString &path, CGImageSourceRef source)
{
    return openFrames(path, { }, source, true);
}

std::unique_ptr<QvImage::AnimatedImage> openHeifFrames(const QByteArray &data,
                                                       CGImageSourceRef source, bool allowHardware)
{
    return data.isEmpty() ? nullptr : openFrames({ }, data, source, allowHardware);
}
} // namespace CocoaImageInternal
