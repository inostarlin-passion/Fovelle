#include "imagedecoding.h"
#include <limits>
#include <mutex>
#ifdef Q_OS_MACOS
#  include <dispatch/dispatch.h>
#  include <sys/sysctl.h>
#endif

namespace ImageDecoding {
Reader::Reader(const QString &path, Orientation orientation) : reader(path)
{
    reader.setAutoTransform(orientation == Orientation::Metadata);
}

Reader::Reader(QIODevice *device, const QByteArray &format, Orientation orientation)
    : reader(device, format)
{
    reader.setAutoTransform(orientation == Orientation::Metadata);
}

Result Reader::decode()
{
    auto image = reader.read();
    if (!image.isNull())
        return { std::move(image), Error::None, { } };
    Error error = Error::Invalid;
    switch (reader.error()) {
    case QImageReader::FileNotFoundError:
    case QImageReader::DeviceError:
        error = Error::Unreadable;
        break;
    case QImageReader::UnsupportedFormatError:
        error = Error::Unsupported;
        break;
    default:
        break;
    }
    return { { }, error, reader.errorString() };
}

Footprint estimate(QSize size, quint64 bytesPerPixel, quint64 alignment)
{
    if (size == QSize() || size == QSize(0, 0))
        return { SizeState::Unknown, 0 };
    if (size.isEmpty() || bytesPerPixel == 0 || alignment == 0)
        return { SizeState::Invalid, 0 };
    const auto maximum = std::numeric_limits<quint64>::max();
    const auto width = quint64(size.width());
    const auto height = quint64(size.height());
    if (width > maximum / bytesPerPixel)
        return { SizeState::Overflow, 0 };
    const auto row = width * bytesPerPixel;
    const auto padding = (alignment - row % alignment) % alignment;
    if (row > maximum - padding || (row + padding) > maximum / height)
        return { SizeState::Overflow, 0 };
    return { SizeState::Known, (row + padding) * height };
}

std::optional<quint64> decodedBytes(QSize size, quint64 bytesPerPixel)
{
    const auto result = estimate(size, bytesPerPixel);
    return result.state == SizeState::Known ? std::optional(result.bytes) : std::nullopt;
}
} // namespace ImageDecoding

namespace {
constexpr quint64 MiB = 1024 * 1024;
struct ImageBudget
{
    std::mutex mutex;
    quint64 used = 0;
    quint64 limit = 512 * MiB;
    bool pressured = false;

    ImageBudget()
    {
#ifdef Q_OS_MACOS
        quint64 physical = 0;
        size_t length = sizeof(physical);
        if (sysctlbyname("hw.memsize", &physical, &length, nullptr, 0) == 0)
            limit = qBound(256 * MiB, physical / 8, 2048 * MiB);
        const auto source =
                dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                                       DISPATCH_MEMORYPRESSURE_NORMAL | DISPATCH_MEMORYPRESSURE_WARN
                                               | DISPATCH_MEMORYPRESSURE_CRITICAL,
                                       dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
        if (source) {
            dispatch_set_context(source, this);
            dispatch_source_set_event_handler_f(source, [](void *context) {
                auto &budget = *static_cast<ImageBudget *>(context);
                std::lock_guard lock(budget.mutex);
                budget.pressured = !(dispatch_source_get_data(budget.pressureSource)
                                     & DISPATCH_MEMORYPRESSURE_NORMAL);
            });
            pressureSource = source;
            dispatch_resume(source);
        }
#endif
    }

    quint64 headroom(quint64 allowance = 0) const
    {
        const quint64 ceiling = limit + allowance;
        return pressured || used >= ceiling ? 0 : ceiling - used;
    }

    quint64 presentationHeadroom() const { return headroom(limit / 8); }
#ifdef Q_OS_MACOS
    dispatch_source_t pressureSource = nullptr;
#endif
};

ImageBudget &imageBudget()
{
    // Resource leases and the system pressure callback can outlive Qt teardown.
    static auto *budget = new ImageBudget;
    return *budget;
}
} // namespace

QvImage::ResourceReservation QvImage::reserveResources(quint64 bytes, bool visible)
{
    auto &budget = imageBudget();
    std::lock_guard lock(budget.mutex);
    if ((!visible && bytes > budget.headroom())
        || bytes > std::numeric_limits<quint64>::max() - budget.used)
        return { };
    auto lease = std::shared_ptr<ResourceLease>(new ResourceLease(0));
    lease->bytes = bytes;
    budget.used += bytes;
    return lease;
}

QvImage::ResourceReservation QvImage::reservePresentationResources(quint64 bytes)
{
    auto &budget = imageBudget();
    std::lock_guard lock(budget.mutex);
    if (bytes > budget.presentationHeadroom())
        return { };
    auto lease = std::shared_ptr<ResourceLease>(new ResourceLease(0));
    lease->bytes = bytes;
    budget.used += bytes;
    return lease;
}

bool QvImage::ResourceLease::tryResize(quint64 actualBytes)
{
    auto &budget = imageBudget();
    std::lock_guard lock(budget.mutex);
    if (actualBytes > bytes && actualBytes - bytes > budget.headroom())
        return false;
    budget.used = budget.used - bytes + actualBytes;
    bytes = actualBytes;
    return true;
}

void QvImage::ResourceLease::resize(quint64 actualBytes)
{
    auto &budget = imageBudget();
    std::lock_guard lock(budget.mutex);
    budget.used -= bytes;
    bytes = qMin(actualBytes, std::numeric_limits<quint64>::max() - budget.used);
    budget.used += bytes;
}

QvImage::ResourceLease::~ResourceLease()
{
    if (bytes)
        resize(0);
}

quint64 QvImage::speculativeHeadroom()
{
    auto &budget = imageBudget();
    std::lock_guard lock(budget.mutex);
    return budget.headroom();
}

quint64 QvImage::presentationHeadroom()
{
    auto &budget = imageBudget();
    std::lock_guard lock(budget.mutex);
    return budget.presentationHeadroom();
}

bool QvImage::underMemoryPressure()
{
    auto &budget = imageBudget();
    std::lock_guard lock(budget.mutex);
    return budget.pressured;
}
