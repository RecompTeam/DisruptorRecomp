#include "game/input/baton_choice.h"
#include "game/session/capsule.h"

#include "cpu_state.h"
#include "lockstep.h"
#include "mod_plugins.h"
#include "psx_netplay.h"

#include <atomic>

// With the baton in hand the game calls 0x80032514 with 0xFF, which swaps in the best gun with ammunition.
namespace {

constexpr uint32_t kAutoPick = 0x80032514u;
constexpr uint32_t kPickupReturn = 0x80033F94u;  // After granting a new weapon and its ammunition.
constexpr uint32_t kCurrentWeapon = 0x80077627u;
constexpr uint32_t kAnyWeapon = 0xFFu;
constexpr uint32_t kBaton = 0u;
constexpr int kArgument = 4;  // $a0
constexpr int kReturn = 31;  // $ra

std::atomic<bool> g_auto_switch{true};
bool g_baton_chosen = false;

void auto_pick_entry(CPUState *cpu, uint32_t address) {
    if (!cpu || address != kAutoPick || g_ls_mode != 0) return;
    if (cpu->gpr[kReturn] == kPickupReturn && !g_ls_replay_active && !psx_netplay_active()) {
        const uint8_t current = psx_mod_read_byte(kCurrentWeapon);
        if (current < 10u && disruptor::capsule::keep_weapon_on_pickup(!disruptor_auto_switch_weapons_enabled()))
            cpu->gpr[kArgument] = current;
    }
    if (!g_baton_chosen) return;
    if (psx_mod_read_byte(kCurrentWeapon) != kBaton) {
        g_baton_chosen = false;
        return;
    }
    if (cpu->gpr[kArgument] == kAnyWeapon) cpu->gpr[kArgument] = kBaton;
}

}  // namespace

extern "C" bool disruptor_auto_switch_weapons_enabled(void) { return g_auto_switch.load(std::memory_order_relaxed); }
extern "C" void disruptor_auto_switch_weapons_set_enabled(bool enabled) { g_auto_switch.store(enabled, std::memory_order_relaxed); }

extern "C" void disruptor_weapon_chosen(uint8_t weapon) { g_baton_chosen = weapon == kBaton; }

extern "C" void disruptor_weapon_choice_state_loaded(void) { g_baton_chosen = false; }

extern "C" bool disruptor_baton_held_by_choice(void) { return g_baton_chosen && psx_mod_read_byte(kCurrentWeapon) == kBaton; }

PSX_MOD_CONSTRUCTOR(register_disruptor_baton_choice) {
    psx_mod_register_function_entry_plugin("disruptor.baton_choice", kAutoPick, auto_pick_entry);
}
