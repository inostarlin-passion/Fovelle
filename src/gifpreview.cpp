#include "gifpreview.h"
#include "asyncwork.h"
#include "imagedecoding.h"

#include <QFile>
#include <QtEndian>
#include <array>
#include <atomic>
#include <cstring>
#include <dispatch/dispatch.h>
#include <limits>
#include <vector>

namespace {
constexpr int PreferredSpan = 16;
constexpr quint16 Unwritten = 256;
constexpr int MiB = 1024 * 1024;

struct Frame
{
    int x, y, width, height, transparent, data, bytes;
};

// The dictionary is a set of spans in the pixels already emitted. Entry k is
// string k's defining output plus the first byte of the following string.
// Only the newest entry can refer to that byte before it has been emitted.
bool expand(const uchar *data, int bytes, uchar *pixels, int size)
{
    struct Span
    {
        int start, length;
    };
    Span dictionary[4096];
    int available = 258;
    int width = 9;
    int pos = 0;
    qsizetype bit = 0;
    while (bit + width <= qsizetype(bytes) * 8) {
        // The caller supplies four padding bytes for the unaligned load.
        const auto bits = qFromLittleEndian<quint32>(data + bit / 8);
        const int code = (bits >> (bit % 8)) & ((1 << width) - 1);
        bit += width;
        if (bit == 9 && code != 256)
            return false;
        if (code == 256) {
            available = 258;
            width = 9;
            continue;
        }
        if (code == 257)
            return pos == size;
        if (pos >= size)
            return false;
        int length = 1;
        if (code < 256) {
            pixels[pos] = uchar(code);
        } else {
            if (code >= available)
                return false;
            const auto span = dictionary[code];
            length = span.length;
            if (length > size - pos)
                return false;
            if (span.start + length > pos) {
                // KwKwK: the missing final byte equals the phrase's first.
                if (span.start + length != pos + 1)
                    return false;
                pixels[pos] = pixels[span.start];
            }
            // Short phrases dominate. The scratch buffer has eight spare bytes.
            if (length <= 8)
                std::memmove(pixels + pos, pixels + span.start, 8);
            else
                std::memmove(pixels + pos, pixels + span.start, length);
        }
        if (available < 4096) {
            dictionary[available++] = { pos, length + 1 };
            if (available > (1 << width) && width < 12)
                ++width;
        }
        pos += length;
    }
    return false;
}

using Canvas = std::vector<quint16>;

class GifPreview
{
public:
    QSize size;
    QvImage::ResourceReservation lease;
    QByteArray encoded;
    QList<QRgb> palette;
    std::vector<Frame> frames;
    std::vector<Canvas> checkpoints;
    Canvas current;
    struct Snapshot
    {
        QByteArray indices;
        int frame = -1;
    };
    // A tagged ring spans checkpoint boundaries. A miss can always replay
    // from an earlier checkpoint, even when only one snapshot fits.
    std::array<Snapshot, PreferredSpan> recent;
    int keep = 0;
    int span = 0;
    int workers = 0;
    int nextFrame = 0;
    int maxBytes = 0;

    bool plan(quint64 base, quint64 pixels)
    {
        // The encoded stream and descriptors already have a lease. Budget
        // the remaining allocations against current, pressure-aware headroom.
        const quint64 available = QvImage::speculativeHeadroom();
        const quint64 scratch = pixels + maxBytes + 12;
        const quint64 canvas = 2 * pixels;
        if (available < canvas + pixels + scratch)
            return false;

        const int count = int(frames.size());
        keep = int(
                qMin<quint64>(qMin(count, PreferredSpan), (available - canvas - scratch) / pixels));
        const quint64 fixed = canvas + keep * pixels;
        // Reserve a worker only if there is a corresponding independent
        // piece of work. Decrease checkpoint density before giving up.
        for (workers = QvAsync::thumbnailDecodeWorkers(); workers > 0; --workers) {
            const quint64 cost = fixed + workers * scratch;
            if (cost > available)
                continue;
            const quint64 capacity = (available - cost) / canvas;
            span = qMax(PreferredSpan, int(1 + (count - 1) / (capacity + 1)));
            const int blocks = (count - 1) / span;
            if (workers > qMax(1, blocks))
                continue;
            // The shared budget may have changed since the snapshot.
            if (!lease->tryResize(base + cost + blocks * canvas))
                return false;
            checkpoints.reserve(blocks);
            return true;
        }
        return false;
    }

    // Only accept a shared 256-color palette, no interlace, keep disposal and
    // a fully opaque first canvas. Other GIF variants stay on the Qt path.
    bool parse(int count)
    {
        const auto *s = reinterpret_cast<const uchar *>(encoded.constData());
        const int end = encoded.size();
        int p = 13 + 256 * 3;
        if (end <= p || !encoded.startsWith("GIF89a") || (s[10] & 0x87) != 0x87
            || qFromLittleEndian<quint16>(s + 6) != size.width()
            || qFromLittleEndian<quint16>(s + 8) != size.height())
            return false;
        for (int i = 13; i < p; i += 3)
            palette.append(qRgb(s[i], s[i + 1], s[i + 2]));

        int transparent = -1;
        while (p < end) {
            const int tag = s[p++];
            if (tag == 0x3b)
                return int(frames.size()) == count;
            if (tag == 0x21 && p < end) {
                const int label = s[p++];
                if (label == 0xf9) {
                    if (end - p < 6 || s[p] != 4 || s[p + 5] || (s[p + 1] & 0xfe) != 4)
                        return false;
                    transparent = s[p + 1] & 1 ? s[p + 4] : -1;
                    p += 6;
                    continue;
                }
                if (label != 0xff && label != 0xfe)
                    return false;
            } else if (tag == 0x2c && end - p >= 10 && int(frames.size()) < count) {
                const auto word = [&](int offset) {
                    return qFromLittleEndian<quint16>(s + p + offset);
                };
                Frame frame{ word(0), word(2), word(4), word(6), transparent, p + 10, 0 };
                if (!frame.width || !frame.height || frame.x + frame.width > size.width()
                    || frame.y + frame.height > size.height() || s[p + 8] != 0 || s[p + 9] != 8
                    || (frames.empty()
                        && (transparent >= 0 || frame.width != size.width()
                            || frame.height != size.height())))
                    return false;
                frames.push_back(frame);
                transparent = -1;
                p += 10;
            } else {
                return false;
            }
            int bytes = 0;
            while (p < end && s[p]) {
                bytes += s[p];
                p += 1 + s[p];
            }
            if (p >= end)
                return false;
            ++p;
            if (tag == 0x2c) {
                if (!bytes)
                    return false;
                frames.back().bytes = bytes;
                maxBytes = qMax(maxBytes, bytes);
            }
        }
        return false;
    }

    bool apply(Canvas &canvas, int begin, int end, Snapshot *snapshots = nullptr) const
    {
        QByteArray packed(maxBytes + 4, '\0');
        QByteArray pixels(size.width() * size.height() + 8, '\0');
        const auto *data = reinterpret_cast<const uchar *>(encoded.constData());
        auto *codes = reinterpret_cast<uchar *>(packed.data());
        auto *indices = reinterpret_cast<uchar *>(pixels.data());
        for (int i = begin; i < end; ++i) {
            if (QvAsync::isCanceled() || QvImage::underMemoryPressure())
                return false;
            const auto &f = frames[i];
            const uchar *src = data + f.data;
            uchar *dst = codes;
            while (*src) {
                const int n = *src++;
                std::memcpy(dst, src, n);
                dst += n;
                src += n;
            }
            if (!expand(codes, f.bytes, indices, f.width * f.height))
                return false;
            for (int y = 0; y < f.height; ++y) {
                auto *row = canvas.data() + (y + f.y) * size.width() + f.x;
                const auto *input = indices + y * f.width;
                for (int x = 0; x < f.width; ++x)
                    row[x] = input[x] == f.transparent ? row[x] : input[x];
            }
            if (snapshots && i >= end - keep) {
                auto &snapshot = snapshots[i % keep];
                if (snapshot.indices.isEmpty())
                    snapshot.indices = QByteArray(canvas.size(), Qt::Uninitialized);
                auto *out = reinterpret_cast<uchar *>(snapshot.indices.data());
                for (size_t k = 0; k < canvas.size(); ++k)
                    out[k] = uchar(canvas[k]);
                snapshot.frame = i;
            }
        }
        return true;
    }

    bool prepare(int groups)
    {
        const int first = int(checkpoints.size());
        if (first >= groups)
            return true;
        checkpoints.resize(groups);
        struct Work
        {
            GifPreview &gif;
            std::atomic<int> next;
            std::atomic<bool> failed;
        } work{ *this, first, false };
        dispatch_apply_f(qMin(groups - first, workers), DISPATCH_APPLY_AUTO, &work,
                         [](void *context, size_t) {
                             auto &job = *static_cast<Work *>(context);
                             auto &gif = job.gif;
                             while (!job.failed.load()) {
                                 const int block = job.next++;
                                 if (block >= int(gif.checkpoints.size()))
                                     break;
                                 auto &overlay = gif.checkpoints[block];
                                 overlay.assign(gif.current.size(), Unwritten);
                                 if (!gif.apply(overlay, block * gif.span, (block + 1) * gif.span))
                                     job.failed = true;
                             }
                         });
        if (work.failed || QvAsync::isCanceled()) {
            checkpoints.resize(first);
            return false;
        }
        // Keep disposal makes each group a per-pixel overwrite or identity.
        // Resolve untouched pixels from the preceding completed checkpoint.
        for (int b = qMax(1, first); b < groups; ++b) {
            auto &row = checkpoints[b];
            const auto &prior = checkpoints[b - 1];
            for (size_t k = 0; k < row.size(); ++k)
                if (row[k] == Unwritten)
                    row[k] = prior[k];
        }
        return true;
    }

    QImage read(int target)
    {
        if (target < 0 || target >= int(frames.size()) || QvAsync::isCanceled()
            || QvImage::underMemoryPressure())
            return { };
        const auto &snapshot = recent[target % keep];
        if (snapshot.frame != target) {
            const int block = target / span;
            const int start = block * span;
            if (nextFrame > target || nextFrame < start) {
                if (!prepare(block))
                    return { };
                if (block)
                    current = checkpoints[block - 1];
                nextFrame = start;
            }
            if (!apply(current, nextFrame, target + 1, recent.data())) {
                nextFrame = 0;
                return { };
            }
            nextFrame = target + 1;
        }
        const auto *indices = reinterpret_cast<const uchar *>(snapshot.indices.constData());
        QImage image(size, QImage::Format_RGB32);
        if (image.isNull())
            return { };
        const auto *colors = palette.constData();
        auto *out = reinterpret_cast<QRgb *>(image.bits());
        for (size_t k = 0; k < current.size(); ++k)
            out[k] = colors[indices[k]];
        return image;
    }
};
} // namespace

std::function<QImage(int)> QvImage::gifPreviewReader(const QString &path, QSize size, int count)
{
    const auto pixels = ImageDecoding::decodedBytes(size, 1);
    if (!pixels || !*pixels || *pixels > std::numeric_limits<int>::max() - 8 || count < 2)
        return { };
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return { };
    const auto header = file.peek(13);
    if (header.size() != 13 || !header.startsWith("GIF89a") || (uchar(header[10]) & 0x87) != 0x87)
        return { };
    const auto bytes = file.size();
    // Frame offsets are signed ints. Leave room for the final GIF sub-block.
    if (bytes <= 0 || bytes > std::numeric_limits<int>::max() - 256 || count > bytes / 13)
        return { };
    const quint64 base =
            bytes + sizeof(Frame) * count + sizeof(Canvas) * ((count - 1) / PreferredSpan) + MiB;
    // Avoid reading the whole stream if even one canvas, one snapshot
    // and one worker's index plane cannot fit.
    if (base + 4 * *pixels > speculativeHeadroom())
        return { };
    auto gif = std::make_shared<GifPreview>();
    gif->lease = reserveResources(base, false);
    if (!gif->lease)
        return { };
    gif->frames.reserve(count);
    gif->encoded = file.read(bytes);
    gif->size = size;
    if (gif->encoded.size() != bytes || !gif->parse(count) || !gif->plan(base, *pixels))
        return { };
    gif->current.resize(*pixels);
    return [gif](int index) { return gif->read(index); };
}
