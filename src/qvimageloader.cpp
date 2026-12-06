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
#include <QThreadPool>

#include <limits>
#include <new>

namespace {
constexpr qint64 MaxVectorSourceBytes = 256LL * 1024LL * 1024LL;
constexpr int VectorPreviewLargestDimension = 512;
// Adjacent images are speculative. Bound both work visible in the file system
// and the minimum 8-bit RGBA footprint before entering a synchronous decoder,
// which exposes no cooperative cancellation point once it starts.
constexpr qint64 MaxPreloadSourceBytes = 128LL * 1024LL * 1024LL;
constexpr quint64 MaxPreloadDecodedBytes = 128ULL * 1024ULL * 1024ULL;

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

QVImageLoader::QVImageLoader(QObject *parent, ReadFunction read)
    : QObject(parent), readFunction(read ? std::move(read) : ReadFunction(readFile))
{
}

QVImageLoader::~QVImageLoader()
{
    shutdownAsyncWork();
}

void QVImageLoader::shutdownAsyncWork()
{
    QvAsync::cancel(foregroundValidationTicket);
    foregroundValidationTicket.reset();
    if (asyncWorkShutDown)
        return;

    asyncWorkShutDown = true;
    pendingRequest.reset();
    for (const auto &entry : std::as_const(entries))
        QvAsync::cancel(entry.ticket);
    entries.clear();
}

void QVImageLoader::setLargestDimension(const int value)
{
    largestDimension = value;
}

quint64 QVImageLoader::requestImage(const QString &absoluteFilePath, const bool forceReload,
                                    std::shared_ptr<void> sourceLifetime)
{
    QvAsync::cancel(foregroundValidationTicket);
    foregroundValidationTicket.reset();
    if (asyncWorkShutDown)
        return 0;

    const QString normalizedPath = normalizePath(absoluteFilePath);

    auto targetEntryIt = entries.find(normalizedPath);
    if (targetEntryIt == entries.end()) {
        Entry entry;
        entry.priority = 0;
        targetEntryIt = entries.insert(normalizedPath, std::move(entry));
    } else {
        if (targetEntryIt->state == State::Loading && targetEntryIt->priority > 0) {
            // A queued/running preload may be behind uninterruptible shared work.
            // Give the explicit request its own foreground job and identity.
            QvAsync::cancel(targetEntryIt->ticket);
            targetEntryIt->ticket.reset();
            targetEntryIt->state = State::Queued;
        }
        targetEntryIt->priority = 0;
    }

    Entry &targetEntry = targetEntryIt.value();
    if (sourceLifetime)
        targetEntry.sourceLifetime = std::move(sourceLifetime);
    const bool retryCachedError = targetEntry.state == State::Cached
            && targetEntry.result.has_value() && targetEntry.result->errorData.has_value();
    const bool unversionedCache =
            targetEntry.state == State::Cached && targetEntry.result->fileVersionStamp.isEmpty();
    if (forceReload || retryCachedError || unversionedCache) {
        if (targetEntry.state == State::Loading) {
            targetEntry.reloadAfterFinish = true;
        } else {
            targetEntry.state = State::Queued;
            targetEntry.result.reset();
        }
    }

    const quint64 requestId = ++nextRequestId;
    pendingRequest = PendingRequest{ requestId, normalizedPath };

    if (targetEntry.state == State::Cached)
        queueCachedDelivery(requestId, normalizedPath);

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
    std::optional<Result> cached;
    const auto entry = entries.constFind(path);
    if (entry != entries.cend() && entry->state == State::Cached && entry->result
        && !entry->result->errorData)
        cached = entry->result;
    pendingRequest.reset();
    cancelUnwantedJobs();

    const auto requestId = ++nextRequestId;
    const auto read = readFunction;
    const int dimension = largestDimension;
    const auto relay = QvAsync::relayFor(*this);
    foregroundValidationTicket = QvAsync::run(
            *this,
            [this, path, version, read, dimension, cached = std::move(cached), relay, requestId,
             readVersion = std::move(readVersion)]() mutable {
                const QByteArray verified = readVersion(path);
                if (!QvAsync::isCanceled() && !verified.isEmpty()
                    && (version.isEmpty() || verified == version)) {
                    if (cached && cached->fileVersionStamp == verified)
                        return std::move(*cached);
                    emit relay->ready(
                            [this, requestId] { emit versionedImageVerified(requestId); });
                    auto result = read(path, dimension, false);
                    if (!QvAsync::isCanceled() && fileVersion(path) == verified)
                        return result;
                }
                Result rejected;
                rejected.absoluteFilePath = path;
                rejected.versionMismatch = true;
                rejected.versionUnavailable = verified.isEmpty();
                return rejected;
            },
            [this, requestId](const Result &result) {
                foregroundValidationTicket.reset();
                emit imageReady(requestId, result);
            },
            0, QvAsync::Lane::ThumbnailActivation);
    emit loadStarted(path, 0);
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
    cancelPendingRequest();
    for (const auto &entry : std::as_const(entries))
        QvAsync::cancel(entry.ticket);
    entries.clear();
}

QString QVImageLoader::normalizePath(const QString &path)
{
    return QFileInfo(path).absoluteFilePath();
}

QVImageLoader::PreloadAdmission
QVImageLoader::preloadAdmissionForFile(const QString &absoluteFilePath)
{
    PreloadAdmission admission;
    const QFileInfo fileInfo(absoluteFilePath);
    admission.fileSize = fileInfo.size();
    if (admission.fileSize < 0 || admission.fileSize > MaxPreloadSourceBytes) {
        admission.allowed = false;
        admission.reason = QStringLiteral("source-byte-limit");
        return admission;
    }

    ImageDecoding::Reader reader(absoluteFilePath, ImageDecoding::Orientation::Encoded);
    admission.pixelSize = reader.size();
    if (!admission.pixelSize.isValid())
        admission.pixelSize = QVCocoaFunctions::imagePixelSize(absoluteFilePath);

    if (!admission.pixelSize.isValid())
        return admission;

    const auto bytes = ImageDecoding::decodedBytes(admission.pixelSize, 4);
    if (!bytes) {
        admission.allowed = false;
        admission.estimatedDecodedBytes = std::numeric_limits<quint64>::max();
        admission.reason = QStringLiteral("decoded-byte-overflow");
        return admission;
    }

    // Qt documents a minimum 32-bit GUI allocation. Use that exact lower
    // bound here; HDR/vector-specific work may cost more and is therefore never
    // underestimated in a way that could admit the supplied multi-gigapixel
    // neighbor.
    admission.estimatedDecodedBytes = *bytes;
    if (admission.estimatedDecodedBytes > MaxPreloadDecodedBytes) {
        admission.allowed = false;
        admission.reason = QStringLiteral("decoded-byte-limit");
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
        Result result = readFile(path, 2048, false);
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

QVImageLoader::Result QVImageLoader::readFile(const QString &absoluteFilePath,
                                              const int largestDimension, const bool isPreload)
{
    if (QvAsync::isCanceled())
        return { };
    const QFileInfo fileInfo(absoluteFilePath);
    QElapsedTimer decodeTimer;
    decodeTimer.start();

    if (isPreload) {
        const PreloadAdmission admission = preloadAdmissionForFile(absoluteFilePath);
        if (!admission.allowed) {
            Result rejected;
            rejected.absoluteFilePath = fileInfo.absoluteFilePath();
            rejected.fileSize = fileInfo.size();
            rejected.lastModified = fileInfo.lastModified();
            rejected.intrinsicSize = admission.pixelSize;
            rejected.preloadRejected = true;
            rejected.estimatedDecodedBytes = admission.estimatedDecodedBytes;
            rejected.preloadRejectionReason = admission.reason;
            rejected.decodeMilliseconds = decodeTimer.nsecsElapsed() / 1000000.0;
            return rejected;
        }
    }

    ImageDecoding::Reader decoder(absoluteFilePath);
    auto &imageReader = decoder.qtReader();

    bool isMultiFrameImage = false;
    const QVCocoaFunctions::NativeImageReadResult nativeResult =
            QVCocoaFunctions::readImageWithImageIO(absoluteFilePath, qMin(largestDimension, 2048));
    if (QvAsync::isCanceled())
        return { };
    isMultiFrameImage = nativeResult.isMultiFrameImage;
    const bool useNativeImageIO = nativeResult.isImageIOType;
    const bool useQtFallback = nativeResult.allowsQtFallback && nativeResult.image.isNull()
            && !nativeResult.vectorImage.isValid() && !nativeResult.isRaw && !nativeResult.sdrImage
            && !nativeResult.hdrImage;
    QSize intrinsicSize = nativeResult.intrinsicSize;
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
        auto decoded = decoder.decode();
        image = std::move(decoded.image);
        errorString = std::move(decoded.diagnostic);
    }

    if (image.isNull() && useNativeImageIO && !nativeResult.errorString.isEmpty()) {
        errorString = nativeResult.errorString;
    }

    // Handle cases like icons containing multiple resolutions
    if (isMultiFrameImage) {
        qsizetype bestSize = image.sizeInBytes();
        while (imageReader.jumpToNextImage()) {
            QImage candidateImage = imageReader.read();
            if (!candidateImage.isNull() && candidateImage.sizeInBytes() > bestSize) {
                bestSize = candidateImage.sizeInBytes();
                image = std::move(candidateImage);
            }
        }
    }

    Result result;
    result.cameraModel = nativeResult.cameraModel;
    result.sourceColor = QvColor::readSource(absoluteFilePath);
    result.sourceColor.properties = nativeResult.fileProperties;
    result.sourceColor.decoderSpace = QvColor::spaceName(image.colorSpace());
    result.sourceColor.isRaw = nativeResult.isRaw;
    result.sourceColor.isVector = vectorImage.isValid();
    // A multi-resolution reader can choose a nonzero image. Do not reuse
    // container metadata for a different image index.
    if (isMultiFrameImage)
        result.sourceColor = { };
    result.image = std::move(image);
    result.vectorImage = std::move(vectorImage);
    result.sdrImage = nativeResult.sdrImage;
    result.hdrImage = nativeResult.hdrImage;
    result.hdrMetadata = nativeResult.hdrMetadata;
    result.absoluteFilePath = fileInfo.absoluteFilePath();
    result.fileSize = fileInfo.size();
    result.lastModified = fileInfo.lastModified();
    result.sourceIsFile = fileInfo.isFile();
    result.isMultiFrameImage = isMultiFrameImage;
    result.intrinsicSize = intrinsicSize;

    if (result.image.isNull() && !result.vectorImage.isValid() && !result.sdrImage
        && !result.hdrImage)
        result.errorData = ErrorData{ imageReader.error(), errorString };
    // The animation viewport takes SDR frames. Preserve the native HDR
    // rendition of a HEIF or AVIF sequence until it has an HDR playback path.
    const bool hdrSequence = nativeResult.hdrImage
            && (nativeResult.typeIdentifier == QStringLiteral("public.heics")
                || nativeResult.typeIdentifier == QStringLiteral("public.avis"));
    if (!result.errorData && !result.vectorImage.isValid() && !nativeResult.isRaw && !hdrSequence
        && !isMultiFrameImage && !QvAsync::isCanceled())
        result.playback = QVMovie::probePlayback(absoluteFilePath, imageReader);
    result.decodeMilliseconds = decodeTimer.nsecsElapsed() / 1000000.0;

    return result;
}

bool QVImageLoader::isWanted(const QString &absoluteFilePath, const Entry &entry) const
{
    return entry.desired
            || (pendingRequest.has_value() && pendingRequest->absoluteFilePath == absoluteFilePath);
}

void QVImageLoader::setDesiredImages(const QList<DesiredImage> &desiredImages)
{
    if (asyncWorkShutDown)
        return;

    QHash<QString, int> desiredEntries;
    for (const DesiredImage &desiredImage : desiredImages) {
        const QString path = normalizePath(desiredImage.absoluteFilePath);
        auto it = desiredEntries.find(path);
        if (it == desiredEntries.end())
            desiredEntries.insert(path, desiredImage.priority);
        else
            *it = qMin(*it, desiredImage.priority);
    }

    for (auto it = entries.begin(); it != entries.end();) {
        const auto desiredIt = desiredEntries.constFind(it.key());
        if (desiredIt == desiredEntries.constEnd()) {
            it->desired = false;
            const bool wanted = isWanted(it.key(), it.value());
            if (wanted) {
                ++it;
            } else {
                QvAsync::cancel(it->ticket);
                it = entries.erase(it);
            }
            continue;
        }

        it->desired = true;
        it->priority = desiredIt.value();
        desiredEntries.remove(it.key());
        ++it;
    }

    for (auto it = desiredEntries.constBegin(); it != desiredEntries.constEnd(); ++it) {
        Entry entry;
        entry.desired = true;
        entry.priority = it.value();
        entries.insert(it.key(), std::move(entry));
    }

    startReadyJobs();
}

void QVImageLoader::queueCachedDelivery(const quint64 requestId, const QString &absoluteFilePath)
{
    const auto version = entries.constFind(absoluteFilePath)->result->fileVersionStamp;
    foregroundValidationTicket = QvAsync::run(
            *this, [absoluteFilePath, version] { return fileVersion(absoluteFilePath) == version; },
            [this, requestId, absoluteFilePath](bool matches) {
                foregroundValidationTicket.reset();
                if (!pendingRequest || pendingRequest->id != requestId)
                    return;
                if (matches) {
                    deliverResult(requestId, absoluteFilePath);
                } else {
                    auto entry = entries.find(absoluteFilePath);
                    entry->state = State::Queued;
                    entry->result.reset();
                    startReadyJobs();
                }
            },
            0, QvAsync::Lane::Foreground);
}

void QVImageLoader::deliverResult(const quint64 requestId, const QString &absoluteFilePath)
{
    if (!pendingRequest.has_value() || pendingRequest->id != requestId
        || pendingRequest->absoluteFilePath != absoluteFilePath) {
        return;
    }

    const auto entryIt = entries.constFind(absoluteFilePath);
    if (entryIt == entries.constEnd() || entryIt->state != State::Cached
        || !entryIt->result.has_value())
        return;

    const Result result = entryIt->result.value();
    pendingRequest.reset();
    emit imageReady(requestId, result);

    const auto currentEntryIt = entries.find(absoluteFilePath);
    if (currentEntryIt != entries.end() && currentEntryIt->state == State::Cached
        && !currentEntryIt->desired) {
        entries.erase(currentEntryIt);
    }
}

void QVImageLoader::cancelUnwantedJobs()
{
    for (auto it = entries.begin(); it != entries.end();) {
        if (isWanted(it.key(), it.value())) {
            ++it;
        } else {
            QvAsync::cancel(it->ticket);
            it = entries.erase(it);
        }
    }
}

void QVImageLoader::startReadyJobs()
{
    std::optional<int> nextPriority;
    for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
        if (!isWanted(it.key(), it.value()) || it->state != State::Queued)
            continue;
        if (!nextPriority.has_value() || it->priority < nextPriority.value())
            nextPriority = it->priority;
    }

    if (!nextPriority.has_value())
        return;

    for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
        if (isWanted(it.key(), it.value()) && it->state == State::Loading
            && it->priority < nextPriority.value()) {
            return;
        }
    }

    QStringList pathsToStart;
    for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
        if (isWanted(it.key(), it.value()) && it->state == State::Queued
            && it->priority == nextPriority.value()) {
            pathsToStart.append(it.key());
        }
    }

    for (const QString &absoluteFilePath : std::as_const(pathsToStart))
        startJob(absoluteFilePath);
}

void QVImageLoader::startJob(const QString &absoluteFilePath)
{
    if (asyncWorkShutDown)
        return;

    auto entryIt = entries.find(absoluteFilePath);
    if (entryIt == entries.end() || !isWanted(absoluteFilePath, entryIt.value())
        || entryIt->state != State::Queued) {
        return;
    }

    entryIt->state = State::Loading;
    entryIt->reloadAfterFinish = false;
    const quint64 generation = ++nextJobGeneration;
    entryIt->generation = generation;
    const int priority = entryIt->priority;
    const bool isPreload = priority > 0;
    const int targetLargestDimension = largestDimension;
    const auto read = readFunction;
    const auto sourceLifetime = entryIt->sourceLifetime;
    entryIt->ticket = QvAsync::run(
            *this,
            [read, absoluteFilePath, targetLargestDimension, isPreload, sourceLifetime] {
                const auto initialVersion = fileVersion(absoluteFilePath);
                auto result = read(absoluteFilePath, targetLargestDimension, isPreload);
                const auto finalVersion =
                        QvAsync::isCanceled() ? QByteArray() : fileVersion(absoluteFilePath);
                const bool changedDuringRead = initialVersion != finalVersion;
                if (!changedDuringRead && !result.preloadRejected && !result.errorData)
                    result.fileVersionStamp = finalVersion;
                result.sourceLifetime = sourceLifetime;
                result.sdrImage = retainSource(result.sdrImage, sourceLifetime);
                result.hdrImage = retainSource(result.hdrImage, sourceLifetime);
                return std::make_pair(std::move(result), changedDuringRead);
            },
            [this, absoluteFilePath, generation](std::pair<Result, bool> read) {
                jobFinished(absoluteFilePath, generation, std::move(read.first), read.second);
            },
            -priority, isPreload ? QvAsync::Lane::Shared : QvAsync::Lane::Foreground);
    // Observers may synchronously clear demand; publish only after cancellation is possible.
    emit loadStarted(absoluteFilePath, priority);
}

void QVImageLoader::jobFinished(const QString &absoluteFilePath, const quint64 generation,
                                Result result, bool changedDuringRead)
{
    auto entryIt = entries.find(absoluteFilePath);
    if (entryIt == entries.end() || entryIt->state != State::Loading
        || entryIt->generation != generation)
        return;

    entryIt->ticket.reset();

    if (!isWanted(absoluteFilePath, entryIt.value())) {
        entries.erase(entryIt);
        startReadyJobs();
        return;
    }

    if (entryIt->reloadAfterFinish || changedDuringRead) {
        entryIt->state = State::Queued;
        entryIt->reloadAfterFinish = false;
        entryIt->result.reset();
        startReadyJobs();
        return;
    }

    if (result.preloadRejected) {
        emit preloadSkipped(absoluteFilePath, result.fileSize, result.estimatedDecodedBytes,
                            result.preloadRejectionReason);
        const bool foregroundRequested =
                pendingRequest.has_value() && pendingRequest->absoluteFilePath == absoluteFilePath;
        if (foregroundRequested) {
            entryIt->state = State::Queued;
            entryIt->priority = 0;
            entryIt->reloadAfterFinish = false;
            entryIt->result.reset();
        } else {
            entries.erase(entryIt);
        }
        startReadyJobs();
        return;
    }

    entryIt->state = State::Cached;
    entryIt->result = std::move(result);

    if (pendingRequest.has_value() && pendingRequest->absoluteFilePath == absoluteFilePath)
        deliverResult(pendingRequest->id, absoluteFilePath);

    startReadyJobs();
}
