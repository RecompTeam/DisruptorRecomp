#include "game/render/shot_lights.h"
#include "game/render/blast_animation.h"
#include "game/render/drain_animation.h"
#include "game/render/shock_animation.h"
#include "game/render/shock_strip.h"
#include "game/render/impact_animation.h"
#include "game/render/psionic_flash.h"
#include "game/render/hud_widgets_glsl.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <span>

extern "C" int psx_mod_gpu_dma_memory_contains(uint32_t address, uint32_t bytes) {
    return psx_mod_gpu_dma_aperture_offset_for(address, bytes, 0x00483d40u, nullptr);
}

namespace {

using namespace disruptor::shot_lights;

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL: " << message << '\n';
}

/* The game's memory: a read outside its 2 MB is counted, and gives what a stray read might, ones. */
bool in_game_memory(uint32_t address) { return address >= 0x80000000u && address < 0x80200000u; }

struct Memory {
    std::map<uint32_t, uint8_t> bytes;
    mutable int outside = 0;
    uint32_t byte(uint32_t address) const {
        if (!in_game_memory(address) && !psx_mod_gpu_dma_memory_contains(address, 1u)) {
            ++outside;
            return 0xFFu;
        }
        const auto found = bytes.find(address);
        return found == bytes.end() ? 0u : found->second;
    }
    uint32_t word(uint32_t address) const {
        return byte(address) | byte(address + 1u) << 8 | byte(address + 2u) << 16 | byte(address + 3u) << 24;
    }
    void put(uint32_t address, uint32_t value) {
        for (uint32_t at = 0; at < 4u; ++at) bytes[address + at] = static_cast<uint8_t>(value >> (8u * at));
    }
};

constexpr uint32_t kRecord = 0x800B8F10u, kDescription = 0x8019EB7Cu;

/* The robot's bolt description as mission 9 loads it (capsule 1792805320): its frames' pointer, then 48 bytes. */
constexpr uint32_t kBolt[] = {0x8019E99Cu, 0x00000000u, 0x00000030u, 0x000000DCu, 0x00000010u, 0x00000020u, 0x00000040u,
                              0x00000040u, 0x070FFF1Au, 0x1E010001u, 0x434343FFu, 0x150C0300u, 0x20202040u, 0x20202040u,
                              0x00000063u, 0x000000B1u};

/* Kind 0's description from capsule 1795906032. */
constexpr uint32_t kGreenBolt[] = {0x8013541Cu, 0x8FCA62D4u, 0x00000030u, 0x00000000u, 0x00000000u, 0x0000000Cu, 0x0000001Cu,
                                  0x0000001Cu, 0x001AFF1Cu, 0x30010009u, 0xFFFFFFFFu, 0x21150900u, 0x18181818u, 0x18181818u};
constexpr uint32_t kFlyingRobotBolt[] = {0x8012ACACu, 0x8FCAFF4Cu, 0x00000030u, 0x00000014u, 0x00000000u, 0x0000000Cu,
                                        0x0000001Cu, 0x0000001Cu, 0x001AFF1Fu, 0x30010001u, 0x3F3F3FFFu, 0x22140600u,
                                        0x28282820u, 0x28282820u};

Memory shot(uint32_t kind, std::span<const uint32_t> description = kBolt) {
    Memory memory;
    uint32_t address = kDescription;
    for (const uint32_t word : description) {
        memory.put(address, word);
        address += 4u;
    }
    memory.put(kKinds + 4u * kind, kDescription);
    memory.bytes[kRecord + kKindByte] = static_cast<uint8_t>(kind);
    return memory;
}

constexpr uint32_t kEffectPacket = 0x80090000u, kEffectPictures = 0x80091000u;
constexpr uint32_t kBlastDescription[] = {kEffectPictures,0u,0u,0u,0u,0x20u,0x30u,0x1c0u,0x0810400du,
                                          0x22050001u,0x13121110u,0x19110900u,0x15101020u,0x15101020u};
constexpr uint32_t kTeraDescription[] = {kEffectPictures,0u,0u,0u,0u,0x28u,0x40u,0x240u,0x0810400du,
                                         0x23050001u,0x13121110u,0x1a120a00u,0x15101020u,0x15101020u};
constexpr uint32_t kDrainDescription[] = {kEffectPictures,0u,0x18u,0u,0u,0x18u,0x18u,0x18u,0x0211c80bu,
                                          0x10010001u,0x13121110u,0x0c080400u,0x14303014u,0x14303014u};
constexpr uint32_t kReturnDescription[] = {kEffectPictures,0u,0u,0u,0u,0x20u,0x20u,0x20u,0x0000fe0cu,
                                           0x08010001u,0xffffffffu,0x04040400u,0x20202020u,0x20202020u};

Memory effect(bool tera) {
    Memory memory = shot(14u, tera ? std::span<const uint32_t>(kTeraDescription) : std::span<const uint32_t>(kBlastDescription));
    const uint32_t flight = tera ? 10u : 9u, total = tera ? 35u : 34u;
    for (uint32_t index = 0; index < total; ++index) {
        const uint32_t size = index < flight ? 32u : index < flight + 16u ? 16u : 21u;
        const uint32_t hold = index < flight ? (tera ? 1u : 2u) : index < flight + 16u ? (tera ? 1u : 6u) : 3u;
        const uint32_t address = kEffectPictures + index * 16u;
        memory.put(address, 0x102000a9u + index % 2u);
        memory.put(address + 4u, (index % 4u) * size | ((index / 4u) * 21u << 8) | (1u << 16) | (hold << 24));
        memory.put(address + 8u, size | (size << 8));
    }
    return memory;
}

void select_frame(Memory &memory, uint32_t index, uint32_t stage, uint32_t counter, uint32_t life) {
    memory.bytes[kRecord + 29u] = static_cast<uint8_t>(stage);
    memory.bytes[kRecord + 30u] = static_cast<uint8_t>(index);
    memory.bytes[kRecord + 31u] = static_cast<uint8_t>(counter);
    memory.bytes[kRecord + 32u] = static_cast<uint8_t>(life);
    memory.bytes[kRecord + 33u] = static_cast<uint8_t>(life >> 8);
    const auto picture = disruptor::blast_animation::picture_at(memory, kEffectPictures + index * 16u);
    const uint32_t right = picture.u() + picture.width() - 1u, bottom = picture.v() + picture.height() - 1u;
    memory.put(kEffectPacket + 4u, 0x2e808080u);
    memory.put(kEffectPacket + 12u, picture.u() | (picture.v() << 8) | (picture.clut() << 16));
    memory.put(kEffectPacket + 20u, right | (picture.v() << 8) | (picture.page() << 16));
    memory.put(kEffectPacket + 28u, picture.u() | (bottom << 8));
    memory.put(kEffectPacket + 36u, right | (bottom << 8));
}

void shock_keeps_each_spark_in_its_own_sequence() {
    namespace shock = disruptor::shock_animation;
    namespace frames = disruptor::blast_animation;
    constexpr uint32_t description[] = {kEffectPictures, 0u, 88u, 0u, 0xffffffb0u, 64u, 32u, 64u, 0x0220f00au,
                                        0x13010000u, 0x13121110u, 0x0d070100u, 0x101010c8u, 0x101010c8u};
    Memory memory = shot(14u, description);
    memory.put(kEffectPictures, 0x102000a9u);
    memory.put(kEffectPictures + 4u, 0x08010000u);
    memory.put(kEffectPictures + 8u, 0x40c8u);
    expect(shock::strip(memory) == 0x102000a9u && !shock::strip(effect(false)), "only Shock supplies the strip");
    const int across[] = {180, 180, 199}, down[] = {0, 63, 0};
    expect(shock_segment(shock::strip(memory), 0xa9, 512, 64, across, down) &&
               !shock_segment(shock::strip(memory), 0xa9, 512, 65, across, down) && gain(memory, kRecord) == 0.18f,
           "only the active strip matches and five bolts share the light");
    for (uint32_t index = 11; index <= 18; ++index) {
        const uint32_t offset = (index - 1u) % 6u;
        const uint32_t address = kEffectPictures + 16u * index;
        memory.put(address, 0x102000aau);
        memory.put(address + 4u, 0x01010048u + (offset % 2u) * 20u + (offset / 2u) * 5120u);
        memory.put(address + 8u, 0x1414u);
    }
    const auto sample = [&](uint32_t index) {
        select_frame(memory, index, 3u, 0u, 255u);
        return shock::spark(memory, appearance(memory, kRecord), kRecord, kEffectPictures + index * 16u, kEffectPacket, 15u);
    };
    const auto first = sample(13u), last = sample(18u);
    expect(gain(memory, kRecord) == 0.22f && first && (first->previous & frames::kLocationMask) == 0x48au &&
               (first->next & frames::kLocationMask) == 0x5cau && last && last->fade_ticks == 1u &&
               (last->next & frames::kLocationMask) == 0x285cau, "spark blends neighbours and fades at the last picture");
    expect(!sample(12u), "a valid picture from another stage is rejected");
    expect(sample(13u) && !shock::spark(memory, appearance(memory, kRecord), kRecord, kEffectPictures + 13u * 16u,
                                       0x801ffffcu, 15u) && !memory.outside, "an invalid packet is never read");
    memory.put(kEffectPictures + 16u * 14u, 0u);
    expect(!sample(13u), "a corrupt neighbour leaves the original spark alone");
}

void robot_and_plasma_pictures() {
    namespace impact = disruptor::impact_animation;
    namespace frames = disruptor::blast_animation;
    constexpr uint32_t lance[] = {kEffectPictures, 0u, 64u, 0u, 0xfffffff0u, 64u, 64u, 32u, 0x01201809u,
                                  0x05040001u, 0x07060504u, 0x01010100u, 0x20202020u, 0x20202020u};
    Memory robot = shot(4u), plasma = shot(12u, lance);
    robot.put(kDescription, kEffectPictures);
    const auto select = [](Memory &memory, uint32_t frame, uint32_t stage, uint32_t counter) {
        select_frame(memory, frame, stage, counter, 19u);
        return impact::sample(memory, appearance(memory, kRecord), kRecord, kEffectPictures + frame * 16u,
                              kEffectPacket, 19u);
    };
    for (uint32_t i = 0; i < 30u; ++i) {
        const uint32_t at = kEffectPictures + i * 16u;
        robot.put(at, i < 3u ? 0x1f2000adu : 0x222000adu);
        robot.put(at + 4u, 0x02010000u | ((i % 6u) * 32u) | ((i / 6u) * 32u << 8));
        robot.put(at + 8u, 0x201fu);
        if (i < 5u) {
            plasma.put(at, 0x132000a5u);
            plasma.put(at + 4u, (i ? 0x02010000u : 0x01010000u) | (32u * i));
            plasma.put(at + 8u, 0x2020u);
        }
    }
    const auto picture = [&](uint32_t frame) {
        return frames::picture_at(robot, kEffectPictures + 16u * frame).location();
    };
    const auto start = select(robot, 0, 0, 2), end = select(robot, 2, 0, 0);
    expect(start && end && (start->phase.previous & frames::kLocationMask) == picture(2) &&
               (end->phase.next & frames::kLocationMask) == picture(0) && !(end->phase.previous & impact::kLastPicture),
           "the three robot flight pictures loop without borrowing the first explosion");
    const auto hit = select(robot, 21, 3, 2), last = select(robot, 29, 3, 0);
    expect(hit && last && ((hit->phase.next >> frames::kHoldShift) & 7u) == 2u &&
               (hit->phase.previous & frames::kLocationMask) == picture(21) && last->phase.fade_ticks == 1u &&
               (last->phase.previous & impact::kLastPicture) && !select(robot, 20, 3, 2),
           "robot explosions hold for six ticks and stay within their own nine frames");
    expect(select(plasma, 0, 0, 1) && !select(plasma, 0, 0, 2) && select(plasma, 1, 1, 2) &&
               select(plasma, 1, 2, 2) && select(plasma, 1, 3, 2) && !select(plasma, 0, 3, 1),
           "Plasma Lance keeps its single flight picture separate from its shared impact sequence");
}

void flight_and_enemy_variants() {
    namespace impact = disruptor::impact_animation;
    namespace frames = disruptor::blast_animation;
    Memory memory = shot(16u);
    memory.put(kDescription, kEffectPictures);
    memory.bytes[kDescription + 39u] = 25u;
    memory.put(kDescription + 44u, 0x08080800u);
    for (uint32_t i : {0u, 1u, 6u, 7u, 8u, 9u}) {
        const auto address = kEffectPictures + 16u * i;
        memory.put(address, 0x132000a5u);
        memory.put(address + 4u, 0x01010000u | (i * 24u));
        memory.put(address + 8u, 0x1818u);
    }
    const auto sample = [&](uint32_t frame, uint32_t stage, uint32_t index) {
        select_frame(memory, index, stage, 1u, 100u);
        memory.bytes[kRecord + frames::kFrameIndex] = static_cast<uint8_t>(frame);
        auto appearance = disruptor::shot_lights::appearance(memory, kRecord);
        if (appearance.kind == 16u) appearance.key = 0x8f59968cu;
        return impact::sample(memory, appearance, kRecord, kEffectPictures + 16u * index, kEffectPacket, 20u);
    };
    const auto first = sample(0, 0, 0), last = sample(7, 0, 7);
    expect(first && last && (first->phase.previous & frames::kLocationMask) == (5u | (168u << 4)) &&
               (last->phase.next & frames::kLocationMask) == 5u && (first->phase.previous & impact::kLockonCoverage) &&
               sample(8, 1, 8) && !sample(7, 1, 7),
           "Lockon flight wraps at eight frames without entering the explosion");
    memory = shot(0u, kFlyingRobotBolt);
    memory.put(kDescription, kEffectPictures);
    memory.bytes[kDescription + 34u] += 7u;
    for (uint32_t i : {6u, 7u, 32u, 33u, 34u, 35u}) {
        const auto address = kEffectPictures + 16u * i;
        memory.put(address, 0x151c0045u);
        memory.put(address + 4u, 0x01020000u | ((i % 2u) * 40u));
        memory.put(address + 8u, 0x2828u);
    }
    expect(sample(6, 1, 6) && gain(memory, kRecord) == 0.f && sample(33, 2, 33) && sample(34, 3, 34) && !sample(34, 2, 34),
           "a changed speed preserves subtractive impacts and direct hits stay unlit");
    memory.put(kEffectPictures + 16u * 35u, 0x151c0025u);
    expect(!sample(34, 3, 34) && !memory.outside, "a different blend mode cannot bleed into a subtractive hit");
    memory = shot(0u, kGreenBolt);
    memory.put(kDescription, kEffectPictures);
    memory.put(kEffectPictures + 48u, 0x132000a5u);
    memory.put(kEffectPictures + 52u, 0x01010018u);
    memory.put(kEffectPictures + 56u, 0x1818u);
    const auto side = sample(0, 0, 3);
    expect(side && (side->phase.next & frames::kLocationMask) == (side->phase.previous & frames::kLocationMask) &&
               !sample(4, 0, 3), "a directional projectile samples its own view without blending other angles");
}

void psionic_overlays() {
    const int left[] = {0, 320, 0}, right[] = {0, 320, 320};
    const int top[] = {0, 0, 240}, bottom[] = {480, 240, 480};
    const uint16_t blue[] = {0x2c00, 0x2c00, 0x2c00}, green[] = {0x140, 0x140, 0x140}, start[] = {32, 32, 32};
    const float peak = psionic_flash(11, 1, left, top, blue);
    expect(std::abs(peak - 88.f / 255.f) < 0.00001f && peak == psionic_flash(11 | 0x6000, 1, right, bottom, blue),
           "both framebuffer pages retain the Heal peak and priority");
    const float enter = psionic_flash(191u << 8, 1, left, top, start);
    expect(enter > 0.f && enter == psionic_flash(1u << 8, 1, right, bottom, start) &&
               enter < psionic_flash(5u << 8, 1, left, top, green) &&
               psionic_flash(5u << 8, 1, left, top, green) < psionic_flash(96u << 8, 1, left, top, green),
           "Shield ramps up and down symmetrically");
    expect(!psionic_flash(11, 1, left, top, green) && !psionic_flash(11, 2, left, top, blue) &&
               !psionic_flash(11, 1, left, bottom, blue) && !psionic_flash(0x10000, 1, left, top, blue),
           "other colours, packets and inactive timers keep the original draw");
}

void indexed_impacts_and_zodiac_tiles() {
    namespace impact = disruptor::impact_animation;
    constexpr uint32_t bank[] = {kEffectPictures, 0, 32, 0, 0, 32, 40, 48, 0x08304003, 0x65010001,
                                 0x0b0a0908, 0x24170a00, 0x18181820, 0x18181820};
    Memory memory = shot(13, bank);
    for (uint32_t index = 35; index <= 51; ++index) {
        const uint32_t address = kEffectPictures + index * 16;
        memory.put(address, 0x151c0025u);
        memory.put(address + 4, 0x01013000u | index);
        memory.put(address + 8, 0x1818u);
    }
    const auto sample = [&](uint32_t index, uint32_t stage) {
        select_frame(memory, index, stage, 1, 10);
        return impact::sample(memory, appearance(memory, kRecord), kRecord, kEffectPictures + index * 16u, kEffectPacket, 422);
    };
    const auto first = sample(36, 3), last = sample(50, 3);
    expect(first && last && (last->phase.previous & impact::kLastPicture) && !sample(51, 3) && !sample(36, 2) &&
           !sample(35, 0), "the ring's 4-bit impact stays in its stage and stops before untextured records");
    for (uint32_t index = 0; index < 10; ++index) {
        const uint32_t address = kEffectPictures + index * 16;
        memory.put(address, 0x121c0026u);
        memory.put(address + 4, 0x06013000u | (index % 8) * 32u);
        memory.put(address + 8, 0x2020u);
    }
    const auto ring = sample(9, 0);
    expect(ring && (ring->phase.next & disruptor::blast_animation::kLocationMask) == 0x30006u &&
           !sample(10, 0) && !sample(9, 1), "the last red ring wraps to the first, never into its impact");
    const auto semi = impact::layout(0xf59c5fe9u), automatic = impact::layout(0x6ca04519u);
    expect(semi.count == 42 && semi.count == automatic.count && semi.starts == automatic.starts &&
           !semi.flight_hold, "both pistol animations use the same impact ranges without a flight sprite");
    const int short_ring[] = {0, 51, 21, 66}, long_ring[] = {0, 52, 55, 105}, housing[] = {0, 0, 119, 51};
    expect(phase_ring(0x8f, 512, 172, short_ring) && phase_ring(0x8f, 512, 173, long_ring) &&
           !phase_ring(0x8f, 512, 172, housing) && !phase_ring(0x8f, 512, 174, short_ring),
           "only the ring rectangles use the Phase overlay filter");
    const int first_tile[] = {0, 0, 31, 31}, last_tile[] = {128, 64, 159, 95}, gap[] = {64, 64, 95, 95};
    expect(zodiac_tile(0x25, 320, 84, first_tile) == 0 && zodiac_tile(0x27, 320, 84, last_tile) == 34 &&
           zodiac_tile(0x25, 320, 84, gap) < 0 && zodiac_tile(0x25, 320, 85, first_tile) < 0,
           "Zodiac wraps within each set of four tiles and excludes the gap and other palettes");
}

void impact_sizes_follow_the_selected_stage() {
    namespace impact = disruptor::impact_animation;
    constexpr uint32_t description[] = {kEffectPictures, 0u, 16u, 0u, 25u, 18u, 192u, 192u, 0x3c194021u,
                                        0x25030001u, 0x3d3d3dffu, 0x190d0100u, 0x30303020u, 0x30303020u};
    Memory memory = shot(2u, description);
    for (uint32_t index = 25; index < 28; ++index) {
        const uint32_t picture = kEffectPictures + 16u * index;
        memory.put(picture, 0x222000adu);
        memory.put(picture + 4u, 0x01010000u | (index == 25 ? 32u : index == 26 ? 41u : 59u));
        memory.put(picture + 8u, index == 25 ? 0x0a09u : index == 26 ? 0x1212u : 0x1c1bu);
    }
    const auto sample = [&](uint32_t index, uint32_t stage) {
        select_frame(memory, index, stage, 1u, 19u);
        return impact::sample(memory, appearance(memory, kRecord), kRecord, kEffectPictures + index * 16u, kEffectPacket, 6066u);
    };
    const auto first = sample(25, 3), second = sample(26, 3);
    constexpr uint32_t extended = 0x80c83d18u;
    for (uint32_t offset = 0; offset < 40u; ++offset) memory.bytes[extended + offset] = memory.byte(kEffectPacket + offset);
    const auto at = [&](uint32_t packet) {
        return impact::sample(memory, appearance(memory, kRecord), kRecord, kEffectPictures + 26u * 16u, packet, 6070u);
    };
    expect(at(extended) && !at(extended + 4u) && !memory.outside, "only complete packets in the extended arena are readable");
    expect(first && first->sizes == (8u | (9u << 6) | (17u << 12) | (17u << 18)) &&
               second && second->sizes == (8u | (9u << 6) | (26u << 12) | (27u << 18)),
           "impact neighbours use their own exclusive rectangle bounds");
    expect(!sample(25, 2), "impact pictures never cross the selected stage");
    memory.put(kEffectPictures + 27u * 16u + 4u, 0x01010029u);
    const auto same_origin = sample(26, 3);
    expect(same_origin && second && same_origin->sizes == second->sizes && !(same_origin->phase.previous & impact::kLastPicture),
           "two different rectangles at one address still blend without a final fade");
    for (uint32_t index : {35u, 36u}) {
        memory.put(kEffectPictures + index * 16u, 0x222000adu);
        memory.put(kEffectPictures + index * 16u + 4u, 0x01010029u);
        memory.put(kEffectPictures + index * 16u + 8u, 0x1212u);
    }
    const auto last = sample(36, 3);
    expect(last && (last->phase.previous & impact::kLastPicture) && last->phase.fade_ticks == 4u,
           "the final impact fades even when it shares an address and size with its neighbour");
    memory.put(kEffectPictures + 16u * 27u, 0x222100adu);
    expect(!sample(26, 3) && !memory.outside, "an unrelated palette leaves the impact untouched");
}

Memory drain_effect(bool returning) {
    Memory memory = returning ? shot(15u, kReturnDescription) : shot(14u, kDrainDescription);
    for (uint32_t index = 0; index < (returning ? 8u : 16u); ++index) {
        const uint32_t group = index / 4u;
        const uint32_t size = returning || group == 1u || group == 2u ? 32u : 20u;
        const uint32_t hold = returning ? 2u : group == 0u || group == 2u ? 4u : 1u;
        const uint32_t address = kEffectPictures + index * 16u;
        memory.put(address, 0x102000abu);
        memory.put(address + 4u, (index % 4u) * size | (group * 32u << 8) | (1u << 16) | (hold << 24));
        memory.put(address + 8u, size | (size << 8));
    }
    return memory;
}

void drain_interpolates_original_pictures_and_preserves_the_initial_return_hold() {
    namespace drain = disruptor::drain_animation;
    namespace frames = disruptor::blast_animation;
    drain::Cache cache;
    const auto sample = [&](const Memory &memory, uint32_t index, uint32_t tick) {
        return drain::visual(memory, cache, appearance(memory, kRecord), kRecord, kEffectPictures + index * 16u,
                             kEffectPacket, tick, 4u);
    };
    const auto location = [](const Memory &memory, uint32_t index) {
        return frames::picture_at(memory, kEffectPictures + index * 16u).location();
    };
    Memory normal = drain_effect(false);
    select_frame(normal, 1u, 0u, 2u, 1487u);
    const auto flight = sample(normal, 1u, 21u);
    expect(appearance(normal, kRecord).key == drain::kDrainKey && flight &&
           flight->phase.next == (location(normal, 2u) | (4u << frames::kHoldShift) | (1u << frames::kParityShift)) &&
           flight->phase.previous == (location(normal, 0u) | (2u << frames::kHoldShift)) &&
           std::abs(flight->light - (drain::kDrainEnergy[1] + drain::kDrainEnergy[2]) * .5f /
                                   drain::kDrainEnergy[1]) < .0001f,
           "Drain blends the next actual flight picture across its ten-tick hold and matches its light");
    select_frame(normal, 5u, 1u, 0u, 193u);
    const auto hit = sample(normal, 5u, 21u);
    expect(hit && (hit->phase.next & frames::kLocationMask) == location(normal, 6u) &&
           (hit->phase.previous & frames::kLocationMask) == location(normal, 4u),
           "the actor impact uses its own original electrical pictures");
    select_frame(normal, 11u, 2u, 0u, 193u);
    const auto charge = sample(normal, 11u, 21u);
    expect(charge && (charge->phase.next & frames::kLocationMask) == location(normal, 11u) &&
           charge->phase.fade_ticks == frames::kFullFade, "a charge never blends into the next stage prematurely");
    select_frame(normal, 15u, 3u, 0u, 1466u);
    const auto ring = sample(normal, 15u, 21u);
    expect(ring && ring->phase.fade_ticks == 1u && std::abs(ring->light - .25f) < .0001f,
           "the last ring fades on its actual animation countdown, not the shot lifetime");

    Memory returning = drain_effect(true);
    select_frame(returning, 0u, 0u, 14u, 766u);
    const auto delayed = sample(returning, 0u, 20u);
    select_frame(returning, 0u, 0u, 3u, 760u);
    const auto still_delayed = sample(returning, 0u, 21u);
    expect(appearance(returning, kRecord).key == drain::kReturnKey && delayed && still_delayed &&
           delayed->phase.next == still_delayed->phase.next && delayed->phase.previous == still_delayed->phase.previous &&
           (delayed->phase.next & frames::kLocationMask) == location(returning, 0u) &&
           (delayed->phase.previous & frames::kLocationMask) == location(returning, 0u) && delayed->light == 1.f,
           "the extended return hold stays on the original picture with only spatial smoothing");
    select_frame(returning, 0u, 0u, 2u, 759u);
    const auto resumed = sample(returning, 0u, 20u);
    expect(resumed && (resumed->phase.next & frames::kLocationMask) == location(returning, 1u) &&
           (resumed->phase.previous & frames::kLocationMask) == location(returning, 3u),
           "the ordinary six-tick return animation resumes on its own cyclic pictures");
    select_frame(returning, 4u, 1u, 2u, 700u);
    const auto shared_ring = sample(returning, 4u, 20u);
    expect(shared_ring && (shared_ring->phase.next & frames::kLocationMask) == location(returning, 5u),
           "the return descriptor's repeated impact starts refer to the same original ring sequence");
    select_frame(returning, 0u, 1u, 2u, 700u);
    expect(!sample(returning, 0u, 20u), "a return flight picture cannot be used for an impact");
    select_frame(normal, 0u, 0u, 5u, 1490u);
    expect(!sample(normal, 0u, 20u), "an invalid ordinary Drain counter is rejected");
    select_frame(normal, 0u, 0u, 4u, 1490u);
    normal.put(kEffectPacket + 20u, 0u);
    expect(!sample(normal, 0u, 20u) &&
           !drain::visual(normal, cache, appearance(normal, kRecord), kRecord, 0x1f800000u, kEffectPacket, 20u, 4u) &&
           normal.outside == 0 && returning.outside == 0, "only validated original texture packets can be resampled");
}

void interpolates_blast_and_terablast_art_without_changing_the_timer() {
    namespace animation = disruptor::blast_animation;
    animation::Cache cache;
    Memory blast = effect(false);
    select_frame(blast, 1u, 0u, 2u, 40u);
    auto description = appearance(blast, kRecord);
    expect(description.key == animation::kBlastKey, "normal Blast uses its recorded description");
    auto first = animation::visual(blast, cache, description, kRecord, kEffectPictures + 16u, kEffectPacket, 20u, 4u);
    expect(first && ((first->phase.next >> animation::kHoldShift) & 7u) == 2u && first->light == 1.f,
           "the first real tick of a Blast art frame retains its original energy");
    select_frame(blast, 1u, 0u, 1u, 39u);
    auto middle = animation::visual(blast, cache, description, kRecord, kEffectPictures + 16u, kEffectPacket, 23u, 4u);
    expect(middle && ((middle->phase.next >> animation::kParityShift) & 1u) == 1u &&
           ((middle->phase.previous >> animation::kHoldShift) & 7u) == 1u &&
           std::abs(middle->light - (animation::kBlastEnergy[1] + animation::kBlastEnergy[2]) * .5f /
                                   animation::kBlastEnergy[1]) < .0001f,
           "the middle of a six-tick flight phase has the same blended light as its picture");
    select_frame(blast, 8u, 0u, 0u, 31u);
    auto loop = animation::visual(blast, cache, description, kRecord, kEffectPictures + 8u * 16u, kEffectPacket, 25u, 4u);
    expect(loop && (loop->phase.next & animation::kLocationMask) == animation::picture_at(blast, kEffectPictures).location(),
           "the flight cycle wraps to its actual first picture");
    select_frame(blast, 9u, 1u, 6u, 1u);
    description = appearance(blast, kRecord);
    auto fading = animation::visual(blast, cache, description, kRecord, kEffectPictures + 9u * 16u, kEffectPacket, 31u, 4u);
    expect(fading && fading->phase.fade_ticks == 1u && fading->light < .3f &&
           (fading->phase.previous & animation::kLocationMask) == animation::picture_at(blast, kEffectPictures + 9u*16u).location(),
           "dying impact particles fade without blending into a previous flight stage");
    blast.put(kEffectPacket + 20u, 0u);
    expect(!animation::visual(blast, cache, description, kRecord, kEffectPictures + 9u * 16u, kEffectPacket, 31u, 4u),
           "a mismatched texture packet retains its original art");

    Memory tera = effect(true);
    select_frame(tera, 9u, 0u, 1u, 40u);
    description = appearance(tera, kRecord);
    auto upgraded = animation::visual(tera, cache, description, kRecord, kEffectPictures + 9u * 16u, kEffectPacket, 40u, 12u);
    expect(description.key == animation::kTeraKey && upgraded && ((upgraded->phase.next >> animation::kHoldShift) & 7u) == 1u &&
           (upgraded->phase.next & animation::kLocationMask) == animation::picture_at(tera, kEffectPictures).location(),
           "TerraBlast keeps its own ten-frame flight cycle and four real ticks per art phase");
    expect(!animation::visual(tera, cache, description, kRecord, 0x1f800000u, kEffectPacket, 40u, 12u) &&
           tera.outside == 0 && blast.outside == 0, "invalid frame pointers are rejected without reads outside main memory");
}

void finds_the_robots_bolt() {
    expect(description_key(shot(4u), kDescription) == kLights[0].key, "the key is the robot's bolt description's");
    expect(gain(shot(4u), kRecord) == 10.0f, "the robot's bolt lights ten times what its picture gives");
    expect(gain(shot(2u), kRecord) == 10.0f, "under another kind's number too, as another level numbers it");
    Memory moved = shot(4u);
    moved.put(kDescription, 0x80123456u);
    expect(gain(moved, kRecord) == 10.0f, "wherever its frames lie");
    Memory level = shot(4u);
    level.put(kDescription + kLevelFrom, 0x444444FFu);
    expect(gain(level, kRecord) == 10.0f, "and with the level's own bytes, as level byte 4 sets them");
    for (const uint8_t stage : {2u, 3u, 255u}) {
        Memory hit = shot(4u);
        hit.bytes[kRecord + kStageByte] = stage;
        expect(gain(hit, kRecord) == 4.0f, "its impacts away from the player keep their light");
    }
}

void brightens_the_green_bolt_in_flight() {
    Memory bolt = shot(0u, kGreenBolt);
    expect(description_key(bolt, kDescription) == 0x2CCAD423u, "the green bolt has the recorded description");
    expect(gain(bolt, kRecord) == 8.0f, "the flying green bolt casts visible light");
    expect(gain(shot(6u, kGreenBolt), kRecord) == 8.0f, "the description finds the green bolt under another kind");
    bolt.bytes[kRecord + kStageByte] = 3u;
    expect(gain(bolt, kRecord) == 1.0f, "the green bolt's world impact keeps the strength of its picture");
}

void lights_the_flying_robot_bolt() {
    Memory bolt = shot(0u, kFlyingRobotBolt);
    expect(description_key(bolt, kDescription) == 0x3A4EBF69u, "the flying robot's bolt has the recorded description");
    expect(gain(bolt, kRecord) == 4.0f, "the bolt lights nearby surfaces during flight");
    bolt.bytes[kRecord + kStageByte] = 1u;
    expect(gain(bolt, kRecord) == 0.0f, "the bolt's light ends when it hits the player");
    bolt.bytes[kRecord + kStageByte] = 3u;
    expect(gain(bolt, kRecord) == 1.0f, "the bolt keeps the normal light when it hits a surface");
}

void lights_the_gold_helmet_soldier_bolt() {
    constexpr uint32_t description[] = {
        0x801AB614u, 0x8FD13C30u, 0u, 25u, 35u, 12u, 28u, 28u,
        0x0020FF1Fu, 0x30010001u, 0xFFFFFFFFu, 0x22140600u, 0x28282820u, 0x28282820u,
    };
    Memory bolt = shot(2u, description);
    expect(gain(bolt, kRecord) == 20.0f, "the yellow bolt lights the road from the first frame of flight");
    bolt.bytes[kRecord + kStageByte] = 1u;
    expect(gain(bolt, kRecord) == 0.0f, "a direct hit does not light the camera");
    bolt.bytes[kRecord + kStageByte] = 2u;
    expect(gain(bolt, kRecord) == 1.0f, "the explosion retains its own brightness");
}

void mutes_direct_player_impact_lights() {
    for (const uint32_t kind : {0u, 4u, 11u}) {
        Memory impact = shot(kind);
        impact.bytes[kRecord + kStageByte] = 1u;
        expect(gain(impact, kRecord) == 0.0f, "an enemy projectile hitting the player becomes an unlit effect");
        impact.bytes[kDescription + kKeyFrom] ^= 1u;
        expect(gain(impact, kRecord) == 0.0f, "player impacts are unlit for projectiles without a gain override too");
    }
    Memory player_weapon = shot(12u);
    player_weapon.bytes[kRecord + kStageByte] = 1u;
    expect(gain(player_weapon, kRecord) == 4.0f, "a player's weapon can use the same stage after hitting an enemy");
}

void leaves_other_shots() {
    Memory other = shot(4u);
    other.bytes[kDescription + 36u] = 0x02u;
    expect(gain(other, kRecord) == 1.0f, "another description keeps its picture's light");
    for (const uint32_t at : {kKeyFrom, kLevelFrom - 1u, kLevelFrom + kLevelBytes, kKeyFrom + kKeyBytes - 1u}) {
        Memory changed = shot(4u);
        changed.bytes[kDescription + at] ^= 1u;
        expect(gain(changed, kRecord) == 1.0f, "every byte of the 48 but the level's own is the description's key");
    }
    Memory past = shot(4u);
    past.bytes[kDescription + kKeyFrom + kKeyBytes] ^= 1u;
    past.bytes[kDescription + kKeyFrom - 1u] ^= 1u;
    expect(gain(past, kRecord) == 10.0f, "and only those");
    Memory none = shot(4u);
    none.bytes[kRecord + kKindByte] = static_cast<uint8_t>(kNoKind);
    none.put(kKinds + 4u * kNoKind, kDescription);
    expect(gain(none, kRecord) == 1.0f, "a record without a kind has none");
    Memory empty = shot(4u);
    empty.put(kKinds + 16u, 0u);
    expect(gain(empty, kRecord) == 1.0f, "nor a kind without a description");
    for (const uint32_t record : {0u, 0x7FFFFFF0u, 0x801FFFFFu, 0x801FFFE3u, 0x80200000u, 0x80200001u, 0xFFFFFFF0u}) {
        Memory memory = shot(4u);
        memory.bytes[record + kKindByte] = 4u;
        expect(gain(memory, record) == 1.0f && memory.outside == 0, "nor a record outside the game's memory, read or not");
    }
    Memory edge = shot(4u);
    edge.bytes[0x801FFFE2u + kKindByte] = 4u;
    edge.bytes[0x801FFFE2u + kStageByte] = 3u;
    expect(gain(edge, 0x801FFFE2u) == 4.0f && edge.outside == 0, "a record whose stage is the memory's last byte is read whole");
    for (const uint32_t description : {0x801FFFC9u, 0x801FFFFCu, 0x00001000u, 0x80200000u, 0xFFFFFFFCu}) {
        Memory high = shot(4u);
        high.put(kKinds + 16u, description);
        expect(gain(high, kRecord) == 1.0f && high.outside == 0, "nor a description that runs past it");
    }
    Memory last = shot(4u);
    for (uint32_t at = 0; at < 56u; ++at) last.bytes[0x801FFFC8u + at] = last.bytes[kDescription + at];
    last.put(kKinds + 16u, 0x801FFFC8u);
    expect(gain(last, kRecord) == 10.0f && last.outside == 0, "a description that ends at the memory's last byte is read whole");
}

void light_record_identity() {
    using namespace disruptor::shot_lights;
    IdentityHistory history;
    Appearance shot{.description = 0x80070000u, .key = 5u, .kind = 4u, .stage = 0u};
    const uint64_t first = history.observe(kRecord, shot, 10u, 2u, 100u);
    const uint64_t collision = history.observe(kRecord + 512u, shot, 10u, 2u, 100u);
    expect(collision != 0u && collision != first && history.observe(kRecord, shot, 10u, 2u, 100u) == first,
           "simultaneous records in the same hash bucket retain separate identities");
    expect(first != 0u && history.observe(kRecord, shot, 11u, 2u, 99u) == first, "continuing shots keep their identity");
    const uint64_t recycled = history.observe(kRecord, shot, 12u, 2u, 100u);
    expect(recycled != first, "a reused record never inherits the old light");
    shot.stage = 1u;
    expect(history.observe(kRecord, shot, 13u, 2u, 20u) == recycled, "an impact continues the same source");
    expect(history.observe(kRecord, shot, 20u, 2u, 19u) != recycled, "a gap cannot establish continuity");
    std::array<uint64_t, 1536> live{};
    for (uint32_t i = 0; i < live.size(); ++i)
        live[i] = history.observe(kRecord + 36u*i, shot, 30u + i / 512u, 2u, 10u);
    const auto left = history.observe(0x801A1000u, shot, 32u, 2u, 9u);
    const auto right = history.observe(0x801A1024u, shot, 32u, 2u, 9u);
    expect(left && right && left != right, "three full snapshots still leave room for two close visible shots");
    for (uint32_t i = 0; i < live.size(); ++i)
        expect(live[i] && history.observe(kRecord + 36u*i, shot, 32u, 2u, 10u) == live[i],
               "a full three-tick snapshot retains every shot identity");
    shot.gain = 0.0f;
    expect(history.observe(kRecord, shot, 21u, 2u, 18u) == 0u, "unlit effects have no light identity");
}

}  // namespace

int main() {
    flight_and_enemy_variants();
    psionic_overlays();
    indexed_impacts_and_zodiac_tiles();
    robot_and_plasma_pictures();
    impact_sizes_follow_the_selected_stage();
    shock_keeps_each_spark_in_its_own_sequence();
    drain_interpolates_original_pictures_and_preserves_the_initial_return_hold();
    interpolates_blast_and_terablast_art_without_changing_the_timer();
    finds_the_robots_bolt();
    brightens_the_green_bolt_in_flight();
    lights_the_flying_robot_bolt();
    lights_the_gold_helmet_soldier_bolt();
    mutes_direct_player_impact_lights();
    leaves_other_shots();
    light_record_identity();
    if (g_failures != 0) return 1;
    std::cout << "disruptor shot lights: PASS\n";
    return 0;
}
