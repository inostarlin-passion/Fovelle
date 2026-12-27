#ifndef IMAGERESOURCES_H
#define IMAGERESOURCES_H

#include <QImage>
#include <QRectF>
#include <QString>
#include <memory>

namespace QvImage {
struct NativeProbe;
struct Dimensions
{
    QSize source;
    QSize oriented;
    QSize decoded;
    QSize proxy;
};

struct HDRMetadata
{
    QString sourceKind;
    QString typeIdentifier;
    QString colorSpaceName;
    QString transferFunction;
    QSize pixelSize;
    QSize gainMapSize;
    float contentHeadroom{ 1.0F };
    int bitsPerComponent{ 0 };
    bool isRaw{ false };
    bool hasAppleGainMap{ false };
    bool hasISOGainMap{ false };
    bool decodedToHDR{ false };
    bool usesRawExtendedDynamicRange{ false };
    bool usedRawPreview{ false };
    bool usedRawJpegPreview{ false };
    bool usesProcessedRawPreview{ false };
    bool sequencePreview{ false };
};

class HDRImage
{
public:
    virtual ~HDRImage() = default;
    virtual const HDRMetadata &metadata() const = 0;
    virtual quint64 retainedBytes() const { return 0; }
};

using HDRImagePtr = std::shared_ptr<const HDRImage>;

class SDRImage
{
public:
    virtual ~SDRImage() = default;
    virtual QSize pixelSize() const = 0;
    virtual bool hasAlpha() const = 0;
    virtual quint64 retainedBytes() const { return 0; }
};

using SDRImagePtr = std::shared_ptr<const SDRImage>;

struct MovieFrame
{
    QImage image;
    HDRImagePtr surface;
    int delay = 0;
    bool end = false;
    bool sourceHDR = false;
};

struct MovieFrameInfo
{
    QSize size;
    int delay = 0;
    bool hdr = false;
};

class AnimatedImage
{
public:
    virtual ~AnimatedImage() = default;

    virtual bool isValid() const = 0;
    virtual int frameCount() const = 0;
    virtual int loopCount() const = 0;
    virtual QImage frame(int frameNumber) const = 0;
    virtual int frameDelay(int frameNumber) const = 0;
    virtual bool isTimed() const { return true; }
    virtual bool hasNativeFrames() const { return false; }
    virtual MovieFrameInfo inspectFrame(int index) const
    {
        const auto value = sdrFrame(index);
        return { value.image.size(), value.delay, value.sourceHDR };
    }
    virtual MovieFrame sdrFrame(int index, QSize = { }) const { return presentationFrame(index); }
    virtual MovieFrame presentationFrame(int frameNumber) const
    {
        return { frame(frameNumber), { }, frameDelay(frameNumber) };
    }
};

class PDFVectorDocument
{
public:
    virtual ~PDFVectorDocument() = default;
    virtual bool isValid() const = 0;
    virtual QImage renderTile(const QSizeF &logicalPageSize, const QRectF &sourceRect,
                              const QSize &pixelSize, QString *errorString = nullptr) const = 0;
};
using PDFVectorDocumentPtr = std::shared_ptr<const PDFVectorDocument>;
} // namespace QvImage

#endif
