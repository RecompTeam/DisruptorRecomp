#pragma once

#include "game/render/shot_lights.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>

namespace disruptor::actor_motion {

struct Step {
    int8_t left, right, vertical;
};

struct Motion {
    uint32_t fingerprint;
    Step previous, next;
};

struct Track {
    uint16_t offset;
    uint8_t first, count, views;
};

struct Set {
    uint8_t pictures;
    Track walk, attack, death;
};

#include "game/render/actor_motion_data.inc"

static_assert([] {
    size_t cursor = 0;
    for (const auto &set : sets) {
        for (const auto &track : {set.walk, set.attack, set.death}) {
            if (!track.count) {
                if (track.views) return false;
                continue;
            }
            if (!track.views || track.count % track.views || track.first + track.count > set.pictures ||
                track.offset != cursor) return false;
            cursor += track.count;
        }
    }
    return cursor == std::size(motions);
}());

// 0x800289D0 advances by the number of views. The camera independently selects a view within that step.
template <class Memory>
[[nodiscard]] std::array<float, 4> displacement(const Memory &memory, uint32_t body, uint32_t pictures,
                                               uint32_t state, uint32_t animation, uint32_t view,
                                               uint32_t remaining, uint32_t tick) {
    if (state != 1 && state != 4 && state != 7) return {};
    if (!shot_lights::in_ram(body, 808)) return {};
    const uint32_t bank = memory.byte(body + 807);
    if (bank >= sets.size()) return {};
    const Set &set = sets[bank];
    const Track &track = state == 1 ? set.walk : state == 4 ? set.attack : set.death;
    const uint32_t step = animation - track.first;
    if (view >= track.views || step >= track.count || step % track.views ||
        memory.byte(body + 805) != set.pictures || memory.byte(body + 280 + state) != track.views ||
        memory.byte(body + 580 + state) != track.first || !shot_lights::in_ram(pictures, set.pictures * 20u)) return {};
    const uint32_t picture = pictures + 20u * (animation + view);
    const uint32_t packed = memory.word(picture + 4);
    // The timer belongs to the base view. Speed changes can rewrite its high byte in place.
    const uint32_t duration = view ? memory.byte(pictures + 20u * animation + 7) : packed >> 24;
    if (!remaining || remaining > duration || duration > 127) return {};
    const auto signature = shot_lights::picture_signature(memory, picture, packed);
    const uint32_t width = memory.byte(picture + 8), height = memory.byte(picture + 9);
    const Motion &motion = motions[track.offset + step + view];
    if (!width || !height || !signature ||
        (*signature ^ (packed & 0xffffu) ^ (width << 16) ^ (height << 24)) != motion.fingerprint) return {};
    // Two ticks share each counter value. Odd holds round up to a complete pair.
    const uint32_t ticks = (duration + 1u) & ~1u;
    const uint32_t elapsed = std::min(ticks - 1u, duration - remaining + (tick & 1u));
    const float phase = (static_cast<float>(elapsed) + 0.5f) / ticks - 0.5f;
    const Step &edge = phase < 0.f ? motion.previous : motion.next;
    const float strength = (phase < 0.f ? -phase : phase) * 0.25f;
    const float vertical = strength * edge.vertical / height;
    return {strength * edge.left / width, vertical, strength * edge.right / width, vertical};
}

} // namespace disruptor::actor_motion
