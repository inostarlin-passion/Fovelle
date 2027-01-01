#ifndef QVIMAGELOADER_H
#define QVIMAGELOADER_H

#include "imageresources.h"
#include "imagedecoding.h"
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
        QvImage::ResourceReservation resources;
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
        QvImage::Dimensions dimensions;
        int imageIndex = 0;
        int imageCount = 1;
        bool deferredByBudget = false;
        double decodeMilliseconds = 0.0;
        QByteArray fileVersionStamp;
        bool versionMismatch = false;
        bool versionUnavailable = false;
        std::optional<ErrorData> errorData;
    };

    struct PreloadAdmission
    {
        bool allowed = true;
        qint64 fileSize = 0;
        QSize pixelSize;
        quint64 estimatedDecodedBytes = 0;
        quint64 peakBytes = 0;
        ImageDecoding::SizeState sizeState = ImageDecoding::SizeState::Unknown;
        QString reason;
    };

    struct DesiredImage
    {
        QString absoluteFilePath;
        int priority = 0;
        bool lookAhead = false;
    };

    using ReadFunction = std::function<Result(const QString &, int, bool)>;
    using VersionReader = std::function<QByteArray(const QString &)>;
    static QByteArray fileVersion(const QString &path);
    explicit QVImageLoader(QObject *parent = nullptr, ReadFunction read = { },
                           VersionReader readVersion = fileVersion);
    ~QVImageLoader() override;

    void setLargestDimension(int value);

    static PreloadAdmission preloadAdmissionForFile(const QString &absoluteFilePath,
                                                    int imageIndex = -1);

    quint64 requestImage(const QString &absoluteFilePath, bool forceReload = false,
                         std::shared_ptr<void> sourceLifetime = { }, int imageIndex = -1);
    static Result readComparisonImage(const QString &path);
    static Result readThumbnailFallback(const QString &path, int largestDimension);
    quint64 requestVersionedImage(const QString &path, const QByteArray &version,
                                  VersionReader readVersion = fileVersion);
    void setDesiredImages(const QList<DesiredImage> &desiredImages);
    void discardPreloadsExcept(const QString &absoluteFilePath);
    void cancelPendingRequest();
    void clear();

    // Stop speculative and foreground decode work while the application is
    // still alive, so queued callbacks cannot outlive the GUI teardown.
    void shutdownAsyncWork();

signals:
    void imageReady(quint64 requestId, const QVImageLoader::Result &result);
    void versionedImageVerified(quint64 requestId);
    void preloadReady(const QString &absoluteFilePath);
    void loadStarted(const QString &absoluteFilePath, int priority);

private:
    enum class State { Queued, Loading, Cached };

    struct DecodeTask;
    struct Entry
    {
        std::shared_ptr<void> sourceLifetime;
        int priority = 0;
        bool desired = false;
        bool reloadAfterFinish = false;
        State state = State::Queued;
        quint64 generation = 0;
        std::optional<Result> result;
        std::shared_ptr<DecodeTask> task;
        QString path;
        int imageIndex = -1;
        int dimension = 0;
    };

    struct PendingRequest
    {
        quint64 id;
        QString key;
        QByteArray expectedVersion;
        bool validating = false;
        bool revalidateAfterDecode = false;
    };

    static QString normalizePath(const QString &path);
    static PreloadAdmission probeForAdmission(const QString &path, int index,
                                              std::shared_ptr<QvImage::NativeProbe> *reuse);
    static Result readFile(const QString &absoluteFilePath, int largestDimension, int imageIndex,
                           const std::atomic<int> &priority, bool thumbnailOnly = false);
    quint64 request(const QString &path, bool forceReload, std::shared_ptr<void> sourceLifetime,
                    int imageIndex, quint64 requestId, QByteArray expectedVersion = { });
    void detach(Entry &entry);

    bool isWanted(const QString &absoluteFilePath, const Entry &entry) const;
    void queueCachedDelivery(quint64 requestId, const QString &absoluteFilePath);
    void deliverResult(quint64 requestId, const QString &absoluteFilePath);
    void cancelUnwantedJobs();
    void startReadyJobs(const QString &lookAheadKey = { });
    void startJob(const QString &key);
    void jobFinished(const QString &absoluteFilePath, quint64 generation, Result result,
                     bool changedDuringRead);

    QvAsync::Ticket foregroundValidationTicket;
    QHash<QString, Entry> entries;
    std::optional<PendingRequest> pendingRequest;
    ReadFunction readFunction;
    VersionReader versionReader;
    QString displayedPath;
    bool asyncWorkShutDown{ false };

    quint64 nextRequestId = 0;
    quint64 nextJobGeneration = 0;
    int largestDimension = 1920;
};

Q_DECLARE_METATYPE(QVImageLoader::Result)

#endif // QVIMAGELOADER_H
