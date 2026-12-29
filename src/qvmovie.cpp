// Copyright (C) 2016 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
// Qt-Security score:critical reason:data-parser

#include "qvmovie.h"
#include "asyncwork.h"
#include "fileversion.h"
#include "gifpreview.h"
#include <list>
#include <QThread>
#include "cocoaimagedecoder.h"

#include "qelapsedtimer.h"
#include "qimage.h"
#include "qimagereader.h"
#include "qpixmap.h"
#include "qrect.h"
#include "qelapsedtimer.h"
#include "qtimer.h"
#include "qlist.h"
#include "qbuffer.h"
#include "qdir.h"

#include <chrono>
#include <limits>
#include <map>
#include <memory>
#include <utility>

#define QMOVIE_INVALID_DELAY -1

QT_BEGIN_NAMESPACE

class QFrameInfo
{
public:
    QImage image;
    QvImage::HDRImagePtr surface;
    QvImage::ResourceReservation reservation;
    int delay;
    bool endMark;
    inline QFrameInfo(bool endMark) : image(QImage()), delay(QMOVIE_INVALID_DELAY), endMark(endMark)
    {
    }

    inline QFrameInfo() : image(QImage()), delay(QMOVIE_INVALID_DELAY), endMark(false) { }

    inline QFrameInfo(QImage image, int delay)
        : image(std::move(image)), delay(delay), endMark(false)
    {
    }

    explicit QFrameInfo(QvImage::MovieFrame frame)
        : image(std::move(frame.image)),
          surface(std::move(frame.surface)),
          delay(frame.delay),
          endMark(frame.end)
    {
        if (image.isNull() && !surface)
            delay = QMOVIE_INVALID_DELAY;
    }

    quint64 sizeInBytes() const
    {
        return quint64(image.sizeInBytes()) + (surface ? surface->retainedBytes() : 0);
    }

    inline bool isValid() const
    {
        return endMark || surface || !(image.isNull() && (delay == QMOVIE_INVALID_DELAY));
    }

    inline bool isEndMarker() { return endMark; }

    static inline QFrameInfo endMarker() { return QFrameInfo(true); }
};
Q_DECLARE_TYPEINFO(QFrameInfo, Q_RELOCATABLE_TYPE);

static std::unique_ptr<QVCocoaFunctions::AnimatedImage> nativeAnimationFor(const QString &path)
{
    if (path.endsWith(QStringLiteral(".webp"), Qt::CaseInsensitive)
        && QImageReader::supportedImageFormats().contains("webp"))
        return nullptr;
    return QVCocoaFunctions::createAnimatedImage(path);
}

struct SeekResult
{
    QFrameInfo requested;
    QList<std::pair<int, QFrameInfo>> predecessors;

    void remember(int index, QFrameInfo frame, const QSize &canvas, quint64 maxBytes)
    {
        if (frame.image.isNull() || frame.surface || frame.image.size() != canvas
            || frame.sizeInBytes() > maxBytes)
            return;
        frame.reservation = QvImage::reserveResources(frame.sizeInBytes(), false);
        if (frame.reservation)
            predecessors.append(std::make_pair(index, std::move(frame)));
    }
};

// This decoder is only touched by one read job at a time. It owns no GUI
// object and never borrows the synchronous reader used by manual frame jumps.
struct AsyncMovieDecoder
{
    std::shared_ptr<void> sourceLifetime;
    QString path;
    QByteArray format;
    std::unique_ptr<QImageReader> reader;
    std::shared_ptr<QVCocoaFunctions::AnimatedImage> native;
    QByteArray version;
    QvImage::ResourceReservation decoderResources;
    QSize canvas;
    bool claimed = false;
    int lastFrame = -1;
    bool nativeFrames = false;
    QSize previewBounds;
    QFrameInfo read(int target, SeekResult *seek = nullptr, quint64 historyBudget = 0)
    {
        Q_ASSERT(QThread::currentThread() != QCoreApplication::instance()->thread());
        if (!version.isEmpty() && QvFile::version(path) != version)
            return { };
        if (!reader) {
            reader = std::make_unique<QImageReader>(path, format);
            reader->setAutoTransform(true);
            if (!native)
                native = nativeFrames ? QVCocoaFunctions::createAnimatedImage(path)
                                      : nativeAnimationFor(path);
            if (nativeFrames && !native)
                return { };
        }
        const auto bytes = historyBudget ? ImageDecoding::decodedBytes(canvas, 4) : std::nullopt;
        const int keep = bytes && *bytes ? int(qMin<quint64>(64, historyBudget / *bytes)) : 0;
        if (native) {
            if (native->frameCount() > 0 && target >= native->frameCount())
                return QFrameInfo::endMarker();
            auto frame =
                    QFrameInfo(previewBounds.isEmpty() ? native->presentationFrame(target)
                                                       : native->sdrFrame(target, previewBounds));
            if (frame.isValid())
                lastFrame = target;
            return frame;
        }
        if (!decoderResources) {
            const auto checkpoint = ImageDecoding::estimate(canvas, nativeFrames ? 12 : 8, 64);
            if (checkpoint.state == ImageDecoding::SizeState::Known)
                decoderResources = QvImage::reserveResources(checkpoint.bytes, true);
        }
        const int count = reader->imageCount();
        if (count > 0 && target >= count)
            return QFrameInfo::endMarker();
        if (!reader->supportsAnimation()) {
            if (!reader->jumpToImage(target) && target != 0)
                return { };
            QImage image = reader->read();
            return image.isNull() ? QFrameInfo{ } : QFrameInfo(std::move(image), 1000);
        }
        if (target <= lastFrame) {
            reader = std::make_unique<QImageReader>(path, format);
            reader->setAutoTransform(true);
            lastFrame = -1;
        }
        // Long animations can exceed the speculative replay limit. Keep the
        // tail of a required sequential read without scheduling another pass.
        while (lastFrame < target) {
            if (QvAsync::isCanceled())
                return { };
            if (!reader->canRead())
                return QFrameInfo::endMarker();
            QImage image = reader->read();
            if (image.isNull())
                return { };
            ++lastFrame;
            if (lastFrame == target)
                return QFrameInfo(std::move(image), reader->nextImageDelay());
            if (seek && target - lastFrame <= keep)
                seek->remember(lastFrame, QFrameInfo(std::move(image), reader->nextImageDelay()),
                               canvas, *bytes);
        }
        return { };
    }
};

class QVMoviePrivate
{
    Q_DECLARE_PUBLIC(QVMovie)

public:
    QVMoviePrivate();

    void init(QVMovie *qq, std::unique_ptr<QImageReader> r);

    bool isDone();
    bool next();
    int speedAdjustedDelay(int delay) const;
    bool isValid() const;
    bool jumpToFrame(int frameNumber, bool wrapAtEnd = false);
    int frameCount() const;
    bool stepFrame(int direction);
    QFrameInfo infoForFrame(int frameNumber);
    void reset();
    void cancelNextLoad();
    void configureNativeAnimation();
    void cacheFrame(int number, const QFrameInfo &info);
    void preparePreviousFrames(int before);
    void prepareForwardFrames(int from, bool turning = false);
    void cancelReverse();
    void loadAsyncFrame(bool seek = false);
    void acceptAsyncFrame(QFrameInfo info, int target, bool seek);
    void publishFrame(const QFrameInfo &info);
    void finishPlayback();

    inline void enterState(QVMovie::MovieState newState)
    {
        movieState = newState;
        emit q_ptr->stateChanged(newState);
    }

    void _q_loadNextFrame();
    void _q_loadNextFrame(bool starting);

    QVMovie *q_ptr = nullptr;
    std::shared_ptr<void> sourceLifetime;
    std::unique_ptr<QImageReader> reader = nullptr;
    std::shared_ptr<QVCocoaFunctions::AnimatedImage> nativeAnimation;
    int speed = 100;

    QVMovie::MovieState movieState = QVMovie::NotRunning;
    QRect frameRect;
    QImage currentPixels;
    QvImage::HDRImagePtr currentSurface;
    QvImage::ResourceReservation currentResources;
    int preparedCount = -1;
    int preparedRepeats = 0;
    std::optional<int> seekTarget;
    bool wrapSeekAtEnd = false;
    QByteArray sourceVersion;
    QSize canvas;
    int currentFrameNumber = -1;
    int nextFrameNumber = 0;
    int greatestFrameNumber = -1;
    int nextDelay = 0;
    std::optional<std::chrono::steady_clock::time_point> nextLoadTime = std::nullopt;
    int playCounter = -1;
    qint64 initialDevicePos = 0;
    QVMovie::CacheMode cacheMode = QVMovie::CacheNone;
    bool haveReadAll = false;
    bool isFirstIteration = true;
    std::map<int, QFrameInfo> frameMap;
    std::list<int> cacheOrder;
    quint64 cacheByteLimit = 64ULL * 1024 * 1024;
    quint64 cachedBytes = 0;
    bool asyncPlayback = false;
    quint64 playbackGeneration = 0;
    QvAsync::Ticket frameTicket;
    QvAsync::Ticket reverseTicket;
    int reverseFirst = 0, reverseEnd = 0;
    bool waitingForReverse = false;
    std::shared_ptr<AsyncMovieDecoder> reverseCursor;
    bool steppingBack = false;
    std::shared_ptr<AsyncMovieDecoder> asyncDecoder;
    std::optional<QFrameInfo> pendingFrame;
    QString absoluteFilePath;

    QTimer *nextImageTimer = nullptr;
};

QVMoviePrivate::QVMoviePrivate() { }

void QVMoviePrivate::init(QVMovie *qq, std::unique_ptr<QImageReader> r)
{
    q_ptr = qq;
    reader = std::move(r);
    nextImageTimer = new QTimer(qq);
    nextImageTimer->setTimerType(Qt::PreciseTimer);
    nextImageTimer->setSingleShot(true);
    QObject::connect(nextImageTimer, &QTimer::timeout, qq, [this]() { _q_loadNextFrame(); });
    auto *pressureTimer = new QTimer(qq);
    QObject::connect(pressureTimer, &QTimer::timeout, qq, [this] {
        if (QvImage::underMemoryPressure() || QvImage::speculativeHeadroom() == 0) {
            cancelReverse();
            frameMap.clear();
            cacheOrder.clear();
            cachedBytes = 0;
        }
    });
    pressureTimer->start(500);
}

void QVMoviePrivate::reset()
{
    cancelNextLoad();
    if (reader->device())
        initialDevicePos = reader->device()->pos();
    currentFrameNumber = -1;
    currentSurface.reset();
    currentResources.reset();
    currentPixels = { };
    preparedCount = -1;
    nextFrameNumber = 0;
    greatestFrameNumber = -1;
    nextDelay = 0;
    playCounter = -1;
    haveReadAll = false;
    isFirstIteration = true;
    frameMap.clear();
    cacheOrder.clear();
    cachedBytes = 0;
    asyncDecoder.reset();
}

void QVMoviePrivate::configureNativeAnimation()
{
    nativeAnimation.reset();
    if (!absoluteFilePath.isEmpty())
        nativeAnimation = nativeAnimationFor(absoluteFilePath);
}

void QVMoviePrivate::cancelReverse()
{
    // A cache or pressure change can cancel the very block a step is
    // waiting on. Retry only after the caller has finished its transition.
    if (std::exchange(waitingForReverse, false)) {
        QTimer::singleShot(0, q_ptr, [this, generation = playbackGeneration] {
            if (generation == playbackGeneration && seekTarget && !frameTicket)
                loadAsyncFrame(true);
        });
    }
    QvAsync::cancel(reverseTicket);
    reverseTicket.reset();
    reverseCursor.reset();
    steppingBack = false;
}

void QVMoviePrivate::cancelNextLoad()
{
    ++playbackGeneration;
    cancelReverse();
    QvAsync::cancel(frameTicket);
    frameTicket.reset();
    asyncDecoder.reset();
    pendingFrame.reset();
    seekTarget.reset();
    wrapSeekAtEnd = false;
    nextLoadTime = std::nullopt;
    nextImageTimer->stop();
}

bool QVMoviePrivate::isDone()
{
    return (playCounter == 0);
}

int QVMoviePrivate::speedAdjustedDelay(int delay) const
{
    return int((qint64(delay) * qint64(100)) / qint64(speed));
}

QFrameInfo QVMoviePrivate::infoForFrame(int frameNumber)
{
    Q_Q(QVMovie);

    if (frameNumber < 0)
        return QFrameInfo(); // Invalid

    if (haveReadAll && (frameNumber > greatestFrameNumber)) {
        if (frameNumber == greatestFrameNumber + 1)
            return QFrameInfo::endMarker();
        return QFrameInfo(); // Invalid
    }

    if (nativeAnimation) {
        if (nativeAnimation->frameCount() > 0 && frameNumber >= nativeAnimation->frameCount()) {
            haveReadAll = true;
            return QFrameInfo::endMarker();
        }

        if (cacheMode == QVMovie::CacheAll) {
            const auto cached = frameMap.find(frameNumber);
            if (cached != frameMap.end()) {
                cacheOrder.remove(frameNumber);
                cacheOrder.push_back(frameNumber);
                return cached->second;
            }
        }

        QFrameInfo info(nativeAnimation->presentationFrame(frameNumber));
        if (!info.isValid())
            return QFrameInfo();

        if (frameNumber > greatestFrameNumber)
            greatestFrameNumber = frameNumber;
        if (cacheMode == QVMovie::CacheAll)
            cacheFrame(frameNumber, info);
        return info;
    }

    // For an animated image format, the tradition is that QMovie calls read()
    // until canRead() == false, because the number of frames may not be known
    // in advance; but if we're abusing a multi-frame format as an animation,
    // canRead() may remain true, and we need to stop after reading the maximum
    // number of frames that the image provides.
    const bool supportsAnimation = reader->supportsOption(QImageIOHandler::Animation);
    const int stopAtFrame = supportsAnimation ? -1 : frameCount();

    // For an animated image format, QImageIOHandler::nextImageDelay() should
    // provide the time to wait until showing the next frame; but multi-frame
    // formats are not expected to provide this value, so use 1000 ms by default.
    const auto nextFrameDelay = [&]() {
        return supportsAnimation ? reader->nextImageDelay() : 1000;
    };

    if (cacheMode == QVMovie::CacheNone) {
        if (frameNumber != currentFrameNumber + 1) {
            // Non-sequential frame access
            if (!reader->jumpToImage(frameNumber)) {
                if (frameNumber == 0) {
                    // Special case: Attempt to "rewind" so we can loop
                    // ### This could be implemented as QImageReader::rewind()
                    if (reader->device()->isSequential())
                        return QFrameInfo(); // Invalid
                    QString fileName = reader->fileName();
                    QByteArray format = reader->format();
                    QIODevice *device = reader->device();
                    QColor bgColor = reader->backgroundColor();
                    QSize scaledSize = reader->scaledSize();
                    if (fileName.isEmpty())
                        reader = std::make_unique<QImageReader>(device, format);
                    else
                        reader = std::make_unique<QImageReader>(absoluteFilePath, format);
                    if (!reader->canRead()) // Provoke a device->open() call
                        emit q->error(reader->error());
                    reader->device()->seek(initialDevicePos);
                    reader->setBackgroundColor(bgColor);
                    reader->setScaledSize(scaledSize);
                } else {
                    return QFrameInfo(); // Invalid
                }
            }
        }
        if (stopAtFrame > 0 ? (frameNumber < stopAtFrame) : reader->canRead()) {
            // reader says we can read. Attempt to actually read image
            // But if it's a non-animated multi-frame format and we know the frame count, stop
            // there.
            if (stopAtFrame > 0)
                reader->jumpToImage(frameNumber);
            QImage anImage = reader->read();
            if (anImage.isNull()) {
                // Reading image failed.
                return QFrameInfo(); // Invalid
            }
            if (frameNumber > greatestFrameNumber)
                greatestFrameNumber = frameNumber;
            return QFrameInfo(std::move(anImage), nextFrameDelay());
        } else if (frameNumber != 0) {
            // We've read all frames now. Return an end marker
            haveReadAll = true;
            return QFrameInfo::endMarker();
        } else {
            // No readable frames
            haveReadAll = true;
            return QFrameInfo();
        }
    }

    // Eviction is independent of how far decoding has progressed. Rewind a
    // seekable file reader for an evicted target; do not fabricate a cache hit.
    if (frameMap.find(frameNumber) == frameMap.end() && frameNumber <= greatestFrameNumber) {
        reader = std::make_unique<QImageReader>(absoluteFilePath, reader->format());
        reader->setAutoTransform(true);
        greatestFrameNumber = -1;
        haveReadAll = false;
    }
    // CacheMode == CacheAll (bounded by actual decoded bytes).
    if (frameNumber > greatestFrameNumber) {
        // Frame hasn't been read from file yet. Try to do it
        for (int i = greatestFrameNumber + 1; i <= frameNumber; ++i) {
            if (stopAtFrame > 0 ? (frameNumber < stopAtFrame) : reader->canRead()) {
                // reader says we can read. Attempt to actually read image
                // But if it's a non-animated multi-frame format and we know the frame count, stop
                // there.
                if (stopAtFrame > 0)
                    reader->jumpToImage(frameNumber);
                QImage anImage = reader->read();
                if (anImage.isNull()) {
                    // Reading image failed.
                    return QFrameInfo(); // Invalid
                }
                greatestFrameNumber = i;
                QFrameInfo info(std::move(anImage), nextFrameDelay());
                // Cache it!
                cacheFrame(i, info);
                if (i == frameNumber) {
                    return info;
                }
            } else {
                // We've read all frames now. Return an end marker
                haveReadAll = true;
                return frameNumber == greatestFrameNumber + 1 ? QFrameInfo::endMarker()
                                                              : QFrameInfo();
            }
        }
    }
    // Return info for requested (cached) frame
    const auto it = frameMap.find(frameNumber);
    if (it == frameMap.cend())
        return QFrameInfo();
    cacheOrder.remove(frameNumber);
    cacheOrder.push_back(frameNumber);
    return it->second;
}

bool QVMoviePrivate::next()
{
    QFrameInfo info = infoForFrame(nextFrameNumber);
    if (!info.isValid())
        return false;
    if (info.isEndMarker()) {
        // We reached the end of the animation.
        if (isFirstIteration) {
            if (nextFrameNumber == 0) {
                // No frames could be read at all (error).
                return false;
            }
            // End of first iteration. Initialize play counter
            playCounter = nativeAnimation ? nativeAnimation->loopCount() : reader->loopCount();
            isFirstIteration = false;
        }
        // Loop as appropriate
        if (playCounter != 0) {
            if (playCounter != -1) // Infinite?
                playCounter--; // Nope
            nextFrameNumber = 0;
            return next();
        }
        // Loop no more. Done
        return false;
    }
    // Image and delay OK, update internal state
    currentFrameNumber = nextFrameNumber++;
    currentPixels = info.image;
    currentSurface = info.surface;

    if (!speed)
        return true;

    nextDelay = speedAdjustedDelay(info.delay);
    return true;
}

void QVMoviePrivate::_q_loadNextFrame()
{
    _q_loadNextFrame(false);
}

void QVMoviePrivate::cacheFrame(int number, const QFrameInfo &info)
{
    if (cacheMode != QVMovie::CacheAll || !info.isValid() || info.endMark
        || QvImage::underMemoryPressure() || QvImage::speculativeHeadroom() == 0)
        return;
    auto existing = frameMap.find(number);
    if (existing != frameMap.end()) {
        cachedBytes -= existing->second.sizeInBytes();
        frameMap.erase(existing);
        cacheOrder.remove(number);
    }
    const quint64 bytes = info.sizeInBytes();
    if (bytes > cacheByteLimit)
        return;
    while (cachedBytes > cacheByteLimit - bytes && !cacheOrder.empty()) {
        const int victim = cacheOrder.front();
        cacheOrder.pop_front();
        cachedBytes -= frameMap.at(victim).sizeInBytes();
        frameMap.erase(victim);
    }
    auto accounted = info;
    if (!accounted.reservation) {
        accounted.reservation = QvImage::reserveResources(bytes, false);
        if (!accounted.reservation)
            return;
    }
    frameMap[number] = std::move(accounted);
    cacheOrder.push_back(number);
    cachedBytes += bytes;
}

void QVMoviePrivate::finishPlayback()
{
    Q_Q(QVMovie);
    nextFrameNumber = 0;
    nextLoadTime.reset();
    isFirstIteration = true;
    playCounter = -1;
    enterState(QVMovie::NotRunning);
    emit q->finished();
}

void QVMoviePrivate::publishFrame(const QFrameInfo &info)
{
    Q_Q(QVMovie);
    const quint64 generation = playbackGeneration;
    currentFrameNumber = nextFrameNumber++;
    currentPixels = info.image;
    currentSurface = info.surface;
    currentResources = info.reservation;
    nextDelay = speed ? speedAdjustedDelay(qMax(1, info.delay)) : 0;
    if (frameRect.size() != currentPixels.rect().size()) {
        frameRect = currentPixels.rect();
        emit q->resized(frameRect.size());
    }
    if (generation != playbackGeneration)
        return;
    emit q->updated(frameRect);
    if (generation != playbackGeneration)
        return;
    emit q->frameChanged(currentFrameNumber);
    if (generation == playbackGeneration && speed && movieState == QVMovie::Running) {
        const auto now = std::chrono::steady_clock::now();
        nextLoadTime = nextLoadTime.value_or(now) + std::chrono::milliseconds(nextDelay);
        int remaining = int(
                std::chrono::duration_cast<std::chrono::milliseconds>(*nextLoadTime - now).count());
        if (remaining < -1000) {
            nextLoadTime.reset();
            remaining = 0;
        }
        nextImageTimer->start(qMax(0, remaining));
        if (remaining > 0 && QvImage::speculativeHeadroom() > 0)
            loadAsyncFrame();
    }
    if (generation == playbackGeneration && !steppingBack)
        prepareForwardFrames(currentFrameNumber);
}

// Animation frames can depend on the entire preceding canvas. Decode
// a bounded window in forward order with a separate reader, leaving the
// playback reader and its in-flight lookahead untouched.
void QVMoviePrivate::preparePreviousFrames(int before)
{
    if (!asyncPlayback || cacheMode != QVMovie::CacheAll || reverseTicket || preparedCount < 2
        || sourceVersion.isEmpty() || before < 0 || before >= preparedCount)
        return;
    // Keep native HDR surfaces and untimed image collections on their
    // original path. ImageIO also benefits from ascending WebP/APNG reads.
    const bool useNative = bool(nativeAnimation);
    if (useNative && (nativeAnimation->hasNativeFrames() || !nativeAnimation->isTimed()))
        return;
    if (!useNative && !absoluteFilePath.endsWith(".gif", Qt::CaseInsensitive)
        && !absoluteFilePath.endsWith(".webp", Qt::CaseInsensitive))
        return;
    const auto bytes = ImageDecoding::decodedBytes(canvas, 4);
    if (!bytes || !*bytes || *bytes > cacheByteLimit / 4)
        return;
    const int window = int(qMin<quint64>(64, cacheByteLimit / 2 / *bytes));
    // Count ready frames across zero. Start the next read while a full
    // window remains: at high repeat rates half a window is too late.
    int end = before ? before : preparedCount;
    int ready = 0;
    while (frameMap.count(end - 1)) {
        if (++ready > window || ready == preparedCount)
            return;
        if (--end == 0)
            end = preparedCount;
    }
    // Bound speculative replay even for a small compressed file with a very
    // long timeline. On pressure or oversized inputs keep normal seeking.
    constexpr quint64 replayLimit = 1024ULL * 1024 * 1024;
    // Opening or scrubbing must not trigger a large scan. Only extend the
    // lead during a reverse run, when the next step is already cached and
    // the remaining half-window can hide the bounded refill.
    const bool large = quint64(end) > replayLimit / *bytes;
    if (large) {
        if (!steppingBack || frameTicket || ready > window / 2
            || quint64(end) > 2 * replayLimit / *bytes)
            return;
        if (!ready) {
            // Qt can retain the suffix of its mandatory replay. Image I/O
            // exposes only the requested canvas. Let it present the first
            // frame immediately while a separate reader fills its neighbors.
            if (!useNative || !absoluteFilePath.endsWith(".webp", Qt::CaseInsensitive))
                return;
            --end;
            ++ready;
        }
    }
    const int first = qMax(0, end - window);
    auto budget = QvImage::reserveResources(2 * *bytes, false);
    if (!budget)
        return;
    auto cursor = std::make_shared<AsyncMovieDecoder>();
    cursor->path = absoluteFilePath;
    cursor->version = sourceVersion;
    cursor->sourceLifetime = sourceLifetime;
    cursor->canvas = canvas;
    cursor->decoderResources = budget;
    reverseFirst = first;
    reverseEnd = end;
    reverseTicket = QvAsync::run(
            *q_ptr,
            [path = absoluteFilePath, version = sourceVersion, cursor, first, end, size = canvas,
             useNative, maxBytes = *bytes] {
                QList<QFrameInfo> frames;
                if (QvFile::version(path) != version)
                    return frames;
                if (useNative)
                    cursor->native = QVCocoaFunctions::createAnimatedImage(path);
                const auto &native = cursor->native;
                if (useNative && (!native || native->frameCount() < end))
                    return frames;
                cursor->reader = std::make_unique<QImageReader>(path);
                auto &replay = *cursor->reader;
                replay.setAutoTransform(true);
                for (int i = useNative ? first : 0; i < end; ++i) {
                    if (QvAsync::isCanceled() || !QvImage::speculativeHeadroom())
                        return QList<QFrameInfo>();
                    auto image = native ? native->frame(i) : replay.read();
                    if (image.isNull() || image.size() != size
                        || quint64(image.sizeInBytes()) > maxBytes)
                        return QList<QFrameInfo>();
                    if (i < first)
                        continue;
                    auto lease = QvImage::reserveResources(image.sizeInBytes(), false);
                    if (!lease)
                        return QList<QFrameInfo>();
                    const int delay = native ? native->frameDelay(i) : replay.nextImageDelay();
                    QFrameInfo info(std::move(image), delay);
                    info.reservation = std::move(lease);
                    frames.append(std::move(info));
                }
                cursor->lastFrame = end - 1;
                if (QvFile::version(path) != version)
                    frames.clear();
                return frames;
            },
            [this, first, before, ready, cursor](const QList<QFrameInfo> &frames) {
                reverseTicket.reset();
                const bool waiting = std::exchange(waitingForReverse, false);
                if (frames.isEmpty()) {
                    if (waiting && seekTarget)
                        loadAsyncFrame(true);
                    return;
                }
                // Retain the composited canvas at the end of this block. A
                // direction change can continue here without replaying the file.
                reverseCursor = cursor;
                // Visited frames are newer in the LRU than the unvisited
                // ones. Move the upcoming range to the back so that
                // previously visited frames are evicted first.
                std::list<int> upcoming;
                for (auto it = cacheOrder.begin(); it != cacheOrder.end();) {
                    const int distance = *it < before ? before - *it : preparedCount - *it + before;
                    auto entry = it++;
                    if (distance <= ready)
                        upcoming.splice(upcoming.end(), cacheOrder, entry);
                }
                cacheOrder.splice(cacheOrder.end(), upcoming);
                for (int i = 0; i < frames.size(); ++i)
                    if (!frameMap.count(first + i))
                        cacheFrame(first + i, frames.at(i));
#ifdef FOVELLE_MOVIE_TEST_METRICS
                q_ptr->setProperty("reverseFills", q_ptr->property("reverseFills").toInt() + 1);
#endif
                if (seekTarget && (waiting || frameMap.count(*seekTarget)))
                    loadAsyncFrame(true);
            },
            -1);
    if (reverseTicket->canceled.load())
        reverseTicket.reset();
}

// Advance the playback reader while the next frames are still cached. On a
// turn, start at the last completed reverse block. Otherwise only read a
// short contiguous lead, sufficient for the four cells ahead of the playhead.
void QVMoviePrivate::prepareForwardFrames(int from, bool turning)
{
    if (!asyncPlayback || frameTicket || cacheMode != QVMovie::CacheAll || from < 0
        || preparedCount <= from + 1 || sourceVersion.isEmpty()
        || (nativeAnimation && (nativeAnimation->hasNativeFrames() || !nativeAnimation->isTimed())))
        return;
    const auto bytes = ImageDecoding::decodedBytes(canvas, 4);
    if (!bytes || *bytes > cacheByteLimit / (turning ? 4 : 16) || !QvImage::speculativeHeadroom())
        return;

    int first = from + 1;
    while (first < preparedCount
           && (frameMap.count(first) || (pendingFrame && first == nextFrameNumber))) {
        if (!turning && first - from > 4)
            return;
        ++first;
    }
    if (first >= preparedCount)
        return;
    auto decoder = asyncDecoder;
    if (turning && reverseCursor && reverseCursor->lastFrame < first
        && (!decoder || decoder->lastFrame >= first
            || decoder->lastFrame < reverseCursor->lastFrame))
        decoder = reverseCursor;
    if (!decoder || (!turning && decoder->lastFrame != first - 1))
        return;
    // Do not evict any of the cached path to the gap on a turn. Just
    // position the reader so the next foreground miss is a single read.
    const int end = turning ? first : first + qMin(4, preparedCount - first);
    if (turning) {
        if (decoder->lastFrame < 0 || decoder->lastFrame >= first)
            return;
        asyncDecoder = decoder;
        if (decoder->lastFrame == first - 1
            || quint64(first - 1 - decoder->lastFrame) > (1024ULL * 1024 * 1024) / *bytes)
            return;
    }
    const auto budget = QvImage::reserveResources(2 * *bytes, false);
    if (!budget)
        return;
    frameTicket = QvAsync::run(
            *q_ptr,
            [decoder, first, end, budget, bytes = *bytes] {
                QList<QFrameInfo> frames;
                if (first == end) {
                    decoder->read(first - 1);
                    return frames;
                }
                for (int i = first; i < end && !QvAsync::isCanceled(); ++i) {
                    auto lease = QvImage::reserveResources(bytes, false);
                    if (!lease)
                        break;
                    auto frame = decoder->read(i);
                    if (!frame.isValid() || frame.endMark || !lease->tryResize(frame.sizeInBytes()))
                        break;
                    frame.reservation = std::move(lease);
                    frames.append(std::move(frame));
                }
                if (QvFile::version(decoder->path) != decoder->version)
                    frames.clear();
                return frames;
            },
            [this, first, from](const QList<QFrameInfo> &frames) {
                frameTicket.reset();
                // In a reverse-filled block the nearest successors may be
                // the oldest entries. Protect them before adding the lead.
                if (!frames.isEmpty()) {
                    for (int i = from + 1; i < first; ++i) {
                        if (frameMap.count(i)) {
                            cacheOrder.remove(i);
                            cacheOrder.push_back(i);
                        }
                    }
                }
                for (int i = 0; i < frames.size(); ++i)
                    if (!frameMap.count(first + i))
                        cacheFrame(first + i, frames.at(i));
                if (seekTarget || (movieState == QVMovie::Running && !nextImageTimer->isActive()))
                    loadAsyncFrame(seekTarget.has_value());
            },
            0, QvAsync::Lane::Foreground);
    if (frameTicket->canceled.load())
        frameTicket.reset();
}

void QVMoviePrivate::loadAsyncFrame(bool seek)
{
    Q_Q(QVMovie);
    // A cached step or a due playback frame need not wait for an
    // unrelated read. The worker still has exclusive use of the decoder.
    if (frameTicket) {
        if (!pendingFrame && !frameMap.count(nextFrameNumber))
            return;
    }
    if (!nextLoadTime)
        nextLoadTime = std::chrono::steady_clock::now();
    const int target = nextFrameNumber;
    waitingForReverse = false;
    if (pendingFrame) {
        if (!seek && nextImageTimer->isActive())
            return;
        auto info = std::exchange(pendingFrame, std::nullopt);
        acceptAsyncFrame(*info, target, seek);
        return;
    }
    if (const auto found = frameMap.find(target); found != frameMap.end()) {
        if (!seek && nextImageTimer->isActive())
            return;
        auto info = found->second;
        cacheOrder.remove(target);
        cacheOrder.push_back(target);
        acceptAsyncFrame(std::move(info), target, seek);
        return;
    }
    // Do not restart the same prefix when rapid requests catch up with
    // the refill. Its completion rechecks the latest target, even on failure.
    if (seek && reverseTicket && target >= reverseFirst && target < reverseEnd) {
        waitingForReverse = true;
        return;
    }
    if (!asyncDecoder) {
#ifdef FOVELLE_MOVIE_TEST_METRICS
        q->setProperty("decoderCreations", q->property("decoderCreations").toInt() + 1);
#endif
        asyncDecoder = std::make_shared<AsyncMovieDecoder>();
        asyncDecoder->sourceLifetime = sourceLifetime;
        asyncDecoder->path = absoluteFilePath;
        asyncDecoder->format = reader->format();
        asyncDecoder->version = sourceVersion;
        asyncDecoder->canvas = canvas;
        asyncDecoder->nativeFrames = nativeAnimation && nativeAnimation->hasNativeFrames();
    }
    const quint64 generation = playbackGeneration;
    const auto decoder = asyncDecoder;
    const bool collect = seek && !reverseTicket && !nativeAnimation
            && cacheMode == QVMovie::CacheAll && !sourceVersion.isEmpty();
    const quint64 historyBudget = collect ? cacheByteLimit / 2 : 0;
    frameTicket = QvAsync::run(
            *q,
            [decoder, target, historyBudget] {
                const auto forecast = ImageDecoding::estimate(decoder->canvas,
                                                              decoder->nativeFrames ? 32 : 16, 64);
                auto reservation = QvImage::reserveResources(
                        forecast.state == ImageDecoding::SizeState::Known ? forecast.bytes
                                                                          : 32ULL * 1024 * 1024,
                        true);
                SeekResult result;
                result.requested = decoder->read(target, &result, historyBudget);
                auto &info = result.requested;
                if (historyBudget && QvFile::version(decoder->path) != decoder->version)
                    return SeekResult{ };
                if (reservation && info.isValid() && !info.endMark) {
                    reservation->resize(info.sizeInBytes() + quint64(info.image.sizeInBytes()));
                    info.reservation = std::move(reservation);
                }
                return result;
            },
            [this, generation, target, q](SeekResult result) {
                if (generation != playbackGeneration)
                    return;
#ifdef FOVELLE_MOVIE_TEST_METRICS
                q->setProperty("readCompletions", q->property("readCompletions").toInt() + 1);
#endif
                frameTicket.reset();
                auto &info = result.requested;
                // A newer reverse request may itself be in this batch. Merge
                // before retrying it, but publish only the current target.
                if (seekTarget && info.isValid() && !info.endMark) {
                    for (const auto &[index, prior] : std::as_const(result.predecessors))
                        if (!frameMap.count(index))
                            cacheFrame(index, prior);
                }
                if (target != nextFrameNumber) {
                    cacheFrame(target, info);
                    if (seekTarget || movieState == QVMovie::Running)
                        loadAsyncFrame(seekTarget.has_value());
                    return;
                }
                const bool seeking = seekTarget == target;
                if (!seeking && (movieState == QVMovie::Paused || nextImageTimer->isActive())) {
                    pendingFrame = std::move(info);
                    if (!steppingBack)
                        prepareForwardFrames(currentFrameNumber);
                    return;
                }
                acceptAsyncFrame(std::move(info), target, seeking);
            },
            0, QvAsync::Lane::Foreground);
}

void QVMoviePrivate::acceptAsyncFrame(QFrameInfo info, int target, bool seek)
{
    Q_Q(QVMovie);
    if (!seek && movieState != QVMovie::Running)
        return;
    const bool wrap = seek && wrapSeekAtEnd;
    seekTarget.reset();
    wrapSeekAtEnd = false;
    const auto generation = playbackGeneration;
    if (info.endMark && target > 0) {
        haveReadAll = true;
        if (seek) {
            if (wrap)
                jumpToFrame(0);
            return;
        }
        if (isFirstIteration) {
            playCounter = q->loopCount();
            isFirstIteration = false;
        }
        if (playCounter == 0) {
            finishPlayback();
            return;
        }
        if (playCounter > 0)
            --playCounter;
        nextFrameNumber = 0;
        loadAsyncFrame();
        return;
    }
    if (!info.isValid() || info.endMark) {
        emit q->error(QImageReader::InvalidDataError);
        if (!seek && generation == playbackGeneration)
            finishPlayback();
        return;
    }
    greatestFrameNumber = qMax(greatestFrameNumber, target);
    cacheFrame(target, info);
    publishFrame(info);
}

void QVMoviePrivate::_q_loadNextFrame(bool starting)
{
    Q_Q(QVMovie);
    if (asyncPlayback) {
        if (starting && movieState == QVMovie::NotRunning) {
            enterState(QVMovie::Running);
            emit q->started();
        }
        loadAsyncFrame();
        return;
    }
    const auto loadStartTime = std::chrono::steady_clock::now();
    if (next()) {
        if (starting && movieState == QVMovie::NotRunning) {
            enterState(QVMovie::Running);
            emit q->started();
        }

        if (frameRect.size() != currentPixels.rect().size()) {
            frameRect = currentPixels.rect();
            emit q->resized(frameRect.size());
        }

        emit q->updated(frameRect);
        emit q->frameChanged(currentFrameNumber);

        if (speed && movieState == QVMovie::Running) {
            nextLoadTime = (nextLoadTime.has_value() ? nextLoadTime.value() : loadStartTime)
                    + std::chrono::milliseconds(nextDelay);
            const int adjustedNextDelay =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                            nextLoadTime.value() - std::chrono::steady_clock::now())
                            .count();
            if (adjustedNextDelay < -1000) {
                // If we get too far behind, don't try to catch up
                nextLoadTime = std::nullopt;
            }
            nextImageTimer->start(std::max(0, adjustedNextDelay));
        }
    } else {
        // Could not read another frame
        if (!isDone()) {
            emit q->error(reader->error());
        }

        // Graceful finish
        if (movieState != QVMovie::Paused) {
            nextFrameNumber = 0;
            nextLoadTime = std::nullopt;
            isFirstIteration = true;
            playCounter = -1;
            enterState(QVMovie::NotRunning);
            emit q->finished();
        }
    }
}

bool QVMoviePrivate::isValid() const
{
    Q_Q(const QVMovie);

    if (greatestFrameNumber >= 0)
        return true; // have we seen valid data
    bool canRead = reader->canRead();
    if (!canRead) {
        // let the consumer know it's broken
        //
        // ### the const_cast here is ugly, but 'const' of this method is
        // technically wrong right now, since it may cause the underlying device
        // to open.
        emit const_cast<QVMovie *>(q)->error(reader->error());
    }
    return canRead;
}

bool QVMoviePrivate::jumpToFrame(int frameNumber, bool wrapAtEnd)
{
    if (frameNumber < 0)
        return false;
    const int count = preparedCount >= 0 ? preparedCount
            : nativeAnimation            ? nativeAnimation->frameCount()
                                         : 0;
    if (count > 0 && frameNumber >= count)
        return false;
    if (currentFrameNumber == frameNumber && !seekTarget)
        return true;
    if (asyncPlayback) {
        if (nextFrameNumber != frameNumber)
            pendingFrame.reset();
        nextFrameNumber = frameNumber;
        seekTarget = frameNumber;
        wrapSeekAtEnd = wrapAtEnd;
        nextImageTimer->stop();
        nextLoadTime.reset();
        loadAsyncFrame(true);
        return true;
    }
    nextFrameNumber = frameNumber;
    // A paused movie can still own an in-flight read or a pending result.
    cancelNextLoad();
    _q_loadNextFrame();
    return (nextFrameNumber == currentFrameNumber + 1);
}

int QVMoviePrivate::frameCount() const
{
    int result;
    if ((result = preparedCount >= 0 ? preparedCount : reader->imageCount()) != 0)
        return result;
    if (haveReadAll)
        return greatestFrameNumber + 1;
    return 0; // Don't know
}

bool QVMoviePrivate::stepFrame(int direction)
{
    const int from = seekTarget.value_or(currentFrameNumber);
    if (direction < 0 && from >= 0) {
        steppingBack = true;
        preparePreviousFrames(from);
    } else if (steppingBack) {
        prepareForwardFrames(from, true);
        cancelReverse();
    }
    const int target = from + direction;
    const int count = q_ptr->frameCount();
    if (target < 0)
        return jumpToFrame(count - 1);
    if (count > 0 && target >= count)
        return jumpToFrame(0);
    return jumpToFrame(target, direction > 0 && count == 0);
}

QVMovie::QVMovie(QObject *parent) : QObject(parent), d_ptr(new QVMoviePrivate)
{
    Q_D(QVMovie);
    d->init(this, std::make_unique<QImageReader>());
}

QVMovie::QVMovie(QIODevice *device, const QByteArray &format, QObject *parent)
    : QObject(parent), d_ptr(new QVMoviePrivate)
{
    Q_D(QVMovie);
    d->init(this, std::make_unique<QImageReader>(device, format));
    d->initialDevicePos = device->pos();
}

QVMovie::QVMovie(const QString &fileName, const QByteArray &format, QObject *parent)
    : QObject(parent), d_ptr(new QVMoviePrivate)
{
    Q_D(QVMovie);
    d->init(this, std::make_unique<QImageReader>(fileName, format));
    d->absoluteFilePath = QDir(fileName).absolutePath();
    d->configureNativeAnimation();
    if (d->reader->device())
        d->initialDevicePos = d->reader->device()->pos();
}

QVMovie::~QVMovie()
{
    Q_D(QVMovie);
    d->cancelNextLoad();
    d->reader.reset();
    d->nativeAnimation.reset();
    d->sourceLifetime.reset();
}

void QVMovie::setDevice(QIODevice *device)
{
    stop();
    Q_D(QVMovie);
    d->nativeAnimation.reset();
    d->sourceVersion.clear();
    d->canvas = { };
    d->reader->setDevice(device);
    d->reset();
    d->sourceLifetime.reset();
}

QIODevice *QVMovie::device() const
{
    Q_D(const QVMovie);
    return d->reader->device();
}

void QVMovie::setFileName(const QString &fileName, std::shared_ptr<void> sourceLifetime)
{
    stop();
    Q_D(QVMovie);
    d->absoluteFilePath = fileName.isEmpty() ? QString() : QDir(fileName).absolutePath();
    d->reader->setFileName(fileName);
    d->sourceVersion.clear();
    d->canvas = { };
    d->configureNativeAnimation();
    d->reset();
    d->sourceLifetime = std::move(sourceLifetime);
}

QVMovie::PlaybackSource QVMovie::probePlayback(const QString &fileName, QImageReader &reader)
{
    PlaybackSource source;
    source.native = nativeAnimationFor(fileName);
    if (source.native) {
        source.count = source.native->frameCount();
        source.repeats = source.native->loopCount();
        source.animated = source.count != 1;
    } else if (reader.supportsAnimation() && reader.canRead()) {
        source.count = reader.imageCount();
        source.repeats = reader.loopCount();
        source.animated = source.count != 1;
    }
    return source;
}

void QVMovie::preparePlayback(PlaybackSource &source, const QString &fileName,
                              const QImage &firstImage, const QvImage::HDRImagePtr &firstSurface,
                              int firstDelay, bool speculative)
{
    if (!source.animated)
        return;
    auto decoder = std::make_shared<AsyncMovieDecoder>();
    decoder->path = fileName;
    decoder->version = QvFile::version(fileName);
    decoder->canvas = firstSurface ? firstSurface->metadata().pixelSize : firstImage.size();
    decoder->native = source.native;
    decoder->nativeFrames = source.native && source.native->hasNativeFrames();
    source.preparedDecoder = decoder;
    if (firstSurface) {
        source.preparedFrames.append({ firstImage, firstSurface, firstDelay });
    } else {
        const auto first = decoder->read(0);
        if (!first.isValid() || first.endMark)
            return;
        source.preparedFrames.append({ first.image, first.surface, first.delay });
    }

    if (source.native) {
        source.count = source.native->frameCount();
        source.repeats = source.native->loopCount();
    }
    // One short forward buffer is useful on a neighbor. Long-delay and large
    // frames can wait for playback's deadline-driven lookahead.
    const auto &first = source.preparedFrames.first();
    if (speculative && (!source.native || source.native->isTimed()) && first.delay <= 250
        && (source.count == 0 || source.count > 1) && !QvAsync::isCanceled()) {
        const auto footprint =
                ImageDecoding::estimate(decoder->canvas, decoder->nativeFrames ? 32 : 16, 64);
        if (footprint.state == ImageDecoding::SizeState::Known) {
            const auto reserved = QvImage::reserveResources(footprint.bytes, false);
            if (reserved) {
                const auto next = decoder->read(1);
                if (next.isValid() && !next.endMark)
                    source.preparedFrames.append({ next.image, next.surface, next.delay });
            }
        }
    }
    for (const auto &frame : std::as_const(source.preparedFrames))
        source.preparedBytes += quint64(frame.image.sizeInBytes())
                + (frame.surface ? frame.surface->retainedBytes() : 0);
}

void QVMovie::setPreparedFileName(const QString &fileName, const PlaybackSource &source,
                                  std::shared_ptr<void> sourceLifetime)
{
    stop();
    Q_D(QVMovie);
    d->absoluteFilePath = fileName;
    d->reader->setFileName(fileName);
    d->nativeAnimation = source.native;
    d->reset();
    d->sourceLifetime = std::move(sourceLifetime);
    d->preparedCount = source.count;
    d->preparedRepeats = source.repeats;
    if (source.preparedDecoder) {
        d->sourceVersion = source.preparedDecoder->version;
        d->canvas = source.preparedDecoder->canvas;
        if (!source.preparedDecoder->claimed) {
            source.preparedDecoder->claimed = true;
            source.preparedDecoder->sourceLifetime = d->sourceLifetime;
            d->asyncDecoder = source.preparedDecoder;
        }
    }
    if (!source.preparedFrames.isEmpty()) {
        d->pendingFrame = QFrameInfo(source.preparedFrames.first());
        d->preparePreviousFrames(0);
        for (int index = 1; index < source.preparedFrames.size(); ++index)
            d->cacheFrame(index, QFrameInfo(source.preparedFrames.at(index)));
    }
}

QString QVMovie::fileName() const
{
    Q_D(const QVMovie);
    return d->reader->fileName();
}

void QVMovie::setFormat(const QByteArray &format)
{
    Q_D(QVMovie);
    d->reader->setFormat(format);
}

QByteArray QVMovie::format() const
{
    Q_D(const QVMovie);
    return d->reader->format();
}

void QVMovie::setBackgroundColor(const QColor &color)
{
    Q_D(QVMovie);
    d->reader->setBackgroundColor(color);
}

QColor QVMovie::backgroundColor() const
{
    Q_D(const QVMovie);
    return d->reader->backgroundColor();
}

QVMovie::MovieState QVMovie::state() const
{
    Q_D(const QVMovie);
    return d->movieState;
}

QRect QVMovie::frameRect() const
{
    Q_D(const QVMovie);
    return d->frameRect;
}

QPixmap QVMovie::currentPixmap() const
{
    Q_D(const QVMovie);
    return QPixmap::fromImage(d->currentPixels);
}

QImage QVMovie::currentImage() const
{
    Q_D(const QVMovie);
    return d->currentPixels;
}

QvImage::HDRImagePtr QVMovie::currentNativeFrame() const
{
    Q_D(const QVMovie);
    return d->currentSurface;
}

bool QVMovie::isTimed() const
{
    Q_D(const QVMovie);
    return !d->nativeAnimation || d->nativeAnimation->isTimed();
}

bool QVMovie::hasNativeFrames() const
{
    Q_D(const QVMovie);
    return d->nativeAnimation && d->nativeAnimation->hasNativeFrames();
}

bool QVMovie::isValid() const
{
    Q_D(const QVMovie);
    if (d->nativeAnimation)
        return d->nativeAnimation->isValid();
    return d->isValid();
}

bool QVMovie::supportsAnimation() const
{
    Q_D(const QVMovie);
    return d->nativeAnimation || d->reader->supportsAnimation();
}

QImageReader::ImageReaderError QVMovie::lastError() const
{
    Q_D(const QVMovie);
    return d->reader->error();
}

QString QVMovie::lastErrorString() const
{
    Q_D(const QVMovie);
    return d->reader->errorString();
}

int QVMovie::frameCount() const
{
    Q_D(const QVMovie);
    if (d->preparedCount >= 0)
        return d->preparedCount;
    if (d->nativeAnimation)
        return d->nativeAnimation->frameCount();
    return d->frameCount();
}

int QVMovie::nextFrameDelay() const
{
    Q_D(const QVMovie);
    return d->nextDelay;
}

int QVMovie::currentFrameNumber() const
{
    Q_D(const QVMovie);
    return d->currentFrameNumber;
}

bool QVMovie::jumpToNextFrame()
{
    Q_D(QVMovie);
    return d->stepFrame(1);
}

bool QVMovie::jumpToPreviousFrame()
{
    Q_D(QVMovie);
    return d->stepFrame(-1);
}

bool QVMovie::jumpToFrame(int frameNumber, bool pausePlayback)
{
    Q_D(QVMovie);
    if (pausePlayback) {
        const int count = frameCount();
        if (frameNumber < 0 || (count > 0 && frameNumber >= count))
            return false;
        if (d->movieState == NotRunning && d->currentFrameNumber >= 0)
            d->enterState(Paused);
        else
            setPaused(true);
        d->steppingBack = false;
        // A direct timeline seek can land far from the initial tail.
        // Prepare its predecessors while paused, before the first key.
        if (frameNumber > 0 && !d->frameMap.count(frameNumber - 1)) {
            d->cancelReverse();
            d->preparePreviousFrames(frameNumber);
        } else if (frameNumber == 0 && !d->frameMap.count(count - 1))
            d->preparePreviousFrames(0);
    }
    return d->jumpToFrame(frameNumber);
}

QVMovie::PreviewReader QVMovie::framePreviewBatch(const QList<int> &indices,
                                                  PreviewReader fallback) const
{
    Q_D(const QVMovie);
    // Snapshot on the owner thread. Keep the leases with the shared pixels
    // until scaling finishes, even if playback evicts the corresponding frame.
    std::map<int, QFrameInfo> ready;
    for (int index : indices) {
        const auto it = d->frameMap.find(index);
        if (it != d->frameMap.end() && !it->second.image.isNull() && !it->second.surface)
            ready.emplace(index, it->second);
        else if (index == d->nextFrameNumber && d->pendingFrame && !d->pendingFrame->surface
                 && !d->pendingFrame->image.isNull())
            ready.emplace(index, *d->pendingFrame);
    }
    if (ready.empty())
        return fallback;
    return [ready = std::move(ready), fallback = std::move(fallback), path = d->absoluteFilePath,
            version = d->sourceVersion](int index, const QSize &size) {
        const auto it = ready.find(index);
        if (it == ready.end())
            return fallback ? fallback(index, size) : QImage();
        if (!version.isEmpty() && QvFile::version(path) != version)
            return QImage();
        return it->second.image;
    };
}

QVMovie::PreviewReader QVMovie::framePreviewReader() const
{
    Q_D(const QVMovie);
    // Batch closures copy the reader. Keep its lazy index with the shared
    // decoder so a backward step does not rebuild the same checkpoints.
    struct PreviewDecoder : AsyncMovieDecoder
    {
        bool triedIndex = false;
        std::function<QImage(int)> indexed;
    };
    auto decoder = std::make_shared<PreviewDecoder>();
    decoder->sourceLifetime = d->sourceLifetime;
    decoder->path = d->absoluteFilePath;
    decoder->version = d->sourceVersion;
    decoder->canvas = d->canvas;
    decoder->nativeFrames = d->nativeAnimation && d->nativeAnimation->hasNativeFrames();
    return [decoder, count = frameCount()](int index, const QSize &size) {
        const auto forecast =
                ImageDecoding::estimate(decoder->canvas, decoder->nativeFrames ? 32 : 16, 64);
        const auto resources = QvImage::reserveResources(
                forecast.state == ImageDecoding::SizeState::Known ? forecast.bytes
                                                                  : 32ULL * 1024 * 1024,
                true);
        if (!resources || QvAsync::isCanceled())
            return QImage();
        if (!decoder->triedIndex) {
            decoder->triedIndex = true;
            if (!decoder->nativeFrames && decoder->path.endsWith(".gif", Qt::CaseInsensitive)
                && !decoder->version.isEmpty()
                && QvFile::version(decoder->path) == decoder->version)
                decoder->indexed = QvImage::gifPreviewReader(decoder->path, decoder->canvas, count);
        }
        decoder->previewBounds = size;
        QFrameInfo frame;
        if (decoder->indexed) {
            frame.image = decoder->indexed(index);
            if (frame.image.isNull())
                decoder->indexed = { };
        }
        if (frame.image.isNull() && !QvAsync::isCanceled())
            frame = decoder->read(index);
        if (decoder->nativeFrames && !frame.image.isNull()) {
            // Native sequence readers retain their latest decoded frame.
            if (!decoder->decoderResources)
                decoder->decoderResources = QvImage::reserveResources(frame.sizeInBytes(), true);
            else
                decoder->decoderResources->resize(frame.sizeInBytes());
        }
        if ((!decoder->version.isEmpty() && QvFile::version(decoder->path) != decoder->version)
            || QvAsync::isCanceled())
            return QImage();
        if (frame.image.width() > size.width() || frame.image.height() > size.height())
            return frame.image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        return frame.image;
    };
}

int QVMovie::loopCount() const
{
    Q_D(const QVMovie);
    if (d->preparedCount >= 0)
        return d->preparedRepeats;
    if (d->nativeAnimation)
        return d->nativeAnimation->loopCount();
    return d->reader->loopCount();
}

void QVMovie::setPaused(bool paused)
{
    Q_D(QVMovie);
    if (paused) {
        if (d->movieState == NotRunning || d->movieState == Paused)
            return;
        // Keep the decoder and its single in-flight read alive. Recreating a
        // GIF reader would replay every preceding frame on resume.
        d->nextImageTimer->stop();
        d->nextLoadTime.reset();
        d->enterState(Paused);
    } else {
        if (!isTimed())
            return;
        if (d->movieState == Running)
            return;
        d->nextLoadTime.reset();
        if (d->steppingBack) {
            d->prepareForwardFrames(d->currentFrameNumber, true);
            d->cancelReverse();
        }
        d->enterState(Running);
        d->_q_loadNextFrame();
    }
}

void QVMovie::setSpeed(int percentSpeed)
{
    Q_D(QVMovie);
    if (d->speed == percentSpeed || percentSpeed < 0)
        return;
    int oldSpeed = d->speed;
    d->speed = percentSpeed;
    if (d->movieState == Running) {
        if (!percentSpeed)
            d->cancelNextLoad();
        else if (!oldSpeed)
            d->_q_loadNextFrame();
        else {
            const auto withNewSpeed = [oldSpeed, percentSpeed](int duration) {
                const qint64 scaled = qint64(duration) * oldSpeed / percentSpeed;
                return int(qMin(scaled, qint64(std::numeric_limits<int>::max())));
            };
            d->nextDelay = withNewSpeed(d->nextDelay);
            if (d->nextImageTimer->isActive()) {
                const int remaining = withNewSpeed(d->nextImageTimer->remainingTime());
                d->nextLoadTime =
                        std::chrono::steady_clock::now() + std::chrono::milliseconds(remaining);
                d->nextImageTimer->start(remaining);
            }
        }
    }
}

int QVMovie::speed() const
{
    Q_D(const QVMovie);
    return d->speed;
}

void QVMovie::start()
{
    Q_D(QVMovie);
    if (!isTimed()) {
        d->enterState(Paused);
        if (d->pendingFrame) {
            const auto first = std::exchange(d->pendingFrame, std::nullopt);
            d->cacheFrame(0, *first);
            d->publishFrame(*first);
        } else {
            d->jumpToFrame(0);
        }
        return;
    }
    if (d->movieState == NotRunning) {
        d->_q_loadNextFrame(true);
    } else if (d->movieState == Paused) {
        setPaused(false);
    }
}

void QVMovie::stop()
{
    Q_D(QVMovie);
    d->cancelNextLoad();
    if (d->movieState == NotRunning)
        return;
    d->enterState(NotRunning);
    d->nextFrameNumber = 0;
}

QSize QVMovie::scaledSize()
{
    Q_D(QVMovie);
    return d->reader->scaledSize();
}

void QVMovie::setScaledSize(const QSize &size)
{
    Q_D(QVMovie);
    d->reader->setScaledSize(size);
}

QList<QByteArray> QVMovie::supportedFormats()
{
    QList<QByteArray> list = QImageReader::supportedImageFormats();

    QBuffer buffer;
    buffer.open(QIODevice::ReadOnly);

    const auto doesntSupportAnimation = [&buffer](const QByteArray &format) {
        return !QImageReader(&buffer, format).supportsOption(QImageIOHandler::Animation);
    };

    list.removeIf(doesntSupportAnimation);
    return list;
}

QVMovie::CacheMode QVMovie::cacheMode() const
{
    Q_D(const QVMovie);
    return d->cacheMode;
}

void QVMovie::setCacheMode(CacheMode cacheMode)
{
    Q_D(QVMovie);
    d->cacheMode = cacheMode;
    if (cacheMode == CacheNone) {
        d->cancelReverse();
        d->frameMap.clear();
        d->cacheOrder.clear();
        d->cachedBytes = 0;
    }
}

void QVMovie::setCacheByteLimit(quint64 bytes)
{
    Q_D(QVMovie);
    if (bytes < d->cacheByteLimit)
        d->cancelReverse();
    d->cacheByteLimit = bytes;
    while (d->cachedBytes > bytes && !d->cacheOrder.empty()) {
        const int victim = d->cacheOrder.front();
        d->cacheOrder.pop_front();
        d->cachedBytes -= d->frameMap.at(victim).sizeInBytes();
        d->frameMap.erase(victim);
    }
}
quint64 QVMovie::cachedBytes() const
{
    Q_D(const QVMovie);
    return d->cachedBytes;
}
void QVMovie::setAsyncPlayback(bool enabled)
{
    Q_D(QVMovie);
    if (d->asyncPlayback == enabled)
        return;
    d->cancelNextLoad();
    d->asyncPlayback = enabled;
}
QT_END_NAMESPACE
