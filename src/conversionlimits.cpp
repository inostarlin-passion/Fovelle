#include "conversionlimits.h"
#include <sys/sysctl.h>
#include <webp/encode.h>

namespace ImageConversion {
int encoderSideLimit(const QString &target)
{
    return target == "webp" ? WEBP_MAX_DIMENSION : 0;
}

qint64 conversionMemoryBudget()
{
    static const qint64 budget = []() -> qint64 {
        quint64 physicalMemory = 0;
        size_t length = sizeof(physicalMemory);
        if (sysctlbyname("hw.memsize", &physicalMemory, &length, nullptr, 0) == 0
            && length == sizeof(physicalMemory) && physicalMemory > 0)
            return physicalMemory / 8;
        return 512LL * 1024 * 1024;
    }();
    return budget;
}

bool validSize(QSize size, const QString &target)
{
    const int side = encoderSideLimit(target);
    return !size.isEmpty() && (!side || (size.width() <= side && size.height() <= side));
}

} // namespace ImageConversion
