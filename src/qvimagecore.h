#ifndef QVIMAGECORE_H
#define QVIMAGECORE_H

#include "imageresources.h"
#include "histogram.h"
#include "filenavigation.h"
#include "qvnamespace.h"
#include "qvfileenumerator.h"
#include "qvimageloader.h"
#include "imagecoresettings.h"
#include "qvmovie.h"
#include <optional>
#include <QObject>
#include <QPixmap>
#include <QFileInfo>
#include <QTimer>
#include <QColorSpace>

class QVImageCore : public QObject
{
    Q_OBJECT

public:
    using ErrorData = QVImageLoader::ErrorData;
    using ReadData = QVImageLoader::Result;

    struct FileDetails
    {
        QFileInfo fileInfo;
        QVFileEnumerator::CompatibleFileList folderFileInfoList;
        int loadedIndexInFolder = -1;
        qint64 sourceFileSize = 0;
        bool sourceIsFile = false;
        bool isPixmapLoaded = false;
        bool isMovieLoaded = false;
        bool isNativeHDRLoaded = false;
        bool isNativeSDRLoaded = false;
        bool isVectorLoaded = false;
        QSize baseImageSize;
        QvImage::Dimensions dimensions;
        QByteArray fileVersion;
        int imageIndex = 0;
        int imageCount = 1;
        QSize loadedPixmapSize;
        QColorSpace targetColorSpace;
        QColorSpace actualColorSpace;
        QString cameraModel;
        QvColor::SourceInfo sourceColor;
        QvImage::HDRMetadata hdrMetadata;
        double decodeMilliseconds = 0.0;
        std::optional<ErrorData> errorData;

        void updateLoadedIndexInFolder();
    };

    enum class GoToFileResult { Unavailable, Unchanged, LoadRequested };

    struct ThumbnailSource
    {
        QvImage::ResourceReservation resources;
        QImage image;
    };

    explicit QVImageCore(QObject *parent = nullptr);
    using DisplayColorSpace = std::function<QColorSpace()>;
    explicit QVImageCore(const ImageCoreSettings &settings, QObject *parent = nullptr,
                         DisplayColorSpace displayColorSpace = { });
    ~QVImageCore() override;

    void loadFile(const QString &fileName, bool isReloading = false, const QString &baseDir = "",
                  bool debouncePreloading = false, std::shared_ptr<void> sourceLifetime = { });
    void loadClipboardImage(const QImage &image);
    void closeImage(const bool stayInDir = false);
    void commitComparisonImage(const ReadData &data);
    void setComparisonPreloadsSuspended(bool suspended);
    void noteViewportMotion();
    GoToFileResult goToFile(Qv::GoToFileMode mode, int index = 0,
                            FileNavigation::Origin origin = FileNavigation::Origin::User);
    bool canNavigateFiles() const;
    int navigationIndex() const;
    void markFolderInfoDirty();
    void refreshThumbnailListing();
    bool checkThumbnailListing(const QSet<QString> &paths = { });
    void setThumbnailListingWatched(bool watched) { thumbnailListingWatched = watched; }
    void recheckUnwatchedListing();
    bool openThumbnail(int index, const QString &path, quint64 listVersion,
                       const QByteArray &fileVersion,
                       QVImageLoader::VersionReader readVersion = QVImageLoader::fileVersion);
    void cancelThumbnailValidation();
    quint64 thumbnailListVersion() const { return folderScanGeneration; }
    bool thumbnailListingReady() const { return !folderInfoDirty && pendingFolderPath.isEmpty(); }
    bool thumbnailNavigationBusy() const { return loadInProgress || openDirectoryAfterScan; }

    Qv::SortMode getSortMode() const { return fileEnumerator.getSortMode(); }
    void setSortMode(const Qv::SortMode mode) { fileEnumerator.setSortMode(mode); }
    bool getSortDescending() const { return fileEnumerator.getSortDescending(); }
    void setSortDescending(const bool descending) { fileEnumerator.setSortDescending(descending); }

    void applySettings(const ImageCoreSettings &settings);

    void shutdownAsyncWork();

    void jumpToNextFrame();
    void jumpToPreviousFrame();
    void seekFrame(int index);
    void setPaused(bool desiredState);
    void setSpeed(int desiredSpeed);

    QPixmap scaleExpensively(const QSizeF desiredSize);
    QImage clipboardImage() const;
    Histogram::Key histogramKey() const;
    Histogram::Source histogramSource() const;
    const std::shared_ptr<void> &getSourceLifetime() const { return loadedSourceLifetime; }

    const QPixmap &getLoadedPixmap() const;
    const ThumbnailSource &getThumbnailSource() const { return loadedThumbnailSource; }
    const Qv::VectorImageData &getLoadedVectorImage() const { return loadedVectorImage; }
    const QvImage::SDRImagePtr &getLoadedSDRImage() const { return loadedSDRImage; }
    const QvImage::HDRImagePtr &getLoadedHDRImage() const { return loadedHDRImage; }
    const QVMovie &getLoadedMovie() const { return loadedMovie; }
    const FileDetails &getCurrentFileDetails() const { return currentFileDetails; }
    bool hasFileOrPendingLoad() const { return fileOrLoadPending; }
    bool hasPreviousFile();
    bool hasNextFile();

signals:
    void histogramChanged();
    void animatedFrameChanged(QRect rect);
    void viewportMoving();

    void fileChanging();

    void fileChanged();

    void sortParametersChanged();
    void folderInfoChanged();
    void thumbnailListingChanged();
    void imageRequestStarted();
    void fileNavigationStateChanged();
    void thumbnailOpenRejected(bool unavailable);
    void thumbnailOpenVerified();

protected:
    void loadPixmap(const ReadData &readData, bool comparisonImage = false);
    void loadEmptyPixmap();
    void updateFolderInfo(QString dirPath = QString());
    QList<QVImageLoader::DesiredImage> getDesiredImages(bool includePreloads = true) const;
    void refreshDesiredImages(bool includePreloads = true);
    QColorSpace getTargetColorSpace() const;
    static void handleColorSpaceConversion(QImage &image, const QColorSpace &targetColorSpace);

private:
    void beginImageLoad(const QString &path, bool forceReload, bool debouncePreloading,
                        int navigationDirection = 0);
    void cancelFileResolution();
    void resetImageWork();
    void requestPage(int index);
    void stepPage(int direction);

    QvAsync::Ticket fileResolutionTicket;
    std::shared_ptr<void> loadedSourceLifetime;
    std::shared_ptr<void> pendingSourceLifetime;
    QvImage::ResourceReservation displayedResources;
    QVFileEnumerator fileEnumerator;
    QVImageLoader imageLoader{ this };
    QTimer preloadDebounceTimer{ this };

    quint64 histogramView = 0, histogramRevision = 0;
    bool committing = false;
    QImage histogramPixels;
    mutable QPixmap loadedPixmap;
    mutable QImage pendingMovieProxy;
    ThumbnailSource loadedThumbnailSource;
    Qv::VectorImageData loadedVectorImage;
    QvImage::SDRImagePtr loadedSDRImage;
    QvImage::HDRImagePtr loadedHDRImage;
    QVMovie loadedMovie;

    FileDetails currentFileDetails;

    DisplayColorSpace displayColorSpace;
    Qv::ColorSpaceConversion colorSpaceConversion{ Qv::ColorSpaceConversion::AutoDetect };

    int largestDimension{ 1920 };

    quint64 pendingLoadRequestId = 0;
    int pendingNavigationIndex = -1;
    int browsingDirection = 0;
    int pendingNavigationDirection = 0;
    int consecutiveNavigationSteps = 0;
    int pendingPage = -1;
    bool loadInProgress{ false };
    bool pendingLoadDebouncesPreloading{ false };
    bool fileOrLoadPending{ false };
    bool thumbnailValidating = false;
    bool thumbnailListingWatched = false;
    bool folderInfoDirty{ false };
    bool comparisonPreloadsSuspended{ false };
    quint64 folderScanGeneration = 0;
    QvAsync::Ticket folderScanTicket;
    QvAsync::Ticket thumbnailScanTicket;
    QString pendingFolderPath;
    bool openDirectoryAfterScan = false;
    bool asyncWorkShutDown{ false };
};

#endif // QVIMAGECORE_H
