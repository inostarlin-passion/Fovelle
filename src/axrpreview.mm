#include "axrpreview.h"

#import <CoreImage/CoreImage.h>
#import <ImageIO/ImageIO.h>

#include <array>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
struct FileDescriptor
{
    int value;
    ~FileDescriptor()
    {
        if (value >= 0)
            close(value);
    }
};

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

    uint32_t primaryDirectory()
    {
        std::array<uint8_t, 8> header;
        if (!read(0, header.data(), header.size()) || header[0] != header[1]
            || (header[0] != 'I' && header[0] != 'M'))
            return 0;
        littleEndian = header[0] == 'I';
        return shortValue(header.data() + 2) == 42 ? longValue(header.data() + 4) : 0;
    }

    std::vector<uint8_t> directoryEntries(uint32_t offset) const
    {
        std::array<uint8_t, 2> entryCount;
        if (offset < 8 || !read(offset, entryCount.data(), entryCount.size()))
            return { };
        const int count = shortValue(entryCount.data());
        if (count > 512)
            return { };
        std::vector<uint8_t> entries(count * 12 + 4);
        if (!read(uint64_t(offset) + 2, entries.data(), entries.size()))
            return { };
        return entries;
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

bool hasSonyExtendedRawLayout(CFURLRef url)
{
    NSURL *fileURL = (NSURL *)url;
    if (!fileURL.isFileURL)
        return false;
    const FileDescriptor fd{ open(fileURL.fileSystemRepresentation,
                                  O_RDONLY | O_CLOEXEC | O_NONBLOCK) };
    if (fd.value < 0)
        return false;
    struct stat info;
    if (fstat(fd.value, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 8)
        return false;

    TiffReader reader{ fd.value, uint64_t(info.st_size) };
    const auto primary = reader.directoryEntries(reader.primaryDirectory());
    uint32_t rawDirectory = 0;
    bool sony = false;
    for (size_t i = 0; i + 12 <= primary.size(); i += 12) {
        const auto *entry = primary.data() + i;
        const auto tag = reader.shortValue(entry);
        const auto type = reader.shortValue(entry + 2);
        const auto count = reader.longValue(entry + 4);
        if (tag == 271 && type == 2 && count == 5) {
            std::array<char, 5> make;
            sony = reader.read(reader.longValue(entry + 8), make.data(), make.size())
                    && make == std::array<char, 5>{ 'S', 'O', 'N', 'Y', '\0' };
        } else if (tag == 330 && (type == 4 || type == 13) && count == 1) {
            rawDirectory = reader.longValue(entry + 8);
        }
    }
    if (!sony || !rawDirectory)
        return false;

    // Extended RAW stores three samples in a LinearRaw SubIFD. Ordinary
    // mosaiced ARW files store one CFA sample per pixel.
    const auto raw = reader.directoryEntries(rawDirectory);
    uint16_t photometric = 0;
    uint16_t samples = 0;
    for (size_t i = 0; i + 12 <= raw.size(); i += 12) {
        const auto *entry = raw.data() + i;
        if (reader.shortValue(entry + 2) != 3 || reader.longValue(entry + 4) != 1)
            continue;
        const auto tag = reader.shortValue(entry);
        if (tag == 262)
            photometric = reader.shortValue(entry + 8);
        else if (tag == 277)
            samples = reader.shortValue(entry + 8);
    }
    return photometric == 34892 && samples == 3;
}

CGImageRef copySonyAXRPreview(CFURLRef url, const int longestEdge)
{
    NSURL *fileURL = (NSURL *)url;
    if (!fileURL.isFileURL)
        return nullptr;
    const FileDescriptor fd{ open(fileURL.fileSystemRepresentation,
                                  O_RDONLY | O_CLOEXEC | O_NONBLOCK) };
    return fd.value < 0 ? nullptr : copySonyAXRPreview(fd.value, longestEdge);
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
            if (uint32_t directory = reader.primaryDirectory()) {
                constexpr uint32_t MaxJpegBytes = 32 * 1024 * 1024;
                for (int i = 0; directory && i < 16; ++i) {
                    const auto entries = reader.directoryEntries(directory);
                    if (entries.empty())
                        break;
                    uint32_t jpegOffset = 0;
                    uint32_t jpegSize = 0;
                    int directoryOrientation = 0;
                    for (size_t j = 0; j + 12 <= entries.size(); j += 12) {
                        const auto *entry = entries.data() + j;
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
                    directory = reader.longValue(entries.data() + entries.size() - 4);
                    if (i == 0 && directoryOrientation)
                        primaryOrientation = directoryOrientation;
                    if (jpegOffset < 8 || jpegSize < 4 || jpegSize > MaxJpegBytes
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
