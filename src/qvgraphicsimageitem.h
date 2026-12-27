#ifndef QVGRAPHICSIMAGEITEM_H
#define QVGRAPHICSIMAGEITEM_H

#include "qvnamespace.h"
#include "asyncwork.h"
#include "imagedecoding.h"
#include "imageresources.h"
#include "metalvector.h"

#include <QGraphicsObject>
#include <QBrush>
#include <QImage>
#include <QPixmap>
#include <QPointer>
#include <QTimer>
#include <QThreadPool>
#include <QVector>

#include <memory>
#include <optional>

class QSvgRenderer;
template <typename T>
class QFutureWatcher;

// One scene item owns the application's raster and vector display contracts.
// Raster images behave like the former QGraphicsPixmapItem.  SVG and the PDF
// normalized from EPS keep their encoded source and are painted at the current
// view/device transform.  A bounded terminal-density tile can be reused while
// a worker catches up, but idle output is always regenerated at exact device
// scale rather than using a fixed source bitmap.
class QVGraphicsImageItem final : public QGraphicsObject
{
public:
    explicit QVGraphicsImageItem(QGraphicsItem *parent = nullptr);
    ~QVGraphicsImageItem() override;

    void setPixmap(const QPixmap &pixmap);
    const QPixmap &pixmap() const { return rasterPixmap; }

    void setTransformationMode(Qt::TransformationMode mode);
    Qt::TransformationMode transformationMode() const { return rasterTransformationMode; }

    bool setVectorImage(const Qv::VectorImageData &image);
    bool hasVectorImage() const { return vectorImage.isValid(); }
    Qv::VectorImageFormat vectorImageFormat() const { return vectorImage.format; }
    void setVectorBackgroundBrush(const QBrush &brush);
    void setVectorInteractionActive(bool active);
    void shutdownAsyncWork();
    bool isVectorInteractionActive() const { return vectorInteractionActive; }
    // Includes work already running on the worker and the newest work queued
    // behind it, so callers never mistake an idle interaction timer for a
    // completed vector refinement.
    bool hasPendingVectorRefinement() const;

    // Non-invasive diagnostics used by deterministic tests.  The reported
    // image is a bounded device-space tile around the exposed region, never a
    // fixed whole-document raster.  Once interaction is idle, it is rendered
    // at the exact final device scale.
    QSize lastVectorRasterSize() const { return lastVectorTilePixelSize; }
    QRectF lastVectorSourceRect() const { return lastVectorTileSourceRect; }
    quint64 vectorRenderCount() const { return completedVectorRenderCount; }
    quint64 vectorTileGenerationCount() const { return completedVectorTileGenerationCount; }
    bool lastTileReusedPixels() const { return reusedPdfPixels; }

    void setDisplayColorSpace(const QColorSpace &space);
    quint64 vectorGuiColorConversions() const { return guiColorConversions; }
    quint64 vectorWorkerColorConversions() const { return workerColorConversions; }
    quint64 vectorProfileQueries() const { return profileQueries; }
    QImage::Format vectorDisplayFormat() const { return displayFormat; }
    QColorSpace vectorDisplaySpace() const { return lastDisplaySpace; }
    qsizetype vectorRetainedRasterBytes() const
    {
        qsizetype bytes = 0;
        for (const auto &tile : vectorTiles)
            bytes += tile.retainedBytes();
        return bytes;
    }
    int vectorRequestDepth() const
    {
        return int(activeAsyncRequest.has_value()) + int(pendingAsyncRequest.has_value());
    }

    QRectF boundingRect() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
               QWidget *widget = nullptr) override;

private:
    struct VectorTile
    {
        QImage image;
        QImage outputImage;
        QImage compositedImage;
        std::shared_ptr<QVCocoaFunctions::VectorTexture> texture;
        QColor compositedBackground;
        QColorSpace outputSpace;
        QRectF sourceRect;
        qreal deviceScaleX{ 0.0 };
        qreal deviceScaleY{ 0.0 };
        quint64 lastUse{ 0 };
        QvImage::ResourceReservation resources;
        bool grid = false;
        bool isOpaque{ false };
        bool speculative = false;

        qsizetype retainedBytes() const
        {
            return outputImage.sizeInBytes() + compositedImage.sizeInBytes();
        }
    };

    struct AsyncTileRequest
    {
        Qv::VectorImageData vectorImage;
        QvImage::PDFVectorDocumentPtr pdfDocument;
        QRectF sourceRect;
        QSize pixelSize;
        qreal deviceScaleX{ 0.0 };
        qreal deviceScaleY{ 0.0 };
        int svgFrame{ 0 };
        quint64 generation{ 0 };
        QColorSpace targetColorSpace;
        QColor solidBackground;
        bool grid = false;
        bool speculative = false;
        QSize scratchSize{ };
    };

    struct AsyncTileResult
    {
        VectorTile tile;
        QImage scratch;
        QvImage::ResourceReservation scratchResources;
        QString errorString;
        quint64 generation{ 0 };
        bool preparedOnGuiThread{ false };
        bool reusedPdfPixels{ false };
    };

    void bindDisplayWidget(QWidget *widget);
    void refreshDisplayColorSpace();
    void paintRasterFallback(QPainter *painter) const;
    void clearVectorTiles();
    int matchingVectorTile(const QRectF &sourceRect, qreal deviceScaleX, qreal deviceScaleY) const;
    int bestReusableVectorTile(const QRectF &sourceRect, qreal deviceScaleX, qreal deviceScaleY,
                               bool allowPrefetch) const;
    void retainVectorTile(VectorTile tile) const;
    void requestAsyncVectorTile(const AsyncTileRequest &request);
    void startAsyncVectorTile(AsyncTileRequest request);
    static QImage extendPdfTile(const AsyncTileRequest &request, const VectorTile &previous,
                                bool *onGuiThread);
    void asyncVectorTileFinished(const AsyncTileResult &result);
    static bool sameAsyncRequest(const AsyncTileRequest &lhs, const AsyncTileRequest &rhs);
    static QSize boundedTileSize(const QSizeF &requestedSize);

    QPointer<QWidget> displayWidget;
    QPointer<QWindow> displayWindow;
    QMetaObject::Connection displayScreenConnection;
    QTimer profileRefreshTimer{ this };
    QColorSpace displayColorSpace{ QColorSpace::SRgb };
    QByteArray displayProfileBytes;
    bool displayProfileKnown{ false };
    QPixmap rasterPixmap;
    QImage filteredTile;
    QvImage::ResourceReservation filterResources;
    Qt::TransformationMode rasterTransformationMode{ Qt::FastTransformation };
    QBrush vectorBackgroundBrush{ Qt::black };
    Qv::VectorImageData vectorImage;
    std::unique_ptr<QSvgRenderer> svgRenderer;
    QvImage::PDFVectorDocumentPtr pdfDocument;
    bool vectorInteractionActive{ false };
    bool deferredVectorRefinement{ false };
    quint64 vectorSourceGeneration{ 0 };
    QvAsync::Ticket asyncTileTicket;
    std::optional<AsyncTileRequest> activeAsyncRequest;
    std::optional<AsyncTileRequest> pendingAsyncRequest;
    bool asyncWorkShutDown{ false };

    quint64 guiColorConversions{ 0 };
    quint64 workerColorConversions{ 0 };
    quint64 profileQueries{ 0 };
    QImage::Format displayFormat{ QImage::Format_Invalid };
    QColorSpace lastDisplaySpace;
    mutable QVector<VectorTile> vectorTiles;
    mutable quint64 vectorTileUseSerial{ 0 };
    mutable QSize lastVectorTilePixelSize;
    mutable QRectF lastVectorTileSourceRect;
    mutable quint64 completedVectorRenderCount{ 0 };
    quint64 completedVectorTileGenerationCount{ 0 };
    bool reusedPdfPixels{ false };
};

#endif // QVGRAPHICSIMAGEITEM_H
