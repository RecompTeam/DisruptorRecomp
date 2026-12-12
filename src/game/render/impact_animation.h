#pragma once

#include "game/render/blast_animation.h"

namespace disruptor::impact_animation {

struct Layout {
    uint32_t first, count;
};

inline Layout layout(uint32_t key) {
    switch (key) {
        case 0x8f2b724eu:
        case 0x8d140cc0u: return {1, 12}; // Cyan bolts
        case 0x68705450u: return {1, 14}; // AM Cyclone
        case 0xd8b5969fu:
        case 0xfdd399c0u: return {0, 8};  // AM Blaster and its enemy variant
        default: return {};
    }
}

struct Blend {
    blast_animation::Phase phase;
    uint32_t sizes;
};

// Bit 23 of the previous picture is available for variable-size frames.
inline constexpr uint32_t kLastPicture = 1u << 23;

template <class Memory>
std::optional<Blend> sample(const Memory &memory, const shot_lights::Appearance &shot, uint32_t record,
                            uint32_t selected, uint32_t packet, uint32_t tick) {
    using namespace blast_animation;
    const auto group = layout(shot.key);
    if (!group.count || shot.stage > 3u || !shot_lights::in_ram(shot.description, 56u) ||
        !shot_lights::in_ram(record, 32u)) return std::nullopt;
    const uint32_t base = memory.word(shot.description), total = group.first + 3u * group.count;
    if (memory.byte(shot.description + 39u) != total || !shot_lights::in_ram(base, total * 16u)) return std::nullopt;
    const uint32_t first = shot.stage ? group.first + (shot.stage - 1u) * group.count : 0u;
    const uint32_t end = shot.stage ? first + group.count : group.first;
    const uint32_t index = memory.byte(record + kFrameIndex), counter = memory.byte(record + kFrameCounter);
    if (index < first || index >= end || selected != base + index * 16u || counter > 1u) return std::nullopt;
    const Picture current = picture_at(memory, selected);
    const auto supported = [&](const Picture &picture) {
        return picture.valid() && picture.hold() == 1u && picture.width() >= 2u && picture.width() <= 48u &&
               picture.height() >= 2u && picture.height() <= 48u && picture.clut() == current.clut() &&
               (picture.page() & 16u) == (current.page() & 16u);
    };
    if (!supported(current) || !matches_packet(memory, packet, current)) return std::nullopt;
    const Picture previous = index == first ? current : picture_at(memory, selected - 16u);
    const Picture next = index + 1u == end ? current : picture_at(memory, selected + 16u);
    if (!supported(previous) || !supported(next)) return std::nullopt;
    // The rectangle sampler excludes one endpoint, also on mirrored packets.
    const auto size = [](const Picture &picture) { return (picture.width() - 1u) | ((picture.height() - 1u) << 6); };
    const uint32_t parity = tick & 1u;
    const bool last = shot.stage && index + 1u == end;
    const uint32_t fade = last ? 2u * (counter + 1u) - parity : kFullFade;
    return Blend{{next.location() | (1u << kHoldShift) | (parity << kParityShift),
                  previous.location() | (counter << kHoldShift) | (last ? kLastPicture : 0u), fade},
                 size(previous) | (size(next) << 12)};
}

} // namespace disruptor::impact_animation
