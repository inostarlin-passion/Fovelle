#ifndef TIFFREADER_P_H
#define TIFFREADER_P_H

#include <array>
#include <cstdint>
#include <unistd.h>
#include <vector>

namespace CocoaImageInternal {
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
} // namespace CocoaImageInternal

#endif
