#pragma once

#include "game/render/quad_visibility.h"

#include <array>
#include <cstdint>

namespace disruptor::training_exit_trim {

inline constexpr uint32_t kSector = 149u;
inline constexpr uint32_t kJambMaterial = 32u, kCeilingMaterial = 9u;
inline constexpr uint32_t kTextureCountAddress = 0x800717B4u;

template <class Memory>
bool matches(const Memory &guest, uint32_t room, uint32_t mesh, uint32_t textures) {
    const auto in_ram = [](uint32_t address, uint32_t bytes) {
        return address >= 0x80000000u && address < 0x80200000u && bytes <= 0x80200000u - address;
    };
    return !((room | mesh | textures) & 3u) && in_ram(room, 36u) && guest.word(room + 16u) == mesh &&
        guest.word(room + 24u) == 5132u && guest.word(room + 28u) == 864u && guest.word(room + 32u) == 446u &&
        in_ram(mesh, 0x5C8u) && guest.word(mesh) == 0xB7CFFu && guest.word(mesh + 4u) == 0x188u &&
        guest.word(mesh + 0x558u) == 0x03429080u && guest.word(mesh + 0x55Cu) == 0x0A00A000u &&
        guest.word(mesh + 0x588u) == 0x07C35080u && guest.word(mesh + 0x58Cu) == 0x0D01C200u &&
        guest.word(mesh + 0x5B0u) == 0x0443F024u && guest.word(mesh + 0x5B4u) == 0x1003B200u &&
        guest.word(mesh + 0x5C0u) == 0x10843024u && guest.word(mesh + 0x5C4u) == 0x08C41100u &&
        guest.word(kTextureCountAddress) > kJambMaterial && in_ram(textures, 8u * kJambMaterial + 8u) &&
        guest.word(textures + 8u * kJambMaterial) == 0x39140060u &&
        guest.word(textures + 8u * kJambMaterial + 4u) == 0x009E007Fu &&
        guest.word(textures + 8u * kCeilingMaterial) == 0x39140040u &&
        guest.word(textures + 8u * kCeilingMaterial + 4u) == 0x009F005Fu;
}

inline constexpr auto kMesh = [] {
    constexpr auto vertex = [](uint32_t x, uint32_t z, uint32_t height) { return (x << 20) | (z << 10) | height; };
    constexpr uint32_t two_lights = 1u << 30;
    constexpr uint32_t winding = quad_visibility::kReverseWinding;
    // At each jamb the two shared corners carry separate lights for the wall and ceiling.
    return std::array<uint32_t, 56>{
        0x44FFu, 12u, 0x81808180u, 0x2B2B8080u, 0x421F3DFFu,
        two_lights | vertex(30u, 160u, 128u), two_lights | vertex(24u, 174u, 128u),
        vertex(24u, 174u, 96u), vertex(30u, 160u, 96u), vertex(59u, 172u, 128u), vertex(53u, 187u, 128u),
        0xFFFFFFFFu,
        (2u << 12) | (kJambMaterial << 2), (4u << 22) | (5u << 12) | winding,
        (6u << 22) | (7u << 12) | (kCeilingMaterial << 2), (3u << 22) | (1u << 12) | winding,
        0xFFFFFFFFu,
        0x44FFu, 12u, 0x81808180u, 0x2B2B8080u, 0x421F3DFFu,
        two_lights | vertex(118u, 196u, 128u), two_lights | vertex(112u, 211u, 128u),
        vertex(112u, 211u, 96u), vertex(118u, 196u, 96u), vertex(83u, 199u, 128u), vertex(89u, 184u, 128u),
        0xFFFFFFFFu,
        (2u << 12) | (kJambMaterial << 2), (4u << 22) | (5u << 12),
        (1u << 22) | (3u << 12) | (kCeilingMaterial << 2), (6u << 22) | (7u << 12) | winding,
        0xFFFFFFFFu,
        // Continue the ceiling panels across the recess, using the lights along the ceiling and beam edges.
        0x54FFu, 12u, 0x802B2B80u, 0x81818181u, 0x3DFF35BAu,
        vertex(30u, 160u, 128u), vertex(59u, 172u, 128u), vertex(89u, 184u, 128u), vertex(118u, 196u, 128u),
        vertex(30u, 160u, 96u), vertex(59u, 172u, 96u), vertex(89u, 184u, 96u), vertex(118u, 196u, 96u),
        0xFFFFFFFFu,
        (1u << 12) | (kCeilingMaterial << 2), (5u << 22) | (4u << 12) | winding,
        (1u << 22) | (2u << 12) | (kCeilingMaterial << 2), (6u << 22) | (5u << 12) | winding,
        (2u << 22) | (3u << 12) | (kCeilingMaterial << 2), (7u << 22) | (6u << 12) | winding,
        0xFFFFFFFFu, 0xFFFFFFFFu,
    };
}();

} // namespace disruptor::training_exit_trim
