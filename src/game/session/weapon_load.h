#pragma once

#include "mod_plugins.h"

#include <cstdint>

namespace disruptor {

namespace weapon_load {

inline constexpr uint32_t kPlayerPointer = 0x80071714u, kLoadKind = 0x80071324u, kWantedWeapon = 0x80077627u,
                          kHeldWeapon = 0x80071484u, kOwnedWeapons = 0x800770FCu;
// The eight pickup slots follow the baton and 18mm Semi in the game's ownership table.
inline constexpr uint32_t kFirstPickup = 2u, kPickupCount = 8u;

inline bool starts_unarmed() {
    const uint8_t mission = psx_mod_read_byte(0x80071354u);
    const uint8_t level = psx_mod_read_byte(0x80071518u);
    // Mars, Dream and Prison can load powers before the first weapon pickup.
    return (mission == 6u && level == 6u) || (mission == 11u && level == 12u) || (mission == 12u && level == 14u);
}

}  // namespace weapon_load

/* A weapon switch empties the player's hands (+0x7F) once the old weapon is down, then loads the new one's pictures
 * with the player pointer zero and load kind 1 at gp+0x1D8 (0x800180F0): 25 frames of a switch, measured. */
inline bool weapon_switching(bool hands_empty) {
    using namespace weapon_load;
    const uint8_t kind = psx_mod_read_byte(kLoadKind);
    if (kind == 1u) return true;
    if (kind > 3u) return false;
    const uint8_t wanted = psx_mod_read_byte(kWantedWeapon), held = psx_mod_read_byte(kHeldWeapon);
    if (!hands_empty) {
        // The first pickup grants and selects the weapon one frame before its load starts.
        return kind == 0u && held == 0xFFu && wanted >= kFirstPickup && wanted < kFirstPickup + kPickupCount &&
               psx_mod_read_word(kPlayerPointer) == 0u && starts_unarmed() &&
               psx_mod_read_word(kOwnedWeapons + 4u * (wanted - kFirstPickup)) == 1u;
    }
    // A psionic load can overlap the gap between lowering one weapon and loading the next.
    return wanted != held && (kind == 0u || (wanted != 0xFFu && held != 0xFFu));
}

/* At an unarmed start the player pointer stays zero and both weapon bytes 0xFF until a pickup. */
inline bool unarmed() {
    using namespace weapon_load;
    const uint8_t kind = psx_mod_read_byte(kLoadKind);
    const bool weaponless_psionic_load = (kind == 2u || kind == 3u) && starts_unarmed();
    if (psx_mod_read_word(kPlayerPointer) != 0u || (kind != 0u && !weaponless_psionic_load) ||
        psx_mod_read_byte(kWantedWeapon) != 0xFFu || psx_mod_read_byte(kHeldWeapon) != 0xFFu)
        return false;
    for (uint32_t weapon = 0; weapon < kPickupCount; ++weapon)
        if (psx_mod_read_word(kOwnedWeapons + weapon * 4u) != 0u) return false;
    return true;
}

}  // namespace disruptor
