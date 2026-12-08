#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdlib>

namespace disruptor::blast_wave {

inline constexpr uint32_t kMode = 3u;

// Applying the retail wave to packed polygon corners can destroy the near-plane geometry.
inline constexpr uint32_t mesh_mode(uint32_t mode, bool corrected) {
    return corrected && mode == kMode ? 0u : mode;
}

// The matching mode-3 paths at 0x800468C4 and 0x80047E00 operate on the packed screen word.
template <class Memory>
bool matches(const Memory &memory, uint32_t projected, uint32_t stored) {
    if (memory.word(0x80071368u) != kMode) return false;
    const auto centre_x = std::bit_cast<int32_t>(memory.word(0x800717D8u));
    const auto centre_y = std::bit_cast<int32_t>(memory.word(0x800712FCu));
    if (centre_x < INT16_MIN || centre_x > INT16_MAX || centre_y < INT16_MIN || centre_y > INT16_MAX) return false;
    const int32_t delta_x = centre_x - static_cast<int16_t>(projected);
    const int32_t delta_y = centre_y - static_cast<int16_t>(projected >> 16);
    const int32_t x = std::abs(delta_x), y = std::abs(delta_y);
    const int32_t distance = std::max(x, y) + (3 * std::min(x, y) >> 3);
    const int32_t phase = std::bit_cast<int32_t>(memory.word(0x80071304u) - static_cast<uint32_t>(distance));
    if (phase >= 0) return projected == stored;
    if (distance >= 4096) return false;
    const int32_t reciprocal = static_cast<int16_t>(memory.half(0x80057E98u + 2u * static_cast<uint32_t>(distance)));
    const uint32_t gain = static_cast<uint32_t>(std::max(-63, phase) * reciprocal);
    const auto shift = [gain](int32_t delta) {
        return static_cast<uint32_t>(std::bit_cast<int32_t>(static_cast<uint32_t>(delta) * gain) >> 17);
    };
    return projected + shift(delta_x) + (shift(delta_y) << 16) == stored;
}

} // namespace disruptor::blast_wave
