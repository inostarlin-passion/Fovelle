#include "qvimagecore.h"
#include "filenavigation.h"
#include "cocoaimagedecoder.h"
#include <algorithm>
#include <cstring>
#include <QDir>
#include <QUrl>
#include <QCollator>
#include <QIcon>
#include <QGuiApplication>
#include <QScreen>
#include <QElapsedTimer>
#include <QSignalBlocker>
#include <QSvgRenderer>
#include <QPainter>

namespace {
constexpr int rasterPreloadDelayMs = 80;
constexpr int jumpPreloadDelayMs = 100;
constexpr int motionQuietMs = 500;
}

QVImageCore::QVImageCore(QObject *parent)
    : QVImageCore(ImageCoreSettings::forInstalledDecoders(), parent)
{
}

QVImageCore::QVImageCore(const ImageCoreSettings &settings, QObject *parent,
                         DisplayColorSpace readDisplayColorSpace)
    : QObject(parent),
      fileEnumerator(settings, this),
      displayColorSpace(std::move(readDisplayColorSpace)),
      colorSpaceConversion(settings.colorSpaceConversion)
{
    static std::atomic<quint64> nextView{ 0 };
    histogramView = ++nextView;
    connect(this, &QVImageCore::fileChanging, this, [this] {
        committing = true;
        emit histogramChanged();
    });
    connect(this, &QVImageCore::fileChanged, this, [this] {
        committing = false;
        ++histogramRevision;
        emit histogramChanged();
    });
    connect(this, &QVImageCore::imageRequestStarted, this, &QVImageCore::histogramChanged);
    connect(this, &QVImageCore::fileNavigationStateChanged, this, &QVImageCore::histogramChanged);
    connect(&loadedMovie, &QVMovie::stateChanged, this, &QVImageCore::histogramChanged);
    QImageReader::setAllocationLimit(8192); // 8 GiB

    connect(&loadedMovie, &QVMovie::updated, this, [this](QRect rect) {
        QImage movieImage = loadedMovie.currentImage();
        const auto surface = loadedMovie.currentNativeFrame();
        if (surface) {
            // Retain the shared SDR endpoint until Qt actually needs to paint.
            pendingMovieProxy = std::move(movieImage);
            loadedPixmap = { };
            currentFileDetails.actualColorSpace = currentFileDetails.targetColorSpace.isValid()
                    ? currentFileDetails.targetColorSpace
                    : pendingMovieProxy.colorSpace();
            loadedHDRImage = surface;
            currentFileDetails.hdrMetadata = surface->metadata();
            currentFileDetails.isNativeHDRLoaded = surface->metadata().decodedToHDR;
            currentFileDetails.isNativeSDRLoaded = !currentFileDetails.isNativeHDRLoaded;
            currentFileDetails.baseImageSize = surface->metadata().pixelSize;
            currentFileDetails.loadedPixmapSize = currentFileDetails.baseImageSize;
            currentFileDetails.sourceColor.properties.depth = surface->metadata().bitsPerComponent;
            currentFileDetails.sourceColor.decoderSpace = surface->metadata().colorSpaceName;
            currentFileDetails.sourceColor.transfer = surface->metadata().transferFunction;
        } else {
            pendingMovieProxy = { };
            handleColorSpaceConversion(movieImage, currentFileDetails.targetColorSpace);
            currentFileDetails.actualColorSpace = movieImage.colorSpace();
            loadedPixmap = QPixmap::fromImage(std::move(movieImage));
        }
        ++histogramRevision;
        emit histogramChanged();
        emit animatedFrameChanged(rect);
    });
    connect(&loadedMovie, &QVMovie::error, this, [this](QImageReader::ImageReaderError) {
        if (loadedMovie.hasNativeFrames()) {
            currentFileDetails.hdrMetadata.sequencePreview = true;
            ++histogramRevision;
            emit histogramChanged();
        }
    });

    connect(&imageLoader, &QVImageLoader::versionedImageVerified, this, [this](quint64 requestId) {
        if (requestId == pendingLoadRequestId) {
            thumbnailValidating = false;
            emit thumbnailOpenVerified();
        }
    });

    connect(&imageLoader, &QVImageLoader::imageReady, this,
            [this](const quint64 requestId, const ReadData &readData) {
                if (requestId != pendingLoadRequestId)
                    return;

                const bool debouncePreloading = pendingLoadDebouncesPreloading;
                pendingLoadRequestId = 0;
                pendingNavigationIndex = -1;
                const int navigationDirection = readData.errorData || readData.versionMismatch
                        ? 0
                        : pendingNavigationDirection;
                if (pendingPage < 0) {
                    if (navigationDirection == 0) {
                        consecutiveNavigationSteps = 0;
                    } else {
                        consecutiveNavigationSteps = navigationDirection == browsingDirection
                                ? qMin(consecutiveNavigationSteps + 1, 2)
                                : 1;
                    }
                    browsingDirection = navigationDirection;
                }
                pendingNavigationDirection = 0;
                pendingPage = -1;
                thumbnailValidating = false;
                loadInProgress = false;
                pendingLoadDebouncesPreloading = false;
                pendingSourceLifetime.reset();
                if (readData.versionMismatch) {
                    emit thumbnailOpenRejected(readData.versionUnavailable);
                    refreshDesiredImages();
                    emit fileNavigationStateChanged();
                    return;
                }
                loadPixmap(readData);

                // A fileChanged handler may have synchronously requested another image.
                if (loadInProgress
                    || currentFileDetails.fileInfo.absoluteFilePath()
                            != readData.absoluteFilePath) {
                    return;
                }

                // Let the first raster frame reach the compositor. Motion
                // extends this short grace period. Movies and vectors still
                // have substantial startup work after their first frame.
                const auto size = currentFileDetails.baseImageSize;
                const bool oversizedNative = (currentFileDetails.isNativeSDRLoaded
                                              || currentFileDetails.isNativeHDRLoaded)
                        && qMax(size.width(), size.height()) > largestDimension;
                const bool slowStartup =
                        currentFileDetails.isMovieLoaded || currentFileDetails.isVectorLoaded;
                if (debouncePreloading)
                    preloadDebounceTimer.start(jumpPreloadDelayMs);
                else if (!navigationDirection && (oversizedNative || slowStartup))
                    preloadDebounceTimer.start(slowStartup ? 1000 : rasterPreloadDelayMs);
                refreshDesiredImages(!preloadDebounceTimer.isActive());
            });

    preloadDebounceTimer.setSingleShot(true);
    connect(&preloadDebounceTimer, &QTimer::timeout, this, [this]() { refreshDesiredImages(); });

    connect(&fileEnumerator, &QVFileEnumerator::sortParametersChanged, this, [this]() {
        updateFolderInfo();
        refreshDesiredImages();
        emit sortParametersChanged();
    });

    for (auto const &screen : QGuiApplication::screens()) {
        const QSize adjustedSize = screen->size() * screen->devicePixelRatio();
        const int largerDimension = qMax(adjustedSize.width(), adjustedSize.height());
        if (largerDimension > largestDimension)
            largestDimension = largerDimension;
    }
    imageLoader.setLargestDimension(largestDimension);
}

QVImageCore::~QVImageCore()
{
    shutdownAsyncWork();
}

void QVImageCore::loadFile(const QString &fileName, const bool isReloading, const QString &baseDir,
                           const bool debouncePreloading, std::shared_ptr<void> sourceLifetime)
{
    if (asyncWorkShutDown)
        return;

    cancelFileResolution();
    imageLoader.cancelPendingRequest();
    thumbnailValidating = false;
    pendingLoadRequestId = 0;
    pendingNavigationIndex = -1;
    pendingPage = -1;
    openDirectoryAfterScan = false;
    preloadDebounceTimer.stop();
    loadInProgress = true;
    fileOrLoadPending = true;

    const QUrl fileUrl(fileName);
    const QFileInfo fileInfo(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileName);
    const QString path = fileInfo.absoluteFilePath();
    if (path != currentFileDetails.fileInfo.absoluteFilePath())
        imageLoader.discardPreloadsExcept(path);
    if (!sourceLifetime && path == currentFileDetails.fileInfo.absoluteFilePath())
        sourceLifetime = loadedSourceLifetime;
    pendingSourceLifetime = std::move(sourceLifetime);

    fileResolutionTicket = QvAsync::run(
            *this,
            [fileInfo, sourceLifetime = pendingSourceLifetime] {
                Q_UNUSED(sourceLifetime);
                return fileInfo.isDir();
            },
            [this, path, baseDir, isReloading, debouncePreloading](bool isDirectory) {
                fileResolutionTicket.reset();
                if (isDirectory) {
                    setPaused(true);
                    imageLoader.clear();
                    loadInProgress = false;
                    openDirectoryAfterScan = true;
                    updateFolderInfo(path);
                    return;
                }

                const QString directory =
                        baseDir.isEmpty() ? QFileInfo(path).absolutePath() : baseDir;
                const auto &listing = currentFileDetails.folderFileInfoList;
                const bool inCurrentListing = listing.getBaseDir() == directory
                        || listing.indexOfPath(QFileInfo(path)) >= 0;
                // Preserve the base directory of a recursive listing.
                if (!baseDir.isEmpty() || (!inCurrentListing && listing.getBaseDir() != directory))
                    updateFolderInfo(directory);
                else
                    refreshThumbnailListing();

                beginImageLoad(path, isReloading, debouncePreloading);
            },
            0, QvAsync::Lane::Foreground);
    emit imageRequestStarted();
}

void QVImageCore::loadClipboardImage(const QImage &image)
{
    if (asyncWorkShutDown || image.isNull())
        return;

    resetImageWork();
    folderInfoDirty = false;
    currentFileDetails.folderFileInfoList = { };
    currentFileDetails.loadedIndexInFolder = -1;
    ReadData data;
    data.image = image;
    data.resources = QvImage::reserveResources(quint64(image.sizeInBytes()) * 2, true);
    data.image.setDevicePixelRatio(1.0);
    data.dimensions.source = image.size();
    data.dimensions.oriented = image.size();
    fileOrLoadPending = true;
    loadPixmap(data);
}

void QVImageCore::beginImageLoad(const QString &path, bool forceReload, bool debouncePreloading,
                                 int navigationDirection)
{
    setPaused(true);
    fileOrLoadPending = true;
    preloadDebounceTimer.stop();
    loadInProgress = true;
    pendingLoadDebouncesPreloading = debouncePreloading;
    pendingNavigationDirection = navigationDirection;
    pendingLoadRequestId = imageLoader.requestImage(path, forceReload, pendingSourceLifetime);
}

void QVImageCore::cancelFileResolution()
{
    QvAsync::cancel(fileResolutionTicket);
    fileResolutionTicket.reset();
}

void QVImageCore::markFolderInfoDirty()
{
    if (folderInfoDirty || asyncWorkShutDown)
        return;

    folderInfoDirty = true;
    ++folderScanGeneration;
    QvAsync::cancel(thumbnailScanTicket);
    thumbnailScanTicket.reset();
    QvAsync::cancel(folderScanTicket);
    const QString interruptedDirectory = pendingFolderPath;
    pendingFolderPath.clear();
    emit thumbnailListingChanged();
    if (!interruptedDirectory.isEmpty())
        updateFolderInfo(interruptedDirectory);
}

void QVImageCore::refreshThumbnailListing()
{
    if (folderInfoDirty)
        updateFolderInfo();
}

void QVImageCore::recheckUnwatchedListing()
{
    if (!thumbnailListingWatched)
        markFolderInfoDirty();
}

bool QVImageCore::checkThumbnailListing(const QSet<QString> &paths)
{
    if (asyncWorkShutDown)
        return true;
    if (!pendingFolderPath.isEmpty() || thumbnailScanTicket)
        return false;
    const auto root = currentFileDetails.folderFileInfoList.getBaseDir();
    if (root.isEmpty())
        return true;
    if (folderInfoDirty) {
        updateFolderInfo(root);
        return true;
    }
    const auto generation = folderScanGeneration;
    thumbnailScanTicket = QvAsync::run(
            *this,
            [root, options = fileEnumerator.scanOptions(), paths,
             current = currentFileDetails.folderFileInfoList]()
                    -> std::optional<QVFileEnumerator::CompatibleFileList> {
                if (!paths.isEmpty())
                    return QVFileEnumerator::scanChanges(current, options, paths);
                auto files = QVFileEnumerator::scan(root, options);
                if (current.getIsRecursive() == files.getIsRecursive()
                    && current.getPhysicalBaseDir() == files.getPhysicalBaseDir()
                    && std::equal(current.cbegin(), current.cend(), files.cbegin(), files.cend(),
                                  [](const auto &a, const auto &b) {
                                      return a.absoluteFilePath == b.absoluteFilePath;
                                  }))
                    return std::nullopt;
                return files;
            },
            [this, generation](std::optional<QVFileEnumerator::CompatibleFileList> files) {
                thumbnailScanTicket.reset();
                if (!files || folderScanGeneration != generation || !thumbnailListingReady())
                    return;
                ++folderScanGeneration;
                currentFileDetails.folderFileInfoList = std::move(*files);
                currentFileDetails.updateLoadedIndexInFolder();
                refreshDesiredImages(!preloadDebounceTimer.isActive());
                emit folderInfoChanged();
            });
    return true;
}

bool QVImageCore::openThumbnail(const int index, const QString &path, const quint64 listVersion,
                                const QByteArray &fileVersion,
                                QVImageLoader::VersionReader readVersion)
{
    const auto &listing = currentFileDetails.folderFileInfoList;
    if (asyncWorkShutDown || thumbnailNavigationBusy() || !thumbnailListingReady()
        || listVersion != folderScanGeneration || !currentFileDetails.isPixmapLoaded || index < 0
        || index >= listing.size() || index == currentFileDetails.loadedIndexInFolder
        || listing.at(index).absoluteFilePath != path) {
        return false;
    }

    const int current = currentFileDetails.loadedIndexInFolder;
    int step = index - current;
    if (current >= 0 && listing.size() > 2 && qAbs(step) == listing.size() - 1)
        step = step < 0 ? 1 : -1;
    const bool jump = qAbs(step) > 1;
    preloadDebounceTimer.stop();
    pendingLoadDebouncesPreloading = jump;
    // Commit the direction only after version validation and successful delivery,
    // just as for keyboard navigation. A distant click still resets prediction.
    pendingNavigationDirection = jump ? 0 : step;
    if (jump)
        imageLoader.discardPreloadsExcept(path);
    loadInProgress = true;
    pendingLoadRequestId =
            imageLoader.requestVersionedImage(path, fileVersion, std::move(readVersion));
    thumbnailValidating = loadInProgress = pendingLoadRequestId != 0;
    if (thumbnailValidating)
        emit fileNavigationStateChanged();
    return thumbnailValidating;
}

void QVImageCore::cancelThumbnailValidation()
{
    if (!thumbnailValidating)
        return;
    thumbnailValidating = false;
    loadInProgress = false;
    pendingLoadRequestId = 0;
    imageLoader.cancelPendingRequest();
    refreshDesiredImages();
    emit fileNavigationStateChanged();
}

void QVImageCore::shutdownAsyncWork()
{
    if (asyncWorkShutDown)
        return;

    asyncWorkShutDown = true;
    thumbnailValidating = false;
    cancelFileResolution();
    QvAsync::cancel(thumbnailScanTicket);
    thumbnailScanTicket.reset();
    pendingLoadDebouncesPreloading = false;
    preloadDebounceTimer.stop();
    ++folderScanGeneration;
    QvAsync::cancel(folderScanTicket);
    loadedMovie.stop();
    imageLoader.shutdownAsyncWork();
    pendingSourceLifetime.reset();
}

void QVImageCore::noteViewportMotion()
{
    emit viewportMoving();
    // Never evict a ready neighbor or interrupt an in-flight foreground load.
    if (preloadDebounceTimer.isActive() && preloadDebounceTimer.remainingTime() < motionQuietMs)
        preloadDebounceTimer.start(motionQuietMs);
}

void QVImageCore::commitComparisonImage(const ReadData &data)
{
    loadPixmap(data, true);
    fileOrLoadPending = currentFileDetails.isPixmapLoaded;
}

void QVImageCore::setComparisonPreloadsSuspended(bool suspended)
{
    comparisonPreloadsSuspended = suspended;
    if (suspended)
        preloadDebounceTimer.stop();
    refreshDesiredImages();
}

void QVImageCore::loadPixmap(const ReadData &readData, bool comparisonImage)
{
    emit fileChanging();
    displayedResources = readData.resources;

    if (readData.errorData.has_value()) {
        FileDetails emptyDetails;
        emptyDetails.folderFileInfoList = currentFileDetails.folderFileInfoList;
        emptyDetails.loadedIndexInFolder = currentFileDetails.loadedIndexInFolder;
        emptyDetails.errorData = readData.errorData;
        currentFileDetails = emptyDetails;
    } else {
        currentFileDetails.errorData = { };
    }

    // Do this first so we can keep folder info even when loading errored files
    currentFileDetails.fileInfo = QFileInfo(readData.absoluteFilePath);
    currentFileDetails.sourceFileSize = readData.fileSize;
    currentFileDetails.sourceIsFile = readData.sourceIsFile;
    currentFileDetails.updateLoadedIndexInFolder();
    if (!comparisonImage && !readData.absoluteFilePath.isEmpty()
        && currentFileDetails.loadedIndexInFolder == -1) {
        // If the current list of files doesn't contain this one, assume we're switching folders now
        if (pendingFolderPath != currentFileDetails.fileInfo.path())
            updateFolderInfo(currentFileDetails.fileInfo.path());
    }

    if (currentFileDetails.errorData.has_value()) {
        loadEmptyPixmap();
        return;
    }

    pendingMovieProxy = { };
    // The loader lease covers the decoded raster and the display derivatives.
    // A native SDR graph already owns its pixels. Movies own their current frame.
    histogramPixels = readData.sdrImage || (!comparisonImage && readData.playback.animated)
                    || readData.vectorImage.isValid()
            ? QImage()
            : readData.image;
    QImage readImage = readData.image;
    loadedThumbnailSource = !readData.fileVersionStamp.isEmpty() && !readData.sourceLifetime
                    && readData.imageIndex == 0 && !readData.playback.animated
                    && !readImage.isNull() && qMax(readImage.width(), readImage.height()) <= 2048
            ? ThumbnailSource{ displayedResources, readImage }
            : ThumbnailSource{ };
    const QColorSpace targetColorSpace = getTargetColorSpace();
    if (!readImage.isNull()) {
        handleColorSpaceConversion(readImage, targetColorSpace);
        currentFileDetails.actualColorSpace = readImage.colorSpace();
        loadedPixmap = QPixmap::fromImage(std::move(readImage));
    } else {
        loadedPixmap = QPixmap();
    }
    loadedVectorImage = readData.vectorImage;
    loadedSDRImage = readData.sdrImage;
    loadedHDRImage = readData.hdrImage;

    // Set file details
    currentFileDetails.isPixmapLoaded = !loadedPixmap.isNull() || loadedVectorImage.isValid()
            || loadedSDRImage != nullptr || loadedHDRImage != nullptr;
    currentFileDetails.isNativeHDRLoaded = loadedHDRImage != nullptr;
    currentFileDetails.isNativeSDRLoaded = loadedSDRImage != nullptr;
    currentFileDetails.isVectorLoaded = loadedVectorImage.isValid();
    currentFileDetails.dimensions = readData.dimensions;
    currentFileDetails.fileVersion = readData.fileVersionStamp;
    currentFileDetails.imageIndex = readData.imageIndex;
    currentFileDetails.imageCount = readData.imageCount;
    if (loadedVectorImage.isValid())
        currentFileDetails.baseImageSize = loadedVectorImage.logicalSize.toSize();
    else if (!readData.dimensions.oriented.isEmpty())
        currentFileDetails.baseImageSize = readData.dimensions.oriented;
    else if (!readData.intrinsicSize.isEmpty())
        currentFileDetails.baseImageSize = readData.intrinsicSize;
    else if (!readData.hdrMetadata.pixelSize.isEmpty())
        currentFileDetails.baseImageSize = readData.hdrMetadata.pixelSize;
    else
        currentFileDetails.baseImageSize = loadedPixmap.size();
    currentFileDetails.loadedPixmapSize = currentFileDetails.isNativeHDRLoaded
                    || currentFileDetails.isNativeSDRLoaded || currentFileDetails.isVectorLoaded
            ? currentFileDetails.baseImageSize
            : loadedPixmap.size();
    currentFileDetails.targetColorSpace = targetColorSpace;
    currentFileDetails.hdrMetadata = readData.hdrMetadata;
    currentFileDetails.sourceColor = readData.sourceColor;
    currentFileDetails.cameraModel = readData.cameraModel;
    currentFileDetails.decodeMilliseconds = readData.decodeMilliseconds;

    // Animation detection
    loadedMovie.stop();
    loadedMovie.setFormat("");
    loadedMovie.setCacheMode(QVMovie::CacheAll);
    // Let a 4K native frame fit when the global speculative budget allows.
    const bool largeSequence = readData.playback.native
            && readData.playback.native->hasNativeFrames()
            && qint64(readData.image.width()) * readData.image.height() * 12 > 64LL * 1024 * 1024
            && QvImage::speculativeHeadroom() >= 256ULL * 1024 * 1024;
    loadedMovie.setCacheByteLimit((largeSequence ? 128ULL : 64ULL) * 1024 * 1024);
    loadedMovie.setAsyncPlayback(true);
    // Vector documents own their repaint lifecycle. In particular, do not
    // probe a DOS EPS through QImageReader after the native loader has already
    // supplied the authoritative PDF result.
    loadedSourceLifetime = readData.sourceLifetime;
    if (!comparisonImage && readData.playback.animated) {
        loadedMovie.setPreparedFileName(readData.absoluteFilePath, readData.playback,
                                        readData.sourceLifetime);
        // The loader already delivered frame zero. Start the timeline
        // without repainting it over the previous file's layout.
        const QSignalBlocker blocker(&loadedMovie);
        loadedMovie.start();
    } else {
        loadedMovie.setFileName(QString());
    }

    currentFileDetails.isMovieLoaded = loadedMovie.state() != QVMovie::NotRunning;
    const bool nativeFrames =
            readData.playback.native && readData.playback.native->hasNativeFrames();
    if (nativeFrames && loadedHDRImage) {
        currentFileDetails.isNativeHDRLoaded = readData.hdrMetadata.decodedToHDR;
        currentFileDetails.isNativeSDRLoaded = !currentFileDetails.isNativeHDRLoaded;
    }

    // A static native SDR graph cannot follow an animated source's frame
    // lifecycle. Keep those formats on QMovie/QGraphicsView.
    if (currentFileDetails.isMovieLoaded && !nativeFrames) {
        loadedSDRImage.reset();
        loadedHDRImage.reset();
        currentFileDetails.isNativeSDRLoaded = false;
        currentFileDetails.isNativeHDRLoaded = false;
        currentFileDetails.hdrMetadata = { };
    }

    emit fileChanged();
}

void QVImageCore::resetImageWork()
{
    cancelFileResolution();
    ++folderScanGeneration;
    QvAsync::cancel(thumbnailScanTicket);
    thumbnailScanTicket.reset();
    QvAsync::cancel(folderScanTicket);
    pendingFolderPath.clear();
    openDirectoryAfterScan = false;
    preloadDebounceTimer.stop();
    imageLoader.clear();
    pendingSourceLifetime.reset();
    pendingLoadRequestId = 0;
    thumbnailValidating = false;
    loadInProgress = false;
    pendingLoadDebouncesPreloading = false;
    fileOrLoadPending = false;
    pendingNavigationIndex = -1;
    pendingPage = -1;
}

void QVImageCore::closeImage(const bool stayInDir)
{
    resetImageWork();
    emit fileChanging();
    FileDetails emptyDetails;
    if (stayInDir) {
        emptyDetails.folderFileInfoList = currentFileDetails.folderFileInfoList;
        emptyDetails.loadedIndexInFolder = currentFileDetails.loadedIndexInFolder;
    }
    currentFileDetails = emptyDetails;
    loadEmptyPixmap();
}

void QVImageCore::loadEmptyPixmap()
{
    pendingMovieProxy = { };
    loadedPixmap = QPixmap();
    histogramPixels = {};
    loadedThumbnailSource = { };
    loadedVectorImage = { };
    loadedSDRImage.reset();
    loadedHDRImage.reset();
    loadedMovie.stop();
    loadedMovie.setFileName("");
    loadedSourceLifetime.reset();
    displayedResources.reset();
    loadedPixmap = { };

    emit fileChanged();
}

bool QVImageCore::canNavigateFiles() const
{
    return !asyncWorkShutDown && !thumbnailValidating && !openDirectoryAfterScan
            && !loadedSourceLifetime && (!loadInProgress || pendingNavigationIndex >= 0)
            && !currentFileDetails.folderFileInfoList.isEmpty();
}

int QVImageCore::navigationIndex() const
{
    return pendingNavigationIndex >= 0 ? pendingNavigationIndex
                                       : currentFileDetails.loadedIndexInFolder;
}

QVImageCore::GoToFileResult QVImageCore::goToFile(Qv::GoToFileMode mode, int index,
                                                  FileNavigation::Origin origin)
{
    if (!canNavigateFiles())
        return GoToFileResult::Unavailable;

    const auto &fileList = currentFileDetails.folderFileInfoList;
    const bool sequential = mode == Qv::GoToFileMode::Next || mode == Qv::GoToFileMode::Previous;
    const bool wrap = sequential && origin != FileNavigation::Origin::AfterDelete;
    const auto destination =
            FileNavigation::destination(mode, navigationIndex(), index, fileList.size(), wrap);
    const int newIndex = destination.index;
    const int searchDirection = destination.direction;
    if (destination.reachedEnd || newIndex < 0 || newIndex >= fileList.size()) {
        refreshThumbnailListing();
        return GoToFileResult::Unavailable;
    }

    const int loadedIndex = currentFileDetails.loadedIndexInFolder;
    const bool hasCurrentPath = !currentFileDetails.fileInfo.filePath().isEmpty();
    if (hasCurrentPath && newIndex == loadedIndex) {
        if (pendingNavigationIndex >= 0) {
            cancelFileResolution();
            imageLoader.cancelPendingRequest();
            pendingNavigationIndex = -1;
            pendingLoadRequestId = 0;
            loadInProgress = false;
            refreshDesiredImages();
            emit fileNavigationStateChanged();
        } else if (sequential && origin == FileNavigation::Origin::User && fileList.size() == 1
                   && currentFileDetails.isPixmapLoaded) {
            refreshThumbnailListing();
        }
        return GoToFileResult::Unchanged;
    }

    cancelFileResolution();
    loadInProgress = true;
    pendingNavigationIndex = newIndex;
    const auto count = fileList.size();
    const auto adjacent = [loadedIndex, count](Qv::GoToFileMode direction) {
        return FileNavigation::destination(direction, loadedIndex, 0, count, true).index;
    };
    const bool isAdjacent = newIndex == adjacent(Qv::GoToFileMode::Next)
            || newIndex == adjacent(Qv::GoToFileMode::Previous);
    const QString intendedPath = fileList.at(newIndex).absoluteFilePath;
    pendingLoadRequestId = 0;
    fileResolutionTicket = QvAsync::run(
            *this,
            [fileList, newIndex, searchDirection, loadedIndex, hasCurrentPath, wrap,
             sourceLifetime = loadedSourceLifetime]() -> QString {
                Q_UNUSED(sourceLifetime);
                // A snapshot may contain missing files. Visit each at most
                // once, including when the current file is outside the list.
                qsizetype candidate = newIndex;
                for (qsizetype tried = 0; tried < fileList.size(); ++tried) {
                    if (QvAsync::isCanceled() || (hasCurrentPath && candidate == loadedIndex))
                        break;
                    const auto &path = fileList.at(candidate).absoluteFilePath;
                    if (QFileInfo(path).isFile())
                        return path;
                    if (searchDirection == 0)
                        break;
                    candidate += searchDirection;
                    if (candidate < 0 || candidate >= fileList.size()) {
                        if (!wrap)
                            break;
                        candidate = candidate < 0 ? fileList.size() - 1 : 0;
                    }
                }
                return { };
            },
            [this, mode, loadedIndex, isAdjacent, sequential, intendedPath,
             searchDirection](const QString &path) {
                fileResolutionTicket.reset();
                if (path.isEmpty()) {
                    imageLoader.cancelPendingRequest();
                    pendingNavigationIndex = -1;
                    loadInProgress = false;
                    if (folderInfoDirty)
                        updateFolderInfo();
                    else
                        refreshDesiredImages(!preloadDebounceTimer.isActive());
                    emit fileNavigationStateChanged();
                    return;
                }

                pendingSourceLifetime.reset();
                if (folderInfoDirty)
                    updateFolderInfo();
                const bool landedOnAdjacent = isAdjacent && path == intendedPath;
                const bool jump =
                        mode == Qv::GoToFileMode::Random || (loadedIndex >= 0 && !landedOnAdjacent);
                if (jump)
                    imageLoader.discardPreloadsExcept(path);
                beginImageLoad(path, false, jump,
                               sequential && landedOnAdjacent ? searchDirection : 0);
            },
            0, QvAsync::Lane::Foreground);
    emit imageRequestStarted();

    return GoToFileResult::LoadRequested;
}

bool QVImageCore::hasPreviousFile()
{
    refreshThumbnailListing();
    return !loadedSourceLifetime && currentFileDetails.folderFileInfoList.size() > 1
            && currentFileDetails.loadedIndexInFolder >= 0;
}

bool QVImageCore::hasNextFile()
{
    return hasPreviousFile();
}

void QVImageCore::updateFolderInfo(QString dirPath)
{
    if (dirPath.isEmpty()) {
        // No directory specified; we are refreshing the currently loaded directory
        dirPath = currentFileDetails.folderFileInfoList.getBaseDir();

        // Return early if there's nothing currently loaded
        if (dirPath.isEmpty())
            return;
    }

    if (asyncWorkShutDown)
        return;
    QvAsync::cancel(thumbnailScanTicket);
    thumbnailScanTicket.reset();
    QvAsync::cancel(folderScanTicket);
    const quint64 generation = ++folderScanGeneration;
    pendingFolderPath = dirPath;
    folderInfoDirty = false;
    if (currentFileDetails.folderFileInfoList.getBaseDir() != dirPath) {
        currentFileDetails.folderFileInfoList =
                QVFileEnumerator::CompatibleFileList(dirPath, false);
        currentFileDetails.loadedIndexInFolder = -1;
    }
    folderScanTicket = fileEnumerator.scanAsync(
            dirPath, this,
            [this, generation, dirPath](QVFileEnumerator::CompatibleFileList files) {
                if (asyncWorkShutDown || generation != folderScanGeneration
                    || pendingFolderPath != dirPath)
                    return;
                pendingFolderPath.clear();
                currentFileDetails.folderFileInfoList = std::move(files);
                currentFileDetails.updateLoadedIndexInFolder();
                if (openDirectoryAfterScan) {
                    openDirectoryAfterScan = false;
                    if (currentFileDetails.folderFileInfoList.isEmpty())
                        closeImage(true);
                    else
                        beginImageLoad(
                                currentFileDetails.folderFileInfoList.constFirst().absoluteFilePath,
                                false, false);
                } else {
                    refreshDesiredImages(!preloadDebounceTimer.isActive());
                }
                emit folderInfoChanged();
            },
            pendingSourceLifetime ? pendingSourceLifetime : loadedSourceLifetime);
    emit thumbnailListingChanged();
}

QList<QVImageLoader::DesiredImage> QVImageCore::getDesiredImages(const bool includePreloads) const
{
    const QString absoluteTargetPath = currentFileDetails.fileInfo.absoluteFilePath();
    QList<QVImageLoader::DesiredImage> desiredImages{ { absoluteTargetPath, 0 } };

    const auto &fileList = currentFileDetails.folderFileInfoList;
    static const bool preloadsDisabled =
            qEnvironmentVariableIsSet("FOVELLE_DISABLE_IMAGE_PRELOADS");
    if (!includePreloads || preloadsDisabled || loadedSourceLifetime || fileList.size() < 2)
        return desiredImages;

    const int loadedIndex = currentFileDetails.loadedIndexInFolder;
    if (loadedIndex == -1)
        return desiredImages;

    const int preloadDistance = Qv::AdjacentPreloadDistance;
    const bool canLookAhead = consecutiveNavigationSteps >= 2
            && QvImage::speculativeHeadroom() > 256ULL * 1024 * 1024;
    QSet<QString> seenPaths{ absoluteTargetPath };
    const int firstDirection = browsingDirection == 0 ? -1 : browsingDirection;
    for (int distance = 1; distance <= preloadDistance + int(canLookAhead); ++distance) {
        for (const int direction : { firstDirection, -firstDirection }) {
            if (distance > preloadDistance && direction != browsingDirection)
                continue;
            const auto index =
                    (loadedIndex + fileList.size() + distance * direction) % fileList.size();
            const auto &path = fileList.at(index).absoluteFilePath;
            if (seenPaths.contains(path))
                continue;
            seenPaths.insert(path);
            const int priority = distance > preloadDistance
                            || (browsingDirection != 0 && direction != browsingDirection)
                    ? 2
                    : 1;
            desiredImages.append({ path, priority, distance > preloadDistance });
        }
    }

    return desiredImages;
}

void QVImageCore::refreshDesiredImages(const bool includePreloads)
{
    if (asyncWorkShutDown)
        return;

    if (loadInProgress) {
        // Reconcile the fixed adjacent policy after the foreground load
        // finishes; do not disturb the in-flight foreground request.
        return;
    }

    const QString targetFilePath = currentFileDetails.fileInfo.absoluteFilePath();
    if (targetFilePath.isEmpty()) {
        imageLoader.setDesiredImages({ });
        return;
    }

    imageLoader.setDesiredImages(getDesiredImages(includePreloads && !comparisonPreloadsSuspended));
}

QColorSpace QVImageCore::getTargetColorSpace() const
{
    switch (colorSpaceConversion) {
    case Qv::ColorSpaceConversion::AutoDetect:
        return displayColorSpace ? displayColorSpace() : QColorSpace();
    case Qv::ColorSpaceConversion::SRgb:
        return QColorSpace::SRgb;
    case Qv::ColorSpaceConversion::DisplayP3:
        return QColorSpace::DisplayP3;
    case Qv::ColorSpaceConversion::Disabled:
        return { };
    }
    return { };
}

void QVImageCore::handleColorSpaceConversion(QImage &image, const QColorSpace &targetColorSpace)
{
    // Assume image is sRGB if it doesn't specify
    if (!image.colorSpace().isValid())
        image.setColorSpace(QColorSpace::SRgb);

    // Convert image color space if we have a target that's different
    if (targetColorSpace.isValid() && image.colorSpace() != targetColorSpace)
        image.convertToColorSpace(targetColorSpace);
}

void QVImageCore::seekFrame(int index)
{
    const int count = currentFileDetails.imageCount;
    if (count > 1) {
        if (index < 0 || index >= count || (loadInProgress && pendingPage < 0)
            || index == (pendingPage >= 0 ? pendingPage : currentFileDetails.imageIndex))
            return;
        requestPage(index);
    } else if (currentFileDetails.isMovieLoaded && !loadInProgress) {
        loadedMovie.jumpToFrame(index, true);
    }
}

void QVImageCore::requestPage(int index)
{
    pendingPage = index;
    loadInProgress = true;
    pendingLoadRequestId =
            imageLoader.requestImage(currentFileDetails.fileInfo.absoluteFilePath(), false,
                                     loadedSourceLifetime, pendingPage == 0 ? -1 : pendingPage);
    emit fileNavigationStateChanged();
}

void QVImageCore::stepPage(int direction)
{
    const int count = currentFileDetails.imageCount;
    const int from = pendingPage >= 0 ? pendingPage : currentFileDetails.imageIndex;
    seekFrame((from + direction + count) % count);
}

void QVImageCore::jumpToNextFrame()
{
    if (currentFileDetails.imageCount > 1) {
        stepPage(1);
        return;
    }
    if (!currentFileDetails.isMovieLoaded)
        return;

    loadedMovie.setPaused(true);
    loadedMovie.jumpToNextFrame();
}

void QVImageCore::jumpToPreviousFrame()
{
    if (currentFileDetails.imageCount > 1) {
        stepPage(-1);
        return;
    }
    if (!currentFileDetails.isMovieLoaded)
        return;

    loadedMovie.setPaused(true);
    loadedMovie.jumpToPreviousFrame();
}

void QVImageCore::setPaused(bool desiredState)
{
    if (currentFileDetails.isMovieLoaded)
        loadedMovie.setPaused(desiredState);
}

void QVImageCore::setSpeed(int desiredSpeed)
{
    if (currentFileDetails.isMovieLoaded)
        loadedMovie.setSpeed(
                std::clamp(desiredSpeed, Qv::MinimumAnimationSpeed, Qv::MaximumAnimationSpeed));
}

const QPixmap &QVImageCore::getLoadedPixmap() const
{
    if (!pendingMovieProxy.isNull()) {
        handleColorSpaceConversion(pendingMovieProxy, currentFileDetails.targetColorSpace);
        loadedPixmap = QPixmap::fromImage(std::move(pendingMovieProxy));
        pendingMovieProxy = { };
    }
    return loadedPixmap;
}

QImage QVImageCore::clipboardImage() const
{
    if (!currentFileDetails.isPixmapLoaded)
        return { };
    if (currentFileDetails.isMovieLoaded)
        return loadedMovie.currentImage();
    if (loadedSDRImage)
        return QVCocoaFunctions::copySDRImage(loadedSDRImage);
    if (loadedHDRImage)
        return QVCocoaFunctions::copyHDRImage(loadedHDRImage);
    if (loadedVectorImage.isValid()) {
        const QSize size = loadedVectorImage.logicalSize.toSize();
        if (loadedVectorImage.format == Qv::VectorImageFormat::Pdf)
            return QVCocoaFunctions::renderPDFVectorTile(
                    loadedVectorImage.encodedData, loadedVectorImage.logicalSize,
                    QRectF(QPointF(), loadedVectorImage.logicalSize), size);
        QSvgRenderer renderer(loadedVectorImage.encodedData);
        if (!renderer.isValid())
            return { };
        QImage image(size, QImage::Format_RGBA8888_Premultiplied);
        if (image.isNull())
            return { };
        image.setColorSpace(loadedVectorImage.colorSpace);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        renderer.render(&painter);
        return image;
    }
    return loadedPixmap.toImage();
}

QPixmap QVImageCore::scaleExpensively(const QSizeF desiredSize)
{
    getLoadedPixmap();
    if (!currentFileDetails.isPixmapLoaded)
        return QPixmap();

    static const bool logSDRPerformance = qEnvironmentVariableIsSet("FOVELLE_SDR_PERF_LOG");
    QElapsedTimer scaleTimer;
    if (logSDRPerformance)
        scaleTimer.start();

    // If we are really close to the original size, just return the original
    if (abs(desiredSize.width() - loadedPixmap.width()) < 1
        && abs(desiredSize.height() - loadedPixmap.height()) < 1) {
        return loadedPixmap;
    }

    QSize size = desiredSize.toSize();
    size.rwidth() = qMax(size.width(), 1);
    size.rheight() = qMax(size.height(), 1);

    QPixmap result = loadedPixmap.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (logSDRPerformance) {
        qInfo().noquote() << "FOVELLE_SDR_SCALE"
                          << "duration_ms=" << scaleTimer.nsecsElapsed() / 1000000.0
                          << "source_size=" << loadedPixmap.size() << "target_size=" << size
                          << "source_bytes="
                          << static_cast<qint64>(loadedPixmap.width()) * loadedPixmap.height()
                        * loadedPixmap.depth() / 8
                          << "target_bytes="
                          << static_cast<qint64>(result.width()) * result.height() * result.depth()
                        / 8;
    }
    return result;
}

void QVImageCore::applySettings(const ImageCoreSettings &settings)
{
    fileEnumerator.applySettings(settings);
    updateFolderInfo();

    const auto oldColorSpaceConversion = colorSpaceConversion;
    colorSpaceConversion = settings.colorSpaceConversion;

    if (colorSpaceConversion != oldColorSpaceConversion && currentFileDetails.isPixmapLoaded
        && !thumbnailNavigationBusy()) {
        if (currentFileDetails.fileInfo.filePath().isEmpty()) {
            // A clipboard document has no file to reload. Convert the original
            // pixels again, keeping their existing resource reservation.
            ReadData data;
            data.image = histogramPixels;
            data.resources = displayedResources;
            data.dimensions = currentFileDetails.dimensions;
            loadPixmap(data);
        } else if (currentFileDetails.imageCount > 1) {
            requestPage(currentFileDetails.imageIndex);
        } else {
            loadFile(currentFileDetails.fileInfo.absoluteFilePath());
        }
    } else {
        refreshDesiredImages(!preloadDebounceTimer.isActive());
    }
}

void QVImageCore::FileDetails::updateLoadedIndexInFolder()
{
    loadedIndexInFolder = folderFileInfoList.indexOfPath(fileInfo);
}

Histogram::Key QVImageCore::histogramKey() const
{
    using Histogram::Status;
    const auto &file = currentFileDetails;
    auto status = Status::Ready;
    if (committing || loadInProgress || openDirectoryAfterScan)
        status = Status::Loading;
    else if (file.errorData)
        status = Status::Unreadable;
    else if (!file.isPixmapLoaded)
        status = Status::Empty;
    else if (file.isVectorLoaded)
        status = Status::Vector;
    else if (file.isMovieLoaded && loadedMovie.isTimed() && loadedMovie.state() == QVMovie::Running)
        status = Status::Playing;
    return { histogramView, histogramRevision, file.fileVersion,
             file.isMovieLoaded ? qMax(0, loadedMovie.currentFrameNumber()) : file.imageIndex,
             status };
}

Histogram::Source QVImageCore::histogramSource() const
{
    Histogram::Source source;
    auto &info = source.description;
    const auto &file = currentFileDetails;
    info.key = histogramKey();
    info.name = file.fileInfo.fileName();
    info.movie = file.isMovieLoaded && info.key.status != Histogram::Status::Playing;
    info.pages = file.imageCount > 1;
    if (info.key.status != Histogram::Status::Ready)
        return source;
    source.lifetime = loadedSourceLifetime;
    source.resources = displayedResources;
    source.pixels = info.movie ? loadedMovie.currentImage() : histogramPixels;
    source.hdr = info.movie ? loadedMovie.currentNativeFrame() : loadedHDRImage;
    if (!info.movie && !source.hdr)
        source.sdr = loadedSDRImage;
    const auto &metadata = source.hdr ? source.hdr->metadata() : file.hdrMetadata;
    info.size = source.hdr ? metadata.pixelSize
            : source.sdr   ? source.sdr->pixelSize()
                           : source.pixels.size();
    info.raw = metadata.isRaw || file.sourceColor.isRaw;
    info.mapped = metadata.decodedToHDR;
    info.preview = file.hdrMetadata.sequencePreview || metadata.usedRawPreview
            || metadata.usedRawJpegPreview || metadata.usesProcessedRawPreview
            || metadata.sequencePreview
            || (!info.movie
                && (file.dimensions.oriented.isEmpty() || info.size != file.dimensions.oriented));
    const auto &color = file.sourceColor;
    if (!source.hdr && !source.sdr && !source.pixels.colorSpace().isValid()
        && (color.iccState == QvColor::ICCState::Invalid
            || color.iccState == QvColor::ICCState::Unsupported
            || color.properties.colorModel.compare("CMYK", Qt::CaseInsensitive) == 0))
        source.invalidColor = true;
    info.assumed = source.sdr && color.iccState == QvColor::ICCState::Absent
            && color.origin == QvColor::Origin::Unspecified && !info.raw
            && (color.decoderSpace.isEmpty() || color.decoderSpace == "sRGB");
    return source;
}
