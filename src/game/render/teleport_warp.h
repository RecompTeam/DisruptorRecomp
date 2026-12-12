#pragma once

#include <bit>
#include <cstdint>
#include <cstdlib>

namespace disruptor::teleport_warp {

template <class Memory>
bool active(const Memory &memory) { return memory.word(0x80071368u) == 1u; }

// The mode-1 paths at 0x80046A74 and 0x80047FB0 use the same amplitude for both axes.
template <class Memory>
bool matches(const Memory &memory, uint32_t projected, uint32_t stored) {
    if (!active(memory)) return false;
    const int32_t x = static_cast<int16_t>(projected);
    const int32_t y = static_cast<int16_t>(projected >> 16);
    if (x <= 0 || x >= 320 || y <= 0 || y >= 240) return false;

    const uint32_t amplitude = memory.word(0x800717D8u);
    const auto warp = [amplitude](int32_t coordinate, int32_t center) {
        const int32_t from_center = center - coordinate;
        const uint32_t product = amplitude * static_cast<uint32_t>(center - std::abs(from_center)) *
                                 static_cast<uint32_t>(from_center);
        return static_cast<uint32_t>(coordinate + (std::bit_cast<int32_t>(product) >> 14));
    };
    return ((warp(y, 120) << 16) + warp(x, 160)) == stored;
}

} // namespace disruptor::teleport_warp
