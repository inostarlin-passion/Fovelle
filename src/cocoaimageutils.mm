#include "cocoahdr.h"
#include "imagedecoding.h"
#include "cocoaimageutils_p.h"

#import <ColorSync/ColorSync.h>
#import <Accelerate/Accelerate.h>
#import <Metal/Metal.h>
#include <QScopeGuard>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <limits>

namespace CocoaImageInternal {
QString QStringFromCFString(CFStringRef value)
{
    if (!value)
        return { };

    const CFIndex length = CFStringGetLength(value);
    const CFIndex maximumSize =
            CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
    QByteArray utf8(static_cast<qsizetype>(maximumSize), Qt::Uninitialized);
    if (!CFStringGetCString(value, utf8.data(), maximumSize, kCFStringEncodingUTF8))
        return { };
    return QString::fromUtf8(utf8.constData());
}

QByteArray normalizedExtension(const QByteArray &extension)
{
    QByteArray normalized = extension.toLower();
    while (normalized.startsWith('.'))
        normalized.remove(0, 1);
    return normalized;
}

CGColorSpaceRef colorSyncSrgbColorSpace()
{
    ColorSyncProfileRef profile = ColorSyncProfileCreateWithName(kColorSyncSRGBProfile);
    if (profile) {
        CGColorSpaceRef colorSpace = CGColorSpaceCreateWithColorSyncProfile(profile, nullptr);
        CFRelease(profile);
        if (colorSpace)
            return colorSpace;
    }

    return CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
}

CGColorSpaceRef colorSyncDisplayP3ColorSpace(const bool extendedLinear)
{
    CGColorSpaceRef displayP3 = nullptr;
    ColorSyncProfileRef profile = ColorSyncProfileCreateWithName(kColorSyncDisplayP3Profile);
    if (profile) {
        displayP3 = CGColorSpaceCreateWithColorSyncProfile(profile, nullptr);
        CFRelease(profile);
    }

    if (!displayP3)
        displayP3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);

    if (!displayP3 || !extendedLinear)
        return displayP3;

    CGColorSpaceRef extended = CGColorSpaceCreateExtendedLinearized(displayP3);
    CGColorSpaceRelease(displayP3);
    return extended ? extended : CGColorSpaceCreateWithName(kCGColorSpaceExtendedLinearDisplayP3);
}

CIContext *metalCIContext(CGColorSpaceRef workingColorSpace, CGColorSpaceRef outputColorSpace)
{
    if (!workingColorSpace || !outputColorSpace)
        return nil;

    NSDictionary *options = @{
        (id)kCIContextUseSoftwareRenderer : @NO,
        (id)kCIContextWorkingColorSpace : (id)workingColorSpace,
        (id)kCIContextOutputColorSpace : (id)outputColorSpace,
        (id)kCIContextWorkingFormat : @(kCIFormatRGBAh)
    };
    // NSCache can evict under pressure. Only cache immutable contexts, never
    // a mutable filter. Retain across concurrent eviction under manual reference counting.
    static NSCache *cache = [] {
        auto *result = [[NSCache alloc] init];
        result.countLimit = 4;
        return result;
    }();
    static id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (QvImage::underMemoryPressure()) {
        [cache removeAllObjects];
        return device ? [CIContext contextWithMTLDevice:device options:options]
                      : [CIContext contextWithOptions:options];
    }
    if (CIContext *hit = [cache objectForKey:options])
        return [[hit retain] autorelease];
    CIContext *context = device ? [CIContext contextWithMTLDevice:device options:options]
                                : [CIContext contextWithOptions:options];
    if (context)
        [cache setObject:context forKey:options];
    return context;
}

QColorSpace qColorSpaceFromCGColorSpace(CGColorSpaceRef colorSpace)
{
    if (!colorSpace)
        return { };

    CFDataRef iccData = CGColorSpaceCopyICCData(colorSpace);
    if (!iccData)
        return { };

    const QByteArray data(reinterpret_cast<const char *>(CFDataGetBytePtr(iccData)),
                          static_cast<qsizetype>(CFDataGetLength(iccData)));
    const QColorSpace result = QColorSpace::fromIccProfile(data);
    CFRelease(iccData);
    return result;
}

template <typename Fill>
static IOSurfaceRef makeBGRASurface(QSize output, CGColorSpaceRef space, Fill fill)
{
    auto buffer = IOSurfaceCreate((CFDictionaryRef) @{
        (id)kIOSurfaceWidth : @(output.width()),
        (id)kIOSurfaceHeight : @(output.height()),
        (id)kIOSurfaceBytesPerElement : @4,
        (id)kIOSurfacePixelFormat : @(kCVPixelFormatType_32BGRA)
    });
    if (!buffer)
        return nullptr;
    auto cleanup = qScopeGuard([&] { CFRelease(buffer); });
    const auto profile = CGColorSpaceCopyPropertyList(space);
    if (!profile)
        return nullptr;
    IOSurfaceSetValue(buffer, kIOSurfaceColorSpace, profile);
    CFRelease(profile);
    if (IOSurfaceLock(buffer, 0, nullptr) != kIOReturnSuccess)
        return nullptr;
    auto *base = static_cast<uchar *>(IOSurfaceGetBaseAddress(buffer));
    const size_t stride = IOSurfaceGetBytesPerRow(buffer);
    if (!base || stride < size_t(output.width()) * 4) {
        IOSurfaceUnlock(buffer, 0, nullptr);
        return nullptr;
    }
    const bool filled = fill(base, stride);
    if (IOSurfaceUnlock(buffer, 0, nullptr) != kIOReturnSuccess || !filled)
        return nullptr;
    cleanup.dismiss();
    return buffer;
}

IOSurfaceRef copyBGRASurface(CGImageRef image, QSize output)
{
    auto space = CGImageGetColorSpace(image);
    if (!space || output.isEmpty() || CGColorSpaceGetModel(space) != kCGColorSpaceModelRGB)
        return nullptr;
    // Draw either an exact tile or a reduced view of the decoded image
    // directly into display storage, without a full-frame intermediate.
    return makeBGRASurface(output, space, [&](uchar *base, size_t stride) {
        auto context =
                CGBitmapContextCreate(base, output.width(), output.height(), 8, stride, space,
                                      kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
        if (!context)
            return false;
        CGContextSetBlendMode(context, kCGBlendModeCopy);
        const bool exact = size_t(output.width()) == CGImageGetWidth(image)
                && size_t(output.height()) == CGImageGetHeight(image);
        CGContextSetInterpolationQuality(context,
                                         exact ? kCGInterpolationNone : kCGInterpolationHigh);
        CGContextDrawImage(context, CGRectMake(0, 0, output.width(), output.height()), image);
        CGContextRelease(context);
        return true;
    });
}

IOSurfaceRef copyBGRASurface(const QImage &image, const QRect &data, CGColorSpaceRef space,
                             QSize reduced)
{
    if (!space || data.isEmpty() || !image.rect().contains(data)
        || (image.format() != QImage::Format_RGB32
            && image.format() != QImage::Format_ARGB32_Premultiplied))
        return nullptr;

    const QSize output = reduced.isEmpty() ? data.size() : reduced;
    if (output.width() > data.width() || output.height() > data.height())
        return nullptr;
    return makeBGRASurface(output, space, [&](uchar *base, size_t stride) {
        const auto *first = image.constScanLine(data.y()) + qsizetype(data.x()) * 4;
        vImage_Error status = kvImageNoError;
        if (output == data.size()) {
            for (int y = 0; y < data.height(); ++y)
                std::memcpy(base + y * stride, first + y * image.bytesPerLine(),
                            size_t(data.width()) * 4);
        } else {
            // Each component is filtered independently, so BGRA order is preserved.
            vImage_Buffer src{ const_cast<uchar *>(first), size_t(data.height()),
                               size_t(data.width()), size_t(image.bytesPerLine()) };
            vImage_Buffer dst{ base, size_t(output.height()), size_t(output.width()), stride };
            status = vImageScale_ARGB8888(&src, &dst, nullptr, kvImageNoFlags);
        }
        return status == kvImageNoError;
    });
}

QImage imageFromCGImage(CGImageRef cgImage, const int largestDimension, const bool interpolate)
{
    if (!cgImage)
        return { };

    const size_t sourceWidth = CGImageGetWidth(cgImage);
    const size_t sourceHeight = CGImageGetHeight(cgImage);
    if (sourceWidth == 0 || sourceHeight == 0)
        return { };
    const double boundedScale = largestDimension > 0
            ? std::min(1.0,
                       static_cast<double>(largestDimension) / std::max(sourceWidth, sourceHeight))
            : 1.0;
    const size_t width =
            std::max<size_t>(1, static_cast<size_t>(std::lround(sourceWidth * boundedScale)));
    const size_t height =
            std::max<size_t>(1, static_cast<size_t>(std::lround(sourceHeight * boundedScale)));
    QImage image(static_cast<int>(width), static_cast<int>(height),
                 QImage::Format_RGBA8888_Premultiplied);
    if (image.isNull())
        return { };

    CGColorSpaceRef colorSpace = CGImageGetColorSpace(cgImage);
    const bool canPreserveSourceSpace = colorSpace
            && CGColorSpaceGetModel(colorSpace) == kCGColorSpaceModelRGB
            && !CGColorSpaceUsesExtendedRange(colorSpace) && !CGColorSpaceIsHDR(colorSpace);
    colorSpace =
            canPreserveSourceSpace ? CGColorSpaceRetain(colorSpace) : colorSyncSrgbColorSpace();
    CGContextRef context =
            CGBitmapContextCreate(image.bits(), width, height, 8, image.bytesPerLine(), colorSpace,
                                  kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    if (!context) {
        CGColorSpaceRelease(colorSpace);
        return { };
    }

    // QImage allocates uninitialized pixels. Source-over would blend partial
    // alpha against those bytes instead of copying the decoded source.
    CGContextSetBlendMode(context, kCGBlendModeCopy);
    CGContextSetInterpolationQuality(context,
                                     interpolate ? kCGInterpolationHigh : kCGInterpolationNone);
    CGContextDrawImage(context,
                       CGRectMake(0, 0, static_cast<CGFloat>(width), static_cast<CGFloat>(height)),
                       cgImage);
    CGContextRelease(context);
    const QColorSpace qColorSpace = qColorSpaceFromCGColorSpace(colorSpace);
    CGColorSpaceRelease(colorSpace);
    if (qColorSpace.isValid())
        image.setColorSpace(qColorSpace);
    return image;
}

bool maximumCIImageRGBComponent(CIImage *source, CIContext *context, CGColorSpaceRef colorSpace,
                                float &maximum)
{
    if (!source || !context || !colorSpace || CGRectIsEmpty(source.extent))
        return false;

    CIFilter *areaMaximum = [CIFilter filterWithName:@"CIAreaMaximum"];
    [areaMaximum setValue:source forKey:kCIInputImageKey];
    [areaMaximum setValue:[CIVector vectorWithCGRect:source.extent] forKey:kCIInputExtentKey];
    CIImage *reduced = areaMaximum.outputImage;
    if (!reduced)
        return false;

    float pixel[4]{ 0.0F, 0.0F, 0.0F, 0.0F };
    [context render:reduced
              toBitmap:pixel
              rowBytes:sizeof(pixel)
                bounds:CGRectMake(0, 0, 1, 1)
                format:kCIFormatRGBAf
            colorSpace:colorSpace];
    maximum = std::max({ pixel[0], pixel[1], pixel[2] });
    return std::isfinite(maximum);
}

QString colorSpaceName(CGColorSpaceRef colorSpace)
{
    if (!colorSpace)
        return QStringLiteral("unspecified");
    return QStringFromCFString(CGColorSpaceGetName(colorSpace));
}

CIImage *toneMapHeadroom(CIImage *image, const float sourceHeadroom, const float targetHeadroom)
{
    if (!image || sourceHeadroom <= targetHeadroom)
        return image;
    CIFilter *filter = [CIFilter filterWithName:@"CIToneMapHeadroom"];
    [filter setValue:image forKey:kCIInputImageKey];
    [filter setValue:@(sourceHeadroom) forKey:@"inputSourceHeadroom"];
    [filter setValue:@(targetHeadroom) forKey:@"inputTargetHeadroom"];
    return filter.outputImage;
}

} // namespace CocoaImageInternal

QRect QVCocoaFunctions::coreImageTileRect(const QRect &topLeftPixelRect, const int sourceHeight)
{
    if (!topLeftPixelRect.isValid() || sourceHeight <= 0 || topLeftPixelRect.top() < 0
        || topLeftPixelRect.bottom() >= sourceHeight)
        return { };

    return QRect(topLeftPixelRect.x(),
                 sourceHeight - topLeftPixelRect.y() - topLeftPixelRect.height(),
                 topLeftPixelRect.width(), topLeftPixelRect.height());
}
