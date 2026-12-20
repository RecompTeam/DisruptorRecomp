#include "game/session/weapon_load.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

std::array<uint8_t, 2u * 1024u * 1024u> ram{};

void put_byte(uint32_t address, uint8_t value) { ram[address & 0x1FFFFFu] = value; }

void put_word(uint32_t address, uint32_t value) {
    for (uint32_t i = 0; i < 4u; ++i) put_byte(address + i, static_cast<uint8_t>(value >> (8u * i)));
}

void require(bool condition, const char *message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

/* Words read from the user's mission 6 capsules 1794019548 (start, unarmed) and 1794019605 (pistol picked up). */
void mission_six_start() {
    ram.fill(0u);
    put_word(0x80071714u, 0u);
    put_byte(0x80071324u, 0u);
    put_byte(0x80077627u, 0xFFu);
    put_byte(0x80071484u, 0xFFu);
}

void pistol_held() {
    mission_six_start();
    put_word(0x80071714u, 0x8006014Cu);
    put_byte(0x80077627u, 0u);
    put_byte(0x80071484u, 0u);
    put_word(0x800770FCu, 1u);
}

}  // namespace

uint8_t psx_mod_read_byte(uint32_t address) { return ram[address & 0x1FFFFFu]; }
uint32_t psx_mod_read_word(uint32_t address) {
    const uint32_t at = address & 0x1FFFFFu;
    return ram[at] | ram[at + 1u] << 8 | ram[at + 2u] << 16 | static_cast<uint32_t>(ram[at + 3u]) << 24;
}

int main() {
    mission_six_start();
    require(disruptor::unarmed(), "mission 6's start: no weapon owned, none held or wanted");
    require(!disruptor::weapon_switching(false), "and no switch either, so only the unarmed rule admits it");

    pistol_held();
    require(!disruptor::unarmed(), "a held pistol is not unarmed");

    for (uint32_t weapon = 0; weapon < 8u; ++weapon) {
        mission_six_start();
        put_word(0x800770FCu + weapon * 4u, 1u);
        require(!disruptor::unarmed(), "a weapon owned at any of the eight words is not unarmed");
    }

    mission_six_start();
    put_byte(0x80071324u, 1u);
    require(!disruptor::unarmed() && disruptor::weapon_switching(true), "a weapon's pictures loading is a switch");

    mission_six_start();
    put_byte(0x80077627u, 0u);
    require(!disruptor::unarmed(), "a weapon wanted is no longer unarmed");

    mission_six_start();
    put_byte(0x80071484u, 0u);
    require(!disruptor::unarmed(), "a weapon held is no longer unarmed");

    mission_six_start();
    put_word(0x80071714u, 0x8006014Cu);
    require(!disruptor::unarmed(), "a player record present is judged by its hands, not by this rule");

    mission_six_start();
    put_byte(0x80071324u, 2u);
    require(!disruptor::unarmed(), "an unrelated mission's transient load does not admit a weaponless camera");
    put_byte(0x80071354u, 6u);
    put_byte(0x80071518u, 6u);
    require(disruptor::unarmed(), "Mars's actual psionic load keeps the weaponless world camera active");
    put_byte(0x80071324u, 3u);
    require(disruptor::unarmed(), "Mars's psionic list opening preserves its camera");
    put_word(0x800770FCu, 1u);
    require(!disruptor::unarmed(), "Mars no longer uses the weaponless rule after a weapon pickup");
    mission_six_start();
    put_byte(0x80071324u, 2u);
    put_byte(0x80071354u, 11u);
    put_byte(0x80071518u, 12u);
    require(disruptor::unarmed(), "Dream's actual psionic load keeps the weaponless world camera active");
    put_byte(0x80071324u, 3u);
    require(disruptor::unarmed(), "Dream keeps the same camera during the one-frame psionic list opening");
    put_byte(0x80071518u, 11u);
    require(!disruptor::unarmed(), "a mismatched loaded level does not admit a Dream load");
    put_byte(0x80071518u, 12u);
    put_word(0x800770FCu, 1u);
    require(!disruptor::unarmed(), "owning a physical weapon still rejects the weaponless rule in Dream");

    mission_six_start();
    put_byte(0x80071354u, 12u);
    put_byte(0x80071518u, 14u);
    put_byte(0x80071324u, 3u);
    require(disruptor::unarmed(), "opening the psionic list in Prison keeps the camera active");
    put_byte(0x80071324u, 2u);
    require(disruptor::unarmed(), "loading the selected power in Prison preserves the same camera");
    put_byte(0x80071518u, 12u);
    require(!disruptor::unarmed(), "Prison's mission number alone cannot enable the camera during a level transition");
    put_byte(0x80071518u, 14u);
    put_word(0x800770FCu, 1u);
    require(!disruptor::unarmed(), "a weapon pickup ends the weaponless start in Prison");

    put_byte(0x80071324u, 0u);
    put_byte(0x80077627u, 2u);
    require(disruptor::weapon_switching(false), "Prison's first 18mm Auto pickup keeps the camera until the load starts");
    put_byte(0x80077627u, 3u);
    require(!disruptor::weapon_switching(false), "the requested weapon itself must be owned");
    put_byte(0x80077627u, 2u);
    put_byte(0x80071518u, 12u);
    require(!disruptor::weapon_switching(false), "a level transition cannot begin a first pickup");
    put_byte(0x80071518u, 14u);
    put_byte(0x80071484u, 2u);
    require(!disruptor::weapon_switching(false), "the first pickup ends when the held weapon catches up");
    put_byte(0x80071324u, 1u);
    require(disruptor::weapon_switching(false), "the normal weapon load takes over on the next frame");

    std::puts("weapon_load: ok");
    return 0;
}
