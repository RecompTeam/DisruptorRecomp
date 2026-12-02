#include "game/settings/retail_options.h"

#include "cpu_state.h"
#include "game/guest.h"
#include "lockstep.h"
#include "mod_plugins.h"
#include "psx_netplay.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace disruptor::retail_options {
namespace {

using namespace PSXRecompV4;

constexpr uint32_t kGlobals = 0x8007114Cu;
constexpr uint32_t kMusicVolume = 0x800714F4u; // music voices 22/23 at 0x800135B0
constexpr uint32_t kSoundVolume = 0x8007150Cu; // sound effects at 0x80012C04 and 0x800143A8
constexpr std::array<uint32_t, 3> kAddresses{kMusicVolume, kSoundVolume, 0x800717B0u};
constexpr uint32_t kInit = 0x80012834u, kNativeLoad = 0x8001DBF4u;
constexpr uint32_t kMainMenu = 0x8001C044u;
constexpr uint32_t kDrawWorld = 0x80040E68u;
constexpr uint32_t kViewBob = 0x80039378u, kWeaponRise = 0x8003EA90u;
constexpr uint32_t kWeaponRiseExtra = 0x8003EAC4u, kWeaponAcross = 0x8003EB08u;

std::atomic<int> g_values[]{{-1}, {-1}, {-1}};
std::atomic<bool> g_pending{false};
std::atomic<bool> g_guest_state_replaced{false};

struct AppliedValue {
    uint32_t original = 0u;
    uint32_t replacement = 0u;
    bool active = false;
};
std::array<AppliedValue, kAddresses.size()> g_applied;

bool controls_guest() {
    return !psx_netplay_active() && g_ls_mode == 0 && g_ls_replay_active == 0;
}

void apply(CPUState *cpu, uint32_t) {
    if (!cpu || cpu->gpr[28] != kGlobals || !cpu->read_word || !cpu->write_word || !controls_guest() ||
        !g_pending.exchange(false, std::memory_order_acq_rel)) return;
    if (g_guest_state_replaced.exchange(false, std::memory_order_acq_rel)) g_applied = {};
    const auto sway = static_cast<std::size_t>(Control::sway);
    for (std::size_t index = 0; index < kAddresses.size(); ++index) {
        const int chosen = g_values[index].load(std::memory_order_relaxed);
        AppliedValue &applied = g_applied[index];
        if (chosen < 0 && !applied.active) continue;
        const uint32_t current = cpu->read_word(kAddresses[index]);
        if (chosen < 0) {
            if (current == applied.replacement && current != applied.original)
                cpu->write_word(kAddresses[index], applied.original);
            applied = {};
            continue;
        }
        const uint32_t value = index == sway ? chosen == kDisruptorSwayLight : static_cast<uint32_t>(chosen);
        if (!applied.active || current != applied.replacement) applied.original = current;
        applied.replacement = value;
        applied.active = true;
        if (current != value) cpu->write_word(kAddresses[index], value);
    }
}

void after_init(CPUState *cpu, uint32_t pc) {
    if (pc == kInit) state_loaded();
    else {
        g_applied[static_cast<std::size_t>(Control::sway)] = {};
        g_pending.store(true, std::memory_order_release);
    }
    apply(cpu, pc);
}

// Clear the stock sway terms before the camera and gun poses add their other offsets.
void stop_sway(CPUState *cpu, uint32_t pc) {
    if (g_values[static_cast<std::size_t>(Control::sway)].load(std::memory_order_relaxed) != kDisruptorSwayOff ||
        !cpu || cpu->gpr[28] != kGlobals || !controls_guest()) return;
    const unsigned destination = pc == kWeaponRise ? 22u : pc == kWeaponAcross ? 21u : 3u;
    cpu->gpr[destination] = 0u;
}

PSX_MOD_CONSTRUCTOR(register_disruptor_retail_options) {
    constexpr const char *plugin = "disruptor.retail_options";
    const bool registered = psx_mod_register_function_entry_plugin("disruptor.retail_options", kMainMenu, apply) &&
        psx_mod_register_function_entry_plugin("disruptor.retail_options", kDrawWorld, apply) &&
        psx_mod_register_instruction_plugin(plugin, kInit, 0x0C01340Au, after_init) &&
        psx_mod_register_instruction_plugin(plugin, kNativeLoad, 0x8F83033Cu, after_init) &&
        psx_mod_register_instruction_plugin(plugin, kViewBob, 0x04610002u, stop_sway) &&
        psx_mod_register_instruction_plugin(plugin, kWeaponRise, 0x8F8205C8u, stop_sway) &&
        psx_mod_register_instruction_plugin(plugin, kWeaponRiseExtra, 0x02C3B021u, stop_sway) &&
        psx_mod_register_instruction_plugin(plugin, kWeaponAcross, 0x06A10002u, stop_sway);
    if (!registered) std::fprintf(stderr, "disruptor: failed to register the original options hooks\n");
}

} // namespace

void configure(const GameUserSettings &settings, bool replay) {
    set(Control::music, settings.has_music_volume ? settings.music_volume : -1);
    set(Control::sound, settings.has_sound_volume ? settings.sound_volume : -1);
    const int fallback_sway = replay ? -1 : kDisruptorSwayLight;
    set(Control::sway, settings.has_camera_sway ? settings.camera_sway : fallback_sway);
}

int get(Control control) {
    const auto index = static_cast<std::size_t>(control);
    const int chosen = g_values[index].load(std::memory_order_relaxed);
    if (chosen >= 0 && controls_guest()) return chosen;
    const uint32_t value = Guest{}.word(kAddresses[index]);
    if (control == Control::sway) return value == 1u ? kDisruptorSwayLight : kDisruptorSwayNormal;
    return value <= kDisruptorVolumeMaximum ? static_cast<int>(value) : kDisruptorVolumeDefault;
}

void set(Control control, int value) {
    const int maximum = control == Control::sway ? kDisruptorSwayNormal : kDisruptorVolumeMaximum;
    g_values[static_cast<std::size_t>(control)].store(std::clamp(value, -1, maximum), std::memory_order_relaxed);
    g_pending.store(true, std::memory_order_release);
}

void state_loaded() {
    g_guest_state_replaced.store(true, std::memory_order_release);
    g_pending.store(true, std::memory_order_release);
}

} // namespace disruptor::retail_options
