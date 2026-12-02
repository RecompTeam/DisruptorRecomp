#include "cpu_state.h"
#include "game/settings/retail_options.h"
#include "lockstep.h"
#include "mod_plugins.h"
#include "psx_netplay.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {

using disruptor::retail_options::Control;

constexpr uint32_t kMusic = 0x800714F4u;  // the sound manager's music voice calculation at 0x800135B0
constexpr uint32_t kSound = 0x8007150Cu;  // the sound-effect calculation at 0x80012C04
constexpr uint32_t kSway = 0x800717B0u;
constexpr uint32_t kMainMenu = 0x8001C044u, kDrawWorld = 0x80040E68u;

uint32_t music_value = 3, sound_value = 6, sway_value = 0;
PSXModFunctionEntryCallback main_menu_hook = nullptr, draw_world_hook = nullptr;
int failures = 0;

uint32_t &word(uint32_t address) {
    switch (address) {
        case kMusic: return music_value;
        case kSound: return sound_value;
        case kSway: return sway_value;
        default: throw std::runtime_error("unexpected guest settings address");
    }
}

uint32_t read_word(uint32_t address) { return word(address); }
void write_word(uint32_t address, uint32_t value) { word(address) = value; }

void expect(bool condition, const char *message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}

} // namespace

extern "C" {
int g_ls_mode = 0;
int g_ls_replay_active = 0;
int psx_netplay_active(void) { return 0; }
uint32_t psx_mod_read_word(uint32_t address) { return read_word(address); }
int psx_mod_register_function_entry_plugin(const char *, uint32_t address, PSXModFunctionEntryCallback callback) {
    if (address == kMainMenu) main_menu_hook = callback;
    if (address == kDrawWorld) draw_world_hook = callback;
    return 1;
}
int psx_mod_register_instruction_plugin(const char *, uint32_t, uint32_t, PSXModFunctionEntryCallback) { return 1; }
}

int main() {
    using namespace disruptor::retail_options;
    expect(main_menu_hook && draw_world_hook, "both the launcher settings and live changes reach the guest");
    if (!main_menu_hook || !draw_world_hook) return 1;
    CPUState cpu{};
    cpu.gpr[28] = 0x8007114Cu;
    cpu.read_word = read_word;
    cpu.write_word = write_word;

    expect(get(Control::music) == 3 && get(Control::sound) == 6, "the original levels are read from their own fields");
    PSXRecompV4::GameUserSettings settings{};
    settings.has_music_volume = settings.has_sound_volume = true;
    settings.music_volume = 2;
    settings.sound_volume = 7;
    configure(settings, false);
    main_menu_hook(&cpu, kMainMenu);
    expect(music_value == 2 && sound_value == 7, "saved music and sound levels apply to their own guest fields");

    set(Control::music, 0);
    draw_world_hook(&cpu, kDrawWorld);
    expect(music_value == 0 && sound_value == 7, "muting music preserves the sound-effect volume");
    set(Control::music, 5);
    set(Control::sound, 0);
    draw_world_hook(&cpu, kDrawWorld);
    expect(music_value == 5 && sound_value == 0, "muting effects preserves music");

    music_value = 1;
    sound_value = 4;
    state_loaded();
    draw_world_hook(&cpu, kDrawWorld);
    expect(music_value == 5 && sound_value == 0, "loading a state reapplies the chosen levels independently");

    if (failures) return 1;
    std::cout << "retail volume controls: PASS\n";
    return 0;
}
