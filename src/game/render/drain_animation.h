#pragma once

#include "game/render/blast_animation.h"

namespace disruptor::drain_animation {

inline constexpr uint32_t kDrainKey = 0xbd18601du, kReturnKey = 0x9a91b6c3u;

/* Mean emission of the original pictures on the light sampler's 16 by 16 grid. */
inline constexpr std::array<float, 16> kDrainEnergy = {
    .225186f,.232477f,.233728f,.232343f,.160157f,.153739f,.163355f,.159128f,
    .160157f,.153739f,.163355f,.159128f,.172771f,.084671f,.015960f,.001182f};
inline constexpr std::array<float, 8> kReturnEnergy = {
    .160157f,.153739f,.163355f,.159128f,.125198f,.114017f,.127499f,.042102f};

struct Cache { std::array<blast_animation::Sequence, 2> sequences{}; };

inline bool known(uint32_t key) { return key == kDrainKey || key == kReturnKey; }

template <class Memory>
bool load_pictures(const Memory &memory, const shot_lights::Appearance &shot, uint32_t base, uint32_t level,
                   blast_animation::Sequence &out) {
    using namespace blast_animation;
    out = {};
    const bool returning = shot.key == kReturnKey;
    const uint32_t total = returning ? 8u : 16u;
    const std::array<uint32_t, 4> starts = returning ? std::array<uint32_t, 4>{0u,4u,4u,4u}
                                                    : std::array<uint32_t, 4>{0u,4u,8u,12u};
    if (memory.byte(shot.description + 39u) != total || !shot_lights::in_ram(base, total * 16u)) return false;
    for (uint32_t stage = 0; stage < starts.size(); ++stage)
        if (memory.byte(shot.description + 44u + stage) != starts[stage]) return false;
    for (uint32_t index = 0; index < total; ++index) {
        const uint32_t group = index / 4u;
        const uint32_t size = returning || group == 1u || group == 2u ? 32u : 20u;
        const uint32_t hold = returning ? 2u : group == 0u || group == 2u ? 4u : 1u;
        const Picture picture = picture_at(memory, base + index * 16u);
        if (!picture.valid() || picture.width() != size || picture.height() != size || picture.hold() != hold ||
            (index % 4u && !picture.compatible(out.pictures[group * 4u]))) return false;
        out.pictures[index] = picture;
    }
    out.key = shot.key;
    out.description = shot.description;
    out.base = base;
    out.level = level;
    out.total = total;
    out.starts = starts;
    out.valid = true;
    return true;
}

template <class Memory>
std::optional<blast_animation::Visual> visual(const Memory &memory, Cache &cache, const shot_lights::Appearance &shot,
                                              uint32_t record, uint32_t selected, uint32_t packet, uint32_t tick,
                                              uint32_t level) {
    using namespace blast_animation;
    if (!known(shot.key) || shot.kind < shot_lights::kFirstPlayerKind || shot.stage >= 4u ||
        !shot_lights::in_ram(record, 36u) || !shot_lights::in_ram(shot.description, 56u)) return std::nullopt;
    const bool returning = shot.key == kReturnKey;
    const uint32_t base = memory.word(shot.description), total = returning ? 8u : 16u;
    const uint32_t first = returning ? (shot.stage == 0u ? 0u : 4u) : 4u * shot.stage, end = first + 4u;
    const uint32_t index = memory.byte(record + kFrameIndex), counter = memory.byte(record + kFrameCounter);
    if (index < first || index >= end || !shot_lights::in_ram(base, total * 16u) ||
        selected != base + index * 16u) return std::nullopt;
    Sequence &sequence = cache.sequences[returning ? 1u : 0u];
    const Picture current = picture_at(memory, selected);
    if (!sequence.valid || sequence.key != shot.key || sequence.description != shot.description || sequence.base != base ||
        sequence.level != level || index >= sequence.total || sequence.pictures[index].words != current.words) {
        if (!load_pictures(memory, shot, base, level, sequence)) return std::nullopt;
    }
    if (!matches_packet(memory, packet, current)) return std::nullopt;
    const uint32_t hold = current.hold();
    const bool extended = returning && shot.stage == 0u && index == first && counter > hold;
    if (counter > hold && !extended) return std::nullopt;

    /* Returning spheres deliberately keep their first picture for a longer initial countdown. */
    const uint32_t phase_counter = extended ? hold : counter, parity = extended ? 0u : tick & 1u;
    const uint32_t next = extended ? index : index + 1u < end ? index + 1u : shot.stage == 0u ? first : index;
    const uint32_t previous = extended ? index : index > first ? index - 1u : shot.stage == 0u ? end - 1u : index;
    const uint32_t elapsed = 2u * (hold - phase_counter) + parity, duration = 2u * (hold + 1u);
    const bool dissipating = returning ? shot.stage != 0u : shot.stage == 3u;
    const uint32_t fade_ticks = dissipating && index + 1u == end ? std::min(kFullFade, duration - elapsed) : kFullFade;
    const float amount = static_cast<float>(elapsed) / static_cast<float>(duration);
    const float *energy = returning ? kReturnEnergy.data() : kDrainEnergy.data();
    const float light = ((1.f - amount) * energy[index] + amount * energy[next]) / energy[index] *
                        std::min(1.f, static_cast<float>(fade_ticks) / static_cast<float>(kFadeTicks));
    return Visual{{sequence.pictures[next].location() | (hold << kHoldShift) | (parity << kParityShift),
                   sequence.pictures[previous].location() | (phase_counter << kHoldShift), fade_ticks}, light};
}

} // namespace disruptor::drain_animation
