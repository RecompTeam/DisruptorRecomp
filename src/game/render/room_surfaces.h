#pragma once

#include "game/guest.h"
#include "game/render/rooftops_houses.h"
#include "game/render/training_exit_trim.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace disruptor::room_surfaces {

inline constexpr uint32_t kPillars = 132u;
inline constexpr uint32_t kTrainingStart = 0u, kGrilleTrim = 40u;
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

struct Panel {
    std::array<uint32_t, 4> corners;
    uint32_t tile, lights;
};

constexpr uint32_t corner(uint32_t x, uint32_t z, uint32_t y) {
    return ((x / 2u) << 20) | ((z / 2u) << 10) | (y / 2u);
}

inline const std::array<uint32_t, 18> *grille_end(const Guest &guest, uint32_t room, uint32_t mesh, uint32_t textures) {
    if (((room | mesh | textures) & 3u) || !valid_main_ram_pointer(room, 35u) || guest.word(room + 16u) != mesh ||
        guest.word(room + 24u) != 640u || guest.word(room + 28u) != 4600u || guest.word(room + 32u) != 0u ||
        !valid_main_ram_pointer(mesh, 0x209Fu) || guest.word(mesh) != 0x22802u ||
        guest.word(mesh + 0x11A0u) != 0x1084FFu || guest.word(mesh + 0x1DC8u) != 0x6358F114u ||
        guest.word(mesh + 0x1E40u) != 0x715C7114u || guest.word(mesh + 0x2090u) != 0x561F40A0u ||
        guest.word(mesh + 0x2098u) != 0x65DF40A0u || guest.word(training_exit_trim::kTextureCountAddress) <= kGrilleTrim ||
        !valid_main_ram_pointer(textures, 8u * kGrilleTrim + 7u) ||
        guest.word(textures + 8u * kGrilleTrim) != 0x3F140040u ||
        guest.word(textures + 8u * kGrilleTrim + 4u) != 0x009E005Fu) return nullptr;
    // Mirror the two bevels at x=960 with their grille and wall lights.
    constexpr uint32_t flags = quad_visibility::kBothTriangles | quad_visibility::kTwoSided;
    static constexpr std::array<uint32_t, 18> trim{
        0x44FFu, 12u, 0x81808080u, 0x00008181u, 0x4FF32DEBu,
        corner(32, 234, 986), corner(32, 296, 986), corner(32, 358, 986),
        corner(0, 216, 960), corner(0, 296, 960), corner(0, 376, 960), 0xFFFFFFFFu,
        (1u << 12) | (kGrilleTrim << 2), (4u << 22) | (3u << 12) | flags,
        (2u << 22) | (1u << 12) | (kGrilleTrim << 2), (4u << 22) | (5u << 12) | flags,
        0xFFFFFFFFu, 0xFFFFFFFFu,
    };
    return &trim;
}

template <size_t N>
constexpr auto panels(const std::array<Panel, N> &faces) {
    std::array<uint32_t, 5 + N * 7> words{};
    words[0] = ((words.size() - 1u) << 10) | 0xFFu;
    words[1] = 4u * N;
    for (uint32_t i = 0; i < N; ++i) {
        words[2 + i] = faces[i].lights;
        const uint32_t first = 4u * i;
        for (uint32_t j = 0; j < 4; ++j) words[2 + N + first + j] = faces[i].corners[j];
        const size_t at = 3 + N * 5 + 2 * i;
        words[at] = (first << 22) | ((first + 1u) << 12) | (faces[i].tile << 2);
        words[at + 1] = ((first + 2u) << 22) | ((first + 3u) << 12) |
                        quad_visibility::kBothTriangles | quad_visibility::kTwoSided;
    }
    words[2 + N * 5] = words[words.size() - 2] = words.back() = 0xFFFFFFFFu;
    return words;
}

constexpr Panel upright(uint32_t x0, uint32_t z0, uint32_t x1, uint32_t z1, uint32_t top, uint32_t bottom,
                        uint32_t tile, uint32_t lights) {
    return {{corner(x0, z0, top), corner(x1, z1, top), corner(x1, z1, bottom), corner(x0, z0, bottom)}, tile, lights};
}

constexpr auto triton_shaft() {
    // The raised grilles occupy x=4 and 60, up to y=342. Leave the entire underside open.
    constexpr uint32_t steel = 274u, shade = 0x34342121u;
    constexpr std::array<uint32_t, 4> cuts{0, 58, 118, 176};
    std::array<Panel, 11> lining{};
    for (size_t i = 0; i < 3; ++i) {
        const auto a = cuts[i], b = cuts[i + 1];
        lining[3 * i] = upright(0, a, 0, b, 350, 176, steel, shade);
        lining[3 * i + 1] = upright(64, b, 64, a, 350, 176, steel, shade);
        lining[3 * i + 2] = {{corner(64, a, 350), corner(64, b, 350), corner(0, b, 350), corner(0, a, 350)}, steel, 0x22222222u};
    }
    lining[9] = upright(0, 0, 64, 0, 350, 176, steel, shade);
    lining[10] = upright(64, 176, 0, 176, 350, 176, steel, shade);
    return panels(lining);
}

template <class Visit>
bool triton_door(const Guest &guest, uint32_t sector, uint32_t room, uint32_t mesh, Visit &submit) {
    if (guest.word(room + 32u) != 320u) return true;
    if (sector == 254u) {
        // The diagonal doorway's stationary jambs stop 16 units below the lintel.
        static constexpr auto ends = panels(std::array{
            upright(22, 0, 0, 22, 208, 192, 231, 0x3A3A3A3Au),
            upright(90, 114, 112, 90, 208, 192, 231, 0x263A3A26u)});
        if (guest.word(room + 24u) == 4628u && guest.word(room + 28u) == 3380u &&
            guest.word(mesh) == 0xACFFu && guest.word(mesh + 0xACu) == 0x144FFu) return submit(ends);
        return true;
    }
    const bool east = sector == 189u;
    if (guest.word(room + 24u) != (east ? 6416u : 2048u) || guest.word(room + 28u) != 5968u ||
        guest.word(mesh) != 0xC0FFu || guest.word(mesh + 0xC0u) != (east ? 0x7B8FFu : 0x770FFu)) return true;
    static constexpr auto lining = triton_shaft();
    return submit(lining);
}

// Follow the outside edge of every marble cap on both bridges, including the returns against the buildings.
template <class Visit>
bool balcony(const Guest &guest, uint32_t sector, uint32_t room, uint32_t mesh, Visit &submit) {
    switch (sector) {
        case 208u: {
            if (guest.word(room + 24u) != 8272u || guest.word(room + 28u) != 2000u || guest.word(room + 32u) != 1536u ||
                guest.word(mesh) != 0xe94ffu || guest.word(mesh + 4u) != 0x1a4u) return true;
            static constexpr auto backs = panels(std::array{
                upright(160, 812, 96, 812, 640, 576, 135, 0x53537F7Fu),
                upright(160, 500, 96, 500, 640, 576, 135, 0x43437F7Fu),
                upright(160, 876, 240, 876, 640, 576, 136, 0x53537F7Fu),
                upright(240, 876, 304, 876, 640, 576, 137, 0x53537F7Fu),
                upright(160, 812, 160, 876, 640, 576, 136, 0x53537F7Fu),
                upright(240, 436, 160, 436, 640, 576, 134, 0x43437F7Fu),
                upright(304, 436, 240, 436, 640, 576, 133, 0x43437F7Fu),
                upright(160, 436, 160, 500, 640, 576, 134, 0x43437F7Fu),
            });
            return submit(backs);
        }
        case 209u: {
            if (guest.word(room + 24u) != 8768u || guest.word(room + 28u) != 2080u || guest.word(room + 32u) != 1600u ||
                guest.word(mesh) != 0xef4ffu || guest.word(mesh + 4u) != 0x1c4u) return true;
            static constexpr auto backs = panels(std::array{
                upright(144, 732, 208, 732, 576, 512, 135, 0x53537F7Fu),
                upright(208, 420, 144, 420, 576, 512, 135, 0x43437F7Fu),
                upright(144, 796, 64, 796, 576, 512, 134, 0x53537F7Fu),
                upright(0, 796, 64, 796, 576, 512, 133, 0x53537F7Fu),
                upright(144, 796, 144, 732, 576, 512, 134, 0x53537F7Fu),
                upright(144, 356, 64, 356, 576, 512, 136, 0x43437F7Fu),
                upright(64, 356, 0, 356, 576, 512, 137, 0x43437F7Fu),
                upright(144, 420, 144, 356, 576, 512, 136, 0x43437F7Fu),
            });
            return submit(backs);
        }
        case 210u: {
            if (guest.word(room + 24u) != 8576u || guest.word(room + 28u) != 2436u || guest.word(room + 32u) != 2112u ||
                guest.word(mesh) != 0x1ecffu || guest.word(mesh + 4u) != 0x3cu) return true;
            static constexpr auto backs = panels(std::array{
                upright(192, 0, 128, 0, 64, 0, 138, 0x43437F7Fu),
                upright(64, 0, 0, 0, 64, 0, 134, 0x43437F7Fu),
                upright(128, 0, 64, 0, 64, 0, 133, 0x43437F7Fu),
                upright(128, 440, 192, 440, 64, 0, 134, 0x53537F7Fu),
                upright(0, 440, 64, 440, 64, 0, 138, 0x53537F7Fu),
                upright(64, 440, 128, 440, 64, 0, 133, 0x53537F7Fu),
            });
            return submit(backs);
        }
        case 219u: {
            if (guest.word(room + 24u) != 9840u || guest.word(room + 28u) != 2080u || guest.word(room + 32u) != 1600u ||
                guest.word(mesh) != 0xe80ffu || guest.word(mesh + 4u) != 0x1b4u) return true;
            static constexpr auto backs = panels(std::array{
                upright(192, 732, 128, 732, 576, 512, 135, 0x53537F7Fu),
                upright(192, 420, 128, 420, 576, 512, 134, 0x43437F7Fu),
                upright(192, 796, 272, 796, 576, 512, 136, 0x53537F7Fu),
                upright(192, 732, 192, 796, 576, 512, 136, 0x53537F7Fu),
                upright(272, 356, 190, 356, 576, 512, 133, 0x43437F7Fu),
                upright(190, 356, 192, 420, 576, 512, 133, 0x43437F7Fu),
            });
            return submit(backs);
        }
        case 220u: {
            if (guest.word(room + 24u) != 10112u || guest.word(room + 28u) != 2436u || guest.word(room + 32u) != 2112u ||
                guest.word(mesh) != 0x390ffu || guest.word(mesh + 4u) != 0x6cu) return true;
            static constexpr auto backs = panels(std::array{
                upright(256, 0, 192, 0, 64, 0, 133, 0x43437F7Fu),
                upright(192, 0, 128, 0, 64, 0, 134, 0x43437F7Fu),
                upright(128, 0, 64, 0, 64, 0, 133, 0x43437F7Fu),
                upright(320, 0, 256, 0, 64, 0, 138, 0x43437F7Fu),
                upright(384, 0, 320, 0, 64, 0, 137, 0x43437F7Fu),
                upright(64, 0, 0, 0, 64, 0, 134, 0x43437F7Fu),
                upright(128, 440, 192, 440, 64, 0, 133, 0x53537F7Fu),
                upright(192, 440, 256, 440, 64, 0, 134, 0x53537F7Fu),
                upright(64, 440, 128, 440, 64, 0, 138, 0x53537F7Fu),
                upright(256, 440, 320, 440, 64, 0, 133, 0x53537F7Fu),
                upright(320, 440, 384, 440, 64, 0, 134, 0x53537F7Fu),
                upright(0, 440, 64, 440, 64, 0, 137, 0x53537F7Fu),
            });
            return submit(backs);
        }
        case 222u: {
            if (guest.word(room + 24u) != 10496u || guest.word(room + 28u) != 2144u || guest.word(room + 32u) != 1600u ||
                guest.word(mesh) != 0xcfcffu || guest.word(mesh + 4u) != 0x188u) return true;
            static constexpr auto backs = panels(std::array{
                upright(80, 668, 144, 668, 576, 512, 134, 0x53537F7Fu),
                upright(80, 356, 144, 356, 576, 512, 135, 0x43437F7Fu),
                upright(80, 732, 0, 732, 576, 512, 133, 0x53537F7Fu),
                upright(80, 732, 80, 668, 576, 512, 133, 0x53537F7Fu),
                upright(80, 292, 0, 292, 576, 512, 136, 0x43437F7Fu),
                upright(80, 356, 80, 292, 576, 512, 136, 0x43437F7Fu),
            });
            return submit(backs);
        }
        default: return true;
    }
}

template <class Visit>
bool visit(const Guest &guest, uint32_t sector, uint32_t room, uint32_t mesh, uint32_t textures, Visit &&submit) {
    const bool doorway = sector == 189u || sector == 190u || sector == 254u;
    if (!doorway && sector != kTrainingStart && sector != kPillars && sector != training_exit_trim::kSector &&
        (sector < 208u || sector > 245u)) return true;
    const uint32_t mission = guest.byte(kMission);
    if (mission != guest.byte(kLoaded)) return true;
    if (mission == 1u && sector == kTrainingStart) {
        if (const auto *trim = grille_end(guest, room, mesh, textures)) return submit(*trim);
    } else if (mission == 1u && sector == kPillars) {
        if (const auto *strips = pillar_seams(guest, room, mesh, textures)) return submit(*strips);
    } else if (mission == 1u && sector == training_exit_trim::kSector) {
        if (training_exit_trim::matches(guest, room, mesh, textures)) return submit(training_exit_trim::kMesh);
    } else if ((mission == 5u && doorway) || (mission == 3u && sector >= 208u && sector <= 245u)) {
        if (mission == 3u) {
            if (const auto *walls = house_walls(guest, sector, room, mesh)) return submit(*walls);
        }
        const uint32_t last = mission == 3u ? 138u : sector == 254u ? 231u : 274u;
        if (!valid_main_ram_pointer(room, 35u) || !valid_main_ram_pointer(mesh, 0xC3u) || guest.word(room + 16u) != mesh ||
            guest.word(0x800717B4u) <= last || !valid_main_ram_pointer(textures, last * 8u + 7u)) return true;
        if (mission == 5u) return triton_door(guest, sector, room, mesh, submit);
        return balcony(guest, sector, room, mesh, submit);
    }
    return true;
}

} // namespace disruptor::room_surfaces
