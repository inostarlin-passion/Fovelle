#include "qvthumbnailstrip.h"
#include "imagedecoding.h"
#include "fileversion.h"

#include "cocoaimagedecoder.h"
#include "cocoawindow.h"
#include "qvimagecore.h"

#include <QAbstractScrollArea>

#include <QAccessible>
#include <QApplication>
#include <QCache>
#include <QColorSpace>
#include <QCursor>
#include <QElapsedTimer>
#include <QDir>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QHash>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QWheelEvent>
#include <QMutex>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QToolTip>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <QtMath>

#include <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>

namespace {
const auto ScrollRenderEvent = QEvent::Type(QEvent::registerEventType());
constexpr int PreviewRenderIntervalMs = 8;
constexpr int RawScrollIdleMs = 180;
constexpr int MaxImmediateFramePreviewSide = 512;
constexpr quint64 MiB = 1024 * 1024;
constexpr quint64 QuickPreviewBytes = 64 * MiB;
constexpr quint64 PreferredPreviewBytes = 896 * MiB;
constexpr int Gap = 8;
constexpr int Padding = 8;
constexpr int EdgeMargin = 14;
constexpr int CaptionHeight = 18;

QRectF itemRect(const QVThumbnailStrip::Cell &cell)
{
    return cell.rect.adjusted(0, 0, 0, CaptionHeight);
}
constexpr int UnphasedWheelInterval = 150;
constexpr int InputSequenceIdleMs = 1000;
constexpr int WheelMomentumIdleMs = 350;
constexpr qreal WheelAxisDistance = 0.03;
constexpr qreal WheelReversalDistance = 0.08;

using PreviewStatus = QVThumbnailStrip::PreviewStatus;

struct Preview
{
    QByteArray version;
    QImage image;
    PreviewStatus status = PreviewStatus::Failed;
    bool needsSlowDecode = false;
    bool rawDeferred = false;
    bool currentProxy = false;
    bool speculative = false;
    QvImage::ResourceReservation resources;
};

struct PreviewSource
{
    QByteArray version;
    QVImageCore::ThumbnailSource snapshot;
};

struct PreviewCache
{
    QMutex mutex;
    QCache<QString, Preview> entries{ QVThumbnailStrip::PreviewCacheBytes };
};

QImage readQtPreview(const QString &path, const QSize &size, quint64 workingBudget)
{
    ImageDecoding::Reader decoder(path);
    auto &reader = decoder.qtReader();
    if (!reader.canRead())
        return { };

    const auto format = reader.format();
    // SVG needs the same CSS, color and background processing as the main view.
    if (format == "svg" || format == "svgz")
        return { };
    const QSize source = reader.size();
    const auto footprint = ImageDecoding::estimate(source, 16, 64);
    if (footprint.state != ImageDecoding::SizeState::Known || QvAsync::isCanceled()
        || footprint.bytes > workingBudget)
        return { };

    const bool rotated = reader.transformation().testFlag(QImageIOHandler::TransformationRotate90);
    const QSize bounds = rotated ? size.transposed() : size;
    if (reader.supportsOption(QImageIOHandler::ScaledSize))
        reader.setScaledSize(source.scaled(bounds, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    return decoder.decode().image;
}

bool isQuickThumbnail(const QString &path, qint64 fileBytes)
{
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "svg" && fileBytes <= MiB)
        return true;
    if ((suffix == "jpg" || suffix == "jpeg") && fileBytes <= 8 * MiB)
        return true; // Image I/O has a bounded, subsampled JPEG decode.
    if (suffix != "png" || fileBytes > 8 * MiB)
        return false;
    ImageDecoding::Reader decoder(path, ImageDecoding::Orientation::Encoded);
    return ImageDecoding::decodedBytes(decoder.size(), 16).value_or(QuickPreviewBytes + 1)
            <= QuickPreviewBytes;
}

QImage preparePreviewImage(QImage image, const QSize &size)
{
    if (image.width() > size.width() || image.height() > size.height())
        image = image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (!image.colorSpace().isValid())
        image.setColorSpace(QColorSpace::SRgb);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (image.colorSpace() != QColorSpace(QColorSpace::SRgb)) {
        auto converted =
                image.convertedToColorSpace(QColorSpace::SRgb, QImage::Format_ARGB32_Premultiplied);
        if (!converted.isNull())
            return converted;
    }
#endif
    image.convertToColorSpace(QColorSpace::SRgb);
    return image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

bool hasProxyFormat(const QString &path)
{
    const auto suffix = QFileInfo(path).suffix().toLower();
    return suffix == "jpg" || suffix == "jpeg" || suffix == "heic" || suffix == "tif"
            || suffix == "tiff" || suffix == "psd";
}

enum class PreviewMode { Normal, Scrolling, Burst, Warm };

Preview readPreview(const QString &path, const QSize &size, PreviewCache &cache, bool slow,
                    const PreviewSource &source, PreviewMode mode = PreviewMode::Normal)
{
    const bool warm = mode == PreviewMode::Warm;
    const bool proxyOnly = warm || mode == PreviewMode::Burst;
    if (QvAsync::isCanceled())
        return { };
    if (proxyOnly && QFileInfo(path).isSymLink())
        return { };
    const auto file = QvFile::stamp(path);
    if (file.version.isEmpty() || (proxyOnly && (file.bytes <= 0 || file.bytes > 32 * MiB)))
        return { };
    const QString key = path + QLatin1Char('\n') + QString::fromLatin1(file.version)
            + QLatin1Char('\n') + QString::number(size.width()) + QLatin1Char('x')
            + QString::number(size.height());
    {
        QMutexLocker lock(&cache.mutex);
        if (QvImage::underMemoryPressure())
            cache.entries.clear();
        else if (auto *entry = cache.entries.object(key)) {
            // A speculative proxy must not displace the current image's resident pixels.
            if (!entry->speculative || source.snapshot.image.isNull()
                || source.version != file.version) {
                if (!warm)
                    entry->speculative = false;
                return *entry;
            }
        }
    }

    Preview result;
    result.version = file.version;
    result.speculative = warm;
    if (source.version == file.version && !source.snapshot.image.isNull()) {
        const auto bytes = ImageDecoding::estimate(size, 32, 4).bytes;
        result.resources = QvImage::reserveResources(bytes * 2, true);
        if (result.resources)
            result.image = preparePreviewImage(source.snapshot.image, size);
        if (QvAsync::isCanceled() || QVImageLoader::fileVersion(path) != file.version)
            return { };
        if (!result.image.isNull()) {
            result.resources->resize(quint64(result.image.sizeInBytes()) * 2);
            result.status = PreviewStatus::Ready;
            result.currentProxy = true;
            return result;
        }
        result.resources.reset();
    }
    if (!QVCocoaFunctions::thumbnailMayReadContent(path))
        return result;
    const auto suffix = QFileInfo(path).suffix().toLower();
    const bool tryProxyFirst =
            suffix == "tif" || suffix == "tiff" || suffix == "psd" || suffix == "psb";
    if (!proxyOnly && !slow && !tryProxyFirst && file.bytes > 0
        && !isQuickThumbnail(path, file.bytes)) {
        result.needsSlowDecode = true;
        return result;
    }
    QFile readable(path);
    if (!readable.open(QIODevice::ReadOnly))
        return result;
    readable.close();

    const bool svg = suffix == "svg" || suffix == "svgz";
    const int edge = qMax(size.width(), size.height());
    bool limited = false, allowQtFallback = true;
    if (!svg) {
        const auto headroom = QvImage::speculativeHeadroom();
        const auto available = slow ? qMin(headroom / 2, PreferredPreviewBytes)
                                    : qMin(headroom / 3, QuickPreviewBytes);
        // Visible cells have a bounded working allowance even when the displayed
        // image consumes the entire speculative budget. The queue limits how many
        // workers can use this allowance at once.
        const auto allowance = slow ? 128 * MiB : QuickPreviewBytes;
        auto budget = available;
        if (budget >= allowance)
            result.resources = QvImage::reserveResources(budget, false);
        // Speculation must never borrow the visible allowance.
        if (proxyOnly && !result.resources)
            return { };
        if (!result.resources) {
            budget = allowance;
            result.resources = QvImage::reserveResources(budget, true);
            if (!result.resources) {
                result.status = PreviewStatus::Limited;
                return result;
            }
        }

        if (file.bytes > 0 && !QvAsync::isCanceled()) {
            // ImageIO's embedded and subsampled rendition keeps the source color
            // profile and applies its orientation before scaling.
            // Keep the full TIFF/PSD decoder on the slow lane. A usable embedded
            // preview needs neither its queue slot nor its peak reservation.
            if (!slow || !tryProxyFirst)
                result.image = QVCocoaFunctions::readImageProxy(path, edge, budget);
            if (proxyOnly && (result.image.isNull() || QvImage::underMemoryPressure()))
                return { }; // Never fall through to a full or alternate decoder.
            if (!slow && tryProxyFirst && result.image.isNull()) {
                result.needsSlowDecode = true;
                return result;
            }
            if (result.image.isNull() && !QvAsync::isCanceled()) {
                auto *deferred = mode == PreviewMode::Scrolling ? &result.rawDeferred : nullptr;
                result.image = QVCocoaFunctions::readThumbnail(
                        path, edge, file.bytes, allowQtFallback, limited, budget, deferred);
            }
            if (result.image.isNull() && allowQtFallback && !QvAsync::isCanceled())
                result.image = readQtPreview(path, size, budget);
        }
    }

    if (proxyOnly && result.image.isNull())
        return { };
    if (!result.rawDeferred && result.image.isNull() && file.bytes > 0 && !QvAsync::isCanceled()) {
        if (!slow && !svg) {
            result.needsSlowDecode = true;
            return result;
        }
        // The full decoder manages its own peak reservation. This also covers
        // readers whose metadata has no usable size, or whose scaled read fails.
        result.resources.reset();
        auto fallback = QVImageLoader::readThumbnailFallback(path, edge);
        if (fallback.deferredByBudget) {
            result.status = PreviewStatus::Limited;
            return result;
        }
        result.resources = std::move(fallback.resources);
        result.image = std::move(fallback.image);
        if (result.image.isNull() && limited) {
            result.status = PreviewStatus::Limited;
            return result;
        }
        if (result.image.isNull() && !fallback.errorData)
            return result;
    }

    if (QvAsync::isCanceled() || QVImageLoader::fileVersion(path) != file.version)
        return { };
    auto &image = result.image;
    result.status = PreviewStatus::Unavailable;
    if (!image.isNull()) {
        image = preparePreviewImage(std::move(image), size);
        result.status = image.isNull() ? PreviewStatus::Failed : PreviewStatus::Ready;
    }
    if (result.resources)
        result.resources->resize(quint64(image.sizeInBytes()) * 2);
    // Never cache a camera preview as a developed result, or a missing
    // embedded preview as a permanent failure.
    if (result.rawDeferred) {
        result.status = PreviewStatus::Loading;
        return result;
    }
    if (result.status == PreviewStatus::Ready || result.status == PreviewStatus::Unavailable) {
        QMutexLocker lock(&cache.mutex);
        if (warm
            && (QvAsync::isCanceled() || result.status != PreviewStatus::Ready
                || cache.entries.contains(key) || QvImage::underMemoryPressure()))
            return { };
        cache.entries.insert(key, new Preview(result), qMax<qsizetype>(256, image.sizeInBytes()));
    }
    return result;
}

class PreviewQueue : public QObject
{
public:
    PreviewQueue() : QObject(qApp)
    {
        elapsed.start();
        retryTimer.setSingleShot(true);
        connect(&retryTimer, &QTimer::timeout, this, [this] { start(); });

        // Queued jobs can be discarded before entering a pool thread. Every
        // accepted reservation must release its slot even in that case.
        qRegisterMetaType<QvAsync::Delivery>();
        relay->moveToThread(nullptr);
        connect(
                relay.get(), &QvAsync::CompletionRelay::ready, this,
                [](const QvAsync::Delivery &delivery) { delivery(); }, Qt::QueuedConnection);
    }

    using Callback = std::function<void(const Preview &)>;

    // Only a cache producer. No widget writes or visible-subscriber callbacks.
    void warmProxies(QVThumbnailStrip *owner, const QStringList &paths, QSize size)
    {
        if (paths.isEmpty() || !jobs.isEmpty() || (warmTicket && !warmTicket->canceled.load()))
            return;
        warmOwner = owner;
        warmTicket = QvAsync::run(
                *owner,
                [paths, size, cache = cache] {
                    try {
                        for (const auto &path : paths) {
                            if (QvAsync::isCanceled() || QvImage::speculativeHeadroom() < 512 * MiB)
                                break;
                            readPreview(path, size, *cache, false, { }, PreviewMode::Warm);
                        }
                    } catch (const std::bad_alloc &) {
                        // Optional work is dropped without retry.
                    }
                    return true;
                },
                [this](bool) { warmTicket.reset(); }, -100, QvAsync::Lane::ThumbnailDecode);
    }

    bool warming(QVThumbnailStrip *owner) const { return warmTicket && warmOwner == owner; }

    void cancelWarm(QVThumbnailStrip *owner = nullptr)
    {
        if (!owner || owner == warmOwner) {
            QvAsync::cancel(warmTicket);
            warmTicket.reset();
            warmOwner = nullptr;
        }
    }

    PreviewStatus request(QVThumbnailStrip *owner, const QString &path, const QSize &size,
                          quint64 generation, int priority, PreviewSource source, Callback callback)
    {
        cancelWarm();
        for (auto &job : jobs) {
            if (job.path == path && job.size == size && !job.ticket->canceled.load()) {
                if (!job.running && !source.snapshot.image.isNull())
                    job.source = std::move(source);
                job.subscribers.insert(owner, { generation, priority, std::move(callback) });
                return job.status;
            }
        }
        jobs.append({ ++nextId,
                      path,
                      size,
                      { { owner, { generation, priority, std::move(callback) } } },
                      std::make_shared<QvAsync::State>(),
                      std::move(source) });
        return PreviewStatus::Queued;
    }

    void retain(QVThumbnailStrip *owner, quint64 generation)
    {
        for (auto &job : jobs) {
            const auto it = job.subscribers.find(owner);
            if (it != job.subscribers.end() && it->generation != generation)
                job.subscribers.erase(it);
        }
        prune();
        start();
    }

    void scrolling(QVThumbnailStrip *owner)
    {
        // A pending timer rechecks this deadline. No timer restart per pixel.
        scrollUntil.insert(owner, elapsed.elapsed() + RawScrollIdleMs);
    }

    void unsubscribe(QVThumbnailStrip *owner)
    {
        scrollUntil.remove(owner);
        cancelWarm(owner);
        for (auto &job : jobs)
            job.subscribers.remove(owner);
        prune();
        start();
    }

    void invalidate(const QSet<QString> &paths)
    {
        QList<Job> replacements;
        for (auto &job : jobs) {
            if (paths.contains(job.path) && !job.subscribers.isEmpty()) {
                replacements.append({ ++nextId,
                                      job.path,
                                      job.size,
                                      std::move(job.subscribers),
                                      std::make_shared<QvAsync::State>(),
                                      { } });
                job.subscribers.clear();
            }
        }
        prune();
        jobs.append(std::move(replacements));
    }

private:
    struct Subscription
    {
        quint64 generation;
        int priority;
        Callback callback;
    };

    struct Job
    {
        quint64 id;
        QString path;
        QSize size;
        QHash<QVThumbnailStrip *, Subscription> subscribers;
        QvAsync::Ticket ticket;
        PreviewSource source;
        bool slow = false;
        bool running = false;
        PreviewStatus status = PreviewStatus::Queued;
        qint64 retryAt = 0;
        int attempts = 0;
        bool triedBurst = false;
        bool awaitingDevelopment = false;
    };

    // Jobs can be shared. A stationary subscriber must not wait for
    // another window to finish scrolling.
    qint64 earliestIdle(const Job &job) const
    {
        qint64 deadline = std::numeric_limits<qint64>::max();
        for (auto it = job.subscribers.cbegin(); it != job.subscribers.cend(); ++it)
            deadline = qMin(deadline, scrollUntil.value(it.key()));
        return deadline;
    }

    qint64 readyAt(const Job &job) const
    {
        return job.awaitingDevelopment ? earliestIdle(job) : job.retryAt;
    }

    void prune()
    {
        for (auto &job : jobs) {
            if (job.subscribers.isEmpty())
                QvAsync::cancel(job.ticket);
        }
        jobs.erase(std::remove_if(jobs.begin(), jobs.end(),
                                  [](const Job &job) {
                                      return !job.running && job.subscribers.isEmpty();
                                  }),
                   jobs.end());
    }

    void start()
    {
        if (QvAsync::isCanceled())
            return;
        // Use a lower bound from before dispatch so a deadline crossed
        // during dispatch still gets a wake-up.
        const auto now = elapsed.elapsed();
        // Give waiting slow jobs priority after one quick job. Let quick jobs
        // fill the pool when no slow work is ready.
        while (fastRunning + slowRunning < 3) {
            if (fastRunning == 0 && start(false))
                continue;
            if (slowRunning < 2 && start(true))
                continue;
            if (!start(false))
                break;
        }

        // Only a fresh row of bounded proxies can borrow more workers. Never
        // queue a full decoder, block a waiting slow job or borrow its budget.
        if (fastRunning == 3 && !burstRunning && !slowRunning && jobs.size() > 3
            && QvImage::speculativeHeadroom() >= 1024 * MiB
            && std::none_of(jobs.cbegin(), jobs.cend(), [](const Job &job) { return job.slow; })) {
            while (fastRunning < QvAsync::thumbnailDecodeWorkers()) {
                if (!start(false))
                    break;
            }
        }

        qint64 nextRetry = 0;
        for (const auto &job : std::as_const(jobs)) {
            if (job.running || job.subscribers.isEmpty())
                continue;
            const auto deadline = readyAt(job);
            if (deadline > now && (!nextRetry || deadline < nextRetry))
                nextRetry = deadline;
        }
        if (nextRetry)
            retryTimer.start(qMax(0, int(nextRetry - elapsed.elapsed())));
        else
            retryTimer.stop();
    }

    bool start(bool slow)
    {
        const bool extra = fastRunning >= 3;
        auto job = jobs.end();
        int priority = std::numeric_limits<int>::max();
        const auto now = elapsed.elapsed();
        for (auto it = jobs.begin(); it != jobs.end(); ++it) {
            if (it->running || it->slow != slow || readyAt(*it) > now)
                continue;
            if (extra
                && (it->triedBurst || !it->source.snapshot.image.isNull()
                    || !hasProxyFormat(it->path)))
                continue;
            for (const auto &subscriber : std::as_const(it->subscribers)) {
                if (subscriber.priority < priority) {
                    priority = subscriber.priority;
                    job = it;
                }
            }
        }
        if (job == jobs.end())
            return false;

        ++(slow ? slowRunning : fastRunning);
        if (extra)
            ++burstRunning;
        job->running = true;
        job->awaitingDevelopment = false;
        job->triedBurst |= extra;
        const auto id = job->id;
        const auto mode = extra            ? PreviewMode::Burst
                : earliestIdle(*job) > now ? PreviewMode::Scrolling
                                           : PreviewMode::Normal;
        auto completion = std::shared_ptr<Preview>(
                new Preview, [this, id, slow, extra, relay = relay](Preview *p) {
                    std::unique_ptr<Preview> result(p);
                    emit relay->ready([this, id, preview = std::move(*result), slow, extra] {
                        complete(id, preview, slow, extra);
                    });
                });
        return QvAsync::schedule(
                [this, relay = relay, id, path = job->path, size = job->size, ticket = job->ticket,
                 source = std::exchange(job->source, { }), cache = cache, slow, mode, completion] {
                    const auto previous = QvAsync::setCurrentTicket(ticket);
                    const auto restore = qScopeGuard([&] { QvAsync::setCurrentTicket(previous); });
                    if (QvAsync::isCanceled())
                        return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
                    // A visible thumbnail is on the interaction path. Restore
                    // the pool thread's default before idle prefetch can run.
                    auto *thread = QThread::currentThread();
                    const auto previousLevel = thread->serviceLevel();
                    thread->setServiceLevel(QThread::QualityOfService::High);
                    const auto restoreLevel =
                            qScopeGuard([&] { thread->setServiceLevel(previousLevel); });
#endif
                    emit relay->ready([this, id] { started(id); });
                    try {
                        *completion = readPreview(path, size, *cache, slow, source, mode);
                    } catch (const std::bad_alloc &) {
                        completion->status = PreviewStatus::Limited;
                    }
                },
                -priority, QvAsync::Lane::ThumbnailDecode);
    }

    auto find(quint64 id)
    {
        return std::find_if(jobs.begin(), jobs.end(),
                            [id](const Job &job) { return job.id == id; });
    }

    static void deliver(const QHash<QVThumbnailStrip *, Subscription> &subscribers,
                        const Preview &preview)
    {
        QList<QPair<QPointer<QVThumbnailStrip>, Callback>> deliveries;
        for (auto it = subscribers.cbegin(); it != subscribers.cend(); ++it)
            deliveries.append({ it.key(), it->callback });
        for (const auto &[owner, callback] : deliveries) {
            if (owner)
                callback(preview);
        }
    }

    void started(quint64 id)
    {
        const auto job = find(id);
        if (job == jobs.end() || job->ticket->canceled.load())
            return;
        job->status = PreviewStatus::Loading;
        Preview progress;
        progress.status = PreviewStatus::Loading;
        deliver(job->subscribers, progress);
    }

    void complete(quint64 id, const Preview &preview, bool slow, bool extra)
    {
        --(slow ? slowRunning : fastRunning);
        if (extra)
            --burstRunning;
        const auto job = find(id);
        if (job == jobs.end()) {
            start();
            return;
        }

        const bool canceled = job->ticket->canceled.load();
        const bool terminal = preview.status == PreviewStatus::Ready
                || preview.status == PreviewStatus::Unavailable;
        QHash<QVThumbnailStrip *, Subscription> subscribers;
        if (canceled || terminal) {
            if (!canceled)
                subscribers = std::move(job->subscribers);
            jobs.erase(job);
        } else if (preview.rawDeferred) {
            // Keep the subscription, not a worker or a peak reservation.
            // retain() prunes it if the cell leaves before the idle retry.
            job->running = false;
            job->slow = true;
            job->awaitingDevelopment = true;
            job->status = PreviewStatus::Loading;
            subscribers = job->subscribers;
        } else if (extra) {
            // A rejected burst has not attempted the normal decoder yet.
            job->running = false;
        } else {
            job->running = false;
            // All retries use the bounded lane. Transient results keep their
            // demand and back off without keeping a decode slot occupied.
            job->slow = true;
            if (!preview.needsSlowDecode) {
                job->status = preview.status;
                job->retryAt = elapsed.elapsed() + (250 << qMin(job->attempts, 4));
                job->attempts = qMin(job->attempts + 1, 4);
                subscribers = job->subscribers;
            }
        }
        start();
        if (!QvAsync::isCanceled())
            deliver(subscribers, preview);
    }

    QvAsync::Ticket warmTicket;
    QPointer<QVThumbnailStrip> warmOwner;
    QList<Job> jobs;
    QHash<QVThumbnailStrip *, qint64> scrollUntil;
    QElapsedTimer elapsed;
    QTimer retryTimer;
    std::shared_ptr<PreviewCache> cache = std::make_shared<PreviewCache>();
    std::shared_ptr<QvAsync::CompletionRelay> relay = std::make_shared<QvAsync::CompletionRelay>();
    quint64 nextId = 0;
    int fastRunning = 0;
    int burstRunning = 0;
    int slowRunning = 0;
};

PreviewQueue &previewQueue()
{
    static QPointer<PreviewQueue> queue;
    if (!queue)
        queue = new PreviewQueue;
    return *queue;
}

class ThumbnailAccessibleButton : public QPushButton
{
public:
    explicit ThumbnailAccessibleButton(QWidget *parent) : QPushButton(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
    }

    QString path;
    QString root;
    int index = -1;
    qsizetype listingSize = -1;
    int current = -1;
    std::optional<PreviewStatus> status;

protected:
    void paintEvent(QPaintEvent *) override { }
};
} // namespace

class ThumbnailWatch
{
public:
    explicit ThumbnailWatch(std::function<void(bool, const QSet<QString> &, bool)> callback)
        : callback(std::move(callback))
    {
    }

    ~ThumbnailWatch() { stop(); }
    bool isActive() const { return stream != nullptr; }

    bool observe(const QString &path, const QString &physicalRoot, bool recurse)
    {
        recursive = recurse;
        // FSEvents reports the physical directory resolved by the worker.
        const auto prefix = physicalRoot.isEmpty() || physicalRoot.endsWith(QLatin1Char('/'))
                ? physicalRoot
                : physicalRoot + QLatin1Char('/');
        if (path == root && prefix == physicalPrefix)
            return false;
        stop();
        root = path;
        physicalPrefix = prefix;
        if (physicalRoot.isEmpty())
            return false;

        const auto directory = physicalRoot.toCFString();
        const void *directories[] = { directory };
        const auto paths = CFArrayCreate(nullptr, directories, 1, &kCFTypeArrayCallBacks);
        FSEventStreamContext context{ 0, this, nullptr, nullptr, nullptr };
        stream = FSEventStreamCreate(nullptr, &ThumbnailWatch::dispatch, &context, paths,
                                     kFSEventStreamEventIdSinceNow, 0.08,
                                     kFSEventStreamCreateFlagFileEvents
                                             | kFSEventStreamCreateFlagWatchRoot
                                             | kFSEventStreamCreateFlagNoDefer);
        CFRelease(paths);
        CFRelease(directory);
        if (stream) {
            FSEventStreamSetDispatchQueue(stream, dispatch_get_main_queue());
            if (!FSEventStreamStart(stream))
                stop();
        }
        return stream != nullptr;
    }

private:
    void stop()
    {
        if (!stream)
            return;
        FSEventStreamStop(stream);
        FSEventStreamInvalidate(stream);
        FSEventStreamRelease(stream);
        stream = nullptr;
    }

    static void dispatch(ConstFSEventStreamRef, void *context, size_t count, void *eventPaths,
                         const FSEventStreamEventFlags flags[], const FSEventStreamEventId[])
    {
        auto &watch = *static_cast<ThumbnailWatch *>(context);
        const auto paths = static_cast<char **>(eventPaths);
        bool rescan = false;
        bool all = false;
        QSet<QString> changed;
        for (size_t i = 0; i < count; ++i) {
            const auto flag = flags[i];
            if (flag
                & (kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagRootChanged)) {
                rescan = true;
                all = true;
                continue;
            }
            const QString path = QFile::decodeName(paths[i]);
            if (!path.startsWith(watch.physicalPrefix))
                continue;
            const auto relative = QStringView(path).mid(watch.physicalPrefix.size());
            if (!watch.recursive && relative.contains(QLatin1Char('/')))
                continue;
            if (flag
                & (kFSEventStreamEventFlagItemCreated | kFSEventStreamEventFlagItemRemoved
                   | kFSEventStreamEventFlagItemRenamed)) {
                rescan = true;
                if ((flag & kFSEventStreamEventFlagItemIsDir)
                    || (watch.recursive && (flag & kFSEventStreamEventFlagItemIsSymlink))
                    || relative == QStringLiteral("qv-recurse.txt"))
                    all = true;
            }
            if (flag
                & (kFSEventStreamEventFlagItemCreated | kFSEventStreamEventFlagItemRemoved
                   | kFSEventStreamEventFlagItemRenamed | kFSEventStreamEventFlagItemModified
                   | kFSEventStreamEventFlagItemInodeMetaMod | kFSEventStreamEventFlagItemXattrMod))
                changed.insert(QDir(watch.root)
                                       .filePath(relative.toString())
                                       .normalized(QString::NormalizationForm_C));
        }
        if (rescan || !changed.isEmpty())
            watch.callback(rescan, changed, all);
    }

    std::function<void(bool, const QSet<QString> &, bool)> callback;
    QString root;
    QString physicalPrefix;
    FSEventStreamRef stream = nullptr;
    bool recursive = false;
};

QList<QVThumbnailStrip::Cell> QVThumbnailStrip::layout(const QRectF &viewport, const int count,
                                                       const int current, const bool loop,
                                                       const bool atTop)
{
    if (count < 2 || current < 0 || current >= count || viewport.height() < 160)
        return { };

    const int maxRadius = qMin(4, count - 1);
    for (const QSize size : { QSize(144, 104), QSize(112, 80) }) {
        for (int radius = maxRadius; radius >= 1; --radius) {
            const int slotCount = 2 * radius + 1;
            if (slotCount * size.width() + 2 * radius * Gap + 2 * Padding + 24 > viewport.width())
                continue;

            QList<Cell> cells;
            const qreal pitch = size.width() + Gap;
            const qreal y = atTop
                    ? viewport.top() + EdgeMargin + Padding
                    : viewport.bottom() - EdgeMargin - Padding - size.height() - CaptionHeight;
            for (int offset = -radius; offset <= radius; ++offset) {
                const qreal x = viewport.center().x() + pitch * offset - size.width() / 2.0;
                cells.append({ QRectF(QPointF(x, y), size) });
            }
            cells[radius].index = current;
            QSet<int> used{ current };
            for (int distance = 1; distance <= radius; ++distance) {
                for (int offset : { distance, -distance }) {
                    int index = current + offset;
                    if (loop)
                        index = (index % count + count) % count;
                    if (index >= 0 && index < count && !used.contains(index)) {
                        used.insert(index);
                        cells[radius + offset].index = index;
                    }
                }
            }
            return cells;
        }
    }
    return { };
}

QVThumbnailStrip::QVThumbnailStrip(QWidget &owner, QAbstractScrollArea &scrollArea,
                                   QVImageCore &core, ThumbnailPresentation &imagePresentation,
                                   std::function<int()> viewportObscuredHeight, Contents contents)
    : QWidget(scrollArea.viewport()),
      window(&owner),
      view(&scrollArea),
      imageCore(core),
      presentation(imagePresentation),
      obscuredHeight(std::move(viewportObscuredHeight)),
      frameStrip(contents == Contents::Frames)
{
    setObjectName(frameStrip ? QStringLiteral("frameThumbnailStrip")
                             : QStringLiteral("thumbnailStrip"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setAccessibleName(frameStrip ? tr("Frame Thumbnails") : tr("Thumbnails"));
    setFocusPolicy(Qt::NoFocus);
    hide();
    lastPointer = view->viewport()->mapFromGlobal(QCursor::pos());
    qApp->installEventFilter(this);
    if (!frameStrip) {
        watch = std::make_unique<ThumbnailWatch>(
                [this](bool rescan, const QSet<QString> &paths, bool all) {
                    filesChanged(rescan, paths, all);
                });
    }
    directoryChangeTimer.setSingleShot(true);
    directoryChangeTimer.setInterval(100);
    connect(&directoryChangeTimer, &QTimer::timeout, this, [this] {
        if (!imageCore.checkThumbnailListing(fullListingCheck ? QSet<QString>() : listingChanges)) {
            directoryChangeTimer.start();
            return;
        }
        fullListingCheck = false;
        listingChanges.clear();
    });
    previewRenderTimer.setSingleShot(true);
    previewRenderTimer.setTimerType(Qt::PreciseTimer);
    connect(&previewRenderTimer, &QTimer::timeout, this, [this] {
        if (targetOpacity > 0)
            updateRendering(true, pendingPreviewDamage);
    });
    for (auto *timer : { &enterTimer, &leaveTimer, &gestureTimer, &validationTimer,
                         &wheelSequenceTimer, &nativeSequenceTimer })
        timer->setSingleShot(true);

    connect(&enterTimer, &QTimer::timeout, this, [this] {
        if (!blocked() && !peerBlocksHover() && hoverEnabled && !suppressHoverUntilExit
            && inHoverBand(usableViewport(), lastPointer)) {
            if (!frameStrip)
                imageCore.refreshThumbnailListing();
            if (available())
                animateTo(true);
        }
    });
    connect(&leaveTimer, &QTimer::timeout, this, [this] { animateTo(false); });
    connect(&gestureTimer, &QTimer::timeout, this, [this] {
        if (focusRequested)
            focusStrip();
        else
            updatePointer(lastPointer, true);
    });
    connect(&validationTimer, &QTimer::timeout, this, [this] {
        cancelActivation();
        emit messageRequested(tr("Could not verify the image. Try again."));
    });
    connect(&fade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        opacityValue = value.toReal();
        updateRendering(false);
    });
    connect(&fade, &QVariantAnimation::finished, this, [this] {
        if (targetOpacity == 0)
            hideImmediately();
    });

    connect(&wheelSequenceTimer, &QTimer::timeout, this, [this] {
        if (wheelOwner == ScrollOwner::Strip && peer) {
            wheelOwner = ScrollOwner::ExpiredStrip;
            retryPeerHover();
        } else {
            wheelOwner = ScrollOwner::None;
        }
    });
    connect(&nativeSequenceTimer, &QTimer::timeout, this, [this] {
        if (nativeGestureOwner == ScrollOwner::Strip) {
            nativeGestureOwner = ScrollOwner::ExpiredStrip;
            retryPeerHover();
        }
    });
    selectionFade.setDuration(180);
    selectionFade.setEasingCurve(QEasingCurve::InOutQuad);
    selectionFade.setStartValue(0.0);
    selectionFade.setEndValue(1.0);
    connect(&selectionFade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        selectionProgress = value.toReal();
        updateSelectionRendering();
    });
    connect(&selectionFade, &QVariantAnimation::finished, this,
            &QVThumbnailStrip::finishTransition);

    if (frameStrip) {
        // Debounce scrubbing and key repeat. While paused, only scale
        // already resident neighbors, never open a speculative reader.
        pausedPreviewTimer.setSingleShot(true);
        pausedPreviewTimer.setInterval(180);
        connect(&pausedPreviewTimer, &QTimer::timeout, this, [this] {
            if (isHidden() && imageCore.getLoadedMovie().state() == QVMovie::Paused
                && !framePreviewTicket && available() && QvImage::speculativeHeadroom())
                requestFramePreviews(true);
        });
        connect(&imageCore, &QVImageCore::fileChanging, this, [this] {
            pausedPreviewTimer.stop();
            QvAsync::cancel(framePreviewTicket);
            framePreviewTicket.reset();
            framePreviews.clear();
            resumePlayback = false;
            hideImmediately(true);
        });
        const auto &movie = imageCore.getLoadedMovie();
        connect(&movie, &QVMovie::frameChanged, this, [this](int index) {
            if (isHidden() && imageCore.getLoadedMovie().state() == QVMovie::Paused)
                pausedPreviewTimer.start();
            if (isHidden() || index == currentIndex)
                return;
            resumePlayback = false;
            if (targetOpacity > 0) {
                browsePosition = index;
                refresh();
            }
        });
        connect(&movie, &QVMovie::stateChanged, this, [this](QVMovie::MovieState state) {
            if (isHidden() && state == QVMovie::Paused)
                pausedPreviewTimer.start();
            if (!isHidden() && state == QVMovie::Running) {
                resumePlayback = false;
                suppressHoverUntilExit = true;
                hideImmediately();
            }
        });
        return;
    }

    warmTimer.setSingleShot(true);
    connect(&warmTimer, &QTimer::timeout, this, &QVThumbnailStrip::warmNeighbors);
    connect(&imageCore, &QVImageCore::fileChanging, this, &QVThumbnailStrip::stopWarming);
    connect(&imageCore, &QVImageCore::viewportMoving, this, [this] {
        if (!warmTimer.isActive() && !previewQueue().warming(this))
            return;
        stopWarming();
        warmTimer.start(300);
    });
    connect(&imageCore, &QVImageCore::thumbnailListingChanged, this, &QVThumbnailStrip::refresh);
    connect(&imageCore, &QVImageCore::folderInfoChanged, this, &QVThumbnailStrip::refresh);
    connect(&imageCore, &QVImageCore::imageRequestStarted, this, [this] {
        stopWarming();
        cancelActivation();
        updateRendering(true);
    });
    connect(&imageCore, &QVImageCore::thumbnailOpenVerified, &validationTimer, &QTimer::stop);
    connect(&imageCore, &QVImageCore::thumbnailOpenRejected, this, [this](bool unavailable) {
        const auto path = waitingPath;
        cancelActivation();
        if (unavailable) {
            emit messageRequested(tr("The image is no longer available."));
            imageCore.markFolderInfoDirty();
        } else {
            emit messageRequested(tr("The image changed. Choose it again."));
            if (!path.isEmpty())
                filesChanged(false, { path.normalized(QString::NormalizationForm_C) });
        }
    });
}

QVThumbnailStrip::~QVThumbnailStrip()
{
    if (frameStrip)
        QvAsync::cancel(framePreviewTicket);
    else {
        imageCore.cancelThumbnailValidation();
        previewQueue().unsubscribe(this);
    }
}

void QVThumbnailStrip::imageCommitted()
{
    currentSourceChanged = false;
    cancelActivation();
    refreshVisible(true);
    // The first font lookup can outlast the entire preview batch. Prepare
    // the eleven caption glyphs once, without touching widgets on a worker.
    if ((frameStrip || hoverEnabled) && ordinalGlyphs.front().image.isNull() && available()) {
        const auto scale = view->viewport()->devicePixelRatioF();
        const auto base = font();
        const bool dark = QVCocoaFunctions::resolvedTheme(theme) == Qv::Theme::Dark;
        const auto color = dark ? QColor(250, 250, 250) : QColor(24, 24, 28);
        QvAsync::run(
                *this, [base, scale, color] { return makeOrdinalGlyphs(base, scale, color); },
                [this, base, color](OrdinalGlyphs glyphs) {
                    if (!ordinalGlyphs.front().image.isNull())
                        return;
                    ordinalGlyphs = std::move(glyphs);
                    ordinalFont = base;
                    panelForeground = color;
                },
                -1);
    }
}

void QVThumbnailStrip::setTheme(Qv::Theme value)
{
    if (theme == value)
        return;
    theme = value;
    updateRendering(true);
}

void QVThumbnailStrip::syncWatch()
{
    const auto &details = imageCore.getCurrentFileDetails();
    const auto &listing = details.folderFileInfoList;
    if (!details.isPixmapLoaded || imageCore.getSourceLifetime()) {
        watch->observe({ }, { }, false);
        imageCore.setThumbnailListingWatched(false);
        watchNeedsCatchup = false;
        fullListingCheck = false;
        listingChanges.clear();
        directoryChangeTimer.stop();
        return;
    }
    if (watch->observe(listing.getBaseDir(), listing.getPhysicalBaseDir(),
                       listing.getIsRecursive())) {
        watchNeedsCatchup = true;
        fullListingCheck = true;
        listingChanges.clear();
        if (targetOpacity > 0) {
            watchNeedsCatchup = false;
            directoryChangeTimer.start();
        }
    }
    imageCore.setThumbnailListingWatched(watch->isActive() && listing.isLocal()
                                         && !listing.getIsRecursive());
}

void QVThumbnailStrip::filesChanged(bool rescan, const QSet<QString> &paths, bool all)
{
    auto &core = imageCore;
    if (rescan) {
        fullListingCheck |= all;
        if (!fullListingCheck)
            listingChanges.unite(paths);
        if (!directoryChangeTimer.isActive())
            directoryChangeTimer.start();
    }

    QSet<QString> invalidate;
    QRect affected;
    if (all
        || paths.contains(core.getCurrentFileDetails().fileInfo.absoluteFilePath().normalized(
                QString::NormalizationForm_C)))
        currentSourceChanged = true;
    for (int i = 0; i < visibleCells.size(); ++i) {
        auto &cell = visibleCells[i];
        if (cell.path.isEmpty()
            || (!all && !paths.contains(cell.path.normalized(QString::NormalizationForm_C))))
            continue;
        invalidate.insert(cell.path);
        affected |= cell.rect.toAlignedRect();
        if (pressedSlot == i)
            pressedSlot = -1;
        cell.preview = { };
        cell.previewResources.reset();
        cell.version.clear();
        cell.completedPreviewSize = { };
        cell.currentProxy = false;
        cell.status = PreviewStatus::NotRequested;
    }
    if (invalidate.isEmpty())
        return;
    // Preserve the version captured by any already pending click. The loader
    // will reject that click if the file's identity changed.
    previewQueue().invalidate(invalidate);
    if (targetOpacity > 0) {
        requestPreviews();
        updateRendering(true, affected);
    }
}

QRectF QVThumbnailStrip::usableViewport() const
{
    QRectF area(view->viewport()->rect());
    area.setTop(qMax<qreal>(area.top(), obscuredHeight()));
    for (auto *bar : { view->horizontalScrollBar(), view->verticalScrollBar() }) {
        if (!bar->isVisible())
            continue;
        const QRect barRect(bar->mapToGlobal(QPoint()), bar->size());
        const QRect viewportRect(view->viewport()->mapToGlobal(QPoint()), view->viewport()->size());
        const QRect intersection = barRect.intersected(viewportRect);
        if (intersection.isEmpty())
            continue;
        if (bar == view->horizontalScrollBar())
            area.setBottom(qMin(area.bottom(), qreal(intersection.top() - viewportRect.top())));
        else
            area.adjust(intersection.width(), 0, -intersection.width(), 0);
    }
    return area;
}

bool QVThumbnailStrip::inHoverBand(const QRectF &area, const QPoint &pos) const
{
    return area.contains(pos)
            && (frameStrip ? pos.y() <= area.top() + 28 : pos.y() >= area.bottom() - 28);
}

bool QVThumbnailStrip::peerBlocksHover() const
{
    return peer
            && (peer->focusSlot >= 0 || peer->ownsPress || peer->wheelOwner == ScrollOwner::Strip
                || peer->nativeGestureOwner == ScrollOwner::Strip);
}

void QVThumbnailStrip::retryPeerHover()
{
    if (peer)
        peer->updatePointer(peer->lastPointer, true);
}

int QVThumbnailStrip::entryCount() const
{
    return frameStrip ? imageCore.getLoadedMovie().frameCount()
                      : imageCore.getCurrentFileDetails().folderFileInfoList.size();
}

int QVThumbnailStrip::entryIndex() const
{
    return frameStrip ? imageCore.getLoadedMovie().currentFrameNumber()
                      : imageCore.getCurrentFileDetails().loadedIndexInFolder;
}

bool QVThumbnailStrip::entriesReady() const
{
    return frameStrip ? entryIndex() >= 0 : imageCore.thumbnailListingReady();
}

bool QVThumbnailStrip::loopEntries() const
{
    // Browsing wraps independently of folder navigation and movie playback.
    return true;
}

bool QVThumbnailStrip::sameEntry(const Cell &a, const Cell &b) const
{
    return frameStrip ? a.index == b.index : a.path == b.path;
}

void QVThumbnailStrip::holdCursor(bool hold)
{
    if (std::exchange(cursorHeld, hold) != hold)
        emit cursorHoldRequested(hold);
}

bool QVThumbnailStrip::available() const
{
    return entriesReady() && canOfferFocus();
}

bool QVThumbnailStrip::canOfferFocus() const
{
    const auto &core = imageCore;
    const auto &details = core.getCurrentFileDetails();
    const bool hasEntries = frameStrip ? details.isMovieLoaded && core.getLoadedMovie().isTimed()
                                       : !core.getSourceLifetime();
    return details.isPixmapLoaded && hasEntries
            && !layout(usableViewport(), entryCount(), entryIndex(), loopEntries(), frameStrip)
                        .isEmpty();
}

bool QVThumbnailStrip::blocked() const
{
    return suppressed || slideshowRunning || dragActive || fileDragActive || gestureTimer.isActive()
            || qApp->property("fovelleNativeMenuTracking").toBool()
            || QApplication::activePopupWidget() || !window->isVisible() || window->isMinimized()
            || !window->isActiveWindow() || QApplication::activeModalWidget();
}

QRectF QVThumbnailStrip::cellClip() const
{
    return QRectF(panel).adjusted(Padding, 0, -Padding, 0);
}

int QVThumbnailStrip::slotAt(const QPoint &pos) const
{
    if (!cellClip().contains(pos))
        return -1;
    for (int i = 0; i < visibleCells.size(); ++i) {
        if (visibleCells.at(i).index >= 0 && itemRect(visibleCells.at(i)).contains(pos))
            return i;
    }
    return -1;
}

bool QVThumbnailStrip::hitTest(const QPoint &pos) const
{
    return canBrowseAt(pos) && slotAt(pos) >= 0;
}

int QVThumbnailStrip::previewCount() const
{
    return std::count_if(visibleCells.cbegin(), visibleCells.cend(),
                         [](const Cell &cell) { return !cell.preview.isNull(); });
}

void QVThumbnailStrip::setHoverEnabled(const bool enabled)
{
    if (hoverEnabled == enabled)
        return;
    hoverEnabled = enabled;
    if (!enabled && focusSlot < 0)
        hideImmediately();
    else if (enabled)
        updatePointer(lastPointer, true);
}

void QVThumbnailStrip::suppress(const bool value)
{
    suppressed = value;
    if (value) {
        cancelActivation();
        hideImmediately();
    } else {
        updatePointer(lastPointer, true);
    }
}

void QVThumbnailStrip::setSlideshowRunning(const bool running)
{
    slideshowRunning = running;
    if (running) {
        cancelActivation();
        hideImmediately();
    } else {
        updatePointer(lastPointer, true);
    }
}

void QVThumbnailStrip::focusStrip()
{
    if (peer)
        peer->focusRequested = false;
    if (gestureTimer.isActive() || qApp->property("fovelleNativeMenuTracking").toBool()) {
        focusRequested = true;
        return;
    }
    focusRequested = false;
    if (blocked() || !canOfferFocus())
        return;
    if (!entriesReady()) {
        focusRequested = true;
        imageCore.refreshThumbnailListing();
        return;
    }
    finishTransition();
    browsePosition = entryIndex();
    rebuild();
    focusSlot = slotAt(panel.center());
    view->viewport()->setFocus(Qt::OtherFocusReason);
    if (targetOpacity > 0) {
        requestPreviews();
        updateRendering(true);
    } else {
        animateTo(true);
    }
}

bool QVThumbnailStrip::dismissFocus()
{
    if (focusSlot < 0)
        return false;
    suppressHoverUntilExit = true;
    cancelActivation();
    hideImmediately();
    view->setFocus(Qt::OtherFocusReason);
    retryPeerHover();
    return true;
}

void QVThumbnailStrip::refresh()
{
    refreshVisible(false);
}

void QVThumbnailStrip::refreshVisible(const bool imageCommitted)
{
    if (frameStrip) {
        if (targetOpacity > 0) {
            if (!available()) {
                hideImmediately();
                return;
            }
            rebuild();
            requestPreviews();
            updateRendering(true);
        }
        updatePointer(lastPointer, true);
        return;
    }
    syncWatch();
    stopWarming();
    if (isHidden() && hoverEnabled && imageCore.thumbnailListingReady())
        warmTimer.start(300);
    const auto &core = imageCore;
    if (!core.thumbnailListingReady()) {
        pressedSlot = -1;
        finishTransition();
        cancelActivation();
        if (core.getCurrentFileDetails().loadedIndexInFolder < 0)
            hideImmediately();
        else if (targetOpacity > 0) {
            updateRendering(true);
            QTimer::singleShot(0, this, [this] {
                if (!blocked() && targetOpacity > 0)
                    imageCore.refreshThumbnailListing();
            });
        }
        return;
    }

    if (focusRequested && !blocked()) {
        focusRequested = false;
        if (available()) {
            focusStrip();
            return;
        }
    }
    if (targetOpacity > 0) {
        if (!available()) {
            hideImmediately();
            return;
        }
        const int next = core.getCurrentFileDetails().loadedIndexInFolder;
        const bool changed = currentIndex != next;
        if (imageCommitted && changed) {
            const bool animate = listVersion == core.thumbnailListVersion() && opacityValue > 0.001
                    && !QVCocoaFunctions::reduceThumbnailMotion();
            selectionFade.stop();
            selectionProgress = animate ? 0 : 1;
            browsePosition = next;
            if (animate)
                selectionFade.start();
        }
        rebuild();
        requestPreviews();
        updateRendering(true);
    }
    if (!blocked())
        updatePointer(lastPointer, true);
}

void QVThumbnailStrip::updatePointer(const QPoint &pos, const bool canEnter)
{
    lastPointer = pos;
    if (!toolTipArea.isEmpty() && !toolTipArea.contains(pos))
        dismissToolTip();
    const QRectF area = usableViewport();
    const bool inBand = inHoverBand(area, pos);
    if (!inBand)
        suppressHoverUntilExit = false;
    if (blocked())
        return;

    QRectF retention = QRectF(panel).adjusted(-8, 0, 8, 0);
    if (frameStrip)
        retention.setTop(area.top());
    else
        retention.setBottom(area.bottom());
    const bool inPanel = !panel.isEmpty() && area.contains(pos) && retention.contains(pos);
    const bool retained = inBand || inPanel;
    holdCursor(retained && targetOpacity > 0);
    const int hovered = slotAt(pos);
    if (hoverSlot != hovered) {
        hoverSlot = hovered;
        if (targetOpacity > 0)
            updateRendering(true);
    }
    if (focusSlot >= 0)
        return;
    if (targetOpacity > 0) {
        if (retained)
            leaveTimer.stop();
        else if (!leaveTimer.isActive())
            leaveTimer.start(180);
    } else if (canEnter && hoverEnabled && !suppressHoverUntilExit && !peerBlocksHover()) {
        if (retained && opacityValue > 0) {
            animateTo(true);
        } else if (inBand) {
            if (!enterTimer.isActive())
                enterTimer.start(70);
        } else {
            enterTimer.stop();
        }
    }
}

void QVThumbnailStrip::animateTo(const bool visible)
{
    const qreal target = visible ? 1.0 : 0.0;
    if (targetOpacity == target)
        return;
    if (visible) {
        warmTimer.stop();
        if (!available())
            return;
        if (peer && (!peer->isHidden() || peer->nativeSurface))
            peer->hideImmediately(true);
        if (frameStrip && isHidden()) {
            resumePlayback = imageCore.getLoadedMovie().state() == QVMovie::Running;
            if (resumePlayback)
                imageCore.setPaused(true);
        }
        rebuild();
        requestPreviews();
    } else {
        dismissToolTip();
        pressedSlot = -1;
        holdCursor(false);
    }
    targetOpacity = target;
    if (visible && watchNeedsCatchup) {
        watchNeedsCatchup = false;
        directoryChangeTimer.start();
    }
    enterTimer.stop();
    leaveTimer.stop();
    fade.stop();
    updateRendering(true);
    if (QVCocoaFunctions::reduceThumbnailMotion()) {
        if (visible) {
            opacityValue = 1;
            updateRendering(false);
        } else {
            hideImmediately();
        }
        return;
    }
    {
        // The setters recalculate the value at the previous animation time.
        // Keep those values from reaching the renderer before start() resets the time.
        const QSignalBlocker blocker(&fade);
        fade.setStartValue(opacityValue);
        fade.setEndValue(target);
        fade.setDuration(visible ? 160 : 180);
        fade.setEasingCurve(visible ? QEasingCurve::OutQuad : QEasingCurve::InQuad);
    }
    fade.start();
    if (visible)
        updatePointer(lastPointer, false);
}

void QVThumbnailStrip::dismissToolTip()
{
    if (toolTipArea.isEmpty())
        return;
    toolTipArea = { };
    auto *tip = toolTipWindow.data();
    toolTipWindow.clear();
    const auto text = std::exchange(toolTipText, { });
    if (!QToolTip::isVisible() || QToolTip::text() != text)
        return;

    // hideText() alone leaves the tip visible during Qt's grace period.
    if (tip && tip->isVisible())
        tip->close();
    else
        QToolTip::hideText();
}

void QVThumbnailStrip::hideEvent(QHideEvent *event)
{
    dismissToolTip();
    QWidget::hideEvent(event);
}

void QVThumbnailStrip::hideImmediately(bool releaseContent)
{
    dismissToolTip();
    enterTimer.stop();
    leaveTimer.stop();
    fade.stop();
    selectionFade.stop();
    previewRenderTimer.stop();
    pendingPreviewDamage = { };
    scrollPreviewsPending = false;
    unphasedWheelTime.invalidate();
    selectionProgress = 1;
    browsePosition = -1;
    ++previewGeneration;
    const bool hadPanel = !isHidden();
    if (!frameStrip)
        stopWarming();
    if (frameStrip)
        framePreviewReader = { };
    else if (hadPanel)
        previewQueue().unsubscribe(this);
    animatedContent = { };
    pressedSlot = -1;
    hoverSlot = -1;
    focusSlot = -1;
    targetOpacity = 0;
    opacityValue = 0;
    holdCursor(false);
    if (frameStrip || releaseContent)
        visibleCells.clear();
    if (releaseContent) {
        panel = { };
        background = { };
        if (nativeSurface) {
            presentation.clearNativeThumbnailSurface();
            nativeSurface = false;
        }
    } else if (nativeSurface && hadPanel) {
        presentation.setNativeThumbnailOpacity(0);
    }
    accessibilityActive = false;
    reportedAccessibleFocus = nullptr;
    hide();
    // A parent show would otherwise expose every old button just to hide
    // it again at opacity zero. Reactivate them on the first visible frame.
    for (auto *button : std::as_const(accessibleButtons))
        button->hide();
    if (hadPanel)
        emit overlayGeometryChanged();
    if (std::exchange(resumePlayback, false)
        && imageCore.getLoadedMovie().state() == QVMovie::Paused)
        imageCore.setPaused(false);
}

bool QVThumbnailStrip::rebuild()
{
    dismissToolTip();
    const auto &core = imageCore;
    const auto &details = core.getCurrentFileDetails();
    const int nextCurrent = entryIndex();
    const int oldFocus = focusSlot;
    const bool newListing = !frameStrip && listVersion != core.thumbnailListVersion();
    if (newListing || currentIndex != nextCurrent)
        pressedSlot = -1;
    listVersion = core.thumbnailListVersion();
    const auto oldCells = std::move(visibleCells);
    const int count = entryCount();
    const bool loop = loopEntries();
    const auto &nextPath = details.fileInfo.absoluteFilePath();
    if (currentPath != nextPath || browsePosition < 0) {
        browsePosition = nextCurrent;
    } else if (newListing) {
        // Keep the same files under the pointer when a directory scan inserts
        // or removes neighbors while the strip is being browsed.
        const auto center = QRectF(panel).center().x();
        qreal nearest = panel.width();
        qreal position = nextCurrent;
        for (const auto &cell : oldCells) {
            const qreal offset = center - cell.rect.center().x();
            if (cell.path.isEmpty() || qAbs(offset) >= nearest)
                continue;
            const int index = details.folderFileInfoList.indexOfPath(QFileInfo(cell.path));
            if (index >= 0) {
                nearest = qAbs(offset);
                qreal offsetInSlots = browsePosition - cell.index;
                if (loop && listingSize > 0)
                    offsetInSlots = std::remainder(offsetInSlots, qreal(listingSize));
                position = index + offsetInSlots;
            }
        }
        browsePosition = loop && count > 0 ? std::fmod(position + count, count)
                                           : qBound(0.0, position, qreal(qMax(0, count - 1)));
    }
    currentPath = nextPath;
    const bool sameCount = listingSize == count;
    listingSize = count;
    // Anchor circular motion to the nearest slot, so a tiny move in either
    // direction keeps the same duplicate-free arrangement in a small folder.
    const int position = loop ? qRound(browsePosition) : qFloor(browsePosition);
    const int anchor = loop && count > 0 ? position % count : position;
    const qreal fraction = browsePosition - position;
    visibleCells = layout(usableViewport(), count, anchor, loop, frameStrip);
    if (visibleCells.isEmpty()) {
        panel = { };
        return !oldCells.isEmpty();
    }

    const QRect nextPanel = itemRect(visibleCells.first())
                                    .united(itemRect(visibleCells.last()))
                                    .adjusted(-Padding, -Padding, Padding, Padding)
                                    .toAlignedRect();
    if (!qFuzzyIsNull(fraction)) {
        const int direction = fraction > 0 ? 1 : -1;
        int enteringIndex = anchor + direction * (visibleCells.size() / 2 + 1);
        if (loop)
            enteringIndex = (enteringIndex % count + count) % count;
        const qreal pitch = visibleCells.first().rect.width() + Gap;
        if (enteringIndex >= 0 && enteringIndex < count
            && std::none_of(
                    visibleCells.cbegin(), visibleCells.cend(),
                    [enteringIndex](const Cell &cell) { return cell.index == enteringIndex; })) {
            if (direction > 0)
                visibleCells.append(
                        { visibleCells.last().rect.translated(pitch, 0), enteringIndex });
            else
                visibleCells.prepend(
                        { visibleCells.first().rect.translated(-pitch, 0), enteringIndex });
        }
        for (auto &cell : visibleCells)
            cell.rect.translate(-fraction * pitch, 0);
    }
    const auto oldClip = cellClip();
    if (panel != nextPanel) {
        panel = nextPanel;
        if (!isHidden())
            emit overlayGeometryChanged();
    }

    for (auto &cell : visibleCells) {
        if (cell.index < 0)
            continue;
        cell.path =
                frameStrip ? nextPath : details.folderFileInfoList.at(cell.index).absoluteFilePath;
        for (const auto &old : oldCells) {
            if (sameEntry(cell, old) && (!old.currentProxy || cell.index == nextCurrent)) {
                cell.version = old.version;
                cell.preview = old.preview;
                cell.previewResources = old.previewResources;
                cell.currentProxy = old.currentProxy;
                cell.status = old.status;
                cell.requestedPreviewSize = old.requestedPreviewSize;
                cell.completedPreviewSize = old.completedPreviewSize;
                cell.tile = old.tile;
                cell.tileResources = old.tileResources;
                cell.tileSource = old.tileSource;
                cell.tileStyle = old.tileStyle;
                if (sameCount && cell.index == old.index)
                    cell.tileOrdinal = old.tileOrdinal;
                break;
            }
        }
    }
    if (pressedSlot >= 0
        && (pressedSlot >= visibleCells.size() || pressedSlot >= oldCells.size()
            || !sameEntry(visibleCells.at(pressedSlot), oldCells.at(pressedSlot))))
        pressedSlot = -1;
    if (focusSlot >= 0) {
        focusSlot = -1;
        qreal nearest = panel.width();
        for (int i = 0; i < visibleCells.size(); ++i) {
            const auto &cell = visibleCells.at(i);
            if (cell.index < 0 || !cellClip().intersects(cell.rect))
                continue;
            if ((nextCurrent == currentIndex && oldFocus < oldCells.size()
                 && sameEntry(cell, oldCells.at(oldFocus)))
                || (nextCurrent != currentIndex && cell.index == nextCurrent)) {
                focusSlot = i;
                break;
            }
            const qreal distance = qAbs(cell.rect.center().x() - panel.center().x());
            if (distance < nearest) {
                nearest = distance;
                focusSlot = i;
            }
        }
    }
    currentIndex = nextCurrent;
    if (newListing || oldCells.size() != visibleCells.size())
        return true;
    const auto newClip = cellClip();
    for (int i = 0; i < oldCells.size(); ++i) {
        if (!sameEntry(oldCells.at(i), visibleCells.at(i))
            || oldCells.at(i).rect.size() != visibleCells.at(i).rect.size()
            || oldClip.intersects(oldCells.at(i).rect)
                    != newClip.intersects(visibleCells.at(i).rect))
            return true;
    }
    return false;
}

void QVThumbnailStrip::stopWarming()
{
    warmTimer.stop();
    previewQueue().cancelWarm(this);
}

void QVThumbnailStrip::warmNeighbors()
{
    static const bool disabled = qEnvironmentVariableIsSet("FOVELLE_DISABLE_IMAGE_PRELOADS");
    if (disabled || imageCore.thumbnailNavigationBusy() || blocked() || peerBlocksHover()
        || !available() || QvImage::speculativeHeadroom() < 512 * MiB)
        return;
    const auto &list = imageCore.getCurrentFileDetails().folderFileInfoList;
    if (!list.isLocal() || list.getIsRecursive())
        return;
    const bool hidden = isHidden();
    if ((hidden && !hoverEnabled) || (!hidden && targetOpacity <= 0))
        return;

    // When the strip is already open, only look one slot beyond each edge.
    const int count = entryCount();
    const int anchor = hidden ? entryIndex() : qRound(browsePosition) % count;
    const auto cells = layout(usableViewport(), count, anchor, loopEntries());
    if (cells.isEmpty())
        return;
    const int radius = int(cells.size()) / 2;
    QStringList paths;
    for (int distance = hidden ? 0 : radius + 1; distance <= radius + 1; ++distance) {
        for (int direction : { 1, -1 }) {
            if (!distance && direction < 0)
                continue;
            int index = anchor + direction * distance;
            if (loopEntries())
                index = (index + count) % count;
            if (index < 0 || index >= count
                || (index == entryIndex() && !imageCore.getThumbnailSource().image.isNull()))
                continue;
            const auto &path = list.at(index).absoluteFilePath;
            if (!paths.contains(path) && hasProxyFormat(path))
                paths.append(path);
        }
    }
    const auto scale = view->viewport()->devicePixelRatioF();
    const QSize size(qCeil(cells.first().rect.width() * scale),
                     qCeil(cells.first().rect.height() * scale));
    previewQueue().warmProxies(this, paths, size);
}

void QVThumbnailStrip::requestPreviews()
{
    scrollPreviewsPending = false;
    if (frameStrip) {
        requestFramePreviews();
        return;
    }
#ifdef FOVELLE_HDR_SURFACE_TESTING
    if (onStripRequest)
        onStripRequest();
#endif
    const quint64 generation = ++previewGeneration;
    auto &queue = previewQueue();
    const qreal scale = view->viewport()->devicePixelRatioF();
    QList<int> order;
    for (int i = 0; i < visibleCells.size(); ++i) {
        const auto &cell = visibleCells.at(i);
        if (cell.index < 0 || !cellClip().intersects(cell.rect))
            continue;
        const QSize size(qCeil(cell.rect.width() * scale), qCeil(cell.rect.height() * scale));
        if (!cell.version.isEmpty() && cell.completedPreviewSize == size
            && (cell.status == PreviewStatus::Ready || cell.status == PreviewStatus::Unavailable))
            continue;
        order.append(i);
    }
    std::stable_sort(order.begin(), order.end(), [this](int a, int b) {
        return qAbs(visibleCells.at(a).rect.center().x() - panel.center().x())
                < qAbs(visibleCells.at(b).rect.center().x() - panel.center().x());
    });
    const auto &details = imageCore.getCurrentFileDetails();
    for (qsizetype rank = 0; rank < order.size(); ++rank) {
        auto &cell = visibleCells[order.at(rank)];
        const QSize size(qCeil(cell.rect.width() * scale), qCeil(cell.rect.height() * scale));
        PreviewSource source;
        if (cell.index == currentIndex && !currentSourceChanged
            && !imageCore.getThumbnailSource().image.isNull())
            source = { details.fileVersion, imageCore.getThumbnailSource() };
        cell.requestedPreviewSize = size;
        const auto status = queue.request(
                this, cell.path, size, generation, int(rank), std::move(source),
                [this, generation, path = cell.path, size](const Preview &preview) {
                    if (generation != previewGeneration || targetOpacity <= 0)
                        return;
                    const auto bound = std::find_if(visibleCells.begin(), visibleCells.end(),
                                                    [&path, &size](const Cell &c) {
                                                        return c.path == path
                                                                && c.requestedPreviewSize == size;
                                                    });
                    if (bound == visibleCells.end())
                        return;

                    const bool mayReuseImage = !bound->preview.isNull()
                            && (preview.version.isEmpty() || bound->version.isEmpty()
                                || bound->version == preview.version)
                            && preview.image.isNull();
                    // Progress cannot promote an interim image to Ready. If
                    // all decoders fail, retain an existing same-version image.
                    auto status = preview.status;
                    if (mayReuseImage)
                        status = preview.status == PreviewStatus::Unavailable ? PreviewStatus::Ready
                                                                              : bound->status;
                    const auto version =
                            preview.version.isEmpty() ? bound->version : preview.version;
                    if (preview.status == PreviewStatus::Ready
                        || preview.status == PreviewStatus::Unavailable)
                        bound->completedPreviewSize = size;
                    if (bound->status == status && bound->version == version
                        && (mayReuseImage || bound->preview.cacheKey() == preview.image.cacheKey()))
                        return;
                    const auto previousImage = bound->preview.cacheKey();
                    const auto previousStatus = bound->status;
                    if (!mayReuseImage) {
                        bound->preview = preview.image;
                        bound->previewResources = preview.resources;
                        bound->currentProxy = preview.currentProxy && bound->index == currentIndex;
                    }
                    bound->status = status;
                    bound->version = version;
                    if (previousImage != bound->preview.cacheKey()
                        || (previousStatus == PreviewStatus::Unavailable)
                                != (status == PreviewStatus::Unavailable)) {
                        // A last result cannot coalesce with any more visible results.
                        // Keep the normal batch window while work is outstanding.
                        const QRectF clip = cellClip();
                        const bool complete = std::all_of(
                                visibleCells.cbegin(), visibleCells.cend(), [&](const Cell &c) {
                                    return c.index < 0 || !clip.intersects(c.rect)
                                            || (c.completedPreviewSize == c.requestedPreviewSize
                                                && !c.version.isEmpty()
                                                && (c.status == PreviewStatus::Ready
                                                    || c.status == PreviewStatus::Unavailable));
                                });
                        queuePreviewRendering(bound->rect.toAlignedRect(), complete);
                        if (complete)
                            warmTimer.start(80);
                    }
                });
        if (cell.preview.isNull())
            cell.status = status;
    }
    queue.retain(this, generation);
}

void QVThumbnailStrip::cacheFramePreview(int index, const QSize &size, const QImage &image,
                                         const QvImage::ResourceReservation &resources)
{
    framePreviews.insert({ index, size }, new CachedFramePreview{ image, resources },
                         qMax<qsizetype>(256, image.sizeInBytes()));
}

bool QVThumbnailStrip::useCurrentFramePreview(Cell &cell, const QSize &size)
{
    const auto &movie = imageCore.getLoadedMovie();
    const auto sourceSize = movie.frameRect().size();
    if (cell.index != movie.currentFrameNumber() || sourceSize.isEmpty()
        || qMax(sourceSize.width(), sourceSize.height()) > MaxImmediateFramePreviewSide)
        return false;

    const QImage image = preparePreviewImage(movie.currentImage(), size);
    if (image.isNull())
        return false;
    const auto resources =
            QvImage::reserveResources(qMax<qsizetype>(256, image.sizeInBytes()), true);
    if (!resources)
        return false;
    cell.preview = image;
    cell.previewResources = resources;
    cell.status = PreviewStatus::Ready;
    cell.completedPreviewSize = size;
    cacheFramePreview(cell.index, size, image, resources);
    return true;
}

void QVThumbnailStrip::requestFramePreviews(bool warm)
{
    QList<Cell> nearby;
    if (warm)
        nearby = layout(usableViewport(), entryCount(), entryIndex(), loopEntries(), true);
    auto &cells = warm ? nearby : visibleCells;
    if (cells.isEmpty())
        return;

    const qreal scale = view->viewport()->devicePixelRatioF();
    const auto logicalSize = cells.first().rect.size();
    const QSize size(qCeil(logicalSize.width() * scale), qCeil(logicalSize.height() * scale));
    QList<int> indices;
    for (auto &cell : cells) {
        if (warm) {
            if (cell.index >= 0 && cell.index != entryIndex()
                && !framePreviews.contains({ cell.index, size }))
                indices.append(cell.index);
            continue;
        }
        if (cell.index < 0 || !cellClip().intersects(cell.rect))
            continue;
        cell.requestedPreviewSize = size;
        if (cell.completedPreviewSize == size)
            continue;
        if (const auto *cached = framePreviews.object({ cell.index, size })) {
            cell.preview = cached->image;
            cell.previewResources = cached->resources;
            cell.status = PreviewStatus::Ready;
            cell.completedPreviewSize = size;
        } else if (!useCurrentFramePreview(cell, size)) {
            indices.append(cell.index);
        }
    }
    if (framePreviewTicket || indices.isEmpty())
        return;

    // A wrapped tail can require decoding the entire movie. Publish local
    // neighbors first. Completion rechecks demand before starting the rest.
    if (!warm && entryCount() > cells.size()) {
        const int anchor = qRound(browsePosition) % entryCount();
        const auto end = std::partition(indices.begin(), indices.end(), [&](int index) {
            return qAbs(index - anchor) <= cells.size() / 2;
        });
        if (end != indices.begin())
            indices.erase(end, indices.end());
    }

    // GIF and native timed tracks advance a sequential decoder. Keep its
    // position between visible batches so forward browsing doesn't start over.
    if (!warm && !framePreviewReader) {
        framePreviewReader = imageCore.getLoadedMovie().framePreviewReader();
#ifdef FOVELLE_HDR_SURFACE_TESTING
        setProperty("framePreviewReaderCreations",
                    property("framePreviewReaderCreations").toInt() + 1);
#endif
    }
    std::sort(indices.begin(), indices.end());
    auto read = imageCore.getLoadedMovie().framePreviewBatch(indices,
                                                             warm ? nullptr : framePreviewReader);
    if (!read)
        return;
    framePreviewTicket = QvAsync::run(
            *this,
            [indices, size, warm, read = std::move(read)] {
                QList<Preview> previews;
                for (int index : indices) {
                    if (QvAsync::isCanceled())
                        break;
                    Preview preview;
                    const auto bytes = ImageDecoding::estimate(size, 8, 4).bytes;
                    preview.resources = QvImage::reserveResources(bytes, !warm);
                    preview.status = PreviewStatus::Limited;
                    if (preview.resources) {
                        preview.image = preparePreviewImage(read(index, size), size);
                        preview.status = preview.image.isNull() ? PreviewStatus::Failed
                                                                : PreviewStatus::Ready;
                    }
                    if (preview.image.isNull())
                        preview.resources.reset();
                    else
                        preview.resources->resize(
                                qMax<qsizetype>(256, preview.image.sizeInBytes()));
                    previews.append(std::move(preview));
                }
                return previews;
            },
            [this, indices, size, warm](QList<Preview> previews) {
                framePreviewTicket.reset();
                for (qsizetype i = 0; i < previews.size(); ++i) {
                    const auto &preview = previews.at(i);
                    if (!preview.image.isNull() && !framePreviews.contains({ indices.at(i), size }))
                        cacheFramePreview(indices.at(i), size, preview.image, preview.resources);
                }
                if (targetOpacity <= 0)
                    return;
                // On a speculative miss leave the cell eligible for a
                // visible read if the strip opened during this batch.
                for (auto &cell : visibleCells) {
                    const int index = indices.indexOf(cell.index);
                    if (index < 0 || index >= previews.size() || cell.requestedPreviewSize != size
                        || cell.completedPreviewSize == size)
                        continue;
                    const auto &preview = previews.at(index);
                    if (warm && preview.image.isNull())
                        continue;
                    if (!preview.image.isNull() || cell.preview.isNull()) {
                        cell.preview = preview.image;
                        cell.previewResources = preview.resources;
                        cell.status = preview.status;
                    }
                    cell.completedPreviewSize = size;
                }
                requestFramePreviews();
                queuePreviewRendering(cellClip().toAlignedRect(), true);
            },
            0, QvAsync::Lane::ThumbnailDecode);
    if (framePreviewTicket->canceled.load())
        framePreviewTicket.reset();
}

void QVThumbnailStrip::moveFocus(const int step)
{
    if (!entriesReady() || focusSlot < 0 || focusSlot >= visibleCells.size())
        return;

    const int count = entryCount();
    const int focusedIndex = visibleCells.at(focusSlot).index;
    if (focusedIndex < 0 || focusedIndex >= count)
        return;

    int target = focusedIndex + step;
    if (target < 0 || target >= count) {
        if (!loopEntries())
            return;
        target = target < 0 ? count - 1 : 0;
    }

    const auto slotForTarget = [this, target] {
        const auto clip = cellClip();
        for (int i = 0; i < visibleCells.size(); ++i) {
            const auto &cell = visibleCells.at(i);
            if (cell.index == target && clip.intersects(cell.rect))
                return i;
        }
        return -1;
    };
    int slot = slotForTarget();
    bool contentChanged = false;
    if (slot < 0) {
        finishTransition();
        pressedSlot = -1;
        browsePosition = target;
        contentChanged = rebuild();
        slot = slotForTarget();
        hoverSlot = slotAt(lastPointer);
    }
    focusSlot = slot;
    if (contentChanged)
        requestPreviews();
    updateRendering(true);
}

void QVThumbnailStrip::activate(const int slot)
{
    auto &core = imageCore;
    if (slot < 0 || slot >= visibleCells.size() || !waitingPath.isEmpty()
        || core.thumbnailNavigationBusy() || !entriesReady())
        return;
    const auto &cell = visibleCells.at(slot);
    if (cell.index < 0)
        return;
    if (frameStrip) {
        if (cell.index != currentIndex) {
            resumePlayback = false;
            core.seekFrame(cell.index);
        } else if (!resumePlayback && core.getLoadedMovie().state() == QVMovie::Paused) {
            // Selecting the displayed frame again can supersede an in-flight seek.
            core.seekFrame(cell.index);
        }
        return;
    }
    if (cell.index == currentIndex)
        return;
    QVImageLoader::VersionReader readVersion = QVImageLoader::fileVersion;
#ifdef FOVELLE_HDR_SURFACE_TESTING
    if (validationReader)
        readVersion = validationReader;
#endif
    if (!core.openThumbnail(cell.index, cell.path, listVersion, cell.version,
                            std::move(readVersion)))
        return;
    waitingPath = cell.path;
    validationTimer.start(800);
    updateRendering(true);
}

void QVThumbnailStrip::cancelActivation()
{
    validationTimer.stop();
    if (!frameStrip)
        imageCore.cancelThumbnailValidation();
    if (waitingPath.isEmpty())
        return;
    waitingPath.clear();
    updateRendering(true);
}

void QVThumbnailStrip::finishTransition()
{
    if (selectionProgress == 1)
        return;
    selectionFade.stop();
    selectionProgress = 1;
    updateSelectionRendering();
}

void QVThumbnailStrip::updateSelectionRendering()
{
    if (isHidden() || selectionRect.isEmpty())
        return;
    if (nativeSurface) {
        presentation.setNativeThumbnailSelection(selectionRect, panelForeground, selectionProgress);
    } else {
        update(selectionRect.toAlignedRect().adjusted(-2, -2, 2, 2));
    }
}

bool QVThumbnailStrip::canBrowseAt(const QPointF &position) const
{
    return targetOpacity > 0 && opacityValue > 0.001 && !background.isNull() && !blocked()
            && QRectF(panel).contains(position) && entriesReady();
}

qreal QVThumbnailStrip::WheelMotion::project(const QPointF &delta, bool direct)
{
    if (!axis) {
        // A fractional first packet can be entirely on the wrong axis. Keep
        // the signed onset in slot units, across both pixel and angle events.
        const bool tail = !direct && !onset.isNull();
        if (!tail)
            onset += delta;
        const qreal x = qAbs(onset.x());
        const qreal y = qAbs(onset.y());
        const qreal major = qMax(x, y);
        if (!major)
            return -std::exchange(applied, 0);
        // Wait for a clear winner near a diagonal, with a distance limit
        // so a sustained diagonal still scrolls. Break exact ties horizontally.
        if (direct && major < WheelReversalDistance && major < 1.5 * qMin(x, y))
            return 0;
        const qreal projection = x >= y ? onset.x() : onset.y();
        if (!direct || major >= WheelAxisDistance) {
            axis = x >= y ? Qt::Horizontal : Qt::Vertical;
            direction = projection > 0 ? 1 : -1;
        }
        // Show even subpixel motion immediately. On a change of provisional
        // axis subtract exactly what we already showed. A tail sample can
        // only continue the finger direction, never replay a pending offset.
        if (!tail)
            return projection - std::exchange(applied, projection);
    }
    return filterDirection(*axis == Qt::Horizontal ? delta.x() : delta.y(), direct);
}

qreal QVThumbnailStrip::WheelMotion::filterDirection(qreal slotDelta, bool allowReversal)
{
    if (!allowReversal)
        reverseDistance = 0;
    if (slotDelta == 0)
        return 0;

    const int nextDirection = slotDelta > 0 ? 1 : -1;
    if (direction && direction != nextDirection) {
        if (!allowReversal)
            return 0;
        // Require sustained opposite input before changing direction. Apply
        // the confirming sample without replaying earlier movement.
        const bool hadOpposite = reverseDistance > 0;
        reverseDistance += qAbs(slotDelta);
        if (!hadOpposite || reverseDistance < WheelReversalDistance)
            return 0;
    }
    direction = nextDirection;
    reverseDistance = 0;
    return slotDelta;
}

void QVThumbnailStrip::trackpadScroll(const QPointF &position, const QPointF &delta,
                                      Qt::ScrollPhase phase)
{
    handleWheel(position, delta, phase, true, true);
}

bool QVThumbnailStrip::handleWheel(const QPointF &position, const QPointF &delta,
                                   Qt::ScrollPhase phase, bool pixel, bool precise)
{
    const bool unphased = phase == Qt::NoScrollPhase;
    const bool inside = canBrowseAt(position);
    bool ownsEvent = inside;
    if (!unphased) {
        if ((phase != Qt::ScrollBegin && wheelOwner == ScrollOwner::ExpiredStrip)
            || (phase == Qt::ScrollMomentum && wheelOwner == ScrollOwner::None && inside)) {
            return true;
        }
        if (phase == Qt::ScrollBegin && inside && peer) {
            peer->wheelOwner = ScrollOwner::None;
            peer->wheelSequenceTimer.stop();
        }
        if (phase == Qt::ScrollBegin || wheelOwner == ScrollOwner::None) {
            wheelOwner = inside ? ScrollOwner::Strip : ScrollOwner::Viewport;
            phasedWheelMotion = { };
            unphasedWheelTime.invalidate();
        }
        if (phase == Qt::ScrollEnd || phase == Qt::ScrollMomentum)
            wheelSequenceTimer.start(WheelMomentumIdleMs);
        else if (wheelOwner == ScrollOwner::Strip && peer)
            wheelSequenceTimer.start(InputSequenceIdleMs);
        else
            wheelSequenceTimer.stop();
        ownsEvent = wheelOwner == ScrollOwner::Strip;
    }
    if (!ownsEvent)
        return false;

    // Keep consuming a sequence that began here even if the strip closes or
    // the cursor moves away before macOS delivers its final momentum events.
    if (targetOpacity > 0 && !blocked() && entriesReady() && !visibleCells.isEmpty()) {
        if (inside)
            leaveTimer.stop();
        auto &motion = unphased ? unphasedWheelMotion : phasedWheelMotion;
        if (unphased) {
            if (!unphasedWheelTime.isValid() || unphasedWheelTime.elapsed() >= UnphasedWheelInterval
                || unphasedWheelIsPrecise != precise) {
                motion = { };
                unphasedWheelIsPrecise = precise;
            }
            unphasedWheelTime.start();
        }

        const qreal divisor = pixel ? visibleCells.first().rect.width() + Gap : 120.0;
        if (precise) {
            const bool direct = phase != Qt::ScrollMomentum && phase != Qt::ScrollEnd;
            scrollBy(motion.project(-delta / divisor, direct));
        } else {
            // Discrete wheels can start a new axis on any single-axis tick.
            if (!motion.axis || !delta.x() || !delta.y())
                motion.axis = qAbs(delta.x()) >= qAbs(delta.y()) ? Qt::Horizontal : Qt::Vertical;
            const qreal amount = motion.axis == Qt::Horizontal ? delta.x() : delta.y();
            scrollBy(-amount / divisor);
        }
    }
    return true;
}

bool QVThumbnailStrip::handleNativeBrowse(QNativeGestureEvent *event)
{
    const auto type = event->gestureType();
    const bool inside = canBrowseAt(event->position());
    if (type == Qt::BeginNativeGesture) {
        nativePanMotion = { };
        nativeGestureOwner = inside ? ScrollOwner::Strip : ScrollOwner::Viewport;
        if (inside && peer)
            nativeSequenceTimer.start(InputSequenceIdleMs);
        return false;
    } else if (type == Qt::EndNativeGesture) {
        nativeSequenceTimer.stop();
        const bool owned =
                std::exchange(nativeGestureOwner, ScrollOwner::None) == ScrollOwner::Strip;
        if (owned)
            retryPeerHover();
        return false;
    } else if (type != Qt::PanNativeGesture && type != Qt::SwipeNativeGesture) {
        nativeSequenceTimer.stop();
        if (nativeGestureOwner != ScrollOwner::None)
            nativeGestureOwner = ScrollOwner::Viewport;
        return false;
    }

    if (nativeGestureOwner == ScrollOwner::ExpiredStrip && type == Qt::PanNativeGesture) {
        event->accept();
        return true;
    }
    const bool ownsEvent = nativeGestureOwner == ScrollOwner::Strip
            || ((nativeGestureOwner == ScrollOwner::None
                 || nativeGestureOwner == ScrollOwner::ExpiredStrip)
                && inside);
    if (!ownsEvent)
        return false;
    if (nativeGestureOwner == ScrollOwner::Strip && peer)
        nativeSequenceTimer.start(InputSequenceIdleMs);
    if (targetOpacity > 0 && !blocked() && entriesReady() && !visibleCells.isEmpty()) {
        if (inside)
            leaveTimer.stop();
        if (type == Qt::PanNativeGesture) {
            if (nativeGestureOwner == ScrollOwner::None)
                nativePanMotion = { };
            const auto pitch = visibleCells.first().rect.width() + Gap;
            scrollBy(nativePanMotion.project(-event->delta() / pitch, true));
        } else if (type == Qt::SwipeNativeGesture) {
            // Cocoa reports a left swipe at 180 degrees and a right swipe at 0.
            if (event->value() == 180)
                scrollBy(1);
            else if (event->value() == 0)
                scrollBy(-1);
        }
    }
    event->accept();
    return true;
}

void QVThumbnailStrip::scrollBy(const qreal slotDelta)
{
    const int lastIndex = entryCount() - 1;
    if (lastIndex < 1 || qFuzzyIsNull(slotDelta))
        return;
    qreal next = browsePosition + slotDelta;
    if (loopEntries()) {
        const int count = lastIndex + 1;
        next = std::fmod(next, count);
        if (next < 0)
            next += count;
    } else {
        next = qBound(0.0, next, qreal(lastIndex));
    }
    if (next == browsePosition)
        return;

    dismissToolTip();
    finishTransition();
    pressedSlot = -1;
    if (!frameStrip)
        previewQueue().scrolling(this);
    const qreal previous = std::exchange(browsePosition, next);
    if (shiftVisibleCells(previous, next))
        scrollPreviewsPending = true;
    hoverSlot = slotAt(lastPointer);
    // Keep hit testing synchronous. Publish the latest pose once, ahead of
    // ordinary queued work (including decoder completions) in this turn.
    pendingPreviewDamage |= cellClip().toAlignedRect();
    if (!scrollRenderQueued) {
        scrollRenderQueued = true;
        previewRenderTimer.stop();
        QCoreApplication::postEvent(this, new QEvent(ScrollRenderEvent), Qt::HighEventPriority);
    }
}

void QVThumbnailStrip::customEvent(QEvent *event)
{
    if (event->type() != ScrollRenderEvent)
        return QWidget::customEvent(event);
    scrollRenderQueued = false;
    if (targetOpacity > 0 && !pendingPreviewDamage.isNull())
        updateRendering(true, pendingPreviewDamage);
}

bool QVThumbnailStrip::shiftVisibleCells(qreal previous, qreal next)
{
    const bool loop = loopEntries();
    const auto anchor = [loop](qreal position) {
        return loop ? qRound(position) : qFloor(position);
    };
    const int origin = anchor(previous);
    const qreal previousFraction = previous - origin;
    const qreal nextFraction = next - origin;
    if (visibleCells.isEmpty() || origin != anchor(next) || qFuzzyIsNull(previousFraction)
        || qFuzzyIsNull(nextFraction) || (previousFraction > 0) != (nextFraction > 0))
        return rebuild();

    const auto clip = cellClip();
    const qreal delta = (previous - next) * (visibleCells.first().rect.width() + Gap);
    bool edgeChanged = false;
    for (auto &cell : visibleCells) {
        const bool wasVisible = clip.intersects(cell.rect);
        cell.rect.translate(delta, 0);
        edgeChanged |= wasVisible != clip.intersects(cell.rect);
    }
    if (edgeChanged && focusSlot >= 0)
        rebuild();
    return edgeChanged;
}

QString QVThumbnailStrip::previewStatusText(PreviewStatus status) const
{
    switch (status) {
    case PreviewStatus::NotRequested:
    case PreviewStatus::Queued:
    case PreviewStatus::Loading:
    case PreviewStatus::Limited:
    case PreviewStatus::Failed:
        return tr("Loading preview");
    case PreviewStatus::Unavailable:
        return tr("Preview unavailable");
    case PreviewStatus::Ready:
        return { };
    }
    Q_UNREACHABLE();
}

QImage QVThumbnailStrip::placeholderLabel(const Cell &cell, qreal scale, const QColor &foreground)
{
    const auto extension = QFileInfo(cell.path).suffix().toUpper().left(6);
    const PlaceholderLabel label{ extension + QLatin1Char('\n') + previewStatusText(cell.status),
                                  cell.rect.size().toSize(), scale, foreground.rgba() };
    if (const auto *cached = placeholderLabels.object(label))
        return *cached;
    if (pendingPlaceholderLabels.contains(label))
        return { };

    // SVG decoding can hold Qt's font database lock while resolving a missing
    // font. Rasterize placeholder text off the GUI thread as well.
    pendingPlaceholderLabels.insert(label);
    QvAsync::run(
            *this,
            [label, font = QGuiApplication::font()] {
                QImage image(QSize(qCeil(label.size.width() * label.scale),
                                   qCeil(label.size.height() * label.scale)),
                             QImage::Format_ARGB32_Premultiplied);
                if (image.isNull())
                    return image;
                image.setDevicePixelRatio(label.scale);
                image.setColorSpace(QColorSpace::SRgb);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                painter.setFont(font);
                painter.setPen(QColor::fromRgba(label.color));
                const QRectF rect(QPointF(), label.size);
                painter.drawText(rect.adjusted(4, 3, -4, -3), Qt::AlignCenter | Qt::TextWordWrap,
                                 label.text);
                painter.end();
                return image;
            },
            [this, label](QImage image) {
                pendingPlaceholderLabels.remove(label);
                if (image.isNull())
                    return;
                const qsizetype bytes = image.sizeInBytes();
                if (placeholderLabels.insert(label, new QImage(std::move(image)), bytes)
                    && targetOpacity > 0)
                    queuePreviewRendering(cellClip().toAlignedRect());
            },
            -1);
    return { };
}

// SVG font fallback can hold Qt's font database lock on a decoder thread.
// Cache the entire ordinal alphabet so even unseen indices need no font lookup.
QVThumbnailStrip::OrdinalGlyphs QVThumbnailStrip::makeOrdinalGlyphs(QFont captionFont, qreal scale,
                                                                    const QColor &foreground)
{
    OrdinalGlyphs glyphs;
    captionFont.setPixelSize(11);
    const QFontMetricsF metrics(captionFont);
    // '/' immediately precedes '0' through '9' in Unicode.
    for (size_t i = 0; i < glyphs.size(); ++i) {
        const QChar character(char16_t(u'/' + i));
        auto &glyph = glyphs[i];
        glyph.advance = metrics.horizontalAdvance(character);
        const QSize pixels(qCeil((glyph.advance + 4) * scale), qCeil(CaptionHeight * scale));
        glyph.image = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        glyph.image.setDevicePixelRatio(scale);
        glyph.image.fill(Qt::transparent);
        QPainter painter(&glyph.image);
        painter.setFont(captionFont);
        painter.setPen(foreground);
        painter.drawText(QRectF(2, 0, glyph.advance + 2, CaptionHeight),
                         Qt::AlignLeft | Qt::AlignVCenter, QString(character));
    }
    return glyphs;
}

void QVThumbnailStrip::drawOrdinal(QPainter &painter, const QRectF &caption,
                                   const QString &ordinal) const
{
    qreal width = 0;
    for (const auto character : ordinal)
        width += ordinalGlyphs[character.unicode() - u'/'].advance;
    const qreal scale = painter.device()->devicePixelRatioF();
    qreal x = caption.center().x() - width / 2;
    for (const auto character : ordinal) {
        const auto &glyph = ordinalGlyphs[character.unicode() - u'/'];
        painter.drawImage(QPointF(qRound(x * scale) / scale - 2, caption.top()), glyph.image);
        x += glyph.advance;
    }
}

void QVThumbnailStrip::drawContent(QPainter &painter) const
{
    painter.drawImage(QPoint(), background);
    painter.save();
    painter.setClipRect(cellClip().translated(-panel.topLeft()), Qt::IntersectClip);
    for (const auto &cell : visibleCells) {
        if (!cell.tile.isNull() && cellClip().intersects(cell.rect))
            painter.drawImage(itemRect(cell).translated(-panel.topLeft()), cell.tile);
    }
    painter.restore();
}

void QVThumbnailStrip::queuePreviewRendering(const QRect &changedCell, const bool immediate)
{
    pendingPreviewDamage |= changedCell;
    if (scrollRenderQueued)
        return;
    if (immediate) {
        // A completed batch only needs event-loop coalescing.
        if (!previewRenderTimer.isActive() || previewRenderTimer.interval() != 0)
            previewRenderTimer.start(0);
    } else if (!previewRenderTimer.isActive()) {
        previewRenderTimer.start(PreviewRenderIntervalMs);
    }
}

void QVThumbnailStrip::updateRendering(const bool contentChanged, QRect changedCell)
{
    if (contentChanged && scrollPreviewsPending && targetOpacity > 0)
        requestPreviews();
    if (contentChanged && !pendingPreviewDamage.isNull()) {
        if (!changedCell.isNull())
            changedCell |= pendingPreviewDamage;
        previewRenderTimer.stop();
        pendingPreviewDamage = { };
    }
    if (panel.isEmpty() || (isHidden() && targetOpacity <= 0))
        return;
    const bool native = presentation.usesNativeHDRNavigationOverlay();
    bool redrawAll = changedCell.isNull();
    if (contentChanged || background.isNull()) {
        const qreal scale = view->viewport()->devicePixelRatioF();
        const QSize pixels(qCeil(panel.width() * scale), qCeil(panel.height() * scale));
        const bool dark = QVCocoaFunctions::resolvedTheme(theme) == Qv::Theme::Dark;
        const QColor foreground = dark ? QColor(250, 250, 250) : QColor(24, 24, 28);
        const auto focus = palette().color(QPalette::Highlight);
        QColor tint = dark ? QColor(22, 22, 24) : QColor(248, 248, 250);
        tint.setAlpha(QVCocoaFunctions::reduceThumbnailTransparency() ? 255 : 226);
        const bool glyphsChanged = panelForeground != foreground || ordinalFont != font()
                || ordinalGlyphs.front().image.devicePixelRatioF() != scale
                || ordinalGlyphs.front().image.isNull();
        const bool textChanged = glyphsChanged || panelFocus != focus;
        if (glyphsChanged) {
            ordinalFont = font();
            ordinalGlyphs = makeOrdinalGlyphs(ordinalFont, scale, foreground);
        }
        if (background.isNull() || background.size() != pixels
            || background.devicePixelRatioF() != scale || panelTint != tint) {
            background = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
            background.setDevicePixelRatio(scale);
            background.setColorSpace(QColorSpace::SRgb);
            background.fill(Qt::transparent);
            QPainter painter(&background);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(tint);
            painter.drawRoundedRect(QRectF(QPointF(), panel.size()), 10, 10);
            panelTint = tint;
            redrawAll = true;
#ifdef FOVELLE_HDR_SURFACE_TESTING
            ++backgroundRasters;
#endif
        }
        panelForeground = foreground;
        panelFocus = focus;
        redrawAll |= textChanged;

        const QRectF clip = cellClip();
        selectionRect = { };
        for (int i = 0; i < visibleCells.size(); ++i) {
            auto &cell = visibleCells[i];
            if (cell.index < 0 || !clip.intersects(cell.rect))
                continue;
            const bool hovered = i == hoverSlot;
            const bool focused = i == focusSlot;
            if (cell.index == currentIndex && !focused)
                selectionRect = cell.rect.adjusted(1, 1, -1, -1).translated(-panel.topLeft());
            const bool waiting = cell.path == waitingPath;
            const int style = 8 * int(cell.status == PreviewStatus::Unavailable) + int(hovered)
                    + 2 * int(focused) + 4 * int(waiting);
            const auto label =
                    cell.preview.isNull() ? placeholderLabel(cell, scale, foreground) : QImage();
            const auto source = cell.preview.isNull() ? label.cacheKey() : cell.preview.cacheKey();
            const QRectF tileRect(QPointF(), itemRect(cell).size());
            const QSize tilePixels(qCeil(tileRect.width() * scale),
                                   qCeil(tileRect.height() * scale));
            if (!textChanged && cell.tileSource == source && cell.tileStyle == style
                && !cell.tileOrdinal.isEmpty() && cell.tile.size() == tilePixels
                && cell.tile.devicePixelRatioF() == scale)
                continue;

            const auto tileBytes = ImageDecoding::estimate(tilePixels, 8, 4).bytes;
            cell.tileResources = QvImage::reserveResources(tileBytes, true);
            cell.tile = QImage(tilePixels, QImage::Format_ARGB32_Premultiplied);
            cell.tile.setDevicePixelRatio(scale);
            cell.tile.setColorSpace(QColorSpace::SRgb);
            cell.tile.fill(Qt::transparent);
            cell.tileStyle = style;
            cell.tileSource = source;
            cell.tileOrdinal = QStringLiteral("%1/%2").arg(cell.index + 1).arg(listingSize);
#ifdef FOVELLE_HDR_SURFACE_TESTING
            ++tileRasters;
#endif
            QPainter painter(&cell.tile);
            painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            const QRectF rect(QPointF(), cell.rect.size());
            QColor tile = foreground;
            tile.setAlpha(hovered ? 54 : 27);
            painter.setPen(Qt::NoPen);
            painter.setBrush(tile);
            painter.drawRoundedRect(rect, 4, 4);

            if (!cell.preview.isNull()) {
                const auto size =
                        QSizeF(cell.preview.size())
                                .scaled(rect.adjusted(3, 3, -3, -3).size(), Qt::KeepAspectRatio);
                const QRectF dest(rect.center() - QPointF(size.width(), size.height()) / 2, size);
                painter.drawImage(dest, cell.preview);
            } else if (!label.isNull())
                painter.drawImage(QPointF(), label);
            drawOrdinal(painter, QRectF(0, rect.height(), rect.width(), CaptionHeight),
                        cell.tileOrdinal);
            if (focused) {
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(focus, 2));
                painter.drawRoundedRect(rect.adjusted(1, 1, -1, -1), 4, 4);
            }
            if (waiting) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(focus);
                painter.drawEllipse(rect.topRight() + QPointF(-7, 7), 3, 3);
            }
        }
    }

    if (contentChanged && geometry() != panel)
        setGeometry(panel);
    if ((opacityValue > 0 || targetOpacity > 0) && isHidden()) {
        show();
        raise();
        // panelRect() becomes non-empty only after show(), including on re-open.
        emit overlayGeometryChanged();
    }
    if (native) {
        if (contentChanged || !nativeSurface) {
            const auto clip = cellClip();
            QList<ThumbnailTile> tiles;
            for (const auto &cell : visibleCells) {
                if (!cell.tile.isNull() && clip.intersects(cell.rect))
                    tiles.append({ itemRect(cell), cell.tile });
            }
            presentation.setNativeThumbnailContent(panel, background, clip, tiles);
        }
        if (contentChanged || !nativeSurface)
            presentation.setNativeThumbnailSelection(selectionRect, panelForeground,
                                                     selectionProgress);
        presentation.setNativeThumbnailOpacity(opacityValue);
    } else if (nativeSurface) {
        presentation.clearNativeThumbnailSurface();
    }
    nativeSurface = native;
    const bool active = targetOpacity > 0 && opacityValue > 0.001;
    if ((contentChanged && active) || accessibilityActive != active) {
        const bool activationChanged = accessibilityActive != active;
        accessibilityActive = active;
        syncAccessibleButtons(activationChanged ? QRect() : changedCell);
    }
    if (!native) {
        const QRect dirty = redrawAll
                ? rect()
                : changedCell.intersected(cellClip().toAlignedRect()).translated(-panel.topLeft());
        // Qt painting applies opacity to each draw. Flatten the overlapping
        // pieces only while a group opacity is needed and patch dirty pixels
        // when a tile changes during that animation.
        if (opacityValue <= 0 || opacityValue >= 1) {
            animatedContent = { };
        } else {
            const bool allocate = animatedContent.size() != background.size()
                    || animatedContent.devicePixelRatioF() != background.devicePixelRatioF();
            if (allocate) {
                animatedContent = QImage(background.size(), background.format());
                animatedContent.setDevicePixelRatio(background.devicePixelRatioF());
                animatedContent.setColorSpace(background.colorSpace());
                animatedContent.fill(Qt::transparent);
            }
            if (allocate || contentChanged) {
                QPainter painter(&animatedContent);
                if (!allocate)
                    painter.setClipRect(dirty);
                painter.setCompositionMode(QPainter::CompositionMode_Source);
                painter.fillRect(rect(), Qt::transparent);
                painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                drawContent(painter);
            }
        }
        update(dirty);
    } else {
        animatedContent = { };
    }
#ifdef FOVELLE_HDR_SURFACE_TESTING
    if (onStripSubmit && targetOpacity > 0)
        onStripSubmit(native);
#endif
}

void QVThumbnailStrip::syncAccessibleButtons(const QRect &changedCell)
{
    while (accessibleButtons.size() < visibleCells.size()) {
        const int index = accessibleButtons.size();
        auto *button = new ThumbnailAccessibleButton(this);
        connect(button, &QPushButton::clicked, this, [this, index] { activate(index); });
        accessibleButtons.append(button);
    }
    const bool enabled = targetOpacity > 0 && opacityValue > 0.001 && !blocked() && entriesReady();
    const auto &listing = imageCore.getCurrentFileDetails().folderFileInfoList;
    for (int i = 0; i < accessibleButtons.size(); ++i) {
        auto *button = accessibleButtons.at(i);
        if (!enabled || i >= visibleCells.size() || visibleCells.at(i).index < 0
            || !cellClip().intersects(visibleCells.at(i).rect)) {
            button->hide();
            continue;
        }
        const auto &cell = visibleCells.at(i);
        if (!changedCell.isNull() && !changedCell.intersects(cell.rect.toAlignedRect()))
            continue;
        auto *accessible = static_cast<ThumbnailAccessibleButton *>(button);
        if (accessible->path != cell.path || accessible->index != cell.index
            || accessible->listingSize != listingSize || accessible->current != currentIndex
            || accessible->root != listing.getBaseDir()) {
            accessible->path = cell.path;
            accessible->index = cell.index;
            accessible->listingSize = listingSize;
            accessible->current = currentIndex;
            accessible->root = listing.getBaseDir();
            const QString name = QDir(accessible->root).relativeFilePath(cell.path);
            button->setAccessibleName(
                    frameStrip ? (cell.index == currentIndex ? tr("Current frame, %1 of %2")
                                                             : tr("Frame %1 of %2"))
                                         .arg(cell.index + 1)
                                         .arg(listingSize)
                            : cell.index == currentIndex
                            ? tr("%1, current image, %2 of %3")
                                      .arg(name)
                                      .arg(cell.index + 1)
                                      .arg(listingSize)
                            : tr("%1, %2 of %3").arg(name).arg(cell.index + 1).arg(listingSize));
        }
        if (accessible->status != cell.status) {
            accessible->status = cell.status;
            button->setAccessibleDescription(previewStatusText(cell.status));
        }
        const auto geometry =
                itemRect(cell).intersected(cellClip()).toAlignedRect().translated(-panel.topLeft());
        if (button->geometry() != geometry)
            button->setGeometry(geometry);
        button->setEnabled(waitingPath.isEmpty());
        button->show();
    }
    QWidget *focused = enabled && focusSlot >= 0 ? accessibleButtons.value(focusSlot) : nullptr;
    if (focused && focused != reportedAccessibleFocus) {
        QAccessibleEvent event(focused, QAccessible::Focus);
        QAccessible::updateAccessibility(&event);
    }
    reportedAccessibleFocus = focused;
}

void QVThumbnailStrip::paintEvent(QPaintEvent *)
{
    if (presentation.usesNativeHDRNavigationOverlay() || background.isNull())
        return;
    QPainter painter(this);
    painter.setOpacity(opacityValue);
    if (animatedContent.isNull())
        drawContent(painter);
    else
        painter.drawImage(QPoint(), animatedContent);
    if (!selectionRect.isEmpty()) {
        painter.setClipRect(cellClip().translated(-panel.topLeft()), Qt::IntersectClip);
        painter.setOpacity(opacityValue * selectionProgress);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(panelForeground, 2));
        painter.drawRoundedRect(selectionRect, 4, 4);
    }
}

bool QVThumbnailStrip::eventFilter(QObject *watched, QEvent *event)
{
    const auto type = event->type();
    if (watched == window && (type == QEvent::WindowActivate || type == QEvent::Move)) {
        updatePointer(view->viewport()->mapFromGlobal(QCursor::pos()), true);
    }
    if (type == QEvent::Leave && (watched == window || watched == view->viewport()))
        updatePointer({ -1, -1 }, false);
    if (watched == window
        && (type == QEvent::WindowDeactivate || type == QEvent::Hide || type == QEvent::Close)) {
        lastPointer = { -1, -1 };
        focusRequested = false;
        dragActive = false;
        fileDragActive = false;
        ownsPress = false;
        wheelSequenceTimer.stop();
        nativeSequenceTimer.stop();
        gestureTimer.stop();
        wheelOwner = ScrollOwner::None;
        unphasedWheelTime.invalidate();
        nativeGestureOwner = ScrollOwner::None;
        cancelActivation();
        hideImmediately(type == QEvent::Hide || type == QEvent::Close);
    }
    if (watched == qApp && type == QEvent::DynamicPropertyChange) {
        const auto *change = static_cast<QDynamicPropertyChangeEvent *>(event);
        if (change->propertyName() == "fovelleNativeMenuTracking") {
            if (qApp->property("fovelleNativeMenuTracking").toBool()) {
                hideImmediately();
            } else if (focusRequested) {
                QTimer::singleShot(0, this, [this] {
                    if (focusRequested)
                        focusStrip();
                });
            } else {
                updatePointer(lastPointer, true);
            }
        } else if (change->propertyName() == "fovelleAccessibilityDisplayRevision") {
            if (QVCocoaFunctions::reduceThumbnailMotion()) {
                finishTransition();
                if (fade.state() == QAbstractAnimation::Running) {
                    fade.stop();
                    if (targetOpacity == 0)
                        hideImmediately();
                    else
                        opacityValue = targetOpacity;
                }
            }
            updateRendering(true);
        }
    }
    if (watched == view->horizontalScrollBar() || watched == view->verticalScrollBar()) {
        if (type == QEvent::Enter) {
            updatePointer({ -1, -1 }, false);
        } else if (type == QEvent::MouseButtonPress) {
            dragActive = true;
            hideImmediately();
        } else if (type == QEvent::MouseButtonRelease || type == QEvent::UngrabMouse) {
            dragActive = false;
        }
    }
    if (watched == view->viewport()) {
        if (type == QEvent::Resize || type == QEvent::PaletteChange
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
            || type == QEvent::DevicePixelRatioChange
#endif
        )
            QTimer::singleShot(0, this, &QVThumbnailStrip::refresh);
        if (type == QEvent::Enter)
            updatePointer(static_cast<QEnterEvent *>(event)->position().toPoint(), true);
        if (type == QEvent::UngrabMouse) {
            pressedSlot = -1;
            ownsPress = false;
            dragActive = false;
        }
        if (type == QEvent::DragEnter || type == QEvent::DragMove) {
            fileDragActive = true;
            hideImmediately();
        } else if (type == QEvent::DragLeave || type == QEvent::Drop) {
            fileDragActive = false;
        }
        if (type == QEvent::NativeGesture) {
            auto *gesture = static_cast<QNativeGestureEvent *>(event);
            const auto gestureType = gesture->gestureType();
            const bool begin = gestureType == Qt::BeginNativeGesture;
            if (peer) {
                const bool tails =
                        gestureType == Qt::PanNativeGesture || gestureType == Qt::EndNativeGesture;
                const bool owned = nativeGestureOwner == ScrollOwner::Strip
                        || (tails && nativeGestureOwner == ScrollOwner::ExpiredStrip);
                const bool ownedByPeer = peer->nativeGestureOwner == ScrollOwner::Strip
                        || (tails && peer->nativeGestureOwner == ScrollOwner::ExpiredStrip);
                if ((begin || !owned)
                    && (peer->canBrowseAt(gesture->position()) || (!begin && ownedByPeer)))
                    return false;
                if (begin && canBrowseAt(gesture->position())) {
                    peer->nativeGestureOwner = ScrollOwner::None;
                    peer->nativeSequenceTimer.stop();
                }
            }
            if (handleNativeBrowse(gesture))
                return true;
            if (gesture->gestureType() != Qt::BeginNativeGesture
                && gesture->gestureType() != Qt::EndNativeGesture) {
                lastPointer = gesture->position().toPoint();
                gestureTimer.start(250);
                hideImmediately();
            }
        }
        if (type == QEvent::Wheel) {
            auto *wheel = static_cast<QWheelEvent *>(event);
            const auto phase = wheel->phase();
            const bool ongoing = phase != Qt::ScrollBegin && phase != Qt::NoScrollPhase;
            if (peer) {
                const bool owned =
                        wheelOwner == ScrollOwner::Strip || wheelOwner == ScrollOwner::ExpiredStrip;
                const bool ownedByPeer = peer->wheelOwner == ScrollOwner::Strip
                        || peer->wheelOwner == ScrollOwner::ExpiredStrip;
                if ((!ongoing || !owned)
                    && (peer->canBrowseAt(wheel->position()) || (ongoing && ownedByPeer)))
                    return false;
            }
            const auto *device = wheel->device();
            const bool precise = phase != Qt::NoScrollPhase
                    || (device
                        && (device->type() == QInputDevice::DeviceType::TouchPad
                            || device->capabilities().testFlag(
                                    QInputDevice::Capability::PixelScroll)));
            const bool pixel = !wheel->pixelDelta().isNull();
            const QPoint delta = pixel ? wheel->pixelDelta() : wheel->angleDelta();
            if (handleWheel(wheel->position(), delta, phase, pixel, precise)) {
                wheel->accept();
                return true;
            }
            if (wheel->phase() != Qt::NoScrollPhase) {
                lastPointer = wheel->position().toPoint();
                gestureTimer.start(wheel->phase() == Qt::ScrollEnd ? 80 : 250);
                hideImmediately();
            }
        }
        if (type == QEvent::ToolTip) {
            auto *help = static_cast<QHelpEvent *>(event);
            if (isVisible() && hitTest(help->pos())) {
                const auto &cell = visibleCells.at(slotAt(help->pos()));
                const auto &listing = imageCore.getCurrentFileDetails().folderFileInfoList;
                QString tooltip = frameStrip
                        ? cell.tileOrdinal
                        : QDir(listing.getBaseDir()).relativeFilePath(cell.path);
                const auto status = previewStatusText(cell.status);
                if (!status.isEmpty())
                    tooltip += QLatin1Char('\n') + status;
                toolTipArea = itemRect(cell).intersected(cellClip()).toAlignedRect();
                toolTipText = tooltip;
                QToolTip::showText(help->globalPos(), tooltip, this,
                                   toolTipArea.translated(-panel.topLeft()));
                // Qt may reuse a tip created for another widget without reparenting it.
                toolTipWindow.clear();
                for (auto *widget : QApplication::topLevelWidgets()) {
                    if (widget->windowType() != Qt::ToolTip || !widget->isVisible())
                        continue;
                    const auto *label = qobject_cast<QLabel *>(widget);
                    if (label && label->text() == tooltip) {
                        toolTipWindow = widget;
                        break;
                    }
                }
                return true;
            }
        }
    }

    const bool viewportInput = watched == view->viewport() || watched == view;
    if (viewportInput
        && (type == QEvent::MouseMove || type == QEvent::MouseButtonPress
            || type == QEvent::MouseButtonRelease || type == QEvent::MouseButtonDblClick)) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const auto *widget = static_cast<QWidget *>(watched);
        const QPoint pos =
                view->viewport()->mapFromGlobal(widget->mapToGlobal(mouse->position().toPoint()));
        if (type == QEvent::MouseMove) {
            if (ownsPress) {
                if ((pos - pressedPosition).manhattanLength() > QApplication::startDragDistance()
                    || pressedSlot != slotAt(pos))
                    pressedSlot = -1;
                if (mouse->buttons().testFlag(Qt::LeftButton))
                    return true;
                ownsPress = false;
                retryPeerHover();
            }
            if (dragActive && mouse->buttons() == Qt::NoButton)
                dragActive = false;
            updatePointer(pos, mouse->buttons() == Qt::NoButton);
        } else if (mouse->button() == Qt::LeftButton) {
            if (peer && !ownsPress && (peer->ownsPress || peer->hitTest(pos)))
                return false;
            if (type == QEvent::MouseButtonRelease && ownsPress) {
                ownsPress = false;
                const int slot = pressedSlot;
                pressedSlot = -1;
                if (hitTest(pos) && slot == slotAt(pos))
                    activate(slot);
                updatePointer(pos, true);
                if (peer)
                    peer->updatePointer(pos, true);
                return true;
            }
            if (type != QEvent::MouseButtonRelease && mouse->modifiers() == Qt::NoModifier
                && canBrowseAt(pos) && slotAt(pos) >= 0) {
                ownsPress = true;
                pressedSlot = type == QEvent::MouseButtonPress && hitTest(pos) ? slotAt(pos) : -1;
                pressedPosition = pos;
                return true;
            }
            if (type != QEvent::MouseButtonRelease) {
                dragActive = true;
                hideImmediately();
            } else {
                dragActive = false;
                updatePointer(pos, true);
            }
        }
    }

    if (focusSlot >= 0 && (type == QEvent::ShortcutOverride || type == QEvent::KeyPress)) {
        auto *widget = qobject_cast<QWidget *>(watched);
        if (!widget || widget->window() != window)
            return false;
        auto *key = static_cast<QKeyEvent *>(event);
        const int code = key->key();
        if (code == Qt::Key_Left || code == Qt::Key_Right || code == Qt::Key_Return
            || code == Qt::Key_Enter || code == Qt::Key_Space || code == Qt::Key_Escape) {
            event->accept();
            if (type == QEvent::KeyPress) {
                if (code == Qt::Key_Escape)
                    dismissFocus();
                else if (code == Qt::Key_Return || code == Qt::Key_Enter || code == Qt::Key_Space)
                    activate(focusSlot);
                else
                    moveFocus(code == Qt::Key_Left ? -1 : 1);
            }
            return true;
        }
        if (type == QEvent::KeyPress && (code == Qt::Key_Tab || code == Qt::Key_Backtab))
            dismissFocus();
    }
    return false;
}
