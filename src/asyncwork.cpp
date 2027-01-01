#include "asyncwork.h"
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QSettings>
#include <QThread>
#include <QThreadPool>
#include <QElapsedTimer>
#include <cstdlib>
#include <csignal>

namespace {
QThreadPool &pool()
{
    static QThreadPool instance;
    static const bool configured = [] {
        instance.setMaxThreadCount(4);
        return true;
    }();
    Q_UNUSED(configured);
    return instance;
}
// Native background decoders cannot always be interrupted. Keep their execution
// slots separate from foreground image requests, with a fixed global bound.
QThreadPool &foregroundPool()
{
    static QThreadPool instance;
    static const bool configured = [] {
        instance.setMaxThreadCount(2);
        return true;
    }();
    Q_UNUSED(configured);
    return instance;
}
QThreadPool &vectorPool()
{
    struct Pool : QThreadPool
    {
        Pool() { setMaxThreadCount(2); }
    };
    static Pool instance;
    return instance;
}

QThreadPool &comparisonPool()
{
    static QThreadPool instance;
    static const bool configured = [] {
        instance.setMaxThreadCount(1);
        return true;
    }();
    Q_UNUSED(configured);
    return instance;
}

QThreadPool &thumbnailPool(QvAsync::Lane lane)
{
    struct Pool : QThreadPool
    {
        explicit Pool(int concurrency) { setMaxThreadCount(concurrency); }
    };
    static Pool decode(QvAsync::thumbnailDecodeWorkers());
    static Pool metadata(2);
    return lane == QvAsync::Lane::ThumbnailDecode ? decode : metadata;
}

QThreadPool &fileMetadataPool()
{
    struct Pool : QThreadPool
    {
        Pool() { setMaxThreadCount(2); }
    };
    static Pool instance;
    return instance;
}

QThreadPool &histogramPool()
{
    struct Pool : QThreadPool
    {
        Pool() { setMaxThreadCount(1); }
    };
    static Pool instance;
    return instance;
}

QThreadPool &frameExportPool()
{
    struct Pool : QThreadPool
    {
        Pool() { setMaxThreadCount(1); }
    };
    static Pool instance;
    return instance;
}

QThreadPool &conversionPool(QvAsync::Lane lane)
{
    struct Pool : QThreadPool
    {
        Pool() { setMaxThreadCount(1); }
    };
    static Pool preview;
    static Pool estimate;
    static Pool thumbnail;
    if (lane == QvAsync::Lane::ConversionPreview)
        return preview;
    if (lane == QvAsync::Lane::ConversionEstimate)
        return estimate;
    return thumbnail;
}

QThreadPool &threadPool(QvAsync::Lane lane)
{
    switch (lane) {
    case QvAsync::Lane::Foreground:
        return foregroundPool();
    case QvAsync::Lane::Vector:
        return vectorPool();
    case QvAsync::Lane::Comparison:
        return comparisonPool();
    case QvAsync::Lane::ThumbnailDecode:
    case QvAsync::Lane::ThumbnailActivation:
        return thumbnailPool(lane);
    case QvAsync::Lane::FileMetadata:
        return fileMetadataPool();
    case QvAsync::Lane::Histogram:
        return histogramPool();
    case QvAsync::Lane::FrameExport:
        return frameExportPool();
    case QvAsync::Lane::ConversionPreview:
    case QvAsync::Lane::ConversionEstimate:
    case QvAsync::Lane::ConversionThumbnail:
        return conversionPool(lane);
    case QvAsync::Lane::Shared:
        return pool();
    }
    Q_UNREACHABLE();
}

bool waitForPool(QThreadPool &instance, int timeoutMs)
{
    return instance.waitForDone(timeoutMs);
}
std::atomic<bool> stopping{ false };
std::atomic<quint64> deliveryGeneration{ 0 };
QMutex admissionMutex;
QMutex drainMutex;

class PoolExecutor final : public QvAsync::Executor
{
public:
    bool submit(std::function<void()> work, int priority, QvAsync::Lane lane) override
    {
        QMutexLocker lock(&admissionMutex);
        if (stopping.load())
            return false;
        threadPool(lane).start(std::move(work), priority);
        return true;
    }
};
thread_local QvAsync::Ticket currentTicket;
QMutex childrenMutex;
QSet<qint64> children;
} // namespace

int QvAsync::thumbnailDecodeWorkers()
{
    // At most one full row. Leave two cores for interaction and foreground work.
    static const int workers = qBound(3, QThread::idealThreadCount() - 2, 9);
    return workers;
}

void QvAsync::cancel(const Ticket &ticket)
{
    if (ticket)
        ticket->canceled.store(true);
}
QvAsync::Executor &QvAsync::defaultExecutor()
{
    static PoolExecutor executor;
    return executor;
}

std::shared_ptr<QvAsync::CompletionRelay> QvAsync::relayFor(QObject &receiver)
{
    static const int deliveryType = qRegisterMetaType<Delivery>("QvAsync::Delivery");
    Q_UNUSED(deliveryType);
    // This object only emits signals. The receiver owns event dispatch, so
    // the worker can release its last reference to the threadless sender.
    auto relay = std::make_shared<CompletionRelay>();
    relay->moveToThread(nullptr);
    const quint64 generation = deliveryGeneration.load();
    QObject::connect(
            relay.get(), &CompletionRelay::ready, &receiver,
            [generation](const Delivery &delivery) {
                if (!stopping.load() && generation == deliveryGeneration.load())
                    delivery();
            },
            Qt::QueuedConnection);
    return relay;
}

bool QvAsync::schedule(std::function<void()> work, int priority, Lane lane)
{
    return defaultExecutor().submit(std::move(work), priority, lane);
}
QvAsync::Ticket QvAsync::setCurrentTicket(Ticket ticket)
{
    return std::exchange(currentTicket, std::move(ticket));
}
bool QvAsync::isCanceled()
{
    return stopping.load() || (currentTicket && currentTicket->canceled.load());
}
void QvAsync::registerChild(qint64 pid)
{
    QMutexLocker lock(&childrenMutex);
    children.insert(pid);
}
void QvAsync::unregisterChild(qint64 pid)
{
    QMutexLocker lock(&childrenMutex);
    children.remove(pid);
}
namespace {
bool drainPools(int timeoutMs, bool reopen)
{
    QMutexLocker draining(&drainMutex);
    QElapsedTimer elapsed;
    elapsed.start();
    using QvAsync::Lane;
    QThreadPool *const lanes[] = { &pool(),
                                   &foregroundPool(),
                                   &vectorPool(),
                                   &comparisonPool(),
                                   &thumbnailPool(Lane::ThumbnailDecode),
                                   &thumbnailPool(Lane::ThumbnailActivation),
                                   &fileMetadataPool(),
                                   &frameExportPool(),
                                   &histogramPool(),
                                   &conversionPool(Lane::ConversionPreview),
                                   &conversionPool(Lane::ConversionEstimate),
                                   &conversionPool(Lane::ConversionThumbnail) };
    {
        QMutexLocker admission(&admissionMutex);
        stopping.store(true);
        ++deliveryGeneration;
    }
    // Destruct captured values outside the admission lock.
    for (auto *lane : lanes)
        lane->clear();
    const auto remaining = [&] {
        return timeoutMs < 0 ? -1 : qMax(0, timeoutMs - static_cast<int>(elapsed.elapsed()));
    };
    bool complete = true;
    for (auto *lane : lanes)
        complete &= waitForPool(*lane, remaining());
    if (complete && reopen) {
        QMutexLocker admission(&admissionMutex);
        stopping.store(false);
    }
    return complete;
}
} // namespace

bool QvAsync::drain(int timeoutMs)
{
    return drainPools(timeoutMs, true);
}

void QvAsync::finishOrExit(int exitCode, int timeoutMs)
{
    if (drainPools(timeoutMs, false))
        return;
    // No Qt destruction while an uninterruptible native decoder is using Qt.
    // Read-only jobs and journal recovery can be abandoned at this boundary.
    // Windows cancel downloads and the conversion panel finishes publication
    // before teardown reaches this point.
    QSettings().sync();
    {
        QMutexLocker lock(&childrenMutex);
        for (qint64 pid : std::as_const(children))
            ::kill(static_cast<pid_t>(pid), SIGKILL);
    }
    std::_Exit(exitCode);
}
