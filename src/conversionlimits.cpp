#include "conversionlimits.h"
#include <webp/encode.h>

namespace ImageConversion {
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
