#include "conversionlimits.h"
#include "imagedecoding.h"
#include <limits>
#include <webp/encode.h>

namespace ImageConversion {
bool representableRaster(QSize size)
{
    const auto bytes = ImageDecoding::decodedBytes(size, sizeof(QRgba64));
    return bytes && *bytes <= quint64(std::numeric_limits<qsizetype>::max());
}

qint64 bmpOutputBytes(QSize size)
{
    const qint64 stride = (qint64(size.width()) * 3 + 3) & ~3LL;
    return 54 + stride * size.height();
}

int encoderSideLimit(const QString &target)
{
    return target == "webp" ? WEBP_MAX_DIMENSION : 0;
}

bool validSize(QSize size, const QString &target)
{
    const int side = encoderSideLimit(target);
    return !size.isEmpty() && (!side || (size.width() <= side && size.height() <= side));
}

} // namespace ImageConversion
