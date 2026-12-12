#pragma once

#include "game/guest.h"
#include "game/render/rooftops_houses.h"
#include "game/render/training_exit_trim.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace disruptor::room_surfaces {

inline constexpr uint32_t kPillars = 132u;
inline constexpr uint32_t kMission = 0x80071354u, kLoaded = 0x80071518u;

inline bool valid_main_ram_pointer(uint32_t address, uint32_t trailing) {
    return address >= 0x80000000u && address <= 0x801FFFFFu && trailing <= 0x801FFFFFu - address;
}

inline const std::array<uint32_t, 12> *deck(const Guest &guest, uint32_t mesh) {
    constexpr auto tile = [](uint32_t far_z, uint32_t material, uint32_t lights) {
        const auto vertex = [](uint32_t x, uint32_t z) { return (x << 20) | (z << 10); };
        const uint32_t near_z = far_z - 32u;
        return std::array<uint32_t, 12>{0x2CFFu, 4u, lights,
            vertex(96u, far_z), vertex(96u, near_z), vertex(64u, near_z), vertex(64u, far_z), 0xFFFFFFFFu,
            (1u << 12) | (material << 2), (2u << 22) | (3u << 12) | 0x240u, 0xFFFFFFFFu, 0xFFFFFFFFu};
    };
    static constexpr auto first = tile(196u, 246u, 0x3A3A2121u);
    static constexpr auto second = tile(212u, 243u, 0x3A213A3Au);
    if (valid_main_ram_pointer(mesh, 0xBC7u) && guest.word(mesh) == 0xA00Du &&
        guest.word(mesh + 0x4D0u) == 0xBD4FFu && guest.word(mesh + 0xBC0u) == 0x110433CCu &&
        guest.word(mesh + 0xBC4u) == 0x0F445240u) {
        return &first;
    } else if (guest.byte(kMission) == 5u && guest.byte(kLoaded) == 5u &&
               valid_main_ram_pointer(mesh, 0xE6Fu) && guest.word(mesh) == 0xF405u &&
               guest.word(mesh + 0x52Cu) == 0xFC0FFu && guest.word(mesh + 0xE68u) == 0x17C5D3C0u &&
               guest.word(mesh + 0xE6Cu) == 0x15461240u) {
        // Sector 74 owns this tile, but its portal can be behind the eye while the tile is still visible in sector 71.
        return &second;
    }
    return nullptr;
}

inline const std::array<uint32_t, 20> *pillar_seams(const Guest &guest, uint32_t room, uint32_t mesh, uint32_t textures) {
    constexpr uint32_t material = 8u;
    if ((room & 3u) || (mesh & 3u) || (textures & 3u) ||
        !valid_main_ram_pointer(room, 35u) || guest.word(room + 16u) != mesh ||
        guest.word(room + 24u) != 4458u || guest.word(room + 28u) != 3776u || guest.word(room + 32u) != 592u ||
        !valid_main_ram_pointer(mesh, 0x1173u) || guest.word(mesh) != 0x18C03u ||
        guest.word(mesh + 0x314u) != 0xF94FFu || guest.word(mesh + 0x318u) != 0x238u ||
        guest.word(mesh + 0x113Cu) != 0x729E9020u || guest.word(mesh + 0x1140u) != 0x7A9CC200u ||
        guest.word(mesh + 0x116Cu) != 0x7C9DB020u || guest.word(mesh + 0x1170u) != 0x779F3200u ||
        guest.word(0x800717B4u) <= material || !valid_main_ram_pointer(textures, 8u * material + 7u) ||
        guest.word(textures + 8u * material) != 0x39142040u || guest.word(textures + 8u * material + 4u) != 0x009F205Fu) return nullptr;

    // The jambs contain both heights; the two middle wall faces stop 16 units below the ceiling.
    constexpr std::array<uint32_t, 8> offsets{0x9A8u, 0xA14u, 0x994u, 0x9E8u, 0xA18u, 0x9D4u, 0xA04u, 0x9C0u};
    constexpr std::array<uint32_t, 8> corners{
        0x03E19498u, 0x02D1DC98u, 0x43E19490u, 0x02D1DC90u,
        0x0D91DC98u, 0x0C819498u, 0x0D91DC90u, 0x4C819490u,
    };
    for (size_t i = 0; i < offsets.size(); ++i)
        if (guest.word(mesh + offsets[i]) != corners[i]) return nullptr;

    constexpr uint32_t flags = disruptor::quad_visibility::kBothTriangles | disruptor::quad_visibility::kTwoSided;
    // Keep the neighbouring jamb and wall corner lights, including the green 15-bit light entry.
    static constexpr std::array<uint32_t, 20> strips{
        0x4CFFu, 12u, 0x53803A53u, 0x8053533Au, 0x53940000u,
        corners[0], corners[1], corners[2] & 0x3FFFFFFFu, corners[3],
        corners[4], corners[5], corners[6], corners[7] & 0x3FFFFFFFu,
        0xFFFFFFFFu,
        (1u << 12) | (material << 2), (3u << 22) | (2u << 12) | flags,
        (4u << 22) | (5u << 12) | (material << 2), (7u << 22) | (6u << 12) | flags,
        0xFFFFFFFFu, 0xFFFFFFFFu,
    };
    return &strips;
}

inline decltype(rooftops_houses::south) *house_walls(const Guest &guest, uint32_t sector, uint32_t room, uint32_t mesh) {
    namespace houses = rooftops_houses;
    struct House {
        uint32_t sector, x, z, y, header, lights;
        decltype(houses::south) *walls;
    };
    static constexpr std::array<House, 7> scenery{{
        {214u, 8992u, 1620u, 1600u, 0x4015u, 0x08u, &houses::inner_north},
        {224u, 10752u, 2720u, 1772u, 0x2C02u, 0x04u, &houses::outer_south},
        {226u, 10752u, 1860u, 1772u, 0x8C21u, 0x14u, &houses::outer_north},
        {242u, 8288u, 3360u, 1472u, 0x44CFFu, 0x80u, &houses::south},
        {243u, 8096u, 1680u, 1472u, 0x450FFu, 0x84u, &houses::north},
        {244u, 9728u, 3296u, 1520u, 0x44CFFu, 0x80u, &houses::south},
        {245u, 9922u, 1738u, 1640u, 0x444FFu, 0x78u, &houses::narrow_north},
    }};
    const auto house = std::find_if(scenery.begin(), scenery.end(), [sector](const House &side) { return side.sector == sector; });
    if (house == scenery.end()) return nullptr;
    if (!valid_main_ram_pointer(room, 36u) || guest.word(room + 16u) != mesh ||
        guest.word(room + 24u) != house->x || guest.word(room + 28u) != house->z || guest.word(room + 32u) != house->y ||
        !valid_main_ram_pointer(mesh, 8u) || guest.word(mesh) != house->header || guest.word(mesh + 4u) != house->lights) return nullptr;
    return house->walls;
}

template <class Visit>
bool visit(const Guest &guest, uint32_t sector, uint32_t room, uint32_t mesh, uint32_t textures, Visit &&submit) {
    if (sector != kPillars && sector != training_exit_trim::kSector && (sector < 214u || sector > 245u)) return true;
    const uint32_t mission = guest.byte(kMission);
    if (mission != guest.byte(kLoaded)) return true;
    if (mission == 1u && sector == kPillars) {
        if (const auto *strips = pillar_seams(guest, room, mesh, textures)) return submit(*strips);
    } else if (mission == 1u && sector == training_exit_trim::kSector) {
        if (training_exit_trim::matches(guest, room, mesh, textures)) return submit(training_exit_trim::kMesh);
    } else if (mission == 3u && sector >= 214u && sector <= 245u) {
        if (const auto *walls = house_walls(guest, sector, room, mesh)) return submit(*walls);
    }
    return true;
}

} // namespace disruptor::room_surfaces
