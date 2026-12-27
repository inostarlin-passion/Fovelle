#pragma once

#include <type_traits>
#include <cstdint>
#include <cstring>
#include <cstddef>

namespace CocoaImageInternal {
struct Plane
{
    const uint8_t *data = nullptr;
    size_t stride = 0;
    unsigned peak = 0;
    bool wide = false;
};

inline unsigned sample(const uint8_t *row, int x, bool wide)
{
    if (!wide)
        return row[x];
    uint16_t value;
    std::memcpy(&value, row + 2 * x, 2);
    return value;
}

// Constant divisors and contiguous stores let arm64 Clang generate NEON,
// including for unaligned planes. Keep round-to-nearest for PQ and HLG.
template <unsigned Bits, bool Alpha>
void packRows(const Plane *planes, uint16_t *__restrict dst, int width, int height)
{
    constexpr unsigned peak = (1U << Bits) - 1;
    for (int y = 0; y < height; ++y) {
        auto row = [&](int c) { return planes[c].data + y * planes[c].stride; };
        const auto *r = row(0), *g = row(1), *b = row(2), *a = Alpha ? row(3) : nullptr;
        for (int x = 0; x < width; ++x) {
            auto expand = [x](const uint8_t *p) {
                return uint16_t((sample(p, x, Bits > 8) * 65535U + peak / 2) / peak);
            };
            dst[4 * x] = expand(r);
            dst[4 * x + 1] = expand(g);
            dst[4 * x + 2] = expand(b);
            dst[4 * x + 3] = Alpha ? expand(a) : 65535;
        }
        dst += 4 * width;
    }
}

inline void packPlanes(const Plane (&planes)[4], uint16_t *dst, int width, int height)
{
    const bool alpha = planes[3].data;
    const auto peak = planes[0].peak;
    if (planes[1].peak == peak && planes[2].peak == peak && (!alpha || planes[3].peak == peak)) {
        auto pack = [&](auto bits) {
            if (alpha)
                packRows<decltype(bits)::value, true>(planes, dst, width, height);
            else
                packRows<decltype(bits)::value, false>(planes, dst, width, height);
        };
        switch (peak) {
        case 255:
            return pack(std::integral_constant<int, 8>{ });
        case 1023:
            return pack(std::integral_constant<int, 10>{ });
        case 4095:
            return pack(std::integral_constant<int, 12>{ });
        case 65535:
            return pack(std::integral_constant<int, 16>{ });
        }
    }
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (const auto &plane : planes) {
                if (!plane.data) {
                    *dst++ = 65535;
                    continue;
                }
                const auto value = sample(plane.data + y * plane.stride, x, plane.wide);
                *dst++ = uint16_t((value * 65535U + plane.peak / 2) / plane.peak);
            }
}
} // namespace CocoaImageInternal
