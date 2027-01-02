#ifndef COCOAIMAGEDECODER_H
#define COCOAIMAGEDECODER_H

#include "imageresources.h"
#include "colorinformation.h"
#include "qvnamespace.h"
#include <QList>
#include <limits>

namespace QVCocoaFunctions {
using QvImage::AnimatedImage;
using QvImage::HDRImage;
using QvImage::HDRImagePtr;
using QvImage::HDRMetadata;
using QvImage::PDFVectorDocumentPtr;
using QvImage::SDRImage;
using QvImage::SDRImagePtr;
QImage copySDRImage(const SDRImagePtr &image);
QImage copyHDRImage(const HDRImagePtr &image);

struct NativeImageReadResult
{
    QString cameraModel;
    QvColor::FileProperties fileProperties;
    QImage image;
    Qv::VectorImageData vectorImage;
    SDRImagePtr sdrImage;
    HDRImagePtr hdrImage;
    std::shared_ptr<AnimatedImage> sequence;
    HDRMetadata hdrMetadata;
    QSize intrinsicSize;
    QvImage::Dimensions dimensions;
    int imageIndex = 0;
    int imageCount = 1;
    int firstFrameDelay = 0;
    QString typeIdentifier;
    QString errorString;
    bool isImageIOType{ false };
    bool allowsQtFallback{ true };
    bool isMultiFrameImage{ false };
    bool isRaw{ false };
    bool usedRawPreview{ false };
};

bool thumbnailMayReadContent(const QString &path);
// Passing rawDeferred requests only the embedded rendition when RAW
// development would be needed. A true result flag requires an idle retry.
QImage readThumbnail(const QString &path, int longestEdge, qint64 fileBytes, bool &allowQtFallback,
                     bool &limited, quint64 workingBudget = std::numeric_limits<quint64>::max(),
                     bool *rawDeferred = nullptr);
QList<QByteArray> getAdditionalImageFormats();

QList<QString> getAdditionalImageMimeTypes();

bool supportsAdditionalImageFormat(const QByteArray &format);

struct ImageProbe
{
    QvImage::Dimensions dimensions;
    int index = 0;
    int count = 1;
    int decoderBits = 0;
    int orientation = 1;
    QSize encodedSize;
    QSize gainMapSize;
    bool checkedGainMaps = false;
    bool appleGainMap = false;
    bool isoGainMap = false;
    bool mayUseHDR = false;
    bool canDownsample = false;
    bool recognized = false;
    bool isSvg = false;
};
ImageProbe probeImage(const QString &path, int imageIndex = -1,
                      std::shared_ptr<QvImage::NativeProbe> *reuse = nullptr);
QString admittedRemoteRasterSuffix(const QString &path);
QImage readImageProxy(const QString &path, int largestDimension, quint64 availableBytes);

// Reads only Image I/O properties; it never materializes the image pixels.
QSize imagePixelSize(const QString &filePath);

// Image I/O identifies the file from its contents. The caller must not use
// a filename extension to decide whether this is a RAW image. Native SDR
// and HDR graphs preserve source detail while `image` is only the bounded
// Qt compatibility proxy used until the native layer presents.
NativeImageReadResult readImageWithImageIO(const QString &filePath,
                                           int fallbackLargestDimension = 0, int imageIndex = -1,
                                           const QvImage::NativeProbe *reuse = nullptr);

// Rasterize only the requested PDF page region at the final device-pixel
// size.  EPS uses this after its PostScript program has been normalized to
// a vector PDF; callers never need a zoom-sized whole-document bitmap.
QImage renderPDFVectorTile(const QByteArray &pdfData, const QSizeF &logicalPageSize,
                           const QRectF &sourceRect, const QSize &pixelSize,
                           QString *errorString = nullptr);

PDFVectorDocumentPtr createPDFVectorDocument(const QByteArray &pdfData,
                                             QString *errorString = nullptr);

bool requiresBoundedSDRProvider(const QSize &size, int bitsPerComponent);
SDRImagePtr createSDRImage(QImage image, bool hasAlpha);
#ifdef FOVELLE_HDR_SURFACE_TESTING
QVector<float> probeSDRImagePixels(const SDRImagePtr &image,
                                   const QColorSpace &space = QColorSpace::DisplayP3);
#endif
QImage readAdditionalImage(const QString &filePath, QString *errorString = nullptr);

std::unique_ptr<AnimatedImage> createAnimatedImage(const QString &filePath);
} // namespace QVCocoaFunctions

namespace CocoaImageDecoder = QVCocoaFunctions;

#endif
