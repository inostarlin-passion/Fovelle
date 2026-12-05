#ifndef QVIMAGELOADER_H
#define QVIMAGELOADER_H

#include "imageresources.h"
#include "qvnamespace.h"
#include "colorinformation.h"
#include "asyncwork.h"
#include <functional>

#include <optional>
#include <memory>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QThreadPool>
#include "qvmovie.h"

class QVImageLoader : public QObject
{
    Q_OBJECT

public:
    struct ErrorData
    {
        int errorNum;
        QString errorString;
    };

    struct Result
    {
        std::shared_ptr<void> sourceLifetime;
        QImage image;
        QvColor::SourceInfo sourceColor;
        Qv::VectorImageData vectorImage;
        QvImage::SDRImagePtr sdrImage;
        QvImage::HDRImagePtr hdrImage;
        QvImage::HDRMetadata hdrMetadata;
        QString cameraModel;
        QString absoluteFilePath;
        qint64 fileSize = 0;
        QDateTime lastModified;
        bool sourceIsFile = false;
        bool isMultiFrameImage = false;
        QVMovie::PlaybackSource playback;
        QSize intrinsicSize;
        double decodeMilliseconds = 0.0;
        QByteArray fileVersionStamp;
        bool versionMismatch = false;
        bool versionUnavailable = false;
        bool preloadRejected = false;
        quint64 estimatedDecodedBytes = 0;
        QString preloadRejectionReason;
        std::optional<ErrorData> errorData;
    };

    struct PreloadAdmission
    {
        bool allowed = true;
        qint64 fileSize = 0;
        QSize pixelSize;
        quint64 estimatedDecodedBytes = 0;
        QString reason;
    };

    struct DesiredImage
    {
        QString absoluteFilePath;
        int priority = 0;
    };

    using ReadFunction = std::function<Result(const QString &, int, bool)>;
    explicit QVImageLoader(QObject *parent = nullptr, ReadFunction read = { });
    ~QVImageLoader() override;

    void setLargestDimension(int value);

    static PreloadAdmission preloadAdmissionForFile(const QString &absoluteFilePath);

    quint64 requestImage(const QString &absoluteFilePath, bool forceReload = false,
                         std::shared_ptr<void> sourceLifetime = { });
    static QByteArray fileVersion(const QString &path);
    static Result readComparisonImage(const QString &path);
    using VersionReader = std::function<QByteArray(const QString &)>;
    quint64 requestVersionedImage(const QString &path, const QByteArray &version,
                                  VersionReader readVersion = fileVersion);
    void setDesiredImages(const QList<DesiredImage> &desiredImages);
    void cancelPendingRequest();
    void clear();

    // Stop speculative and foreground decode work while the application is
    // still alive, so queued callbacks cannot outlive the GUI teardown.
    void shutdownAsyncWork();

signals:
    void imageReady(quint64 requestId, const QVImageLoader::Result &result);
    void versionedImageVerified(quint64 requestId);
    void loadStarted(const QString &absoluteFilePath, int priority);
    void preloadSkipped(const QString &absoluteFilePath, qint64 fileSize,
                        quint64 estimatedDecodedBytes, const QString &reason);

private:
    enum class State { Queued, Loading, Cached };

    struct Entry
    {
        std::shared_ptr<void> sourceLifetime;
        int priority = 0;
        bool desired = false;
        bool reloadAfterFinish = false;
        State state = State::Queued;
        quint64 generation = 0;
        std::optional<Result> result;
        QvAsync::Ticket ticket;
    };

    struct PendingRequest
    {
        quint64 id;
        QString absoluteFilePath;
    };

    static QString normalizePath(const QString &path);
    static Result readFile(const QString &absoluteFilePath, int largestDimension, bool isPreload);

    bool isWanted(const QString &absoluteFilePath, const Entry &entry) const;
    void queueCachedDelivery(quint64 requestId, const QString &absoluteFilePath);
    void deliverResult(quint64 requestId, const QString &absoluteFilePath);
    void cancelUnwantedJobs();
    void startReadyJobs();
    void startJob(const QString &absoluteFilePath);
    void jobFinished(const QString &absoluteFilePath, quint64 generation, Result result,
                     bool changedDuringRead);

    QvAsync::Ticket foregroundValidationTicket;
    QHash<QString, Entry> entries;
    std::optional<PendingRequest> pendingRequest;
    ReadFunction readFunction;
    bool asyncWorkShutDown{ false };

    quint64 nextRequestId = 0;
    quint64 nextJobGeneration = 0;
    int largestDimension = 1920;
};

Q_DECLARE_METATYPE(QVImageLoader::Result)

#endif // QVIMAGELOADER_H
