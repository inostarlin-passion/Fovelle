#include "cocoaimagedecoder.h"
#include "cocoaimagerendering_p.h"
#include "cocoaimageutils_p.h"
#include "axrpreview.h"
#include "tiffreader_p.h"
#include "rawpreview.h"
#include "cocoahdr.h"
#include "asyncwork.h"
#include "imagedecoding.h"
#include "qvpngthumbnail.h"
#include "fileversion.h"
#include "heifsequence_p.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImageReader>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <sys/resource.h>
#include <unistd.h>
#include <webp/decode.h>

#import <Cocoa/Cocoa.h>
#import <ImageIO/ImageIO.h>
#import <Metal/Metal.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

using namespace CocoaImageInternal;

// Owned only by the admission/read pair. No global file cache or cross-thread reader.
struct QvImage::NativeProbe
{
    CGImageSourceRef source = nullptr;
    QVCocoaFunctions::ImageProbe plan;
    QString path;
    int requested = -1;
    int mpoCount = 0, mpoIndex = 0;
    ~NativeProbe()
    {
        if (source)
            CFRelease(source);
    }
};

namespace {
constexpr int RawHeadroomProbeLargestDimension = 1024;

bool isRawImageType(CFStringRef typeIdentifier)
{
    if (!typeIdentifier)
        return false;
    UTType *type = [UTType typeWithIdentifier:(NSString *)typeIdentifier];
    return type && [type conformsToType:UTTypeRAWImage];
}

bool isImageType(CFStringRef typeIdentifier)
{
    if (!typeIdentifier)
        return false;
    UTType *type = [UTType typeWithIdentifier:(NSString *)typeIdentifier];
    return type && [type conformsToType:UTTypeImage];
}

QList<QByteArray> typeTags(CFStringRef typeIdentifier, NSString *tagClass)
{
    QList<QByteArray> tags;
    if (!typeIdentifier)
        return tags;

    UTType *type = [UTType typeWithIdentifier:(NSString *)typeIdentifier];
    NSArray<NSString *> *allTags = type.tags[tagClass];
    if (!type || !allTags)
        return tags;

    for (NSString *tag in allTags) {
        const QByteArray normalized = normalizedExtension(QByteArray(tag.UTF8String));
        if (!normalized.isEmpty() && !tags.contains(normalized))
            tags.append(normalized);
    }
    return tags;
}

QList<CFStringRef> imageIOTypeIdentifiers()
{
    QList<CFStringRef> typeIdentifiers;
    CFArrayRef identifiers = CGImageSourceCopyTypeIdentifiers();
    if (!identifiers)
        return typeIdentifiers;

    const CFIndex count = CFArrayGetCount(identifiers);
    for (CFIndex index = 0; index < count; ++index) {
        const auto identifier =
                static_cast<CFStringRef>(CFArrayGetValueAtIndex(identifiers, index));
        if (isImageType(identifier))
            typeIdentifiers.append(static_cast<CFStringRef>(CFRetain(identifier)));
    }

    CFRelease(identifiers);
    return typeIdentifiers;
}

QString sourceCameraModel(CGImageSourceRef source)
{
    CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr);
    if (!properties)
        return { };
    QString model;
    const CFTypeRef tiff = CFDictionaryGetValue(properties, kCGImagePropertyTIFFDictionary);
    if (tiff && CFGetTypeID(tiff) == CFDictionaryGetTypeID()) {
        const CFTypeRef value =
                CFDictionaryGetValue(static_cast<CFDictionaryRef>(tiff), kCGImagePropertyTIFFModel);
        if (value && CFGetTypeID(value) == CFStringGetTypeID())
            model = QStringFromCFString(static_cast<CFStringRef>(value)).trimmed();
    }
    CFRelease(properties);
    return model;
}

QSize sourcePixelSize(CGImageSourceRef source, size_t index = 0)
{
    int width = -1;
    int height = -1;
    CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, index, nullptr);
    if (properties) {
        if (const auto widthNumber = static_cast<CFNumberRef>(
                    CFDictionaryGetValue(properties, kCGImagePropertyPixelWidth)))
            CFNumberGetValue(widthNumber, kCFNumberIntType, &width);
        if (const auto heightNumber = static_cast<CFNumberRef>(
                    CFDictionaryGetValue(properties, kCGImagePropertyPixelHeight)))
            CFNumberGetValue(heightNumber, kCFNumberIntType, &height);
        CFRelease(properties);
    }

    return QSize(width, height);
}

bool sourceHasAlpha(CGImageSourceRef source, size_t index = 0)
{
    bool hasAlpha = false;
    CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, index, nullptr);
    if (!properties)
        return false;

    const CFTypeRef value = CFDictionaryGetValue(properties, kCGImagePropertyHasAlpha);
    if (value && CFGetTypeID(value) == CFBooleanGetTypeID())
        hasAlpha = CFBooleanGetValue(static_cast<CFBooleanRef>(value));
    else if (value && CFGetTypeID(value) == CFNumberGetTypeID()) {
        int numericValue = 0;
        if (CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberIntType, &numericValue))
            hasAlpha = numericValue != 0;
    }
    CFRelease(properties);
    return hasAlpha;
}

QSize orientedPixelSize(const QSize &size, const CGImagePropertyOrientation orientation)
{
    if (orientation >= kCGImagePropertyOrientationLeftMirrored
        && orientation <= kCGImagePropertyOrientationLeft) {
        return size.transposed();
    }
    return size;
}

int sourceMaxPixelSize(CGImageSourceRef source, size_t index = 0)
{
    const QSize size = sourcePixelSize(source, index);
    const int maxDimension = std::max(size.width(), size.height());
    return maxDimension > 0 ? maxDimension : std::numeric_limits<int>::max();
}

CGImagePropertyOrientation sourceOrientation(CGImageSourceRef source, size_t index = 0)
{
    CGImagePropertyOrientation orientation = kCGImagePropertyOrientationUp;
    CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, index, nullptr);
    if (!properties)
        return orientation;

    const CFTypeRef rawOrientation = CFDictionaryGetValue(properties, kCGImagePropertyOrientation);
    if (rawOrientation && CFGetTypeID(rawOrientation) == CFNumberGetTypeID()) {
        int value = static_cast<int>(orientation);
        if (CFNumberGetValue(static_cast<CFNumberRef>(rawOrientation), kCFNumberIntType, &value)
            && value >= 1 && value <= 8)
            orientation = static_cast<CGImagePropertyOrientation>(value);
    }

    CFRelease(properties);
    return orientation;
}

bool numberFromDictionary(CFDictionaryRef dictionary, CFStringRef key, double &value)
{
    if (!dictionary)
        return false;

    const CFTypeRef rawValue = CFDictionaryGetValue(dictionary, key);
    if (!rawValue || CFGetTypeID(rawValue) != CFNumberGetTypeID())
        return false;

    return CFNumberGetValue(static_cast<CFNumberRef>(rawValue), kCFNumberDoubleType, &value);
}

QvColor::FileProperties sourceFileProperties(CGImageSourceRef source, size_t index, size_t count,
                                             CFStringRef type)
{
    QvColor::FileProperties result;
    if (type) {
        UTType *format = [UTType typeWithIdentifier:(NSString *)type];
        result.format =
                QStringFromCFString((CFStringRef)format.preferredFilenameExtension).toUpper();
        if (result.format == "JPG")
            result.format = QStringLiteral("JPEG");
        if (result.format == "TIF")
            result.format = QStringLiteral("TIFF");
    }
    result.frames = count <= size_t(std::numeric_limits<int>::max()) ? int(count) : 0;
    const auto properties = CGImageSourceCopyPropertiesAtIndex(source, index, nullptr);
    if (!properties)
        return result;
    const auto release = qScopeGuard([properties] { CFRelease(properties); });
    NSDictionary *props = (NSDictionary *)properties;
    const auto dictionary = [](id value) -> NSDictionary * {
        return [value isKindOfClass:[NSDictionary class]] ? value : nil;
    };
    const auto number = [](id value) -> std::optional<double> {
        if (![value isKindOfClass:[NSNumber class]])
            return std::nullopt;
        const double numeric = [value doubleValue];
        return std::isfinite(numeric) ? std::optional(numeric) : std::nullopt;
    };
    const auto text = [](id value) {
        return [value isKindOfClass:[NSString class]]
                ? QStringFromCFString((CFStringRef)value).trimmed()
                : QString();
    };
    const auto depth = number(props[(id)kCGImagePropertyDepth]).value_or(0);
    if (depth > 0 && depth <= 128)
        result.depth = int(depth);
    const auto orientation = number(props[(id)kCGImagePropertyOrientation]).value_or(0);
    if (orientation >= 1 && orientation <= 8)
        result.orientation = int(orientation);
    result.colorModel = text(props[(id)kCGImagePropertyColorModel]);
    if (const auto alpha = number(props[(id)kCGImagePropertyHasAlpha]))
        result.alpha = *alpha != 0;
    else if (type && CFEqual(type, CFSTR("public.jpeg")))
        result.alpha = false;
    result.dpiX = number(props[(id)kCGImagePropertyDPIWidth]);
    result.dpiY = number(props[(id)kCGImagePropertyDPIHeight]);

    NSDictionary *exif = dictionary(props[(id)kCGImagePropertyExifDictionary]);
    result.dateTaken = text(exif[(id)kCGImagePropertyExifDateTimeOriginal]);
    result.lensModel = text(exif[(id)kCGImagePropertyExifLensModel]);
    if (result.lensModel.isEmpty())
        result.lensModel = text(dictionary(props[(id)kCGImagePropertyExifAuxDictionary])[(
                id)kCGImagePropertyExifAuxLensModel]);
    result.focalLength = number(exif[(id)kCGImagePropertyExifFocalLength]);
    result.equivalentFocalLength = number(exif[(id)kCGImagePropertyExifFocalLenIn35mmFilm]);
    result.aperture = number(exif[(id)kCGImagePropertyExifFNumber]);
    result.exposureTime = number(exif[(id)kCGImagePropertyExifExposureTime]);
    result.exposureBias = number(exif[(id)kCGImagePropertyExifExposureBiasValue]);
    id iso = exif[(id)kCGImagePropertyExifISOSpeedRatings];
    if ([iso isKindOfClass:[NSArray class]])
        iso = [iso firstObject];
    result.iso = number(iso);
    if (!result.iso)
        result.iso = number(exif[(id)kCGImagePropertyExifISOSpeed]);
    const auto flash = number(exif[(id)kCGImagePropertyExifFlash]);
    if (flash && *flash >= 0 && *flash <= 255)
        result.flash = (int(*flash) & 1) != 0;

    const auto compression = number(dictionary(
            props[(id)kCGImagePropertyTIFFDictionary])[(id)kCGImagePropertyTIFFCompression]);
    if (type && CFEqual(type, CFSTR("public.tiff")) && compression) {
        if (*compression == 5)
            result.compression = QStringLiteral("LZW");
        else if (*compression == 6 || *compression == 7)
            result.compression = QStringLiteral("JPEG");
        else if (*compression == 8 || *compression == 32946)
            result.compression = QStringLiteral("Deflate");
        else if (*compression == 32773)
            result.compression = QStringLiteral("PackBits");
    }
    if (count > 1 && type) {
        struct AnimationKeys
        {
            CFStringRef container, frames, exact, fallback;
        };
        const AnimationKeys animation = CFEqual(type, CFSTR("com.compuserve.gif"))
                ? AnimationKeys{ kCGImagePropertyGIFDictionary, kCGImagePropertyGIFFrameInfoArray,
                                 kCGImagePropertyGIFUnclampedDelayTime,
                                 kCGImagePropertyGIFDelayTime }
                : CFEqual(type, CFSTR("public.png"))
                ? AnimationKeys{ kCGImagePropertyPNGDictionary, kCGImagePropertyAPNGFrameInfoArray,
                                 kCGImagePropertyAPNGUnclampedDelayTime,
                                 kCGImagePropertyAPNGDelayTime }
                : CFEqual(type, CFSTR("org.webmproject.webp"))
                ? AnimationKeys{ kCGImagePropertyWebPDictionary, kCGImagePropertyWebPFrameInfoArray,
                                 kCGImagePropertyWebPUnclampedDelayTime,
                                 kCGImagePropertyWebPDelayTime }
                : AnimationKeys{ };
        if (animation.container) {
            const auto common = CGImageSourceCopyProperties(source, nullptr);
            if (common) {
                NSDictionary *container =
                        dictionary(((NSDictionary *)common)[(id)animation.container]);
                id frames = container[(id)animation.frames];
                if ([frames isKindOfClass:[NSArray class]] && [frames count] == count) {
                    double duration = 0;
                    bool complete = true;
                    for (id entry in frames) {
                        NSDictionary *frame = dictionary(entry);
                        auto delay = number(frame[(id)animation.exact]);
                        if (!delay)
                            delay = number(frame[(id)animation.fallback]);
                        if (!delay || *delay < 0) {
                            complete = false;
                            break;
                        }
                        duration += *delay;
                    }
                    if (complete && std::isfinite(duration))
                        result.duration = duration;
                }
                CFRelease(common);
            }
        }
    }
    return result;
}

CFDictionaryRef animationProperties(CGImageSourceRef source, CFStringRef key, int frameNumber)
{
    CFDictionaryRef properties = frameNumber < 0
            ? CGImageSourceCopyProperties(source, nullptr)
            : CGImageSourceCopyPropertiesAtIndex(source, size_t(frameNumber), nullptr);
    if (!properties)
        return nullptr;

    const CFTypeRef animation = CFDictionaryGetValue(properties, key);
    if (!animation || CFGetTypeID(animation) != CFDictionaryGetTypeID()) {
        CFRelease(properties);
        return nullptr;
    }

    CFRetain(animation);
    CFRelease(properties);
    return static_cast<CFDictionaryRef>(animation);
}

QImage imageFromCIImage(CIImage *image, CIContext *context, CGColorSpaceRef outputColorSpace,
                        int largestDimension)
{
    if (!image || !context || !outputColorSpace)
        return { };

    CGRect extent = image.extent;
    if (CGRectIsEmpty(extent) || !std::isfinite(extent.origin.x) || !std::isfinite(extent.origin.y)
        || !std::isfinite(extent.size.width) || !std::isfinite(extent.size.height))
        return { };

    const CGFloat maxDimension = std::max(CGRectGetWidth(extent), CGRectGetHeight(extent));
    if (largestDimension > 0 && maxDimension > largestDimension) {
        const CGFloat scale = static_cast<CGFloat>(largestDimension) / maxDimension;
        image = [image imageByApplyingTransform:CGAffineTransformMakeScale(scale, scale)];
        extent = image.extent;
    }

    CGImageRef cgImage = [context createCGImage:image
                                       fromRect:extent
                                         format:kCIFormatRGBA8
                                     colorSpace:outputColorSpace];
    if (!cgImage)
        return { };

    QImage result = imageFromCGImage(cgImage);
    CGImageRelease(cgImage);
    return result;
}

CFMutableDictionaryRef thumbnailOptions(CGImageSourceRef source, const int largestDimension,
                                        const bool decodeToHDR, size_t index = 0)
{
    const int sourceDimension = sourceMaxPixelSize(source, index);
    const int maxDimension =
            largestDimension > 0 ? std::min(sourceDimension, largestDimension) : sourceDimension;
    CFNumberRef maxPixelSizeNumber =
            CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &maxDimension);
    if (!maxPixelSizeNumber)
        return nullptr;

    CFMutableDictionaryRef options =
            CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                      &kCFTypeDictionaryValueCallBacks);
    if (options) {
        CFDictionarySetValue(options, kCGImageSourceCreateThumbnailFromImageAlways, kCFBooleanTrue);
        // ASTC has no EXIF orientation field. Image I/O's decoded rows already
        // match the file, but its synthesized orientation flips the thumbnail.
        const auto type = CGImageSourceGetType(source);
        const bool transform = !type || !CFEqual(type, CFSTR("org.khronos.astc"));
        CFDictionarySetValue(options, kCGImageSourceCreateThumbnailWithTransform,
                             transform ? kCFBooleanTrue : kCFBooleanFalse);
        CFDictionarySetValue(options, kCGImageSourceThumbnailMaxPixelSize, maxPixelSizeNumber);
        if (@available(macOS 14.0, *)) {
            CFDictionarySetValue(options, kCGImageSourceDecodeRequest,
                                 decodeToHDR ? kCGImageSourceDecodeToHDR
                                             : kCGImageSourceDecodeToSDR);
        }
    }
    CFRelease(maxPixelSizeNumber);
    return options;
}

CFMutableDictionaryRef embeddedThumbnailOptions(CGImageSourceRef source, const int largestDimension)
{
    CFMutableDictionaryRef options = thumbnailOptions(source, largestDimension, false);
    if (!options)
        return nullptr;

    // A RAW file commonly carries a camera-rendered JPEG preview. Prefer that
    // representation for the cold-open compatibility proxy; forcing a new
    // thumbnail from the sensor data defeats the purpose of showing a proxy
    // while the source-sized native graph is prepared.
    CFDictionaryRemoveValue(options, kCGImageSourceCreateThumbnailFromImageAlways);
    CFDictionarySetValue(options, kCGImageSourceCreateThumbnailFromImageIfAbsent, kCFBooleanTrue);
    // Do not ask Image I/O to apply the orientation to an embedded preview.
    // Some RAW containers carry a preview in a different physical orientation
    // from the sensor image. Apply the source EXIF transform explicitly after
    // the preview has been selected so its coordinate space is deterministic.
    CFDictionarySetValue(options, kCGImageSourceCreateThumbnailWithTransform, kCFBooleanFalse);
    return options;
}

bool hasAuxiliaryImage(CGImageSourceRef source, CFStringRef auxiliaryType, QSize *size = nullptr)
{
    CFDictionaryRef auxiliary = CGImageSourceCopyAuxiliaryDataInfoAtIndex(source, 0, auxiliaryType);
    if (!auxiliary)
        return false;
    if (size) {
        const auto metadata = (__bridge NSDictionary *)auxiliary;
        id description = metadata[(id)kCGImageAuxiliaryDataInfoDataDescription];
        if ([description isKindOfClass:[NSDictionary class]]) {
            id width = description[@"Width"];
            id height = description[@"Height"];
            if ([width isKindOfClass:[NSNumber class]] && [height isKindOfClass:[NSNumber class]] &&
                [width longLongValue] > 0 &&
                [width longLongValue] <= std::numeric_limits<int>::max() &&
                [height longLongValue] > 0 &&
                [height longLongValue] <= std::numeric_limits<int>::max())
                *size = QSize([width intValue], [height intValue]);
        }
    }
    CFRelease(auxiliary);
    return true;
}

float ciImageContentHeadroom(CIImage *image)
{
    if (@available(macOS 15.0, *))
        return image ? image.contentHeadroom : 0.0F;
    return 0.0F;
}

QString transferFunctionName(CGColorSpaceRef colorSpace, const bool hasGainMap)
{
    if (colorSpace) {
        if (CGColorSpaceIsPQBased(colorSpace))
            return QStringLiteral("PQ");
        if (CGColorSpaceIsHLGBased(colorSpace))
            return QStringLiteral("HLG");
        if (CGColorSpaceUsesExtendedRange(colorSpace))
            return QStringLiteral("extended-linear");
    }
    return hasGainMap ? QStringLiteral("gain-map") : QStringLiteral("ICC/SDR");
}

// macOS 14 removed every system PostScript/EPS conversion path. An embedded
// EPS TIFF/EPSI image is only a low-resolution placement preview and is not the
// document artwork; treating it as the image both loses vector detail and can
// expose decoder-specific TIFF errors. Convert the PostScript program with a
// bounded Ghostscript child process into a high-level PDF document. Render the
// initial fallback from that same PDF, while retaining the PDF drawing commands
// as the authoritative source used by the viewport at every zoom level.
constexpr quint32 DosEPSMagic = 0xC6D3D0C5;
constexpr int EPSRendererStartTimeoutMs = 5000;
constexpr int EPSRendererTimeoutMs = 30000;
constexpr qsizetype MaxEPSRendererDiagnosticBytes = 64 * 1024;
constexpr quint64 MaxEPSRenderedPixels = 64ULL * 1024ULL * 1024ULL;
constexpr quint64 MaxEPSIntermediatePDFBytes = 256ULL * 1024ULL * 1024ULL;
constexpr int EPSFallbackLargestDimension = 2048;
constexpr int MaxEPSRenderCacheEntries = 8;
constexpr qsizetype MaxEPSRenderCacheBytes = 64LL * 1024LL * 1024LL;

struct EPSReadResult
{
    bool recognized{ false };
    QImage image;
    Qv::VectorImageData vectorImage;
    QSize intrinsicSize;
    QString errorString;
};

struct EPSRenderCacheKey
{
    QString absolutePath;
    QByteArray sourceVersion;
    int renderLargestDimension{ 0 };
    QString rendererPath;
    QByteArray rendererVersion;

    bool operator==(const EPSRenderCacheKey &other) const
    {
        return absolutePath == other.absolutePath && sourceVersion == other.sourceVersion
                && renderLargestDimension == other.renderLargestDimension
                && rendererPath == other.rendererPath && rendererVersion == other.rendererVersion;
    }
};

struct EPSRenderCacheEntry
{
    EPSRenderCacheKey key;
    QImage image;
    Qv::VectorImageData vectorImage;
    QSize intrinsicSize;
    quint64 lastUse{ 0 };
    QvImage::ResourceReservation resources;
};

std::mutex epsRenderCacheMutex;
QVector<EPSRenderCacheEntry> epsRenderCache;
quint64 epsRenderCacheUseSerial{ 0 };

qsizetype epsRenderCacheEntryBytes(const EPSRenderCacheEntry &entry)
{
    return entry.vectorImage.encodedData.size() + entry.image.sizeInBytes();
}

bool lookupEPSRenderCache(const EPSRenderCacheKey &key, EPSReadResult &result)
{
    const std::lock_guard<std::mutex> lock(epsRenderCacheMutex);
    if (QvImage::underMemoryPressure())
        epsRenderCache.clear();
    for (EPSRenderCacheEntry &entry : epsRenderCache) {
        if (!(entry.key == key))
            continue;
        entry.lastUse = ++epsRenderCacheUseSerial;
        result.recognized = true;
        result.image = entry.image;
        result.vectorImage = entry.vectorImage;
        result.intrinsicSize = entry.intrinsicSize;
        if (qEnvironmentVariableIsSet("FOVELLE_EPS_RENDER_LOG"))
            qInfo().noquote() << "FOVELLE_EPS_RENDER cache=hit" << key.absolutePath;
        return true;
    }
    return false;
}

void storeEPSRenderCache(const EPSRenderCacheKey &key, const EPSReadResult &result)
{
    if (!result.vectorImage.isValid() || result.image.isNull())
        return;

    EPSRenderCacheEntry candidate;
    candidate.key = key;
    candidate.image = result.image;
    candidate.vectorImage = result.vectorImage;
    candidate.intrinsicSize = result.intrinsicSize;
    candidate.lastUse = 0;
    const auto bytes = epsRenderCacheEntryBytes(candidate);
    if (bytes > MaxEPSRenderCacheBytes)
        return;
    candidate.resources = QvImage::reserveResources(quint64(bytes), false);
    if (!candidate.resources)
        return;

    const std::lock_guard<std::mutex> lock(epsRenderCacheMutex);
    candidate.lastUse = ++epsRenderCacheUseSerial;
    for (EPSRenderCacheEntry &entry : epsRenderCache) {
        if (entry.key == key) {
            entry = std::move(candidate);
            return;
        }
    }
    epsRenderCache.append(std::move(candidate));
    while (epsRenderCache.size() > MaxEPSRenderCacheEntries) {
        int oldestIndex = 0;
        for (int index = 1; index < epsRenderCache.size(); ++index) {
            if (epsRenderCache.at(index).lastUse < epsRenderCache.at(oldestIndex).lastUse) {
                oldestIndex = index;
            }
        }
        epsRenderCache.removeAt(oldestIndex);
    }

    qsizetype totalBytes = 0;
    for (const EPSRenderCacheEntry &entry : epsRenderCache)
        totalBytes += epsRenderCacheEntryBytes(entry);
    while (epsRenderCache.size() > 1 && totalBytes > MaxEPSRenderCacheBytes) {
        int oldestIndex = 0;
        for (int index = 1; index < epsRenderCache.size(); ++index) {
            if (epsRenderCache.at(index).lastUse < epsRenderCache.at(oldestIndex).lastUse) {
                oldestIndex = index;
            }
        }
        totalBytes -= epsRenderCacheEntryBytes(epsRenderCache.at(oldestIndex));
        epsRenderCache.removeAt(oldestIndex);
    }
}

bool readLittleEndianUInt32(const QByteArray &data, const int offset, quint32 &value)
{
    if (offset < 0 || data.size() < offset + 4)
        return false;

    value = static_cast<quint32>(static_cast<unsigned char>(data.at(offset)))
            | (static_cast<quint32>(static_cast<unsigned char>(data.at(offset + 1))) << 8)
            | (static_cast<quint32>(static_cast<unsigned char>(data.at(offset + 2))) << 16)
            | (static_cast<quint32>(static_cast<unsigned char>(data.at(offset + 3))) << 24);
    return true;
}

bool isEPSFilename(const QString &filePath)
{
    const QString suffix = QFileInfo(filePath).suffix().toLower();
    return suffix == QStringLiteral("eps") || suffix == QStringLiteral("epsf")
            || suffix == QStringLiteral("epsi");
}

bool isDosEPSHeader(const QByteArray &data)
{
    quint32 magic = 0;
    return readLittleEndianUInt32(data, 0, magic) && magic == DosEPSMagic;
}

bool isAsciiEPSHeader(const QByteArray &data)
{
    if (!data.startsWith("%!PS-Adobe"))
        return false;

    const qsizetype headerEnd = data.indexOf('\n');
    const QByteArray header = headerEnd >= 0 ? data.left(headerEnd) : data;
    return header.contains("EPSF");
}

QString ghostscriptExecutable()
{
    const QString configured = QString::fromLocal8Bit(qgetenv("FOVELLE_GHOSTSCRIPT"));
    if (!configured.isEmpty())
        return QFileInfo(configured).isExecutable() ? configured : QString();

    const QString applicationDirectory = QCoreApplication::applicationDirPath();
    const QStringList bundledPaths{
        QDir(applicationDirectory).filePath("../Resources/ghostscript/bin/gs"),
        QDir(applicationDirectory).filePath("../Resources/Ghostscript/bin/gs"),
        QDir(applicationDirectory).filePath("../Resources/ghostscript/gs")
    };
    for (const QString &path : bundledPaths) {
        if (QFileInfo(path).isExecutable())
            return QFileInfo(path).absoluteFilePath();
    }

    const QString fromPath = QStandardPaths::findExecutable(QStringLiteral("gs"));
    if (!fromPath.isEmpty())
        return fromPath;

    static const QStringList standardPaths{ QStringLiteral("/opt/homebrew/bin/gs"),
                                            QStringLiteral("/usr/local/bin/gs"),
                                            QStringLiteral("/opt/local/bin/gs"),
                                            QStringLiteral("/opt/sw/bin/gs"),
                                            QStringLiteral("/Library/TeX/texbin/gs") };
    for (const QString &path : standardPaths) {
        if (QFileInfo(path).isExecutable())
            return path;
    }
    return { };
}

void limitEPSOutputFile()
{
    // This runs between fork and exec: only async-signal-safe system calls.
    struct rlimit inherited;
    if (::getrlimit(RLIMIT_FSIZE, &inherited) != 0)
        ::_exit(126);
    const rlim_t maximum = static_cast<rlim_t>(MaxEPSIntermediatePDFBytes);
    const rlim_t cap =
            inherited.rlim_max == RLIM_INFINITY ? maximum : std::min(maximum, inherited.rlim_max);
    const struct rlimit limited{ cap, cap };
    if (::setrlimit(RLIMIT_FSIZE, &limited) != 0)
        ::_exit(126);
}

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
class EPSProcess final : public QProcess
{
protected:
    void setupChildProcess() override { limitEPSOutputFile(); }
};
#endif

bool convertEPSToPDF(const QString &filePath, const QString &pdfPath, QString &errorString)
{
    const QString executable = ghostscriptExecutable();
    if (executable.isEmpty()) {
        errorString = QStringLiteral("EPS rendering requires Ghostscript; the bundled runtime is "
                                     "unavailable or FOVELLE_GHOSTSCRIPT is invalid");
        return false;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QProcess process;
    process.setChildProcessModifier(limitEPSOutputFile);
#else
    EPSProcess process;
#endif
    process.setReadChannel(QProcess::StandardError);
    QByteArray diagnostic;
    bool diagnosticExceeded = false;
    const auto consumeDiagnostic = [&] {
        while (!diagnosticExceeded && process.bytesAvailable() > 0) {
            const auto remaining = MaxEPSRendererDiagnosticBytes - diagnostic.size();
            const auto chunk = process.read(qMin<qint64>(4096, remaining + 1));
            if (chunk.isEmpty())
                break;
            diagnostic.append(chunk.constData(), qMin<qsizetype>(chunk.size(), remaining));
            if (chunk.size() > remaining) {
                diagnosticExceeded = true;
                process.kill();
            }
        }
    };
    QObject::connect(&process, &QProcess::readyReadStandardError, &process, consumeDiagnostic,
                     Qt::DirectConnection);
    process.setProgram(executable);
    process.setArguments(
            { QStringLiteral("-q"), QStringLiteral("-dSAFER"), QStringLiteral("-dBATCH"),
              QStringLiteral("-dNOPAUSE"), QStringLiteral("-dEPSCrop"),
              QStringLiteral("-dAutoRotatePages=/None"), QStringLiteral("-dALLOWPSTRANSPARENCY"),
              QStringLiteral("-sDEVICE=pdfwrite"), QStringLiteral("-dCompatibilityLevel=1.7"),
              QStringLiteral("-sOutputFile=") + pdfPath, QStringLiteral("-f"), filePath });
    process.setWorkingDirectory(QFileInfo(pdfPath).absolutePath());
    const QFileInfo executableInfo(executable);
    const QString executablePath = executableInfo.absoluteFilePath();
    if (executablePath.contains(QStringLiteral("/Contents/Resources/ghostscript/"))) {
        QDir runtimeRoot(executableInfo.absolutePath());
        runtimeRoot.cdUp();
        const QDir shareRoot(runtimeRoot.filePath("share/ghostscript"));
        QDir versionRoot(shareRoot);
        if (!versionRoot.exists(QStringLiteral("Resource/Init"))) {
            const QStringList versions =
                    shareRoot.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            for (const QString &version : versions) {
                QDir candidate(shareRoot.filePath(version));
                if (candidate.exists(QStringLiteral("Resource/Init"))) {
                    versionRoot = candidate;
                    break;
                }
            }
        }
        if (versionRoot.exists(QStringLiteral("Resource/Init"))) {
            QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
            environment.insert("GS_LIB",
                               QStringList{ versionRoot.filePath("Resource/Init"),
                                            versionRoot.filePath("lib"),
                                            versionRoot.filePath("Resource"),
                                            versionRoot.filePath("iccprofiles") }
                                       .join(QDir::listSeparator()));
            environment.insert("GS_FONTPATH", versionRoot.filePath("fonts"));
            process.setProcessEnvironment(environment);
        }
    }
    process.setStandardOutputFile(QProcess::nullDevice());
    process.start();
    if (!process.waitForStarted(EPSRendererStartTimeoutMs)) {
        errorString =
                QStringLiteral("Ghostscript could not be started: %1").arg(process.errorString());
        return false;
    }
    const qint64 childPid = process.processId();
    QvAsync::registerChild(childPid);
    const auto unregisterChild = qScopeGuard([childPid] { QvAsync::unregisterChild(childPid); });
    QElapsedTimer processTimer;
    processTimer.start();
    while (!process.waitForFinished(50)) {
        consumeDiagnostic();
        if (diagnosticExceeded || QvAsync::isCanceled()
            || processTimer.elapsed() >= EPSRendererTimeoutMs
            || QFileInfo(pdfPath).size() > static_cast<qint64>(MaxEPSIntermediatePDFBytes)) {
            process.kill();
            process.waitForFinished(500);
            errorString = diagnosticExceeded
                    ? QStringLiteral("EPS renderer diagnostic output exceeded the safety limit")
                    : QvAsync::isCanceled() || processTimer.elapsed() >= EPSRendererTimeoutMs
                    ? QStringLiteral("EPS renderer canceled or timed out")
                    : QStringLiteral("Ghostscript EPS rendering exceeded the safety limit");
            return false;
        }
    }

    consumeDiagnostic();
    if (diagnosticExceeded) {
        errorString = QStringLiteral("EPS renderer diagnostic output exceeded the safety limit");
        return false;
    }
    const QString diagnosticText = QString::fromLocal8Bit(diagnostic).simplified();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        errorString = diagnosticText.isEmpty()
                ? QStringLiteral("Ghostscript could not interpret the EPS document")
                : QStringLiteral("Ghostscript could not interpret the EPS document: %1")
                          .arg(diagnosticText);
        return false;
    }

    const QFileInfo pdfInfo(pdfPath);
    if (!pdfInfo.isFile() || pdfInfo.size() <= 0) {
        errorString = QStringLiteral("Ghostscript did not produce an EPS rendering");
        return false;
    }
    if (static_cast<quint64>(pdfInfo.size()) > MaxEPSIntermediatePDFBytes) {
        errorString = QStringLiteral("Ghostscript EPS rendering exceeded the safety limit");
        return false;
    }
    return true;
}

// Keep PDF colors outside P3 until the final display conversion. A 16-bit
// integer P3 buffer still clips Adobe RGB greens despite its higher precision.
QImage::Format pdfRasterFormat()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    return QImage::Format_RGBA32FPx4_Premultiplied;
#else
    return QImage::Format_RGBA64_Premultiplied;
#endif
}
QColorSpace pdfRasterQColorSpace()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    return QColorSpace(QColorSpace::Primaries::DciP3D65, QColorSpace::TransferFunction::Linear);
#else
    return QColorSpace::DisplayP3;
#endif
}
CGColorSpaceRef pdfRasterColorSpace()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    return colorSyncDisplayP3ColorSpace(true);
#else
    return colorSyncDisplayP3ColorSpace(false);
#endif
}
CGBitmapInfo pdfRasterBitmapInfo()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    return static_cast<CGBitmapInfo>(kCGBitmapFloatComponents | kCGImageAlphaPremultipliedLast
                                     | kCGBitmapByteOrder32Host);
#else
    return static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder16Host);
#endif
}
int pdfRasterComponentBits()
{
    return pdfRasterFormat() == QImage::Format_RGBA64_Premultiplied ? 16 : 32;
}

QImage imageFromPDFPage(const QString &pdfPath, const int requestedLargestDimension,
                        QSize &intrinsicSize, QString &errorString)
{
    const QUrl pdfUrl = QUrl::fromLocalFile(pdfPath);
    CGPDFDocumentRef document = CGPDFDocumentCreateWithURL((CFURLRef)pdfUrl.toNSURL());
    if (!document) {
        errorString = QStringLiteral("The Ghostscript EPS rendering is not a valid PDF");
        return { };
    }

    CGPDFPageRef page = CGPDFDocumentGetPage(document, 1);
    if (!page) {
        CGPDFDocumentRelease(document);
        errorString = QStringLiteral("The Ghostscript EPS rendering has no page");
        return { };
    }

    CGPDFBox drawingBox = kCGPDFCropBox;
    CGRect pageBox = CGPDFPageGetBoxRect(page, drawingBox);
    if (CGRectIsEmpty(pageBox)) {
        drawingBox = kCGPDFMediaBox;
        pageBox = CGPDFPageGetBoxRect(page, drawingBox);
    }
    const int rotation = ((CGPDFPageGetRotationAngle(page) % 360) + 360) % 360;
    double logicalWidth = CGRectGetWidth(pageBox);
    double logicalHeight = CGRectGetHeight(pageBox);
    if (rotation == 90 || rotation == 270)
        std::swap(logicalWidth, logicalHeight);
    constexpr double MaximumLogicalDimension = static_cast<double>(std::numeric_limits<int>::max());
    if (!(logicalWidth > 0.0) || !(logicalHeight > 0.0) || !std::isfinite(logicalWidth)
        || !std::isfinite(logicalHeight) || logicalWidth > MaximumLogicalDimension
        || logicalHeight > MaximumLogicalDimension) {
        CGPDFDocumentRelease(document);
        errorString = QStringLiteral("The Ghostscript EPS rendering has an invalid page box");
        return { };
    }

    intrinsicSize = QSize(qMax(1, qCeil(logicalWidth)), qMax(1, qCeil(logicalHeight)));
    const double sourceLargestDimension = std::max(logicalWidth, logicalHeight);
    const int targetLargestDimension = requestedLargestDimension > 0
            ? requestedLargestDimension
            : qMax(intrinsicSize.width(), intrinsicSize.height());
    const double scale = static_cast<double>(targetLargestDimension) / sourceLargestDimension;
    const int targetWidth = qMax(1, qRound(logicalWidth * scale));
    const int targetHeight = qMax(1, qRound(logicalHeight * scale));
    if (static_cast<quint64>(targetWidth) * static_cast<quint64>(targetHeight)
        > MaxEPSRenderedPixels) {
        CGPDFDocumentRelease(document);
        errorString = QStringLiteral("EPS rendering dimensions exceed the safety limit");
        return { };
    }

    QImage image(targetWidth, targetHeight, pdfRasterFormat());
    if (image.isNull()) {
        CGPDFDocumentRelease(document);
        errorString = QStringLiteral("EPS rendering pixels could not be allocated");
        return { };
    }
    image.fill(Qt::transparent);

    CGColorSpaceRef colorSpace = pdfRasterColorSpace();
    CGContextRef context = CGBitmapContextCreate(
            image.bits(), static_cast<size_t>(targetWidth), static_cast<size_t>(targetHeight),
            pdfRasterComponentBits(), static_cast<size_t>(image.bytesPerLine()), colorSpace,
            pdfRasterBitmapInfo());
    CGColorSpaceRelease(colorSpace);
    if (!context) {
        CGPDFDocumentRelease(document);
        errorString = QStringLiteral("EPS rendering context could not be created");
        return { };
    }

    // CGPDFPageGetDrawingTransform fits oversized pages but deliberately does
    // not enlarge a small page into a larger destination. Build the pixel
    // scale explicitly, while retaining its box-origin/rotation transform in
    // logical PDF-point coordinates.
    const CGRect logicalDestination = CGRectMake(0, 0, logicalWidth, logicalHeight);
    CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
    CGContextScaleCTM(context, static_cast<CGFloat>(targetWidth) / logicalWidth,
                      static_cast<CGFloat>(targetHeight) / logicalHeight);
    CGContextConcatCTM(context,
                       CGPDFPageGetDrawingTransform(page, drawingBox, logicalDestination, 0, true));
    CGContextDrawPDFPage(context, page);
    CGContextRelease(context);
    CGPDFDocumentRelease(document);
    image.setColorSpace(pdfRasterQColorSpace());
    return image;
}

EPSReadResult readEPS(const QString &filePath, const int requestedLargestDimension,
                      const bool retainVector = true)
{
    EPSReadResult result;
    const bool extensionSuggestsEPS = isEPSFilename(filePath);
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (extensionSuggestsEPS) {
            result.recognized = true;
            result.errorString = QStringLiteral("EPS file could not be opened");
        }
        return result;
    }

    const QByteArray prefix = file.read(64);
    if (!extensionSuggestsEPS && !isDosEPSHeader(prefix) && !isAsciiEPSHeader(prefix))
        return result;
    result.recognized = true;
    file.close();

    // EPS conversion is deterministic for a stable source and Ghostscript
    // executable. Keep the complete vector PDF and its same-source bounded
    // fallback in a small process-local LRU so revisiting an EPS does not respawn the
    // converter. A missing/invalid executable deliberately cannot hit this
    // cache: the actionable dependency error must remain observable.
    const QFileInfo sourceInfo(filePath);
    const QString executable = ghostscriptExecutable();
    const int renderLargestDimension = requestedLargestDimension > 0
            ? qMin(requestedLargestDimension, EPSFallbackLargestDimension)
            : EPSFallbackLargestDimension;
    EPSRenderCacheKey cacheKey;
    cacheKey.absolutePath = sourceInfo.absoluteFilePath();
    cacheKey.sourceVersion = QvFile::version(filePath);
    cacheKey.renderLargestDimension = renderLargestDimension;
    if (!executable.isEmpty()) {
        cacheKey.rendererPath = QFileInfo(executable).absoluteFilePath();
        cacheKey.rendererVersion = QvFile::version(executable);
    }
    const bool cacheable = !cacheKey.sourceVersion.isEmpty() && !cacheKey.rendererVersion.isEmpty();
    if (cacheable && lookupEPSRenderCache(cacheKey, result))
        return result;

    QTemporaryDir temporaryDirectory(QDir::tempPath()
                                     + QStringLiteral("/Fovelle-eps-render-XXXXXX"));
    if (!temporaryDirectory.isValid()) {
        result.errorString =
                QStringLiteral("A temporary EPS rendering directory could not be created");
        return result;
    }

    const QString pdfPath = temporaryDirectory.filePath(QStringLiteral("rendered.pdf"));
    if (!convertEPSToPDF(filePath, pdfPath, result.errorString))
        return result;

    result.image = imageFromPDFPage(pdfPath, renderLargestDimension, result.intrinsicSize,
                                    result.errorString);
    if (result.image.isNull() || !retainVector)
        return result;

    QFile pdfFile(pdfPath);
    if (!pdfFile.open(QIODevice::ReadOnly)) {
        result.image = { };
        result.errorString = QStringLiteral("The Ghostscript EPS rendering could not be retained");
        return result;
    }
    const QByteArray pdfData = pdfFile.readAll();
    if (pdfData.isEmpty() || static_cast<quint64>(pdfData.size()) > MaxEPSIntermediatePDFBytes) {
        result.image = { };
        result.errorString =
                QStringLiteral("The Ghostscript EPS rendering exceeded the safety limit");
        return result;
    }
    result.vectorImage.format = Qv::VectorImageFormat::Pdf;
    result.vectorImage.encodedData = pdfData;
    result.vectorImage.logicalSize = QSizeF(result.intrinsicSize);
    if (cacheable && cacheKey.sourceVersion == QvFile::version(filePath)
        && cacheKey.rendererVersion == QvFile::version(executable))
        storeEPSRenderCache(cacheKey, result);
    if (qEnvironmentVariableIsSet("FOVELLE_EPS_RENDER_LOG"))
        qInfo().noquote() << "FOVELLE_EPS_RENDER cache=miss" << sourceInfo.absoluteFilePath();
    return result;
}

class NativeHDRImage final : public QVCocoaFunctions::HDRImage, public NativeMetalImageGraph
{
public:
    NativeHDRImage(CIImage *hdrImage, CIImage *sdrImage, QVCocoaFunctions::HDRMetadata metadata,
                   CIImage *auxiliaryGainMap = nil)
        : hdr([hdrImage retain]),
          sdr([sdrImage retain]),
          gainMap([auxiliaryGainMap retain]),
          imageMetadata(std::move(metadata))
    {
    }

    ~NativeHDRImage() override
    {
        [hdr release];
        [sdr release];
        [gainMap release];
    }

    const QVCocoaFunctions::HDRMetadata &metadata() const override { return imageMetadata; }
    quint64 retainedBytes() const override
    {
        return ImageDecoding::estimate(imageMetadata.pixelSize, 16, 256).bytes
                + ImageDecoding::estimate(imageMetadata.gainMapSize, 8, 64).bytes;
    }
    CIImage *hdrCIImage() const override { return hdr; }
    CIImage *sdrCIImage() const override { return sdr; }
    CIImage *gainMapCIImage() const override { return gainMap; }
    const QVCocoaFunctions::HDRMetadata &rendererMetadata() const override { return imageMetadata; }
    bool isHDR() const override { return true; }

private:
    CIImage *hdr{ nil };
    CIImage *sdr{ nil };
    CIImage *gainMap{ nil };
    QVCocoaFunctions::HDRMetadata imageMetadata;
};

class NativeSDRImage final : public NativeSDRGraph
{
public:
    NativeSDRImage(CGImageRef image, const bool alpha)
        : materializedImage(image ? CGImageRetain(image) : nullptr),
          sourceSize(image ? QSize(static_cast<int>(CGImageGetWidth(image)),
                                   static_cast<int>(CGImageGetHeight(image)))
                           : QSize()),
          sourceHasAlpha(alpha)
    {
        imageMetadata.sourceKind = QStringLiteral("sdr");
        imageMetadata.pixelSize = sourceSize;
        imageMetadata.contentHeadroom = 1.0F;
        imageMetadata.bitsPerComponent =
                image ? static_cast<int>(CGImageGetBitsPerComponent(image)) : 0;
        materializedByteCount = image ? static_cast<quint64>(CGImageGetBytesPerRow(image))
                        * static_cast<quint64>(CGImageGetHeight(image))
                                      : 0;
        buildFullSingleImage();
        buildTiles();
        if (image)
            buildOverviews(CGImageGetColorSpace(image));
        // `fullSingleImage` and every tile retain exactly the providers they
        // need. Drop this extra whole-image ownership before interaction; the
        // loader still owns its decode long enough to build the bounded Qt
        // cold-open proxy immediately after this constructor returns.
        if (materializedImage) {
            CGImageRelease(materializedImage);
            materializedImage = nullptr;
        }
    }

    NativeSDRImage(QImage image, const bool alpha)
        : backingImage(std::move(image)), sourceSize(backingImage.size()), sourceHasAlpha(alpha)
    {
        bool grayProfile = false;
        bool cmykProfile = false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        const QColorSpace source = backingImage.colorSpace();
        grayProfile = source.isValid() && source.colorModel() == QColorSpace::ColorModel::Gray;
        cmykProfile = source.isValid() && source.colorModel() == QColorSpace::ColorModel::Cmyk;
#endif
        const bool expandGray = !grayProfile
                && (backingImage.format() == QImage::Format_Grayscale8
                    || backingImage.format() == QImage::Format_Grayscale16);
        bool expandCmyk = false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        expandCmyk = !cmykProfile && backingImage.format() == QImage::Format_CMYK8888;
#else
        Q_UNUSED(cmykProfile)
#endif
        if (backingImage.isNull())
            return;
        if (!supportsDirectQImageFormat(backingImage.format()) || expandGray || expandCmyk) {
            const QPixelFormat pixels = backingImage.pixelFormat();
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
            if (pixels.typeInterpretation() == QPixelFormat::FloatingPoint)
                backingImage =
                        backingImage.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
            else
#endif
                backingImage = backingImage.convertToFormat(
                        pixels.redSize() > 8 || pixels.greenSize() > 8 || pixels.blueSize() > 8
                                        || pixels.alphaSize() > 8
                                ? QImage::Format_RGBA64_Premultiplied
                                : sourceHasAlpha ? QImage::Format_ARGB32_Premultiplied
                                                 : QImage::Format_RGB32);
            sourceSize = backingImage.size();
        }
        imageMetadata.sourceKind = QStringLiteral("sdr-bounded-provider");
        imageMetadata.pixelSize = sourceSize;
        imageMetadata.contentHeadroom = 1.0F;
        imageMetadata.bitsPerComponent =
                backingImage.isNull() ? 0 : componentBitsForQImage(backingImage.format());
        materializedByteCount =
                static_cast<quint64>(qMax<qsizetype>(0, backingImage.sizeInBytes()));
        buildQImageTiles();
    }

    ~NativeSDRImage() override
    {
        for (const auto &level : std::as_const(overviews))
            CFRelease(level.surface);
        for (const Tile &tile : std::as_const(tiles)) {
            [tile.image release];
            if (tile.layerImage)
                CGImageRelease(tile.layerImage);
        }
        [fullSingleImage release];
        if (materializedImage)
            CGImageRelease(materializedImage);
    }

    QSize pixelSize() const override { return sourceSize; }
    bool hasAlpha() const override { return sourceHasAlpha; }
    CIImage *hdrCIImage() const override { return nil; }
    CIImage *sdrCIImage() const override { return nil; }
    CIImage *gainMapCIImage() const override { return nil; }
    const QVCocoaFunctions::HDRMetadata &rendererMetadata() const override { return imageMetadata; }
    bool isHDR() const override { return false; }
    const QVector<Tile> &sourceTiles() const override { return tiles; }
    CIImage *fullSingleCIImage() const override { return fullSingleImage; }
    const QVector<Overview> &overviewLevels() const override { return overviews; }
    quint64 materializedBytes() const override { return materializedByteCount; }
    quint64 retainedBytes() const override
    {
        return qMax(materializedByteCount, quint64(sourceSize.width()) * sourceSize.height() * 8);
    }

    static CIImage *extendedLinearSRGBImage(const QImage &image)
    {
        const auto space = CGColorSpaceCreateWithName(kCGColorSpaceExtendedLinearSRGB);
        if (!space)
            return nil;
        const auto cgImage = createQImageBand(image, 0, image.height(), space);
        CGColorSpaceRelease(space);
        CIImage *result = cgImage ? [CIImage imageWithCGImage:cgImage] : nil;
        if (cgImage)
            CGImageRelease(cgImage);
        return result;
    }

    QImage copyImage() const
    {
        if (!backingImage.isNull())
            return backingImage;
        if (!compactTiles.isEmpty()) {
            QImage output(sourceSize, compactTiles.first().format());
            if (output.isNull())
                return { };
            output.setColorSpace(compactTiles.first().colorSpace());
            const int bytesPerPixel = output.depth() / 8;
            for (qsizetype i = 0; i < tiles.size(); ++i) {
                const auto &tile = tiles[i];
                const auto &pixels = compactTiles[i];
                const int x = int(tile.coreRect.origin.x);
                const int y = sourceSize.height() - int(CGRectGetMaxY(tile.coreRect));
                const int offsetX = x - int(tile.dataRect.origin.x);
                const int offsetY =
                        int(CGRectGetMaxY(tile.dataRect) - CGRectGetMaxY(tile.coreRect));
                const size_t rowBytes = size_t(tile.coreRect.size.width) * bytesPerPixel;
                for (int row = 0; row < int(tile.coreRect.size.height); ++row) {
                    std::memcpy(output.scanLine(y + row) + qsizetype(x) * bytesPerPixel,
                                pixels.constScanLine(offsetY + row) + offsetX * bytesPerPixel,
                                rowBytes);
                }
            }
            return output;
        }
        if (tiles.isEmpty())
            return { };
        QImage output(sourceSize, QImage::Format_RGBA8888_Premultiplied);
        if (output.isNull())
            return { };
        output.setColorSpace(
                qColorSpaceFromCGColorSpace(CGImageGetColorSpace(tiles.first().layerImage)));
        output.fill(Qt::transparent);
        QPainter painter(&output);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        for (const auto &tile : tiles) {
            QImage pixels = imageFromCGImage(tile.layerImage, 0, false);
            if (pixels.isNull())
                return { };
            if (output.colorSpace().isValid() && pixels.colorSpace().isValid()
                && output.colorSpace() != pixels.colorSpace())
                pixels.convertToColorSpace(output.colorSpace());
            const QRectF data(tile.dataRect.origin.x,
                              sourceSize.height() - CGRectGetMaxY(tile.dataRect),
                              tile.dataRect.size.width, tile.dataRect.size.height);
            const QRectF core(tile.coreRect.origin.x,
                              sourceSize.height() - CGRectGetMaxY(tile.coreRect),
                              tile.coreRect.size.width, tile.coreRect.size.height);
            painter.drawImage(core, pixels, core.translated(-data.topLeft()));
        }
        return output;
    }

private:
    static bool supportsDirectQImageFormat(const QImage::Format format)
    {
        return format == QImage::Format_RGB32 || format == QImage::Format_ARGB32
                || format == QImage::Format_ARGB32_Premultiplied || format == QImage::Format_RGB888
                || format == QImage::Format_RGBX8888 || format == QImage::Format_RGBA8888
                || format == QImage::Format_RGBA8888_Premultiplied
                || format == QImage::Format_RGBX64 || format == QImage::Format_RGBA64
                || format == QImage::Format_RGBA64_Premultiplied
                || format == QImage::Format_Grayscale8 || format == QImage::Format_Grayscale16
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                || format == QImage::Format_CMYK8888
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
                || format == QImage::Format_RGBX32FPx4 || format == QImage::Format_RGBA32FPx4
                || format == QImage::Format_RGBA32FPx4_Premultiplied
#endif
                ;
    }

    static int componentBitsForQImage(const QImage::Format format)
    {
        if (format == QImage::Format_RGBX64 || format == QImage::Format_RGBA64
            || format == QImage::Format_RGBA64_Premultiplied
            || format == QImage::Format_Grayscale16)
            return 16;
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
        if (format == QImage::Format_RGBX32FPx4 || format == QImage::Format_RGBA32FPx4
            || format == QImage::Format_RGBA32FPx4_Premultiplied)
            return 32;
#endif
        return 8;
    }
    static CGBitmapInfo bitmapInfoForQImage(const QImage::Format format)
    {
        switch (format) {
        case QImage::Format_Grayscale8:
            return static_cast<CGBitmapInfo>(kCGImageAlphaNone);
        case QImage::Format_Grayscale16:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder16Host | kCGImageAlphaNone);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        case QImage::Format_CMYK8888:
            return static_cast<CGBitmapInfo>(kCGImageAlphaNone);
#endif
        case QImage::Format_RGBX64:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder16Host | kCGImageAlphaNoneSkipLast);
        case QImage::Format_RGBA64:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder16Host | kCGImageAlphaLast);
        case QImage::Format_RGBA64_Premultiplied:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder16Host
                                             | kCGImageAlphaPremultipliedLast);
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
        case QImage::Format_RGBX32FPx4:
            return static_cast<CGBitmapInfo>(kCGBitmapFloatComponents | kCGBitmapByteOrder32Host
                                             | kCGImageAlphaNoneSkipLast);
        case QImage::Format_RGBA32FPx4:
            return static_cast<CGBitmapInfo>(kCGBitmapFloatComponents | kCGBitmapByteOrder32Host
                                             | kCGImageAlphaLast);
        case QImage::Format_RGBA32FPx4_Premultiplied:
            return static_cast<CGBitmapInfo>(kCGBitmapFloatComponents | kCGBitmapByteOrder32Host
                                             | kCGImageAlphaPremultipliedLast);
#endif
        case QImage::Format_RGB32:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Host | kCGImageAlphaNoneSkipFirst);
        case QImage::Format_ARGB32:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Host | kCGImageAlphaFirst);
        case QImage::Format_ARGB32_Premultiplied:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Host
                                             | kCGImageAlphaPremultipliedFirst);
        case QImage::Format_RGBX8888:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Big | kCGImageAlphaNoneSkipLast);
        case QImage::Format_RGBA8888:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Big | kCGImageAlphaLast);
        case QImage::Format_RGBA8888_Premultiplied:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Big
                                             | kCGImageAlphaPremultipliedLast);
        case QImage::Format_RGB888:
        default:
            return static_cast<CGBitmapInfo>(kCGBitmapByteOrderDefault | kCGImageAlphaNone);
        }
    }

    static CGColorSpaceRef colorSpaceForQImage(const QImage &image)
    {
        const QByteArray profile = image.colorSpace().iccProfile();
        if (!profile.isEmpty()) {
            CFDataRef data = CFDataCreate(kCFAllocatorDefault,
                                          reinterpret_cast<const UInt8 *>(profile.constData()),
                                          static_cast<CFIndex>(profile.size()));
            CGColorSpaceRef colorSpace = data ? CGColorSpaceCreateWithICCData(data) : nullptr;
            if (data)
                CFRelease(data);
            if (colorSpace)
                return colorSpace;
        }
        return colorSyncSrgbColorSpace();
    }

    static void releaseQImageProvider(void *info, const void *, size_t)
    {
        delete static_cast<QImage *>(info);
    }

    static CGImageRef createQImageBand(const QImage &image, const int top, const int height,
                                       CGColorSpaceRef overrideSpace = nullptr)
    {
        if (image.isNull() || top < 0 || height <= 0 || top + height > image.height()
            || !supportsDirectQImageFormat(image.format()))
            return nullptr;

        auto *retainedImage = new QImage(image);
        const uchar *bytes = retainedImage->constScanLine(top);
        const size_t bytesPerRow = static_cast<size_t>(retainedImage->bytesPerLine());
        const size_t providerSize = bytesPerRow * static_cast<size_t>(height);
        CGDataProviderRef provider = CGDataProviderCreateWithData(
                retainedImage, bytes, providerSize, releaseQImageProvider);
        if (!provider) {
            delete retainedImage;
            return nullptr;
        }

        CGColorSpaceRef colorSpace = overrideSpace ? CGColorSpaceRetain(overrideSpace)
                                                   : colorSpaceForQImage(*retainedImage);
        const size_t bitsPerPixel = static_cast<size_t>(retainedImage->depth());
        CGImageRef band = colorSpace
                ? CGImageCreate(
                          static_cast<size_t>(retainedImage->width()), static_cast<size_t>(height),
                          componentBitsForQImage(retainedImage->format()), bitsPerPixel,
                          bytesPerRow, colorSpace, bitmapInfoForQImage(retainedImage->format()),
                          provider, nullptr, false, kCGRenderingIntentDefault)
                : nullptr;
        if (colorSpace)
            CGColorSpaceRelease(colorSpace);
        CGDataProviderRelease(provider);
        return band;
    }

    void appendTile(CGImageRef tileCGImage, const QRect &data, const QRect &core)
    {
        CIImage *tileImage = tileCGImage ? [CIImage imageWithCGImage:tileCGImage] : nil;
        CGImageRef layerImage = tileCGImage ? CGImageRetain(tileCGImage) : nullptr;
        if (!tileImage) {
            if (layerImage)
                CGImageRelease(layerImage);
            return;
        }

        Tile tile;
        tile.image = [tileImage retain];
        tile.layerImage = layerImage;
        const QRect coreImageData = QVCocoaFunctions::coreImageTileRect(data, sourceSize.height());
        const QRect coreImageCore = QVCocoaFunctions::coreImageTileRect(core, sourceSize.height());
        tile.dataRect = CGRectMake(coreImageData.x(), coreImageData.y(), coreImageData.width(),
                                   coreImageData.height());
        tile.coreRect = CGRectMake(coreImageCore.x(), coreImageCore.y(), coreImageCore.width(),
                                   coreImageCore.height());
        const CGFloat dataWidth = data.width();
        const CGFloat dataHeight = data.height();
        const CGFloat coreOffsetX = core.x() - data.x();
        const CGFloat coreOffsetFromTop = core.y() - data.y();
        tile.layerFrame = CGRectMake(coreImageCore.x(), coreImageCore.y(), coreImageCore.width(),
                                     coreImageCore.height());
        tile.layerContentsRect =
                CGRectMake(coreOffsetX / dataWidth,
                           (dataHeight - coreOffsetFromTop - core.height()) / dataHeight,
                           core.width() / dataWidth, core.height() / dataHeight);
        tiles.append(tile);
    }

    static constexpr int SafeFullImageDimension = 8192;

    // Keep the smaller tiles for shared, potentially full-stride providers.
    int tileEdge() const
    {
        const int largest = std::max(sourceSize.width(), sourceSize.height());
        return largest > SafeFullImageDimension && imageMetadata.bitsPerComponent == 8 ? 4096
                                                                                       : 2048;
    }

    void buildFullSingleImage()
    {
        if (!materializedImage || sourceSize.isEmpty())
            return;
        // A single full-resolution CIImage is the fastest path at or below the
        // conservative 8192-pixel Apple-family 2D texture-limit floor. Larger
        // sources always use the bounded authoritative tiles below.
        const int largest = std::max(sourceSize.width(), sourceSize.height());
        if (largest <= SafeFullImageDimension)
            fullSingleImage = [[CIImage imageWithCGImage:materializedImage] retain];
    }

    static constexpr qint64 OverviewMinimumPixels = 24LL * 1024 * 1024;

    bool supportsOpaqueSurfaces(CGColorSpaceRef space) const
    {
        return qint64(sourceSize.width()) * sourceSize.height() >= OverviewMinimumPixels
                && !sourceHasAlpha && imageMetadata.bitsPerComponent == 8 && space
                && CGColorSpaceGetModel(space) == kCGColorSpaceModelRGB
                && !CGColorSpaceUsesExtendedRange(space) && !CGColorSpaceIsHDR(space);
    }

    // Give the display and the authoritative CGImage a single, bounded
    // provider. Keeping a cropped CGImage can pin its entire source stride
    // and forces Core Animation to prepare the pixels on the UI thread.
    static CGImageRef copySurfaceProvider(CGImageRef crop, QSize size, IOSurfaceRef &surface)
    {
        if (!crop)
            return nullptr;
        auto buffer = copyBGRASurface(crop, size);
        if (!buffer)
            return nullptr;
        const QImage pixels(
                static_cast<const uchar *>(IOSurfaceGetBaseAddress(buffer)), size.width(),
                size.height(), IOSurfaceGetBytesPerRow(buffer), QImage::Format_RGB32,
                [](void *p) { CFRelease(p); }, buffer);
        if (pixels.isNull()) {
            CFRelease(buffer);
            return nullptr;
        }
        auto provider = createQImageBand(pixels, 0, size.height(), CGImageGetColorSpace(crop));
        if (provider)
            surface = buffer;
        return provider;
    }

    void buildTiles()
    {
        if (!materializedImage || sourceSize.isEmpty())
            return;

        const int tileSize = tileEdge();
        constexpr int SamplingBorder = 2;
        const int width = sourceSize.width();
        const int height = sourceSize.height();
        const bool compact =
                !fullSingleImage && supportsOpaqueSurfaces(CGImageGetColorSpace(materializedImage));
        bool allCompact = compact;
        quint64 surfaceBytes = 0;
        for (int coreY = 0; coreY < height; coreY += tileSize) {
            for (int coreX = 0; coreX < width; coreX += tileSize) {
                const QRect core(coreX, coreY, std::min(tileSize, width - coreX),
                                 std::min(tileSize, height - coreY));
                const QRect data = core.adjusted(-SamplingBorder, -SamplingBorder, SamplingBorder,
                                                 SamplingBorder)
                                           .intersected(QRect(0, 0, width, height));
                // CGImageCreateWithImageInRect exposes only this bounded source
                // region to Core Image. Every leaf is therefore below Metal's
                // texture limit, and the implementation never materializes a
                // second full-size QImage for the multi-gigabyte bitmap.
                CGImageRef tileCGImage = CGImageCreateWithImageInRect(
                        materializedImage,
                        CGRectMake(data.x(), data.y(), data.width(), data.height()));
                IOSurfaceRef surface = nullptr;
                if (compact && !QvImage::underMemoryPressure() && !QvAsync::isCanceled()) {
                    if (auto provider = copySurfaceProvider(tileCGImage, data.size(), surface)) {
                        CGImageRelease(tileCGImage);
                        tileCGImage = provider;
                    }
                }
                const auto count = tiles.size();
                appendTile(tileCGImage, data, core);
                if (surface && tiles.size() > count) {
                    tiles.last().surface = surface;
                    surfaceBytes += IOSurfaceGetAllocSize(surface);
                } else {
                    allCompact = false;
                }
                if (tileCGImage)
                    CGImageRelease(tileCGImage);
            }
        }
        materializedByteCount = surfaceBytes + (allCompact ? 0 : materializedByteCount);
    }

    void buildQImageTiles()
    {
        if (backingImage.isNull() || sourceSize.isEmpty())
            return;

        const int tileSize = tileEdge();
        constexpr int SamplingBorder = 2;
        const int width = sourceSize.width();
        const int height = sourceSize.height();
        const bool displayable = backingImage.format() == QImage::Format_RGB32
                || backingImage.format() == QImage::Format_ARGB32_Premultiplied;
        if (backingImage.sizeInBytes() > std::numeric_limits<qint32>::max()
            || (displayable && std::max(width, height) > SafeFullImageDimension)) {
            // A compact BGRA surface owns its stride. Group neighbouring
            // pixels up to the safe texture extent, including both borders.
            // This reduces the layer tree and crossings of the viewport edge
            // without changing the samples or switching levels on a pinch.
            // Preserve the original 4096 px grid's sampling phase through
            // five successive 2x reductions. Simply using 8188 shifts the
            // internal origins by half a sample at 1:8.
            constexpr int alignment = 1 << 5;
            constexpr auto coreFor = [](int limit) {
                return (limit - 2 * SamplingBorder) / alignment * alignment;
            };
            constexpr int wide = 16384;
            // On a two-dimensional poster, a single 16K square can put
            // nearly 1 GiB behind the first visible tile at a zoom crossing.
            // Keep the 4K grid for these images, at most ~64 MiB per tile.
            // Thin strips still benefit from fewer, wider surfaces.
            if (displayable && !sourceHasAlpha && std::min(width, height) > SafeFullImageDimension
                && std::max(width, height) > wide) {
                buildCompactQImageTiles(tileSize, SamplingBorder);
                return;
            }
            constexpr int compact = coreFor(SafeFullImageDimension);
            if (displayable && std::max(width, height) > wide
                && IOSurfaceGetPropertyMaximum(kIOSurfaceWidth) >= wide
                && IOSurfaceGetPropertyMaximum(kIOSurfaceHeight) >= wide
                && !QvImage::underMemoryPressure()) {
                buildCompactQImageTiles(coreFor(wide), SamplingBorder);
                if (!tiles.isEmpty() || QvAsync::isCanceled())
                    return;
            }
            buildCompactQImageTiles(displayable ? compact : tileSize, SamplingBorder);
            return;
        }
        const qsizetype stride = backingImage.bytesPerLine();
        const int safeRows = int(qMin<qsizetype>(
                tileSize, std::numeric_limits<qint32>::max() / stride - 2 * SamplingBorder));
        if (safeRows <= 0)
            return;
        for (int coreY = 0; coreY < height; coreY += safeRows) {
            const QRect rowCore(0, coreY, width, std::min(safeRows, height - coreY));
            const QRect rowData = rowCore.adjusted(0, -SamplingBorder, 0, SamplingBorder)
                                          .intersected(QRect(0, 0, width, height));
            // Normal crops share the pixel storage of the decoded image.
            CGImageRef bandImage = createQImageBand(backingImage, rowData.y(), rowData.height());
            if (!bandImage)
                continue;

            for (int coreX = 0; coreX < width; coreX += tileSize) {
                const QRect core(coreX, coreY, std::min(tileSize, width - coreX), rowCore.height());
                const QRect data = core.adjusted(-SamplingBorder, -SamplingBorder, SamplingBorder,
                                                 SamplingBorder)
                                           .intersected(QRect(0, 0, width, height));
                CGImageRef tileCGImage = CGImageCreateWithImageInRect(
                        bandImage, CGRectMake(data.x(), 0, data.width(), data.height()));
                appendTile(tileCGImage, data, core);
                if (tileCGImage)
                    CGImageRelease(tileCGImage);
            }
            CGImageRelease(bandImage);
        }
        if (displayable && !sourceHasAlpha && qint64(width) * height >= OverviewMinimumPixels) {
            if (auto space = colorSpaceForQImage(backingImage)) {
                buildOverviews(space);
                CGColorSpaceRelease(space);
            }
        }
    }

    // A large CGImage tree can spend seconds in prepare_contents on the main
    // thread. Put the compact pixel copy directly in displayable storage on
    // the decoder thread. The CGImage provider and export share those bytes.
    QImage copySurfaceTile(const QRect &data, CGColorSpaceRef space, IOSurfaceRef &surface) const
    {
        auto buffer = copyBGRASurface(backingImage, data, space);
        if (!buffer)
            return { };

        const auto base = IOSurfaceGetBaseAddress(buffer);
        const auto stride = IOSurfaceGetBytesPerRow(buffer);
        QImage pixels(
                static_cast<const uchar *>(base), data.width(), data.height(), stride,
                backingImage.format(), [](void *p) { CFRelease(p); }, buffer);
        if (pixels.isNull()) {
            CFRelease(buffer);
            return { };
        }
        pixels.setColorSpace(backingImage.colorSpace());
        if (pixels.constBits() == base)
            surface = buffer;
        return pixels;
    }

    // The width limit alone does not guarantee the actual BGRA stride.
    // Validate a read-only, zero-copy texture view on every installed GPU.
    static bool canSampleWideSurface(IOSurfaceRef surface)
    {
        if (!surface)
            return false;
        NSArray<id<MTLDevice>> *devices = MTLCopyAllDevices();
        const auto release = qScopeGuard([&] { [devices release]; });
        MTLTextureDescriptor *info =
                [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                   width:IOSurfaceGetWidth(surface)
                                                                  height:IOSurfaceGetHeight(surface)
                                                               mipmapped:NO];
        info.storageMode = MTLStorageModeShared;
        info.usage = MTLTextureUsageShaderRead;
        for (id<MTLDevice> device in devices) {
            id<MTLTexture> view = [device newTextureWithDescriptor:info iosurface:surface plane:0];
            if (!view)
                return false;
            [view release];
        }
        return devices.count > 0;
    }

    void buildCompactQImageTiles(int tileSize, int border)
    {
        // A crop of a wide CGImage may still import the whole backing band.
        // Give every large-image layer an independent, tightly packed provider.
        // Once all providers are built they own the only full-resolution pixels.
        const QRect source(QPoint(), sourceSize);
        const auto space = colorSpaceForQImage(backingImage);
        const auto releaseSpace = qScopeGuard([&] {
            if (space)
                CGColorSpaceRelease(space);
        });
        quint64 retainedBytes = 0;
        // The first row and column have no leading sampling border.
        // Keep their extent unchanged so every pixel retains the same
        // sampling phase, including at the transition to the inner grid.
        const int firstEdge = std::min(tileSize, 4096);
        const auto countFor = [=](int length) {
            return length <= firstEdge ? 1 : 2 + (length - firstEdge - 1) / tileSize;
        };
        const auto origin = [=](int i) { return i ? firstEdge + (i - 1) * tileSize : 0; };
        const int columns = countFor(sourceSize.width());
        const int rows = countFor(sourceSize.height());
        for (int row = 0; row < rows; ++row) {
            for (int column = 0; column < columns; ++column) {
                if (QvAsync::isCanceled())
                    break;
                const QRect core = QRect(origin(column), origin(row), column ? tileSize : firstEdge,
                                         row ? tileSize : firstEdge)
                                           .intersected(source);
                const QRect data =
                        core.adjusted(-border, -border, border, border).intersected(source);
                IOSurfaceRef surface = nullptr;
                QImage pixels = copySurfaceTile(data, space, surface);
                if (tileSize > SafeFullImageDimension && !canSampleWideSurface(surface))
                    break;
                if (pixels.isNull())
                    pixels = backingImage.copy(data);
                const auto provider = createQImageBand(pixels, 0, pixels.height(), space);
                if (!provider)
                    break;
                const auto count = tiles.size();
                appendTile(provider, data, core);
                CGImageRelease(provider);
                if (tiles.size() == count)
                    break;
                tiles.last().surface = surface;
                compactTiles.append(pixels);
                retainedBytes += quint64(pixels.sizeInBytes());
            }
            if (tiles.size() != qsizetype(row + 1) * columns) {
                for (const auto &tile : std::as_const(tiles)) {
                    [tile.image release];
                    CGImageRelease(tile.layerImage);
                }
                tiles.clear();
                compactTiles.clear();
                return;
            }
        }
        materializedByteCount = retainedBytes;
        buildOverviews(space);
        backingImage = { };
    }

    // Construct immutable display resources while the decoder still owns
    // the contiguous source. Neither panning nor zooming schedules pixel work.
    void buildOverviews(CGColorSpaceRef space)
    {
        const qint64 pixels = qint64(sourceSize.width()) * sourceSize.height();
        if (tiles.isEmpty() || !supportsOpaqueSurfaces(space)
            || (!materializedImage && backingImage.format() != QImage::Format_RGB32)
            || qEnvironmentVariableIsSet("FOVELLE_DISABLE_SDR_OVERVIEW"))
            return;

        // Keep the former largest-surface limits for very large providers.
        // Bound the whole chain, including row padding, and stop at desktop
        // thumbnail sizes. Partial chains remain usable after a failed import.
        constexpr quint64 budget = 448ULL * 1024 * 1024;
        quint64 remaining = budget;
        int factor = 2;
        while (sourceSize.width() / factor > 12288 || sourceSize.height() / factor > 12288
               || pixels / factor / factor > 96LL * 1024 * 1024)
            ++factor;
        QSize size(sourceSize.width() / factor, sourceSize.height() / factor);
        // Keep a 4K level when the two adjacent reductions both miss
        // that display size by at least 20%. Preserve the original grid
        // below it, so a 1:4 view can still select exactly 1:4.
        QSize deferred;
        while (!size.isEmpty() && std::max(size.width(), size.height()) >= 1024
               && overviews.size() < 4 && !QvImage::underMemoryPressure()
               && !QvAsync::isCanceled()) {
            if (quint64(size.width()) * size.height() * 4 > remaining) {
                size = QSize(size.width() / 2, size.height() / 2);
                deferred = { };
                continue;
            }
            IOSurfaceRef surface = nullptr;
            if (overviews.isEmpty()) {
                surface = materializedImage
                        ? copyBGRASurface(materializedImage, size)
                        : copyBGRASurface(backingImage, backingImage.rect(), space, size);
            } else {
                const auto &previous = overviews.constLast();
                if (IOSurfaceLock(previous.surface, kIOSurfaceLockReadOnly, nullptr)
                    != kIOReturnSuccess)
                    break;
                const QImage view(
                        static_cast<const uchar *>(IOSurfaceGetBaseAddress(previous.surface)),
                        previous.size.width(), previous.size.height(),
                        IOSurfaceGetBytesPerRow(previous.surface), QImage::Format_RGB32);
                surface = copyBGRASurface(view, view.rect(), space, size);
                IOSurfaceUnlock(previous.surface, kIOSurfaceLockReadOnly, nullptr);
            }
            if (!surface)
                break;
            const auto bytes = IOSurfaceGetAllocSize(surface);
            if (bytes > remaining || !canSampleWideSurface(surface)) {
                CFRelease(surface);
                break;
            }
            overviews.append({ size, surface });
            remaining -= bytes;
            materializedByteCount += bytes;
            if (!deferred.isEmpty()) {
                size = deferred;
                deferred = { };
                continue;
            }
            const int edge = std::max(size.width(), size.height());
            const QSize half(size.width() / 2, size.height() / 2);
            constexpr int displayEdge = 4096;
            if (4 * edge >= 5 * displayEdge && 5 * edge <= 8 * displayEdge) {
                deferred = half;
                size = size.scaled(displayEdge, displayEdge, Qt::KeepAspectRatio);
            } else {
                size = half;
            }
        }
    }

    CGImageRef materializedImage{ nullptr };
    QImage backingImage;
    QVector<QImage> compactTiles;
    QVector<Overview> overviews;
    quint64 materializedByteCount{ 0 };
    CIImage *fullSingleImage{ nil };
    QVector<Tile> tiles;
    QSize sourceSize;
    bool sourceHasAlpha{ false };
    QVCocoaFunctions::HDRMetadata imageMetadata;
};

class NativeAnimatedImage final : public QVCocoaFunctions::AnimatedImage
{
public:
    explicit NativeAnimatedImage(const QString &filePath)
    {
        const QByteArray pathData = QFile::encodeName(filePath);
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(
                kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(pathData.constData()),
                static_cast<CFIndex>(pathData.size()), false);
        if (!url)
            return;

        source = CGImageSourceCreateWithURL(url, nullptr);
        CFRelease(url);
        if (!source)
            return;

        const auto type = CGImageSourceGetType(source);
        if (!type)
            return;
        if (CFEqual(type, CFSTR("org.webmproject.webp"))) {
            dictionaryKey = kCGImagePropertyWebPDictionary;
            loopKey = kCGImagePropertyWebPLoopCount;
            delayKey = kCGImagePropertyWebPDelayTime;
            unclampedDelayKey = kCGImagePropertyWebPUnclampedDelayTime;
        } else if (CFEqual(type, CFSTR("public.png"))) {
            dictionaryKey = kCGImagePropertyPNGDictionary;
            loopKey = kCGImagePropertyAPNGLoopCount;
            delayKey = kCGImagePropertyAPNGDelayTime;
            unclampedDelayKey = kCGImagePropertyAPNGUnclampedDelayTime;
        } else {
            return;
        }
        const auto count = CGImageSourceGetCount(source);
        if (count <= 1 || count > size_t(INT_MAX))
            return;
        frameTotal = int(count);

        if (const CFDictionaryRef properties = animationProperties(source, dictionaryKey, -1)) {
            double loopValue = 0;
            if (numberFromDictionary(properties, loopKey, loopValue) && std::isfinite(loopValue)
                && loopValue >= 0 && loopValue <= INT_MAX) {
                // The container counts plays. QVMovie counts repeats after the first play.
                loops = loopValue == 0 ? -1 : qMax(0, qRound(loopValue) - 1);
            }
            CFRelease(properties);
        }

        valid = true;
    }

    ~NativeAnimatedImage() override
    {
        if (source)
            CFRelease(source);
    }

    bool isValid() const override { return valid; }

    int frameCount() const override { return valid ? frameTotal : 0; }

    int loopCount() const override { return loops; }

    QImage frame(const int frameNumber) const override
    {
        if (!valid || frameNumber < 0 || frameNumber >= frameTotal)
            return { };

        CGImageRef cgImage =
                CGImageSourceCreateImageAtIndex(source, static_cast<size_t>(frameNumber), nullptr);
        if (!cgImage)
            return { };

        QImage image = imageFromCGImage(cgImage);
        CGImageRelease(cgImage);
        return image;
    }

    int frameDelay(const int frameNumber) const override
    {
        if (!valid || frameNumber < 0 || frameNumber >= frameTotal)
            return 0;

        int delay = 100;
        if (const CFDictionaryRef properties =
                    animationProperties(source, dictionaryKey, frameNumber)) {
            double seconds = 0;
            if (!numberFromDictionary(properties, unclampedDelayKey, seconds)
                && !numberFromDictionary(properties, delayKey, seconds)) {
                seconds = 0.1;
            }

            if (std::isfinite(seconds) && seconds <= INT_MAX / 1000.0)
                delay = qRound(qMax(0.0, seconds) * 1000.0);
            CFRelease(properties);
        }
        return delay;
    }

private:
    CFStringRef dictionaryKey{ nullptr };
    CFStringRef loopKey{ nullptr };
    CFStringRef delayKey{ nullptr };
    CFStringRef unclampedDelayKey{ nullptr };
    CGImageSourceRef source{ nullptr };
    int frameTotal{ 0 };
    int loops{ -1 };
    bool valid{ false };
};

} // namespace

bool QVCocoaFunctions::thumbnailMayReadContent(const QString &path)
{
    @autoreleasepool {
        NSURL *url = [NSURL fileURLWithPath:path.toNSString()];
        NSString *status = nil;
        [url getResourceValue:&status forKey:NSURLUbiquitousItemDownloadingStatusKey error:nil];
        return ![status isEqualToString:NSURLUbiquitousItemDownloadingStatusNotDownloaded];
    }
}

static QImage readSimpleLosslessWebpThumbnail(const QString &path, const int longestEdge,
                                              const qint64 pixelLimit)
{
    constexpr qint64 MaxWebpFallbackBytes = 64 * 1024 * 1024;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return { };
    const qint64 fileBytes = file.size();
    if (fileBytes < 25 || fileBytes > MaxWebpFallbackBytes || longestEdge <= 0
        || QvAsync::isCanceled())
        return { };

    const auto header = file.peek(25);
    if (header.size() != 25 || !header.startsWith("RIFF") || header.mid(8, 4) != "WEBP"
        || header.mid(12, 4) != "VP8L")
        return { };
    const quint32 payloadBytes = qFromLittleEndian<quint32>(header.constData() + 16);
    if (qFromLittleEndian<quint32>(header.constData() + 4) != fileBytes - 8
        || 20 + qint64(payloadBytes) + (payloadBytes & 1) != fileBytes)
        return { };

    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config))
        return { };
    const auto cleanup = qScopeGuard([&] { WebPFreeDecBuffer(&config.output); });
    if (WebPGetFeatures(reinterpret_cast<const uint8_t *>(header.constData()), header.size(),
                        &config.input)
                != VP8_STATUS_OK
        || config.input.format != 2
        || qint64(config.input.width) * config.input.height > pixelLimit)
        return { };

    const QSize source(config.input.width, config.input.height);
    const QSize size = qMax(source.width(), source.height()) > longestEdge
            ? source.scaled(longestEdge, longestEdge, Qt::KeepAspectRatio).expandedTo(QSize(1, 1))
            : source;
    QImage image(size, QImage::Format_RGBA8888_Premultiplied);
    if (image.isNull())
        return { };
    config.options.use_scaling = size != source;
    config.options.scaled_width = size.width();
    config.options.scaled_height = size.height();
    config.output.colorspace = MODE_rgbA;
    config.output.is_external_memory = 1;
    config.output.u.RGBA = { image.bits(), int(image.bytesPerLine()), size_t(image.sizeInBytes()) };
    const auto bytes = file.read(fileBytes);
    if (bytes.size() != fileBytes || !bytes.startsWith(header) || QvAsync::isCanceled()
        || WebPDecode(reinterpret_cast<const uint8_t *>(bytes.constData()), bytes.size(), &config)
                != VP8_STATUS_OK)
        return { };
    image.setColorSpace(QColorSpace::SRgb);
    return image;
}

static bool hasTiffSignature(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const auto signature = file.read(4);
    return signature == QByteArrayLiteral("II\x2a\x00")
            || signature == QByteArrayLiteral("MM\x00\x2a")
            || signature == QByteArrayLiteral("II\x2b\x00")
            || signature == QByteArrayLiteral("MM\x00\x2b");
}

static bool allowsLargeTiffThumbnail(CGImageSourceRef source, const QSize &pixels)
{
    constexpr qint64 MaxTiffPixels = 100 * 1000 * 1000;
    constexpr int MaxTiffEdge = 32768;
    if (pixels.isEmpty() || pixels.width() > MaxTiffEdge || pixels.height() > MaxTiffEdge
        || qint64(pixels.width()) * pixels.height() > MaxTiffPixels)
        return false;

    const CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr);
    if (!properties)
        return false;
    const auto releaseProperties = qScopeGuard([properties] { CFRelease(properties); });
    NSDictionary *metadata = (NSDictionary *)properties;
    id depth = metadata[(id)kCGImagePropertyDepth];
    id model = metadata[(id)kCGImagePropertyColorModel];
    const bool supportedModel = [(NSString *)kCGImagePropertyColorModelRGB isEqual:model] ||
            [(NSString *)kCGImagePropertyColorModelGray isEqual:model] ||
            [(NSString *)kCGImagePropertyColorModelCMYK isEqual:model];
    if (!supportedModel || [@YES isEqual:metadata[(id)kCGImagePropertyIsFloat]])
        return false;
    // Charge even gray input as four 16-bit samples: ImageIO can promote it
    // while transforming, before reducing to the target thumbnail dimensions.
    constexpr qint64 MaxHighDepthBytes = 512LL * 1024 * 1024;
    return [@8 isEqual:depth]
            || ([@16 isEqual:depth]
                && qint64(pixels.width()) * pixels.height() * 8 <= MaxHighDepthBytes);
}

static QImage readEmbeddedRawStripThumbnail(CGImageSourceRef source, int longestEdge)
{
    const auto thumbnail = copyEmbeddedRawThumbnail(source, longestEdge);
    if (!thumbnail)
        return { };
    const auto releaseThumbnail = qScopeGuard([thumbnail] { CGImageRelease(thumbnail); });
    return imageFromCGImage(thumbnail, longestEdge);
}

static QImage developKodakRaw(CFURLRef url, const int longestEdge = 0)
{
    const auto developed = copyDevelopedKodakRaw(url, longestEdge > 0, QvAsync::isCanceled);
    if (!developed)
        return { };
    const auto releaseImage = qScopeGuard([developed] { CGImageRelease(developed); });
    return imageFromCGImage(developed, longestEdge);
}

// Image I/O interprets legacy 24-bit DDS bytes as RGB regardless of the
// header's channel masks. Read the two standard byte-aligned layouts directly.
static QImage readLegacyRgbDds(const QString &path, const quint64 maxPixels)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return { };
    const QByteArray header = file.read(128);
    if (header.size() != 128 || !header.startsWith("DDS "))
        return { };
    const auto field = [&](int offset) {
        return qFromLittleEndian<quint32>(header.constData() + offset);
    };
    const quint32 width = field(16);
    const quint32 height = field(12);
    const bool bgr = field(92) == 0xff0000 && field(100) == 0xff;
    const bool rgb = field(92) == 0xff && field(100) == 0xff0000;
    if (field(4) != 124 || field(76) != 32 || field(80) != 0x40 || field(88) != 24
        || field(96) != 0xff00 || (!bgr && !rgb) || !width || !height
        || quint64(width) * height > maxPixels || width > INT_MAX / 3 || height > INT_MAX)
        return { };

    const qint64 rowBytes = qint64(width) * 3;
    const qint64 stride = (field(8) & 0x8) ? field(20) : rowBytes;
    if (stride < rowBytes || stride > (file.size() - header.size()) / height)
        return { };
    QImage image(int(width), int(height), bgr ? QImage::Format_BGR888 : QImage::Format_RGB888);
    if (image.isNull())
        return { };
    for (quint32 y = 0; y < height; ++y) {
        if (QvAsync::isCanceled()
            || file.read(reinterpret_cast<char *>(image.scanLine(int(y))), rowBytes) != rowBytes
            || (stride != rowBytes && !file.seek(file.pos() + stride - rowBytes)))
            return { };
    }
    image.setColorSpace(QColorSpace::SRgb);
    return image;
}

namespace {
QByteArray photoshopResources(QFile &file, bool tiff)
{
    quint64 offset = 0;
    quint32 length = 0;
    if (tiff) {
        TiffReader reader{ file.handle(), quint64(file.size()) };
        const auto entries = reader.directoryEntries(reader.primaryDirectory());
        if (entries.empty() || reader.longValue(entries.data() + entries.size() - 4) != 0)
            return { };
        for (size_t i = 0; i + 12 <= entries.size(); i += 12) {
            const auto *entry = entries.data() + i;
            if (reader.shortValue(entry) != 34377)
                continue;
            if (length || reader.shortValue(entry + 2) != 1)
                return { };
            length = reader.longValue(entry + 4);
            offset = reader.longValue(entry + 8);
        }
    } else {
        // PSD and PSB both use 32-bit lengths for these first two sections.
        const auto header = file.read(30);
        if (header.size() != 30 || !header.startsWith("8BPS"))
            return { };
        const auto version = qFromBigEndian<quint16>(header.constData() + 4);
        if (version != 1 && version != 2)
            return { };
        const auto colorBytes = qFromBigEndian<quint32>(header.constData() + 26);
        if (!file.seek(30LL + colorBytes))
            return { };
        const auto field = file.read(4);
        if (field.size() != 4)
            return { };
        length = qFromBigEndian<quint32>(field.constData());
        offset = file.pos();
    }
    if (length < 40 || length > 4 * 1024 * 1024 || offset + length > quint64(file.size())
        || !file.seek(qint64(offset)))
        return { };
    auto data = file.read(length);
    return data.size() == length ? data : QByteArray();
}

QImage photoshopThumbnail(const QString &path, CGImageSourceRef container, const QSize &source,
                          int edge, quint64 budget)
{
    const auto type = CGImageSourceGetType(container);
    const bool tiff = type && CFEqual(type, CFSTR("public.tiff"));
    if (!type || (!tiff && !CFEqual(type, CFSTR("com.adobe.photoshop-image")))
        || budget < 32 * 1024 * 1024 || CGImageSourceGetCount(container) != 1
        || sourceOrientation(container) != kCGImagePropertyOrientationUp || QvAsync::isCanceled())
        return { };

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return { };
    const auto resources = photoshopResources(file, tiff);
    QByteArrayView blocks(resources);
    // 8BIM resource names and payloads are padded independently to even lengths.
    while (blocks.size() >= 12 && !QvAsync::isCanceled()) {
        if (!blocks.startsWith("8BIM"))
            return { };
        const auto id = qFromBigEndian<quint16>(blocks.data() + 4);
        const int nameBytes = (uchar(blocks[6]) + 2) & ~1;
        const int header = 6 + nameBytes + 4;
        if (header > blocks.size())
            return { };
        const auto length = qFromBigEndian<quint32>(blocks.data() + header - 4);
        const qint64 next = header + qint64(length) + (length & 1);
        if (next > blocks.size())
            return { };
        if (id != 1036) {
            blocks = blocks.sliced(next);
            continue;
        }

        // Resource 1036 is RGB, unlike the older BGR resource 1033.
        const auto *data = blocks.data() + header;
        if (length < 32 || qFromBigEndian<quint32>(data) != 1
            || qFromBigEndian<quint16>(data + 28) != 0xffd8
            || qFromBigEndian<quint16>(data + length - 2) != 0xffd9
            || qFromBigEndian<quint32>(data + 20) != length - 28
            || qFromBigEndian<quint16>(data + 24) != 24 || qFromBigEndian<quint16>(data + 26) != 1)
            return { };
        const auto width = qFromBigEndian<quint32>(data + 4);
        const auto height = qFromBigEndian<quint32>(data + 8);
        // At 2x scale the embedded JPEG must cover at least the logical edge.
        if (!width || !height || width > 1024 || height > 1024
            || 2 * qMax(width, height) < quint32(edge)
            || std::abs(double(width) * source.height() / (double(height) * source.width()) - 1)
                    > 0.04)
            return { };

        QBuffer buffer;
        buffer.setData(QByteArray::fromRawData(data + 28, length - 28));
        buffer.open(QIODevice::ReadOnly);
        QImageReader jpeg(&buffer, "JPEG");
        jpeg.setAutoDetectImageFormat(false);
        const QSize expected{ int(width), int(height) };
        if (jpeg.size() != expected || QvAsync::isCanceled())
            return { };
        auto image = jpeg.read();
        if (image.size() != expected)
            return { };
        return qMax(image.width(), image.height()) > edge
                ? image.scaled(edge, edge, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                : image;
    }
    return { };
}
} // namespace

QImage QVCocoaFunctions::readThumbnail(const QString &path, const int longestEdge,
                                       const qint64 fileBytes, bool &allowQtFallback, bool &limited,
                                       quint64 workingBudget, bool *rawDeferred)
{
    if (rawDeferred)
        *rawDeferred = false;
    constexpr qint64 MaxThumbnailFileBytes = 256 * 1024 * 1024;
    constexpr qint64 MaxTiffThumbnailFileBytes = 512 * 1024 * 1024;
    constexpr qint64 MaxThumbnailEPSBytes = 16 * 1024 * 1024;
    constexpr qint64 MaxNativeThumbnailPixels = 64 * 1000 * 1000;
    constexpr qint64 MaxRawThumbnailPixels = 64 * 1000 * 1000;
    constexpr qint64 MaxWebpThumbnailPixels = 64 * 1000 * 1000;
    constexpr qint64 MaxOtherThumbnailPixels = 8 * 1000 * 1000;

    @autoreleasepool {
        if (isEPSFilename(path)) {
            allowQtFallback = false;
            if (fileBytes <= MaxThumbnailEPSBytes)
                return readEPS(path, longestEdge, false).image;
            limited = true;
            return { };
        }

        if (auto png = readLargePngThumbnail(path, longestEdge, MaxThumbnailFileBytes,
                                             MaxNativeThumbnailPixels, limited)) {
            allowQtFallback = false;
            return std::move(*png);
        }
        const bool largeFile = fileBytes > MaxThumbnailFileBytes;
        const auto suffix = QFileInfo(path).suffix().toLower();
        if (largeFile) {
            allowQtFallback = false;
            // NEFX is nearly a gigabyte in the sample corpus. ImageIO can
            // seek directly to its small embedded preview.
            const bool embeddedOnly = suffix == "nefx" || suffix == "axr";
            if ((!embeddedOnly && fileBytes > MaxTiffThumbnailFileBytes)
                || !hasTiffSignature(path)) {
                limited = true;
                return { };
            }
        }

        NSURL *url = [NSURL fileURLWithPath:path.toNSString()];
        if (suffix == "axr") {
            allowQtFallback = false;
            const auto preview = copySonyAXRPreview((CFURLRef)url, longestEdge);
            if (!preview)
                return { };
            const auto releasePreview = qScopeGuard([preview] { CGImageRelease(preview); });
            return imageFromCGImage(preview, longestEdge);
        }
        CGImageSourceRef source =
                CGImageSourceCreateWithURL((CFURLRef)url,
                                           (CFDictionaryRef)
                                                   @{(id)kCGImageSourceShouldCache : @NO});
        if (!source)
            return suffix == "dcr" && !largeFile ? developKodakRaw((CFURLRef)url, longestEdge)
                                                 : QImage();
        const auto releaseSource = qScopeGuard([source] { CFRelease(source); });

        const CFStringRef type = CGImageSourceGetType(source);
        if (type && CFEqual(type, CFSTR("public.svg-image")))
            return { }; // Use the SVG renderer shared with the main view.
        const auto embeddedPreview = [&] {
            if (QvAsync::isCanceled())
                return QImage();
            // Some Nikon previews have transposed axes relative to the sensor.
            // Match the correction in the main RAW view even when a low
            // working budget selects the embedded image instead of CIRAWFilter.
            const QSize expected = suffix == "nef"
                    ? orientedPixelSize(sourcePixelSize(source), sourceOrientation(source))
                    : QSize();
            auto preview = readEmbeddedRawStripThumbnail(source, longestEdge);
            if (!preview.isNull() && !expected.isEmpty() && expected.width() != expected.height()
                && preview.width() != preview.height()
                && (expected.width() > expected.height()) != (preview.width() > preview.height()))
                preview = preview.transformed(QTransform().rotate(90));
            return preview;
        };
        const auto embeddedFallback = [&] {
            const auto embedded = embeddedPreview();
            if (QvAsync::isCanceled())
                return QImage();
            return embedded.isNull() && suffix == "dcr"
                    ? developKodakRaw((CFURLRef)url, longestEdge)
                    : embedded;
        };
        if (!type)
            return suffix == "dcr" && !largeFile ? embeddedFallback() : QImage();
        const bool tiff = CFEqual(type, CFSTR("public.tiff"));
        if (isRawImageType(type)) {
            allowQtFallback = false;
            const QSize pixels = sourcePixelSize(source);
            const auto rawCost = ImageDecoding::estimate(pixels, 16, 64);
            const bool embeddedOnly = largeFile || rawCost.bytes > workingBudget
                    || qint64(pixels.width()) * pixels.height() > MaxRawThumbnailPixels;
            if (embeddedOnly || rawDeferred) {
                // Even thumbnail-scale development can stall the compositor.
                // Under a hard limit the embedded image is already final.
                // A miss can still need a heavy fallback, so defer that too.
                const auto embedded = embeddedPreview();
                limited = embeddedOnly && embedded.isNull();
                if (rawDeferred)
                    *rawDeferred = !embeddedOnly || limited;
                return embedded;
            }
            CIRAWFilter *filter = pixels.isEmpty() ? nil : [CIRAWFilter filterWithImageURL:url];
            if (!filter)
                return embeddedFallback();

            filter.orientation = sourceOrientation(source, 0);
            filter.draftModeEnabled = YES;
            filter.extendedDynamicRangeAmount = 0.0F;
            const CGFloat longestSourceEdge = std::max(pixels.width(), pixels.height());
            filter.scaleFactor = std::min<CGFloat>(1, longestEdge / longestSourceEdge);
            if (QvAsync::isCanceled())
                return { };

            CIContext *context = [CIContext contextWithOptions:@{
                kCIContextCacheIntermediates : @NO
            }];
            CGColorSpaceRef space = colorSyncSrgbColorSpace();
            const auto releaseSpace = qScopeGuard([space] { CGColorSpaceRelease(space); });
            // Camera previews can have their own axes and framing. Use the
            // same oriented RAW graph as the main view, at thumbnail scale.
            QImage thumbnail = imageFromCIImage(filter.outputImage, context, space, longestEdge);
            if (thumbnail.isNull() && !QvAsync::isCanceled()) {
                filter.draftModeEnabled = NO;
                thumbnail = imageFromCIImage(filter.outputImage, context, space, longestEdge);
            }
            return thumbnail.isNull() ? embeddedFallback() : thumbnail;
        }
        if (suffix == "dcr" && !largeFile) {
            const auto developed = developKodakRaw((CFURLRef)url, longestEdge);
            if (!developed.isNull())
                return developed;
        }
        if (largeFile && !tiff)
            return { };

        UTType *imageType = [UTType typeWithIdentifier:(NSString *)type];
        const bool heif = [imageType conformsToType:UTTypeHEIF] ||
                [imageType conformsToType:UTTypeHEIC] || [imageType conformsToType:UTTypeHEICS];
        const bool subsampled = heif || CFEqual(type, CFSTR("public.jpeg"))
                || CFEqual(type, CFSTR("public.png")) || tiff;
        const size_t index = heif ? CGImageSourceGetPrimaryImageIndex(source) : 0;
        const bool webp = CFEqual(type, CFSTR("org.webmproject.webp"));
        const QSize pixels = sourcePixelSize(source, index);
        if (pixels.isEmpty())
            return webp ? readSimpleLosslessWebpThumbnail(path, longestEdge, MaxWebpThumbnailPixels)
                        : QImage();

        // The conversion panel calls this decoder directly, without the strip's proxy pass.
        if (auto preview = photoshopThumbnail(path, source, pixels, longestEdge, workingBudget);
            !preview.isNull())
            return preview;

        int subsampleFactor = 1;
        if (subsampled) {
            const int longestSourceEdge = qMax(pixels.width(), pixels.height());
            for (const int factor : { 8, 4, 2 }) {
                if (longestSourceEdge / factor >= longestEdge) {
                    subsampleFactor = factor;
                    break;
                }
            }
        }
        const qint64 maxPixels = webp ? MaxWebpThumbnailPixels
                : subsampled          ? MaxNativeThumbnailPixels
                                      : MaxOtherThumbnailPixels;
        const qint64 sourcePixels = qint64(pixels.width()) * pixels.height();
        // ImageIO can materialize intermediate images before the final scale.
        // JPEG subsampling is native to the decoder. TIFF and PNG may inflate
        // the full source even when a thumbnail was requested.
        const bool jpeg = CFEqual(type, CFSTR("public.jpeg"));
        const auto decodedSize = jpeg ? QSize((pixels.width() - 1) / subsampleFactor + 1,
                                              (pixels.height() - 1) / subsampleFactor + 1)
                                      : pixels;
        const auto footprint = ImageDecoding::estimate(decodedSize, 8, 64);
        if (footprint.state != ImageDecoding::SizeState::Known || footprint.bytes > workingBudget) {
            limited = true;
            return { };
        }
        if (tiff && (largeFile || sourcePixels > maxPixels)) {
            // ImageIO can decode a full-sized intermediate despite the subsample
            // request. Admit only bounded 8-bit sources on this exceptional path.
            allowQtFallback = false;
            if (!allowsLargeTiffThumbnail(source, pixels)) {
                limited = true;
                return { };
            }
            if (QvAsync::isCanceled())
                return { };
        } else if (sourcePixels > maxPixels) {
            limited = true;
            return { };
        }

        if (CFEqual(type, CFSTR("com.microsoft.dds"))) {
            const auto decoded = readLegacyRgbDds(path, MaxOtherThumbnailPixels);
            if (!decoded.isNull()) {
                allowQtFallback = false;
                return qMax(decoded.width(), decoded.height()) > longestEdge
                        ? decoded.scaled(longestEdge, longestEdge, Qt::KeepAspectRatio,
                                         Qt::SmoothTransformation)
                        : decoded;
            }
        }

        NSMutableDictionary *options = [@{
            (id)kCGImageSourceCreateThumbnailFromImageAlways : @YES,
            (id)kCGImageSourceCreateThumbnailWithTransform :
                    @(!CFEqual(type, CFSTR("org.khronos.astc"))),
            (id)kCGImageSourceThumbnailMaxPixelSize : @(longestEdge),
            (id)kCGImageSourceDecodeRequest : (id)kCGImageSourceDecodeToSDR,
        } mutableCopy];
        if (subsampleFactor > 1)
            options[(id)kCGImageSourceSubsampleFactor] = @(subsampleFactor);
        CGImageRef thumbnail =
                CGImageSourceCreateThumbnailAtIndex(source, index, (CFDictionaryRef)options);
        [options release];
        if (!thumbnail)
            return webp ? readSimpleLosslessWebpThumbnail(path, longestEdge, MaxWebpThumbnailPixels)
                        : QImage();
        const auto releaseThumbnail = qScopeGuard([thumbnail] { CGImageRelease(thumbnail); });
        return imageFromCGImage(thumbnail, longestEdge);
    }
}

QList<QByteArray> QVCocoaFunctions::getAdditionalImageFormats()
{
    QList<QByteArray> formats;
    for (const auto identifier : imageIOTypeIdentifiers()) {
        for (const auto &format : typeTags(identifier, UTTagClassFilenameExtension)) {
            if (!formats.contains(format))
                formats.append(format);
        }
        CFRelease(identifier);
    }

    // EPS is a document UTI rather than an Image I/O image-source UTI on
    // current macOS releases. The native bridge renders its PostScript program
    // through Ghostscript, so expose the conventional filename aliases through
    // the same registry consumed by Settings and folder enumeration.
    for (const QByteArray &format :
         { QByteArrayLiteral("eps"), QByteArrayLiteral("epsf"), QByteArrayLiteral("epsi"),
           QByteArrayLiteral("pfm"), QByteArrayLiteral("axr"), QByteArrayLiteral("dcr") }) {
        if (!formats.contains(format))
            formats.append(format);
    }
    return formats;
}

QList<QString> QVCocoaFunctions::getAdditionalImageMimeTypes()
{
    QList<QString> mimeTypes;
    for (const auto identifier : imageIOTypeIdentifiers()) {
        for (const auto &mimeType : typeTags(identifier, UTTagClassMIMEType)) {
            const QString value = QString::fromUtf8(mimeType);
            if (!value.isEmpty() && !mimeTypes.contains(value))
                mimeTypes.append(value);
        }
        CFRelease(identifier);
    }
    return mimeTypes;
}

bool QVCocoaFunctions::supportsAdditionalImageFormat(const QByteArray &format)
{
    QByteArray normalized = normalizedExtension(format);
    if (normalized == "avifs")
        normalized = "avif";
    if (normalized == "eps" || normalized == "epsf" || normalized == "epsi" || normalized == "pfm"
        || normalized == "axr" || normalized == "dcr")
        return true;
    for (const auto identifier : imageIOTypeIdentifiers()) {
        const bool supported =
                typeTags(identifier, UTTagClassFilenameExtension).contains(normalized);
        CFRelease(identifier);
        if (supported) {
            return true;
        }
    }

    return false;
}

namespace {
class NativePDFVectorDocument final : public QvImage::PDFVectorDocument
{
public:
    explicit NativePDFVectorDocument(const QByteArray &pdfData);
    ~NativePDFVectorDocument() override;
    bool isValid() const override;
    QImage renderTile(const QSizeF &logicalPageSize, const QRectF &sourceRect,
                      const QSize &pixelSize, QString *errorString) const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

struct NativePDFVectorDocument::Impl
{
    explicit Impl(const QByteArray &bytes) : sourceData(bytes)
    {
        data = CFDataCreateWithBytesNoCopy(
                kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(sourceData.constData()),
                static_cast<CFIndex>(sourceData.size()), kCFAllocatorNull);
        if (!data)
            return;
        CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
        if (!provider)
            return;
        document = CGPDFDocumentCreateWithProvider(provider);
        CGDataProviderRelease(provider);
        if (!document || !CGPDFDocumentGetPage(document, 1))
            return;
        drawingBox = kCGPDFCropBox;
        if (CGRectIsEmpty(CGPDFPageGetBoxRect(CGPDFDocumentGetPage(document, 1), drawingBox))) {
            drawingBox = kCGPDFMediaBox;
        }
        valid = !CGRectIsEmpty(CGPDFPageGetBoxRect(CGPDFDocumentGetPage(document, 1), drawingBox));
    }

    ~Impl()
    {
        if (document)
            CGPDFDocumentRelease(document);
        if (data)
            CFRelease(data);
    }

    QByteArray sourceData;
    CFDataRef data{ nullptr };
    CGPDFDocumentRef document{ nullptr };
    CGPDFBox drawingBox{ kCGPDFCropBox };
    bool valid{ false };
    mutable std::mutex renderMutex;
};

NativePDFVectorDocument::NativePDFVectorDocument(const QByteArray &pdfData)
    : impl(std::make_unique<Impl>(pdfData))
{
}

NativePDFVectorDocument::~NativePDFVectorDocument() = default;

bool NativePDFVectorDocument::isValid() const
{
    return impl && impl->valid;
}

QImage NativePDFVectorDocument::renderTile(const QSizeF &logicalPageSize, const QRectF &sourceRect,
                                           const QSize &pixelSize, QString *errorString) const
{
    const auto fail = [errorString](const QString &message) {
        if (errorString)
            *errorString = message;
        return QImage();
    };
    if (errorString)
        errorString->clear();

    const QRectF pageRect(QPointF(), logicalPageSize);
    const QRectF clippedSource = sourceRect.intersected(pageRect);
    if (!isValid() || !logicalPageSize.isValid() || logicalPageSize.isEmpty()
        || clippedSource.isEmpty() || pixelSize.isEmpty()) {
        return fail(QStringLiteral("The vector PDF tile request is invalid"));
    }
    if (static_cast<quint64>(pixelSize.width()) * static_cast<quint64>(pixelSize.height())
        > MaxEPSRenderedPixels) {
        return fail(QStringLiteral("The vector PDF tile exceeds the safety limit"));
    }

    // Core Graphics PDF objects are immutable for this use, but their thread
    // safety is not part of the public contract. Serialize access to the
    // retained document so a future second tile worker cannot race page
    // lookup or CGContextDrawPDFPage.
    const std::lock_guard<std::mutex> lock(impl->renderMutex);
    CGPDFPageRef page = CGPDFDocumentGetPage(impl->document, 1);

    QImage tile(pixelSize, pdfRasterFormat());
    if (tile.isNull())
        return fail(QStringLiteral("The vector PDF tile could not be allocated"));
    tile.fill(Qt::transparent);

    CGColorSpaceRef colorSpace = pdfRasterColorSpace();
    CGContextRef context = CGBitmapContextCreate(
            tile.bits(), static_cast<size_t>(pixelSize.width()),
            static_cast<size_t>(pixelSize.height()), pdfRasterComponentBits(),
            static_cast<size_t>(tile.bytesPerLine()), colorSpace, pdfRasterBitmapInfo());
    CGColorSpaceRelease(colorSpace);
    if (!context)
        return fail(QStringLiteral("The vector PDF tile context could not be created"));

    // First establish the full logical page exactly as imageFromPDFPage does,
    // then translate the requested local rectangle to the tile origin.  The
    // final bitmap dimensions come from QPainter's device transform, so this
    // is final-device rasterization rather than a persistent zoomed image.
    CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
    CGContextScaleCTM(context, static_cast<CGFloat>(pixelSize.width()) / sourceRect.width(),
                      static_cast<CGFloat>(pixelSize.height()) / sourceRect.height());
    // QGraphicsItem uses a top-left origin while a PDF destination uses a
    // bottom-left origin.  Convert the exposed item's vertical interval to
    // its matching Quartz interval before translating it to the tile origin.
    const qreal quartzSourceBottom = logicalPageSize.height() - sourceRect.bottom();
    CGContextTranslateCTM(context, -sourceRect.left(), -quartzSourceBottom);
    const CGRect logicalDestination =
            CGRectMake(0, 0, logicalPageSize.width(), logicalPageSize.height());
    // A device-aligned tile can extend a fraction of a pixel past the page.
    // Keep that margin transparent without stretching the artwork to fill it.
    CGContextClipToRect(context, logicalDestination);
    CGContextConcatCTM(
            context,
            CGPDFPageGetDrawingTransform(page, impl->drawingBox, logicalDestination, 0, true));
    CGContextDrawPDFPage(context, page);
    CGContextRelease(context);
    tile.setColorSpace(pdfRasterQColorSpace());
    return tile;
}

} // namespace

QVCocoaFunctions::PDFVectorDocumentPtr
QVCocoaFunctions::createPDFVectorDocument(const QByteArray &pdfData, QString *errorString)
{
    if (errorString)
        errorString->clear();
    if (pdfData.isEmpty()) {
        if (errorString)
            *errorString = QStringLiteral("The vector PDF data is empty");
        return { };
    }
    const auto document = std::make_shared<NativePDFVectorDocument>(pdfData);
    if (!document->isValid()) {
        if (errorString)
            *errorString = QStringLiteral("The vector PDF document is invalid");
        return { };
    }
    return document;
}

QImage QVCocoaFunctions::renderPDFVectorTile(const QByteArray &pdfData,
                                             const QSizeF &logicalPageSize,
                                             const QRectF &sourceRect, const QSize &pixelSize,
                                             QString *errorString)
{
    const PDFVectorDocumentPtr document = createPDFVectorDocument(pdfData, errorString);
    return document ? document->renderTile(logicalPageSize, sourceRect, pixelSize, errorString)
                    : QImage();
}

bool QVCocoaFunctions::requiresBoundedSDRProvider(const QSize &size, int bitsPerComponent)
{
    if (!size.isValid() || size.isEmpty())
        return false;
    const quint64 componentBytes = bitsPerComponent > 16 ? 4 : bitsPerComponent > 8 ? 2 : 1;
    const quint64 pixels = quint64(size.width()) * quint64(size.height());
    return pixels > quint64(std::numeric_limits<qint32>::max()) / (4 * componentBytes);
}

QVCocoaFunctions::SDRImagePtr QVCocoaFunctions::createSDRImage(QImage image, const bool hasAlpha)
{
    if (image.isNull())
        return { };
    auto native = std::make_shared<NativeSDRImage>(std::move(image), hasAlpha);
    return native->sourceTiles().isEmpty() ? SDRImagePtr{ } : native;
}

QImage QVCocoaFunctions::copySDRImage(const SDRImagePtr &opaque)
{
    const auto image = std::dynamic_pointer_cast<const NativeSDRImage>(opaque);
    return image ? image->copyImage() : QImage();
}

QImage QVCocoaFunctions::copyHDRImage(const HDRImagePtr &opaque)
{
    const auto image = std::dynamic_pointer_cast<const NativeMetalImageGraph>(opaque);
    if (!image)
        return { };
    @autoreleasepool {
        CGColorSpaceRef output = colorSyncDisplayP3ColorSpace(false);
        CGColorSpaceRef working = colorSyncDisplayP3ColorSpace(true);
        CIContext *context = metalCIContext(working, output);
        QImage result = imageFromCIImage(image->sdrCIImage(), context, output, 0);
        if (output)
            CGColorSpaceRelease(output);
        if (working)
            CGColorSpaceRelease(working);
        return result;
    }
}
#ifdef FOVELLE_HDR_SURFACE_TESTING
QVector<float> QVCocoaFunctions::probeSDRImagePixels(const SDRImagePtr &opaque,
                                                     const QColorSpace &space)
{
    const auto image = std::dynamic_pointer_cast<const NativeSDRImage>(opaque);
    if (!image || image->sourceTiles().size() != 1)
        return { };
    const auto &tile = image->sourceTiles().first();
    const QSize size = image->pixelSize();
    QVector<float> pixels(size.width() * size.height() * 4);
    const QByteArray icc = space.iccProfile();
    CFDataRef data =
            CFDataCreate(nullptr, reinterpret_cast<const UInt8 *>(icc.constData()), icc.size());
    CGColorSpaceRef output = CGColorSpaceCreateWithICCData(data);
    CFRelease(data);
    if (!output)
        return { };
    @autoreleasepool {
        CIContext *context = [CIContext contextWithOptions:@{
            (id)kCIContextWorkingFormat : @(kCIFormatRGBAf),
            (id)kCIContextUseSoftwareRenderer : @NO
        }];
        [context render:tile.image
                  toBitmap:pixels.data()
                  rowBytes:size.width() * 4 * sizeof(float)
                    bounds:tile.image.extent
                    format:kCIFormatRGBAf
                colorSpace:output];
    }
    CGColorSpaceRelease(output);
    return pixels;
}
#endif

namespace {
struct MpoSpan
{
    qint64 offset = 0;
    qint64 length = 0;
};

QList<MpoSpan> mpIndex(const QByteArray &tiff, qint64 tiffPosition, qint64 fileSize)
{
    if (tiff.size() < 8)
        return { };
    const auto order = tiff.left(2);
    if (order != "II" && order != "MM")
        return { };
    const auto read16 = [&](qsizetype offset) {
        return order == "II" ? qFromLittleEndian<quint16>(tiff.constData() + offset)
                             : qFromBigEndian<quint16>(tiff.constData() + offset);
    };
    const auto read32 = [&](qsizetype offset) {
        return order == "II" ? qFromLittleEndian<quint32>(tiff.constData() + offset)
                             : qFromBigEndian<quint32>(tiff.constData() + offset);
    };
    if (read16(2) != 42)
        return { };
    const qsizetype directory = read32(4);
    if (directory < 8 || directory > tiff.size() - 2)
        return { };
    const int tags = read16(directory);
    if (tags > (tiff.size() - directory - 2) / 12)
        return { };
    quint32 count = 0;
    qsizetype entries = 0;
    qsizetype entryBytes = 0;
    for (int tag = 0; tag < tags; ++tag) {
        const qsizetype field = directory + 2 + tag * 12;
        if (read16(field) == 0xb001 && read16(field + 2) == 4 && read32(field + 4) == 1)
            count = read32(field + 8);
        else if (read16(field) == 0xb002 && read16(field + 2) == 7) {
            entryBytes = read32(field + 4);
            entries = read32(field + 8);
        }
    }
    if (entries < 8 || entries > tiff.size() || entryBytes > tiff.size() - entries
        || quint64(count) * 16 != quint64(entryBytes) || count == 0)
        return { };

    QList<MpoSpan> images;
    for (quint32 index = 0; index < count; ++index) {
        const auto entry = entries + index * 16;
        const auto flags = read32(entry);
        const auto type = flags & 0xffffffU;
        // MPF defines two large-thumbnail types. Multi-angle, disparity
        // (stereo), panorama and undefined JPEG images are browseable.
        if ((flags & 0x07000000U) || type == 0x010001 || type == 0x010002)
            continue;
        const qint64 length = read32(entry + 4);
        const qint64 relativeOffset = read32(entry + 8);
        const qint64 offset = index == 0 && relativeOffset == 0 ? 0 : tiffPosition + relativeOffset;
        if ((index > 0 && relativeOffset == 0) || offset > fileSize || length < 4
            || length > fileSize - offset)
            continue;
        images.append({ offset, length });
    }
    return images;
}

QList<MpoSpan> readMpoSpans(QFile &file)
{
    if (file.read(2) != QByteArray::fromHex("ffd8"))
        return { };
    constexpr qint64 maxMarkerScan = 1024 * 1024;
    while (file.pos() < maxMarkerScan && !QvAsync::isCanceled()) {
        if (file.read(1) != QByteArray(1, char(0xff)))
            break;
        char marker = 0;
        do {
            if (!file.getChar(&marker))
                return { };
        } while (uchar(marker) == 0xff);
        if (uchar(marker) == 0xda || uchar(marker) == 0xd9)
            break;
        const auto lengthBytes = file.read(2);
        if (lengthBytes.size() != 2)
            break;
        const auto length = qFromBigEndian<quint16>(lengthBytes.constData());
        if (length < 2 || length - 2 > file.size() - file.pos())
            break;
        const auto next = file.pos() + length - 2;
        if (uchar(marker) == 0xe2 && length >= 14 && file.read(4) == QByteArray("MPF\0", 4)) {
            const auto tiffPosition = file.pos();
            return mpIndex(file.read(length - 6), tiffPosition, file.size());
        }
        if (!file.seek(next))
            break;
    }
    return { };
}

struct MpoProvider
{
    explicit MpoProvider(const QString &path) : file(path) { }

    QFile file;
    MpoSpan span;
    std::mutex mutex;
};

CGImageSourceRef selectMpoJpeg(const QString &path, int requested, int &count, int &selected)
{
    auto provider = std::make_unique<MpoProvider>(path);
    if (!provider->file.open(QIODevice::ReadOnly))
        return nullptr;
    const auto spans = readMpoSpans(provider->file);
    if (spans.isEmpty())
        return nullptr;
    count = int(spans.size());
    selected = qBound(0, requested, count - 1);
    provider->span = spans.at(selected);

    const CGDataProviderDirectCallbacks callbacks{
        0, nullptr, nullptr,
        [](void *context, void *buffer, off_t position, size_t length) -> size_t {
            auto &state = *static_cast<MpoProvider *>(context);
            std::lock_guard lock(state.mutex);
            if (position < 0 || position >= state.span.length
                || !state.file.seek(state.span.offset + position))
                return 0;
            const auto bounded = qMin(quint64(length), quint64(state.span.length - position));
            return size_t(
                    qMax<qint64>(0, state.file.read(static_cast<char *>(buffer), qint64(bounded))));
        },
        [](void *context) { delete static_cast<MpoProvider *>(context); }
    };
    const auto data = CGDataProviderCreateDirect(provider.get(), provider->span.length, &callbacks);
    if (!data)
        return nullptr;
    provider.release();
    const auto release = qScopeGuard([data] { CGDataProviderRelease(data); });
    return CGImageSourceCreateWithDataProvider(data, nullptr);
}

CGImageSourceRef openImageSource(const QString &path, CFURLRef url, int requested, int &mpoCount,
                                 int &mpoIndex)
{
    const auto source = CGImageSourceCreateWithURL(url, nullptr);
    const auto type = source ? CGImageSourceGetType(source) : nullptr;
    // Older Image I/O versions may identify an MPO as its primary JPEG.
    if (type
        && (CFEqual(type, CFSTR("public.mpo-image"))
            || (CFEqual(type, CFSTR("public.jpeg"))
                && QFileInfo(path).suffix().compare(QStringLiteral("mpo"), Qt::CaseInsensitive)
                        == 0))) {
        if (const auto jpeg = selectMpoJpeg(path, requested, mpoCount, mpoIndex)) {
            CFRelease(source);
            return jpeg;
        }
        mpoCount = 0;
    }
    return source;
}

enum class ProbePurpose { Full, Proxy };
QVCocoaFunctions::ImageProbe imageIOProbe(CGImageSourceRef source, int requestedIndex,
                                          ProbePurpose purpose = ProbePurpose::Full)
{
    QVCocoaFunctions::ImageProbe plan;
    const auto type = source ? CGImageSourceGetType(source) : nullptr;
    if (!type)
        return plan;
    plan.recognized = true;
    plan.isSvg = CFEqual(type, CFSTR("public.svg-image"));
    const size_t count = CGImageSourceGetCount(source);
    const bool heif = isHeifContainer(type);
    const bool raw = isRawImageType(type);
    const bool icon =
            CFEqual(type, CFSTR("com.apple.icns")) || CFEqual(type, CFSTR("com.microsoft.ico"));
    const bool pages =
            CFEqual(type, CFSTR("public.tiff")) || CFEqual(type, CFSTR("public.mpo-image"));
    if (pages && count > 0 && count <= INT_MAX)
        plan.count = int(count);

    size_t index = heif && !isHeifSequence(type) ? CGImageSourceGetPrimaryImageIndex(source) : 0;
    if (requestedIndex >= 0 && requestedIndex < plan.count)
        index = size_t(requestedIndex);
    else if (icon) {
        quint64 largest = 0;
        for (size_t i = 0; i < count && !QvAsync::isCanceled(); ++i) {
            const auto size = sourcePixelSize(source, i);
            const quint64 area = size.isEmpty() ? 0 : quint64(size.width()) * size.height();
            if (area > largest) {
                largest = area;
                index = i;
            }
        }
    }
    plan.index = int(index);
    plan.encodedSize = plan.dimensions.source = sourcePixelSize(source, index);
    const auto orientation = sourceOrientation(source, index);
    plan.orientation = int(orientation);
    plan.dimensions.oriented = orientedPixelSize(plan.dimensions.source, orientation);
    plan.canDownsample =
            CFEqual(type, CFSTR("public.jpeg")) || CFEqual(type, CFSTR("public.mpo-image"));
    // The SDR proxy uses only index, oriented size, SVG and subsampling.
    // Preserve the RAW exclusion even on this short path.
    if (raw)
        plan.dimensions = { };
    if (purpose == ProbePurpose::Proxy)
        return plan;
    if (auto properties = CGImageSourceCopyPropertiesAtIndex(source, index, nullptr)) {
        double depth = 0;
        if (numberFromDictionary(properties, kCGImagePropertyDepth, depth) && depth > 0
            && depth <= 128)
            plan.decoderBits = int(depth);
        CFRelease(properties);
    }
    plan.mayUseHDR = raw || heif || plan.decoderBits > 8;
    if (!plan.mayUseHDR) {
        plan.checkedGainMaps = true;
        plan.appleGainMap =
                hasAuxiliaryImage(source, kCGImageAuxiliaryDataTypeHDRGainMap, &plan.gainMapSize);
        plan.isoGainMap =
                hasAuxiliaryImage(source, kCGImageAuxiliaryDataTypeISOGainMap, &plan.gainMapSize);
        plan.mayUseHDR = plan.appleGainMap || plan.isoGainMap;
    }
    return plan;
}
} // namespace

QVCocoaFunctions::ImageProbe
QVCocoaFunctions::probeImage(const QString &path, int imageIndex,
                             std::shared_ptr<QvImage::NativeProbe> *reuse)
{
    if (reuse)
        reuse->reset();
    if (const auto png = probePngHeader(path)) {
        ImageProbe plan;
        plan.recognized = true;
        plan.dimensions.source =
                png->width > 0 && png->height > 0 && png->width <= INT_MAX && png->height <= INT_MAX
                ? QSize(int(png->width), int(png->height))
                : QSize(0, 1);
        // IHDR is authoritative for encoded axes. Orientation can be in an
        // ancillary chunk, so the proxy/full decoder will resolve those axes.
        plan.decoderBits = png->bitsPerComponent;
        plan.mayUseHDR = plan.decoderBits > 8;
        return plan;
    }
    @autoreleasepool {
        const auto url = (CFURLRef)QUrl::fromLocalFile(path).toNSURL();
        int mpoCount = 0, mpoIndex = 0;
        const auto source = openImageSource(path, url, imageIndex, mpoCount, mpoIndex);
        if (!source)
            return { };
        const auto release = qScopeGuard([source] { CFRelease(source); });
        auto plan = imageIOProbe(source, imageIndex);
        if (reuse) {
            auto saved = std::make_shared<QvImage::NativeProbe>();
            saved->source = (CGImageSourceRef)CFRetain(source);
            saved->plan = plan;
            saved->requested = imageIndex;
            saved->path = path;
            saved->mpoCount = mpoCount;
            saved->mpoIndex = mpoIndex;
            *reuse = std::move(saved);
        }
        if (mpoCount) {
            plan.count = mpoCount;
            plan.index = mpoIndex;
        }
        return plan;
    }
}

QString QVCocoaFunctions::admittedRemoteRasterSuffix(const QString &path)
{
    constexpr double MaxSide = 16384;
    constexpr quint64 MaxFramePixels = 16000000;
    constexpr quint64 MaxTotalPixels = 256000000;
    constexpr size_t MaxFrames = 1024;

    @autoreleasepool {
        const auto url = (CFURLRef)QUrl::fromLocalFile(path).toNSURL();
        const auto source = CGImageSourceCreateWithURL(url, nullptr);
        if (!source)
            return { };
        const auto release = qScopeGuard([source] { CFRelease(source); });
        const auto type = CGImageSourceGetType(source);
        if (!type || CGImageSourceGetStatus(source) != kCGImageStatusComplete)
            return { };

        const auto matchingSuffix = [type] {
            for (const auto &[identifier, suffix] :
                 { std::pair{ CFSTR("public.png"), "png" },
                   std::pair{ CFSTR("public.jpeg"), "jpg" },
                   std::pair{ CFSTR("com.compuserve.gif"), "gif" },
                   std::pair{ CFSTR("org.webmproject.webp"), "webp" },
                   std::pair{ CFSTR("public.tiff"), "tiff" },
                   std::pair{ CFSTR("com.microsoft.bmp"), "bmp" },
                   std::pair{ CFSTR("com.microsoft.ico"), "ico" },
                   std::pair{ CFSTR("com.apple.icns"), "icns" },
                   std::pair{ CFSTR("public.jpeg-2000"), "jp2" },
                   std::pair{ CFSTR("public.avif"), "avif" },
                   std::pair{ CFSTR("public.avis"), "avifs" },
                   std::pair{ CFSTR("public.heic"), "heic" },
                   std::pair{ CFSTR("public.heics"), "heics" },
                   std::pair{ CFSTR("public.heif"), "heif" },
                   std::pair{ CFSTR("com.adobe.raw-image"), "dng" } }) {
                if (CFEqual(type, identifier))
                    return QString::fromLatin1(suffix);
            }
            return QString();
        }();
        if (matchingSuffix.isEmpty())
            return { };

        const size_t count = CGImageSourceGetCount(source);
        if (count == 0 || count > MaxFrames)
            return { };
        if (isHeifSequence(type)) {
            const auto movie = createAnimatedImage(path);
            if (!movie || !movie->isTimed() || movie->frameCount() != int(count))
                return { };
        }

        quint64 total = 0;
        for (size_t index = 0; index < count; ++index) {
            if (QvAsync::isCanceled()
                || CGImageSourceGetStatusAtIndex(source, index) != kCGImageStatusComplete)
                return { };
            const auto properties = CGImageSourceCopyPropertiesAtIndex(source, index, nullptr);
            if (!properties)
                return { };
            const auto releaseProperties = qScopeGuard([properties] { CFRelease(properties); });
            double width = 0, height = 0;
            if (!numberFromDictionary(properties, kCGImagePropertyPixelWidth, width)
                || !numberFromDictionary(properties, kCGImagePropertyPixelHeight, height)
                || !(width >= 1 && width <= MaxSide && height >= 1 && height <= MaxSide))
                return { };
            const quint64 pixels = quint64(std::ceil(width)) * quint64(std::ceil(height));
            if (pixels > MaxFramePixels || pixels > MaxTotalPixels - total)
                return { };
            total += pixels;
        }

        // Some animated containers expose sub-rectangles through frame metadata.
        // Playback still composites those frames onto the full canvas.
        quint32 canvasWidth = 0;
        quint32 canvasHeight = 0;
        if (matchingSuffix == "png") {
            const auto header = probePngHeader(path);
            if (!header)
                return { };
            canvasWidth = header->width;
            canvasHeight = header->height;
        } else if (matchingSuffix == "gif" || matchingSuffix == "webp") {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return { };
            if (matchingSuffix == "gif") {
                const auto header = file.read(10);
                if (header.size() != 10)
                    return { };
                canvasWidth = qFromLittleEndian<quint16>(header.constData() + 6);
                canvasHeight = qFromLittleEndian<quint16>(header.constData() + 8);
            } else {
                const auto header = file.read(64 * 1024);
                WebPBitstreamFeatures features{ };
                if (WebPGetFeatures(reinterpret_cast<const uint8_t *>(header.constData()),
                                    size_t(header.size()), &features)
                    != VP8_STATUS_OK)
                    return { };
                canvasWidth = features.width;
                canvasHeight = features.height;
            }
        } else {
            return matchingSuffix;
        }
        const quint64 canvas = quint64(canvasWidth) * canvasHeight;
        if (!canvas || canvasWidth > MaxSide || canvasHeight > MaxSide || canvas > MaxFramePixels
            || canvas * count > MaxTotalPixels)
            return { };
        return matchingSuffix;
    }
}

QImage QVCocoaFunctions::readImageProxy(const QString &path, int largestDimension,
                                        quint64 availableBytes)
{
    constexpr int imageIndex = -1;
    if (probePngHeader(path))
        return { }; // PNG has no cheap random-access subsampled decode.
    @autoreleasepool {
        const auto url = (CFURLRef)QUrl::fromLocalFile(path).toNSURL();
        int mpoCount = 0, mpoIndex = 0;
        const auto source = openImageSource(path, url, imageIndex, mpoCount, mpoIndex);
        if (!source)
            return { };
        const auto release = qScopeGuard([source] { CFRelease(source); });
        const auto plan = imageIOProbe(source, imageIndex, ProbePurpose::Proxy);
        if (plan.isSvg || plan.dimensions.oriented.isEmpty() || QvAsync::isCanceled())
            return { };
        const auto size = plan.dimensions.oriented;
        const double aspect = double(size.width()) / size.height();
        const auto read = [&](bool downsample, int factor) {
            NSDictionary *options = @{
                (id)kCGImageSourceCreateThumbnailFromImageAlways : @(downsample),
                (id)kCGImageSourceCreateThumbnailWithTransform : @YES,
                (id)kCGImageSourceThumbnailMaxPixelSize : @(largestDimension),
                (id)kCGImageSourceDecodeRequest : (id)kCGImageSourceDecodeToSDR,
                (id)kCGImageSourceSubsampleFactor : @(factor)
            };
            const auto image = CGImageSourceCreateThumbnailAtIndex(source, plan.index,
                                                                   (CFDictionaryRef)options);
            if (!image)
                return QImage();
            const auto releaseImage = qScopeGuard([image] { CGImageRelease(image); });
            const double actual = double(CGImageGetWidth(image)) / CGImageGetHeight(image);
            if (std::abs(actual / aspect - 1) > 0.04)
                return QImage();
            const auto sourceEdge = qMax(size.width(), size.height());
            if (!downsample
                && qMax(CGImageGetWidth(image), CGImageGetHeight(image))
                        < size_t(qMin(largestDimension, sourceEdge) * 3 / 4))
                return QImage();
            return imageFromCGImage(image, largestDimension);
        };
        if (const auto embedded = read(false, 1); !embedded.isNull())
            return embedded;

        // Image I/O does not expose Photoshop resources in some TIFFs.
        if (auto preview = photoshopThumbnail(path, source, size, largestDimension, availableBytes);
            !preview.isNull())
            return preview;

        // Subsampling itself must leave a buffer at least as detailed as
        // the requested rendition when the source has that resolution.
        if (plan.canDownsample) {
            for (const int factor : { 8, 4, 2, 1 }) {
                const QSize pixels((size.width() - 1) / factor + 1,
                                   (size.height() - 1) / factor + 1);
                const auto footprint = ImageDecoding::estimate(pixels, 16, 64);
                if (footprint.state == ImageDecoding::SizeState::Known
                    && footprint.bytes <= availableBytes
                    && (factor == 1 || qMax(pixels.width(), pixels.height()) >= largestDimension))
                    return read(true, factor);
            }
        }
        return { };
    }
}

QSize QVCocoaFunctions::imagePixelSize(const QString &filePath)
{
    const auto plan = probeImage(filePath);
    if (!plan.dimensions.oriented.isEmpty())
        return plan.dimensions.oriented;
    @autoreleasepool {
        const auto url = (CFURLRef)QUrl::fromLocalFile(filePath).toNSURL();
        const auto source = CGImageSourceCreateWithURL(url, nullptr);
        if (!source)
            return plan.dimensions.source;
        const auto release = qScopeGuard([source] { CFRelease(source); });
        const auto encoded =
                plan.dimensions.source.isEmpty() ? sourcePixelSize(source) : plan.dimensions.source;
        return orientedPixelSize(encoded, sourceOrientation(source));
    }
}

static bool readNefxSDR(CGImageSourceRef source, CGImagePropertyOrientation orientation,
                        int proxyLimit, QVCocoaFunctions::NativeImageReadResult &result)
{
    if (QvAsync::isCanceled())
        return false;
    CGImageRef decoded = CGImageSourceCreateImageAtIndex(source, 0, nullptr);
    if (!decoded)
        return false;
    const auto releaseDecoded = qScopeGuard([&] { CGImageRelease(decoded); });
    const CGColorSpaceRef space = CGImageGetColorSpace(decoded);
    if (!space || CGColorSpaceIsHDR(space) || CGColorSpaceUsesExtendedRange(space))
        return false;

    if (orientation != kCGImagePropertyOrientationUp) {
        CFDictionaryRef options = thumbnailOptions(source, 0, false);
        if (!options)
            return false;
        const CGImageRef oriented = CGImageSourceCreateThumbnailAtIndex(source, 0, options);
        CFRelease(options);
        if (!oriented)
            return false;
        CGImageRelease(decoded);
        decoded = oriented;
    }

    // ImageIO's NEFX provider defers the full development until the first
    // pixel access. Materialize once on the loader worker and give the tiled
    // renderer a provider backed by those pixels.
    const CGDataProviderRef lazyProvider = CGImageGetDataProvider(decoded);
    const CFDataRef pixels = lazyProvider ? CGDataProviderCopyData(lazyProvider) : nullptr;
    if (!pixels)
        return false;
    const auto releasePixels = qScopeGuard([pixels] { CFRelease(pixels); });
    const size_t stride = CGImageGetBytesPerRow(decoded);
    if (!stride || CGImageGetHeight(decoded) > size_t(CFDataGetLength(pixels)) / stride
        || CGImageSourceGetStatusAtIndex(source, 0) != kCGImageStatusComplete
        || QvAsync::isCanceled())
        return false;
    const CGDataProviderRef provider = CGDataProviderCreateWithCFData(pixels);
    if (!provider)
        return false;
    const auto releaseProvider = qScopeGuard([provider] { CGDataProviderRelease(provider); });
    const CGImageRef developed =
            CGImageCreate(CGImageGetWidth(decoded), CGImageGetHeight(decoded),
                          CGImageGetBitsPerComponent(decoded), CGImageGetBitsPerPixel(decoded),
                          CGImageGetBytesPerRow(decoded), CGImageGetColorSpace(decoded),
                          CGImageGetBitmapInfo(decoded), provider, CGImageGetDecode(decoded),
                          CGImageGetShouldInterpolate(decoded), CGImageGetRenderingIntent(decoded));
    if (!developed)
        return false;
    const auto releaseDeveloped = qScopeGuard([developed] { CGImageRelease(developed); });

    QImage preview = imageFromCGImage(developed, proxyLimit);
    auto native = std::make_shared<NativeSDRImage>(developed, sourceHasAlpha(source));
    if (native->sourceTiles().isEmpty())
        return false;
    result.image = std::move(preview);
    result.intrinsicSize = native->pixelSize();
    result.hdrMetadata.pixelSize = result.intrinsicSize;
    result.hdrMetadata.sourceKind = QStringLiteral("camera-raw");
    result.hdrMetadata.bitsPerComponent = int(CGImageGetBitsPerComponent(developed));
    result.hdrMetadata.colorSpaceName = colorSpaceName(CGImageGetColorSpace(developed));
    result.sdrImage = std::move(native);
    return true;
}

static QVCocoaFunctions::NativeImageReadResult readFloatmap(QFile &file)
{
    QVCocoaFunctions::NativeImageReadResult result;
    result.isImageIOType = true;
    result.allowsQtFallback = false;
    result.typeIdentifier = result.hdrMetadata.typeIdentifier = QStringLiteral("public.pfm");
    float headroom = 1.0F;
    result.intrinsicSize = QvColor::readPortableFloatmap(file, &result.image, &headroom);
    if (result.image.isNull()) {
        result.errorString = QStringLiteral("Invalid or oversized Portable FloatMap");
        return result;
    }
    result.hdrMetadata.pixelSize = result.intrinsicSize;
    result.hdrMetadata.bitsPerComponent = 32;
    if (headroom <= 1.0F) {
        result.sdrImage = QVCocoaFunctions::createSDRImage(result.image, false);
        return result;
    }

    CIImage *hdr = NativeSDRImage::extendedLinearSRGBImage(result.image);
    if (hdr) {
        CIImage *sdr = toneMapHeadroom(hdr, headroom, 1.0F);
        if (sdr) {
            result.hdrMetadata.sourceKind = QStringLiteral("linear-hdr");
            result.hdrMetadata.transferFunction = QStringLiteral("extended-linear");
            result.hdrMetadata.colorSpaceName = colorSpaceName(hdr.colorSpace);
            result.hdrMetadata.contentHeadroom = headroom;
            result.hdrMetadata.decodedToHDR = true;
            result.hdrImage = std::make_shared<NativeHDRImage>(hdr, sdr, result.hdrMetadata);
            const auto working = colorSyncDisplayP3ColorSpace(true);
            const auto output = colorSyncDisplayP3ColorSpace(false);
            CIContext *context = metalCIContext(working, output);
            result.image = imageFromCIImage(sdr, context, output, 0);
            CGColorSpaceRelease(output);
            CGColorSpaceRelease(working);
            return result;
        }
    }
    result.image = { };
    result.errorString = QStringLiteral("The HDR Portable FloatMap could not be rendered");
    return result;
}

QVCocoaFunctions::NativeImageReadResult
QVCocoaFunctions::readImageWithImageIO(const QString &filePath, const int fallbackLargestDimension,
                                       int imageIndex, const QvImage::NativeProbe *reuse)
{
    NativeImageReadResult result;

    @autoreleasepool {
        const EPSReadResult epsResult = readEPS(filePath, fallbackLargestDimension);
        if (epsResult.recognized) {
            result.image = epsResult.image;
            result.vectorImage = epsResult.vectorImage;
            result.intrinsicSize = epsResult.intrinsicSize;
            result.typeIdentifier = QStringLiteral("com.adobe.encapsulated-postscript");
            // Keep the result on the native bridge path. This prevents the
            // asynchronous loader from interpreting a placement preview after
            // either a successful render or an actionable renderer failure.
            result.isImageIOType = true;
            result.allowsQtFallback = false;
            result.hdrMetadata.typeIdentifier = result.typeIdentifier;
            result.hdrMetadata.pixelSize = result.intrinsicSize;
            result.errorString = epsResult.errorString;
            return result;
        }

        QFile pnmFile(filePath);
        if (pnmFile.open(QIODevice::ReadOnly) && QvColor::isPortableFloatmap(pnmFile.peek(16)))
            return readFloatmap(pnmFile);
        if (pnmFile.isOpen() && QvColor::isStandardNetpbm(pnmFile.peek(16))) {
            QImage decoded = QvColor::readStandardNetpbm(filePath, &result.errorString);
            result.isImageIOType = true;
            result.allowsQtFallback = false;
            result.typeIdentifier = QStringLiteral("public.pbm");
            if (!decoded.isNull()) {
                decoded.setColorSpace(QvColor::bt709ColorSpace());
                result.intrinsicSize = decoded.size();
                result.sdrImage = createSDRImage(decoded, false);
                result.image = std::move(decoded);
            }
            return result;
        }

        const QUrl fileUrl = QUrl::fromLocalFile(filePath);
        const auto url = (CFURLRef)fileUrl.toNSURL();
        const auto suffix = QFileInfo(filePath).suffix().toLower();
        if (reuse && (reuse->path != filePath || reuse->requested != imageIndex))
            reuse = nullptr;
        int mpoCount = reuse ? reuse->mpoCount : 0, mpoIndex = reuse ? reuse->mpoIndex : 0;
        CGImageSourceRef source = reuse
                ? (CGImageSourceRef)CFRetain(reuse->source)
                : openImageSource(filePath, url, imageIndex, mpoCount, mpoIndex);
        const auto releaseSource = qScopeGuard([source] {
            if (source)
                CFRelease(source);
        });
        const auto developRawFallback = [&](bool kodakOnly) {
            const auto developed = copyDevelopedRaw(url, kodakOnly, QvAsync::isCanceled);
            if (!developed)
                return false;
            const auto releaseDeveloped = qScopeGuard([developed] { CGImageRelease(developed); });
            auto native = std::make_shared<NativeSDRImage>(developed, false);
            if (native->sourceTiles().isEmpty())
                return false;
            if (kodakOnly)
                result.typeIdentifier = result.hdrMetadata.typeIdentifier =
                        QStringLiteral("com.kodak.raw-image");
            result.isRaw = result.hdrMetadata.isRaw = true;
            result.isImageIOType = true;
            result.allowsQtFallback = false;
            result.intrinsicSize = native->pixelSize();
            result.sdrImage = std::move(native);
            result.image = imageFromCGImage(developed, fallbackLargestDimension);
            result.hdrMetadata.pixelSize = result.intrinsicSize;
            result.hdrMetadata.bitsPerComponent = int(CGImageGetBitsPerComponent(developed));
            result.hdrMetadata.colorSpaceName = colorSpaceName(CGImageGetColorSpace(developed));
            result.hdrMetadata.sourceKind = QStringLiteral("camera-raw");
            return true;
        };
        const CFStringRef sourceType = source ? CGImageSourceGetType(source) : nullptr;
        if ((sourceType && CFEqual(sourceType, CFSTR("com.sony.axr-raw-image")))
            || ((!sourceType || isRawImageType(sourceType)
                 || CFEqual(sourceType, CFSTR("public.tiff")))
                && hasSonyExtendedRawLayout(url))) {
            result.typeIdentifier = result.hdrMetadata.typeIdentifier =
                    QStringLiteral("com.sony.axr-raw-image");
            result.isRaw = result.hdrMetadata.isRaw = true;
            result.isImageIOType = true;
            result.allowsQtFallback = false;
            if (source) {
                result.cameraModel = sourceCameraModel(source);
                result.fileProperties = sourceFileProperties(source, 0, 1, sourceType);
            }
            // Core Image can recognize Sony Extended RAW while producing
            // wrong colors and banding. Prefer a supported RAW decode and
            // otherwise use the JPEG authored by the Sony software.
            if (!developRawFallback(false) && !QvAsync::isCanceled()) {
                const auto preview = copySonyAXRPreview(url);
                if (preview) {
                    const auto release = qScopeGuard([preview] { CGImageRelease(preview); });
                    result.image = imageFromCGImage(preview);
                    result.intrinsicSize = result.image.size();
                    result.hdrMetadata.pixelSize = result.intrinsicSize;
                    result.hdrMetadata.bitsPerComponent = int(CGImageGetBitsPerComponent(preview));
                    result.hdrMetadata.colorSpaceName =
                            colorSpaceName(CGImageGetColorSpace(preview));
                    result.hdrMetadata.sourceKind = QStringLiteral("camera-raw-preview");
                    result.usedRawPreview = result.hdrMetadata.usedRawPreview =
                            !result.image.isNull();
                    result.hdrMetadata.usedRawJpegPreview = result.usedRawPreview;
                }
            }
            if (!result.sdrImage && result.image.isNull())
                result.errorString = QStringLiteral(
                        "Sony AXR has no supported RAW decode or readable JPEG preview");
            return result;
        }
        result.isRaw = isRawImageType(sourceType);
        if (suffix == "dcr" && !result.isRaw && developRawFallback(true))
            return result;
        if (!source) {
            result.errorString = QStringLiteral("Image I/O could not create an image source");
            return result;
        }

        result.typeIdentifier =
                mpoCount ? QStringLiteral("public.mpo-image") : QStringFromCFString(sourceType);
        result.isImageIOType = sourceType != nullptr;
        result.cameraModel = sourceCameraModel(source);
        if (auto sequence = openHeifFrames(filePath, source)) {
            auto first = sequence->presentationFrame(0);
            if (first.surface && !first.image.isNull()) {
                result.fileProperties = sourceFileProperties(
                        source, sequence->isTimed() ? 0 : CGImageSourceGetPrimaryImageIndex(source),
                        CGImageSourceGetCount(source), sourceType);
                result.hdrMetadata = first.surface->metadata();
                result.intrinsicSize = result.hdrMetadata.pixelSize;
                result.hdrImage = std::move(first.surface);
                result.image = std::move(first.image);
                result.firstFrameDelay = first.delay;
                result.sequence = std::move(sequence);
                return result;
            }
            result.hdrMetadata.sequencePreview = true;
        }
        result.hdrMetadata.sequencePreview = result.hdrMetadata.sequencePreview
                || isHeifSequence(sourceType)
                || (isHeifContainer(sourceType) && CGImageSourceGetCount(source) > 1);
        if (sourceType && CFEqual(sourceType, CFSTR("com.microsoft.dds"))) {
            const int allocationLimit = QImageReader::allocationLimit();
            const quint64 maxBytes = allocationLimit > 0
                    ? quint64(allocationLimit) * 1024 * 1024
                    : quint64(std::numeric_limits<qsizetype>::max());
            QImage decoded = readLegacyRgbDds(filePath, maxBytes / sizeof(QRgb));
            if (!decoded.isNull()) {
                result.intrinsicSize = decoded.size();
                result.image = fallbackLargestDimension > 0
                                && qMax(decoded.width(), decoded.height())
                                        > fallbackLargestDimension
                        ? decoded.scaled(fallbackLargestDimension, fallbackLargestDimension,
                                         Qt::KeepAspectRatio, Qt::SmoothTransformation)
                        : decoded;
                result.sdrImage = createSDRImage(std::move(decoded), false);
                return result;
            }
        }
        const auto plan = reuse ? reuse->plan : imageIOProbe(source, imageIndex);
        const size_t selectedImageIndex = size_t(plan.index);
        const size_t imageCount = CGImageSourceGetCount(source);
        const bool icon = sourceType
                && (CFEqual(sourceType, CFSTR("com.apple.icns"))
                    || CFEqual(sourceType, CFSTR("com.microsoft.ico")));
        result.imageCount = mpoCount ? mpoCount : plan.count;
        result.imageIndex = mpoCount ? mpoIndex : plan.count > 1 ? plan.index : 0;
        result.isMultiFrameImage = mpoCount > 1
                || (imageCount > 1
                    && (icon || plan.count > 1
                        || (sourceType && CFEqual(sourceType, CFSTR("public.jpeg-2000")))));
        const auto orientation = CGImagePropertyOrientation(plan.orientation);
        result.fileProperties = sourceFileProperties(
                source, selectedImageIndex, mpoCount ? size_t(mpoCount) : imageCount, sourceType);
        if (mpoCount)
            result.fileProperties.format = QStringLiteral("MPO");
        const QSize sourceSize = plan.encodedSize;
        result.dimensions = plan.dimensions;
        result.intrinsicSize = orientedPixelSize(sourceSize, orientation);
        result.hdrMetadata.typeIdentifier = result.typeIdentifier;
        result.hdrMetadata.isRaw = result.isRaw;
        result.hdrMetadata.gainMapSize = plan.gainMapSize;
        result.hdrMetadata.hasAppleGainMap = plan.checkedGainMaps
                ? plan.appleGainMap
                : hasAuxiliaryImage(source, kCGImageAuxiliaryDataTypeHDRGainMap,
                                    &result.hdrMetadata.gainMapSize);
        result.hdrMetadata.hasISOGainMap = plan.checkedGainMaps
                ? plan.isoGainMap
                : hasAuxiliaryImage(source, kCGImageAuxiliaryDataTypeISOGainMap,
                                    &result.hdrMetadata.gainMapSize);

        if (result.isRaw) {
            const bool hasGainMap =
                    result.hdrMetadata.hasAppleGainMap || result.hdrMetadata.hasISOGainMap;
            const bool isNefx = CFEqual(sourceType, CFSTR("com.nikon.nefx-raw-image"));
            const int proxyLimit = fallbackLargestDimension > 0 ? fallbackLargestDimension : 2048;
            if (isNefx && !hasGainMap && readNefxSDR(source, orientation, proxyLimit, result))
                return result;
            if (QvAsync::isCanceled())
                return result;

            CIImage *embeddedRawProxy = nil;
            if (!hasGainMap) {
                // Image I/O can select a different orientation for a RAW
                // thumbnail after Core Image has initialized the same file's
                // CIRAWFilter.  Read the bounded compatibility proxy first,
                // while the CGImageSource still owns the primary image's
                // orientation contract.  The native graphs below remain the
                // authoritative source for the final frame and zoom.
                if (CFDictionaryRef options =
                            embeddedThumbnailOptions(source, fallbackLargestDimension)) {
                    CGImageRef embeddedPreview =
                            CGImageSourceCreateThumbnailAtIndex(source, 0, options);
                    CFRelease(options);
                    if (embeddedPreview) {
                        embeddedRawProxy = [[CIImage imageWithCGImage:embeddedPreview]
                                imageByApplyingCGOrientation:orientation];
                        // Affected Nikon NEFs store the camera-rendered JPEG
                        // preview with its axes transposed relative to the
                        // sensor image. Correct that fixed container defect
                        // only when the bounded preview and source pixels
                        // disagree about their physical aspect; ordinary RAW
                        // previews continue to receive only the EXIF transform.
                        const bool previewAxesAreTransposed = sourceSize.isValid()
                                && ((CGImageGetWidth(embeddedPreview)
                                     > CGImageGetHeight(embeddedPreview))
                                    != (sourceSize.width() > sourceSize.height()));
                        if (previewAxesAreTransposed) {
                            embeddedRawProxy = [embeddedRawProxy
                                    imageByApplyingCGOrientation:kCGImagePropertyOrientationRight];
                        }
                        CGImageRelease(embeddedPreview);
                    }
                }
            }

            // Read source-level metadata only after the proxy has been
            // materialized.  On some Nikon RAWs this Image I/O call changes
            // which embedded directory is selected by the next thumbnail
            // request, even when kCGImageSourceCreateThumbnailWithTransform
            // is true.  Keeping it after the proxy establishes a single
            // orientation for the instant and final presentations.
            if (const CFDictionaryRef sourceProperties =
                        CGImageSourceCopyProperties(source, nullptr))
                CFRelease(sourceProperties);

            CIRAWFilter *sdrRawFilter = nil;
            CIRAWFilter *hdrRawFilter = nil;
            CIRAWFilter *headroomRawFilter = nil;
            if (@available(macOS 12.0, *)) {
                sdrRawFilter = [CIRAWFilter filterWithImageURL:fileUrl.toNSURL()];
                hdrRawFilter = [CIRAWFilter filterWithImageURL:fileUrl.toNSURL()];
                headroomRawFilter = [CIRAWFilter filterWithImageURL:fileUrl.toNSURL()];
            }
            if (sdrRawFilter && hdrRawFilter) {
                sdrRawFilter.orientation = orientation;
                hdrRawFilter.orientation = orientation;
                sdrRawFilter.draftModeEnabled = NO;
                hdrRawFilter.draftModeEnabled = NO;
                sdrRawFilter.scaleFactor = 1.0F;
                hdrRawFilter.scaleFactor = 1.0F;
            }
            if (headroomRawFilter) {
                headroomRawFilter.orientation = orientation;
                headroomRawFilter.draftModeEnabled = YES;
                headroomRawFilter.extendedDynamicRangeAmount = 1.0F;
                const CGSize nativeSize = headroomRawFilter.nativeSize;
                const int sourceLargestDimension =
                        std::max({ result.intrinsicSize.width(), result.intrinsicSize.height(),
                                   static_cast<int>(std::lround(nativeSize.width)),
                                   static_cast<int>(std::lround(nativeSize.height)) });
                const int probeLargestDimension = std::max(
                        1, std::min(sourceLargestDimension, RawHeadroomProbeLargestDimension));
                headroomRawFilter.scaleFactor = sourceLargestDimension > 0
                        ? static_cast<CGFloat>(probeLargestDimension) / sourceLargestDimension
                        : 1.0F;
            }

            // ProRAW can carry Apple's fully rendered, full-resolution
            // thumbnail together with the Adaptive HDR gain map. macOS 15
            // Quick Look and Preview consume this public representation. It
            // preserves the camera's Smart HDR/Deep Fusion/local tone recipe,
            // which cannot be reproduced by changing one CIRAWFilter knob.
            if (@available(macOS 15.0, *)) {
                if (hasGainMap) {
                    NSDictionary *previewOptions = @{
                        (id)kCIImageApplyOrientationProperty : @YES,
                        (id)kCIImageCacheImmediately : @YES
                    };
                    NSDictionary *gainMapOptions = @{
                        (id)kCIImageAuxiliaryHDRGainMap : @YES,
                        (id)kCIImageApplyOrientationProperty : @YES,
                        (id)kCIImageCacheImmediately : @YES
                    };
                    // CIRAWFilter.previewImage exposes the full-resolution,
                    // camera-processed thumbnail that the DNG gain map was
                    // authored against.  Prefer it over the generic RAW output
                    // graph: the latter is close, but omits parts of the
                    // camera/ProRAW rendering recipe and therefore loses fine
                    // highlight and local-tone detail relative to Quick Look.
                    CIImage *processedSDR = sdrRawFilter.previewImage;
                    if (!processedSDR) {
                        processedSDR = [CIImage imageWithContentsOfURL:fileUrl.toNSURL()
                                                               options:previewOptions];
                    }
                    CIImage *gainMap = [CIImage imageWithContentsOfURL:fileUrl.toNSURL()
                                                               options:gainMapOptions];
                    CIImage *processedHDR = processedSDR && gainMap
                            ? [processedSDR imageByApplyingGainMap:gainMap]
                            : nil;
                    const float processedHeadroom = ciImageContentHeadroom(processedHDR);
                    if (processedSDR && processedHDR && processedHeadroom > 1.001F
                        && CGRectEqualToRect(processedSDR.extent, processedHDR.extent)) {
                        const CGRect extent = processedHDR.extent;
                        result.intrinsicSize =
                                QSize(static_cast<int>(std::lround(extent.size.width)),
                                      static_cast<int>(std::lround(extent.size.height)));
                        result.hdrMetadata.sourceKind =
                                QStringLiteral("camera-raw-processed-gain-map");
                        result.hdrMetadata.pixelSize = result.intrinsicSize;
                        result.hdrMetadata.bitsPerComponent = 16;
                        result.hdrMetadata.contentHeadroom = processedHeadroom;
                        result.hdrMetadata.decodedToHDR = true;
                        result.hdrMetadata.usesProcessedRawPreview = true;
                        result.hdrMetadata.usedRawPreview = true;
                        result.hdrMetadata.colorSpaceName = colorSpaceName(processedHDR.colorSpace);
                        result.hdrMetadata.transferFunction =
                                transferFunctionName(processedHDR.colorSpace, true);
                        result.hdrImage = std::make_shared<NativeHDRImage>(
                                processedHDR, processedSDR, result.hdrMetadata, gainMap);
                        result.usedRawPreview = true;

                        CGColorSpaceRef workingColorSpace = colorSyncDisplayP3ColorSpace(true);
                        CGColorSpaceRef fallbackColorSpace = colorSyncDisplayP3ColorSpace(false);
                        CIContext *context = metalCIContext(workingColorSpace, fallbackColorSpace);
                        result.image = imageFromCIImage(processedSDR, context, fallbackColorSpace,
                                                        proxyLimit);
                        if (context)
                            [context clearCaches];
                        if (workingColorSpace)
                            CGColorSpaceRelease(workingColorSpace);
                        if (fallbackColorSpace)
                            CGColorSpaceRelease(fallbackColorSpace);
                    }
                }
            }

            if (!result.hdrImage && sdrRawFilter && hdrRawFilter) {
                // Other RAW formats retain independent, immutable Apple RAW
                // recipes. Preserve every camera default, including negative
                // BaselineExposure; changing that property alone flattens
                // highlight detail while leaving the rest of the tone recipe.
                sdrRawFilter.extendedDynamicRangeAmount = 0.0F;
                hdrRawFilter.extendedDynamicRangeAmount = 1.0F;
                CIImage *sdrImage = sdrRawFilter.outputImage;
                CIImage *hdrImage = hdrRawFilter.outputImage;
                if (hdrImage) {
                    const CGRect extent = hdrImage.extent;
                    if (!CGRectIsEmpty(extent)) {
                        result.intrinsicSize =
                                QSize(static_cast<int>(std::lround(extent.size.width)),
                                      static_cast<int>(std::lround(extent.size.height)));
                    }

                    result.hdrMetadata.sourceKind = QStringLiteral("camera-raw");
                    result.hdrMetadata.pixelSize = result.intrinsicSize;
                    result.hdrMetadata.bitsPerComponent = 16;
                    result.hdrMetadata.decodedToHDR = true;
                    result.hdrMetadata.usesRawExtendedDynamicRange = true;
                    result.hdrMetadata.colorSpaceName = colorSpaceName(hdrImage.colorSpace);
                    result.hdrMetadata.transferFunction =
                            transferFunctionName(hdrImage.colorSpace, false);

                    CGColorSpaceRef workingColorSpace = colorSyncDisplayP3ColorSpace(true);
                    CGColorSpaceRef fallbackColorSpace = colorSyncDisplayP3ColorSpace(false);
                    CIContext *context = metalCIContext(workingColorSpace, fallbackColorSpace);
                    // Keep the Qt fallback at the SDR graph's source resolution.
                    // This image remains the stable endpoint while the HDR
                    // presentation fades out; a 2048px thumbnail is visibly
                    // soft when the user is zoomed in. The native graphs stay
                    // authoritative for the focused HDR frame and interactions.
                    if (result.image.isNull()) {
                        CIImage *coldOpenImage = sdrImage
                                ?: embeddedRawProxy ?: sdrRawFilter.previewImage;
                        result.image = imageFromCIImage(coldOpenImage, context, fallbackColorSpace,
                                                        proxyLimit);
                    }

                    // CIRAWFilter currently reports contentHeadroom == 0 for
                    // this class of camera RAW, meaning unknown. Measure the
                    // float endpoint from a deliberately cheap draft/scale
                    // probe and attach the resulting content tag needed by
                    // CAMetalLayer/WindowServer tone mapping. Do not run
                    // CIAreaMaximum over the full HDR graph here: the full
                    // graph remains source-sized for the native renderer and
                    // later zoom operations, while this scalar does not need
                    // source-resolution pixels.
                    float measuredHeadroom = 0.0F;
                    CIImage *headroomProbeImage =
                            headroomRawFilter ? headroomRawFilter.outputImage : nil;
                    const bool probeMeasured = maximumCIImageRGBComponent(
                            headroomProbeImage, context, workingColorSpace, measuredHeadroom);
                    if (!probeMeasured && !isNefx) {
                        // Keep the old exact path as a rare decoder-failure
                        // fallback. Supported RAW files take the bounded probe
                        // above and never scan the source-sized graph here.
                        maximumCIImageRGBComponent(hdrImage, context, workingColorSpace,
                                                   measuredHeadroom);
                    }
                    result.hdrMetadata.contentHeadroom =
                            static_cast<float>(resolvedHDRContentHeadroom(
                                    ciImageContentHeadroom(hdrImage), measuredHeadroom));
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
                    // Older systems retain the pixel graph and layer-level fallback.
                    if (@available(macOS 26.0, *))
                        hdrImage = [hdrImage
                                imageBySettingContentHeadroom:result.hdrMetadata.contentHeadroom];
#endif
                    result.hdrImage = std::make_shared<NativeHDRImage>(hdrImage, sdrImage,
                                                                       result.hdrMetadata);

                    if (context)
                        [context clearCaches];
                    if (workingColorSpace)
                        CGColorSpaceRelease(workingColorSpace);
                    if (fallbackColorSpace)
                        CGColorSpaceRelease(fallbackColorSpace);
                }
            }

            if (result.image.isNull() && !result.hdrImage && !isNefx
                && developRawFallback(suffix == "dcr"))
                return result;

            if (result.image.isNull() && !result.hdrImage && !QvAsync::isCanceled()
                && CFEqual(sourceType, CFSTR("com.sony.arw-raw-image"))) {
                if (const auto jpeg = copyEmbeddedRawJpeg(url)) {
                    const auto release = qScopeGuard([jpeg] { CGImageRelease(jpeg); });
                    CIImage *preview = [[CIImage imageWithCGImage:jpeg]
                            imageByApplyingCGOrientation:orientation];
                    const auto space = CGImageGetColorSpace(jpeg);
                    result.image =
                            imageFromCIImage(preview, metalCIContext(space, space), space, 0);
                    result.usedRawPreview = result.hdrMetadata.usedRawJpegPreview =
                            !result.image.isNull();
                    if (result.usedRawPreview) {
                        result.hdrMetadata.colorSpaceName = colorSpaceName(space);
                        result.hdrMetadata.bitsPerComponent = int(CGImageGetBitsPerComponent(jpeg));
                    }
                }
            }

            if (result.image.isNull() && embeddedRawProxy) {
                CGColorSpaceRef workingColorSpace = colorSyncDisplayP3ColorSpace(true);
                CGColorSpaceRef fallbackColorSpace = colorSyncDisplayP3ColorSpace(false);
                CIContext *context = metalCIContext(workingColorSpace, fallbackColorSpace);
                result.image = imageFromCIImage(embeddedRawProxy, context, fallbackColorSpace, 0);
                result.usedRawPreview = !result.image.isNull();
                if (context)
                    [context clearCaches];
                if (workingColorSpace)
                    CGColorSpaceRelease(workingColorSpace);
                if (fallbackColorSpace)
                    CGColorSpaceRelease(fallbackColorSpace);
            }

            if (result.image.isNull()) {
                CIImage *rawPreview = sdrRawFilter.previewImage ?: hdrRawFilter.previewImage;
                if (rawPreview) {
                    CGColorSpaceRef workingColorSpace = colorSyncDisplayP3ColorSpace(true);
                    CGColorSpaceRef fallbackColorSpace = colorSyncDisplayP3ColorSpace(false);
                    CIContext *context = metalCIContext(workingColorSpace, fallbackColorSpace);
                    result.image = imageFromCIImage(rawPreview, context, fallbackColorSpace,
                                                    isNefx ? proxyLimit : 0);
                    result.usedRawPreview = !result.image.isNull();
                    if (context)
                        [context clearCaches];
                    if (workingColorSpace)
                        CGColorSpaceRelease(workingColorSpace);
                    if (fallbackColorSpace)
                        CGColorSpaceRelease(fallbackColorSpace);
                }

                if (result.image.isNull()) {
                    if (CFDictionaryRef options =
                                thumbnailOptions(source, fallbackLargestDimension, false)) {
                        CGImageRef previewImage =
                                CGImageSourceCreateThumbnailAtIndex(source, 0, options);
                        CFRelease(options);
                        if (previewImage) {
                            result.image = imageFromCGImage(previewImage);
                            result.usedRawPreview = !result.image.isNull();
                            CGImageRelease(previewImage);
                        }
                    }
                }
            }

            result.hdrMetadata.usedRawPreview = result.usedRawPreview;

            if (result.usedRawPreview && !result.hdrImage) {
                result.intrinsicSize = result.image.size();
                result.hdrMetadata.pixelSize = result.intrinsicSize;
                result.hdrMetadata.sourceKind = QStringLiteral("camera-raw-preview");
            }
            if (result.image.isNull() && !result.hdrImage) {
                result.errorString =
                        QStringLiteral("Core Image RAW decoder does not support this camera model "
                                       "and no embedded JPEG preview is available");
            }
        } else if (result.isImageIOType) {
            // Keep the conventional Image I/O metadata read on the non-RAW
            // path.  RAW performs the same read after its bounded proxy is
            // captured because Image I/O's RAW thumbnail selection is stateful
            // on affected files.
            if (const CFDictionaryRef sourceProperties =
                        CGImageSourceCopyProperties(source, nullptr))
                CFRelease(sourceProperties);

            const bool hasGainMap =
                    result.hdrMetadata.hasAppleGainMap || result.hdrMetadata.hasISOGainMap;
            CIImage *probeImage = nil;
            if (@available(macOS 14.0, *)) {
                NSDictionary *probeOptions = @{
                    (id)kCIImageExpandToHDR : @YES,
                    (id)kCIImageApplyOrientationProperty : @YES,
                    (id)kCIImageCacheImmediately : @NO
                };
                // CIImage is an immutable recipe. Inspecting its range and
                // extent does not require a full RGBA allocation, unlike the
                // old full-resolution Image I/O thumbnail used as a probe.
                if (!mpoCount && (selectedImageIndex == 0 || isHeifContainer(sourceType)))
                    probeImage = [CIImage imageWithContentsOfURL:fileUrl.toNSURL()
                                                         options:probeOptions];
            }
            const float decodedHeadroom = ciImageContentHeadroom(probeImage);
            CGColorSpaceRef decodedColorSpace = probeImage.colorSpace;
            const bool hdrColorSpace = decodedColorSpace
                    && (CGColorSpaceIsHDR(decodedColorSpace)
                        || CGColorSpaceUsesExtendedRange(decodedColorSpace));
            const bool hdrCandidate = hasGainMap || decodedHeadroom > 1.0F || hdrColorSpace;

            if (hdrCandidate && !mpoCount
                && (selectedImageIndex == 0 || isHeifContainer(sourceType))) {
                if (@available(macOS 14.0, *)) {
                    NSDictionary *hdrOptions = @{
                        (id)kCIImageExpandToHDR : @YES,
                        (id)kCIImageApplyOrientationProperty : @YES,
                        (id)kCIImageCacheImmediately : @YES
                    };
                    NSDictionary *sdrOptions = @{
                        (id)kCIImageApplyOrientationProperty : @YES,
                        (id)kCIImageCacheImmediately : @YES
                    };
                    CIImage *hdrImage = [CIImage imageWithContentsOfURL:fileUrl.toNSURL()
                                                                options:hdrOptions];
                    CIImage *sdrImage = [CIImage imageWithContentsOfURL:fileUrl.toNSURL()
                                                                options:sdrOptions];
                    if (hdrImage) {
                        const CGRect extent = hdrImage.extent;
                        if (!CGRectIsEmpty(extent)) {
                            result.intrinsicSize =
                                    QSize(static_cast<int>(std::lround(extent.size.width)),
                                          static_cast<int>(std::lround(extent.size.height)));
                        }

                        const float ciHeadroom = ciImageContentHeadroom(hdrImage);
                        result.hdrMetadata.sourceKind = hasGainMap ? QStringLiteral("adaptive-hdr")
                                                                   : QStringLiteral("iso-hdr");
                        result.hdrMetadata.pixelSize = result.intrinsicSize;
                        result.hdrMetadata.contentHeadroom =
                                ciHeadroom > 0.0F ? ciHeadroom : decodedHeadroom;
                        result.hdrMetadata.bitsPerComponent = 16;
                        result.hdrMetadata.decodedToHDR = true;
                        result.hdrMetadata.colorSpaceName = colorSpaceName(hdrImage.colorSpace);
                        result.hdrMetadata.transferFunction =
                                transferFunctionName(hdrImage.colorSpace, hasGainMap);
                        CGColorSpaceRef workingColorSpace = colorSyncDisplayP3ColorSpace(true);
                        CGColorSpaceRef fallbackColorSpace = colorSyncDisplayP3ColorSpace(false);
                        CIContext *context = metalCIContext(workingColorSpace, fallbackColorSpace);
                        // Scene-linear formats such as EXR and Radiance have
                        // no authored SDR rendition or declared peak.
                        if (!hasGainMap && result.hdrMetadata.contentHeadroom <= 0.0F
                            && hdrImage.colorSpace
                            && CGColorSpaceUsesExtendedRange(hdrImage.colorSpace)) {
                            float measured = 1.0F;
                            if (maximumCIImageRGBComponent(hdrImage, context, hdrImage.colorSpace,
                                                           measured)) {
                                result.hdrMetadata.contentHeadroom = std::max(1.0F, measured);
                                sdrImage = toneMapHeadroom(hdrImage,
                                                           result.hdrMetadata.contentHeadroom, 1.0F)
                                        ?: sdrImage;
                            }
                        }
                        result.hdrImage = std::make_shared<NativeHDRImage>(hdrImage, sdrImage,
                                                                           result.hdrMetadata);
                        result.image = imageFromCIImage(sdrImage, context, fallbackColorSpace,
                                                        fallbackLargestDimension);
                        if (context)
                            [context clearCaches];
                        if (workingColorSpace)
                            CGColorSpaceRelease(workingColorSpace);
                        if (fallbackColorSpace)
                            CGColorSpaceRelease(fallbackColorSpace);
                    }
                }
            }

            std::shared_ptr<NativeSDRImage> nativeSDRImage;
            if (!result.hdrImage) {
                int componentBits = 8;
                if (CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(
                            source, selectedImageIndex, nullptr)) {
                    const CFTypeRef depth = CFDictionaryGetValue(properties, kCGImagePropertyDepth);
                    if (depth && CFGetTypeID(depth) == CFNumberGetTypeID())
                        CFNumberGetValue(static_cast<CFNumberRef>(depth), kCFNumberIntType,
                                         &componentBits);
                    CFRelease(properties);
                }
                const bool exceedsSignedProviderRange =
                        requiresBoundedSDRProvider(result.intrinsicSize, componentBits);

                if (exceedsSignedProviderRange) {
                    // A monolithic 32-bit provider above 2 GiB is observably
                    // accepted by Image I/O but imported as solid black by
                    // Quartz/Core Animation on the supplied 23094x31390 PNG.
                    // Decode once into QImage's qsizetype-addressed storage,
                    // then publish CGImages backed by independent horizontal
                    // providers whose byte ranges are each safely bounded.
                    QImageReader oversizedReader(filePath);
                    oversizedReader.setAutoTransform(true);
                    QImage decodedImage;
                    if (mpoCount) {
                        if (auto jpeg = CGImageSourceCreateImageAtIndex(source, 0, nullptr)) {
                            decodedImage = imageFromCGImage(jpeg);
                            CGImageRelease(jpeg);
                        }
                    } else if (selectedImageIndex == 0
                               || oversizedReader.jumpToImage(int(selectedImageIndex))) {
                        decodedImage = oversizedReader.read();
                    }
                    if (!decodedImage.isNull()) {
                        result.intrinsicSize = decodedImage.size();
                        const int proxyLimit =
                                fallbackLargestDimension > 0 ? fallbackLargestDimension : 2048;
                        result.image =
                                decodedImage.scaled(proxyLimit, proxyLimit, Qt::KeepAspectRatio,
                                                    Qt::SmoothTransformation);
                        nativeSDRImage = std::make_shared<NativeSDRImage>(
                                std::move(decodedImage),
                                sourceHasAlpha(source, selectedImageIndex));
                        if (!nativeSDRImage->sourceTiles().isEmpty()) {
                            result.sdrImage = nativeSDRImage;
                        } else {
                            result.image = { };
                            result.errorString = QStringLiteral("The oversized image could not be "
                                                                "split into bounded providers");
                        }
                        if (qEnvironmentVariableIsSet("FOVELLE_SDR_PERF_LOG"))
                            qInfo().noquote() << "FOVELLE_SDR_BOUNDED_PROVIDER"
                                              << "pixels=" << result.intrinsicSize
                                              << "tiles=" << nativeSDRImage->sourceTiles().size()
                                              << "bytes=" << nativeSDRImage->materializedBytes();
                    } else {
                        result.errorString =
                                QStringLiteral("Qt image decoder could not create bounded "
                                               "providers for an image above 2 GiB: %1")
                                        .arg(oversizedReader.errorString());
                    }
                } else {
                    // Interaction is never allowed to fall back to an enlarged
                    // proxy. Decode the authoritative SDR pixels once on the
                    // loader worker, then expose them to Core Image as bounded
                    // authoritative tiles. This moves the unavoidable sequential PNG
                    // decode to open time and removes it from first zoom/pan.
                    CGImageRef decodedImage = nullptr;
                    if (CFMutableDictionaryRef options =
                                thumbnailOptions(source, 0, false, selectedImageIndex)) {
                        CFDictionarySetValue(options, kCGImageSourceShouldCacheImmediately,
                                             kCFBooleanTrue);
                        decodedImage = CGImageSourceCreateThumbnailAtIndex(
                                source, selectedImageIndex, options);
                        CFRelease(options);
                    }
                    if (!decodedImage && sourceType
                        && CFEqual(sourceType, CFSTR("public.mpo-image"))) {
                        decodedImage = CGImageSourceCreateImageAtIndex(
                                source, selectedImageIndex,
                                (CFDictionaryRef)
                                        @{(id)kCGImageSourceShouldCacheImmediately : @YES});
                    }
                    if (decodedImage) {
                        result.intrinsicSize =
                                QSize(static_cast<int>(CGImageGetWidth(decodedImage)),
                                      static_cast<int>(CGImageGetHeight(decodedImage)));
                        nativeSDRImage = std::make_shared<NativeSDRImage>(
                                decodedImage, sourceHasAlpha(source, selectedImageIndex));
                        if (!nativeSDRImage->sourceTiles().isEmpty()) {
                            result.sdrImage = nativeSDRImage;
                            // Reuse the already decoded provider for the bounded
                            // Qt placeholder. A second ImageIO thumbnail request
                            // would parse and inflate a huge PNG again, doubling
                            // cold-open latency without improving visible pixels.
                            result.image = imageFromCGImage(decodedImage, fallbackLargestDimension);
                        }
                        CGImageRelease(decodedImage);
                    }
                }
            }

            // Qt remains a bounded, immediately paintable cold-open placeholder
            // only until the independent Metal layer presents its first frame.
            // It is never a source for Metal zoom/pan; the native SDR/HDR graph
            // above remains authoritative at every interaction zoom level.
            if ((result.sdrImage || result.hdrImage) && result.image.isNull()) {
                if (CFDictionaryRef options = thumbnailOptions(source, fallbackLargestDimension,
                                                               false, selectedImageIndex)) {
                    CGImageRef fallbackImage = CGImageSourceCreateThumbnailAtIndex(
                            source, selectedImageIndex, options);
                    CFRelease(options);
                    if (fallbackImage) {
                        result.image = imageFromCGImage(fallbackImage);
                        CGImageRelease(fallbackImage);
                    }
                }
            }

            if (result.image.isNull() && !result.sdrImage && !result.hdrImage
                && result.errorString.isEmpty())
                result.errorString = QStringLiteral("Image I/O could not decode the image");
        }
    }

    return result;
}

QImage QVCocoaFunctions::readAdditionalImage(const QString &filePath, QString *errorString)
{
    const NativeImageReadResult result = readImageWithImageIO(filePath);
    if (errorString)
        *errorString = result.errorString;
    return result.image;
}

std::unique_ptr<QVCocoaFunctions::AnimatedImage>
QVCocoaFunctions::createAnimatedImage(const QString &filePath)
{
    @autoreleasepool {
        const QUrl fileUrl = QUrl::fromLocalFile(filePath);
        CGImageSourceRef source = CGImageSourceCreateWithURL((CFURLRef)fileUrl.toNSURL(), nullptr);
        if (source) {
            const auto release = qScopeGuard([source] { CFRelease(source); });
            if (isHeifContainer(CGImageSourceGetType(source)))
                return openHeifFrames(filePath, source);
        }
    }
    const QString suffix = QFileInfo(filePath).suffix().toLower();
    if (suffix != QStringLiteral("png") && suffix != QStringLiteral("apng")
        && suffix != QStringLiteral("webp"))
        return nullptr;

    auto animatedImage = std::make_unique<NativeAnimatedImage>(filePath);
    if (!animatedImage->isValid())
        return nullptr;
    return animatedImage;
}
