#pragma once

#include "game/render/blast_animation.h"

namespace disruptor::shock_animation {

inline constexpr uint32_t kKey = shot_lights::kShockKey;
inline constexpr uint32_t kSlot = 14u;  // This slot also holds other powers when Shock is not equipped.

template <class Memory>
uint32_t strip(const Memory &memory) {
    const uint32_t description = memory.word(shot_lights::kKinds + kSlot * 4u);
    if (!shot_lights::in_ram(description, 56u) || memory.word(description + 44u) != 0x0d070100u ||
        shot_lights::description_key(memory, description) != kKey) return 0;
    const uint32_t base = memory.word(description);
    if (!shot_lights::in_ram(base, 12u)) return 0;
    const auto picture = blast_animation::picture_at(memory, base);
    if (picture.words[1] != 0x08010000u || picture.width() != 200u || picture.height() != 64u ||
        (picture.page() & 0x1e0u) != 0xa0u) return 0;
    return picture.words[0];
}

template <class Memory>
std::optional<blast_animation::Phase> spark(const Memory &memory, const shot_lights::Appearance &shot,
                                            uint32_t record, uint32_t selected, uint32_t packet, uint32_t tick) {
    using namespace blast_animation;
    if (shot.key != kKey || shot.stage < 1u || shot.stage > 3u || !shot_lights::in_ram(record, 32u) ||
        !shot_lights::in_ram(shot.description, 56u)) return std::nullopt;
    const uint32_t base = memory.word(shot.description);
    const uint32_t first = 1u + (shot.stage - 1u) * 6u, last = first + 5u;
    const uint32_t index = memory.byte(record + kFrameIndex), counter = memory.byte(record + kFrameCounter);
    if (!shot_lights::in_ram(base, 19u * 16u) || index < first || index > last || selected != base + index * 16u)
        return std::nullopt;
    const Picture current = picture_at(memory, selected);
    if (!current.valid() || current.width() != 20u || current.height() != 20u || current.hold() != 1u ||
        counter > current.hold() || !matches_packet(memory, packet, current)) return std::nullopt;
    const Picture next = index == last ? current : picture_at(memory, selected + 16u);
    const Picture previous = index == first ? current : picture_at(memory, selected - 16u);
    if (!next.valid() || !previous.valid() || !current.compatible(next) || !current.compatible(previous))
        return std::nullopt;
    const uint32_t parity = tick & 1u;
    return Phase{next.location() | (current.hold() << kHoldShift) | (parity << kParityShift),
                 previous.location() | (counter << kHoldShift), index == last ? 2u * (counter + 1u) - parity : kFullFade};
}

} // namespace disruptor::shock_animation
