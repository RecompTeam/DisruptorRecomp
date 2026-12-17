#pragma once

#include "mod_plugins.h"

#include <cstdint>

namespace disruptor {

/* A weapon switch empties the player's hands (+0x7F) once the old weapon is down, then loads the new one's pictures
 * with the player pointer zero and load kind 1 at gp+0x1D8 (0x800180F0): 25 frames of a switch, measured. */
inline bool weapon_switching(bool hands_empty) {
    constexpr uint32_t kLoadKind = 0x80071324u, kWantedWeapon = 0x80077627u, kHeldWeapon = 0x80071484u;
    const uint8_t kind = psx_mod_read_byte(kLoadKind);
    if (kind == 1u) return true;
    if (!hands_empty || kind > 3u) return false;
    const uint8_t wanted = psx_mod_read_byte(kWantedWeapon), held = psx_mod_read_byte(kHeldWeapon);
    // A psionic load can overlap the gap between lowering one weapon and loading the next.
    return wanted != held && (kind == 0u || (wanted != 0xFFu && held != 0xFFu));
}

/* Mission 6 starts with no weapon owned: the player pointer stays zero and both weapon bytes 0xFF until a pickup. */
inline bool unarmed() {
    constexpr uint32_t kPlayerPointer = 0x80071714u, kLoadKind = 0x80071324u, kWantedWeapon = 0x80077627u,
                       kHeldWeapon = 0x80071484u, kOwnedWeapons = 0x800770FCu;
    constexpr uint32_t kMission = 0x80071354u, kLoadedLevel = 0x80071518u;
    constexpr uint32_t kWeapons = 8u;
    const uint8_t kind = psx_mod_read_byte(kLoadKind);
    bool weaponless_psionic_load = false;
    if (kind == 2u || kind == 3u) {
        const uint8_t mission = psx_mod_read_byte(kMission);
        const uint8_t level = psx_mod_read_byte(kLoadedLevel);
        // Mars and Dream can load powers or their list before any physical weapon is owned.
        weaponless_psionic_load = (mission == 6u && level == 6u) || (mission == 11u && level == 12u);
    }
    if (psx_mod_read_word(kPlayerPointer) != 0u || (kind != 0u && !weaponless_psionic_load) ||
        psx_mod_read_byte(kWantedWeapon) != 0xFFu || psx_mod_read_byte(kHeldWeapon) != 0xFFu)
        return false;
    for (uint32_t weapon = 0; weapon < kWeapons; ++weapon)
        if (psx_mod_read_word(kOwnedWeapons + weapon * 4u) != 0u) return false;
    return true;
}

}  // namespace disruptor
