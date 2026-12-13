#pragma once

#include "game/render/blast_animation.h"

namespace disruptor::impact_animation {

struct Layout {
    uint32_t first, count, variants = 3, flight_hold = 1, impact_hold = 1;
    uint32_t starts = 0, depth = 1, declared = 0;
    bool subtractive_hit = false;
};

inline Layout layout(uint32_t key) {
    switch (key) {
        // The second half of a 101-entry bank contains untextured records.
        case 0x3b5a9d2cu: return {0, 51, 1, 6, 1, 0x24170a00u, 0, 101};
        case 0xac0743cfu: return {0, 51, 1, 1, 1, 0x24170a00u, 0, 101};
        case 0xea08b50au:
        case 0xa3bb0c95u: return {0, 50, 1, 6, 1, 0x23160900u, 0};
        case 0xf59c5fe9u: // 18mm Semi and Auto share their impact frames.
        case 0x6ca04519u: return {0, 42, 1, 0, 1, 0x1e0f0000u};
        case 0x8f59968cu: return {8, 17, 1}; // Lockon Cannon
        case 0x1f89505eu: return {14, 17, 1, 1, 1, 0, 1, 56}; // The second bank ends in 25 empty entries.
        case 0x82f78a4eu: return {0, 44, 1, 0, 1, 0x1d0f0000u};
        case 0x6d085d3fu: return {1, 4, 1, 1, 2};  // Plasma Lance shares one impact sequence across all targets.
        case 0x68705450u: return {1, 14}; // AM Cyclone
        case 0xd8b5969fu: return {0, 8}; // AM Blaster
        default: return {};
    }
}

// Enemy speed at +34 changes on load. The art type and four stage offsets survive that change.
inline Layout enemy_layout(uint32_t type, uint32_t starts) {
    switch (type) {
        case 16: case 24: case 32:
            if (starts == 0x170a0000u) return {0, 36, 1, 0, 1, starts};
            break;
        case 17:
            if (starts == 0x170a0000u) return {0, 36, 1, 0, 1, starts};
            if (starts == 0x17160c00u) return {0, 24, 1, 2, 1, starts};
            break;
        case 18: case 34:
            if (starts == 0x1a110800u) return {8, 9, 3, 2, 1};
            break;
        case 19:
            if (starts == 0x20130900u) return {0, 45, 1, 1, 2, starts};
            break;
        case 22:
            if (starts == 0x1d140b00u) return {11, 9, 3, 2, 2, 0, 1, 0, true};
            break;
        case 23:
            if (starts == 0x34221000u) return {16, 18, 3, 2, 1};
            if (starts == 0x1a110800u) return {8, 9, 3, 2, 2};
            break;
        case 25:
            if (starts == 0x10080000u) return {0, 8};
            break;
        case 26:
            if (starts == 0x150c0300u) return {3, 9, 3, 2, 2};
            break;
        case 27:
            if (starts == 0x15100b00u) return {11, 5};
            break;
        case 28:
            if (starts == 0x21150900u) return {0, 48, 1, 1, 1, starts};
            break;
        case 31:
            if (starts == 0x22140600u) return {6, 14, 3, 1, 1, 0, 1, 0, true};
            break;
        case 33:
            if (starts == 0x190d0100u) return {1, 12};
            break;
    }
    return {};
}

struct Blend {
    blast_animation::Phase phase;
    uint32_t sizes;
};

// Bit 23 of the previous picture is available for variable-size frames.
inline constexpr uint32_t kLastPicture = 1u << 23;
// A one-tick flight uses only bit 20 for its counter. Bit 22 enables mixed-opacity filtering for Lockon.
inline constexpr uint32_t kLockonCoverage = 1u << 22;

template <class Memory>
std::optional<Blend> sample(const Memory &memory, const shot_lights::Appearance &shot, uint32_t record,
                            uint32_t selected, uint32_t packet, uint32_t tick) {
    using namespace blast_animation;
    if (shot.stage > 3u || !shot_lights::in_ram(shot.description, 56u) ||
        !shot_lights::in_ram(record, 32u)) return std::nullopt;
    const uint32_t type = memory.byte(shot.description + 32u);
    const auto group = shot.kind < shot_lights::kFirstPlayerKind ?
        enemy_layout(type, memory.word(shot.description + 44u)) : layout(shot.key);
    if (!group.count) return std::nullopt;
    const uint32_t base = memory.word(shot.description), total = group.first + group.variants * group.count;
    if (memory.byte(shot.description + 39u) != (group.declared ? group.declared : total) ||
        !shot_lights::in_ram(base, total * 16u)) return std::nullopt;
    uint32_t first = shot.stage ? group.first + (group.variants == 1 ? 0u : shot.stage - 1u) * group.count : 0u;
    uint32_t end = shot.stage ? first + group.count : group.first;
    if (group.starts) {
        if ((!shot.stage && !group.flight_hold) || memory.word(shot.description + 44u) != group.starts) return std::nullopt;
        first = (group.starts >> (8u * shot.stage)) & 255u;
        end = total;
        for (uint32_t stage = shot.stage + 1u; stage < 4u; ++stage) {
            const uint32_t start = (group.starts >> (8u * stage)) & 255u;
            if (start > first) { end = start; break; }
        }
    }
    const uint32_t hold = shot.stage ? group.impact_hold : group.flight_hold;
    const uint32_t frame = memory.byte(record + kFrameIndex);
    // At 0x8003C404 the game adds a view index. Adjacent directions are not animation frames.
    const uint32_t views = !shot.stage ? memory.byte(shot.description + 36u) : 0;
    if (selected < base || (selected - base) % 16u) return std::nullopt;
    const uint32_t index = (selected - base) / 16u;
    if (index != frame && (views < 7u || index < frame || index - frame >= views)) return std::nullopt;
    uint32_t counter = memory.byte(record + kFrameCounter);
    const bool lockon = shot.key == 0x8f59968cu || shot.key == 0x1f89505eu;
    if (shot.stage && lockon && index == first && counter <= 7u)
        counter = std::min(counter, hold);
    if (frame < first || index >= end || counter > hold) return std::nullopt;
    const Picture current = picture_at(memory, selected);
    const bool subtract = group.subtractive_hit && shot.stage != 0;
    const bool solid = !shot.stage && (type == 23u || shot.key == 0x1f89505eu) && current.flags() == 255u;
    const auto supported = [&](const Picture &picture) {
        return picture.valid(subtract ? 0u : group.depth, solid ? 255u : subtract ? 2u : 1u) &&
               picture.hold() == hold && picture.width() >= 2u && picture.width() <= 64u &&
               picture.height() >= 2u && picture.height() <= 64u && picture.clut() == current.clut() &&
               (picture.page() & 16u) == (current.page() & 16u);
    };
    if (!supported(current) || !matches_packet(memory, packet, current)) return std::nullopt;
    const bool cycle = !shot.stage && end > 1u && views < 7u;
    Picture previous = views >= 7u ? current : index > first ? picture_at(memory, selected - 16u) :
                             cycle ? picture_at(memory, base + (end - 1u) * 16u) : current;
    Picture next = views >= 7u ? current : index + 1u < end ? picture_at(memory, selected + 16u) :
                         cycle ? picture_at(memory, base) : current;
    if (shot.key == 0x1f89505eu && !shot.stage) {
        if (previous.flags() != current.flags()) previous = current;
        if (next.flags() != current.flags()) next = current;
    }
    if (!supported(previous) || !supported(next)) return std::nullopt;
    // The rectangle sampler excludes one endpoint, also on mirrored packets.
    const auto size = [](const Picture &picture) { return (picture.width() - 1u) | ((picture.height() - 1u) << 6); };
    const uint32_t parity = tick & 1u;
    const bool last = shot.stage && index + 1u == end;
    const uint32_t coverage = !shot.stage && lockon && hold == 1u ? kLockonCoverage : 0u;
    const uint32_t fade = last ? 2u * (counter + 1u) - parity : kFullFade;
    return Blend{{next.location() | (hold << kHoldShift) | (parity << kParityShift),
                  previous.location() | (counter << kHoldShift) | coverage | (last ? kLastPicture : 0u), fade},
                 size(previous) | (size(next) << 12)};
}

} // namespace disruptor::impact_animation
