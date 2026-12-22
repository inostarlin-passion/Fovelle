// Copyright (C) 2016 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
// Qt-Security score:significant reason:default

#ifndef QVMOVIE_H
#define QVMOVIE_H

#include <QtGui/qtguiglobal.h>

#include <QtCore/qobject.h>
#include <QtCore/qbytearray.h>
#include <QtCore/qlist.h>
#include <QtCore/qscopedpointer.h>
#include <QtGui/qimagereader.h>
#include <functional>
#include <memory>
#include "imageresources.h"
#include "imagedecoding.h"

QT_REQUIRE_CONFIG(movie);

QT_BEGIN_NAMESPACE

class QByteArray;
class QColor;
class QIODevice;
class QImage;
class QPixmap;
class QRect;
class QSize;

class QVMoviePrivate;
struct AsyncMovieDecoder;
class QVMovie : public QObject
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(QVMovie)
    Q_PROPERTY(int speed READ speed WRITE setSpeed)
    Q_PROPERTY(CacheMode cacheMode READ cacheMode WRITE setCacheMode)
public:
    struct PlaybackSource
    {
        bool animated = false;
        std::shared_ptr<QvImage::AnimatedImage> native;
        QList<QvImage::MovieFrame> preparedFrames;
        std::shared_ptr<AsyncMovieDecoder> preparedDecoder;
        quint64 preparedBytes = 0;
        int count = 0;
        int repeats = 0;
    };

    enum MovieState { NotRunning, Paused, Running };
    Q_ENUM(MovieState)
    enum CacheMode { CacheNone, CacheAll };
    Q_ENUM(CacheMode)

    explicit QVMovie(QObject *parent = nullptr);
    explicit QVMovie(QIODevice *device, const QByteArray &format = QByteArray(),
                     QObject *parent = nullptr);
    explicit QVMovie(const QString &fileName, const QByteArray &format = QByteArray(),
                     QObject *parent = nullptr);
    ~QVMovie();

    static QList<QByteArray> supportedFormats();
    static PlaybackSource probePlayback(const QString &fileName, QImageReader &reader);

    static void preparePlayback(PlaybackSource &source, const QString &fileName,
                                const QImage &firstImage, const QvImage::HDRImagePtr &firstSurface,
                                int firstDelay, bool speculative);

    void setDevice(QIODevice *device);
    QIODevice *device() const;

    void setFileName(const QString &fileName, std::shared_ptr<void> sourceLifetime = { });
    void setPreparedFileName(const QString &fileName, const PlaybackSource &source,
                             std::shared_ptr<void> sourceLifetime);
    QString fileName() const;

    void setFormat(const QByteArray &format);
    QByteArray format() const;

    void setBackgroundColor(const QColor &color);
    QColor backgroundColor() const;

    MovieState state() const;

    QRect frameRect() const;
    QImage currentImage() const;
    QPixmap currentPixmap() const;
    QvImage::HDRImagePtr currentNativeFrame() const;
    bool isTimed() const;
    bool hasNativeFrames() const;

    bool isValid() const;
    bool supportsAnimation() const;
    QImageReader::ImageReaderError lastError() const;
    QString lastErrorString() const;

    bool jumpToFrame(int frameNumber, bool pausePlayback = false);
    using PreviewReader = std::function<QImage(int, const QSize &)>;
    PreviewReader framePreviewReader() const;
    PreviewReader framePreviewBatch(const QList<int> &indices, PreviewReader fallback) const;
    int loopCount() const;
    int frameCount() const;
    int nextFrameDelay() const;
    int currentFrameNumber() const;

    int speed() const;

    QSize scaledSize();
    void setScaledSize(const QSize &size);

    CacheMode cacheMode() const;
    void setCacheMode(CacheMode mode);
    void setCacheByteLimit(quint64 bytes);
    quint64 cachedBytes() const;
    void setAsyncPlayback(bool enabled);

Q_SIGNALS:
    void started();
    void resized(const QSize &size);
    void updated(const QRect &rect);
    void stateChanged(QVMovie::MovieState state);
    void error(QImageReader::ImageReaderError error);
    void finished();
    void frameChanged(int frameNumber);

public Q_SLOTS:
    void start();
    bool jumpToNextFrame();
    bool jumpToPreviousFrame();
    void setPaused(bool paused);
    void stop();
    void setSpeed(int percentSpeed);

private:
    Q_DISABLE_COPY(QVMovie)

    QScopedPointer<QVMoviePrivate> d_ptr;
};

QT_END_NAMESPACE

#endif // QVMOVIE_H
