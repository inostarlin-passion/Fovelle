#include "qvgraphicsimageitem.h"

#include "cocoaimagedecoder.h"
#include "cocoawindow.h"
#include <QCoreApplication>

#include <QColorSpace>
#include <QDebug>
#include <QFutureWatcher>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOptionGraphicsItem>
#include <QSvgRenderer>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <dispatch/dispatch.h>

namespace {
constexpr quint64 MaxVectorTilePixels = 64ULL * 1024ULL * 1024ULL;
constexpr int MaxVectorTileDimension = 16384;
constexpr int VectorTilePanOverscanPixels = 128;
// During an active pan, retain enough terminal-density content beyond the
// viewport that ordinary successive drag frames do not fall back to the
// low-resolution preview while an asynchronous tile is being rendered. This
// stays bounded in device pixels and uses the same budget as idle panning.
constexpr int VectorTileInteractionOverscanPixels = 384;
constexpr int VectorTilePrefetchMarginPixels = 96;
// One rasterization covers at least two more small zoom steps (1.03² < 1.08).
constexpr qreal VectorSmallZoomStep = 1.03;
constexpr qreal VectorZoomHeadroom = 1.08;
constexpr qreal VectorMaxReuseRatio = 1.125;
constexpr qreal VectorPrefetchRatio = 1.75;
// A vector tile must never be rendered below the density at which it is
// displayed. Downsampling during a gesture throws away vector detail, and no
// later filtering can reconstruct it when that tile is magnified again.
constexpr qsizetype MaxMultipleVectorTileBytes = 96LL * 1024LL * 1024LL;
constexpr int MaxRetainedVectorTiles = 2;
constexpr qreal DevicePixelAlignmentTolerance = 1e-4;

// Each painter owns disjoint output rows. Keep the original sampling
// transform (including subpixel translation) across stripe boundaries.
bool drawFilteredTile(QPainter &painter, const QRectF &dest, const QImage &image,
                      const QRectF &source, QImage &output, QvImage::ResourceReservation &resources)
{
    const QRect bounds = dest.toRect();
    const qint64 pixels = qint64(bounds.width()) * bounds.height();
    constexpr int maxPixels = 12 * 1024 * 1024;
    constexpr int stripes = 16;
    if (pixels < 1024 * 1024 || pixels > maxPixels || bounds.height() < stripes
        || QvImage::underMemoryPressure())
        return false;
    const auto format = image.format() == QImage::Format_RGB32
            ? QImage::Format_RGB32
            : QImage::Format_ARGB32_Premultiplied;
    if (output.width() < bounds.width() || output.height() < bounds.height()
        || output.format() != format) {
        // Grow only the axes that ran out of room. Reserve the full stride,
        // but write and composite just the active rows and columns.
        const auto grow = [](int current, int needed) {
            return current >= needed ? current : needed + VectorTileInteractionOverscanPixels;
        };
        const int width =
                std::min(grow(output.width(), bounds.width()), maxPixels / bounds.height());
        const int height = std::min(grow(output.height(), bounds.height()), maxPixels / width);
        auto lease = QvImage::reserveResources(4LL * width * height, false);
        if (!lease)
            return false;
        QImage larger(width, height, format);
        if (larger.isNull())
            return false;
        output = std::move(larger);
        resources = std::move(lease);
    }
    struct Job
    {
        uchar *data;
        qsizetype stride;
        QRect bounds;
        QRectF dest;
        const QImage &image;
        QRectF source;
    } job{ output.bits(), output.bytesPerLine(), bounds, dest, image, source };
    dispatch_apply_f(stripes, DISPATCH_APPLY_AUTO, &job, [](void *context, size_t i) {
        const auto &job = *static_cast<const Job *>(context);
        const int top = job.bounds.height() * int(i) / stripes;
        const int end = job.bounds.height() * int(i + 1) / stripes;
        QImage rows(job.data + top * job.stride, job.bounds.width(), end - top, job.stride,
                    job.image.format());
        rows.fill(Qt::transparent);
        QPainter p(&rows);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(job.dest.translated(-job.bounds.x(), -job.bounds.y() - top), job.image,
                    job.source);
    });
    painter.drawImage(bounds.topLeft(), output, QRect(QPoint(), bounds.size()));
    return true;
}

bool scaleEquivalent(const qreal lhs, const qreal rhs)
{
    return qAbs(lhs - rhs) <= qMax(1.0, qMax(qAbs(lhs), qAbs(rhs))) * 1e-9;
}

bool devicePixelAligned(const qreal value)
{
    return qAbs(value - std::round(value)) <= DevicePixelAlignmentTolerance;
}

QRectF alignedDeviceRect(const QRectF &rect)
{
    const auto floorEdge = [](qreal edge) {
        return devicePixelAligned(edge) ? std::round(edge) : std::floor(edge);
    };
    const auto ceilEdge = [](qreal edge) {
        return devicePixelAligned(edge) ? std::round(edge) : std::ceil(edge);
    };
    return QRectF(QPointF(floorEdge(rect.left()), floorEdge(rect.top())),
                  QPointF(ceilEdge(rect.right()), ceilEdge(rect.bottom())));
}

bool canUseNearestVectorTileSampling(const QTransform &deviceTransform,
                                     const QRectF &drawnSourceRect, const QRectF &tilePixelRect,
                                     const QSize &tileImageSize, const QRectF &tileSourceRect,
                                     const qreal tileDeviceScaleX, const qreal tileDeviceScaleY,
                                     const qreal deviceScaleX, const qreal deviceScaleY)
{
    // A nearest-neighbor copy is exact only for an axis-aligned, one-to-one
    // mapping.  The source tile has already been antialiased from vector
    // commands, so this skips only a second interpolation pass; it never
    // enables the undersampled interaction tile that caused blurry edges.
    if (!scaleEquivalent(tileDeviceScaleX, deviceScaleX)
        || !scaleEquivalent(tileDeviceScaleY, deviceScaleY)
        || !scaleEquivalent(tileImageSize.width() / tileSourceRect.width(), deviceScaleX)
        || !scaleEquivalent(tileImageSize.height() / tileSourceRect.height(), deviceScaleY)) {
        return false;
    }

    const qreal transformTolerance = DevicePixelAlignmentTolerance;
    if (qAbs(deviceTransform.m12()) > transformTolerance
        || qAbs(deviceTransform.m21()) > transformTolerance || deviceTransform.m11() <= 0.0
        || deviceTransform.m22() <= 0.0 || !scaleEquivalent(deviceTransform.m11(), deviceScaleX)
        || !scaleEquivalent(deviceTransform.m22(), deviceScaleY)) {
        return false;
    }

    const QPointF destinationTopLeft = deviceTransform.map(drawnSourceRect.topLeft());
    const QPointF destinationBottomRight = deviceTransform.map(drawnSourceRect.bottomRight());
    return devicePixelAligned(destinationTopLeft.x()) && devicePixelAligned(destinationTopLeft.y())
            && devicePixelAligned(destinationBottomRight.x())
            && devicePixelAligned(destinationBottomRight.y())
            && devicePixelAligned(tilePixelRect.left()) && devicePixelAligned(tilePixelRect.top())
            && devicePixelAligned(tilePixelRect.right())
            && devicePixelAligned(tilePixelRect.bottom());
}

QImage prepareVectorDisplay(const QImage &source, const QColorSpace &target, bool *onGuiThread)
{
    *onGuiThread = QThread::currentThread() == QCoreApplication::instance()->thread();
    if (source.isNull() || !target.isValid())
        return { };
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    return source.convertedToColorSpace(target, QImage::Format_ARGB32_Premultiplied);
#else
    return source.convertedToColorSpace(target).convertToFormat(
            QImage::Format_ARGB32_Premultiplied);
#endif
}

bool isOpaqueVectorTile(const QImage &image)
{
    if (image.format() != QImage::Format_ARGB32_Premultiplied)
        return false;

    for (int y = 0; y < image.height(); ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        if (!std::all_of(row, row + image.width(), [](QRgb pixel) { return qAlpha(pixel) == 255; }))
            return false;
    }
    return true;
}

struct SvgWorkerRenderCache
{
    QString sourcePath;
    QByteArray encodedData;
    QRectF originalViewBox;
    std::unique_ptr<QSvgRenderer> renderer;
};

SvgWorkerRenderCache &svgWorkerRenderCache()
{
    // QSvgRenderer is reentrant, but a QObject instance must not be moved
    // between the GUI and worker threads.  A QThreadPool thread-local cache
    // keeps one parsed renderer per worker thread and source instead.
    thread_local SvgWorkerRenderCache cache;
    return cache;
}

QSvgRenderer *cachedWorkerSvgRenderer(const Qv::VectorImageData &image)
{
    SvgWorkerRenderCache &cache = svgWorkerRenderCache();
    if (cache.renderer && cache.sourcePath == image.sourcePath
        && cache.encodedData == image.encodedData) {
        return cache.renderer.get();
    }

    cache.renderer.reset();
    cache.sourcePath = image.sourcePath;
    cache.encodedData = image.encodedData;
    cache.originalViewBox = { };
    auto renderer = std::make_unique<QSvgRenderer>();
    const bool loaded = !image.encodedData.isEmpty() ? renderer->load(image.encodedData)
                                                     : renderer->load(image.sourcePath);
    if (!loaded || !renderer->isValid())
        return nullptr;
    cache.originalViewBox = renderer->viewBoxF();
    cache.renderer = std::move(renderer);
    return cache.renderer.get();
}
} // namespace

QVGraphicsImageItem::QVGraphicsImageItem(QGraphicsItem *parent) : QGraphicsObject(parent)
{
    // Qt's built-in item caches rasterize the whole item.  NoCache plus the
    // extended option lets this item keep its own strictly bounded,
    // terminal-density tiles around the actual exposed region.
    setCacheMode(QGraphicsItem::NoCache);
    setFlag(QGraphicsItem::ItemUsesExtendedStyleOption, true);
    profileRefreshTimer.setInterval(500);
    connect(&profileRefreshTimer, &QTimer::timeout, this,
            &QVGraphicsImageItem::refreshDisplayColorSpace);
}

QVGraphicsImageItem::~QVGraphicsImageItem()
{
    shutdownAsyncWork();
}

void QVGraphicsImageItem::shutdownAsyncWork()
{
    if (asyncWorkShutDown)
        return;

    asyncWorkShutDown = true;
    profileRefreshTimer.stop();
    disconnect(displayScreenConnection);
    pendingAsyncRequest.reset();
    QvAsync::cancel(asyncTileTicket);
    asyncTileTicket.reset();
}

void QVGraphicsImageItem::setDisplayColorSpace(const QColorSpace &space)
{
    const QColorSpace target = space.isValid() ? space : QColorSpace(QColorSpace::SRgb);
    if (target == displayColorSpace)
        return;
    displayColorSpace = target;
    ++vectorSourceGeneration;
    pendingAsyncRequest.reset();
    clearVectorTiles();
    displayFormat = QImage::Format_Invalid;
    lastDisplaySpace = { };
    update();
}

void QVGraphicsImageItem::bindDisplayWidget(QWidget *widget)
{
    if (!widget || displayWidget.data() == widget || asyncWorkShutDown)
        return;
    displayWidget = widget;
    // Binding is cheap; system profile access runs after this paint returns.
    QTimer::singleShot(0, this, &QVGraphicsImageItem::refreshDisplayColorSpace);
    profileRefreshTimer.start();
}

void QVGraphicsImageItem::refreshDisplayColorSpace()
{
    if (asyncWorkShutDown || !vectorImage.isValid() || !displayWidget) {
        profileRefreshTimer.stop();
        return;
    }
    const bool pressured = QvImage::underMemoryPressure();
    if (pressured) {
        for (auto &tile : vectorTiles)
            tile.texture.reset();
        filteredTile = { };
        filterResources.reset();
    }
    if (pressured && vectorTiles.size() > 1) {
        const auto recent = std::max_element(
                vectorTiles.cbegin(), vectorTiles.cend(),
                [](const VectorTile &a, const VectorTile &b) { return a.lastUse < b.lastUse; });
        if (!recent->grid) {
            auto visibleTile = *recent;
            vectorTiles.clear();
            vectorTiles.append(std::move(visibleTile));
        }
    }
    QWindow *window = displayWidget->window()->windowHandle();
    if (!window)
        return;
    if (displayWindow != window) {
        disconnect(displayScreenConnection);
        displayWindow = window;
        displayProfileKnown = false;
        displayScreenConnection = connect(window, &QWindow::screenChanged, this,
                                          [this] { refreshDisplayColorSpace(); });
    }
    ++profileQueries;
    const QByteArray profile = QVCocoaFunctions::getIccProfileForWindow(window);
    if (displayProfileKnown && profile == displayProfileBytes)
        return;
    displayProfileBytes = profile;
    displayProfileKnown = true;
    setDisplayColorSpace(QColorSpace::fromIccProfile(profile));
}

void QVGraphicsImageItem::setPixmap(const QPixmap &pixmap)
{
    if (!vectorImage.isValid() && !pixmap.isNull() && pixmap.size() == rasterPixmap.size()
        && pixmap.devicePixelRatio() == rasterPixmap.devicePixelRatio()) {
        rasterPixmap = pixmap;
        update();
        return;
    }
    prepareGeometryChange();
    vectorImage = { };
    profileRefreshTimer.stop();
    disconnect(displayScreenConnection);
    displayWindow.clear();
    displayWidget.clear();
    svgRenderer.reset();
    pdfDocument.reset();
    rasterPixmap = pixmap;
    vectorInteractionActive = false;
    ++vectorSourceGeneration;
    pendingAsyncRequest.reset();
    clearVectorTiles();
    lastVectorTilePixelSize = { };
    lastVectorTileSourceRect = { };
    completedVectorRenderCount = 0;
    completedVectorTileGenerationCount = 0;
    update();
}

void QVGraphicsImageItem::setTransformationMode(const Qt::TransformationMode mode)
{
    if (rasterTransformationMode == mode)
        return;
    rasterTransformationMode = mode;
    update();
}

void QVGraphicsImageItem::setVectorBackgroundBrush(const QBrush &brush)
{
    if (vectorBackgroundBrush == brush)
        return;
    vectorBackgroundBrush = brush;
    if (vectorImage.isValid())
        update();
}

bool QVGraphicsImageItem::setVectorImage(const Qv::VectorImageData &image)
{
    if (!image.isValid())
        return false;

    std::unique_ptr<QSvgRenderer> candidateRenderer;
    QVCocoaFunctions::PDFVectorDocumentPtr candidatePdfDocument;
    if (image.format == Qv::VectorImageFormat::Svg) {
        candidateRenderer = std::make_unique<QSvgRenderer>();
        const bool loaded = !image.encodedData.isEmpty()
                ? candidateRenderer->load(image.encodedData)
                : candidateRenderer->load(image.sourcePath);
        if (!loaded || !candidateRenderer->isValid())
            return false;
    } else if (image.format == Qv::VectorImageFormat::Pdf) {
        candidatePdfDocument = QVCocoaFunctions::createPDFVectorDocument(image.encodedData);
        if (!candidatePdfDocument)
            return false;
    }

    prepareGeometryChange();
    vectorImage = image;
    svgRenderer = std::move(candidateRenderer);
    pdfDocument = std::move(candidatePdfDocument);
    vectorInteractionActive = false;
    ++vectorSourceGeneration;
    pendingAsyncRequest.reset();
    clearVectorTiles();
    lastVectorTilePixelSize = { };
    lastVectorTileSourceRect = { };
    completedVectorRenderCount = 0;
    completedVectorTileGenerationCount = 0;
    if (svgRenderer) {
        QObject::connect(svgRenderer.get(), &QSvgRenderer::repaintNeeded, svgRenderer.get(),
                         [this]() {
                             ++vectorSourceGeneration;
                             pendingAsyncRequest.reset();
                             clearVectorTiles();
                             update();
                         });
    }
    update();
    return true;
}

void QVGraphicsImageItem::setVectorInteractionActive(const bool active)
{
    // An initial fit or layout can finish with an exact tile already
    // published. Give that viewport the same idle prefetch opportunity.
    const bool settled =
            vectorInteractionActive && !active && displayWidget && !vectorTiles.isEmpty();
    vectorInteractionActive = active;
    if (!active
        && (QvImage::underMemoryPressure()
            || std::none_of(vectorTiles.cbegin(), vectorTiles.cend(),
                            [](const auto &tile) { return tile.speculative; }))) {
        filteredTile = { };
        filterResources.reset();
    }
    if (settled || (!active && deferredVectorRefinement)) {
        deferredVectorRefinement = false;
        update();
    }
}

bool QVGraphicsImageItem::hasPendingVectorRefinement() const
{
    return vectorInteractionActive || activeAsyncRequest.has_value()
            || pendingAsyncRequest.has_value();
}

QRectF QVGraphicsImageItem::boundingRect() const
{
    if (vectorImage.isValid())
        return QRectF(QPointF(), vectorImage.logicalSize);
    if (rasterPixmap.isNull())
        return { };
    return QRectF(QPointF(), QSizeF(rasterPixmap.size()) / rasterPixmap.devicePixelRatio());
}

void QVGraphicsImageItem::paintRasterFallback(QPainter *painter) const
{
    if (!painter || rasterPixmap.isNull())
        return;
    // The vector preview is only a temporary fallback while its terminal-
    // density tile is being prepared.  It still needs filtered sampling when
    // it is enlarged during a drag; the vector tile path below supplies the
    // missing detail as soon as the worker completes.
    painter->setRenderHint(QPainter::SmoothPixmapTransform,
                           vectorImage.isValid()
                                   || rasterTransformationMode == Qt::SmoothTransformation);
    if (vectorImage.isValid()) {
        painter->drawPixmap(boundingRect(), rasterPixmap,
                            QRectF(QPointF(), QSizeF(rasterPixmap.size())));
    } else {
        painter->drawPixmap(QPointF(), rasterPixmap);
    }
}

void QVGraphicsImageItem::clearVectorTiles()
{
    deferredVectorRefinement = false;
    reusedPdfPixels = false;
    filteredTile = { };
    filterResources.reset();
    vectorTiles.clear();
    vectorTileUseSerial = 0;
}

int QVGraphicsImageItem::matchingVectorTile(const QRectF &sourceRect, const qreal deviceScaleX,
                                            const qreal deviceScaleY) const
{
    constexpr qreal CoordinateTolerance = 1e-9;
    // Prefer a fresh prefetch over the older tile whose narrow margin
    // triggered it. Both still have to match the exact device density.
    for (int index = int(vectorTiles.size()) - 1; index >= 0; --index) {
        const VectorTile &tile = vectorTiles.at(index);
        if (!tile.speculative && tile.outputSpace == displayColorSpace && !tile.outputImage.isNull()
            && scaleEquivalent(tile.deviceScaleX, deviceScaleX)
            && scaleEquivalent(tile.deviceScaleY, deviceScaleY)
            && tile.sourceRect
                       .adjusted(-CoordinateTolerance, -CoordinateTolerance, CoordinateTolerance,
                                 CoordinateTolerance)
                       .contains(sourceRect)) {
            return index;
        }
    }
    return -1;
}

int QVGraphicsImageItem::bestReusableVectorTile(const QRectF &sourceRect, const qreal deviceScaleX,
                                                const qreal deviceScaleY, bool allowPrefetch) const
{
    int bestIndex = -1;
    qreal bestScore = 0.0;
    bool bestHasFullDensityCoverage = false;
    for (int index = 0; index < vectorTiles.size(); ++index) {
        const VectorTile &tile = vectorTiles.at(index);
        if (tile.speculative
            && (!allowPrefetch
                || (tile.compositedBackground.isValid()
                    && QBrush(tile.compositedBackground) != vectorBackgroundBrush)))
            continue;
        if (tile.outputSpace != displayColorSpace || tile.outputImage.isNull())
            continue;
        const QRectF overlap = tile.sourceRect.intersected(sourceRect);
        if (overlap.isEmpty())
            continue;
        // While refining a zoom-out, prefer a cached tile that covers all
        // visible pixels at sufficient density over a closer scale with gaps.
        const bool hasFullDensityCoverage = tile.sourceRect.contains(sourceRect)
                && tile.outputImage.width() / tile.sourceRect.width() >= deviceScaleX
                && tile.outputImage.height() / tile.sourceRect.height() >= deviceScaleY;
        if ((tile.speculative || bestHasFullDensityCoverage) && !hasFullDensityCoverage)
            continue;
        const qreal overlapArea = overlap.width() * overlap.height();
        const qreal scalePenalty = 1.0 + qAbs(std::log(deviceScaleX / tile.deviceScaleX))
                + qAbs(std::log(deviceScaleY / tile.deviceScaleY));
        const qreal score = overlapArea / scalePenalty;
        if (score > bestScore || (hasFullDensityCoverage && !bestHasFullDensityCoverage)) {
            bestScore = score;
            bestIndex = index;
            bestHasFullDensityCoverage = hasFullDensityCoverage;
        }
    }
    return bestIndex;
}

void QVGraphicsImageItem::retainVectorTile(VectorTile tile) const
{
    tile.lastUse = ++vectorTileUseSerial;
    const bool grid = tile.grid;
    vectorTiles.append(std::move(tile));

    const auto countLimit = grid ? 16 : QvImage::underMemoryPressure() ? 1 : MaxRetainedVectorTiles;
    while (vectorTiles.size() > countLimit
           || (!grid && vectorTiles.size() > 1
               && vectorRetainedRasterBytes() > MaxMultipleVectorTileBytes)) {
        int oldestIndex = 0;
        for (int index = 1; index < vectorTiles.size(); ++index) {
            if (vectorTiles.at(index).lastUse < vectorTiles.at(oldestIndex).lastUse) {
                oldestIndex = index;
            }
        }
        vectorTiles.removeAt(oldestIndex);
    }
}

bool QVGraphicsImageItem::sameAsyncRequest(const AsyncTileRequest &lhs, const AsyncTileRequest &rhs)
{
    return lhs.speculative == rhs.speculative && lhs.generation == rhs.generation
            && lhs.targetColorSpace == rhs.targetColorSpace
            && lhs.solidBackground == rhs.solidBackground && lhs.pixelSize == rhs.pixelSize
            && scaleEquivalent(lhs.deviceScaleX, rhs.deviceScaleX)
            && scaleEquivalent(lhs.deviceScaleY, rhs.deviceScaleY) && lhs.svgFrame == rhs.svgFrame
            && lhs.sourceRect == rhs.sourceRect;
}

void QVGraphicsImageItem::requestAsyncVectorTile(const AsyncTileRequest &request)
{
    if (asyncWorkShutDown)
        return;
    if (request.generation != vectorSourceGeneration || request.pixelSize.isEmpty()
        || request.sourceRect.isEmpty()) {
        return;
    }
    if (activeAsyncRequest.has_value()) {
        if (sameAsyncRequest(activeAsyncRequest.value(), request))
            pendingAsyncRequest.reset();
        else
            pendingAsyncRequest = request;
        return;
    }
    startAsyncVectorTile(request);
}

QImage QVGraphicsImageItem::extendPdfTile(const AsyncTileRequest &request,
                                          const VectorTile &previous, bool *onGuiThread)
{
    // The source PDF and display profile are immutable within one generation.
    // Reuse only an integer translation of the same raster grid. Compare the
    // actual raster densities, including any rounding at a page boundary.
    const auto &pixels = previous.outputImage;
    if (pixels.isNull() || previous.outputSpace != request.targetColorSpace)
        return { };
    const qreal sx = request.pixelSize.width() / request.sourceRect.width();
    const qreal sy = request.pixelSize.height() / request.sourceRect.height();
    const auto delta = previous.sourceRect.topLeft() - request.sourceRect.topLeft();
    const QPointF shift(delta.x() * sx, delta.y() * sy);
    if (qAbs(shift.x()) >= qMax(pixels.width(), request.pixelSize.width())
        || qAbs(shift.y()) >= qMax(pixels.height(), request.pixelSize.height())
        || !devicePixelAligned(shift.x()) || !devicePixelAligned(shift.y())
        || !scaleEquivalent(previous.sourceRect.width() * sx, pixels.width())
        || !scaleEquivalent(previous.sourceRect.height() * sy, pixels.height()))
        return { };
    const QRect target(QPoint(), request.pixelSize);
    const auto overlap = target.intersected(pixels.rect().translated(shift.toPoint()));
    if (overlap.width() < target.width() / 2 || overlap.height() < target.height() / 2
        || overlap.isEmpty())
        return { };

    QImage image(request.pixelSize, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return { };
    image.setColorSpace(request.targetColorSpace);
    QPainter painter(&image);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawImage(shift.toPoint(), pixels);
    const auto strips = QRegion(target).subtracted(overlap);
    for (const QRect &strip : strips) {
        // Include a pixel of context at each join, but copy each pixel once.
        const auto padded = strip.adjusted(-1, -1, 1, 1).intersected(target);
        const QRectF area(request.sourceRect.x() + padded.x() / sx,
                          request.sourceRect.y() + padded.y() / sy, padded.width() / sx,
                          padded.height() / sy);
        const auto raster = request.pdfDocument->renderTile(request.vectorImage.logicalSize, area,
                                                            padded.size(), nullptr);
        const auto display = prepareVectorDisplay(raster, request.targetColorSpace, onGuiThread);
        if (display.isNull())
            return { };
        painter.drawImage(strip.topLeft(), display, strip.translated(-padded.topLeft()));
    }
    painter.end();
    return image;
}

void QVGraphicsImageItem::startAsyncVectorTile(AsyncTileRequest request)
{
    // Capture the published alpha image and its reservation only for the
    // running worker. Queued requests never pin a tile.
    VectorTile previous;
    if (vectorInteractionActive && request.pdfDocument && !request.grid && !vectorTiles.isEmpty()
        && !vectorTiles.constLast().grid && !vectorTiles.constLast().speculative
        && !QvImage::underMemoryPressure()) {
        previous = vectorTiles.constLast();
        previous.compositedImage = { };
        previous.texture.reset();
    }
    activeAsyncRequest = request;
    asyncTileTicket = QvAsync::run(
            *this,
            [request = std::move(request), previous = std::move(previous)]() mutable {
                Q_ASSERT(QThread::currentThread() != QCoreApplication::instance()->thread());
                AsyncTileResult result;
                result.generation = request.generation;
                result.tile.sourceRect = request.sourceRect;
                result.tile.grid = request.grid;
                auto resources = QvImage::reserveResources(
                        ImageDecoding::estimate(request.pixelSize, 24, 64).bytes,
                        !request.speculative);
                if (request.speculative && !resources)
                    return result;
                result.tile.speculative = request.speculative;
                result.tile.deviceScaleX = request.deviceScaleX;
                result.tile.deviceScaleY = request.deviceScaleY;

                if (request.vectorImage.format == Qv::VectorImageFormat::Pdf) {
                    // The GUI item constructs this immutable document once.  A
                    // tile request retains it so PDF parsing is not repeated for
                    // every pan exposure.  The fallback keeps this helper robust
                    // for any future request producer that omits the pointer.
                    const auto document = request.pdfDocument
                            ? request.pdfDocument
                            : QVCocoaFunctions::createPDFVectorDocument(
                                      request.vectorImage.encodedData, &result.errorString);
                    if (request.pdfDocument && !previous.outputImage.isNull()) {
                        result.tile.outputImage =
                                extendPdfTile(request, previous, &result.preparedOnGuiThread);
                        result.reusedPdfPixels = !result.tile.outputImage.isNull();
                    }
                    if (document && !result.reusedPdfPixels) {
                        result.tile.image = document->renderTile(
                                request.vectorImage.logicalSize, request.sourceRect,
                                request.pixelSize, &result.errorString);
                    }
                } else if (request.vectorImage.format == Qv::VectorImageFormat::Svg) {
                    QSvgRenderer *renderer = cachedWorkerSvgRenderer(request.vectorImage);
                    if (renderer) {
                        // The GUI-thread renderer owns the animation clock.  A
                        // worker-local renderer is reentrant, and selecting the
                        // captured frame keeps animated SVG refinement coherent.
                        renderer->setCurrentFrame(request.svgFrame);
                        result.tile.image =
                                QImage(request.pixelSize, QImage::Format_RGBA64_Premultiplied);
                        if (!result.tile.image.isNull()) {
                            result.tile.image.fill(Qt::transparent);
                            QPainter tilePainter(&result.tile.image);
                            tilePainter.setRenderHint(QPainter::Antialiasing, true);
                            tilePainter.setRenderHint(QPainter::TextAntialiasing, true);
                            // Crop in SVG user space before rasterization instead
                            // of transforming the full document far outside this
                            // bitmap. Qt's raster paint engine only guarantees
                            // coordinates within roughly +/- 2^15; a 6400% view
                            // of a large document can otherwise cross that range
                            // even though the requested tile itself is bounded.
                            // setViewBox() is mutable. Restore the source viewBox
                            // captured when this worker-local renderer was parsed
                            // before calculating every independent tile, or a
                            // cached renderer would crop the next tile relative
                            // to the previous tile.
                            const QRectF declaredViewBox = svgWorkerRenderCache().originalViewBox;
                            renderer->setViewBox(declaredViewBox);
                            const QSizeF logicalSize = request.vectorImage.logicalSize;
                            // Width/height-only SVG documents are valid as well.
                            // Keep their historical full-document mapping instead
                            // of publishing a transparent tile when no explicit
                            // viewBox was declared.
                            const QRectF originalViewBox =
                                    declaredViewBox.isValid() && !declaredViewBox.isEmpty()
                                    ? declaredViewBox
                                    : QRectF(QPointF(), logicalSize);
                            const QRectF tileViewBox(
                                    originalViewBox.left()
                                            + request.sourceRect.left() * originalViewBox.width()
                                                    / logicalSize.width(),
                                    originalViewBox.top()
                                            + request.sourceRect.top() * originalViewBox.height()
                                                    / logicalSize.height(),
                                    request.sourceRect.width() * originalViewBox.width()
                                            / logicalSize.width(),
                                    request.sourceRect.height() * originalViewBox.height()
                                            / logicalSize.height());
                            if (tileViewBox.isValid() && !tileViewBox.isEmpty()) {
                                // Device alignment can extend the request by a fraction of
                                // a pixel past the page. Keep that padding transparent.
                                const QRectF pageInTile = request.sourceRect.intersected(
                                        QRectF(QPointF(), logicalSize));
                                if (pageInTile != request.sourceRect) {
                                    QTransform sourceToTile;
                                    sourceToTile.scale(request.pixelSize.width()
                                                               / request.sourceRect.width(),
                                                       request.pixelSize.height()
                                                               / request.sourceRect.height());
                                    sourceToTile.translate(-request.sourceRect.left(),
                                                           -request.sourceRect.top());
                                    tilePainter.setClipRect(sourceToTile.mapRect(pageInTile));
                                }
                                renderer->setViewBox(tileViewBox);
                                renderer->render(&tilePainter,
                                                 QRectF(QPointF(), QSizeF(request.pixelSize)));
                            }
                            tilePainter.end();
                            result.tile.image.setColorSpace(request.vectorImage.colorSpace);
                        }
                    } else {
                        result.errorString =
                                QStringLiteral("The asynchronous SVG document is invalid");
                    }
                }
                if (!result.tile.image.isNull()) {
                    result.tile.outputImage =
                            prepareVectorDisplay(result.tile.image, request.targetColorSpace,
                                                 &result.preparedOnGuiThread);
                    // The immutable vector document remains authoritative. Free
                    // the large high-depth temporary on this worker, rather than
                    // retaining/freeing it during a GUI cache eviction.
                    result.tile.image = { };
                    if (result.tile.outputImage.isNull())
                        result.errorString =
                                QStringLiteral("Vector display color conversion failed");
                }
                if (!result.tile.outputImage.isNull()) {
                    result.tile.outputSpace = request.targetColorSpace;
                    result.tile.isOpaque = isOpaqueVectorTile(result.tile.outputImage);
                    if (result.tile.isOpaque)
                        result.tile.outputImage.reinterpretAsFormat(QImage::Format_RGB32);
                }
                // Composite a solid background once for the exact pixel-copy
                // path. Retain the original alpha for every other paint.
                if (!result.tile.isOpaque && request.solidBackground.isValid()
                    && !result.tile.outputImage.isNull() && !QvImage::underMemoryPressure()
                    && result.tile.outputImage.sizeInBytes() <= MaxMultipleVectorTileBytes / 2) {
                    QImage composited(request.pixelSize, QImage::Format_RGB32);
                    if (!composited.isNull()) {
                        composited.setColorSpace(request.targetColorSpace);
                        composited.fill(request.solidBackground);
                        QPainter painter(&composited);
                        painter.drawImage(QPoint(), result.tile.outputImage);
                        painter.end();
                        // Only the speculative entry is background-specific.
                        // The separate exact tile retains its alpha pixels.
                        if (request.speculative) {
                            result.tile.outputImage = std::move(composited);
                            result.tile.isOpaque = true;
                        } else {
                            result.tile.compositedImage = std::move(composited);
                        }
                        result.tile.compositedBackground = request.solidBackground;
                    }
                }
                if (resources && !result.tile.outputImage.isNull()) {
                    resources->resize(quint64(result.tile.retainedBytes()));
                    result.tile.resources = std::move(resources);
                    // A dense pinch tile is sampled on every tick. Avoid
                    // synchronizing the GUI with a GPU readback each time.
                    if (!request.grid && !request.speculative)
                        result.tile.texture = QVCocoaFunctions::VectorTexture::create(
                                result.tile.isOpaque || result.tile.compositedImage.isNull()
                                        ? result.tile.outputImage
                                        : result.tile.compositedImage);
                }
                // Fault in the first zoom's destination off the GUI thread.
                // A failed reservation leaves the on-demand fallback intact.
                if (request.speculative && !request.scratchSize.isEmpty()
                    && !result.tile.outputImage.isNull()) {
                    const auto bytes = ImageDecoding::estimate(request.scratchSize, 4, 64).bytes;
                    if (bytes <= 24 * 1024 * 1024) {
                        if (auto lease = QvImage::reserveResources(bytes, false)) {
                            result.scratch =
                                    QImage(request.scratchSize, result.tile.outputImage.format());
                            if (!result.scratch.isNull()) {
                                result.scratch.fill(Qt::transparent);
                                result.scratchResources = std::move(lease);
                            }
                        }
                    }
                }
                return result;
            },
            [this](AsyncTileResult result) { asyncVectorTileFinished(result); }, 0,
            QvAsync::Lane::Vector);
}

void QVGraphicsImageItem::asyncVectorTileFinished(const AsyncTileResult &result)
{
    activeAsyncRequest.reset();
    const bool supersededScale = pendingAsyncRequest
            && (!scaleEquivalent(pendingAsyncRequest->deviceScaleX, result.tile.deviceScaleX)
                || !scaleEquivalent(pendingAsyncRequest->deviceScaleY, result.tile.deviceScaleY));
    // A worker that takes longer than a display interval can otherwise lose
    // every result to the next pinch step. Retain intermediate coverage only
    // while zooming the same source. Idle refinement still requires its scale.
    const bool refining = vectorInteractionActive && deferredVectorRefinement;
    if (result.tile.speculative) {
        // An opportunistic result must never evict the visible exact tile,
        // delay its invalidation or schedule a redundant viewport repaint.
        if (!pendingAsyncRequest && result.generation == vectorSourceGeneration
            && result.tile.outputSpace == displayColorSpace && !result.tile.outputImage.isNull()
            && !QvImage::underMemoryPressure() && !vectorTiles.isEmpty()
            && std::max_element(vectorTiles.cbegin(), vectorTiles.cend(),
                                [](const auto &a, const auto &b) {
                                    return a.lastUse < b.lastUse;
                                })->retainedBytes()
                            + result.tile.retainedBytes()
                    <= MaxMultipleVectorTileBytes) {
            retainVectorTile(result.tile);
            if (!result.scratch.isNull()) {
                filteredTile = result.scratch;
                filterResources = result.scratchResources;
            }
        }
    } else if ((!supersededScale || refining) && result.generation == vectorSourceGeneration
               && result.tile.outputSpace == displayColorSpace
               && !result.tile.outputImage.isNull()) {
        // Retain both transient interaction tiles and the exact tile requested
        // after the gesture becomes idle.  Vector parsing/rasterization never
        // needs to fall back to the GUI thread.
        retainVectorTile(result.tile);
        reusedPdfPixels = result.reusedPdfPixels;
        if (result.preparedOnGuiThread)
            ++guiColorConversions;
        else
            ++workerColorConversions;
        ++completedVectorTileGenerationCount;
        // During pinch reuse the next zoom paint consumes this tile.
        // A separate full-viewport paint between inputs can block the next
        // display callback. The idle transition already invalidates the item.
        if (!refining)
            update(result.tile.sourceRect);
    } else if (!result.errorString.isEmpty()
               && qEnvironmentVariableIsSet("FOVELLE_VECTOR_RENDER_LOG")) {
        qWarning().noquote() << "FOVELLE_VECTOR_RENDER async_error=" << result.errorString;
    }

    if (pendingAsyncRequest.has_value()) {
        AsyncTileRequest pending = std::move(pendingAsyncRequest.value());
        pendingAsyncRequest.reset();
        if (pending.generation == vectorSourceGeneration) {
            startAsyncVectorTile(std::move(pending));
        }
    }
}

QSize QVGraphicsImageItem::boundedTileSize(const QSizeF &requestedSize)
{
    if (!requestedSize.isValid() || requestedSize.isEmpty())
        return { };

    qreal width = std::ceil(requestedSize.width());
    qreal height = std::ceil(requestedSize.height());
    const qreal largestDimension = qMax(width, height);
    if (largestDimension > MaxVectorTileDimension) {
        const qreal scale = MaxVectorTileDimension / largestDimension;
        width *= scale;
        height *= scale;
    }
    const qreal pixelCount = width * height;
    if (pixelCount > static_cast<qreal>(MaxVectorTilePixels)) {
        const qreal scale = std::sqrt(static_cast<qreal>(MaxVectorTilePixels) / pixelCount);
        width *= scale;
        height *= scale;
    }
    QSize result(qBound(1, qCeil(width), MaxVectorTileDimension),
                 qBound(1, qCeil(height), MaxVectorTileDimension));
    while (static_cast<quint64>(result.width()) * static_cast<quint64>(result.height())
           > MaxVectorTilePixels) {
        if (result.width() >= result.height() && result.width() > 1)
            result.rwidth() -= 1;
        else if (result.height() > 1)
            result.rheight() -= 1;
        else
            break;
    }
    return result;
}

void QVGraphicsImageItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
                                QWidget *widget)
{
    if (!painter)
        return;
    if (!vectorImage.isValid()) {
        paintRasterFallback(painter);
        return;
    }

    bindDisplayWidget(widget);
    QRectF exposedRect = option ? option->exposedRect : boundingRect();
    exposedRect = exposedRect.intersected(boundingRect());
    if (exposedRect.isEmpty())
        return;

    // A transparent fallback/tile is valid vector output: the artwork may
    // intentionally contain transparent pixels.  During a partial viewport
    // update, however, SourceOver cannot replace stale pixels left in the
    // newly exposed backing-store stripe.  Clear the exact exposed item area
    // first so an incomplete asynchronous tile can never reveal the previous
    // frame.  The view supplies either the solid theme brush or its
    // checkerboard brush.
    const auto paintBackground = [&]() {
        painter->save();
        painter->setCompositionMode(QPainter::CompositionMode_Source);
        painter->fillRect(exposedRect, vectorBackgroundBrush);
        painter->restore();
    };
    const auto paintPreview = [&]() {
        paintBackground();
        paintRasterFallback(painter);
    };

    const bool isSvg = vectorImage.format == Qv::VectorImageFormat::Svg && svgRenderer;
    const bool isPdf = vectorImage.format == Qv::VectorImageFormat::Pdf && pdfDocument;
    if (!isSvg && !isPdf) {
        paintPreview();
        return;
    }

    const QTransform deviceTransform = painter->deviceTransform();
    const QPointF deviceOrigin = deviceTransform.map(QPointF());
    const qreal deviceScaleX =
            QLineF(deviceOrigin, deviceTransform.map(QPointF(1.0, 0.0))).length();
    const qreal deviceScaleY =
            QLineF(deviceOrigin, deviceTransform.map(QPointF(0.0, 1.0))).length();
    if (!(deviceScaleX > 0.0) || !(deviceScaleY > 0.0) || !std::isfinite(deviceScaleX)
        || !std::isfinite(deviceScaleY)) {
        paintBackground();
        return;
    }

    // One device-pixel overlap prevents antialias seams.  A small extra border
    // lets successive pan frames reuse a terminal-density tile; it is bounded
    // in device pixels and never grows with the document or zoom percentage.
    const qreal paddingX = 1.0 / deviceScaleX;
    const qreal paddingY = 1.0 / deviceScaleY;
    QRectF sourceRect = exposedRect.adjusted(-paddingX, -paddingY, paddingX, paddingY)
                                .intersected(boundingRect());
    if (widget && deviceTransform.isInvertible()) {
        const auto dpr = widget->devicePixelRatioF();
        const auto visible = deviceTransform.inverted()
                                     .mapRect(QRectF(QPointF(), QSizeF(widget->size()) * dpr))
                                     .intersected(boundingRect());
        if (!visible.isEmpty())
            sourceRect = visible;
    }
    const bool useVectorPixelGrid = deviceTransform.type() <= QTransform::TxScale
            && deviceTransform.m11() > 0.0 && deviceTransform.m22() > 0.0;
    const QTransform deviceToSource =
            useVectorPixelGrid ? deviceTransform.inverted() : QTransform();
    const QColor solidBackground = vectorBackgroundBrush.style() == Qt::SolidPattern
                    && vectorBackgroundBrush.color().alpha() == 255
            ? vectorBackgroundBrush.color()
            : QColor();
    const auto makeRequest = [&](const QRectF &target, const QSize &pixels, bool grid = false) {
        return AsyncTileRequest{ vectorImage,
                                 pdfDocument,
                                 target,
                                 pixels,
                                 deviceScaleX,
                                 deviceScaleY,
                                 svgRenderer ? svgRenderer->currentFrame() : 0,
                                 vectorSourceGeneration,
                                 displayColorSpace,
                                 useVectorPixelGrid && !grid ? solidBackground : QColor(),
                                 grid };
    };
    const QSizeF visiblePixels(sourceRect.width() * deviceScaleX,
                               sourceRect.height() * deviceScaleY);
    const auto roundedVisible = QSize(qCeil(visiblePixels.width()), qCeil(visiblePixels.height()));
    if (boundedTileSize(visiblePixels) != roundedVisible) {
        // An oversized viewport is refined in exact-density pieces. Each
        // completed piece invalidates only its own coverage.
        paintPreview();
        constexpr int edge = 3072;
        const qreal chunkWidth = edge / deviceScaleX;
        const qreal chunkHeight = edge / deviceScaleY;
        std::optional<AsyncTileRequest> missing;
        for (qreal y = sourceRect.top(); y < sourceRect.bottom(); y += chunkHeight) {
            for (qreal x = sourceRect.left(); x < sourceRect.right(); x += chunkWidth) {
                const auto cell = QRectF(x, y, chunkWidth, chunkHeight).intersected(sourceRect);
                const int index = matchingVectorTile(cell, deviceScaleX, deviceScaleY);
                if (index < 0) {
                    if (!missing) {
                        const QSize pixels(qCeil(cell.width() * deviceScaleX),
                                           qCeil(cell.height() * deviceScaleY));
                        missing = makeRequest(cell, pixels, true);
                    }
                    continue;
                }
                auto &tile = vectorTiles[index];
                tile.lastUse = ++vectorTileUseSerial;
                const QSizeF density(tile.outputImage.width() / tile.sourceRect.width(),
                                     tile.outputImage.height() / tile.sourceRect.height());
                const auto offset = cell.topLeft() - tile.sourceRect.topLeft();
                painter->save();
                painter->setClipRect(cell, Qt::IntersectClip);
                paintBackground();
                painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter->drawImage(
                        cell, tile.outputImage,
                        QRectF(offset.x() * density.width(), offset.y() * density.height(),
                               cell.width() * density.width(), cell.height() * density.height()));
                painter->restore();
                lastVectorTilePixelSize = tile.outputImage.size();
                lastVectorTileSourceRect = tile.sourceRect;
            }
        }
        if (missing)
            requestAsyncVectorTile(*missing);
        return;
    }
    const auto tileRequest = [&]() {
        const auto current = std::find_if(
                vectorTiles.crbegin(), vectorTiles.crend(), [&](const VectorTile &tile) {
                    return !tile.speculative && scaleEquivalent(tile.deviceScaleX, deviceScaleX)
                            && scaleEquivalent(tile.deviceScaleY, deviceScaleY);
                });
        // A pinch can reverse before the next worker tile arrives. Protect
        // both edges, even on zoom-in. Only a pan biases the margin below.
        const bool panning = vectorInteractionActive && current != vectorTiles.crend();
        const bool pinch =
                vectorInteractionActive && useVectorPixelGrid && !panning && !vectorTiles.isEmpty();
        const int overscanPixels = panning || pinch || widget ? VectorTileInteractionOverscanPixels
                                                              : VectorTilePanOverscanPixels;
        const qreal overscanX = overscanPixels / deviceScaleX;
        const qreal overscanY = overscanPixels / deviceScaleY;
        // Bias the existing margin towards the newly exposed side. The
        // clamp keeps the entire requested viewport inside the new tile.
        QPointF lead;
        if (panning && useVectorPixelGrid) {
            const auto movement = sourceRect.center() - current->sourceRect.center();
            lead = { std::clamp(movement.x(), -overscanX, overscanX),
                     std::clamp(movement.y(), -overscanY, overscanY) };
        }
        QRectF renderedSourceRect =
                sourceRect.adjusted(-overscanX, -overscanY, overscanX, overscanY)
                        .translated(lead)
                        .intersected(boundingRect());
        const auto atDeviceDensity = [&](const QRectF &rect) {
            return QSize(qCeil(rect.width() * deviceScaleX), qCeil(rect.height() * deviceScaleY));
        };
        QSize tileSize = atDeviceDensity(renderedSourceRect);
        if (boundedTileSize(tileSize) != tileSize) {
            renderedSourceRect = sourceRect;
            tileSize = atDeviceDensity(renderedSourceRect);
        }
        if (useVectorPixelGrid) {
            // Keep the exact device scale at fractional zoom and page edges.
            // Rounding only the bitmap size changes the sampling rate on every tile.
            const QRectF deviceRect =
                    alignedDeviceRect(deviceTransform.mapRect(renderedSourceRect));
            const QSize alignedSize = boundedTileSize(deviceRect.size());
            if (!alignedSize.isEmpty() && QSizeF(alignedSize) == deviceRect.size()) {
                renderedSourceRect = deviceToSource.mapRect(deviceRect);
                tileSize = alignedSize;
            }
        }
        return makeRequest(renderedSourceRect, tileSize);
    };
    const auto retainedTileCoversRequest = [this](const AsyncTileRequest &request) {
        for (const VectorTile &tile : vectorTiles) {
            if (tile.speculative == request.speculative
                && (!tile.speculative || !tile.compositedBackground.isValid()
                    || tile.compositedBackground == request.solidBackground)
                && scaleEquivalent(tile.deviceScaleX, request.deviceScaleX)
                && scaleEquivalent(tile.deviceScaleY, request.deviceScaleY)
                && tile.sourceRect.adjusted(-1e-9, -1e-9, 1e-9, 1e-9)
                           .contains(request.sourceRect)) {
                return true;
            }
        }
        return false;
    };

    int tileIndex = matchingVectorTile(sourceRect, deviceScaleX, deviceScaleY);
    if (tileIndex >= 0 && vectorInteractionActive) {
        const VectorTile &tile = vectorTiles.at(tileIndex);
        // At a page edge no more content can be prefetched. Counting
        // that edge as a miss would rebuild a full tile on every sideways move.
        const auto page = boundingRect();
        const auto area = tile.sourceRect;
        const auto nearEdge = [](qreal available, qreal missing, qreal density) {
            return missing > 1e-9 && available * density <= VectorTilePrefetchMarginPixels;
        };
        if (nearEdge(sourceRect.left() - area.left(), area.left() - page.left(), deviceScaleX)
            || nearEdge(area.right() - sourceRect.right(), page.right() - area.right(),
                        deviceScaleX)
            || nearEdge(sourceRect.top() - area.top(), area.top() - page.top(), deviceScaleY)
            || nearEdge(area.bottom() - sourceRect.bottom(), page.bottom() - area.bottom(),
                        deviceScaleY)) {
            // The in-flight tile will invalidate its coverage on arrival.
            // Avoid queueing another overscan rectangle for each pan step.
            if (activeAsyncRequest && activeAsyncRequest->generation == vectorSourceGeneration
                && scaleEquivalent(activeAsyncRequest->deviceScaleX, deviceScaleX)
                && scaleEquivalent(activeAsyncRequest->deviceScaleY, deviceScaleY)
                && activeAsyncRequest->sourceRect.contains(sourceRect)) {
                pendingAsyncRequest.reset();
            } else {
                const AsyncTileRequest prefetch = tileRequest();
                if (!retainedTileCoversRequest(prefetch))
                    requestAsyncVectorTile(prefetch);
            }
        }
    }
    const bool cacheHit = tileIndex >= 0;
    // Prepare one denser tile for a pinch around the current viewport.
    // Limit work to a static document and the same two-entry raster budget.
    // The exact-density pan tile takes priority at every idle transition.
    if (cacheHit && widget && displayWidget == widget && useVectorPixelGrid
        && !vectorInteractionActive && !activeAsyncRequest && !pendingAsyncRequest
        && (!isSvg || !svgRenderer->animated()) && !QvImage::underMemoryPressure()
        && !qEnvironmentVariableIsSet("FOVELLE_DISABLE_VECTOR_PREFETCH")) {
        const auto area =
                sourceRect.adjusted(-64 * paddingX, -64 * paddingY, 64 * paddingX, 64 * paddingY)
                        .intersected(boundingRect());
        const qreal w = area.width() * deviceScaleX, h = area.height() * deviceScaleY;
        const qreal factor = std::min({ VectorPrefetchRatio, 8192. / w, 8192. / h,
                                        std::sqrt(12. * 1024 * 1024 / (w * h)) });
        if (factor >= 1.2 && w * h >= 1024 * 1024) {
            const QSize size(qFloor(w * factor), qFloor(h * factor));
            auto next = makeRequest(area, size);
            next.speculative = true;
            const QSize screen = widget->size() * widget->devicePixelRatioF();
            if (filteredTile.width() < screen.width() || filteredTile.height() < screen.height())
                next.scratchSize = screen;
            next.deviceScaleX = size.width() / area.width();
            next.deviceScaleY = size.height() / area.height();
            const auto cost = qint64(size.width()) * size.height() * 4;
            if (!retainedTileCoversRequest(next)
                && cost + vectorTiles.at(tileIndex).retainedBytes() <= MaxMultipleVectorTileBytes) {
                vectorTiles[tileIndex].lastUse = ++vectorTileUseSerial;
                requestAsyncVectorTile(next);
            }
        }
    }
    bool reusedVectorTile = false;
    if (tileIndex < 0) {
        const bool allowPrefetch = vectorInteractionActive && useVectorPixelGrid && widget
                && painter->opacity() == 1.0
                && painter->compositionMode() == QPainter::CompositionMode_SourceOver;
        tileIndex = bestReusableVectorTile(sourceRect, deviceScaleX, deviceScaleY, allowPrefetch);
        reusedVectorTile = tileIndex >= 0;
        // During a pinch a slightly denser tile can serve several adjacent
        // scales. Always return to the exact sampling grid after the gesture.
        const bool pinch = vectorInteractionActive && reusedVectorTile && useVectorPixelGrid;
        if (pinch && !scaleEquivalent(vectorTiles.at(tileIndex).deviceScaleX, deviceScaleX))
            deferredVectorRefinement = true;
        const auto covers = [&](const QRectF &area, const QSize &pixels,
                                qreal maxRatio = VectorMaxReuseRatio) {
            const auto ratioX = pixels.width() / area.width() / deviceScaleX;
            const auto ratioY = pixels.height() / area.height() / deviceScaleY;
            return area.contains(sourceRect) && ratioX >= 1 && ratioY >= 1 && ratioX <= maxRatio
                    && ratioY <= maxRatio;
        };
        if (pinch
            && covers(vectorTiles.at(tileIndex).sourceRect,
                      vectorTiles.at(tileIndex).outputImage.size(),
                      vectorTiles.at(tileIndex).speculative ? VectorPrefetchRatio
                                                            : VectorMaxReuseRatio)) {
            deferredVectorRefinement = true;
        } else if (pinch && activeAsyncRequest
                   && activeAsyncRequest->generation == vectorSourceGeneration
                   && activeAsyncRequest->targetColorSpace == displayColorSpace
                   && covers(activeAsyncRequest->sourceRect, activeAsyncRequest->pixelSize)) {
            pendingAsyncRequest.reset();
            deferredVectorRefinement = true;
        } else {
            auto request = tileRequest();
            const auto smallIncrease = [](qreal before, qreal after) {
                return before < after && after <= before * VectorSmallZoomStep;
            };
            if (pinch && smallIncrease(vectorTiles.at(tileIndex).deviceScaleX, deviceScaleX)
                && smallIncrease(vectorTiles.at(tileIndex).deviceScaleY, deviceScaleY)) {
                // Leave room for continuing magnification without queuing a
                // different, already obsolete rasterization on each input.
                const auto size = request.pixelSize;
                const QSize larger(qCeil(size.width() * VectorZoomHeadroom),
                                   qCeil(size.height() * VectorZoomHeadroom));
                if (boundedTileSize(larger) == larger && covers(request.sourceRect, larger)) {
                    request.pixelSize = larger;
                    request.deviceScaleX = larger.width() / request.sourceRect.width();
                    request.deviceScaleY = larger.height() / request.sourceRect.height();
                    deferredVectorRefinement = true;
                }
            }
            if (!retainedTileCoversRequest(request))
                requestAsyncVectorTile(request);
        }
        if (tileIndex < 0) {
            // There is no source coverage to transform yet.  The bounded
            // preview keeps the UI responsive until the worker publishes the
            // requested interaction or exact terminal-density tile.
            paintPreview();
            return;
        }
    }

    VectorTile &tile = vectorTiles[tileIndex];
    tile.lastUse = ++vectorTileUseSerial;
    const QRectF drawnSourceRect = sourceRect.intersected(tile.sourceRect);
    if (drawnSourceRect.isEmpty()) {
        paintPreview();
        return;
    }
    const qreal sourcePixelScaleX = tile.outputImage.width() / tile.sourceRect.width();
    const qreal sourcePixelScaleY = tile.outputImage.height() / tile.sourceRect.height();
    const auto tilePixels = [&](const QRectF &rect) {
        return QRectF((rect.left() - tile.sourceRect.left()) * sourcePixelScaleX,
                      (rect.top() - tile.sourceRect.top()) * sourcePixelScaleY,
                      rect.width() * sourcePixelScaleX, rect.height() * sourcePixelScaleY);
    };
    const QRectF deviceRect = useVectorPixelGrid
            ? alignedDeviceRect(deviceTransform.mapRect(drawnSourceRect))
            : QRectF();
    const QRectF alignedSource = deviceToSource.mapRect(deviceRect);
    const QRectF alignedTilePixels = tilePixels(alignedSource);
    static const bool forceSmooth = qEnvironmentVariableIsSet("FOVELLE_VECTOR_FORCE_SMOOTH");
    const bool copyDevicePixels = useVectorPixelGrid && !forceSmooth
            && canUseNearestVectorTileSampling(deviceTransform, alignedSource, alignedTilePixels,
                                               tile.outputImage.size(), tile.sourceRect,
                                               tile.deviceScaleX, tile.deviceScaleY, deviceScaleX,
                                               deviceScaleY);
    const QRectF coverage = copyDevicePixels ? alignedSource : drawnSourceRect;
    // A constant background can be composited before filtering. Keep the
    // exact grid's subpixel padding only when it reproduces the widget's
    // own solid background. Other targets must preserve transparent edges.
    const bool hasCompositedBackground = useVectorPixelGrid && !tile.compositedImage.isNull()
            && tile.compositedBackground == solidBackground
            && (boundingRect().contains(coverage)
                || (copyDevicePixels && widget && displayWidget == widget
                    && boundingRect()
                               .adjusted(-paddingX, -paddingY, paddingX, paddingY)
                               .contains(coverage)));
    const bool replaceCoveredPixels = (tile.isOpaque || hasCompositedBackground)
            && painter->opacity() == 1.0
            && painter->compositionMode() == QPainter::CompositionMode_SourceOver;
    if (!replaceCoveredPixels || !coverage.contains(exposedRect))
        paintBackground();

    if (!drawnSourceRect.contains(exposedRect) && !rasterPixmap.isNull()) {
        // Transparent vector pixels expose the background in the retained tile.
        // Only fill the newly exposed region with the low-resolution preview.
        const QRectF coveredPreview = coverage.intersected(exposedRect);
        QPainterPath uncovered;
        uncovered.addRect(exposedRect);
        if (!coveredPreview.isEmpty())
            uncovered.addRect(coveredPreview);
        painter->save();
        painter->setClipPath(uncovered, Qt::IntersectClip);
        paintRasterFallback(painter);
        painter->restore();
    }
    // Tiles are rendered at terminal device density even during interaction.
    // For an exact integer-pixel translation, the tile is already antialiased
    // vector output and a nearest copy avoids a second interpolation pass.
    // Fractional pixel offsets, density changes, and rotated mappings still
    // need filtering. An aligned tile can also be copied on partial reuse.
    const QRectF tilePixelRect = tilePixels(drawnSourceRect);
    const bool nearestSampling = copyDevicePixels
            || (!forceSmooth && !reusedVectorTile
                && canUseNearestVectorTileSampling(deviceTransform, drawnSourceRect, tilePixelRect,
                                                   tile.outputImage.size(), tile.sourceRect,
                                                   tile.deviceScaleX, tile.deviceScaleY,
                                                   deviceScaleX, deviceScaleY));
    painter->setRenderHint(QPainter::SmoothPixmapTransform, !nearestSampling);
    // The worker has already converted and quantized for this display. Paint
    // only the raster-engine fast format, never the retained 64/128-bit source.
    displayFormat = tile.outputImage.format();
    lastDisplaySpace = tile.outputSpace;
    const QImage &pixels = replaceCoveredPixels && hasCompositedBackground ? tile.compositedImage
                                                                           : tile.outputImage;
    if (useVectorPixelGrid || replaceCoveredPixels) {
        painter->save();
        if (replaceCoveredPixels)
            painter->setCompositionMode(QPainter::CompositionMode_Source);
        if (useVectorPixelGrid) {
            // Pass screen rectangles directly to the raster engine. This
            // preserves the sampling grid and avoids a general image transform.
            painter->resetTransform();
            painter->setWorldTransform(painter->deviceTransform().inverted());
            if (copyDevicePixels) {
                painter->drawImage(deviceRect, pixels, alignedTilePixels.toRect());
            } else {
                const auto dest = deviceTransform.mapRect(drawnSourceRect);
                const bool sampled = vectorInteractionActive && !nearestSampling
                        && (replaceCoveredPixels
                            || (tile.compositedImage.isNull() && !tile.isOpaque
                                && painter->compositionMode()
                                        == QPainter::CompositionMode_SourceOver))
                        && tile.texture && tile.texture->draw(*painter, dest, tilePixelRect);
                if (!sampled
                    && (!vectorInteractionActive || nearestSampling
                        || !drawFilteredTile(*painter, dest, pixels, tilePixelRect, filteredTile,
                                             filterResources)))
                    painter->drawImage(dest, pixels, tilePixelRect);
            }
        } else {
            painter->drawImage(drawnSourceRect, tile.outputImage, tilePixelRect);
        }
        painter->restore();
    } else {
        painter->drawImage(drawnSourceRect, tile.outputImage, tilePixelRect);
    }
    lastVectorTilePixelSize = tile.outputImage.size();
    lastVectorTileSourceRect = tile.sourceRect;
    ++completedVectorRenderCount;
    if (qEnvironmentVariableIsSet("FOVELLE_VECTOR_RENDER_LOG")) {
        qInfo().noquote()
                << QStringLiteral("FOVELLE_VECTOR_RENDER format=%1 source=vector cache=%2")
                           .arg(isPdf ? QStringLiteral("pdf") : QStringLiteral("svg"),
                                cacheHit                   ? QStringLiteral("hit")
                                        : reusedVectorTile ? QStringLiteral("reused")
                                                           : QStringLiteral("miss"))
                << "prefetch=" << tile.speculative << "texture=" << bool(tile.texture)
                << "sampling="
                << (nearestSampling ? QStringLiteral("nearest") : QStringLiteral("smooth"))
                << "opaque_copy=" << (copyDevicePixels && replaceCoveredPixels)
                << "deviceScale=" << deviceScaleX << deviceScaleY << "exposedRect=" << exposedRect
                << "sourceRect=" << tile.sourceRect << "tilePixels=" << tile.outputImage.size();
    }
}
