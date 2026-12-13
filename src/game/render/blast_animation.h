#pragma once

#include "game/render/shot_lights.h"
#include "mod_memory.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace disruptor::blast_animation {

inline constexpr uint32_t kBlastKey = 0x43a50444u, kTeraKey = 0x046f3d79u;
inline constexpr uint32_t kFrameIndex = 30u, kFrameCounter = 31u, kLife = 32u;
inline constexpr uint32_t kMostFrames = 35u, kLocationMask = 0xfffffu;
inline constexpr uint32_t kHoldShift = 20u, kParityShift = 23u;
inline constexpr uint32_t kFullFade = 8u, kFadeTicks = 4u;

/* Mean emission on the same 16x16 sampling grid as DDGI, from the two original palettes. */
inline constexpr std::array<float, 34> kBlastEnergy = {
    .202454f,.212990f,.215561f,.202879f,.214636f,.215290f,.206858f,.222690f,.188613f,
    .156751f,.238687f,.307449f,.353978f,.390064f,.353383f,.307745f,.238245f,
    .156751f,.238687f,.307449f,.353978f,.390064f,.353383f,.307745f,.238245f,
    .089452f,.122024f,.132416f,.114918f,.080625f,.053286f,.028537f,.012237f,.001781f};
inline constexpr std::array<float, 35> kTeraEnergy = {
    .277143f,.275660f,.279959f,.273734f,.274041f,.269342f,.259626f,.245193f,.237456f,.243471f,
    .208732f,.250371f,.290992f,.327977f,.355247f,.328732f,.290403f,.249512f,
    .208732f,.250371f,.290992f,.327977f,.355247f,.328732f,.290403f,.249512f,
    .089326f,.121511f,.131712f,.115044f,.081166f,.053647f,.029258f,.013409f,.002592f};

struct Picture {
    std::array<uint32_t, 3> words{};
    uint32_t page() const { return words[0] & 0xffffu; }
    uint32_t clut() const { return words[0] >> 16; }
    uint32_t u() const { return words[1] & 255u; }
    uint32_t v() const { return (words[1] >> 8) & 255u; }
    uint32_t flags() const { return (words[1] >> 16) & 255u; }
    uint32_t hold() const { return words[1] >> 24; }
    uint32_t width() const { return words[2] & 255u; }
    uint32_t height() const { return (words[2] >> 8) & 255u; }
    uint32_t location() const { return (page() & 15u) | (u() << 4) | (v() << 12); }
    bool valid(uint32_t depth = 1u, uint32_t blend = 1u) const {
        return flags() == blend && hold() >= 1u && hold() <= 7u && ((page() >> 7) & 3u) == depth &&
               ((page() >> 5) & 3u) == (blend == 255u ? 0u : blend) && width() > 0u && height() > 0u &&
               u() + width() <= 256u && v() + height() <= 256u;
    }
    bool compatible(const Picture &other) const {
        return hold() == other.hold() && width() == other.width() && height() == other.height() &&
               clut() == other.clut() && (page() & 16u) == (other.page() & 16u);
    }
};

struct Sequence {
    uint32_t key = 0u, description = 0u, base = 0u, level = 0u, total = 0u;
    std::array<uint32_t, 4> starts{};
    std::array<Picture, kMostFrames> pictures{};
    bool valid = false;
};

struct Cache { std::array<Sequence, 2> sequences{}; };

struct Phase { uint32_t next = 0u, previous = 0u, fade_ticks = 0u; };

struct Visual {
    Phase phase{};
    float light = 1.f;
};

template <class Memory>
Picture picture_at(const Memory &memory, uint32_t address) {
    return {{{memory.word(address), memory.word(address + 4u), memory.word(address + 8u)}}};
}

template <class Memory>
bool load(const Memory &memory, const shot_lights::Appearance &shot, uint32_t base, uint32_t level, Sequence &out) {
    out = {};
    const uint32_t total = memory.byte(shot.description + 39u);
    if (total != (shot.key == kBlastKey ? kBlastEnergy.size() : kTeraEnergy.size()) ||
        !shot_lights::in_ram(base, total * 16u)) return false;
    out.key = shot.key;
    out.description = shot.description;
    out.base = base;
    out.level = level;
    out.total = total;
    for (uint32_t stage = 0; stage < 4u; ++stage) out.starts[stage] = memory.byte(shot.description + 44u + stage);
    if (out.starts[0] != 0u) return false;
    for (uint32_t stage = 0; stage < 4u; ++stage) {
        const uint32_t first = out.starts[stage], end = stage < 3u ? out.starts[stage + 1u] : total;
        if (first >= end || end > total) return false;
        for (uint32_t frame = first; frame < end; ++frame) {
            const Picture picture = picture_at(memory, base + frame * 16u);
            if (!picture.valid() || (frame != first && !picture.compatible(out.pictures[first]))) return false;
            out.pictures[frame] = picture;
        }
    }
    out.valid = true;
    return true;
}

template <class Memory>
bool matches_packet(const Memory &memory, uint32_t packet, const Picture &picture) {
    // Extended draws put the same FT4 in the GPU packet arena instead of main RAM.
    if ((packet & 3u) || (!shot_lights::in_ram(packet, 40u) && !psx_mod_gpu_dma_memory_contains(packet, 40u)))
        return false;
    const uint32_t opcode = memory.word(packet + 4u) >> 24;
    if ((opcode & ~1u) != (picture.flags() == 255u ? 0x2cu : 0x2eu)) return false;
    const uint32_t uv0 = memory.word(packet + 12u), uv1 = memory.word(packet + 20u);
    const uint32_t uv2 = memory.word(packet + 28u), uv3 = memory.word(packet + 36u);
    const uint32_t clut = uv0 >> 16, page = uv1 >> 16;
    if ((page & 0x1ffu) != (picture.page() & 0x1ffu) || (clut & 63u) != (picture.clut() & 63u) ||
        (clut >> 6) < (picture.clut() >> 6) || (clut >> 6) > (picture.clut() >> 6) + 11u) return false;
    const auto u = [](uint32_t uv) { return uv & 255u; };
    const auto v = [](uint32_t uv) { return (uv >> 8) & 255u; };
    return std::min({u(uv0),u(uv1),u(uv2),u(uv3)}) == picture.u() &&
           std::max({u(uv0),u(uv1),u(uv2),u(uv3)}) == picture.u() + picture.width() - 1u &&
           std::min({v(uv0),v(uv1),v(uv2),v(uv3)}) == picture.v() &&
           std::max({v(uv0),v(uv1),v(uv2),v(uv3)}) == picture.v() + picture.height() - 1u;
}

template <class Memory>
std::optional<Visual> visual(const Memory &memory, Cache &cache, const shot_lights::Appearance &shot,
                             uint32_t record, uint32_t selected, uint32_t packet, uint32_t tick, uint32_t level) {
    if ((shot.key != kBlastKey && shot.key != kTeraKey) || shot.kind < shot_lights::kFirstPlayerKind || shot.stage >= 4u ||
        !shot_lights::in_ram(record, 36u) || !shot_lights::in_ram(shot.description, 56u)) return std::nullopt;
    const uint32_t base = memory.word(shot.description);
    const uint32_t index = memory.byte(record + kFrameIndex), counter = memory.byte(record + kFrameCounter);
    if (index >= kMostFrames || selected != base + index * 16u || !shot_lights::in_ram(selected, 12u)) return std::nullopt;
    Sequence &sequence = cache.sequences[shot.key == kBlastKey ? 0u : 1u];
    const Picture current = picture_at(memory, selected);
    if (!sequence.valid || sequence.key != shot.key || sequence.description != shot.description || sequence.base != base ||
        sequence.level != level || index >= sequence.total || sequence.pictures[index].words != current.words) {
        if (!load(memory, shot, base, level, sequence)) return std::nullopt;
    }
    const uint32_t first = sequence.starts[shot.stage], end = shot.stage < 3u ? sequence.starts[shot.stage + 1u] : sequence.total;
    if (index < first || index >= end || counter > current.hold() || !matches_packet(memory, packet, current)) return std::nullopt;
    const uint32_t next = index + 1u < end ? index + 1u : shot.stage == 0u ? first : index;
    const uint32_t previous = index > first ? index - 1u : shot.stage == 0u ? end - 1u : index;
    const uint32_t parity = tick & 1u, hold = current.hold();
    const uint32_t life = memory.byte(record + kLife) | (memory.byte(record + kLife + 1u) << 8);
    const uint32_t fade_ticks = shot.stage == 0u ? kFullFade : std::min(kFullFade, life ? 2u * life - parity : 0u);
    const float amount = static_cast<float>(2u * (hold - counter) + parity) / static_cast<float>(2u * (hold + 1u));
    const float *energy = shot.key == kBlastKey ? kBlastEnergy.data() : kTeraEnergy.data();
    const float light = ((1.f - amount) * energy[index] + amount * energy[next]) / energy[index] *
                        std::min(1.f, static_cast<float>(fade_ticks) / static_cast<float>(kFadeTicks));
    return Visual{{sequence.pictures[next].location() | (hold << kHoldShift) | (parity << kParityShift),
                   sequence.pictures[previous].location() | (counter << kHoldShift), fade_ticks}, light};
}

} // namespace disruptor::blast_animation
