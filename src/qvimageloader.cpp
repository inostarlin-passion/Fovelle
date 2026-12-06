#include "qvimageloader.h"
#include "imagedecoding.h"
#include "fileversion.h"
#include "svgcolor.h"
#include "cocoaimagedecoder.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QSvgRenderer>
#include <QPointer>
#include <QTimer>

#include <limits>
#include <new>

namespace {
constexpr qint64 MaxVectorSourceBytes = 256LL * 1024LL * 1024LL;
constexpr int VectorPreviewLargestDimension = 512;
constexpr quint64 MiB = 1024 * 1024;

QString entryKey(const QString &path, int dimension, int index)
{
    return QString::number(dimension) + '/' + QString::number(index) + '/' + path;
}

template <class T>
std::shared_ptr<T> retainSource(const std::shared_ptr<T> &image,
                                const std::shared_ptr<void> &sourceLifetime)
{
    if (!image || !sourceLifetime)
        return image;
    struct Owner
    {
        std::shared_ptr<void> sourceLifetime;
        std::shared_ptr<T> image;
    };
    return { std::make_shared<Owner>(Owner{ sourceLifetime, image }), image.get() };
}
} // namespace

// All subscriptions are managed on the GUI thread. Only a single scheduled
// invocation can claim a task, even when it is also queued on the visible lane.
struct QVImageLoader::DecodeTask
{
    using Callback = std::function<void(const Result &, bool, bool)>;
    QHash<QVImageLoader *, Callback> subscribers;
    std::optional<Result> preview;
    std::atomic<int> priority{ 0 };
    std::atomic<bool> claimed{ false };
    QvAsync::Ticket ticket = std::make_shared<QvAsync::State>();
    std::function<void()> work;
    std::atomic<bool> keepRunning{ false };
    QString identity;

    static QHash<QString, std::weak_ptr<DecodeTask>> &registry()
    {
        static QHash<QString, std::weak_ptr<DecodeTask>> active;
        return active;
    }

    // One relay belongs to the registry, so work can migrate between windows.
    static QObject &receiver()
    {
        static auto *receiver = new QObject(QCoreApplication::instance());
        return *receiver;
    }

    static void schedule(const std::shared_ptr<DecodeTask> &task, int priority)
    {
        QvAsync::schedule(
                [task] {
                    if (!task->claimed.exchange(true) && !task->ticket->canceled)
                        task->work();
                },
                -priority, priority > 0 ? QvAsync::Lane::Shared : QvAsync::Lane::Foreground);
    }

    void notify(const Result &result, bool changed, bool final)
    {
        if (!final)
            preview = result;
        const auto callbacks = subscribers;
        if (final)
            subscribers.clear();
        for (const auto &callback : callbacks)
            callback(result, changed, final);
    }
};

QVImageLoader::QVImageLoader(QObject *parent, ReadFunction read)
    : QObject(parent), readFunction(std::move(read))
{
    auto *pressureTimer = new QTimer(this);
    pressureTimer->setInterval(250);
    connect(pressureTimer, &QTimer::timeout, this, [this] {
        if (!QvImage::underMemoryPressure() && QvImage::speculativeHeadroom() > 0)
            return;
        for (auto it = entries.begin(); it != entries.end();) {
            if (it->priority > 0 && (!pendingRequest || pendingRequest->key != it.key())) {
                detach(*it);
                it = entries.erase(it);
            } else {
                ++it;
            }
        }
    });
    pressureTimer->start();
}

QVImageLoader::~QVImageLoader()
{
    shutdownAsyncWork();
}

void QVImageLoader::shutdownAsyncWork()
{
    if (asyncWorkShutDown)
        return;
    asyncWorkShutDown = true;
    clear();
}

void QVImageLoader::setLargestDimension(const int value)
{
    largestDimension = value;
}

quint64 QVImageLoader::requestImage(const QString &absoluteFilePath, const bool forceReload,
                                    std::shared_ptr<void> sourceLifetime, int imageIndex)
{
    QvAsync::cancel(foregroundValidationTicket);
    foregroundValidationTicket.reset();
    if (asyncWorkShutDown)
        return 0;
    return request(normalizePath(absoluteFilePath), forceReload, std::move(sourceLifetime),
                   imageIndex, ++nextRequestId);
}

quint64 QVImageLoader::request(const QString &path, bool forceReload,
                               std::shared_ptr<void> sourceLifetime, int imageIndex,
                               quint64 requestId, QByteArray expectedVersion)
{
    const auto key = entryKey(path, largestDimension, imageIndex);
    auto &entry = entries[key];
    entry.path = path;
    entry.dimension = largestDimension;
    entry.imageIndex = imageIndex;
    entry.priority = 0;
    entry.deliveredPreview = false;
    if (sourceLifetime)
        entry.sourceLifetime = std::move(sourceLifetime);

    pendingRequest = PendingRequest{ requestId, key, std::move(expectedVersion) };
    if (entry.state == State::Loading) {
        auto task = entry.task;
        entry.reloadAfterFinish |= forceReload;
        if (task->priority.exchange(0) > 0 && !task->claimed)
            DecodeTask::schedule(task, 0);
        if (task->preview && !forceReload) {
            QTimer::singleShot(0, this, [this, key, requestId, task] {
                if (pendingRequest && pendingRequest->id == requestId && task->preview)
                    offerPreview(key, *task->preview);
            });
        }
    } else if (entry.state == State::Cached) {
        const auto &result = *entry.result;
        if (forceReload || result.errorData || result.fileVersionStamp.isEmpty()) {
            entry.state = State::Queued;
            entry.result.reset();
        } else {
            queueCachedDelivery(requestId, key);
        }
    }

    cancelUnwantedJobs();
    startReadyJobs();
    return requestId;
}

QByteArray QVImageLoader::fileVersion(const QString &path)
{
    return QvFile::version(path);
}

quint64 QVImageLoader::requestVersionedImage(const QString &path, const QByteArray &version,
                                             VersionReader readVersion)
{
    if (asyncWorkShutDown)
        return 0;
    QvAsync::cancel(foregroundValidationTicket);
    const auto requestId = ++nextRequestId;
    const auto normalized = normalizePath(path);
    const auto key = entryKey(normalized, largestDimension, -1);
    pendingRequest = PendingRequest{ requestId, key, version, true };
    cancelUnwantedJobs();
    foregroundValidationTicket = QvAsync::run(
            *this,
            [normalized, readVersion = std::move(readVersion)] { return readVersion(normalized); },
            [this, normalized, version, requestId](const QByteArray &verified) {
                foregroundValidationTicket.reset();
                if (!pendingRequest || pendingRequest->id != requestId)
                    return;
                if (verified.isEmpty() || (!version.isEmpty() && verified != version)) {
                    Result rejected;
                    rejected.absoluteFilePath = normalized;
                    rejected.versionMismatch = true;
                    rejected.versionUnavailable = verified.isEmpty();
                    pendingRequest.reset();
                    emit imageReady(requestId, rejected);
                    return;
                }
                emit versionedImageVerified(requestId);
                if (pendingRequest && pendingRequest->id == requestId)
                    request(normalized, false, { }, -1, requestId, verified);
            },
            0, QvAsync::Lane::ThumbnailActivation);
    return requestId;
}

void QVImageLoader::cancelPendingRequest()
{
    QvAsync::cancel(foregroundValidationTicket);
    foregroundValidationTicket.reset();
    pendingRequest.reset();
    cancelUnwantedJobs();
}

void QVImageLoader::clear()
{
    displayedPath.clear();
    cancelPendingRequest();
    for (auto &entry : entries)
        detach(entry);
    entries.clear();
}

QString QVImageLoader::normalizePath(const QString &path)
{
    return QFileInfo(path).absoluteFilePath();
}

QVImageLoader::PreloadAdmission
QVImageLoader::preloadAdmissionForFile(const QString &absoluteFilePath, int imageIndex)
{
    PreloadAdmission admission;
    admission.fileSize = QFileInfo(absoluteFilePath).size();
    const auto native = QVCocoaFunctions::probeImage(absoluteFilePath, imageIndex);
    ImageDecoding::Reader reader(absoluteFilePath, ImageDecoding::Orientation::Encoded);
    const auto format = reader.qtReader().format();
    const bool vector = format == "svg" || format == "svgz"
            || absoluteFilePath.endsWith(QStringLiteral(".eps"), Qt::CaseInsensitive);

    admission.pixelSize = native.dimensions.oriented.isEmpty() ? native.dimensions.source
                                                               : native.dimensions.oriented;
    if (ImageDecoding::estimate(admission.pixelSize, 1).state == ImageDecoding::SizeState::Unknown
        && !native.mayUseHDR)
        admission.pixelSize = reader.size();
    const auto qtFormat = !native.recognized && !vector ? reader.qtReader().imageFormat()
                                                        : QImage::Format_Invalid;
    const quint64 qtBytes = qtFormat == QImage::Format_Invalid
            ? 0
            : (QImage::toPixelFormat(qtFormat).bitsPerPixel() + 7) / 8;
    const quint64 outputBytes = vector || native.mayUseHDR ? 8 : qMax(quint64(4), qtBytes);
    const auto output = vector && !admission.pixelSize.isEmpty()
            ? admission.pixelSize.scaled(VectorPreviewLargestDimension,
                                         VectorPreviewLargestDimension, Qt::KeepAspectRatio)
            : admission.pixelSize;
    const auto footprint = ImageDecoding::estimate(output, outputBytes * 4, 256);
    const auto decoded = ImageDecoding::estimate(output, outputBytes, 4);
    admission.sizeState = footprint.state;
    admission.estimatedDecodedBytes = decoded.bytes;
    const auto sourceWork = quint64(qMax<qint64>(0, admission.fileSize));
    // Unknown raster decodes start with a conservative reservation. Format
    // allocators and measured surfaces refine it when the pixels arrive.
    const quint64 raster = vector ? 40 * MiB : native.mayUseHDR ? 256 * MiB : 96 * MiB;
    const quint64 pixels =
            footprint.state == ImageDecoding::SizeState::Known ? footprint.bytes : raster;
    if (footprint.state == ImageDecoding::SizeState::Invalid) {
        admission.allowed = false;
        admission.reason = QStringLiteral("invalid-dimensions");
    } else if (footprint.state == ImageDecoding::SizeState::Overflow
               || pixels > std::numeric_limits<quint64>::max() - sourceWork) {
        admission.allowed = false;
        admission.sizeState = ImageDecoding::SizeState::Overflow;
        admission.reason = QStringLiteral("decoded-byte-overflow");
    } else {
        admission.peakBytes = pixels + sourceWork;
    }
    return admission;
}

QVImageLoader::Result QVImageLoader::readComparisonImage(const QString &path)
{
    const auto reject = [&path](const QString &reason) {
        Result result;
        result.absoluteFilePath = path;
        result.errorData = ErrorData{ 0, reason };
        return result;
    };

    try {
        const QByteArray version = fileVersion(path);
        if (version.isEmpty())
            return reject(tr("Unable to read this file."));

        if (QvAsync::isCanceled() || fileVersion(path) != version)
            return reject(tr("The file changed while it was being read. Select it again."));
        Result result = readFile(path, 2048, -1, 0);
        if (QvAsync::isCanceled() || fileVersion(path) != version)
            return reject(tr("The file changed while it was being read. Select it again."));
        if (result.errorData
            || (result.image.isNull() && !result.vectorImage.isValid() && !result.sdrImage
                && !result.hdrImage))
            return reject(tr("Unable to display this image."));

        result.fileVersionStamp = version;
        return result;
    } catch (const std::bad_alloc &) {
        return reject(tr("Not enough memory to load this image."));
    }
}

QVImageLoader::Result QVImageLoader::readThumbnailFallback(const QString &path,
                                                           int largestDimension)
{
    return readFile(path, largestDimension, -1, 1, { }, false, nullptr, true);
}

QVImageLoader::Result QVImageLoader::readFile(const QString &absoluteFilePath, int largestDimension,
                                              int imageIndex, const std::atomic<int> &priority,
                                              const PublishPreview &publish, bool hasPreview,
                                              std::atomic<bool> *uninterruptible,
                                              bool thumbnailOnly)
{
    if (QvAsync::isCanceled())
        return { };
    const QFileInfo fileInfo(absoluteFilePath);
    QElapsedTimer decodeTimer;
    decodeTimer.start();

    const auto admission = preloadAdmissionForFile(absoluteFilePath, imageIndex);
    const auto metadata = [&] {
        Result result;
        result.absoluteFilePath = fileInfo.absoluteFilePath();
        result.fileSize = fileInfo.size();
        result.lastModified = fileInfo.lastModified();
        result.sourceIsFile = fileInfo.isFile();
        return result;
    };
    if (!admission.allowed) {
        auto result = metadata();
        result.errorData = ErrorData{
            0,
            admission.sizeState == ImageDecoding::SizeState::Overflow
                    ? tr("The image dimensions exceed the decoder's addressable range.")
                    : tr("The image has invalid dimensions.")
        };
        return result;
    }

    const auto headroom = QvImage::speculativeHeadroom();
    const bool expensive = admission.peakBytes > qMin(headroom / 3, 192 * MiB);
    if (!hasPreview && publish && expensive && !admission.pixelSize.isEmpty()
        && !QvImage::underMemoryPressure()) {
        const bool background = priority.load() > 0;
        const auto previewPeak = qBound(72 * MiB, headroom / 8, 128 * MiB);
        auto previewResources = QvImage::reserveResources(previewPeak, !background);
        if (previewResources) {
            auto preview = metadata();
            preview.image = QVCocoaFunctions::readImageProxy(absoluteFilePath, 1024, imageIndex,
                                                             background, previewPeak);
            if (!preview.image.isNull()) {
                const auto native = QVCocoaFunctions::probeImage(absoluteFilePath, imageIndex);
                preview.previewOnly = true;
                preview.dimensions = native.dimensions;
                preview.dimensions.proxy = preview.image.size();
                if (preview.dimensions.oriented.isEmpty()) {
                    const bool transposed =
                            (admission.pixelSize.width() > admission.pixelSize.height())
                            != (preview.image.width() > preview.image.height());
                    preview.dimensions.oriented =
                            transposed ? admission.pixelSize.transposed() : admission.pixelSize;
                }
                preview.intrinsicSize = preview.dimensions.oriented;
                preview.imageIndex = native.count > 1 ? native.index : 0;
                preview.imageCount = native.count;
                previewResources->resize(quint64(preview.image.sizeInBytes()) * 2);
                preview.resources = std::move(previewResources);
                publish(std::move(preview));
            }
        }
    }
    if (QvAsync::isCanceled())
        return { };

    const bool speculative = priority.load() > 0;
    auto resources = speculative && admission.peakBytes > headroom / 2
            ? QvImage::ResourceReservation()
            : QvImage::reserveResources(admission.peakBytes, !speculative);
    if (!resources && priority.load() == 0)
        resources = QvImage::reserveResources(admission.peakBytes, true);
    if (!resources) {
        auto deferred = metadata();
        if (priority.load() > 0) {
            deferred.previewOnly = true;
            deferred.intrinsicSize = admission.pixelSize;
        } else {
            deferred.errorData = ErrorData{ 0, tr("Not enough memory to load this image.") };
        }
        return deferred;
    }

    if (uninterruptible)
        uninterruptible->store(true);
    if (QvAsync::isCanceled())
        return { };

    ImageDecoding::Reader decoder(absoluteFilePath);
    auto &imageReader = decoder.qtReader();

    bool isMultiFrameImage = false;
    const QVCocoaFunctions::NativeImageReadResult nativeResult =
            QVCocoaFunctions::readImageWithImageIO(absoluteFilePath, qMin(largestDimension, 2048),
                                                   imageIndex);
    if (QvAsync::isCanceled())
        return { };
    isMultiFrameImage = nativeResult.isMultiFrameImage;
    const bool useNativeImageIO = nativeResult.isImageIOType;
    const bool useQtFallback = nativeResult.allowsQtFallback && nativeResult.image.isNull()
            && !nativeResult.vectorImage.isValid() && !nativeResult.isRaw && !nativeResult.sdrImage
            && !nativeResult.hdrImage;
    QSize intrinsicSize = nativeResult.intrinsicSize;
    QvImage::Dimensions dimensions = nativeResult.dimensions;
    QImage image = nativeResult.image;
    Qv::VectorImageData vectorImage = nativeResult.vectorImage;
    QString errorString;

    if (useQtFallback && (imageReader.format() == "svg" || imageReader.format() == "svgz")
        && !imageReader.size().isEmpty()) {
        const QFileInfo vectorFileInfo(absoluteFilePath);
        QFile vectorFile(absoluteFilePath);
        if (vectorFileInfo.size() <= 0 || vectorFileInfo.size() > MaxVectorSourceBytes
            || !vectorFile.open(QIODevice::ReadOnly)) {
            errorString = vectorFileInfo.size() > MaxVectorSourceBytes
                    ? QStringLiteral("SVG source exceeds the safety limit")
                    : QStringLiteral("SVG source could not be opened");
        } else {
            QColorSpace svgSpace;
            const QByteArray svgData = QvColor::prepareSvg(vectorFile.readAll(), absoluteFilePath,
                                                           &svgSpace, &errorString);
            QSvgRenderer svgRenderer;
            const bool valid = !svgData.isEmpty() && svgRenderer.load(svgData);
            QSize svgSize = svgRenderer.defaultSize();
            if (svgSize.isEmpty() && svgRenderer.viewBoxF().isValid())
                svgSize = svgRenderer.viewBoxF().size().toSize();
            if (!valid || svgSize.isEmpty()) {
                if (errorString.isEmpty())
                    errorString = QStringLiteral("SVG document is invalid or has no drawable size");
            } else {
                intrinsicSize = svgSize;
                dimensions.source = svgSize;
                vectorImage.colorSpace = svgSpace;
                vectorImage.format = Qv::VectorImageFormat::Svg;
                vectorImage.encodedData = svgData;
                vectorImage.sourcePath = vectorFileInfo.absoluteFilePath();
                vectorImage.logicalSize = QSizeF(intrinsicSize);

                const int previewLimit =
                        qMax(1, qMin(largestDimension, VectorPreviewLargestDimension));
                const QSize previewSize =
                        intrinsicSize.scaled(previewLimit, previewLimit, Qt::KeepAspectRatio);
                image = QImage(previewSize, QImage::Format_RGBA64_Premultiplied);
                image.setColorSpace(svgSpace);
                if (!image.isNull()) {
                    image.fill(Qt::transparent);
                    QPainter previewPainter(&image);
                    svgRenderer.render(&previewPainter, QRectF(QPointF(), QSizeF(previewSize)));
                }
            }
        }
    } else if (useQtFallback) {
        isMultiFrameImage = !imageReader.supportsOption(QImageIOHandler::Animation)
                && imageReader.imageCount() > 1;
        const auto encodedSize = imageReader.size();
        const auto transformation = imageReader.transformation();
        auto decoded = decoder.decode();
        image = std::move(decoded.image);
        errorString = std::move(decoded.diagnostic);
        // Qt's metadata may be missing even though a full read succeeds.
        // A successful unscaled read can supply both axes of the source.
        if (!image.isNull()) {
            if (isMultiFrameImage) {
                // Qt-only ICO fallbacks select their largest representation.
                while (imageReader.jumpToNextImage()) {
                    QImage candidate = imageReader.read();
                    if (candidate.sizeInBytes() > image.sizeInBytes())
                        image = std::move(candidate);
                }
            }
            intrinsicSize = image.size();
            dimensions.source = !isMultiFrameImage && !encodedSize.isEmpty() ? encodedSize
                    : (transformation & QImageIOHandler::TransformationRotate90)
                    ? image.size().transposed()
                    : image.size();
        }
    }

    if (image.isNull() && useNativeImageIO && !nativeResult.errorString.isEmpty())
        errorString = nativeResult.errorString;

    Result result = metadata();
    result.cameraModel = nativeResult.cameraModel;
    // The container-level color parser reports primary-image evidence.
    // Alternate pages still carry their own decoder space and properties.
    if (nativeResult.imageIndex == 0)
        result.sourceColor = QvColor::readSource(absoluteFilePath);
    result.sourceColor.properties = nativeResult.fileProperties;
    result.sourceColor.decoderSpace = QvColor::spaceName(image.colorSpace());
    result.sourceColor.isRaw = nativeResult.isRaw;
    result.sourceColor.isVector = vectorImage.isValid();
    // A multi-resolution reader can choose a nonzero image. Do not reuse
    // container metadata for a different image index.
    if (isMultiFrameImage && useQtFallback)
        result.sourceColor = { };
    result.image = std::move(image);
    result.vectorImage = std::move(vectorImage);
    result.sdrImage = nativeResult.sdrImage;
    result.hdrImage = nativeResult.hdrImage;
    result.hdrMetadata = nativeResult.hdrMetadata;
    result.isMultiFrameImage = isMultiFrameImage;
    result.imageIndex = nativeResult.imageIndex;
    result.imageCount = nativeResult.imageCount;
    result.intrinsicSize = !intrinsicSize.isEmpty() ? intrinsicSize : QSize();
    dimensions.oriented = result.intrinsicSize;
    dimensions.proxy = result.image.size();
    const bool reduced = nativeResult.usedRawPreview && !result.sdrImage && !result.hdrImage;
    dimensions.decoded = result.sdrImage ? result.sdrImage->pixelSize()
            : result.hdrImage            ? result.hdrMetadata.pixelSize
            : reduced                    ? QSize()
                                         : result.image.size();
    if (dimensions.source.isEmpty() && !reduced)
        dimensions.source =
                !dimensions.decoded.isEmpty() ? dimensions.decoded : dimensions.oriented;
    if (reduced && dimensions.source.isEmpty())
        dimensions.oriented = { };
    result.dimensions = dimensions;

    if (result.image.isNull() && !result.vectorImage.isValid() && !result.sdrImage
        && !result.hdrImage)
        result.errorData = ErrorData{ imageReader.error(), errorString };
    if (!thumbnailOnly) {
        if (nativeResult.sequence) {
            result.playback.animated = true;
            result.playback.native = nativeResult.sequence;
        } else if (!result.errorData && !result.vectorImage.isValid() && !nativeResult.isRaw
                   && !nativeResult.hdrMetadata.sequencePreview && !isMultiFrameImage
                   && !QvAsync::isCanceled())
            result.playback = QVMovie::probePlayback(absoluteFilePath, imageReader);
        QVMovie::preparePlayback(result.playback, absoluteFilePath, result.image, result.hdrImage,
                                 nativeResult.firstFrameDelay, priority.load() > 0);
        if (result.playback.animated && !result.playback.preparedFrames.isEmpty())
            result.image = result.playback.preparedFrames.first().image;
        if (useQtFallback && !result.playback.animated && !result.vectorImage.isValid()
            && !result.image.isNull()) {
            // The same compositor path can pan a Qt-decoded monochrome or
            // palette image without repainting the QWidget backing store.
            result.sdrImage =
                    QVCocoaFunctions::createSDRImage(result.image, result.image.hasAlphaChannel());
        }
    }
    quint64 retained = result.playback.preparedBytes + quint64(result.image.sizeInBytes()) * 3
            + quint64(result.vectorImage.encodedData.size());
    retained += result.sdrImage ? result.sdrImage->retainedBytes() : 0;
    retained += result.hdrImage ? result.hdrImage->retainedBytes() : 0;
    if (priority.load() > 0 && !resources->tryResize(retained) && priority.load() > 0) {
        auto deferred = metadata();
        deferred.previewOnly = true;
        deferred.dimensions = result.dimensions;
        return deferred;
    }
    resources->resize(retained);
    result.resources = std::move(resources);
    result.decodeMilliseconds = decodeTimer.nsecsElapsed() / 1000000.0;

    return result;
}

bool QVImageLoader::isWanted(const QString &key, const Entry &entry) const
{
    return entry.desired || (pendingRequest && pendingRequest->key == key);
}

void QVImageLoader::detach(Entry &entry)
{
    if (!entry.task)
        return;
    auto task = std::exchange(entry.task, { });
    task->subscribers.remove(this);
    if (task->subscribers.isEmpty() && (!task->keepRunning || !task->claimed)) {
        QvAsync::cancel(task->ticket);
        auto &registry = DecodeTask::registry();
        if (registry.value(task->identity).lock() == task)
            registry.remove(task->identity);
    }
}

void QVImageLoader::setDesiredImages(const QList<DesiredImage> &desiredImages)
{
    if (asyncWorkShutDown)
        return;

    for (auto &entry : entries)
        entry.desired = false;
    for (const auto &desired : desiredImages) {
        const auto path = normalizePath(desired.absoluteFilePath);
        const auto key = entryKey(path, largestDimension, -1);
        auto &entry = entries[key];
        entry.path = path;
        entry.dimension = largestDimension;
        const int priority = pendingRequest && pendingRequest->key == key ? 0 : desired.priority;
        entry.priority = entry.desired ? qMin(entry.priority, priority) : priority;
        entry.desired = true;
    }
    cancelUnwantedJobs();
    startReadyJobs();
}

void QVImageLoader::offerPreview(const QString &key, const Result &result)
{
    auto entry = entries.find(key);
    if (entry == entries.end() || !pendingRequest || pendingRequest->validating
        || pendingRequest->key != key || entry->reloadAfterFinish || entry->deliveredPreview
        || result.image.isNull()
        || (!pendingRequest->expectedVersion.isEmpty()
            && pendingRequest->expectedVersion != result.fileVersionStamp))
        return;
    entry->deliveredPreview = true;
    emit imagePreviewReady(pendingRequest->id, result);
}

void QVImageLoader::queueCachedDelivery(quint64 requestId, const QString &key)
{
    const auto entry = entries.constFind(key);
    const auto path = entry->path;
    const auto version = entry->result->fileVersionStamp;
    foregroundValidationTicket = QvAsync::run(
            *this, [path, version] { return fileVersion(path) == version; },
            [this, requestId, key](bool matches) {
                foregroundValidationTicket.reset();
                if (!pendingRequest || pendingRequest->id != requestId)
                    return;
                auto entry = entries.find(key);
                if (entry == entries.end())
                    return;
                if (matches && !entry->result->previewOnly) {
                    deliverResult(requestId, key);
                    return;
                }
                if (matches) {
                    const auto preview = *entry->result;
                    offerPreview(key, preview);
                    if (!pendingRequest || pendingRequest->id != requestId)
                        return;
                    entry = entries.find(key);
                    if (entry == entries.end())
                        return;
                }
                entry->state = State::Queued;
                entry->result.reset();
                startReadyJobs();
            },
            0, QvAsync::Lane::Foreground);
}

void QVImageLoader::deliverResult(quint64 requestId, const QString &key)
{
    if (!pendingRequest || pendingRequest->validating || pendingRequest->id != requestId
        || pendingRequest->key != key)
        return;

    const auto entry = entries.find(key);
    if (entry == entries.end() || entry->state != State::Cached || !entry->result)
        return;

    Result result = *entry->result;
    if (!pendingRequest->expectedVersion.isEmpty()
        && pendingRequest->expectedVersion != result.fileVersionStamp) {
        result = { };
        result.absoluteFilePath = entry->path;
        result.versionMismatch = true;
    }
    pendingRequest.reset();
    if (!result.errorData && !result.versionMismatch)
        displayedPath = entry->path;
    if (entry->imageIndex >= 0)
        entry->priority = 1;
    emit imageReady(requestId, result);
    const auto cached = entries.find(key);
    if (cached != entries.end() && cached->imageIndex < 0 && cached->state == State::Cached
        && !isWanted(key, *cached))
        entries.erase(cached);
}

void QVImageLoader::cancelUnwantedJobs()
{
    for (auto it = entries.begin(); it != entries.end();) {
        const bool retainPage = it->imageIndex >= 0 && it->state == State::Cached
                && (it->path == displayedPath
                    || (pendingRequest && entries.value(pendingRequest->key).path == it->path));
        if (isWanted(it.key(), it.value()) || retainPage) {
            ++it;
        } else {
            detach(*it);
            it = entries.erase(it);
        }
    }
}

void QVImageLoader::startReadyJobs()
{
    QStringList pathsToStart;
    int nextPriority = std::numeric_limits<int>::max();
    int runningPriority = nextPriority;
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        if (!isWanted(it.key(), it.value()))
            continue;
        if (it->state == State::Loading)
            runningPriority = qMin(runningPriority, it->priority);
        if (it->state != State::Queued
            || (pendingRequest && pendingRequest->validating && pendingRequest->key == it.key()))
            continue;
        if (it->priority < nextPriority) {
            pathsToStart.clear();
            nextPriority = it->priority;
        }
        if (it->priority == nextPriority)
            pathsToStart.append(it.key());
    }
    if (runningPriority < nextPriority || (nextPriority > 0 && QvImage::underMemoryPressure()))
        return;

    for (const QString &key : std::as_const(pathsToStart))
        startJob(key);
}

void QVImageLoader::startJob(const QString &key)
{
    if (asyncWorkShutDown)
        return;
    auto entry = entries.find(key);
    if (entry == entries.end() || !isWanted(key, *entry) || entry->state != State::Queued)
        return;

    const auto path = entry->path;
    const int dimension = entry->dimension;
    const int imageIndex = entry->imageIndex;
    const int priority = entry->priority;
    const bool hasPreview = entry->deliveredPreview;
    const auto read = readFunction;
    const auto sourceLifetime = entry->sourceLifetime;
    const auto initialVersion = fileVersion(path);
    // The version includes device and inode as well as content change times.
    // Keep the path in the key because orientation and fallback readers may
    // dispatch on its suffix and the delivered result carries that path.
    const auto identity = key + QChar(u'\0') + QString::fromLatin1(initialVersion)
            + (read ? QString::number(quintptr(this)) : QString());
    auto &registry = DecodeTask::registry();
    auto task = registry.value(identity).lock();
    const bool create = !task || task->ticket->canceled;
    if (create) {
        task = std::make_shared<DecodeTask>();
        task->priority = priority;
        task->identity = identity;
        registry.insert(identity, task);
        const auto weak = std::weak_ptr<DecodeTask>(task);
        const auto relay = QvAsync::relayFor(DecodeTask::receiver());
        task->work = [weak, read, path, dimension, imageIndex, hasPreview, initialVersion,
                      sourceLifetime, identity, relay] {
            const auto active = weak.lock();
            if (!active)
                return;
            const auto previous = QvAsync::setCurrentTicket(active->ticket);
            const auto restore = qScopeGuard([&] { QvAsync::setCurrentTicket(previous); });
            const auto publish = [&](Result preview) {
                if (QvAsync::isCanceled() || fileVersion(path) != initialVersion)
                    return;
                preview.fileVersionStamp = initialVersion;
                preview.sourceLifetime = sourceLifetime;
                emit relay->ready([active, preview = std::move(preview)] {
                    active->notify(preview, false, false);
                });
            };
            Result result;
            if (!QvAsync::isCanceled()) {
                try {
                    result = read ? read(path, dimension, active->priority.load() > 0)
                                  : readFile(path, dimension, imageIndex, active->priority, publish,
                                             hasPreview, &active->keepRunning);
                } catch (const std::bad_alloc &) {
                    result.absoluteFilePath = path;
                    result.errorData = ErrorData{ 0, tr("Not enough memory to load this image.") };
                }
            }
            const bool changed = fileVersion(path) != initialVersion;
            if (!changed)
                result.fileVersionStamp = initialVersion;
            result.sourceLifetime = sourceLifetime;
            result.sdrImage = retainSource(result.sdrImage, sourceLifetime);
            result.hdrImage = retainSource(result.hdrImage, sourceLifetime);
            emit relay->ready([active, identity, result = std::move(result), changed]() mutable {
                auto &registry = DecodeTask::registry();
                if (registry.value(identity).lock() == active)
                    registry.remove(identity);
                if (result.previewOnly && !changed && active->preview)
                    result = *active->preview;
                active->notify(result, changed, true);
            });
        };
    }

    entry->state = State::Loading;
    entry->reloadAfterFinish = false;
    const auto generation = ++nextJobGeneration;
    entry->generation = generation;
    entry->task = task;
    task->subscribers.insert(this,
                             [guard = QPointer(this), key, generation](const Result &result,
                                                                       bool changed, bool final) {
                                 if (!guard)
                                     return;
                                 if (final)
                                     guard->jobFinished(key, generation, result, changed);
                                 else
                                     guard->offerPreview(key, result);
                             });
    if (create) {
        DecodeTask::schedule(task, priority);
        emit loadStarted(path, priority);
    } else {
        if (priority == 0 && task->priority.exchange(0) > 0 && !task->claimed)
            DecodeTask::schedule(task, 0);
        if (task->preview)
            offerPreview(key, *task->preview);
    }
}

void QVImageLoader::jobFinished(const QString &key, quint64 generation, Result result,
                                bool changedDuringRead)
{
    auto entry = entries.find(key);
    if (entry == entries.end() || entry->state != State::Loading || entry->generation != generation)
        return;
    entry->task.reset();

    if (!isWanted(key, *entry)) {
        entries.erase(entry);
        startReadyJobs();
        return;
    }

    const bool visible =
            pendingRequest && pendingRequest->key == key && !pendingRequest->validating;
    if (changedDuringRead && visible && !pendingRequest->expectedVersion.isEmpty()) {
        result = { };
        result.absoluteFilePath = entry->path;
        result.versionMismatch = true;
    } else if (entry->reloadAfterFinish || changedDuringRead || (visible && result.previewOnly)) {
        entry->state = State::Queued;
        entry->reloadAfterFinish = false;
        entry->result.reset();
        if (visible)
            entry->priority = 0;
        startReadyJobs();
        return;
    }

    entry->state = State::Cached;
    entry->result = std::move(result);
    if (visible)
        deliverResult(pendingRequest->id, key);
    startReadyJobs();
}
