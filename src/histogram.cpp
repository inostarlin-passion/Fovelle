#include "histogram.h"
#include <QColorSpace>
#include <QtGui/qrgbafloat.h>
#include <cmath>
#include <numeric>

namespace Histogram {
namespace {
double linear(double s)
{
    return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
}

struct Tables
{
    std::array<double, 65536> decode;
    std::array<double, 255> thresholds;
    std::array<quint8, 65536> lower;

    Tables()
    {
        for (int i = 0; i < 255; ++i)
            thresholds[i] = linear((i + 0.5) / 255);
        int bin = 0;
        for (int i = 0; i <= 65535; ++i) {
            const double value = i / 65535.;
            decode[i] = linear(value);
            while (bin < 255 && thresholds[bin] <= value)
                ++bin;
            lower[i] = bin;
        }
    }

    int luminance(QRgba64 p) const
    {
        const double y =
                (2126 * decode[p.red()] + 7152 * decode[p.green()] + 722 * decode[p.blue()])
                / 10000;
        // The closest thresholds are 1/(255*12.92) apart. A 16-bit interval
        // can cross only one. Compare at full precision before rounding.
        const int bin = lower[int(y * 65535)];
        return bin + (bin < 255 && thresholds[bin] <= y);
    }
};

const Tables &tables()
{
    static const Tables shared;
    return shared;
}

bool normalize(QRgba64 p, QRgba64 &out)
{
    out = p;
    return true;
}

bool normalize(QRgbaFloat32 p, QRgba64 &out)
{
    const auto scale = [](double value) { return quint16(qBound(0., value, 1.) * 65535 + 0.5); };
    if (!std::isfinite(p.red()) || !std::isfinite(p.green()) || !std::isfinite(p.blue())
        || !std::isfinite(p.alpha()))
        return false;
    out = QRgba64::fromRgba64(scale(p.red()), scale(p.green()), scale(p.blue()), scale(p.alpha()));
    return true;
}
} // namespace

bool Result::complete() const
{
    const auto size = description.size;
    if (size.isEmpty() || count + skipped != quint64(size.width()) * size.height())
        return false;
    for (const auto &channel : bins)
        if (std::accumulate(channel.begin(), channel.end(), quint64(0)) != count)
            return false;
    return true;
}

template <class Pixel>
Status Scanner::accumulate(const QImage &block)
{
    const auto &table = tables();
    for (int y = 0; y < block.height(); ++y) {
        if (y % 32 == 0 && stop())
            return Status::Canceled;
        const auto *row = reinterpret_cast<const Pixel *>(block.constScanLine(y));
        for (int x = 0; x < block.width(); ++x) {
            QRgba64 p;
            if (!normalize(row[x], p))
                return Status::ColorError;
            if (!p.alpha()) {
                ++result.skipped;
                continue;
            }
            ++result.bins[Red][(p.red() + 128) / 257];
            ++result.bins[Green][(p.green() + 128) / 257];
            ++result.bins[Blue][(p.blue() + 128) / 257];
            ++result.bins[Luminance][table.luminance(p)];
            ++result.count;
        }
    }
    return Status::Ready;
}

Status Scanner::scanImage(const QImage &image)
{
    if (image.isNull())
        return Status::Failed;
    const QColorSpace srgb(QColorSpace::SRgb);
    const auto space = image.colorSpace();
    if (!space.isValid()) {
        if (image.format() == QImage::Format_CMYK8888)
            return Status::ColorError;
        result.description.assumed = true;
    }
    const bool transform = space.isValid() && space != srgb;
    const bool floating = image.format() >= QImage::Format_RGBX16FPx4
            && image.format() <= QImage::Format_RGBA32FPx4_Premultiplied;
    const auto format = floating ? QImage::Format_RGBA32FPx4 : QImage::Format_RGBA64;
    for (int y = 0; y < image.height();) {
        const int height = qMin(edge, image.height() - y);
        for (int x = 0; x < image.width();) {
            if (stop())
                return Status::Canceled;
            const int width = qMin(edge, image.width() - x);
            QImage block =
                    image.size() == QSize(width, height) ? image : image.copy(x, y, width, height);
            if (block.isNull())
                return Status::Memory;
            if (floating && (transform || block.format() != format)) {
                for (int line = 0; line < height; ++line) {
                    if (line % 32 == 0 && stop())
                        return Status::Canceled;
                    const auto *bytes = block.constScanLine(line);
                    for (int i = 0; i < width * 4; ++i) {
                        const float value = block.depth() == 64
                                ? float(reinterpret_cast<const qfloat16 *>(bytes)[i])
                                : reinterpret_cast<const float *>(bytes)[i];
                        if (!std::isfinite(value))
                            return Status::ColorError;
                    }
                }
            }
            QImage straight = transform ? block.convertedToColorSpace(srgb, format)
                                        : block.convertToFormat(format);
            if (straight.isNull())
                return Status::ColorError;
            const auto status =
                    floating ? accumulate<QRgbaFloat32>(straight) : accumulate<QRgba64>(straight);
            if (status != Status::Ready)
                return status;
            x += width;
        }
        y += height;
    }
    return Status::Ready;
}
} // namespace Histogram
