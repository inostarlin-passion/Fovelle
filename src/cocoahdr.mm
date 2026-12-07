#include "cocoahdr.h"
#include "cocoaimagerendering_p.h"
#include "cocoaimageutils_p.h"

#include <algorithm>
#include <cmath>

using namespace CocoaImageInternal;

namespace CocoaImageInternal {

CIImage *mapHDRHighlights(CIImage *source, float contentHeadroom, float displayHeadroom)
{
    if (!source)
        return nil;
    const float target = std::max(1.0F, displayHeadroom);
    const float range = std::max(contentHeadroom, target);
    const float gain = range > 1.0F ? (target - 1.0F) / (range - 1.0F) : 0.0F;

    // Core Image supplies premultiplied extended-linear pixels. At reference
    // white the largest straight RGB component is 1 (alpha in premultiplied
    // form). Scale the whole highlight by one factor to preserve its hue.
    // The inline Core Image kernels keep this rendering path self-contained.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    static CIColorKernel *kernel = [[CIColorKernel
            kernelWithString:
                    @"kernel vec4 fovelleHighlights(__sample pixel, float gain, float headroom) {"
                     "    float peak = max(pixel.r, max(pixel.g, pixel.b));"
                     "    if (peak <= pixel.a) return pixel;"
                     "    float mapped = min(headroom * pixel.a, pixel.a + (peak - pixel.a) * "
                     "gain);"
                     "    return vec4(pixel.rgb * (mapped / peak), pixel.a);"
                     "}"] retain];
#pragma clang diagnostic pop
    return [kernel applyWithExtent:source.extent arguments:@[ source, @(gain), @(target) ]];
}

CIImage *makeHDRPresentationImage(CIImage *hdr, CIImage *sdr, float contentHeadroom,
                                  float displayHeadroom, float blend)
{
    if (blend >= 1.0F)
        return mapHDRHighlights(hdr, contentHeadroom, displayHeadroom);

    CIImage *base = mapHDRHighlights(sdr ?: hdr, 1.0F, 1.0F);
    if (blend <= 0.0F)
        return base;

    CIImage *highlights = mapHDRHighlights(hdr, contentHeadroom, displayHeadroom);
    if (!base || !highlights)
        return base ?: highlights;
    // Both samples are premultiplied linear-light colors in the same extent.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    static CIColorKernel *kernel = [[CIColorKernel
            kernelWithString:
                    @"kernel vec4 fovelleHDRBlend(__sample sdr, __sample hdr, float blend) {"
                     "    return mix(sdr, hdr, blend);"
                     "}"] retain];
#pragma clang diagnostic pop
    return [kernel applyWithExtent:highlights.extent arguments:@[ base, highlights, @(blend) ]];
}

QVector<float> sampleLinearHDRImage(CIImage *source)
{
    if (!source || CGRectIsEmpty(source.extent))
        return { };
    CGColorSpaceRef space = colorSyncDisplayP3ColorSpace(true);
    CIContext *probe = metalCIContext(space, space);
    if (!space || !probe) {
        if (space)
            CGColorSpaceRelease(space);
        return { };
    }
    const CGRect extent = source.extent;
    source = [source imageByApplyingTransform:CGAffineTransformMakeTranslation(-extent.origin.x,
                                                                               -extent.origin.y)];
    source =
            [source imageByApplyingTransform:CGAffineTransformMakeScale(64.0 / extent.size.width,
                                                                        64.0 / extent.size.height)];
    QVector<float> pixels(64 * 64 * 4);
    [probe render:source
              toBitmap:pixels.data()
              rowBytes:64 * 4 * sizeof(float)
                bounds:CGRectMake(0, 0, 64, 64)
                format:kCIFormatRGBAf
            colorSpace:space];
    [probe clearCaches];
    CGColorSpaceRelease(space);
    return pixels;
}

} // namespace CocoaImageInternal

qreal QVCocoaFunctions::easedHDRTransition(const qreal progress)
{
    const qreal bounded = std::isfinite(progress) ? std::clamp(progress, 0.0, 1.0) : 0.0;
    // Invert Bezier x(u); evaluating y(t) directly gives the wrong timing.
    qreal low = 0.0, high = 1.0;
    for (int i = 0; i < 48; ++i) {
        const qreal u = (low + high) * 0.5;
        const qreal x =
                3.0 * (1.0 - u) * (1.0 - u) * u * 0.42 + 3.0 * (1.0 - u) * u * u * 0.58 + u * u * u;
        if (x < bounded)
            low = u;
        else
            high = u;
    }
    const qreal u = (low + high) * 0.5;
    if (bounded == 0.0 || bounded == 1.0)
        return bounded;
    return 3.0 * (1.0 - u) * u * u + u * u * u;
}

qreal QVCocoaFunctions::hdrBrightnessProgress(qreal elapsedMilliseconds)
{
    constexpr double durationMilliseconds = 400.0;
    return easedHDRTransition(elapsedMilliseconds / durationMilliseconds);
}

void QVCocoaFunctions::advanceHDRBrightnessClock(double presentedAt, double &lastPresentedAt,
                                                 double &elapsedMilliseconds)
{
    if (presentedAt <= lastPresentedAt)
        return;
    // A stall contributes one display interval. Unpresented time cannot
    // consume the brightness ramp.
    constexpr double maximumIntervalMilliseconds = 1000.0 / 30.0;
    elapsedMilliseconds +=
            std::min(maximumIntervalMilliseconds, 1000.0 * (presentedAt - lastPresentedAt));
    lastPresentedAt = presentedAt;
}

namespace {
CIImage *imageForLinearPixel(const std::array<float, 4> &pixel, CGColorSpaceRef space)
{
    return [CIImage imageWithBitmapData:[NSData dataWithBytes:pixel.data() length:16]
                            bytesPerRow:16
                                   size:CGSizeMake(1, 1)
                                 format:kCIFormatRGBAf
                             colorSpace:space];
}

std::array<float, 4> readLinearPixel(CIImage *image, CGColorSpaceRef space)
{
    CIContext *probe = metalCIContext(space, space);
    std::array<float, 4> result{ };
    [probe render:image
              toBitmap:result.data()
              rowBytes:16
                bounds:CGRectMake(0, 0, 1, 1)
                format:kCIFormatRGBAf
            colorSpace:space];
    return result;
}
} // namespace

std::array<float, 4> QVCocoaFunctions::probeHDRBrightnessPixel(const std::array<float, 4> &pixel,
                                                               float contentHeadroom,
                                                               float displayHeadroom)
{
    @autoreleasepool {
        CGColorSpaceRef space = colorSyncDisplayP3ColorSpace(true);
        CIImage *source = imageForLinearPixel(pixel, space);
        const auto result =
                readLinearPixel(mapHDRHighlights(source, contentHeadroom, displayHeadroom), space);
        CGColorSpaceRelease(space);
        return result;
    }
}

std::array<float, 4> QVCocoaFunctions::probeHDRPresentationPixel(const std::array<float, 4> &hdr,
                                                                 const std::array<float, 4> *sdr,
                                                                 float headroom, float blend)
{
    @autoreleasepool {
        CGColorSpaceRef space = colorSyncDisplayP3ColorSpace(true);
        CIImage *source = imageForLinearPixel(hdr, space);
        CIImage *base = sdr ? imageForLinearPixel(*sdr, space) : nil;
        const auto result = readLinearPixel(
                makeHDRPresentationImage(source, base, headroom, headroom, blend), space);
        CGColorSpaceRelease(space);
        return result;
    }
}

QVector<float> QVCocoaFunctions::probeHDRBrightnessImage(const HDRImagePtr &opaqueImage,
                                                         const float headroom,
                                                         const float easedProgress,
                                                         const bool sourceEndpoint,
                                                         const bool materializeBeforeSampling)
{
    const auto image = std::dynamic_pointer_cast<const NativeMetalImageGraph>(opaqueImage);
    if (!image)
        return { };
    @autoreleasepool {
        const float content = image->rendererMetadata().contentHeadroom;
        const float target =
                1.0F + (std::max(1.0F, headroom) - 1.0F) * std::clamp(easedProgress, 0.0F, 1.0F);
        CIImage *source = image->hdrCIImage();
        if (!sourceEndpoint)
            source = mapHDRHighlights(source, content, target);
        if (materializeBeforeSampling && source) {
            CGColorSpaceRef space = colorSyncDisplayP3ColorSpace(true);
            CIContext *probe = metalCIContext(space, space);
            CGImageRef full = [probe createCGImage:source
                                          fromRect:source.extent
                                            format:kCIFormatRGBAh
                                        colorSpace:space
                                          deferred:NO];
            const auto pixels = full ? sampleLinearHDRImage([CIImage imageWithCGImage:full])
                                     : QVector<float>{ };
            if (full)
                CGImageRelease(full);
            [probe clearCaches];
            CGColorSpaceRelease(space);
            return pixels;
        }
        return sampleLinearHDRImage(source);
    }
}

qreal QVCocoaFunctions::effectiveHDRHeadroom(const qreal contentHeadroom,
                                             const qreal displayHeadroom,
                                             const qreal transitionProgress)
{
    const qreal safeDisplay = std::max(1.0, displayHeadroom);
    const qreal safeContent = contentHeadroom > 0.0 ? std::max(1.0, contentHeadroom) : safeDisplay;
    const qreal available = std::min(safeContent, safeDisplay);
    return 1.0 + (available - 1.0) * easedHDRTransition(transitionProgress);
}

qreal QVCocoaFunctions::resolvedHDRContentHeadroom(const qreal reportedHeadroom,
                                                   const qreal measuredMaximumComponent)
{
    if (std::isfinite(reportedHeadroom) && reportedHeadroom > 0.0)
        return std::max(1.0, reportedHeadroom);
    if (std::isfinite(measuredMaximumComponent) && measuredMaximumComponent > 0.0)
        return std::max(1.0, measuredMaximumComponent);
    return 1.0;
}

qreal QVCocoaFunctions::displayHeadroomForRendering(const qreal currentHeadroom,
                                                    const qreal potentialHeadroom,
                                                    const qreal contentHeadroom)
{
    Q_UNUSED(potentialHeadroom)
    Q_UNUSED(contentHeadroom)
    return std::isfinite(currentHeadroom) ? std::max(1.0, currentHeadroom) : 1.0;
}

bool QVCocoaFunctions::isFinalHDRFrameReadyForReveal(const bool drawableGeometryMatches,
                                                     const qreal transitionProgress)
{
    return drawableGeometryMatches && transitionProgress >= 0.999;
}

QTransform QVCocoaFunctions::persistentHDRLayerTransform(const QSizeF &sourceSize,
                                                         const QPolygonF &imageCorners)
{
    if (sourceSize.width() <= 0.0 || sourceSize.height() <= 0.0 || imageCorners.size() < 4)
        return { };

    const QPointF topLeft = imageCorners.at(0);
    const QPointF topRight = imageCorners.at(1);
    const QPointF bottomLeft = imageCorners.at(3);
    return QTransform((topRight.x() - topLeft.x()) / sourceSize.width(),
                      (topRight.y() - topLeft.y()) / sourceSize.width(), 0.0,
                      (bottomLeft.x() - topLeft.x()) / sourceSize.height(),
                      (bottomLeft.y() - topLeft.y()) / sourceSize.height(), 0.0, topLeft.x(),
                      topLeft.y(), 1.0);
}

bool QVCocoaFunctions::persistentHDRLayerGeometryFlipped()
{
    return false;
}

QVCocoaFunctions::HDRPixelStatistics
QVCocoaFunctions::probeHDRPixelStatistics(const HDRImagePtr &opaqueImage)
{
    HDRPixelStatistics statistics;
    const auto nativeImage = std::dynamic_pointer_cast<const NativeMetalImageGraph>(opaqueImage);
    if (!nativeImage)
        return statistics;

    @autoreleasepool {
        CGColorSpaceRef colorSpace = colorSyncDisplayP3ColorSpace(true);
        CIContext *probeContext = metalCIContext(colorSpace, colorSpace);
        if (!colorSpace || !probeContext) {
            if (colorSpace)
                CGColorSpaceRelease(colorSpace);
            return statistics;
        }

        const bool sdrValid =
                maximumCIImageRGBComponent(nativeImage->sdrCIImage(), probeContext, colorSpace,
                                           statistics.sdrMaximumComponent);
        const bool hdrValid =
                maximumCIImageRGBComponent(nativeImage->hdrCIImage(), probeContext, colorSpace,
                                           statistics.hdrMaximumComponent);
        statistics.valid = sdrValid && hdrValid;
        [probeContext clearCaches];
        CGColorSpaceRelease(colorSpace);
    }
    return statistics;
}
