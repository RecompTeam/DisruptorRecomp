#pragma once

#include "game/render/soldier_pose.h"

#include <array>
#include <cstdint>
#include <optional>

/* A shot's light comes from its picture, and so does its reach. The robot of mission 9 fires small bolts down wide
 * corridors: their light ends before the walls. A shot's record names its kind (0x8003C04C), the kind its description
 * (0x8003C060); the description's own bytes find a shot on any level, where the kind's number is the level's. */
namespace disruptor::shot_lights {

inline constexpr uint32_t kKindByte = 26u;
inline constexpr uint32_t kStageByte = 29u; /* 0 in flight, then the impact variant (0x8003C554) */
inline constexpr uint32_t kKinds = 0x80076DE8u;
inline constexpr uint32_t kNoKind = 255u;
inline constexpr uint32_t kFirstPlayerKind = 12u;
inline constexpr uint32_t kPlayerImpactStage = 1u;
inline constexpr uint32_t kKeyFrom = 8u, kKeyBytes = 48u; /* past the description's pointer to its frames */
inline constexpr uint32_t kLevelFrom = 40u, kLevelBytes = 4u; /* the level's own: 43 43 43 on mission 9, 44 44 44 at level byte 4 */
inline constexpr uint32_t kRamStart = 0x80000000u, kRamEnd = 0x80200000u;

struct Light {
    uint32_t key;
    float flying;
    float hit;
};

struct Appearance {
    uint32_t description = 0u, key = 0u;
    uint32_t kind = kNoKind, stage = 0u;
    float gain = 1.0f;
};

/* A recycled or unobserved shot record must not inherit a previous light's motion. */
struct IdentityHistory {
    struct Entry {
        uint32_t record = 0, key = 0, tick = 0, level = 0, stage = 0, life = 0;
        uint64_t identity = 0;
    };
    // Retain three ticks of up to 512 sector records, leaving room for newly drawn packets.
    std::array<Entry, 2048> entries{};
    uint64_t serial = 0;

    uint64_t observe(uint32_t record, const Appearance &appearance, uint32_t tick, uint32_t level, uint32_t life) {
        if (!appearance.key || !appearance.description || appearance.gain <= 0.0f) return 0;
        Entry *selected = nullptr, *available = nullptr;
        const std::size_t first = (record >> 2u) % entries.size();
        for (std::size_t probe = 0; probe < entries.size(); ++probe) {
            Entry &candidate = entries[(first + probe) % entries.size()];
            if (candidate.identity && candidate.record == record) { selected = &candidate; break; }
            if (!available && (!candidate.identity || candidate.level != level || tick - candidate.tick > 2u))
                available = &candidate;
            if (!candidate.identity) break;
        }
        if (!selected) selected = available;
        if (!selected) return 0;
        Entry &entry = *selected;
        const bool continued = entry.record == record && entry.key == appearance.key && entry.level == level &&
                               tick - entry.tick <= 2u && appearance.stage >= entry.stage &&
                               (appearance.stage != entry.stage || life <= entry.life);
        const uint64_t identity = continued && entry.identity ? entry.identity : (UINT64_C(1) << 63u) | ++serial;
        entry = {record, appearance.key, tick, level, appearance.stage, life, identity};
        return identity;
    }
};

inline IdentityHistory identities;

inline constexpr uint32_t kShotgunFireFrame = 64u;
inline constexpr uint32_t kActorFirstShot = 0x84u; /* the attack checks this type field at 0x800297DC */

template <class Memory>
[[nodiscard]] std::optional<uint32_t> picture_signature(const Memory &cpu, uint32_t picture, uint32_t packed) {
    const uint32_t data = cpu.word(picture), size = packed & 0xFFFFu;
    if (size < 8u || (data & 0xFFE00003u) != 0x80000000u || data > 0x80200000u - size) return std::nullopt;
    return cpu.word(data + ((size / 2u) & ~3u));
}

template <class Memory>
[[nodiscard]] bool matches_picture(const Memory &cpu, uint32_t picture, uint32_t packed,
                                   const disruptor::soldier_pose::Pose &pose) {
    return packed == pose.packed_size_and_duration && cpu.byte(picture + 8u) == pose.width &&
           cpu.byte(picture + 9u) == pose.height && picture_signature(cpu, picture, packed) == pose.middle_word;
}

template <class Memory>
[[nodiscard]] float shotgun_muzzle_power(const Memory &cpu, uint32_t actor, uint32_t body,
                                          uint32_t pictures, uint32_t first_packed) {
    const uint32_t remaining = cpu.byte(actor + 0x3Cu);
    if (remaining < 3u || remaining > 6u || cpu.word(body + kActorFirstShot) != kShotgunFireFrame)
        return 0.0f;
    constexpr disruptor::soldier_pose::Pose firing{0x06001388u, 0xFABFBF37u, 58, 162, {}, {}};
    const uint32_t picture = pictures + 20u * kShotgunFireFrame;
    if (!matches_picture(cpu, pictures, first_packed, disruptor::soldier_pose::poses.front()) ||
        !matches_picture(cpu, picture, cpu.word(picture + 4u), firing)) return 0.0f;
    constexpr std::array<float, 4> power_by_remaining_tick{4750.0f, 9500.0f, 19000.0f, 38000.0f};
    return power_by_remaining_tick[remaining - 3u];
}

inline constexpr uint32_t kShockKey = 0x6e3e8da5u;
inline constexpr Light kLights[] = {
    {0x746B8DC4u, 10.0f, 4.0f}, /* the robot's bolt: kind 4 on mission 9 (capsule 1792805320) and at level byte 4 (1792808933) */
    {0x2CCAD423u, 8.0f, 1.0f}, /* the green enemy bolt in capsule 1795906032 */
    {0x3A4EBF69u, 4.0f, 1.0f}, /* the flying robot's bolt in capsule 1796054349 */
    {0x148B7129u, 20.0f, 1.0f}, /* the gold-helmet soldiers' yellow bolt in capsule 1797210556 */
    {kShockKey, 0.18f, 0.22f}, /* Five bolts share the same discharge. */
};

inline bool in_ram(uint32_t address, uint32_t bytes) {
    return address >= kRamStart && address < kRamEnd && kRamEnd - address >= bytes;
}

template <class Memory>
uint32_t description_key(const Memory &memory, uint32_t description) {
    uint32_t key = 0x811C9DC5u;
    for (uint32_t at = kKeyFrom; at < kKeyFrom + kKeyBytes; ++at)
        if (at < kLevelFrom || at >= kLevelFrom + kLevelBytes) key = (key ^ (memory.byte(description + at) & 0xFFu)) * 0x01000193u;
    return key;
}

/* 0 for a direct hit on the player, 1 for what the picture gives. */
template <class Memory>
Appearance appearance(const Memory &memory, uint32_t record) {
    Appearance result;
    if (!in_ram(record, kStageByte + 1u)) return result;
    result.kind = memory.byte(record + kKindByte) & 0xFFu;
    if (result.kind == kNoKind) return result;
    result.description = memory.word(kKinds + 4u * result.kind);
    if (!in_ram(result.description, kKeyFrom + kKeyBytes)) return result;
    result.stage = memory.byte(record + kStageByte) & 0xFFu;
    result.key = description_key(memory, result.description);
    /* Enemy shots only enter stage 1 on collision result 6. Result 5 also sets it for player shots hitting an actor. */
    if (result.kind < kFirstPlayerKind && result.stage == kPlayerImpactStage) {
        result.gain = 0.0f;
        return result;
    }
    for (const Light &light : kLights)
        if (light.key == result.key) result.gain = result.stage == 0u ? light.flying : light.hit;
    return result;
}

template <class Memory>
float gain(const Memory &memory, uint32_t record) {
    return appearance(memory, record).gain;
}

} // namespace disruptor::shot_lights
