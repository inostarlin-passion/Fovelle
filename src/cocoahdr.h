#ifndef COCOAHDR_H
#define COCOAHDR_H

#include "imageresources.h"
#include <QPolygonF>
#include <QTransform>
#include <QVector>
#include <array>

namespace QVCocoaFunctions {
using QvImage::HDRImage;
using QvImage::HDRImagePtr;
using QvImage::HDRMetadata;
using QvImage::SDRImage;
using QvImage::SDRImagePtr;
struct HDRPixelStatistics
{
    bool valid{ false };
    float sdrMaximumComponent{ 0.0F };
    float hdrMaximumComponent{ 0.0F };
};

// CGImage cropping addresses rows from the first (top) row of image data,
// while Core Image and standalone Core Animation tile placement use a
// bottom-left working space. Convert only placement; cropping stays
// top-first.
QRect coreImageTileRect(const QRect &topLeftPixelRect, int sourceHeight);

// Pure headroom policy helpers are exposed so endpoint behavior can be
// verified without depending on a particular physical display. Production
// brightness timing and pixel interpolation use this same curve.
qreal easedHDRTransition(qreal progress);
qreal hdrBrightnessProgress(qreal elapsedMilliseconds);
void advanceHDRBrightnessClock(double presentedAt, double &lastPresentedAt,
                               double &elapsedMilliseconds);
// Runs the production linear-light kernel on one float pixel for verification.
std::array<float, 4> probeHDRBrightnessPixel(const std::array<float, 4> &pixel,
                                             float contentHeadroom, float displayHeadroom);
std::array<float, 4> probeHDRPresentationPixel(const std::array<float, 4> &hdr,
                                               const std::array<float, 4> *sdr, float headroom,
                                               float blend);

// 64x64 linear float sample grid; sourceEndpoint bypasses display processing
// and supplies an independent decoded HDR oracle when headroom is sufficient.
QVector<float> probeHDRBrightnessImage(const HDRImagePtr &image, float headroom,
                                       float easedProgress, bool sourceEndpoint = false,
                                       bool materializeBeforeSampling = false);

qreal effectiveHDRHeadroom(qreal contentHeadroom, qreal displayHeadroom, qreal transitionProgress);

// Some filter graphs (notably CIRAWFilter) report zero when their content
// headroom is unknown. A measured float peak is then the correct tag for
// Core Animation; it must never be replaced by display capability.
qreal resolvedHDRContentHeadroom(qreal reportedHeadroom, qreal measuredMaximumComponent);

// Potential capability is not an available luminance budget. Rendering
// always uses the current dynamic value (one means SDR).
qreal displayHeadroomForRendering(qreal currentHeadroom, qreal potentialHeadroom,
                                  qreal contentHeadroom);

// Legacy endpoint predicate for explicit callers. The renderer instead
// reveals a complete SDR base once managed preparation has finished.
bool isFinalHDRFrameReadyForReveal(bool drawableGeometryMatches, qreal transitionProgress);

// The persistent surface is installed below Qt's flipped QNSView. Keep
// the standalone Core Animation container unflipped and consume the
// QGraphicsView viewport corners directly. The opening Metal render-target
// path has a different coordinate contract and performs its own Y flip.
bool persistentHDRLayerGeometryFlipped();
QTransform persistentHDRLayerTransform(const QSizeF &sourceSize, const QPolygonF &imageCorners);

// Non-invasive test/diagnostic probe. It reduces each retained CI graph to
// one floating-point maximum pixel without converting the source to an SDR
// CGImage or NSImage.
HDRPixelStatistics probeHDRPixelStatistics(const HDRImagePtr &image);
} // namespace QVCocoaFunctions

namespace CocoaHDR = QVCocoaFunctions;

#endif
