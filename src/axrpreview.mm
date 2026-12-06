#include "axrpreview.h"

#import <CoreImage/CoreImage.h>
#import <ImageIO/ImageIO.h>

#include <array>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
// AXR keeps its rendered image in the main TIFF directory chain, under the
// standard JPEGInterchangeFormat tags. The RAW data live in a separate SubIFD.
struct TiffReader
{
    int fd;
    uint64_t size;
    bool littleEndian = false;

    bool read(uint64_t offset, void *data, size_t count) const
    {
        return offset <= size && count <= size - offset
                && pread(fd, data, count, off_t(offset)) == ssize_t(count);
    }

    uint16_t shortValue(const uint8_t *p) const
    {
        return littleEndian ? uint16_t(p[0] | p[1] << 8) : uint16_t(p[1] | p[0] << 8);
    }

    uint32_t longValue(const uint8_t *p) const
    {
        const uint32_t first = shortValue(p);
        const uint32_t second = shortValue(p + 2);
        return littleEndian ? first | second << 16 : second | first << 16;
    }
};

uint64_t jpegArea(CGImageSourceRef source)
{
    if (!source || CGImageSourceGetCount(source) != 1 || !CGImageSourceGetType(source)
        || !CFEqual(CGImageSourceGetType(source), CFSTR("public.jpeg")))
        return 0;
    NSDictionary *properties =
            [(NSDictionary *)CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr) autorelease];
    const uint64_t width = [properties[(id)kCGImagePropertyPixelWidth] unsignedLongLongValue];
    const uint64_t height = [properties[(id)kCGImagePropertyPixelHeight] unsignedLongLongValue];
    if (!width || !height || width > 16384 || height > 16384 || width * height > 64 * 1000 * 1000)
        return 0;
    return width * height;
}
} // namespace

CGImageRef copySonyAXRPreview(CFURLRef url, const int longestEdge)
{
    NSURL *fileURL = (NSURL *)url;
    if (!fileURL.isFileURL || ![fileURL.pathExtension.lowercaseString isEqualToString:@"axr"])
        return nullptr;
    const int fd = open(fileURL.fileSystemRepresentation, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        return nullptr;
    const auto preview = copySonyAXRPreview(fd, longestEdge);
    close(fd);
    return preview;
}

CGImageRef copySonyAXRPreview(const int fd, const int longestEdge)
{
    @autoreleasepool {
        struct stat info;
        CGImageSourceRef best = nullptr;
        uint64_t bestArea = 0;
        int orientation = 1;
        int primaryOrientation = 1;
        if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size >= 8) {
            TiffReader reader{ fd, uint64_t(info.st_size) };
            std::array<uint8_t, 8> header;
            if (reader.read(0, header.data(), header.size()) && header[0] == header[1]
                && (header[0] == 'I' || header[0] == 'M')) {
                reader.littleEndian = header[0] == 'I';
                uint32_t directory = reader.shortValue(header.data() + 2) == 42
                        ? reader.longValue(header.data() + 4)
                        : 0;
                constexpr uint32_t MaxJpegBytes = 32 * 1024 * 1024;
                for (int i = 0; directory >= header.size() && i < 16; ++i) {
                    std::array<uint8_t, 2> entryCount;
                    if (!reader.read(directory, entryCount.data(), entryCount.size()))
                        break;
                    const int count = reader.shortValue(entryCount.data());
                    if (count > 512)
                        break;
                    std::vector<uint8_t> entries(count * 12 + 4);
                    if (!reader.read(uint64_t(directory) + 2, entries.data(), entries.size()))
                        break;
                    uint32_t jpegOffset = 0;
                    uint32_t jpegSize = 0;
                    int directoryOrientation = 0;
                    for (int j = 0; j < count; ++j) {
                        const auto *entry = entries.data() + j * 12;
                        if (reader.longValue(entry + 4) != 1)
                            continue;
                        const auto type = reader.shortValue(entry + 2);
                        if (type != 3 && type != 4)
                            continue;
                        const uint32_t value = type == 3 ? reader.shortValue(entry + 8)
                                                         : reader.longValue(entry + 8);
                        switch (reader.shortValue(entry)) {
                        case 274:
                            if (value >= 1 && value <= 8)
                                directoryOrientation = int(value);
                            break;
                        case 513:
                            jpegOffset = value;
                            break;
                        case 514:
                            jpegSize = value;
                            break;
                        }
                    }
                    directory = reader.longValue(entries.data() + count * 12);
                    if (i == 0 && directoryOrientation)
                        primaryOrientation = directoryOrientation;
                    if (jpegOffset < header.size() || jpegSize < 4 || jpegSize > MaxJpegBytes
                        || uint64_t(jpegOffset) + jpegSize > reader.size)
                        continue;
                    NSMutableData *data = [NSMutableData dataWithLength:jpegSize];
                    if (!data || !reader.read(jpegOffset, data.mutableBytes, jpegSize))
                        continue;
                    const auto candidate = CGImageSourceCreateWithData((CFDataRef)data, nullptr);
                    const auto area = jpegArea(candidate);
                    if (area > bestArea) {
                        if (best)
                            CFRelease(best);
                        best = candidate;
                        bestArea = area;
                        orientation =
                                directoryOrientation ? directoryOrientation : primaryOrientation;
                    } else if (candidate) {
                        CFRelease(candidate);
                    }
                }
            }
        }
        if (!best)
            return nullptr;

        CGImageRef preview = longestEdge > 0
                ? CGImageSourceCreateThumbnailAtIndex(
                          best, 0, (CFDictionaryRef) @{
                              (id)kCGImageSourceThumbnailMaxPixelSize : @(longestEdge),
                              (id)kCGImageSourceCreateThumbnailFromImageAlways : @YES,
                          })
                : CGImageSourceCreateImageAtIndex(best, 0, nullptr);
        CFRelease(best);
        if (!preview || orientation == kCGImagePropertyOrientationUp)
            return preview;
        CIImage *oriented = [[CIImage imageWithCGImage:preview]
                imageByApplyingCGOrientation:(CGImagePropertyOrientation)orientation];
        CIContext *context = [CIContext contextWithOptions:@{kCIContextCacheIntermediates : @NO}];
        const auto transformed = [context createCGImage:oriented
                                               fromRect:oriented.extent
                                                 format:kCIFormatRGBA8
                                             colorSpace:CGImageGetColorSpace(preview)];
        CGImageRelease(preview);
        return transformed;
    }
}
