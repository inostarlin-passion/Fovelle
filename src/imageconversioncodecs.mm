#include "conversioninternals_p.h"
#include "axrpreview.h"
#include "imagedecoding.h"
#include "conversionlimits.h"
#include "conversionplanning.h"
#include "conversionprotocol.h"
#include "conversionworker.h"
#include "colorinformation.h"
#include "fileversion.h"
#include "cocoaimagedecoder.h"
#include "heifsequence_p.h"
#include "rawpreview.h"
#include "svgcolor.h"

#include <QBuffer>
#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QJsonArray>
#include <QPainter>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QTemporaryFile>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QtMath>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#import <CoreImage/CoreImage.h>
#import <Metal/Metal.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <png.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>
#include <zlib.h>

namespace ImageConversion {
namespace {
template <typename T>
struct CFReleaseObject
{
    void operator()(T value) const { CFRelease(value); }
};

template <typename T>
using CFObject = std::unique_ptr<typename std::remove_pointer<T>::type, CFReleaseObject<T>>;

QJsonObject failure(const QString &error)
{
    return { { "error", error } };
}

QString string(CFStringRef value)
{
    if (!value)
        return { };
    return QString::fromUtf8([(__bridge NSString *)value UTF8String]);
}

NSDictionary *properties(CGImageSourceRef source, int index)
{
    return CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, index, nullptr));
}

int repeatsForPlayCount(int plays)
{
    return plays == 0 ? 0 : (plays > 1 ? plays - 1 : -1);
}

int playCountForRepeats(int repeats)
{
    return repeats < 0 ? 1 : (repeats == 0 ? 0 : repeats + 1);
}

QSize dimensions(NSDictionary *props)
{
    const qint64 width = [props[(__bridge NSString *)kCGImagePropertyPixelWidth] longLongValue];
    const qint64 height = [props[(__bridge NSString *)kCGImagePropertyPixelHeight] longLongValue];
    if (width <= 0 || height <= 0 || qMax(width, height) > std::numeric_limits<int>::max())
        return { };
    const int orientation = [props[(__bridge NSString *)kCGImagePropertyOrientation] intValue];
    const QSize size{ int(width), int(height) };
    return orientation >= 5 && orientation <= 8 ? size.transposed() : size;
}

bool hasHdr(NSDictionary *props)
{
    NSString *profile = props[(__bridge NSString *)kCGImagePropertyProfileName];
    if ([profile localizedCaseInsensitiveContainsString:@"2100"] ||
        [profile localizedCaseInsensitiveContainsString:@"ST 2084"] ||
        [profile localizedCaseInsensitiveContainsString:@"HLG"]) {
        return true;
    }
    return false;
}

QByteArray svgData(const uchar *bytes, qsizetype length)
{
    constexpr int limit = 16 * 1024 * 1024;
    if (length > limit)
        return { };
    if (length < 2 || bytes[0] != 0x1f || bytes[1] != 0x8b)
        return QByteArray(reinterpret_cast<const char *>(bytes), length);
    QByteArray svg(limit, Qt::Uninitialized);
    z_stream state{ };
    state.next_in = const_cast<Bytef *>(bytes);
    state.avail_in = uInt(length);
    state.next_out = reinterpret_cast<Bytef *>(svg.data());
    state.avail_out = uInt(svg.size());
    if (inflateInit2(&state, MAX_WBITS + 16) != Z_OK)
        return { };
    const int result = inflate(&state, Z_FINISH);
    inflateEnd(&state);
    if (result != Z_STREAM_END || state.avail_in != 0)
        return { };
    svg.resize(state.total_out);
    return svg;
}

bool usesOnlyLocalSvgUrls(const QString &value)
{
    static const QRegularExpression url(QStringLiteral(R"(\burl\s*\()"),
                                        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression local(
            QStringLiteral(R"css(\s*(?:#[a-z0-9_.:-]+|'#[a-z0-9_.:-]+'|"#[a-z0-9_.:-]+")\s*\))css"),
            QRegularExpression::CaseInsensitiveOption);
    auto urls = url.globalMatch(value);
    while (urls.hasNext()) {
        const auto match = urls.next();
        const auto reference = local.match(value, match.capturedEnd());
        if (reference.capturedStart() != match.capturedEnd())
            return false;
    }
    return true;
}

bool prepareStaticStylesheet(QString &css)
{
    static const QRegularExpression comment(QStringLiteral(R"(/\*[\s\S]*?\*/)"));
    static const QRegularExpression import(
            QStringLiteral(
                    R"css(@import\s+(?:url\s*\(\s*(?:"[^"]*"|'[^']*'|[^)"']*)\s*\)|"[^"]*"|'[^']*')[^;{}]*;)css"),
            QRegularExpression::CaseInsensitiveOption);
    css.remove(comment);
    css.remove(import);
    return !css.contains('@') && !css.contains('\\') && usesOnlyLocalSvgUrls(css);
}

QByteArray staticSvg(const QByteArray &data)
{
    constexpr qsizetype MaxAttributeOrStylesheet = 1024 * 1024;
    QXmlStreamReader reader(data);
    QByteArray output;
    QXmlStreamWriter writer(&output);
    QString stylesheet;
    int nodes = 0;
    int depth = 0;
    bool inStyle = false;
    while (!reader.atEnd()) {
        const auto type = reader.readNext();
        if (type == QXmlStreamReader::DTD || type == QXmlStreamReader::EntityReference
            || type == QXmlStreamReader::ProcessingInstruction)
            return { };
        if (type == QXmlStreamReader::EndElement) {
            --depth;
            if (inStyle) {
                if (!prepareStaticStylesheet(stylesheet))
                    return { };
                writer.writeCharacters(stylesheet);
                stylesheet.clear();
                inStyle = false;
            }
        } else if (type == QXmlStreamReader::StartElement) {
            const QString name = reader.name().toString().toLower();
            if ((++nodes == 1 && name != "svg") || nodes > 20000 || ++depth > 64 || inStyle
                || name.startsWith("animate") || name == "set" || name == "script"
                || name == "foreignobject" || name == "image" || name == "feimage")
                return { };
            for (const auto &attribute : reader.attributes()) {
                const QString key = attribute.name().toString().toLower();
                const QString value = attribute.value().toString().trimmed();
                if (key.startsWith("on") || value.size() > MaxAttributeOrStylesheet
                    || (key == "href" && !value.startsWith('#')) || value.contains('\\')
                    || !usesOnlyLocalSvgUrls(value))
                    return { };
            }
            inStyle = name == "style";
        } else if (inStyle) {
            if (type == QXmlStreamReader::Characters)
                stylesheet += reader.text();
            if (stylesheet.size() > MaxAttributeOrStylesheet)
                return { };
            continue;
        }
        writer.writeCurrentToken(reader);
    }
    return !reader.hasError() && nodes > 0 ? output : QByteArray();
}

bool pngAnimationOrHDR(const uchar *bytes, qsizetype length, bool *animated, bool *poster,
                       bool *hdr)
{
    if (length < 8 || png_sig_cmp(bytes, 0, 8) != 0)
        return false;
    bool frameControl = false;
    for (qsizetype offset = 8; offset <= length - 12;) {
        const auto size = qFromBigEndian<quint32>(bytes + offset);
        if (size > PNG_UINT_31_MAX || size > length - offset - 12)
            return false;
        const auto *name = bytes + offset + 4;
        if (!memcmp(name, "acTL", 4))
            *animated = true;
        if (!memcmp(name, "fcTL", 4))
            frameControl = true;
        if (!memcmp(name, "cICP", 4) && size == 4)
            *hdr = bytes[offset + 9] == 16 || bytes[offset + 9] == 18;
        if (!memcmp(name, "IDAT", 4)) {
            *poster = *animated && !frameControl;
            return true;
        }
        offset += 12 + size;
    }
    return false;
}

QByteArray apngIncludingPoster(const uchar *bytes, qsizetype length)
{
    // Image I/O can return the wrong image at index zero when the default PNG
    // image is outside the timeline. Insert it as a disposable frame, then
    // exclude that frame from all logical indices and timing.
    constexpr int controlSize = 26;
    constexpr int chunkOverhead = 12;
    constexpr int extraBytes = controlSize + chunkOverhead;
    if (length < 33 || memcmp(bytes + 12, "IHDR", 4) || qFromBigEndian<quint32>(bytes + 8) != 13
        || length > std::numeric_limits<qsizetype>::max() - extraBytes)
        return { };
    QByteArray normalized(reinterpret_cast<const char *>(bytes), 8);
    normalized.reserve(length + extraBytes);
    const auto writeChecksum = [](uchar *chunk, quint32 size) {
        qToBigEndian(quint32(crc32(0, chunk + 4, size + 4)), chunk + 8 + size);
    };
    quint32 nextSequence = 0;
    bool added = false;
    for (qsizetype offset = 8; offset <= length - chunkOverhead;) {
        const auto *chunk = bytes + offset;
        const auto size = qFromBigEndian<quint32>(chunk);
        if (size > PNG_UINT_31_MAX || size > length - offset - chunkOverhead)
            return { };
        const auto *name = chunk + 4;
        if (!added && !memcmp(name, "IDAT", 4)) {
            uchar control[extraBytes] = { };
            qToBigEndian(quint32(controlSize), control);
            memcpy(control + 4, "fcTL", 4);
            memcpy(control + 12, bytes + 16, 8); // Canvas width and height.
            qToBigEndian(quint16(1), control + 28);
            qToBigEndian(quint16(10), control + 30);
            control[32] = 1; // Clear the poster before blending the first real frame.
            writeChecksum(control, controlSize);
            normalized.append(reinterpret_cast<const char *>(control), extraBytes);
            added = true;
        }
        const auto position = normalized.size();
        normalized.append(reinterpret_cast<const char *>(chunk), size + chunkOverhead);
        const bool animationControl = !memcmp(name, "acTL", 4);
        const bool frameControl = !memcmp(name, "fcTL", 4);
        const bool frameData = !memcmp(name, "fdAT", 4);
        if (animationControl || frameControl || frameData) {
            if ((animationControl && size != 8) || (frameControl && size != controlSize)
                || (frameData && size < 4))
                return { };
            const auto original = qFromBigEndian<quint32>(chunk + 8);
            const bool invalid = animationControl ? original == 0 || original > MaxFrames
                                                  : original != nextSequence++;
            if (invalid || crc32(0, name, size + 4) != qFromBigEndian<quint32>(chunk + 8 + size))
                return { };
            auto *updated = reinterpret_cast<uchar *>(normalized.data() + position);
            qToBigEndian(original + 1, updated + 8);
            writeChecksum(updated, size);
        }
        offset += size + chunkOverhead;
        if (!memcmp(name, "IEND", 4))
            return added && nextSequence > 0 ? normalized : QByteArray();
    }
    return { };
}

struct Source
{
    QFile file;
    QString path;
    QByteArray normalizedPng;
    CFObject<CFDataRef> data;
    CFObject<CGImageSourceRef> image;
    CFObject<CGImageRef> developedRaw;
    CFObject<CGImageRef> rawPreview;
    std::unique_ptr<QvImage::AnimatedImage> avifSequence;
    QSvgRenderer svg;
    QColorSpace svgSpace;
    Qv::VectorImageData pdf;
    CIRAWFilter *raw = nil;
    QList<QSize> sizes;
    QList<int> delays;
    QList<bool> avifHDR;
    QString type;
    QString format;
    QString error;
    bool alpha = false;
    bool highDepth = false;
    bool wide = false;
    bool untagged = false;
    bool hdr = false;
    bool qtRaster = false;
    bool portableFloatmap = false;
    bool animatedPng = false;
    int imageIndex = 0;
    int rawPreviewOrientation = 1;
    int repeats = -1;
    struct stat original{ };
    const uchar *bytes = nullptr;

    QByteArray content() const
    {
        return QByteArray::fromRawData(reinterpret_cast<const char *>(bytes), file.size());
    }

    void loadSvg()
    {
        const auto markup = staticSvg(svgData(bytes, file.size()));
        QString preparationError;
        const auto prepared = markup.isEmpty()
                ? QByteArray()
                : QvColor::prepareSvg(markup, { }, &svgSpace, &preparationError);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
        svg.setOptions(QtSvg::NoOption);
#endif
        if (prepared.isEmpty() || !svg.load(prepared) || svg.animated()) {
            error = "vector-restricted";
            return;
        }
        QSize size = svg.defaultSize();
        if (size.isEmpty() && svg.viewBoxF().isValid())
            size = svg.viewBoxF().size().toSize();
        type = "vector";
        alpha = true;
        wide = svgSpace == QColorSpace(QColorSpace::DisplayP3);
        sizes.append(size);
    }

    void loadEps()
    {
        QTemporaryFile snapshot(QDir::tempPath() + "/fovelle-conversion-XXXXXX.eps");
        if (!snapshot.open() || snapshot.write(content()) != file.size() || !snapshot.flush()) {
            error = "source-unreadable";
            return;
        }
        auto decoded = QVCocoaFunctions::readImageWithImageIO(snapshot.fileName(), 64);
        if (!decoded.vectorImage.isValid()) {
            error = "eps-unavailable";
            return;
        }
        pdf = std::move(decoded.vectorImage);
        type = "vector";
        alpha = true;
        wide = true;
        sizes.append(decoded.intrinsicSize);
    }

    void loadAvifSequence(const QJsonObject &plan, bool allowHardware)
    {
        avifSequence = CocoaImageInternal::openHeifFrames(content(), image.get(), allowHardware);
        if (!avifSequence || !avifSequence->isTimed()) {
            error = "animated-source";
            return;
        }
        const int count = avifSequence->frameCount();
        if (count < 1 || count > MaxFrames) {
            error = "source-count";
            return;
        }
        // An isolated inspection worker has validated every frame for this
        // exact descriptor version. Recheck each consumed frame during encoding.
        const auto inspected = plan.value("avisFrames").toArray();
        for (int index = 0; index < count; ++index) {
            if (!plan.isEmpty()) {
                if (inspected.size() != count) {
                    error = "source-changed";
                    return;
                }
                const auto entry = inspected.at(index).toArray();
                if (entry.size() != 4 || entry.at(2).toInt() <= 0) {
                    error = "source-changed";
                    return;
                }
                sizes.append(QSize(entry.at(0).toInt(), entry.at(1).toInt()));
                delays.append(entry.at(2).toInt());
                avifHDR.append(entry.at(3).toBool());
            } else {
                const auto frame = avifSequence->inspectFrame(index);
                if (frame.size.isEmpty() || frame.delay <= 0) {
                    error = "animated-source";
                    return;
                }
                sizes.append(frame.size);
                delays.append(frame.delay);
                avifHDR.append(frame.hdr);
            }
            hdr |= avifHDR.last();
        }
        const int loops = avifSequence->loopCount();
        repeats = loops < 0 ? 0 : loops == 0 ? -1 : loops;
        type = count > 1 ? "animation" : "still";
        alpha = true;
        wide = true;
    }

    void loadQtRaster(const QByteArray &suffix)
    {
        QBuffer buffer;
        buffer.setData(content());
        buffer.open(QIODevice::ReadOnly);
        ImageDecoding::Reader decoder(&buffer, { }, ImageDecoding::Orientation::Encoded);
        auto &reader = decoder.qtReader();
        if (!reader.canRead() && QImageReader::supportedImageFormats().contains(suffix)) {
            reader.setFormat(suffix);
            buffer.seek(0);
        }
        const auto detected = reader.format();
        if (detected == "svg" || detected == "svgz") {
            loadSvg();
            return;
        }
        if (detected.isEmpty() || detected == "pdf" || !reader.canRead()) {
            error = "unsupported-source";
            return;
        }
        QSize size = reader.size();
        if (reader.transformation() & QImageIOHandler::TransformationRotate90)
            size.transpose();
        type = "still";
        qtRaster = true;
        format = QString::fromLatin1(detected);
        alpha = detected != "xbm" && detected != "pbm" && detected != "pgm" && detected != "ppm";
        sizes.append(size);
    }

    bool loadRaw(UTType *detected, const QString &suffix)
    {
        if (suffix == "axr") {
            rawPreview.reset(copySonyAXRPreview(file.handle()));
            if (!rawPreview) {
                error = "raw-unavailable";
                return true;
            }
            type = "still";
            sizes.append(QSize(int(CGImageGetWidth(rawPreview.get())),
                               int(CGImageGetHeight(rawPreview.get()))));
            return true;
        }
        NSMutableOrderedSet<UTType *> *candidates = [NSMutableOrderedSet orderedSet];
        if ([detected conformsToType:UTTypeRAWImage])
            [candidates addObject:detected];
        // Several camera files begin with a valid TIFF preview. A RAW filename
        // supplies a decoder hint, while the decoder still checks the bytes.
        if (!suffix.isEmpty()
            && (!detected || [detected conformsToType:UTTypeTIFF] || candidates.count)
            && suffix != "tif" && suffix != "tiff") {
            for (UTType *hint in [UTType typesWithTag:suffix.toNSString()
                                             tagClass:UTTagClassFilenameExtension
                                     conformingToType:UTTypeRAWImage]) {
                if (!hint.dynamic)
                    [candidates addObject:hint];
            }
        }
        for (UTType *hint in candidates) {
            auto *filter = [CIRAWFilter filterWithImageData:(__bridge NSData *)data.get()
                                             identifierHint:hint.identifier];
            filter.draftModeEnabled = NO;
            filter.scaleFactor = 1.0f;
            filter.extendedDynamicRangeAmount = 0.0f;
            CIImage *developed = filter.outputImage;
            if (!developed)
                continue;
            const CGRect extent = developed.extent;
            if (CGRectIsEmpty(extent) || CGRectIsInfinite(extent) || extent.size.width > INT_MAX
                || extent.size.height > INT_MAX)
                continue;
            raw = filter;
            type = "raw";
            highDepth = true;
            sizes.append(QSize(qRound(extent.size.width), qRound(extent.size.height)));
            return true;
        }
        if (suffix == "dcr" || [detected.identifier isEqualToString:@"com.kodak.raw-image"]) {
            developedRaw.reset(copyDevelopedKodakRaw(bytes, size_t(file.size())));
            if (developedRaw) {
                type = "raw";
                wide = highDepth = true;
                sizes.append(QSize(int(CGImageGetWidth(developedRaw.get())),
                                   int(CGImageGetHeight(developedRaw.get()))));
                return true;
            }
        }
        if (!candidates.count)
            return false;
        const auto preview = [this](CGImageSourceRef source) {
            if (source && CGImageSourceGetCount(source))
                rawPreview.reset(CGImageSourceCreateThumbnailAtIndex(
                        source, 0, (__bridge CFDictionaryRef) @{
                            (__bridge NSString *)kCGImageSourceThumbnailMaxPixelSize : @2048,
                            (__bridge NSString *)kCGImageSourceCreateThumbnailWithTransform : @YES
                        }));
        };
        for (UTType *hint in candidates) {
            const CFObject<CGImageSourceRef> hinted(
                    CGImageSourceCreateWithData(data.get(), (__bridge CFDictionaryRef) @{
                        (__bridge NSString *)kCGImageSourceTypeIdentifierHint : hint.identifier
                    }));
            preview(hinted.get());
            if (rawPreview)
                break;
        }
        if (!rawPreview)
            preview(image.get());
        // A TIFF header can expose a small, readable preview as its first image.
        if (!rawPreview && [detected conformsToType:UTTypeTIFF]
            && CGImageSourceGetCount(image.get()) > 0) {
            const auto props = properties(image.get(), 0);
            const auto size = dimensions(props);
            if (size.isValid() && size.width() <= 2048 && size.height() <= 2048) {
                rawPreview.reset(CGImageSourceCreateImageAtIndex(image.get(), 0, nullptr));
                rawPreviewOrientation =
                        [props[(__bridge NSString *)kCGImagePropertyOrientation] intValue];
            }
        }
        if (!rawPreview) {
            error = "raw-unavailable";
            return true;
        }
        type = "still";
        QSize size(int(CGImageGetWidth(rawPreview.get())), int(CGImageGetHeight(rawPreview.get())));
        if (rawPreviewOrientation >= 5 && rawPreviewOrientation <= 8)
            size.transpose();
        sizes.append(size);
        return true;
    }

    bool checkVersion(const QString &version) const
    {
        struct stat current{ };
        return fstat(file.handle(), &current) == 0 && current.st_dev == original.st_dev
                && current.st_ino == original.st_ino && current.st_size == original.st_size
                && current.st_mtimespec.tv_sec == original.st_mtimespec.tv_sec
                && current.st_mtimespec.tv_nsec == original.st_mtimespec.tv_nsec
                && current.st_ctimespec.tv_sec == original.st_ctimespec.tv_sec
                && current.st_ctimespec.tv_nsec == original.st_ctimespec.tv_nsec
                && QvFile::version(path) == version.toLatin1();
    }

    Source(const QString &sourcePath, const QString &version, const QJsonObject &plan,
           bool allowHardware)
        : path(sourcePath)
    {
        if (!file.open(SourceDescriptor, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)
            || fstat(file.handle(), &original) != 0 || !S_ISREG(original.st_mode)
            || !checkVersion(version)) {
            error = "source-changed";
            return;
        }
        if (file.size() <= 0 || file.size() > std::numeric_limits<qsizetype>::max()) {
            error = "source-bytes";
            return;
        }
        bytes = file.map(0, file.size());
        if (!bytes) {
            error = "source-unreadable";
            return;
        }
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (suffix == "svg" || suffix == "svgz") {
            loadSvg();
            return;
        }
        if (suffix == "eps" || suffix == "epsf" || suffix == "epsi") {
            loadEps();
            return;
        }
        if (QvColor::isPortableFloatmap(content().left(16))) {
            QBuffer buffer;
            buffer.setData(content());
            buffer.open(QIODevice::ReadOnly);
            sizes.append(QvColor::readPortableFloatmap(buffer));
            type = "still";
            portableFloatmap = highDepth = hdr = true;
            return;
        }
        data.reset(CFDataCreateWithBytesNoCopy(nullptr, bytes, file.size(), kCFAllocatorNull));
        if (!data) {
            error = "source-unreadable";
            return;
        }
        image.reset(CGImageSourceCreateWithData(data.get(), nullptr));
        const CFStringRef identifier = image ? CGImageSourceGetType(image.get()) : nullptr;
        // Image I/O recognizes this type even when the system has no matching UTType.
        if (identifier && CFEqual(identifier, CFSTR("public.avis"))) {
            loadAvifSequence(plan, allowHardware);
            return;
        }
        UTType *nativeType =
                identifier ? [UTType typeWithIdentifier:(__bridge NSString *)identifier] : nil;
        if (loadRaw(nativeType, suffix))
            return;
        if (![nativeType conformsToType:UTTypeImage]) {
            loadQtRaster(suffix.toLatin1());
            return;
        }
        format = string(identifier);
        if (format == "public.svg-image") {
            loadSvg();
            return;
        }
        bool poster = false;
        if (format == "public.png"
            && !pngAnimationOrHDR(bytes, file.size(), &animatedPng, &poster, &hdr)) {
            error = "unsupported-source";
            return;
        }
        if (poster) {
            normalizedPng = apngIncludingPoster(bytes, file.size());
            if (normalizedPng.isEmpty()) {
                error = "animated-source";
                return;
            }
            const CFObject<CFDataRef> normalized(CFDataCreateWithBytesNoCopy(
                    nullptr, reinterpret_cast<const uchar *>(normalizedPng.constData()),
                    normalizedPng.size(), kCFAllocatorNull));
            image.reset(normalized ? CGImageSourceCreateWithData(normalized.get(), nullptr)
                                   : nullptr);
            if (!image || CGImageSourceGetCount(image.get()) < 2) {
                error = "animated-source";
                return;
            }
            imageIndex = 1;
        }
        const size_t count = CGImageSourceGetCount(image.get()) - imageIndex;
        if (count == 0 || count > MaxFrames) {
            error = "source-count";
            return;
        }
        hdr |= format == "com.ilm.openexr-image" || format == "public.radiance";
        const bool icon = format == "com.apple.icns" || format == "com.microsoft.ico"
                || format == "com.microsoft.cur";
        if (icon) {
            qint64 largestArea = 0;
            for (size_t index = 0; index < count; ++index) {
                const auto size = dimensions(properties(image.get(), int(index)));
                const qint64 area = qint64(size.width()) * size.height();
                if (size.isValid() && area > largestArea) {
                    largestArea = area;
                    imageIndex = int(index);
                }
            }
        }
        const bool animated = animatedPng || format == "org.webmproject.webp"
                || format == "com.compuserve.gif" || format == "public.heics";
        type = !icon && count > 1 ? (animated ? "animation" : "pages") : "still";
        const CFStringRef animationDictionary = animatedPng ? kCGImagePropertyPNGDictionary
                : format == "public.heics"                  ? kCGImagePropertyHEICSDictionary
                                                            : nullptr;
        if (type == "animation" && animationDictionary) {
            const NSDictionary *root =
                    CFBridgingRelease(CGImageSourceCopyProperties(image.get(), nullptr));
            NSNumber *loop =
                    root[(__bridge NSString *)animationDictionary]
                        [(__bridge NSString *)(animatedPng ? kCGImagePropertyAPNGLoopCount
                                                           : kCGImagePropertyHEICSLoopCount)];
            if (loop)
                repeats = repeatsForPlayCount(loop.intValue);
        }
        if (type == "animation" && format == "org.webmproject.webp") {
            const WebPData encoded{ bytes, size_t(file.size()) };
            std::unique_ptr<WebPDemuxer, decltype(&WebPDemuxDelete)> demux(WebPDemux(&encoded),
                                                                           WebPDemuxDelete);
            if (!demux || WebPDemuxGetI(demux.get(), WEBP_FF_FRAME_COUNT) != count) {
                error = "animated-source";
                return;
            }
            const int loops = WebPDemuxGetI(demux.get(), WEBP_FF_LOOP_COUNT);
            repeats = repeatsForPlayCount(loops);
            for (size_t index = 1; index <= count; ++index) {
                WebPIterator iterator{ };
                if (!WebPDemuxGetFrame(demux.get(), int(index), &iterator)) {
                    error = "animated-source";
                    return;
                }
                delays.append(iterator.duration);
                WebPDemuxReleaseIterator(&iterator);
            }
        } else if (type == "animation" && format == "com.compuserve.gif") {
            NSDictionary *root =
                    CFBridgingRelease(CGImageSourceCopyProperties(image.get(), nullptr));
            NSDictionary *gif = root[(__bridge NSString *)kCGImagePropertyGIFDictionary];
            NSNumber *loop = gif[(__bridge NSString *)kCGImagePropertyGIFLoopCount];
            if (loop)
                repeats = repeatsForPlayCount(loop.intValue);
        }
        for (size_t i = 0; i < (icon ? 1 : count); ++i) {
            const int index = imageIndex + int(i);
            NSDictionary *props = properties(image.get(), index);
            sizes.append(dimensions(props));
            alpha |= [props[(__bridge NSString *)kCGImagePropertyHasAlpha] boolValue];
            highDepth |= [props[(__bridge NSString *)kCGImagePropertyDepth] intValue] > 8;
            const CFObject<CFDictionaryRef> gainMap(CGImageSourceCopyAuxiliaryDataInfoAtIndex(
                    image.get(), index, kCGImageAuxiliaryDataTypeHDRGainMap));
            const CFObject<CFDictionaryRef> isoGainMap(CGImageSourceCopyAuxiliaryDataInfoAtIndex(
                    image.get(), index, kCGImageAuxiliaryDataTypeISOGainMap));
            hdr |= hasHdr(props) || bool(gainMap) || bool(isoGainMap) ||
                    [props[@"Headroom"] doubleValue] > 1.0;
            NSString *profile = props[(__bridge NSString *)kCGImagePropertyProfileName];
            if ([profile localizedCaseInsensitiveContainsString:@"Display P3"] ||
                [profile localizedCaseInsensitiveContainsString:@"Adobe RGB"] ||
                [profile localizedCaseInsensitiveContainsString:@"2020"]) {
                wide = true;
            }
            if (!profile && format == "public.jpeg")
                untagged = true;
            if (type == "animation" && format == "com.compuserve.gif") {
                NSDictionary *gif = props[(__bridge NSString *)kCGImagePropertyGIFDictionary];
                NSNumber *delay = gif[(__bridge NSString *)kCGImagePropertyGIFUnclampedDelayTime];
                delays.append(delay ? qRound(delay.doubleValue * 1000) : 0);
            } else if (type == "animation" && animationDictionary) {
                NSDictionary *timing = props[(__bridge NSString *)animationDictionary];
                NSNumber *delay =
                        timing[(__bridge NSString
                                        *)(animatedPng ? kCGImagePropertyAPNGUnclampedDelayTime
                                                       : kCGImagePropertyHEICSUnclampedDelayTime)];
                if (!delay)
                    delay = timing[(__bridge NSString *)(animatedPng
                                                                 ? kCGImagePropertyAPNGDelayTime
                                                                 : kCGImagePropertyHEICSDelayTime)];
                const double seconds = delay ? delay.doubleValue : 0.1;
                delays.append(std::isfinite(seconds)
                                      ? qRound(qBound(0.0, seconds, 16777.216) * 1000)
                                      : 0);
            }
        }
        if (type == "animation") {
            alpha = true;
            if (delays.size() != sizes.size())
                delays = QList<int>(sizes.size(), 0);
        }
    }
};

int webpDelay(int sourceDelay)
{
    return sourceDelay > 0 ? sourceDelay : 100;
}

QJsonObject inspect(const Source &source, const QJsonObject &options)
{
    const QString target = options.value("target").toString();
    QJsonArray sizes;
    QJsonArray impacts;
    for (const auto size : source.sizes) {
        if (!validSize(size) || (source.type != "vector" && !representableRaster(size)))
            return failure("source-dimensions");
        sizes.append(QJsonArray{ size.width(), size.height() });
    }
    if (source.type == "vector")
        impacts.append("rasterize");
    if (source.type == "raw")
        impacts.append("raw-develop");
    if (source.rawPreview)
        impacts.append("raw-preview");
    if (source.hdr)
        impacts.append("hdr-to-sdr");
    if (source.alpha && (target == "jpg" || target == "bmp"))
        impacts.append("flatten");
    if (target == "gif")
        impacts.append("palette");
    if (source.highDepth
        && ((target != "png" && target != "tiff") || options.value("depth").toInt() == 8))
        impacts.append("reduce-depth");
    if (source.wide
        && (target == "gif" || target == "bmp" || target == "webp"
            || !options.value("icc").toBool(true)))
        impacts.append("color-conversion");
    if (source.untagged)
        impacts.append("assume-srgb");
    const QString sequence = options.value("sequence").toString();
    QString timelineError;
    if (source.type == "animation" && (target == "gif" || target == "webp")
        && (sequence.isEmpty() || sequence == "preserve")) {
        qint64 time = 0;
        bool defaultedDelay = false;
        for (const int original : source.delays) {
            const int delay = target == "webp" ? webpDelay(original) : original;
            defaultedDelay |= target == "webp" && delay != original;
            const qint64 ticks = (time + delay + 5) / 10 - (time + 5) / 10;
            if ((target == "gif" && (delay <= 10 || ticks < 2 || ticks > 65535))
                || (target == "webp" && delay > 0xffffff))
                timelineError = "animation-timing";
            time += delay;
            if (time > INT_MAX)
                timelineError = "animation-timing";
        }
        // A WebP loop field uses total plays. Image I/O's GIF writer also
        // takes total plays and cannot encode 65536 without wrapping.
        if (source.repeats >= 65535)
            return failure("animation-loops");
        if ((sequence == "preserve" || target == "webp") && !timelineError.isEmpty())
            return failure(timelineError);
        if (defaultedDelay)
            impacts.append("animation-delay-default");
    }
    QJsonObject info{
        { "type", source.type }, { "sizes", sizes },        { "count", int(source.sizes.size()) },
        { "impacts", impacts },  { "alpha", source.alpha }, { "highDepth", source.highDepth }
    };
    if (source.avifSequence) {
        QJsonArray frames;
        for (int i = 0; i < source.sizes.size(); ++i)
            frames.append(QJsonArray{ source.sizes.at(i).width(), source.sizes.at(i).height(),
                                      source.delays.at(i), source.avifHDR.at(i) });
        info.insert("avisFrames", frames);
    }
    if (!timelineError.isEmpty())
        info.insert("timelineError", timelineError);
    return info;
}

QColorSpace pixelSpace(CGColorSpaceRef space)
{
    if (space && CGColorSpaceGetModel(space) == kCGColorSpaceModelRGB) {
        const CFObject<CFDataRef> icc(CGColorSpaceCopyICCData(space));
        if (icc && CFDataGetLength(icc.get()) <= 4 * 1024 * 1024) {
            const QColorSpace decoded = QColorSpace::fromIccProfile(
                    QByteArray(reinterpret_cast<const char *>(CFDataGetBytePtr(icc.get())),
                               CFDataGetLength(icc.get())));
            if (decoded.isValid())
                return decoded;
        }
    }
    return QColorSpace(QColorSpace::SRgb);
}

QImage pixels(CGImageRef source, bool highDepth, bool forceSRgb = false)
{
    if (!source)
        return { };
    const auto width = CGImageGetWidth(source);
    const auto height = CGImageGetHeight(source);
    if (qMax(width, height) > size_t(std::numeric_limits<int>::max()))
        return { };
    const QSize size{ int(width), int(height) };
    if (!validSize(size))
        return { };
    QImage result(size,
                  highDepth ? QImage::Format_RGBA64_Premultiplied
                            : QImage::Format_RGBA8888_Premultiplied);
    if (result.isNull())
        return { };
    const auto profile =
            forceSRgb ? QColorSpace(QColorSpace::SRgb) : pixelSpace(CGImageGetColorSpace(source));
    const QByteArray icc = profile.iccProfile();
    const CFObject<CFDataRef> data(
            CFDataCreate(nullptr, reinterpret_cast<const UInt8 *>(icc.constData()), icc.size()));
    CFObject<CGColorSpaceRef> space(CGColorSpaceCreateWithICCData(data.get()));
    if (!space)
        space.reset(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    const CGBitmapInfo info = kCGImageAlphaPremultipliedLast
            | (highDepth ? kCGBitmapByteOrder16Host : kCGBitmapByteOrder32Big);
    const CFObject<CGContextRef> context(
            CGBitmapContextCreate(result.bits(), size.width(), size.height(), highDepth ? 16 : 8,
                                  result.bytesPerLine(), space.get(), info));
    if (!context)
        return { };
    CGContextSetBlendMode(context.get(), kCGBlendModeCopy);
    CGContextDrawImage(context.get(), CGRectMake(0, 0, size.width(), size.height()), source);
    result.setColorSpace(profile);
    return result;
}

struct PngInput
{
    const uchar *bytes;
    qsizetype remaining;
};

void readPngBytes(png_structp png, png_bytep destination, png_size_t amount)
{
    auto *input = static_cast<PngInput *>(png_get_io_ptr(png));
    if (amount > size_t(input->remaining))
        png_error(png, "truncated PNG");
    memcpy(destination, input->bytes, amount);
    input->bytes += amount;
    input->remaining -= amount;
}

QImage readPng(const Source &source, CGColorSpaceRef profile)
{
    const auto size = dimensions(properties(source.image.get(), 0));
    const int orientation =
            [properties(source.image.get(), 0)[(__bridge NSString *)kCGImagePropertyOrientation]
                    intValue];
    const auto rawSize = orientation >= 5 && orientation <= 8 ? size.transposed() : size;
    if (!validSize(rawSize))
        return { };
    QImage result(rawSize, source.highDepth ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
    if (result.isNull())
        return { };
    result.setColorSpace(pixelSpace(profile));
    PngInput input{ source.bytes, source.file.size() };
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png)
        return { };
    png_infop info = png_create_info_struct(png);
    if (!info || setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        return { };
    }
    png_set_user_limits(png, rawSize.width(), rawSize.height());
    png_set_chunk_malloc_max(png, 4 * 1024 * 1024);
    png_set_chunk_cache_max(png, 128);
    png_set_read_fn(png, &input, readPngBytes);
    png_read_info(png, info);
    const int color = png_get_color_type(png, info);
    const int depth = png_get_bit_depth(png, info);
    if ((depth == 16) != source.highDepth
        || png_get_image_width(png, info) != png_uint_32(rawSize.width())
        || png_get_image_height(png, info) != png_uint_32(rawSize.height())) {
        png_destroy_read_struct(&png, &info, nullptr);
        return { };
    }
    if (color == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png);
    if (color == PNG_COLOR_TYPE_GRAY && depth < 8)
        png_set_expand_gray_1_2_4_to_8(png);
    const bool transparency = png_get_valid(png, info, PNG_INFO_tRNS);
    if (transparency)
        png_set_tRNS_to_alpha(png);
    if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    if (!(color & PNG_COLOR_MASK_ALPHA) && !transparency)
        png_set_add_alpha(png, depth == 16 ? 65535 : 255, PNG_FILLER_AFTER);
    if (depth == 16)
        png_set_swap(png);
    const int passes = png_set_interlace_handling(png);
    png_read_update_info(png, info);
    if (png_get_rowbytes(png, info) != png_size_t(result.bytesPerLine())) {
        png_destroy_read_struct(&png, &info, nullptr);
        return { };
    }
    auto *pixels = result.bits();
    const auto stride = result.bytesPerLine();
    memset(pixels, 0, result.sizeInBytes());
    for (int pass = 0; pass < passes; ++pass) {
        for (int row = 0; row < rawSize.height(); ++row)
            png_read_row(png, pixels + row * stride, nullptr);
    }
    png_read_end(png, nullptr);
    png_destroy_read_struct(&png, &info, nullptr);
    return result;
}

QImage oriented(QImage image, int orientation)
{
    if (orientation == 2 || orientation == 4 || orientation == 5 || orientation == 7) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        image = std::move(image).flipped(orientation == 4 ? Qt::Vertical : Qt::Horizontal);
#else
        image = image.mirrored(orientation != 4, orientation == 4);
#endif
    }
    const int rotation = orientation == 3
            ? 180
            : ((orientation == 6 || orientation == 7)
                       ? 90
                       : ((orientation == 5 || orientation == 8) ? -90 : 0));
    return rotation == 0 ? image : image.transformed(QTransform().rotate(rotation));
}

// Each worker handles one source. Reuse the device and context across frames.
CIContext *conversionContext()
{
    static CIContext *context = []() -> CIContext * {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device || qEnvironmentVariableIsSet("FOVELLE_DISABLE_METAL_CONVERSION"))
            return nil;
        return [CIContext contextWithMTLDevice:device
                                       options:@{
                                           kCIContextCacheIntermediates : @NO
                                       }];
    }();
    return context;
}

bool lossyResize(const QJsonObject &config)
{
    const auto target = config.value("target").toString();
    return target == "jpg" || (target == "webp" && !config.value("lossless").toBool());
}

struct Frames
{
    Source &source;
    QBuffer gifBytes;
    QImageReader gif;
    std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)> webp{
        nullptr, WebPAnimDecoderDelete
    };
    int animationIndex = 0;

    explicit Frames(Source &input) : source(input), gif(&gifBytes, "gif")
    {
        if (source.type == "animation" && source.format == "com.compuserve.gif") {
            gifBytes.setData(QByteArray::fromRawData(reinterpret_cast<const char *>(source.bytes),
                                                     source.file.size()));
            gifBytes.open(QIODevice::ReadOnly);
        } else if (source.type == "animation" && source.format == "org.webmproject.webp") {
            WebPAnimDecoderOptions options{ };
            if (WebPAnimDecoderOptionsInit(&options)) {
                options.color_mode = MODE_RGBA;
                options.use_threads = !source.sizes.isEmpty()
                        && qint64(source.sizes.first().width()) * source.sizes.first().height()
                                >= 1024 * 1024;
                const WebPData data{ source.bytes, size_t(source.file.size()) };
                webp.reset(WebPAnimDecoderNew(&data, &options));
            }
        }
    }

    QImage read(int index, QSize size, bool allowSubsample)
    {
        if (source.avifSequence) {
            auto frame = source.avifSequence->sdrFrame(index);
            if (frame.image.size() != source.sizes.at(index)
                || frame.delay != source.delays.at(index)
                || frame.sourceHDR != source.avifHDR.at(index))
                return { };
            return std::move(frame.image);
        }
        if (source.type == "vector") {
            if (source.pdf.isValid())
                return QVCocoaFunctions::renderPDFVectorTile(
                        source.pdf.encodedData, source.pdf.logicalSize,
                        QRectF(QPointF(), source.pdf.logicalSize), size);
            QImage canvas(size, QImage::Format_RGBA8888_Premultiplied);
            if (canvas.isNull())
                return { };
            canvas.fill(Qt::transparent);
            QPainter painter(&canvas);
            source.svg.render(&painter, QRectF(QPointF(), QSizeF(size)));
            painter.end();
            canvas.setColorSpace(source.svgSpace);
            return canvas;
        }
        if (source.portableFloatmap || source.qtRaster) {
            QBuffer buffer;
            buffer.setData(source.content());
            buffer.open(QIODevice::ReadOnly);
            if (source.portableFloatmap) {
                QImage decoded;
                if (QvColor::readPortableFloatmap(buffer, &decoded).isValid())
                    decoded.convertToColorSpace(QColorSpace(QColorSpace::SRgb));
                return decoded;
            }
            ImageDecoding::Reader reader(&buffer, source.format.toLatin1());
            QImage decoded = reader.decode().image;
            if (!decoded.isNull() && !decoded.colorSpace().isValid())
                decoded.setColorSpace(QColorSpace(QColorSpace::SRgb));
            return decoded;
        }
        if (source.raw) {
            CIImage *image = source.raw.outputImage;
            const CFObject<CGColorSpaceRef> space(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
            if (!image || !space)
                return { };
            const auto render = [&](CIContext *context) {
                return [context createCGImage:image
                                     fromRect:image.extent
                                       format:kCIFormatRGBA16
                                   colorSpace:space.get()
                                     deferred:NO];
            };
            const bool large = image.extent.size.width * image.extent.size.height >= 1024 * 1024;
            CFObject<CGImageRef> developed(large ? render(conversionContext()) : nullptr);
            if (!developed)
                developed.reset(render([CIContext contextWithOptions:@{
                    kCIContextUseSoftwareRenderer : @YES
                }]));
            return pixels(developed.get(), true);
        }
        if (source.developedRaw)
            return pixels(source.developedRaw.get(), true);
        if (source.rawPreview)
            return oriented(pixels(source.rawPreview.get(), false), source.rawPreviewOrientation);
        if (source.type == "animation" && (webp || gifBytes.isOpen())) {
            QImage canvas;
            while (animationIndex <= index) {
                if (webp) {
                    uint8_t *buffer = nullptr;
                    int timestamp = 0;
                    if (!WebPAnimDecoderGetNext(webp.get(), &buffer, &timestamp))
                        return { };
                    const QSize geometry = source.sizes.at(animationIndex);
                    canvas = QImage(buffer, geometry.width(), geometry.height(),
                                    QImage::Format_RGBA8888)
                                     .copy();
                } else {
                    canvas = gif.read();
                    if (canvas.isNull())
                        return { };
                }
                ++animationIndex;
            }
            canvas.setColorSpace(QColorSpace(QColorSpace::SRgb));
            return canvas;
        }
        const auto original = source.sizes.at(index);
        index += source.imageIndex;
        NSMutableDictionary *decodeOptions = [NSMutableDictionary
                dictionaryWithObject:@NO
                              forKey:(__bridge NSString *)kCGImageSourceShouldCache];
        if (source.hdr)
            decodeOptions[(__bridge NSString *)kCGImageSourceDecodeRequest] =
                    (__bridge NSString *)kCGImageSourceDecodeToSDR;
        if (allowSubsample && source.format == "public.jpeg" && !source.hdr && !source.highDepth) {
            for (const int factor : { 8, 4, 2 }) {
                // Leave 2x source samples for the final linear-light filter.
                if (original.width() / factor >= 2LL * size.width()
                    && original.height() / factor >= 2LL * size.height()) {
                    decodeOptions[(__bridge NSString *)kCGImageSourceSubsampleFactor] = @(factor);
                    break;
                }
            }
        }
        CFObject<CGImageRef> decoded(CGImageSourceCreateImageAtIndex(
                source.image.get(), index, (__bridge CFDictionaryRef)decodeOptions));
        if (!decoded && decodeOptions[(__bridge NSString *)kCGImageSourceSubsampleFactor]) {
            [decodeOptions removeObjectForKey:(__bridge NSString *)kCGImageSourceSubsampleFactor];
            decoded.reset(CGImageSourceCreateImageAtIndex(source.image.get(), index,
                                                          (__bridge CFDictionaryRef)decodeOptions));
        }
        if (!decoded
            || CGImageSourceGetStatusAtIndex(source.image.get(), index) != kCGImageStatusComplete)
            return { };
        const int orientation =
                [properties(source.image.get(),
                            index)[(__bridge NSString *)kCGImagePropertyOrientation] intValue];
        if (source.format == "public.png" && !source.animatedPng && !source.hdr)
            return oriented(readPng(source, CGImageGetColorSpace(decoded.get())), orientation);
        return oriented(pixels(decoded.get(), source.highDepth, source.hdr), orientation);
    }
};

// Use only for large lossy reductions. The regular path remains authoritative
// for unchanged geometry, high-depth output and unsupported ICC profiles.
QImage metalReduction(const QImage &input, QSize size, bool flatten, bool keepICC,
                      const QString &background)
{
    if (input.isNull() || input.width() < size.width() || input.height() < size.height()
        || qint64(input.width()) * input.height() < 4LL * 1024 * 1024
        || qint64(size.width()) * size.height() * 2 > qint64(input.width()) * input.height()
        || input.width() > 16384 || input.height() > 16384 || !input.colorSpace().isValid()
        || (keepICC && input.colorSpace() != QColorSpace(QColorSpace::SRgb)))
        return { };
    CIContext *context = conversionContext();
    if (!context)
        return { };
    const auto profile = input.colorSpace().iccProfile();
    const CFObject<CGColorSpaceRef> source(
            CGColorSpaceCreateWithICCData((__bridge CFDataRef)profile.toNSData()));
    const CFObject<CGColorSpaceRef> output(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    if (!source || !output || CGColorSpaceGetModel(source.get()) != kCGColorSpaceModelRGB)
        return { };
    const bool wide = input.depth() > 32;
    const auto rgba = input.convertToFormat(wide ? QImage::Format_RGBA64_Premultiplied
                                                 : QImage::Format_RGBA8888_Premultiplied);
    if (rgba.isNull())
        return { };
    // Retain the implicitly shared storage until Core Image releases its graph.
    NSData *pixelsData =
            [[NSData alloc] initWithBytesNoCopy:const_cast<uchar *>(rgba.constBits())
                                         length:rgba.sizeInBytes()
                                    deallocator:^(void *, NSUInteger) { Q_UNUSED(rgba); }];
    CIImage *image = [CIImage imageWithBitmapData:pixelsData
                                      bytesPerRow:rgba.bytesPerLine()
                                             size:CGSizeMake(rgba.width(), rgba.height())
                                           format:wide ? kCIFormatRGBA16 : kCIFormatRGBA8
                                       colorSpace:source.get()];
    const auto scale = CGAffineTransformMakeScale(double(size.width()) / rgba.width(),
                                                  double(size.height()) / rgba.height());
    image = [image imageByApplyingTransform:scale highQualityDownsample:YES];
    if (!image)
        return { };
    if (flatten) {
        QColor fill(background);
        if (!fill.isValid())
            fill = Qt::white;
        if (fill.alpha() != 255)
            return { };
        CIColor *color = [CIColor colorWithRed:fill.redF()
                                         green:fill.greenF()
                                          blue:fill.blueF()
                                         alpha:1
                                    colorSpace:output.get()];
        image = [image imageByCompositingOverImage:[CIImage imageWithColor:color]];
    }
    const CFObject<CGImageRef> cg([context
            createCGImage:image
                 fromRect:CGRectMake(0, 0, size.width(), size.height())
                   format:kCIFormatRGBA8
               colorSpace:output.get()
                 deferred:NO]);
    if (!cg || CGImageGetWidth(cg.get()) != size_t(size.width())
        || CGImageGetHeight(cg.get()) != size_t(size.height()))
        return { };
    return pixels(cg.get(), false, true).convertToFormat(QImage::Format_RGBA8888);
}

QImage transform(QImage image, QSize size, bool high, bool opaque, bool keepICC,
                 const QString &background)
{
    if (image.isNull())
        return { };
    const bool process = image.size() != size || (image.hasAlphaChannel() && opaque)
            || (!keepICC && image.colorSpace() != QColorSpace(QColorSpace::SRgb));
    const QColorSpace srgb(QColorSpace::SRgb);
    const QColorSpace output = keepICC ? image.colorSpace() : srgb;
    if (process) {
        image = image.convertToFormat(QImage::Format_RGBA64_Premultiplied);
        const auto profileLinear =
                output.withTransferFunction(QColorSpace::TransferFunction::Linear);
        const QColorSpace linear =
                profileLinear.isValid() ? profileLinear : QColorSpace(QColorSpace::SRgbLinear);
        image.convertToColorSpace(linear);
        if (image.size() != size)
            image = image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (opaque) {
            QImage matte(size, QImage::Format_RGBA64_Premultiplied);
            if (matte.isNull())
                return { };
            matte.setColorSpace(srgb);
            const QColor fill(background);
            matte.fill(fill.isValid() ? fill : QColor(Qt::white));
            matte.convertToColorSpace(linear);
            QPainter painter(&matte);
            painter.drawImage(0, 0, image);
            painter.end();
            image = std::move(matte);
        }
        image.convertToColorSpace(output);
    }
    return image.convertToFormat(high ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
}

NSDictionary *metadata(NSDictionary *original, const QJsonObject &options)
{
    NSMutableDictionary *result = [NSMutableDictionary dictionary];
    if (options.value("exif").toBool(true)) {
        NSDictionary *source = original[(__bridge NSString *)kCGImagePropertyExifDictionary];
        NSMutableDictionary *exif = [NSMutableDictionary dictionary];
        for (NSString *key in @[
                 (__bridge NSString *)kCGImagePropertyExifDateTimeOriginal,
                 (__bridge NSString *)kCGImagePropertyExifDateTimeDigitized,
                 (__bridge NSString *)kCGImagePropertyExifExposureTime,
                 (__bridge NSString *)kCGImagePropertyExifFNumber,
                 (__bridge NSString *)kCGImagePropertyExifFocalLength
             ]) {
            id value = source[key];
            if ([value isKindOfClass:[NSNumber class]]
                || ([value isKindOfClass:[NSString class]] && [value length] <= 32))
                exif[key] = value;
        }
        if (exif.count)
            result[(__bridge NSString *)kCGImagePropertyExifDictionary] = exif;
        NSString *date = original[(__bridge NSString *)kCGImagePropertyTIFFDictionary]
                                 [(__bridge NSString *)kCGImagePropertyTIFFDateTime];
        if ([date isKindOfClass:[NSString class]] && date.length == 19)
            result[(__bridge NSString *)kCGImagePropertyTIFFDictionary] =
                    @{ (__bridge NSString *)kCGImagePropertyTIFFDateTime : date };
    }
    if (options.value("gps").toBool()) {
        NSDictionary *gps = original[(__bridge NSString *)kCGImagePropertyGPSDictionary];
        NSString *latRef = gps[(__bridge NSString *)kCGImagePropertyGPSLatitudeRef];
        NSString *lonRef = gps[(__bridge NSString *)kCGImagePropertyGPSLongitudeRef];
        NSNumber *lat = gps[(__bridge NSString *)kCGImagePropertyGPSLatitude];
        NSNumber *lon = gps[(__bridge NSString *)kCGImagePropertyGPSLongitude];
        if (([latRef isEqual:@"N"] || [latRef isEqual:@"S"])
            && ([lonRef isEqual:@"E"] || [lonRef isEqual:@"W"]) &&
            [lat isKindOfClass:[NSNumber class]] && [lon isKindOfClass:[NSNumber class]]
            && lat.doubleValue >= 0 && lat.doubleValue <= 90 && lon.doubleValue >= 0
            && lon.doubleValue <= 180) {
            result[(__bridge NSString *)kCGImagePropertyGPSDictionary] = @{
                (__bridge NSString *)kCGImagePropertyGPSLatitudeRef : latRef,
                (__bridge NSString *)kCGImagePropertyGPSLatitude : lat,
                (__bridge NSString *)kCGImagePropertyGPSLongitudeRef : lonRef,
                (__bridge NSString *)kCGImagePropertyGPSLongitude : lon
            };
        }
    }
    return result;
}

CFObject<CGImageRef> cgImage(const QImage &image, bool high)
{
    const QByteArray icc = image.colorSpace().iccProfile();
    const CFObject<CFDataRef> profile(
            CFDataCreate(nullptr, reinterpret_cast<const UInt8 *>(icc.constData()), icc.size()));
    CFObject<CGColorSpaceRef> space(CGColorSpaceCreateWithICCData(profile.get()));
    if (!space)
        space.reset(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    auto storage = std::make_unique<QImage>(image);
    const CFObject<CGDataProviderRef> provider(CGDataProviderCreateWithData(
            storage.get(), storage->constBits(), storage->sizeInBytes(),
            [](void *data, const void *, size_t) { delete static_cast<QImage *>(data); }));
    if (!provider)
        return { };
    storage.release();
    return CFObject<CGImageRef>(CGImageCreate(
            image.width(), image.height(), high ? 16 : 8, high ? 64 : 32, image.bytesPerLine(),
            space.get(),
            kCGImageAlphaLast | (high ? kCGBitmapByteOrder16Host : kCGBitmapByteOrder32Big),
            provider.get(), nullptr, false, kCGRenderingIntentDefault));
}

QByteArray exifBlock(NSDictionary *tags)
{
    if (!tags.count)
        return { };
    NSMutableData *bytes = [NSMutableData data];
    const CFObject<CGImageDestinationRef> destination(CGImageDestinationCreateWithData(
            (__bridge CFMutableDataRef)bytes, CFSTR("public.jpeg"), 1, nullptr));
    QImage dot(1, 1, QImage::Format_RGBA8888);
    dot.fill(Qt::white);
    const auto pixel = cgImage(dot, false);
    if (!destination || !pixel)
        return { };
    CGImageDestinationAddImage(destination.get(), pixel.get(), (__bridge CFDictionaryRef)tags);
    if (!CGImageDestinationFinalize(destination.get()))
        return { };
    const auto *data = static_cast<const unsigned char *>(bytes.bytes);
    for (NSUInteger offset = 2; offset + 4 < bytes.length && data[offset] == 0xff;) {
        const int length = data[offset + 2] * 256 + data[offset + 3];
        if (length < 2 || offset + 2 + length > bytes.length)
            break;
        if (data[offset + 1] == 0xe1 && length >= 8
            && memcmp(data + offset + 4, "Exif\0\0", 6) == 0)
            return QByteArray(reinterpret_cast<const char *>(data + offset + 10), length - 8);
        offset += 2 + length;
    }
    return { };
}

struct OutputSink
{
    QFile file;
    qint64 limit;
    bool countOnly = false;
    qint64 counted = 0;

    bool flush() { return countOnly || file.flush(); }

    size_t write(const void *data, size_t size)
    {
        if (size > size_t(limit) || (countOnly ? counted : file.pos()) > limit - qint64(size))
            return 0;
        if (countOnly) {
            counted += qint64(size);
            return size;
        }
        const auto written = file.write(static_cast<const char *>(data), qint64(size));
        return written < 0 ? 0 : size_t(written);
    }
};

void pngWrite(png_structp writer, png_bytep data, png_size_t size)
{
    auto *sink = static_cast<OutputSink *>(png_get_io_ptr(writer));
    if (sink->write(data, size) != size)
        png_error(writer, "write failed");
}

bool writePng(OutputSink &sink, const QImage &image, bool high, bool keepICC, bool opaque,
              const QByteArray &exif, int compression, int resolution)
{
    const QByteArray icc = keepICC ? image.colorSpace().iccProfile() : QByteArray{ };
    const QImage rgb = opaque
            ? image.convertToFormat(high ? QImage::Format_RGBA64 : QImage::Format_RGB888)
            : image;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png)
        return false;
    png_infop info = png_create_info_struct(png);
    if (!info || setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        return false;
    }
    png_set_write_fn(png, &sink, pngWrite, nullptr);
    png_set_IHDR(png, info, image.width(), image.height(), high ? 16 : 8,
                 opaque && !high ? PNG_COLOR_TYPE_RGB : PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_set_compression_level(png, qBound(0, compression, 9));
    if (resolution > 0)
        png_set_pHYs(png, info, resolution, resolution, PNG_RESOLUTION_METER);
    if (!icc.isEmpty())
        png_set_iCCP(png, info, "ICC", PNG_COMPRESSION_TYPE_BASE,
                     reinterpret_cast<png_const_bytep>(icc.constData()), icc.size());
    else
        png_set_sRGB(png, info, PNG_sRGB_INTENT_PERCEPTUAL);
#ifdef PNG_WRITE_eXIf_SUPPORTED
    if (!exif.isEmpty())
        png_set_eXIf_1(png, info, exif.size(),
                       reinterpret_cast<png_bytep>(const_cast<char *>(exif.constData())));
#endif
    png_write_info(png, info);
    if (high)
        png_set_swap(png);
    for (int row = 0; row < rgb.height(); ++row)
        png_write_row(png, const_cast<png_bytep>(rgb.constScanLine(row)));
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    return sink.flush();
}

bool writeBmp(OutputSink &sink, const QImage &image)
{
    if (bmpOutputBytes(image.size()) > sink.limit)
        return false;
    const QImage rgb = image.convertToFormat(QImage::Format_BGR888);
    QImageWriter writer(&sink.file, "bmp");
    return writer.write(rgb) && sink.file.flush();
}

size_t appendImageData(void *context, const void *buffer, size_t length)
{
    return static_cast<OutputSink *>(context)->write(buffer, length);
}

int appendWebP(const uint8_t *data, size_t size, const WebPPicture *picture)
{
    return appendImageData(picture->custom_ptr, data, size) == size ? 1 : 0;
}

bool needsMeasurementFile(const QJsonObject &options)
{
    const auto target = options.value("target").toString();
    return target == "bmp" || (target == "jpg" && options.value("icc").toBool(true));
}

class Encoder
{
public:
    Encoder(const QJsonObject &options, Source &source, int count, QSize size, qint64 bytes,
            bool keepEveryFrame)
        : config(options),
          input(source),
          target(options.value("target").toString()),
          count(count),
          high((target == "png" || target == "tiff")
               && (options.value("depth").toInt() == 16
                   || (source.highDepth && options.value("depth").toInt() != 8))),
          opaque(target == "bmp" || target == "jpg"),
          keepICC(options.value("icc").toBool(true)
                  && (target == "jpg" || target == "tiff" || target == "png")),
          sink{ QFile(), bytes }
    {
        if (target == "webp" && count > 1) {
            const int loops = playCountForRepeats(source.repeats);
            if (keepEveryFrame) {
                mux.reset(WebPMuxNew());
                const WebPMuxAnimParams params{ 0, loops };
                if (mux
                    && (WebPMuxSetAnimationParams(mux.get(), &params) != WEBP_MUX_OK
                        || WebPMuxSetCanvasSize(mux.get(), size.width(), size.height())
                                != WEBP_MUX_OK))
                    mux.reset();
                return;
            }
            WebPAnimEncoderOptions opts{ };
            if (WebPAnimEncoderOptionsInit(&opts)) {
                opts.anim_params.loop_count = loops;
                animation.reset(WebPAnimEncoderNew(size.width(), size.height(), &opts));
            }
        }
    }

    bool open(const QByteArray &name, const QString &identity)
    {
        const bool retainJpegProfile = target == "jpg" && keepICC;
        const int access = retainJpegProfile ? O_RDWR : O_WRONLY;
        const int fd = openat(StageDescriptor, name.constData(), O_NOFOLLOW | access | O_NONBLOCK);
        if (fd < 0)
            return false;
        struct stat info{ };
        if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size != StageInitialSize
            || info.st_nlink != 1
            || QString::number(info.st_dev) + ':' + QString::number(info.st_ino) != identity) {
            close(fd);
            return false;
        }
        return openDescriptor(fd, retainJpegProfile ? QIODevice::ReadWrite : QIODevice::WriteOnly);
    }

    bool openMeasurement()
    {
        // Stream the same encoder callbacks without storing a second copy.
        // JPEG profile insertion reads back and rewrites the encoded stream.
        if (!needsMeasurementFile(config)) {
            sink.countOnly = true;
            return initializeEncoder();
        }
        QTemporaryFile temporary(QDir::tempPath() + "/fovelle-measure-XXXXXX");
        if (!temporary.open() || unlink(QFile::encodeName(temporary.fileName()).constData()) != 0)
            return false;
        temporary.setAutoRemove(false);
        const int fd = dup(temporary.handle());
        return fd >= 0 && openDescriptor(fd, QIODevice::ReadWrite);
    }

    bool needsIndividualFrames() const { return retryAnimation; }
    qint64 encodedSize() const { return fileBytes; }

    bool openDescriptor(int fd, QIODevice::OpenMode mode)
    {
        if (!sink.file.open(fd, mode, QFileDevice::AutoCloseHandle)) {
            close(fd);
            return false;
        }
        return initializeEncoder();
    }

    bool initializeEncoder()
    {
        if (target == "png" || target == "bmp" || target == "webp")
            return true;
        const CGDataConsumerCallbacks callbacks{ appendImageData, nullptr };
        consumer.reset(CGDataConsumerCreate(&sink, &callbacks));
        const CFStringRef type = target == "jpg"
                ? CFSTR("public.jpeg")
                : (target == "tiff" ? CFSTR("public.tiff") : CFSTR("com.compuserve.gif"));
        destination.reset(
                CGImageDestinationCreateWithDataConsumer(consumer.get(), type, count, nullptr));
        if (destination && target == "gif" && count > 1 && input.repeats >= 0) {
            CGImageDestinationSetProperties(
                    destination.get(), (__bridge CFDictionaryRef) @{
                        (__bridge NSString *)kCGImagePropertyGIFDictionary : @{
                            (__bridge NSString *)
                            kCGImagePropertyGIFLoopCount : @(playCountForRepeats(input.repeats))
                        }
                    });
        }
        return bool(destination);
    }

    bool add(QImage image, QSize size, int index)
    {
        const auto background = config.value("background").toString();
        // An isolated one-shot worker pays the entire Metal startup cost.
        // Reuse an existing RAW context or amortize it over animated output.
        const bool amortized = count > 1 || input.raw != nil
                || qint64(image.width()) * image.height() >= 64LL * 1024 * 1024
                || qEnvironmentVariableIsSet("FOVELLE_FORCE_METAL_REDUCTION");
        auto reduced = lossyResize(config) && amortized
                ? metalReduction(image, size, opaque && input.alpha, keepICC, background)
                : QImage();
        image = reduced.isNull() ? transform(std::move(image), size, high, opaque && input.alpha,
                                             keepICC, background)
                                 : std::move(reduced);
        if (image.isNull())
            return false;
        const QString unit = config.value("unit").toString();
        const bool physicalSize = config.value("sizeMode") == "custom"
                && (unit == "in" || unit == "cm" || unit == "mm");
        const int pixelsPerMeter = physicalSize ? qRound(PixelsPerInch / 0.0254) : 0;
        if (pixelsPerMeter > 0) {
            image.setDotsPerMeterX(pixelsPerMeter);
            image.setDotsPerMeterY(pixelsPerMeter);
        }
        const bool gpsTarget = target == "jpg" || target == "png";
        NSDictionary *tags = gpsTarget && input.image
                ? metadata(properties(input.image.get(), index), config)
                : @{ };
        if (target == "png") {
            const QByteArray exif = exifBlock(tags);
            if (tags.count && exif.isEmpty())
                return false;
            return writePng(sink, image, high, keepICC, !input.alpha, exif,
                            config.value("compression").toInt(6), pixelsPerMeter);
        }
        if (target == "bmp")
            return writeBmp(sink, image);
        if (target == "webp")
            return addWebp(image, index);
        if (target == "gif" && input.alpha) {
            for (int row = 0; row < image.height(); ++row) {
                auto *bytes = image.scanLine(row);
                for (int column = 0; column < image.width(); ++column)
                    bytes[column * 4 + 3] = bytes[column * 4 + 3] >= 128 ? 255 : 0;
            }
        }
        const auto encoded = cgImage(image, high);
        if (!encoded)
            return false;
        NSMutableDictionary *dictionary = [tags mutableCopy];
        if (physicalSize && (target == "jpg" || target == "tiff")) {
            dictionary[(__bridge NSString *)kCGImagePropertyDPIWidth] = @(PixelsPerInch);
            dictionary[(__bridge NSString *)kCGImagePropertyDPIHeight] = @(PixelsPerInch);
        }
        if (target == "jpg") {
            dictionary[(__bridge NSString *)kCGImageDestinationLossyCompressionQuality] =
                    @(qBound(1, config.value("quality").toInt(90), 100) / 100.0);
            if (keepICC)
                jpegProfile = image.colorSpace().iccProfile();
        }
        if (target == "tiff")
            dictionary[(__bridge NSString *)kCGImagePropertyTIFFDictionary] = @{
                (__bridge NSString *)
                kCGImagePropertyTIFFCompression : @(config.value("uncompressed").toBool() ? 1 : 5)
            };
        if (target == "gif" && count > 1) {
            const int delay =
                    qRound((timeline + input.delays.at(index)) / 10.0) - qRound(timeline / 10.0);
            timeline += input.delays.at(index);
            dictionary[(__bridge NSString *)kCGImagePropertyGIFDictionary] = @{
                (__bridge NSString *)kCGImagePropertyGIFUnclampedDelayTime : @(delay / 100.0),
                (__bridge NSString *)kCGImagePropertyGIFDelayTime : @(delay / 100.0)
            };
        }
        CGImageDestinationAddImage(destination.get(), encoded.get(),
                                   (__bridge CFDictionaryRef)dictionary);
        return sink.file.error() == QFileDevice::NoError;
    }

    bool finish()
    {
        if (destination && !CGImageDestinationFinalize(destination.get()))
            return false;
        // Some ImageIO versions omit the ICC for a recognized JPEG color space such as sRGB.
        if (!jpegProfile.isEmpty()
            && (!sink.file.flush()
                || !QvColor::ensureJpegIccProfile(sink.file, jpegProfile, sink.limit)))
            return false;
        if (animation || mux) {
            WebPData data;
            WebPDataInit(&data);
            bool ok = mux ? WebPMuxAssemble(mux.get(), &data) == WEBP_MUX_OK
                          : WebPAnimEncoderAdd(animation.get(), nullptr, timeline, nullptr)
                            && WebPAnimEncoderAssemble(animation.get(), &data);
            if (ok && animation) {
                std::unique_ptr<WebPDemuxer, decltype(&WebPDemuxDelete)> frames(WebPDemux(&data),
                                                                                WebPDemuxDelete);
                retryAnimation =
                        frames && WebPDemuxGetI(frames.get(), WEBP_FF_FRAME_COUNT) != count;
                ok = frames && !retryAnimation;
            }
            ok = ok && appendImageData(&sink, data.bytes, data.size) == data.size;
            WebPDataClear(&data);
            if (!ok)
                return false;
        }
        if (!sink.flush())
            return false;
        fileBytes = sink.countOnly ? sink.counted : sink.file.size();
        if (fileBytes <= 0 || fileBytes > sink.limit)
            return false;
        if (!sink.countOnly)
            sink.file.close();
        return sink.file.error() == QFileDevice::NoError;
    }

private:
    bool addWebp(const QImage &image, int index)
    {
        WebPConfig options{ };
        WebPPicture picture{ };
        if (!WebPConfigInit(&options) || !WebPPictureInit(&picture))
            return false;
        options.quality = qBound(1, config.value("quality").toInt(85), 100);
        options.lossless = config.value("lossless").toBool();
        options.method = qBound(0, config.value("method").toInt(4), 6);
        options.exact = options.lossless;
        options.thread_level =
                !options.lossless && qint64(image.width()) * image.height() >= 1024 * 1024;
        picture.width = image.width();
        picture.height = image.height();
        picture.use_argb = options.lossless;
        picture.writer = appendWebP;
        picture.custom_ptr = &sink;
        bool ok = WebPPictureImportRGBA(&picture, image.constBits(), image.bytesPerLine());
        if (ok && mux) {
            WebPMemoryWriter buffer;
            WebPMemoryWriterInit(&buffer);
            picture.writer = WebPMemoryWrite;
            picture.custom_ptr = &buffer;
            ok = WebPEncode(&options, &picture) && buffer.size <= size_t(sink.limit - muxBytes);
            if (ok) {
                const WebPMuxFrameInfo frame{ { buffer.mem, buffer.size },
                                              0,
                                              0,
                                              webpDelay(input.delays.at(index)),
                                              WEBP_CHUNK_ANMF,
                                              WEBP_MUX_DISPOSE_NONE,
                                              WEBP_MUX_NO_BLEND,
                                              { 0 } };
                ok = WebPMuxPushFrame(mux.get(), &frame, 1) == WEBP_MUX_OK;
                muxBytes += qint64(buffer.size);
            }
            WebPMemoryWriterClear(&buffer);
        } else if (ok && count > 1) {
            ok = animation && WebPAnimEncoderAdd(animation.get(), &picture, timeline, &options);
            timeline += webpDelay(input.delays.at(index));
        } else if (ok) {
            ok = WebPEncode(&options, &picture);
        }
        WebPPictureFree(&picture);
        return ok;
    }

    QJsonObject config;
    Source &input;
    QString target;
    int count;
    bool high;
    bool opaque;
    bool keepICC;
    int timeline = 0;
    qint64 fileBytes = 0;
    qint64 muxBytes = 0;
    bool retryAnimation = false;
    QByteArray jpegProfile;
    OutputSink sink;
    CFObject<CGDataConsumerRef> consumer;
    CFObject<CGImageDestinationRef> destination;
    std::unique_ptr<WebPAnimEncoder, decltype(&WebPAnimEncoderDelete)> animation{
        nullptr, WebPAnimEncoderDelete
    };
    std::unique_ptr<WebPMux, decltype(&WebPMuxDelete)> mux{ nullptr, WebPMuxDelete };
};

bool verify(const QByteArray &name, const QJsonArray &dimensions, const QJsonObject &options,
            const Source &source, qint64 *stagingBytes)
{
    const int fd = openat(StageDescriptor, name.constData(), O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return false;
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        close(fd);
        return false;
    }
    const qint64 size = file.size();
    if (size <= 0 || size > MaxStagedBytes - *stagingBytes)
        return false;
    *stagingBytes += size;
    const auto *contents = file.map(0, size);
    if (!contents)
        return false;
    const CFObject<CFDataRef> data(
            CFDataCreateWithBytesNoCopy(nullptr, contents, size, kCFAllocatorNull));
    const CFObject<CGImageSourceRef> output(CGImageSourceCreateWithData(data.get(), nullptr));
    const QHash<QString, QString> identifiers{
        { "jpg", "public.jpeg" },           { "png", "public.png" },
        { "webp", "org.webmproject.webp" }, { "gif", "com.compuserve.gif" },
        { "bmp", "com.microsoft.bmp" },     { "tiff", "public.tiff" }
    };
    const QString target = options.value("target").toString();
    if (!output || string(CGImageSourceGetType(output.get())) != identifiers.value(target)
        || CGImageSourceGetCount(output.get()) != size_t(dimensions.size()))
        return false;
    const int depth = options.value("depth").toInt();
    const bool high = (target == "png" || target == "tiff")
            && (depth == 16 || (depth != 8 && source.highDepth));
    for (int i = 0; i < dimensions.size(); ++i) {
        @autoreleasepool {
            if (!options.value("gps").toBool()
                && properties(output.get(),
                              i)[(__bridge NSString *)kCGImagePropertyGPSDictionary]) {
                return false;
            }
            const CFObject<CGImageRef> decoded(
                    CGImageSourceCreateImageAtIndex(output.get(), i, nullptr));
            const auto size = dimensions.at(i).toArray();
            if (!decoded || CGImageSourceGetStatusAtIndex(output.get(), i) != kCGImageStatusComplete
                || (high && CGImageGetBitsPerComponent(decoded.get()) != 16)
                || CGImageGetWidth(decoded.get()) != size_t(size.at(0).toInt())
                || CGImageGetHeight(decoded.get()) != size_t(size.at(1).toInt()))
                return false;
        }
    }
    return true;
}
} // namespace

QJsonObject worker(const QJsonObject &request)
{
    @autoreleasepool {
        const auto options = request.value("options").toObject();
        const bool measure = request.value("measure").toBool();
        if (!formats().contains(options.value("target").toString()))
            return failure("output-format");
        const QString version = request.value("version").toString();
        const auto plan = request.value("plan").toObject();
        // Hardware YUV conversion can differ from the reference decoder. Use
        // the original pixels for lossless and archival targets, also during
        // preflight when the effective lossless option is not yet finalized.
        Source input(request.value("source").toString(), version, plan,
                     !plan.isEmpty() && lossyResize(options));
        if (!input.error.isEmpty())
            return failure(input.error);
        const auto observed = inspect(input, options);
        if (observed.contains("error") || plan.isEmpty())
            return input.checkVersion(version) ? observed : failure("source-changed");
        if (observed.value("type") != plan.value("type")
            || observed.value("sizes") != plan.value("sizes"))
            return failure("source-changed");
        const auto allowed = plan.value("impacts").toArray();
        for (const auto &impact : observed.value("impacts").toArray()) {
            if (!allowed.contains(impact))
                return failure("impact-changed");
        }
        const auto sizes = plan.value("dimensions").toArray();
        const auto outputs = plan.value("outputs").toArray();
        const auto stageFiles = request.value("stageFiles").toArray();
        const int first = plan.value("first").toInt(-1);
        if ((!measure && outputs.size() != stageFiles.size()) || first < 0 || sizes.isEmpty()
            || first + sizes.size() > input.sizes.size()
            || (outputs.size() != sizes.size() && outputs.size() != 1))
            return failure("output-plan");
        const bool together = outputs.size() == 1;
        Frames frames(input);
        const qint64 limit =
                measure && needsMeasurementFile(options) ? 64LL * 1024 * 1024 : MaxStagedBytes;
        qint64 stagingBytes = 0;
        for (int output = 0; output < outputs.size(); ++output) {
            const QByteArray path = QByteArray::number(output) + ".part";
            const int begin = together ? 0 : output;
            const int count = together ? sizes.size() : 1;
            const auto geometry = sizes.at(begin).toArray();
            QJsonArray verifySizes;
            for (int j = begin; j < begin + count; ++j)
                verifySizes.append(sizes.at(j));
            const auto encode = [&](Frames &sourceFrames, bool keepEveryFrame, bool &retry) {
                Encoder encoder(options, input, count,
                                { geometry.at(0).toInt(), geometry.at(1).toInt() },
                                limit - stagingBytes, keepEveryFrame);
                const bool opened = measure ? encoder.openMeasurement()
                                            : encoder.open(path, stageFiles.at(output).toString());
                if (!opened)
                    return QStringLiteral("encoder-open");
                for (int j = begin; j < begin + count; ++j) {
                    @autoreleasepool {
                        const auto pair = sizes.at(j).toArray();
                        const QSize size(pair.at(0).toInt(), pair.at(1).toInt());
                        const int index = first + j;
                        if (!validSize(size, options.value("target").toString())
                            || !representableRaster(size))
                            return QStringLiteral("dimension-invalid");
                        if (!encoder.add(sourceFrames.read(index, size, lossyResize(options)), size,
                                         index))
                            return QStringLiteral("encode");
                    }
                }
                if (!encoder.finish()) {
                    retry = encoder.needsIndividualFrames();
                    return QStringLiteral("encoder-finish");
                }
                if (measure)
                    stagingBytes += encoder.encodedSize();
                return QString();
            };
            bool retry = false;
            QString error = encode(frames, false, retry);
            if (retry) {
                Frames replay(input);
                error = encode(replay, true, retry);
            }
            if (!error.isEmpty())
                return failure(error);
            if (!measure && !verify(path, verifySizes, options, input, &stagingBytes))
                return failure("verify");
        }
        if (!input.checkVersion(version))
            return failure("source-changed");
        return measure ? QJsonObject{ { "bytes", double(stagingBytes) } }
                       : QJsonObject{ { "written", int(outputs.size()) } };
    }
}
} // namespace ImageConversion
