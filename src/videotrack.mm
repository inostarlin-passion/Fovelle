#include "videotrack_p.h"
#include "asyncwork.h"
#include <QFile>
#include <QScopeGuard>
#include <QtEndian>
#include <algorithm>
#include <cstring>
#include <vector>
#import <CoreMedia/CMFormatDescriptionBridge.h>
#import <VideoToolbox/VideoToolbox.h>

namespace CocoaImageInternal {
namespace {
// Keep the fast path narrow. Unknown layouts, auxiliary tracks, extended
// boxes, format changes and composition offsets stay with the full decoder.
struct Box
{
    const char *p = nullptr;
    quint32 length = 0;
    quint32 word(quint32 i) const
    {
        return i <= length && length - i >= 4 ? qFromBigEndian<quint32>(p + i) : 0;
    }
    Box child(const char *type, quint32 first = 8) const
    {
        Box found;
        for (quint32 i = first; i < length;) {
            const quint32 n = word(i);
            // A non-null zero-length sentinel makes even optional lookups
            // (e.g. absent stss means every sample is independent) fail closed.
            if (n < 8 || n > length - i)
                return { p, 0 };
            if (std::memcmp(p + i + 4, type, 4) == 0) {
                if (found.p)
                    return { p, 0 };
                found = { p + i, n };
            }
            i += n;
        }
        return found;
    }
    bool table(quint32 stride, quint32 limit) const
    {
        return length >= 16 && word(12) > 0 && word(12) <= limit
                && (length - 16) / stride == word(12) && (length - 16) % stride == 0
                && word(8) == 0;
    }
};

struct Sample
{
    quint32 offset, bytes;
    int delay;
    bool sync;
};

class Decoder final : public VideoTrack
{
public:
    ~Decoder() override
    {
        close();
        if (format)
            CFRelease(format);
    }
    void close()
    {
        if (session) {
            VTDecompressionSessionInvalidate(session);
            CFRelease(session);
            session = nullptr;
        }
        cursor = -1;
    }

    bool start()
    {
        close();
        NSDictionary *spec =
                @{(id)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder : @YES};
        VTDecompressionOutputCallbackRecord cb{ [](void *, void *ref, OSStatus status,
                                                   VTDecodeInfoFlags, CVImageBufferRef image,
                                                   CMTime, CMTime) {
                                                   auto &frame =
                                                           *static_cast<CVPixelBufferRef *>(ref);
                                                   if (!status && image && !frame)
                                                       frame = CVPixelBufferRetain(image);
                                               },
                                                nullptr };
        // Ask for documented, directly sampleable ten-bit formats. Without
        // attributes VT can return a device-specific packed representation.
        NSDictionary *attributes = depth == 10 ? @{
            (id)kCVPixelBufferPixelFormatTypeKey : @[
                @(kCVPixelFormatType_420YpCbCr10BiPlanarFullRange),
                @(kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange),
                @(kCVPixelFormatType_444YpCbCr10BiPlanarFullRange),
                @(kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange)
            ]
        }
                                               : nil;
        if (VTDecompressionSessionCreate(nullptr, format, (CFDictionaryRef)spec,
                                         (CFDictionaryRef)attributes, &cb, &session))
            return false;
        CFTypeRef hw = nullptr;
        const auto status = VTSessionCopyProperty(
                session, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder, nullptr,
                &hw);
        const bool ok = !status && hw == kCFBooleanTrue;
        if (hw)
            CFRelease(hw);
        return ok;
    }

    QByteArray read(quint32 pos, quint32 n)
    {
        if (pos > total || n > total - pos)
            return { };
        if (!bytes.isEmpty())
            return QByteArray::fromRawData(bytes.constData() + pos, int(n));
        if (!file.seek(pos))
            return { };
        return file.read(n);
    }

    bool init(const QString &path, const QByteArray &input, quint32 id, quint32 count,
              quint32 scale)
    {
        if (!scale || !count || count > 100000)
            return false;
        bytes = input;
        if (bytes.isEmpty()) {
            file.setFileName(path);
            if (!file.open(QIODevice::ReadOnly))
                return false;
        }
        const qint64 size = bytes.isEmpty() ? file.size() : bytes.size();
        if (size <= 0 || size > INT_MAX)
            return false;
        total = quint32(size);
        QByteArray movie;
        std::vector<std::pair<quint32, quint32>> media;
        int boxes = 0;
        for (quint32 i = 0; i < total;) {
            auto header = read(i, 8);
            if (header.size() != 8 || ++boxes > 4096)
                return false;
            const auto n = qFromBigEndian<quint32>(header.constData());
            if (n < 8 || n > total - i)
                return false;
            if (header.endsWith("moov")) {
                if (!movie.isEmpty() || n > 8 * 1024 * 1024)
                    return false;
                movie = read(i, n);
                if (movie.size() != n)
                    return false;
            } else if (header.endsWith("mdat"))
                media.emplace_back(i + 8, i + n);
            else if (header.endsWith("moof"))
                return false;
            i += n;
        }
        Box root{ movie.constData(), quint32(movie.size()) };
        auto track = root.child("trak");
        auto tkhd = track.child("tkhd");
        if (!id || tkhd.word((tkhd.word(8) >> 24) == 1 ? 28 : 20) != id || track.child("tref").p)
            return false;
        auto stbl = track.child("mdia").child("minf").child("stbl");
        auto descriptions = stbl.child("stsd");
        auto chunks = stbl.child("stco"), mapping = stbl.child("stsc");
        auto sizes = stbl.child("stsz"), times = stbl.child("stts"), sync = stbl.child("stss");
        if (!chunks.table(4, count) || !mapping.table(12, count) || !times.table(8, count)
            || mapping.word(16) != 1 || sizes.word(16) != count || sizes.word(12)
            || sizes.length != 20 + 4 * count || descriptions.word(12) != 1 || stbl.child("ctts").p
            || (sync.p && !sync.table(4, count)))
            return false;
        const bool av1 = descriptions.word(20) == kCMVideoCodecType_AV1;
        auto entry = descriptions.child(av1 ? "av01" : "hvc1", 16);
        if (entry.length < 86 || entry.length != descriptions.length - 16
            || !VTIsHardwareDecodeSupported(entry.word(4)) || entry.child("pasp", 86).p
            || entry.child("clap", 86).p || entry.child("auxi", 86).p)
            return false;
        const auto colr = entry.child("colr", 86);
        if (colr.p
            && (colr.length != 19
                || colr.word(8) != 0x6e636c78)) // nclx only, preserve embedded ICC via libheif
            return false;
        auto config = entry.child(av1 ? "av1C" : "hvcC", 86);
        if (config.length < (av1 ? 12u : 31u))
            return false;
        depth = av1 ? ((config.p[10] & 0x40) ? ((config.p[10] & 0x20) ? 12 : 10) : 8)
                    : 8 + (config.p[25] & 7);
        if (depth != 8 && depth != 10)
            return false;
        const auto wh = entry.word(32);
        width = wh >> 16;
        height = wh & 65535;
        if (!width || !height || width > 16384 || height > 16384
            || quint64(width) * height > 64000000)
            return false;
        samples.resize(count);
        quint32 j = 0;
        for (quint32 i = 0; i < times.word(12); ++i) {
            const quint32 run = times.word(16 + 8 * i);
            const quint32 ticks = times.word(20 + 8 * i);
            if (!ticks || !run || run > count - j)
                return false;
            const auto delay = qRound(qBound(1.0, 1000.0 * ticks / scale, double(INT_MAX)));
            for (quint32 end = j + run; j < end; ++j)
                samples[j].delay = delay;
        }
        if (j != count)
            return false;
        quint32 rule = 0;
        j = 0;
        for (quint32 chunk = 1; chunk <= chunks.word(12); ++chunk) {
            if (rule + 1 < mapping.word(12) && mapping.word(16 + 12 * (rule + 1)) == chunk)
                ++rule;
            const auto run = mapping.word(20 + 12 * rule);
            if (!run || run > count - j || mapping.word(24 + 12 * rule) != 1)
                return false;
            auto pos = chunks.word(12 + 4 * chunk);
            const auto region =
                    std::upper_bound(media.begin(), media.end(), std::make_pair(pos, UINT32_MAX));
            if (region == media.begin())
                return false;
            const auto end = std::prev(region)->second;
            for (quint32 stop = j + run; j < stop; ++j) {
                const auto n = sizes.word(20 + 4 * j);
                if (!n || n > 64 * 1024 * 1024 || pos > end || n > end - pos)
                    return false;
                samples[j].offset = pos;
                samples[j].bytes = n;
                samples[j].sync = !sync.p;
                pos += n;
            }
        }
        if (j != count || rule + 1 != mapping.word(12))
            return false;
        for (quint32 i = 0; i < sync.word(12); ++i) {
            auto n = sync.word(16 + 4 * i);
            if (!n || n > count)
                return false;
            samples[n - 1].sync = true;
        }
        if (!samples.front().sync
            || CMVideoFormatDescriptionCreateFromBigEndianImageDescriptionData(
                    nullptr, reinterpret_cast<const uint8_t *>(entry.p), entry.length,
                    kCFStringEncodingASCII, nullptr, &format))
            return false;
        return start();
    }
    CIImage *decode(int frame, int &bits, int &delay) override
    {
        if (frame < 0 || size_t(frame) >= samples.size())
            return nil;
        // Each accepted sync sample is independently decodable. With
        // synchronous output there are no outstanding callbacks to drain.
        // Keep the hardware session alive across loops and reverse seeks.
        if (frame <= cursor)
            cursor = -1;
        if (frame > cursor + 1) {
            int first = frame;
            while (first > cursor + 1 && !samples[first].sync)
                --first;
            if (first > cursor + 1)
                cursor = first - 1;
        }
        while (cursor < frame) {
            if (QvAsync::isCanceled())
                return nil;
            const auto &spec = samples[++cursor];
            auto data = read(spec.offset, spec.bytes);
            if (data.size() != spec.bytes)
                return nil;
            const size_t n = spec.bytes;
            CMBlockBufferRef block = nullptr;
            CMSampleBufferRef sample = nullptr;
            CVPixelBufferRef out = nullptr;
            auto cleanup = qScopeGuard([&] {
                if (out)
                    CVPixelBufferRelease(out);
                if (sample)
                    CFRelease(sample);
                if (block)
                    CFRelease(block);
            });
            // Flags zero require a synchronous callback. Neither the input
            // bytes nor the output slot can escape this iteration.
            if (CMBlockBufferCreateWithMemoryBlock(nullptr, const_cast<char *>(data.constData()), n,
                                                   kCFAllocatorNull, nullptr, 0, n, 0, &block)
                || CMSampleBufferCreateReady(nullptr, block, format, 1, 0, nullptr, 1, &n, &sample)
                || VTDecompressionSessionDecodeFrame(session, sample, 0, &out, nullptr) || !out
                || CVPixelBufferGetWidth(out) != width || CVPixelBufferGetHeight(out) != height)
                return nil;
            if (depth == 10) {
                const auto pixelFormat = CVPixelBufferGetPixelFormatType(out);
                if (qEnvironmentVariableIsSet("FOVELLE_TRACE_ACCELERATION"))
                    qInfo("VideoToolbox pixel format %08x", pixelFormat);
                if (pixelFormat != kCVPixelFormatType_Lossless_420YpCbCr10PackedBiPlanarVideoRange
                    && pixelFormat != kCVPixelFormatType_Lossless_420YpCbCr10PackedBiPlanarFullRange
                    && pixelFormat != kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
                    && pixelFormat != kCVPixelFormatType_420YpCbCr10BiPlanarFullRange
                    && pixelFormat != kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange
                    && pixelFormat != kCVPixelFormatType_444YpCbCr10BiPlanarFullRange)
                    return nil;
            }
            if (cursor == frame) {
                delay = spec.delay;
                bits = depth;
                CIImage *image = [CIImage imageWithCVPixelBuffer:out];
                if (!image.colorSpace)
                    return nil;
                return image;
            }
        }
        return nil;
    }

private:
    QFile file;
    QByteArray bytes;
    quint32 total = 0;
    std::vector<Sample> samples;
    int cursor = -1, depth = 0;
    size_t width = 0, height = 0;
    VTDecompressionSessionRef session = nullptr;
    CMVideoFormatDescriptionRef format = nullptr;
};
} // namespace
std::unique_ptr<VideoTrack> VideoTrack::open(const QString &path, const QByteArray &data,
                                             quint32 trackID, int count, quint32 timescale)
{
    if (count <= 0 || qEnvironmentVariableIsSet("FOVELLE_DISABLE_VIDEO_TOOLBOX"))
        return { };
    auto decoder = std::make_unique<Decoder>();
    if (!decoder->init(path, data, trackID, count, timescale))
        return { };
    return decoder;
}
} // namespace CocoaImageInternal
