#ifndef COCOAIMAGEUTILS_P_H
#define COCOAIMAGEUTILS_P_H

#include <QColorSpace>
#include <QImage>
#include <QString>
#import <CoreImage/CoreImage.h>

namespace CocoaImageInternal {
QString QStringFromCFString(CFStringRef value);
QByteArray normalizedExtension(const QByteArray &extension);
CGColorSpaceRef colorSyncSrgbColorSpace();
CGColorSpaceRef colorSyncDisplayP3ColorSpace(bool extendedLinear);
CIContext *metalCIContext(CGColorSpaceRef workingColorSpace, CGColorSpaceRef outputColorSpace);
QColorSpace qColorSpaceFromCGColorSpace(CGColorSpaceRef colorSpace);
QImage imageFromCGImage(CGImageRef cgImage, int largestDimension = 0, bool interpolate = true);
bool maximumCIImageRGBComponent(CIImage *source, CIContext *context, CGColorSpaceRef colorSpace,
                                float &maximum);
CIImage *toneMapHeadroom(CIImage *image, float sourceHeadroom, float targetHeadroom);
QString colorSpaceName(CGColorSpaceRef colorSpace);
} // namespace CocoaImageInternal

#endif
