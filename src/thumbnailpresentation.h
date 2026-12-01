#ifndef THUMBNAILPRESENTATION_H
#define THUMBNAILPRESENTATION_H

#include <QImage>
#include <QList>
#include <QRectF>

struct ThumbnailTile
{
    QRectF rect;
    QImage image;
};

class ThumbnailPresentation
{
public:
    virtual ~ThumbnailPresentation() = default;
    virtual bool usesNativeHDRNavigationOverlay() const = 0;
    virtual void setNativeThumbnailContent(const QRect &rect, const QImage &background,
                                           const QRectF &clip,
                                           const QList<ThumbnailTile> &tiles) = 0;
    virtual void setNativeThumbnailTransitionSurface(const QRect &rect, const QImage &surface) = 0;
    virtual void setNativeThumbnailTransitionProgress(qreal progress) = 0;
    virtual void setNativeThumbnailOpacity(qreal opacity) = 0;
    virtual void clearNativeThumbnailSurface() = 0;
};

#endif
