#ifndef COCOAIMAGERENDERING_P_H
#define COCOAIMAGERENDERING_P_H

#include "imageresources.h"
#include <QVector>
#import <CoreImage/CoreImage.h>
#import <IOSurface/IOSurface.h>

namespace CocoaImageInternal {
class NativeMetalImageGraph
{
public:
    virtual ~NativeMetalImageGraph() = default;
    virtual CIImage *hdrCIImage() const = 0;
    virtual CIImage *sdrCIImage() const = 0;
    virtual CIImage *gainMapCIImage() const = 0;
    virtual const QvImage::HDRMetadata &rendererMetadata() const = 0;
    virtual bool isHDR() const = 0;
    virtual CGImageRef sequenceSurface() const { return nullptr; }
    virtual bool sequenceHasAlpha() const { return false; }
};

class NativeSDRGraph : public QvImage::SDRImage, public NativeMetalImageGraph
{
public:
    struct Tile
    {
        CIImage *image{ nil };
        CGImageRef layerImage{ nullptr };
        IOSurfaceRef surface{ nullptr }; // Borrowed from the immutable pixel provider.
        CGRect dataRect{ CGRectZero };
        CGRect coreRect{ CGRectZero };
        CGRect layerFrame{ CGRectZero };
        CGRect layerContentsRect{ CGRectZero };
    };

    virtual const QVector<Tile> &sourceTiles() const = 0;
    virtual CIImage *fullSingleCIImage() const = 0;
    struct Overview
    {
        QSize size;
        IOSurfaceRef surface; // Borrowed, in descending resolution order.
    };
    virtual const QVector<Overview> &overviewLevels() const = 0;
    virtual quint64 materializedBytes() const = 0;
};

CIImage *mapHDRHighlights(CIImage *source, float contentHeadroom, float displayHeadroom);
CIImage *makeHDRPresentationImage(CIImage *hdr, CIImage *sdr, float contentHeadroom,
                                  float displayHeadroom, float blend);
QVector<float> sampleLinearHDRImage(CIImage *source);
} // namespace CocoaImageInternal

#endif
