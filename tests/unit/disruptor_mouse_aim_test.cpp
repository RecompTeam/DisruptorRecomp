#include "psx_sdl.h"
#include "../../psxrecomp/runtime/include/gpu.h"
#include "game/input/menu_rows.h"
#include "game/session/streamed_reads.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

namespace {

SDL_Window g_window;
std::array<std::uint8_t, 2 * 1024 * 1024> g_ram{};
std::array<Uint8, 512> g_keys{};
std::array<bool, 512> g_typed_with{};  /* keys the name entry holds back from the pad */
std::array<bool, 512> g_bound{};       /* keys keybinds.ini puts on a button */
void (*g_registered_hook)(void) = nullptr;
std::uint32_t g_noted_at = 0;
std::uint8_t g_noted = 0;
int g_notes = 0;
std::uint32_t g_buttons = 0;
std::uint16_t g_pad_buttons = 0xFFFFu;
float g_relative_x = 0.0f;
float g_relative_y = 0.0f;
SDL_WindowFlags g_window_flags = SDL_WINDOW_INPUT_FOCUS;
bool g_relative_mode = false;
bool g_relative_mode_succeeds = true;
std::string g_title;
int g_failures = 0;
int g_ws_margin = 0;
int g_ws_pinned_43 = 1;
int g_ws_native_active = 0;
int g_ws_extra = 0;
double g_camera_yaw_residual = 0.0;
int g_camera_yaw_residual_calls = 0;
int g_host_ui_captured = 0;
double g_requested_vertical_pitch = 0.0;
int g_vertical_pitch_calls = 0;
int g_vertical_recenter_calls = 0;
int g_netplay_active = 0;
int g_vertical_input_allowed = 1;
bool g_wheel_consuming = false;
bool g_pad_open = false;
std::array<std::int16_t, 4> g_sticks{};
int g_game_sticks = -1;
int g_deadzone = 12000;

constexpr std::uint32_t kTestYawAddress = 0x80077624u;
constexpr std::uint32_t kTestHeldWeaponAddress = 0x80071484u;
constexpr std::uint32_t kTestGameModeAddress = 0x800716F0u;  /* gp+0x5A4, 3 while the attract demo plays */

}  // namespace

extern "C" {

SDL_Window *sdl_window = &g_window;

void mod_register_frame_hook(void (*hook)(void)) {
    g_registered_hook = hook;
}

int g_chosen_weapon = -1;
void disruptor_weapon_chosen(std::uint8_t weapon) { g_chosen_weapon = weapon; }
int g_list_shows = 0;
void disruptor_weapon_list_show(void) { ++g_list_shows; }
int g_psionic_list_shows = 0;
void disruptor_psionic_list_show(void) { ++g_psionic_list_shows; }

double g_noted_residual = -9.0;
bool g_replay_gives = false;
double g_replayed_residual = 0.0;
void disruptor_capsule_note_residual(double yaw) { g_noted_residual = yaw; }
int disruptor_capsule_replay_residual(double *yaw) {
    if (!g_replay_gives) return 0;
    *yaw = g_replayed_residual;
    return 1;
}
double g_noted_early = -99.0;
bool g_late_replayed = false;
double g_replayed_late = 0.0;
void disruptor_capsule_note_early_pitch(double pitch) { g_noted_early = pitch; }
int disruptor_capsule_replay_late_pitch(double *pitch) {
    if (!g_late_replayed) return 0;
    *pitch = g_replayed_late;
    return 1;
}
int g_pumps = 0;
void SDL_PumpEvents(void) { ++g_pumps; }
std::uint64_t SDL_GetPerformanceCounter(void) { return 1000u; }
std::uint64_t SDL_GetPerformanceFrequency(void) { return 1000000u; }

void disruptor_capsule_note_byte(std::uint32_t address, std::uint8_t value) {
    g_noted_at = address;
    g_noted = value;
    ++g_notes;
}

int disruptor_key_bound(int scancode) {
    return scancode >= 0 && scancode < static_cast<int>(g_bound.size()) && g_bound[static_cast<std::size_t>(scancode)];
}

void disruptor_name_entry_keys_for_pad(const std::uint8_t *keys, std::uint8_t *kept, int count) {
    for (int key = 0; key < count; ++key) kept[key] = g_typed_with[static_cast<std::size_t>(key)] ? std::uint8_t{0} : keys[key];
}

int g_hidden_rows = 0;
int psx_host_ui_hidden_rows(void) { return g_hidden_rows; }

int psx_host_ui_game_input_captured(void) {
    return g_host_ui_captured;
}

std::uint8_t psx_read_byte(std::uint32_t address) {
    return g_ram[address & 0x001fffffu];
}

std::uint32_t psx_read_word(std::uint32_t address) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= static_cast<std::uint32_t>(psx_read_byte(address + i)) << (i * 8);
    return value;
}

void psx_write_byte(std::uint32_t address, std::uint8_t value) {
    g_ram[address & 0x001fffffu] = value;
}

void psx_host_write_byte(std::uint32_t address, std::uint8_t value) { psx_write_byte(address, value); }

std::uint16_t sio_get_pad_buttons_slot(int slot) {
    return slot == 0 ? g_pad_buttons : 0xFFFFu;
}

void psx_game_pad_press(int slot, std::uint16_t mask) {
    if (slot == 0) g_pad_buttons = static_cast<std::uint16_t>(g_pad_buttons & ~mask);
}

void psx_game_pad_release(int slot, std::uint16_t mask) {
    if (slot == 0) g_pad_buttons = static_cast<std::uint16_t>(g_pad_buttons | mask);
}

std::int32_t psx_mod_widescreen_x_margin() {
    return g_ws_margin;
}

int gpu_ws_present_native_43() {
    return g_ws_pinned_43;
}

int ws_native_wide_active() {
    return g_ws_native_active;
}

int ws_nw_extra() {
    return g_ws_extra;
}

void gpu_geometry_camera_yaw_residual_set(double yaw_units) {
    g_camera_yaw_residual = yaw_units;
    ++g_camera_yaw_residual_calls;
}

void disruptor_vertical_camera_set_requested_pitch(double pitch_units) {
    g_requested_vertical_pitch = pitch_units;
    ++g_vertical_pitch_calls;
}

void disruptor_vertical_camera_recenter() {
    g_requested_vertical_pitch = 0.0;
    ++g_vertical_recenter_calls;
}

int disruptor_vertical_camera_input_allowed() {
    return g_vertical_input_allowed;
}

int g_free_aim = -1;
std::uint32_t g_live_frames = 0;
std::uint32_t disruptor_vertical_camera_live_frames() {
    return g_live_frames;
}
void disruptor_vertical_camera_set_free_aim(int free_aim) {
    g_free_aim = free_aim;
}

int psx_netplay_active() {
    return g_netplay_active;
}

int psx_input_pad_sticks(int slot, std::int16_t out[4]) {
    if (slot != 0 || !g_pad_open) return 0;
    std::copy(g_sticks.begin(), g_sticks.end(), out);
    return 1;
}
void psx_input_set_game_sticks(int owned) { g_game_sticks = owned; }
int psx_input_deadzone(void) { return g_deadzone; }

int disruptor_selection_wheel_frame() { return g_wheel_consuming ? 1 : 0; }
int g_menu_pointing = 0;
std::uint16_t g_menu_held = 0;
int g_menu_left = 0, g_menu_right = 0;
int disruptor_menu_pointing(void) { return g_menu_pointing; }
int g_front_end = 0;
int disruptor_front_end_shown(void) { return g_front_end; }
std::uint16_t disruptor_menu_buttons(int left, int right) {
    g_menu_left = left;
    g_menu_right = right;
    return left || right ? g_menu_held : std::uint16_t{0};
}
int g_back_allowed = 0, g_back_escape = 0, g_sides_calls = 0, g_side_left = 0, g_side_right = 0, g_taking_text = 0;
SDL_Scancode g_withheld = SDL_SCANCODE_UNKNOWN;
std::array<SDL_Scancode, 24> g_binds{};
std::uint16_t disruptor_menu_cancel(int allowed, int down) {
    namespace rows = disruptor::menu_rows;
    if (!allowed || !down) return 0u;
    if (psx_read_word(rows::kScreen) == rows::kCredits) return rows::kStart;
    return g_menu_pointing ? rows::kCross : 0u;
}
std::uint16_t disruptor_menu_back(int allowed, int escape, int can_pause) {
    g_back_allowed = allowed;
    g_back_escape = escape;
    namespace rows = disruptor::menu_rows;
    if (!allowed || !escape) return 0u;
    if (can_pause || psx_read_word(rows::kScreen) == rows::kCredits) return rows::kStart;
    return g_front_end || g_menu_pointing ? rows::kCross : std::uint16_t{0};
}
int g_delete_backspace = -1;
std::uint16_t disruptor_menu_delete(int backspace) {
    g_delete_backspace = backspace;
    return backspace ? std::uint16_t{1u << 7} : std::uint16_t{0};
}
std::uint16_t disruptor_menu_sides(int left, int right) {
    ++g_sides_calls;
    g_side_left = left;
    g_side_right = right;
    return static_cast<std::uint16_t>((left ? 1u << 7 : 0u) | (right ? 1u << 5 : 0u));
}
int disruptor_name_entry_taking_text(void) { return g_taking_text; }
int disruptor_name_entry_withholds(int scancode) { return scancode == g_withheld ? 1 : 0; }
SDL_Scancode psx_keybinds_get_button(int, int button) { return g_binds[static_cast<std::size_t>(button)]; }
SDL_Scancode psx_keybinds_get_button_alt(int, int) { return SDL_SCANCODE_UNKNOWN; }
std::uint16_t disruptor_selection_wheel_filter_press(std::uint16_t press) { return press; }

void gpu_geometry_correction_stats(std::uint64_t *world_triangles,
                                   std::uint64_t *precise_triangles) {
    if (world_triangles) *world_triangles = 0;
    if (precise_triangles) *precise_triangles = 0;
}

std::uint32_t gpu_texture_correction_hits() {
    return 0;
}

int gpu_geometry_diagnostics_detail(void) { return 1; }
void gpu_geometry_correction_stats_detailed(
        GpuGeometryCorrectionStats *stats, std::uint32_t out_size) {
    if (!stats || out_size == 0) return;
    GpuGeometryCorrectionStats snapshot{};
    snapshot.version = GPU_GEOMETRY_DIAGNOSTICS_VERSION;
    snapshot.size = static_cast<std::uint32_t>(sizeof(snapshot));
    const std::size_t copy_size = std::min<std::size_t>(out_size,
                                                        sizeof(snapshot));
    std::memcpy(stats, &snapshot, copy_size);
}

}  // extern "C"

bool SDL_SetWindowRelativeMouseMode(SDL_Window *, bool enabled) {
    if (!g_relative_mode_succeeds) return false;
    g_relative_mode = enabled;
    return true;
}

std::uint32_t SDL_GetMouseState(float *x, float *y) {
    if (x) *x = 0.0f;
    if (y) *y = 0.0f;
    return g_buttons;
}

std::uint32_t SDL_GetRelativeMouseState(float *x, float *y) {
    if (x) *x = g_relative_x;
    if (y) *y = g_relative_y;
    g_relative_x = 0.0f;
    g_relative_y = 0.0f;
    return g_buttons;
}

const Uint8 *SDL_GetKeyboardState(int *count) {
    if (count) *count = static_cast<int>(g_keys.size());
    return g_keys.data();
}

int g_cursor_hidden = 0;
bool g_system_cursor_visible = true;
bool SDL_ShowCursor() {
    g_system_cursor_visible = true;
    return true;
}
bool SDL_HideCursor() {
    g_system_cursor_visible = false;
    ++g_cursor_hidden;
    return true;
}

bool SDL_GetWindowSize(SDL_Window *, int *w, int *h) {
    *w = 1280;
    *h = 720;
    return true;
}

bool SDL_GetWindowSizeInPixels(SDL_Window *, int *w, int *h) {
    *w = 2560;
    *h = 1440;
    return true;
}

SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *) {
    return g_window_flags;
}

bool SDL_SetWindowTitle(SDL_Window *, const char *title) {
    g_title = title ? title : "";
    return true;
}

const char *SDL_GetError() {
    return "mock relative-mode failure";
}

// Include the implementation to reach its internal helpers and state without a test-only ABI.
#include "../../src/game/input/mouse_aim.cpp"

namespace {

void expect(bool condition, const char *message) {
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL: " << message << '\n';
}

void expect_close(double actual, double expected, const char *message) {
    expect(std::abs(actual - expected) < 0.000001, message);
}

void reset_state() {
    if (g_mouse.log) std::fclose(g_mouse.log);
    g_mouse = MouseAimState{};
    g_ram.fill(0);
    g_keys.fill(0);
    g_typed_with.fill(false);
    g_bound.fill(false);
    g_buttons = 0;
    g_pad_buttons = 0xFFFFu;
    g_relative_x = 0.0f;
    g_relative_y = 0.0f;
    g_window_flags = SDL_WINDOW_INPUT_FOCUS;
    g_relative_mode = false;
    g_relative_mode_succeeds = true;
    g_title.clear();
    g_ws_margin = 0;
    g_ws_pinned_43 = 1;
    g_ws_native_active = 0;
    g_ws_extra = 0;
    g_camera_yaw_residual = 0.0;
    g_camera_yaw_residual_calls = 0;
    g_host_ui_captured = 0;
    g_requested_vertical_pitch = 0.0;
    g_vertical_pitch_calls = 0;
    g_vertical_recenter_calls = 0;
    g_netplay_active = 0;
    g_front_end = 0;
    g_vertical_input_allowed = 1;
    g_live_frames = 0;
    g_mouse.gameplay_drawn = true;
    g_wheel_consuming = false;
    g_pad_open = false;
    g_sticks.fill(0);
    g_game_sticks = -1;
    g_deadzone = 12000;
    g_noted_at = 0;
    g_noted = 0;
    g_notes = 0;
    sdl_window = &g_window;
}

void test_parsing() {
    expect(parse_bool(" YES ", false), "boolean true parsing");
    expect(!parse_bool("off", true), "boolean false parsing");
    expect(parse_bool("invalid", true), "invalid boolean fallback");
    expect_close(parse_sensitivity("0.125", 0.08), 0.125,
                 "decimal sensitivity parsing");
    expect_close(parse_sensitivity("0", 0.08), 0.005,
                 "minimum sensitivity clamp");
    expect_close(parse_sensitivity("99", 0.08), 2.0,
                 "maximum sensitivity clamp");
    expect_close(parse_sensitivity("bad", 0.08), 0.08,
                 "invalid sensitivity fallback");
}

void test_ini_configuration() {
    reset_state();
    std::string original;
    bool had_original = false;
    {
        std::ifstream input("mouse-aim.ini", std::ios::binary);
        if (input) {
            had_original = true;
            original.assign(std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>());
        }
    }
    {
        std::ofstream output("mouse-aim.ini", std::ios::trunc);
        output << "# test configuration\n"
                  "horizontal_sensitivity = 0.375\n"
                  "invert_horizontal = yes\n"
                  "vertical_sensitivity = 0.250\n"
                  "invert_vertical = on\n";
    }
    load_configuration();
    expect_close(g_mouse.horizontal_sensitivity, 0.375,
                 "INI sensitivity load");
    expect(g_mouse.invert_horizontal, "INI inversion load");
    expect_close(g_mouse.vertical_sensitivity, 0.250,
                 "INI vertical sensitivity load");
    expect(g_mouse.invert_vertical, "INI vertical inversion load");
    if (had_original) {
        std::ofstream output("mouse-aim.ini",
                             std::ios::binary | std::ios::trunc);
        output << original;
    } else {
        std::remove("mouse-aim.ini");
    }
}

void test_direction_fraction_and_wrap() {
    reset_state();
    g_mouse.horizontal_sensitivity = 0.08;

    psx_write_byte(kTestYawAddress, 100);
    g_notes = 0;
    apply_mouse_x(25.0);
    expect(psx_read_byte(kTestYawAddress) == 98,
           "rightward motion decreases Disruptor yaw");
    expect(g_notes == 1 && g_noted_at == kTestYawAddress && g_noted == 98,
           "a recording is told the heading the mouse wrote");
    apply_mouse_x(-25.0);
    expect(psx_read_byte(kTestYawAddress) == 100,
           "leftward motion increases Disruptor yaw");

    psx_write_byte(kTestYawAddress, 100);
    g_mouse.fractional_yaw = 0.0;
    g_notes = 0;
    apply_mouse_x(6.0);
    expect(psx_read_byte(kTestYawAddress) == 100,
           "sub-step motion is retained without premature yaw change");
    expect(g_notes == 0, "and a recording is told nothing while nothing is written");
    apply_mouse_x(7.0);
    expect(psx_read_byte(kTestYawAddress) == 99,
           "fractional motion accumulates into one yaw step");
    expect_close(g_mouse.fractional_yaw, -0.04,
                 "fractional remainder is preserved");

    g_mouse.horizontal_sensitivity = 1.0;
    g_mouse.fractional_yaw = 0.0;
    psx_write_byte(kTestYawAddress, 1);
    apply_mouse_x(4.0);
    expect(psx_read_byte(kTestYawAddress) == 253,
           "negative yaw wraps through zero");
    psx_write_byte(kTestYawAddress, 254);
    apply_mouse_x(-4.0);
    expect(psx_read_byte(kTestYawAddress) == 2,
           "positive yaw wraps through 255");

    g_mouse.invert_horizontal = true;
    psx_write_byte(kTestYawAddress, 10);
    apply_mouse_x(3.0);
    expect(psx_read_byte(kTestYawAddress) == 13,
           "horizontal inversion reverses direction");
}

void test_nearest_step_diffusion_and_conservation() {
    reset_state();
    g_mouse.horizontal_sensitivity = 0.20;
    psx_write_byte(kTestYawAddress, 100);

    /* Three rightward counts are -0.6 yaw units.  Nearest-step diffusion
     * responds immediately, but carries +0.4 so the combined guest byte and
     * presentation remainder still equal the exact requested movement. */
    apply_mouse_x(3.0);
    expect(psx_read_byte(kTestYawAddress) == 99,
           "more than half a yaw unit advances without truncation delay");
    expect_close(g_mouse.fractional_yaw, 0.4,
                 "nearest-step extraction carries the opposite signed error");

    /* A direct reversal consumes that carried error first.  It must not leave
     * a one-frame smoothing tail or manufacture a compensating yaw step. */
    apply_mouse_x(-3.0);
    expect(psx_read_byte(kTestYawAddress) == 100,
           "equal reversal restores guest yaw immediately");
    expect_close(g_mouse.fractional_yaw, 0.0,
                 "equal reversal leaves no delayed correction backlog");

    /* Error diffusion must conserve long-run distance in both directions.
     * Seven counts at 0.2 are exactly 1.4 units: one byte plus -0.4 residual
     * rightward, then precisely zero after the mirrored input. */
    for (int i = 0; i < 7; ++i) apply_mouse_x(1.0);
    expect(psx_read_byte(kTestYawAddress) == 99,
           "repeated sub-byte samples diffuse to the nearest guest yaw");
    expect_close(g_mouse.fractional_yaw, -0.4,
                 "repeated samples retain only the exact bounded remainder");
    expect(std::abs(g_mouse.fractional_yaw) <= 0.5,
           "nearest-step remainder never approaches a full yaw byte");

    for (int i = 0; i < 7; ++i) apply_mouse_x(-1.0);
    expect(psx_read_byte(kTestYawAddress) == 100,
           "mirrored sub-byte samples conserve cumulative guest yaw");
    expect_close(g_mouse.fractional_yaw, 0.0,
                 "mirrored sub-byte samples conserve exact total motion");
}

void test_motion_safety_clamp() {
    reset_state();
    g_mouse.horizontal_sensitivity = 2.0;
    psx_write_byte(kTestYawAddress, 10);
    apply_mouse_x(5000.0);
    expect(psx_read_byte(kTestYawAddress) == 202,
           "single-frame yaw delta is clamped to 64 steps");
    expect_close(g_mouse.fractional_yaw, 0.0,
                 "pathological motion does not leave a large backlog");
}

void test_vertical_direction_inversion_and_clamp() {
    reset_state();
    g_mouse.configured = true;
    g_mouse.vertical_sensitivity = 0.08;

    apply_mouse_y(-25.0);
    expect_close(g_mouse.vertical_pitch, 2.0,
                 "mouse up requests positive look pitch");
    expect_close(g_requested_vertical_pitch, 2.0,
                 "vertical sink receives positive look pitch");
    apply_mouse_y(25.0);
    expect_close(g_mouse.vertical_pitch, 0.0,
                 "mouse down returns pitch toward centre");

    g_mouse.invert_vertical = true;
    apply_mouse_y(25.0);
    expect_close(g_mouse.vertical_pitch, 2.0,
                 "vertical inversion reverses direction");

    g_mouse.invert_vertical = false;
    apply_mouse_y(-5000.0);
    expect_close(g_mouse.vertical_pitch, 22.0,
                 "positive pitch is clamped to the safe weapon envelope");
    apply_mouse_y(-5000.0);
    expect_close(g_mouse.vertical_pitch, 22.0,
                 "motion into the pitch stop creates no backlog");
    apply_mouse_y(1.0);
    expect_close(g_mouse.vertical_pitch, 21.92,
                 "reversing at the pitch stop responds immediately");

    g_mouse.vertical_pitch = 0.0;
    apply_mouse_y(5000.0);
    expect_close(g_mouse.vertical_pitch, -22.0,
                 "negative pitch is clamped symmetrically");
}

void test_pause_holds_the_camera() {
    reset_state();
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.captured = true;
    g_mouse.configured = true;
    g_mouse.horizontal_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    psx_write_byte(kTestYawAddress, 100);
    psx_write_byte(kSceneModeAddress, 4u);
    g_relative_x = 25.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 100, "the mouse does not turn the camera while the game is paused");
    expect_close(g_relative_x, 0.0, "and the motion made in the pause is dropped");
    psx_write_byte(kSceneModeAddress, 0u);
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 100, "so the camera does not jump when the pause ends");
    g_relative_x = 25.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 98, "and turns again in play");

    psx_write_byte(kSceneModeAddress, kMapScreen);
    g_mouse.vertical_look_enabled = true;
    g_relative_x = -25.0f;
    g_relative_y = 25.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 100 && g_mouse.captured && !disruptor_menu_pointing(),
           "relative mouse motion turns the player on the map");
    g_relative_x = 25.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 98, "the map also accepts the opposite turn");
    psx_write_byte(kSceneModeAddress, 0u);
    mouse_aim_frame();
    expect_close(g_mouse.vertical_pitch, 0.0, "vertical motion on the map never tilts the returning view");
}

void test_the_crosshair_waits_for_drawn_frames() {
    reset_state();
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.vertical_look_enabled = true;
    g_mouse.configured = true;
    g_mouse.log = std::tmpfile();
    g_live_frames = 0;
    expect(disruptor_mouse_crosshair() != 0, "the crosshair is asked for until the player turns it off");
    disruptor_mouse_set_crosshair(1);
    mouse_aim_frame();
    expect(!disruptor_mouse_crosshair_shown(), "a loading screen in scene 0 with a live player but no frame drawn shows no crosshair");
    ++g_live_frames;
    mouse_aim_frame();
    expect(disruptor_mouse_crosshair_shown(), "the first frame the game's renderer draws in play shows it");
    for (int frame = 0; frame < 3; ++frame) mouse_aim_frame();
    expect(disruptor_mouse_crosshair_shown(), "it stays through a few VBlanks the renderer skips");
    mouse_aim_frame();
    expect(!disruptor_mouse_crosshair_shown(), "and goes when the renderer has drawn nothing for four");
    ++g_live_frames;
    psx_write_byte(kSceneModeAddress, 4u);
    mouse_aim_frame();
    expect(!disruptor_mouse_crosshair_shown(), "the pause hides it");
    disruptor_mouse_set_crosshair(1);
}

void test_mouse_waits_for_the_first_gameplay_draw() {
    reset_state();
    g_mouse.enabled = g_mouse.mouse_aim_enabled = g_mouse.vertical_look_enabled = g_mouse.configured = true;
    g_mouse.gameplay_drawn = false;
    g_mouse.horizontal_sensitivity = 0.08;
    g_mouse.vertical_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    psx_write_byte(kTestYawAddress, 100u);

    mouse_aim_frame();
    expect(!g_mouse.captured, "focus leaves the mouse free on Loading");
    g_keys[SDL_SCANCODE_ESCAPE] = 1;
    g_relative_x = g_relative_y = 25.0f;
    mouse_aim_frame();
    expect(!g_mouse.captured && !g_mouse.given_up, "skipping the briefing leaves capture available for gameplay");
    expect(psx_read_byte(kTestYawAddress) == 100u, "a ready player on Loading keeps the spawn heading");

    g_keys[SDL_SCANCODE_ESCAPE] = 0;
    ++g_live_frames;
    mouse_aim_frame();
    expect(g_mouse.captured && g_relative_mode, "focus captures after the first gameplay draw");
    expect(psx_read_byte(kTestYawAddress) == 100u, "the first capture discards motion left from Loading");
    expect_close(g_mouse.vertical_pitch, 0.0, "the first capture preserves the spawn pitch");

    for (int frame = 0; frame < 5; ++frame) mouse_aim_frame();
    g_relative_x = 25.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 98u, "a slow draw in gameplay still accepts new motion");

    g_vertical_input_allowed = 0;
    mouse_aim_frame();
    g_vertical_input_allowed = 1;
    g_relative_x = g_relative_y = 25.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 98u, "continued capture cannot steer the next mission before its first draw");
    g_relative_x = g_relative_y = 25.0f;
    ++g_live_frames;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 98u, "a new mission discards motion accumulated under existing capture");
    expect_close(g_mouse.vertical_pitch, 0.0, "its first draw keeps the vertical view too");
}

void test_menu_pointer() {
    reset_state();
    g_menu_pointing = 0;
    g_system_cursor_visible = true;
    disruptor_mouse_cursor_set_hidden(0);
    mouse_aim_frame();
    expect(!disruptor_mouse_cursor_hidden() && !g_mouse.captured && g_system_cursor_visible,
           "Automatic starts with the system cursor visible and the mouse free");
    disruptor_mouse_cursor_set_hidden(1);
    mouse_aim_frame();
    expect(disruptor_mouse_cursor_hidden() && !g_mouse.captured && !g_system_cursor_visible,
           "Always hidden hides a free system pointer outside menus");
    disruptor_mouse_cursor_set_hidden(0);
    mouse_aim_frame();
    expect(!disruptor_mouse_cursor_hidden() && !g_mouse.captured && g_system_cursor_visible,
           "Automatic restores the free system pointer outside menus");
    g_cursor_hidden = 0;
    g_mouse.enabled = g_mouse.mouse_aim_enabled = g_mouse.configured = true;
    g_mouse.log = std::tmpfile();
    g_window_flags = SDL_WINDOW_INPUT_FOCUS;
    mouse_aim_frame();
    expect(g_mouse.captured, "in play the focused window holds the mouse");
    g_menu_pointing = 1;
    mouse_aim_frame();
    expect(!g_mouse.captured && !g_relative_mode && g_title.find("pointer in the menu") != std::string::npos,
           "the main menu lets the mouse go and says so");
    expect(g_cursor_hidden == 1, "and hides the system's pointer once, the game draws its own");
    float drawn_x = 0.0f, drawn_y = 0.0f;
    expect(disruptor_mouse_menu_pointer_drawn(&drawn_x, &drawn_y) == 1, "the arrow is drawn while the menu points");
    disruptor_mouse_cursor_set_hidden(1);
    mouse_aim_frame();
    expect(!g_system_cursor_visible && !disruptor_mouse_menu_pointer_drawn(&drawn_x, &drawn_y),
           "both system and game pointers are hidden after release");
    double x = 0.0, y = 0.0;
    int width = 0, height = 0;
    expect(disruptor_mouse_menu_pointer(&x, &y, &width, &height) == 1 && width == 2560 && height == 1440,
           "the free pointer is given in the drawable's pixels");
    g_hidden_rows = 60;
    expect(disruptor_mouse_menu_position(300, 200, &x, &y, &width, &height) && x == 600 && y == 340 && height == 1380,
           "menu events remove hidden rows after scaling to drawable pixels");
    expect(!disruptor_mouse_menu_pointer(&x, &y, &width, &height), "a hidden row cannot hover a menu item");
    g_hidden_rows = 0;
    expect(disruptor_mouse_menu_pointer(&x, &y, &width, &height) && y == 0, "the visible top is restored after leaving borderless");
    mouse_aim_frame();
    expect(!g_mouse.captured, "and does not take it back while the menu runs");
    g_pad_buttons = 0xFFFFu;
    g_buttons = SDL_BUTTON_LMASK;
    g_menu_held = 0u;
    mouse_aim_frame();
    expect(g_pad_buttons == 0xFFFFu && g_menu_left == 1 && g_menu_right == 0, "a left click the menu gives nothing for presses nothing");
    disruptor_mouse_cursor_set_hidden(0);
    expect(disruptor_mouse_menu_pointer_drawn(&drawn_x, &drawn_y) == 1, "automatic mode restores the arrow");
    disruptor_mouse_cursor_set_pad(1);
    mouse_aim_frame();
    expect(!disruptor_mouse_cursor_hidden() && !g_system_cursor_visible &&
               !disruptor_mouse_menu_pointer_drawn(&drawn_x, &drawn_y) && !disruptor_mouse_menu_pointer(&x, &y, &width, &height),
           "pad navigation suppresses both cursors and hover without changing the saved mode");
    disruptor_mouse_cursor_set_hidden(1);
    disruptor_mouse_cursor_set_pad(0);
    expect(!disruptor_mouse_menu_pointer_drawn(&drawn_x, &drawn_y), "mouse activity respects Always hidden");
    disruptor_mouse_cursor_set_hidden(0);
    expect(disruptor_mouse_menu_pointer_drawn(&drawn_x, &drawn_y), "the menu arrow returns to mouse control");
    g_menu_held = kPadCross;
    g_pad_buttons = static_cast<std::uint16_t>(0xFFFFu & ~(kPadUp | kPadTriangle));
    mouse_aim_frame();
    expect((g_pad_buttons & kPadCross) == 0u, "what the menu gives for the buttons down is held");
    expect((g_pad_buttons & kPadUp) != 0u && (g_pad_buttons & kPadTriangle) == 0u,
           "a direction held with it is let go, so the game chooses the row the press was made on");
    g_menu_held = kPadRight;
    g_pad_buttons = static_cast<std::uint16_t>(0xFFFFu & ~kPadDown);
    mouse_aim_frame();
    expect((g_pad_buttons & kPadRight) == 0u && (g_pad_buttons & kPadDown) != 0u, "a value's step keeps its own direction");
    g_menu_held = kPadCross;
    g_buttons = SDL_BUTTON_RMASK;
    g_menu_held = kPadLeft;
    g_pad_buttons = 0xFFFFu;
    mouse_aim_frame();
    expect(g_pad_buttons == static_cast<std::uint16_t>(~kPadLeft) && g_menu_left == 0 && g_menu_right == 1,
           "the right button is the menu's too");
    g_buttons = 0u;
    g_pad_buttons = 0xFFFFu;
    mouse_aim_frame();
    expect(g_pad_buttons == 0xFFFFu && g_menu_left == 0 && g_menu_right == 0, "with the buttons up nothing is held");
    g_menu_pointing = 0;
    g_buttons = SDL_BUTTON_LMASK;
    g_menu_held = kPadCross;
    g_pad_buttons = 0xFFFFu;
    mouse_aim_frame();
    expect(g_menu_left == 0 && (g_pad_buttons & kPadCross) != 0u, "off the menus a button down is no menu's");
    g_buttons = 0u;
    g_menu_held = 0u;
    mouse_aim_frame();
    expect(g_mouse.captured && g_relative_mode, "leaving the main menu the mouse is held again");
    g_menu_pointing = 1;
    mouse_aim_frame();
    g_menu_pointing = 0;
    g_front_end = 1;
    mouse_aim_frame();
    expect(!g_mouse.captured, "between two screens of the menus, none pointing, the mouse stays free");
    g_front_end = 0;
    ++g_live_frames;
    mouse_aim_frame();
    expect(g_mouse.captured, "and in play it is held");
    expect(disruptor_mouse_menu_pointer_drawn(&drawn_x, &drawn_y) == 0, "and its arrow goes");
}

void test_menu_keys() {
    reset_state();
    g_mouse.enabled = g_mouse.mouse_aim_enabled = g_mouse.configured = true;
    g_mouse.log = std::tmpfile();
    g_window_flags = SDL_WINDOW_INPUT_FOCUS;
    g_menu_pointing = 1;
    g_binds[PSX_KB_L2] = SDL_SCANCODE_A;
    g_binds[PSX_KB_R2] = SDL_SCANCODE_D;
    g_keys[SDL_SCANCODE_ESCAPE] = 1;
    g_pad_buttons = static_cast<std::uint16_t>(0xFFFFu & ~kPadUp);
    mouse_aim_frame();
    expect(g_back_allowed == 1 && g_back_escape == 1 && (g_pad_buttons & kPadCross) == 0u && (g_pad_buttons & kPadUp) != 0u,
           "Esc on a menu holds what the menu gives, a direction held with it let go");
    expect(!g_mouse.given_up || !g_mouse.captured, "and is no release of the mouse there");
    g_host_ui_captured = 1;
    mouse_aim_frame();
    expect(g_back_allowed == 0 && g_back_escape == 1, "while the host's menu has the keys Esc is told but allowed nothing");
    g_host_ui_captured = 0;
    g_keys[SDL_SCANCODE_A] = 1;
    g_pad_buttons = 0xFFFFu;
    mouse_aim_frame();
    expect((g_pad_buttons & kPadCross) == 0u && (g_pad_buttons & kPadLeft) != 0u, "a strafe key held with Esc's press steps nothing");
    g_keys[SDL_SCANCODE_ESCAPE] = 0;
    g_pad_buttons = 0xFFFFu;
    mouse_aim_frame();
    expect(g_side_left == 1 && g_side_right == 0 && (g_pad_buttons & kPadLeft) == 0u, "the key strafing left presses Left on a menu");
    g_keys[SDL_SCANCODE_A] = 0;
    g_keys[SDL_SCANCODE_D] = 1;
    g_pad_buttons = 0xFFFFu;
    mouse_aim_frame();
    expect(g_side_right == 1 && (g_pad_buttons & kPadRight) == 0u, "the one strafing right presses Right");
    g_keys[SDL_SCANCODE_D] = 0;
    g_keys[SDL_SCANCODE_BACKSPACE] = 1;
    g_pad_buttons = 0xFFFFu;
    mouse_aim_frame();
    expect(g_delete_backspace == 1 && (g_pad_buttons & kPadLeft) == 0u, "Backspace on a menu is asked about and its Left pressed");
    g_keys[SDL_SCANCODE_BACKSPACE] = 0;
    g_pad_buttons = 0xFFFFu;
    mouse_aim_frame();
    expect(g_delete_backspace == 0 && (g_pad_buttons & kPadLeft) != 0u, "with Backspace up nothing is pressed");
    g_keys[SDL_SCANCODE_D] = 1;
    g_withheld = SDL_SCANCODE_D;
    mouse_aim_frame();
    expect(g_side_right == 0, "a key the name still holds is no strafe");
    g_withheld = SDL_SCANCODE_UNKNOWN;
    const int calls = g_sides_calls;
    g_taking_text = 1;
    mouse_aim_frame();
    expect(g_sides_calls == calls, "while the name takes letters the strafe keys are letters");
    g_taking_text = 0;
    g_menu_pointing = 0;
    mouse_aim_frame();
    expect(g_sides_calls == calls, "off the menus they are the game's alone");
    g_keys[SDL_SCANCODE_D] = 0;
    expect(disruptor_strafe_side(SDL_SCANCODE_A) == -1 && disruptor_strafe_side(SDL_SCANCODE_D) == 1 &&
               disruptor_strafe_side(SDL_SCANCODE_ESCAPE) == 0 && disruptor_strafe_side(0) == 0,
           "a key is a strafe's side by the player's keys");
    std::array<int, 24> modern{}, classic{};
    modern[PSX_KB_R2] = classic[PSX_KB_R2] = SDL_SCANCODE_KP_6;
    disruptor_second_keys_set(modern.data(), classic.data(), static_cast<int>(modern.size()));
    g_menu_pointing = 1;
    g_keys[SDL_SCANCODE_KP_6] = 1;
    mouse_aim_frame();
    expect(g_side_right == 1 && disruptor_strafe_side(SDL_SCANCODE_KP_6) == 1, "a second key for a strafe is one too");
    g_withheld = SDL_SCANCODE_KP_6;
    mouse_aim_frame();
    expect(g_side_right == 0, "unless the name still holds it");
    g_withheld = SDL_SCANCODE_UNKNOWN;
    g_keys[SDL_SCANCODE_KP_6] = 0;
    g_menu_pointing = 0;
    disruptor_second_keys_set(nullptr, nullptr, 0);
    g_binds.fill(SDL_SCANCODE_UNKNOWN);
}

void test_escape_on_credits() {
    namespace rows = disruptor::menu_rows;
    reset_state();
    g_menu_pointing = 0;
    g_mouse.enabled = false;
    psx_write_byte(rows::kScreen, rows::kCredits);
    g_keys[SDL_SCANCODE_ESCAPE] = 1;
    mouse_aim_frame();
    expect((g_pad_buttons & rows::kStart) == 0u, "Esc reaches the credits without recent menu rows");
    g_keys[SDL_SCANCODE_ESCAPE] = 0;
    g_pad_buttons = static_cast<std::uint16_t>(~kPadCircle);
    mouse_aim_frame();
    expect((g_pad_buttons & rows::kStart) == 0u, "mapped cancel reaches the credits without recent menu rows");
}

void test_simultaneous_relative_axes_sample() {
    reset_state();
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.vertical_look_enabled = true;
    g_mouse.captured = true;
    g_mouse.configured = true;
    g_mouse.horizontal_sensitivity = 0.08;
    g_mouse.vertical_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    psx_write_byte(kTestYawAddress, 100);
    g_relative_x = 25.0f;
    g_relative_y = -25.0f;

    mouse_aim_frame();

    expect(psx_read_byte(kTestYawAddress) == 98,
           "one relative sample applies horizontal motion");
    expect_close(g_mouse.vertical_pitch, 2.0,
                 "the same relative sample applies vertical motion");
    expect_close(g_relative_x, 0.0,
                 "relative X is drained once");
    expect_close(g_relative_y, 0.0,
                 "relative Y is drained once");

    reset_state();
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.captured = true;
    g_mouse.configured = true;
    g_mouse.log = std::tmpfile();
    g_relative_y = -25.0f;
    mouse_aim_frame();
    expect_close(g_mouse.vertical_pitch, 0.0,
                 "relative Y is inert while vertical look is disabled");
    expect_close(g_relative_y, 0.0,
                 "disabled vertical motion is still drained");
}

void test_capture_release_and_frame_motion() {
    reset_state();
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.configured = true;
    g_mouse.horizontal_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    psx_write_byte(kTestYawAddress, 100);

    mouse_aim_frame();
    expect(g_mouse.captured && g_relative_mode,
           "the game holds the mouse as soon as its window has focus, with no click");

    g_relative_x = 25.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 98,
           "captured frame applies relative mouse motion");

    g_mouse.vertical_look_enabled = true;
    apply_mouse_y(-25.0);

    g_buttons = SDL_BUTTON_MMASK;
    mouse_aim_frame();
    expect(!g_mouse.captured && !g_relative_mode,
           "a middle click releases the mouse");
    expect_close(g_mouse.vertical_pitch, 2.0,
                 "capture release preserves the requested vertical view");
    g_buttons = 0;
    mouse_aim_frame();
    mouse_aim_frame();
    expect(!g_mouse.captured, "a mouse the player let go stays free while the window keeps focus");

    g_buttons = SDL_BUTTON_MMASK;
    mouse_aim_frame();
    expect(g_mouse.captured && g_relative_mode, "the next middle click takes it back");
    g_buttons = 0;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_ESCAPE] = 1;
    mouse_aim_frame();
    expect(!g_mouse.captured && !g_relative_mode,
           "Escape releases a captured mouse");
    expect((g_pad_buttons & kPadStart) == 0u, "Escape also presses Start in a live mission");
    g_keys[SDL_SCANCODE_ESCAPE] = 0;
    mouse_aim_frame();
    expect(!g_mouse.captured, "the mouse stays free until the pause menu takes over");
    g_menu_pointing = 1;
    mouse_aim_frame();
    g_menu_pointing = 0;
    mouse_aim_frame();
    expect(g_mouse.captured && g_relative_mode, "resuming after Escape restores mouse capture");
    g_buttons = SDL_BUTTON_MMASK;
    mouse_aim_frame();
    g_buttons = 0;
    mouse_aim_frame();

    g_buttons = SDL_BUTTON_LMASK;
    mouse_aim_frame();
    expect(g_mouse.captured && g_relative_mode, "a left click in the window takes the mouse back");
    g_buttons = 0;
    mouse_aim_frame();
    g_window_flags = 0;
    mouse_aim_frame();
    expect(!g_mouse.captured && !g_relative_mode,
           "focus loss releases a captured mouse");
}

void test_focus_and_the_players_choice() {
    reset_state();
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.configured = true;
    g_mouse.log = std::tmpfile();
    const SDL_WindowFlags focus = SDL_WINDOW_INPUT_FOCUS;
    const auto frame = [](SDL_WindowFlags flags, std::uint32_t buttons, bool escape = false) {
        g_window_flags = flags;
        g_buttons = buttons;
        g_keys[SDL_SCANCODE_ESCAPE] = escape ? 1 : 0;
        mouse_aim_frame();
    };

    frame(0, 0);
    expect(!g_mouse.captured && !g_relative_mode, "a window without focus leaves the mouse alone");
    frame(focus, 0);
    expect(g_mouse.captured && g_relative_mode, "focus coming takes the mouse");
    frame(0, 0);
    expect(!g_mouse.captured && !g_relative_mode, "focus loss releases the mouse");
    frame(0, 0);
    expect(!g_mouse.captured, "the mouse stays free while the window has no focus");
    frame(focus, 0);
    expect(g_mouse.captured && g_relative_mode, "focus coming back takes the mouse again");

    frame(focus, SDL_BUTTON_MMASK);
    expect(!g_mouse.captured, "a middle click gives the mouse up");
    frame(focus, SDL_BUTTON_MMASK);
    expect(!g_mouse.captured, "the held button toggles nothing on the next frame");
    frame(focus, 0);
    frame(0, 0);
    frame(focus, 0);
    expect(!g_mouse.captured && !g_relative_mode,
           "a mouse given up by a middle click stays free when focus comes back");
    frame(focus, SDL_BUTTON_MMASK);
    frame(focus, 0);
    expect(g_mouse.captured, "a middle click takes it back");

    frame(focus, 0, true);
    expect(!g_mouse.captured, "Escape gives the mouse up");
    frame(focus, 0);
    frame(0, 0);
    frame(focus, 0);
    expect(!g_mouse.captured && !g_relative_mode,
           "a mouse given up by Escape stays free when focus comes back");

    frame(0, SDL_BUTTON_LMASK);
    expect(!g_mouse.captured, "a click seen while the window has no focus takes nothing");
    frame(0, 0);
    frame(focus, SDL_BUTTON_LMASK);
    expect(g_mouse.captured && g_relative_mode, "a click in the focused window takes the mouse back");
    frame(focus, 0);

    frame(0, 0);
    frame(0, SDL_BUTTON_MMASK);
    frame(0, 0);
    frame(focus, 0);
    expect(!g_mouse.captured && !g_relative_mode,
           "a middle click seen while the window has no focus gives the mouse up too");
    frame(0, 0);
    frame(0, SDL_BUTTON_MMASK);
    expect(!g_mouse.captured && !g_relative_mode, "a middle click without focus takes nothing yet");
    frame(0, 0);
    frame(focus, 0);
    expect(g_mouse.captured, "but the mouse is wanted again and focus brings it");

    frame(focus, SDL_BUTTON_LMASK);
    frame(focus, SDL_BUTTON_LMASK, true);
    expect(!g_mouse.captured, "Escape lets the mouse go while the left button is down");
    frame(focus, SDL_BUTTON_LMASK);
    expect(!g_mouse.captured, "and the button still held takes nothing back");
    frame(focus, 0);
    frame(focus, SDL_BUTTON_LMASK);
    frame(focus, 0);
    expect(g_mouse.captured, "a new click does");

    frame(0, 0, true);
    expect(!g_mouse.captured, "Escape on the frame focus goes releases the mouse");
    frame(focus, 0);
    expect(!g_mouse.captured && !g_relative_mode,
           "and that was the player giving it up, not the focus taking it");
    frame(focus, SDL_BUTTON_LMASK);
    frame(focus, 0);
    expect(g_mouse.captured, "a click takes it back after that as well");

    frame(0, 0);
    frame(focus, 0, true);
    expect(!g_mouse.captured && !g_relative_mode,
           "Escape on the frame focus comes back keeps the mouse from being taken");
    frame(focus, 0);
    expect(!g_mouse.captured, "and it is not taken on the next frame either");
    frame(focus, SDL_BUTTON_LMASK);
    frame(focus, 0);

    frame(0, 0);
    g_relative_mode_succeeds = false;
    frame(focus, 0);
    expect(!g_mouse.captured, "a capture the host refuses is not claimed");
    g_relative_mode_succeeds = true;
    frame(focus, 0);
    expect(!g_mouse.captured, "and it is not tried again on every frame");
    frame(focus, SDL_BUTTON_LMASK);
    expect(g_mouse.captured && g_relative_mode, "a click asks again");
    frame(focus, 0);

    g_relative_mode_succeeds = false;
    frame(focus, 0, true);
    expect(g_mouse.captured, "an Escape release the host refuses leaves the mouse captured");
    frame(focus, 0);
    g_relative_mode_succeeds = true;
    frame(focus, 0, true);
    expect(!g_mouse.captured && !g_relative_mode, "and the next Escape lets it go");
    frame(focus, 0);
    frame(focus, SDL_BUTTON_LMASK);
    frame(focus, 0);

    g_relative_mode_succeeds = false;
    frame(0, 0);
    expect(g_mouse.captured, "a release the host refuses leaves the mouse captured");
    g_relative_mode_succeeds = true;
    frame(focus, SDL_BUTTON_MMASK);
    expect(!g_mouse.captured, "and the next middle click still gives it up");
    frame(focus, 0);
}

void prepare_weapon_input() {
    reset_state();
    g_mouse.enabled = g_mouse.modern_controls_enabled = g_mouse.number_keys_enabled = g_mouse.configured = true;
    g_mouse.log = std::tmpfile();
    for (unsigned weapon = 0; weapon < 10; ++weapon)
        psx_write_byte(kWeaponOwnershipBase + weapon * 4, 1u);
    psx_write_byte(kCurrentWeaponAddress, 0xFFu);
    g_list_shows = 0;
}

void test_direct_weapon_mapping() {
    /* Exercise the complete digit row and keypad against guest memory. */
    for (unsigned i = 0; i < 20; ++i) {
        prepare_weapon_input();
        const unsigned first_key = i < 10 ? SDL_SCANCODE_1 : SDL_SCANCODE_KP_1;
        g_keys[first_key + i % 10] = 1;
        const std::vector<Uint8> before(g_ram.begin(), g_ram.end());
        mouse_aim_frame();
        const auto weapon = static_cast<std::uint8_t>(i % 10);
        expect(psx_read_byte(kCurrentWeaponAddress) == weapon,
               "each digit and keypad key selects its retail weapon ID");
        expect(g_noted_at == kCurrentWeaponAddress && g_noted == weapon && g_notes == 1,
               "direct weapon selection is recorded for replay");
        expect(g_chosen_weapon == weapon, "a number key tells the game which weapon the player chose");
        auto expected = before;
        expected[kCurrentWeaponAddress & 0x001fffffu] = weapon;
        expect(std::equal(g_ram.begin(), g_ram.end(), expected.begin()),
               "selection changes no ammunition, inventory or other game memory");
        expect(g_pad_buttons == 0xFFFFu, "direct selection does not press any controller buttons");
        expect(g_list_shows == 1, "a number key shows the game's weapon list");
        mouse_aim_frame();
        expect(g_notes == 1 && g_list_shows == 1, "holding a digit does not keep selecting");
    }
}

void prepare_scroll_input() {
    prepare_weapon_input();
    disruptor_number_keys_set_enabled(0);
    g_mouse.captured = g_relative_mode = true;
    psx_write_byte(kCurrentWeaponAddress, 1u);
    psx_write_byte(kTestHeldWeaponAddress, 1u);
    g_psionic_list_shows = 0;
}

int scroll_item(float amount, int psionic) {
    disruptor_mouse_wheel_modifiers(psionic ? KMOD_LSHIFT : 0);
    return disruptor_mouse_wheel_scroll(amount);
}

void test_mouse_wheel_modifier_order() {
    prepare_scroll_input();
    expect(disruptor_mouse_wheel_scroll(-1.0f) == 1, "the first unmodified scroll is accepted before any key event");
    disruptor_mouse_wheel_modifiers(KMOD_LSHIFT);
    disruptor_mouse_wheel_scroll(-1.0f);
    disruptor_mouse_wheel_modifiers(0);
    expect(g_mouse.scroll_steps[0] == 1.0f && g_mouse.scroll_steps[1] == 1.0f,
           "later Shift presses and releases cannot reclassify earlier wheel events");

    disruptor_mouse_wheel_cancel();
    disruptor_mouse_wheel_modifiers(KMOD_LSHIFT | KMOD_RSHIFT);
    disruptor_mouse_wheel_scroll(-1.0f);
    disruptor_mouse_wheel_modifiers(KMOD_RSHIFT);
    disruptor_mouse_wheel_scroll(-1.0f);
    disruptor_mouse_wheel_modifiers(0);
    disruptor_mouse_wheel_scroll(-1.0f);
    expect(g_mouse.scroll_steps[0] == 1.0f && g_mouse.scroll_steps[1] == 2.0f,
           "releasing one of two held Shift keys leaves psionics selected until the other is released");

    disruptor_mouse_wheel_modifiers(KMOD_SHIFT);
    disruptor_mouse_wheel_cancel();
    disruptor_mouse_wheel_modifiers(0); // the host's focus and save-state boundary
    disruptor_mouse_wheel_scroll(-1.0f);
    disruptor_mouse_wheel_modifiers(KMOD_RSHIFT);
    expect(g_mouse.scroll_steps[0] == 1.0f && g_mouse.scroll_steps[1] == 0.0f,
           "the first scroll after regaining focus does not inherit stale Shift or a later Shift event");
    disruptor_mouse_wheel_cancel();
    disruptor_mouse_wheel_modifiers(KMOD_SHIFT | KMOD_CTRL);
    expect(!disruptor_mouse_wheel_scroll(-1.0f) && !scroll_requested(), "system shortcut modifiers do not select items");

    disruptor_mouse_wheel_modifiers(KMOD_LSHIFT);
    disruptor_mouse_wheel_cancel();
    disruptor_mouse_wheel_scroll(-1.0f);
    expect(g_mouse.scroll_steps[0] == 0.0f && g_mouse.scroll_steps[1] == 1.0f,
           "a save-state guard cancels the old gesture without forgetting held Shift");
    disruptor_mouse_wheel_modifiers(KMOD_SHIFT | KMOD_ALT);
    disruptor_mouse_wheel_cancel();
    expect(!disruptor_mouse_wheel_scroll(-1.0f), "the guard also preserves held shortcut modifiers until a key event releases them");
}

void test_mouse_wheel_weapon_cycle() {
    prepare_scroll_input();
    for (int weapon = 0; weapon < kWeapons; ++weapon)
        psx_write_byte(kWeaponOwnershipBase + static_cast<uint32_t>(weapon) * 4u,
                       weapon == 1 || weapon == 4 || weapon == 9 ? 1u : 0u);
    expect(disruptor_mouse_wheel_switching_enabled() == 1, "wheel switching starts enabled");
    for (int fraction = 0; fraction < 4; ++fraction) {
        expect(scroll_item(-0.25f, 0) == 1, "captured fractional scroll is accepted");
        expect(scroll_ready() == (fraction == 3), "fractional scroll does not enter the selection path before a full step");
        mouse_aim_frame();
        expect(psx_read_byte(kCurrentWeaponAddress) == (fraction == 3 ? 4u : 1u), "one full notch skips unowned weapons");
    }
    expect(g_notes == 1 && g_list_shows == 1 && g_chosen_weapon == 4, "wheel selection uses the existing list and capsule note");
    psx_write_byte(kTestHeldWeaponAddress, 4u);
    scroll_item(1.0f, 0);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u, "scroll up chooses the previous owned weapon");
    psx_write_byte(kTestHeldWeaponAddress, 1u);
    scroll_item(1.0f, 0);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 9u, "scroll wraps around the inventory");
    psx_write_byte(kTestHeldWeaponAddress, 9u);
    psx_write_byte(kWeaponOwnershipBase + 4u, 0u);
    psx_write_byte(kWeaponOwnershipBase + 16u, 0u);
    const int notes = g_notes, shows = g_list_shows;
    scroll_item(-1.0f, 0);
    mouse_aim_frame();
    expect(g_notes == notes && g_list_shows == shows, "scrolling with only the equipped weapon is a no-op");

    prepare_scroll_input();
    psx_write_byte(kCurrentWeaponAddress, 0xFFu);
    scroll_item(1.0f, 0);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 9u, "from empty hands scrolling up begins at the last owned weapon");

    prepare_scroll_input();
    psx_write_byte(kCurrentWeaponAddress, 0xFFu);
    psx_write_byte(disruptor::kLevelAddress, 6u);
    scroll_item(-1.0f, 0);
    mouse_aim_frame();
    expect(g_notes == 0, "scrolling respects the scripted empty-handed restriction");
}

void test_mouse_wheel_coalesces_and_cancels() {
    prepare_scroll_input();
    psx_write_byte(kTestHeldWeaponAddress, 0u);
    scroll_item(-1.0f, 0);
    mouse_aim_frame();
    scroll_item(-2.0f, 0);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u && g_notes == 0, "scrolling during a weapon change waits");
    psx_write_byte(kTestHeldWeaponAddress, 1u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 4u && g_notes == 1, "fast scrolling advances from the pending choice and equips only the last one");

    psx_write_byte(kTestHeldWeaponAddress, 1u);
    scroll_item(-1.0f, 0);
    mouse_aim_frame();
    disruptor_mouse_wheel_switching_set_enabled(0);
    psx_write_byte(kTestHeldWeaponAddress, 4u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 4u && g_notes == 1, "turning off wheel switching cancels its pending choice");
    expect(scroll_item(-1.0f, 0) == 0, "disabled wheel takes no events");

    disruptor_number_keys_set_enabled(1);
    disruptor_mouse_wheel_switching_set_enabled(1);
    psx_write_byte(kTestHeldWeaponAddress, 1u);
    g_keys[SDL_SCANCODE_3] = 1;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_3] = 0;
    scroll_item(-10.0f, 0);
    mouse_aim_frame();
    expect(g_mouse.pending_weapon.id == 2 && !g_mouse.pending_weapon.scroll,
           "a full wheel turn does not replace the waiting keyboard weapon choice");
    disruptor_mouse_wheel_switching_set_enabled(0);
    psx_write_byte(kTestHeldWeaponAddress, 4u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 2u, "wheel settings do not cancel a waiting keyboard choice");
}

void test_mouse_wheel_preserves_psionic_key_intent() {
    prepare_scroll_input();
    disruptor_number_keys_set_enabled(1);
    disruptor_psionic_keys_use_set_enabled(1);
    std::array<int, 2 * kPickRows> keys{};
    keys[kWeapons + 2] = SDL_SCANCODE_Z;
    disruptor_pick_keys_set(keys.data(), static_cast<int>(keys.size()));
    for (int power = 0; power < kPsionics; ++power)
        psx_write_byte(kPsionicOwnershipBase + static_cast<uint32_t>(power) * 4u, 1u);
    psx_write_byte(kCurrentPsionicAddress, 0u);
    psx_write_byte(kHeldPsionicAddress, 1u);
    psx_write_byte(kPsionicHandAddress, 1u);
    g_keys[SDL_SCANCODE_Z] = 1;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_Z] = 0;
    expect(g_mouse.pending_psionic.id == 2 && !g_mouse.pending_psionic.scroll && g_mouse.using_power == 2,
           "a power key waits through the current animation and keeps its activation intention");
    scroll_item(-5.0f, 1);
    mouse_aim_frame();
    expect(g_mouse.pending_psionic.id == 2 && !g_mouse.pending_psionic.scroll && g_mouse.using_power == 2,
           "a full psionic wheel turn keeps the pending key and its use intention");
    disruptor_mouse_wheel_switching_set_enabled(0);
    psx_write_byte(kHeldPsionicAddress, 0u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 2u && g_mouse.using_power == 2,
           "only the pending keyboard selection survives disabling wheel switching");
}

void test_mouse_wheel_psionics() {
    prepare_scroll_input();
    disruptor_psionic_keys_use_set_enabled(1);
    psx_write_byte(kCurrentPsionicAddress, kNoPsionic);
    psx_write_byte(kPsionicOwnershipBase + 4u, 1u);
    psx_write_byte(kPsionicOwnershipBase + 16u, 1u);
    scroll_item(-1.0f, 0);
    scroll_item(-1.0f, 1);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 2u && psx_read_byte(kCurrentPsionicAddress) == kNoPsionic && g_notes == 1,
           "two categories still write only one selection per recorded frame");
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 1u && g_notes == 2 && g_psionic_list_shows == 1 &&
               (g_pad_buttons & kPadSquare) != 0,
           "Shift scroll selects the owned power without activating it, even with automatic psionic keys enabled");
    psx_write_byte(kHeldPsionicAddress, 0u);
    scroll_item(-1.0f, 1);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 1u, "a power changing pictures retains the wheel request");
    psx_write_byte(kHeldPsionicAddress, 1u);
    psx_write_byte(kPsionicHandAddress, 1u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 4u && (g_pad_buttons & kPadSquare) != 0, "the requested power equips when ready");
    psx_write_byte(kCurrentPsionicAddress, kTeraBlast);
    psx_write_byte(kHeldPsionicAddress, kTeraBlast);
    scroll_item(-1.0f, 1);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 1u, "TeraBlast cycles as the Blast inventory slot");

    prepare_scroll_input();
    psx_write_byte(kCurrentPsionicAddress, kNoPsionic);
    scroll_item(-1.0f, 1);
    mouse_aim_frame();
    expect(g_notes == 0 && psx_read_byte(kCurrentWeaponAddress) == 1u, "Shift scroll with no powers never falls back to weapons");
}

void test_mouse_wheel_guards() {
    for (int guard = 0; guard < 10; ++guard) {
        prepare_scroll_input();
        switch (guard) {
        case 0: g_mouse.captured = false; break;
        case 1: g_mouse.gameplay_drawn = false; break;
        case 2: g_mouse.replaying = true; break;
        case 3: g_mouse.wheel_open = true; break;
        case 4: g_netplay_active = 1; break;
        case 5: g_window_flags = 0; break;
        case 6: g_host_ui_captured = 1; break;
        case 7: g_front_end = 1; break;
        case 8: psx_write_byte(kSceneModeAddress, 2u); break;
        case 9: psx_write_byte(kTestGameModeAddress, kDemoMode); break;
        }
        expect(scroll_item(-1.0f, 0) == 0 && !scroll_requested(), "non-gameplay scroll is not queued");
    }
    prepare_scroll_input();
    expect(!scroll_item(std::numeric_limits<float>::infinity(), 0) &&
               !scroll_item(std::numeric_limits<float>::quiet_NaN(), 1) &&
               !scroll_item(0.0f, 0), "invalid or horizontal-only scroll is ignored");
    scroll_item(-1.0f, 0);
    disruptor_mouse_wheel_cancel();
    mouse_aim_frame();
    expect(g_notes == 0, "a focus boundary discards buffered input before the next frame");
    scroll_item(-1.0f, 0);
    g_host_ui_captured = 1;
    mouse_aim_frame();
    g_host_ui_captured = 0;
    mouse_aim_frame();
    expect(g_notes == 0, "opening and closing settings cannot apply a stale scroll");
    scroll_item(-1.0f, 0);
    disruptor_weapon_keys_state_loaded();
    mouse_aim_frame();
    expect(g_notes == 0, "restoring a saved state discards queued scroll");
    scroll_item(-0.5f, 0);
    psx_write_byte(kSceneModeAddress, 2u);
    mouse_aim_frame();
    expect(!scroll_requested(), "the menu loses the partial scroll immediately");
    psx_write_byte(kSceneModeAddress, 0u);
    mouse_aim_frame();
    expect(scroll_item(-0.5f, 0) == 1, "scroll resumes in the captured game");
    mouse_aim_frame();
    expect(g_notes == 0, "fractional scroll cannot survive a menu transition");
}

void test_demo_leaves_the_camera() {
    reset_state();
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.vertical_look_enabled = true;
    g_mouse.high_precision_camera = true;
    g_mouse.captured = true;
    g_mouse.configured = true;
    g_mouse.horizontal_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    psx_write_byte(kTestYawAddress, 100);
    psx_write_byte(kSceneModeAddress, 0u);
    g_relative_x = 13.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 99 && g_mouse.fractional_yaw != 0.0, "in play the mouse turns, a part step kept");
    psx_write_byte(kTestGameModeAddress, 3u);
    g_relative_x = 25.0f;
    g_relative_y = 25.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 99, "the mouse does not turn a demo's camera");
    expect_close(g_relative_x, 0.0, "and its motion is dropped");
    expect_close(g_mouse.vertical_pitch, 0.0, "nor does it tilt the camera");
    mouse_aim_frame();
    expect_close(g_camera_yaw_residual, 0.0, "a demo is drawn without the player's part step");
    psx_write_byte(kTestGameModeAddress, 1u);
    ++g_live_frames;
    mouse_aim_frame();
    g_relative_x = 25.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 97, "the campaign's mode turns again");

    prepare_weapon_input();
    psx_write_byte(kTestGameModeAddress, 3u);
    psx_write_byte(kCurrentWeaponAddress, 6u);
    g_keys[SDL_SCANCODE_1] = 1;
    const std::vector<Uint8> before(g_ram.begin(), g_ram.end());
    mouse_aim_frame();
    expect(std::equal(g_ram.begin(), g_ram.end(), before.begin()) && g_notes == 0 && g_list_shows == 0,
           "a number key picks no weapon in a demo");
    g_keys[SDL_SCANCODE_1] = 0;
    g_mouse.captured = true;
    g_buttons = SDL_BUTTON_LMASK;
    mouse_aim_frame();
    expect((g_pad_buttons & kPadCross) == 0, "a click is the pad's button still, which ends a demo as the game does");
    g_buttons = 0;
    psx_write_byte(kTestGameModeAddress, 0u);
}

void test_weapon_selection_guards() {
    for (int guard = 0; guard < 9; ++guard) {
        prepare_weapon_input();
        psx_write_byte(kCurrentWeaponAddress, 6u);
        switch (guard) {
        case 0: psx_write_byte(kWeaponOwnershipBase, 0u); break;
        case 1: psx_write_byte(kWeaponOwnershipBase, 2u); break;
        case 2: psx_write_byte(kCurrentWeaponAddress, 10u); break;
        case 3: g_vertical_input_allowed = 0; break;
        case 4: g_netplay_active = 1; break;
        case 5: psx_write_byte(kSceneModeAddress, 1u); break;
        case 6: psx_write_byte(kSceneModeAddress, 2u); break;
        case 7: psx_write_byte(kSceneModeAddress, 3u); break;
        case 8: g_window_flags = 0; break;
        }
        g_keys[SDL_SCANCODE_1] = 1;
        const std::vector<Uint8> before(g_ram.begin(), g_ram.end());
        mouse_aim_frame();
        expect(std::equal(g_ram.begin(), g_ram.end(), before.begin()) && g_notes == 0 && g_list_shows == 0,
               "unowned weapons, invalid state, menus, netplay and lost focus block selection and the list");
    }

    prepare_weapon_input();
    psx_write_byte(kCurrentWeaponAddress, 1u);
    g_keys[SDL_SCANCODE_2] = 1;
    mouse_aim_frame();
    expect(g_notes == 0 && g_list_shows == 0, "selecting the equipped weapon changes nothing and shows no list");

    prepare_weapon_input();
    psx_write_byte(kCurrentWeaponAddress, 0u);
    g_chosen_weapon = -1;
    g_keys[SDL_SCANCODE_1] = 1;
    mouse_aim_frame();
    expect(g_chosen_weapon == 0 && g_notes == 1 && g_noted_at == kCurrentWeaponAddress && g_noted == 0 && g_list_shows == 0,
           "the baton already in hand still takes the player's choice, a capsule records it, no list shows");

    prepare_weapon_input();
    psx_write_byte(kCurrentWeaponAddress, 1u);
    psx_write_byte(kTestHeldWeaponAddress, 0u);
    g_keys[SDL_SCANCODE_3] = 1;
    mouse_aim_frame();
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u && g_notes == 0 && g_list_shows == 2,
           "a pick while the game still changes weapons waits, with the list shown");
    g_keys[SDL_SCANCODE_3] = 0;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_4] = 1;
    mouse_aim_frame();
    psx_write_byte(kTestHeldWeaponAddress, 1u);
    g_chosen_weapon = -1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 3u && g_notes == 1 && g_noted == 3u && g_chosen_weapon == 3,
           "once the change is done the last pick is made, recorded and told");
    mouse_aim_frame();
    expect(g_notes == 1, "and only once");

    prepare_weapon_input();
    psx_write_byte(kCurrentWeaponAddress, 1u);
    psx_write_byte(kTestHeldWeaponAddress, 0u);
    g_keys[SDL_SCANCODE_3] = 1;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_3] = 0;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_2] = 1;
    mouse_aim_frame();
    psx_write_byte(kTestHeldWeaponAddress, 1u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u && g_notes == 0, "picking the weapon the change goes to drops a waiting pick");

    prepare_weapon_input();
    psx_write_byte(kCurrentWeaponAddress, 1u);
    psx_write_byte(kTestHeldWeaponAddress, 0u);
    g_keys[SDL_SCANCODE_3] = 1;
    mouse_aim_frame();
    disruptor_weapon_keys_state_loaded();
    psx_write_byte(kTestHeldWeaponAddress, 1u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u && g_notes == 0, "a loaded state forgets a waiting pick");

    prepare_weapon_input();
    psx_write_byte(kCurrentWeaponAddress, 1u);
    psx_write_byte(kTestHeldWeaponAddress, 0u);
    g_keys[SDL_SCANCODE_3] = 1;
    mouse_aim_frame();
    g_mouse.number_keys_enabled = false;
    mouse_aim_frame();
    g_mouse.number_keys_enabled = true;
    psx_write_byte(kTestHeldWeaponAddress, 1u);
    g_chosen_weapon = -1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u && g_notes == 0 && g_chosen_weapon == -1,
           "switching number keys off forgets a waiting pick");

    prepare_weapon_input();
    psx_write_byte(kCurrentWeaponAddress, 0u);
    psx_write_byte(kTestHeldWeaponAddress, 1u);
    g_keys[SDL_SCANCODE_3] = 1;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_3] = 0;
    mouse_aim_frame();
    g_chosen_weapon = -1;
    g_keys[SDL_SCANCODE_1] = 1;
    mouse_aim_frame();
    expect(g_chosen_weapon == 0 && g_notes == 1 && g_noted == 0u,
           "the baton a change goes to takes the player's choice at once");
    psx_write_byte(kTestHeldWeaponAddress, 0u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 0u && g_notes == 1, "and drops the pick that waited");

    prepare_weapon_input();
    g_bound[SDL_SCANCODE_3] = true;
    g_keys[SDL_SCANCODE_3] = 1;
    mouse_aim_frame();
    expect(g_notes == 0, "a number key bound to an action keeps only that action");
    g_keys[SDL_SCANCODE_KP_3] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 2u, "the keypad's free 3 still picks the 18mm Auto");

    prepare_weapon_input();
    g_mouse.number_keys_enabled = false;
    g_keys[SDL_SCANCODE_2] = 1;
    mouse_aim_frame();
    expect(g_notes == 0 && g_list_shows == 0, "number keys pick nothing and show nothing while their setting is off");
    disruptor_number_keys_set_enabled(1);
    mouse_aim_frame();
    expect(g_notes == 0, "a number held while the setting comes on does not pick");
    g_keys[SDL_SCANCODE_2] = 0;
    mouse_aim_frame();
    g_mouse.modern_controls_enabled = false;
    g_keys[SDL_SCANCODE_2] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u, "number keys pick in the Classic scheme too");

    prepare_weapon_input();
    g_mouse.number_keys_enabled = false;
    g_mouse.mouse_aim_enabled = g_mouse.vertical_look_enabled = g_mouse.modern_controls_enabled = false;
    g_mouse.high_precision_camera = false;
    g_mouse.enabled = false;
    disruptor_number_keys_set_enabled(1);
    g_keys[SDL_SCANCODE_3] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 2u, "number keys pick with every mouse option off too");
}

void test_empty_handed_missions() {
    constexpr std::uint32_t kLevel = 0x80071518u;
    for (const std::uint8_t level : {6, 12}) {
        for (const unsigned key : {SDL_SCANCODE_1, SDL_SCANCODE_2}) {
            prepare_weapon_input();
            psx_write_byte(kLevel, level);
            psx_write_byte(kTestHeldWeaponAddress, 0xFFu);
            g_keys[key] = 1;
            const std::vector<Uint8> before(g_ram.begin(), g_ram.end());
            mouse_aim_frame();
            expect(std::equal(g_ram.begin(), g_ram.end(), before.begin()) && g_notes == 0 && g_list_shows == 0,
                   "on missions 6 and 11 no key draws the baton or a gun from empty hands");
        }
        prepare_weapon_input();
        psx_write_byte(kLevel, level);
        psx_write_byte(kCurrentWeaponAddress, 3u);
        psx_write_byte(kTestHeldWeaponAddress, 3u);
        g_keys[SDL_SCANCODE_1] = 1;
        mouse_aim_frame();
        expect(psx_read_byte(kCurrentWeaponAddress) == 3u && g_notes == 0, "nor the baton once a gun is in hand");
        g_keys[SDL_SCANCODE_1] = 0;
        g_keys[SDL_SCANCODE_2] = 1;
        mouse_aim_frame();
        expect(psx_read_byte(kCurrentWeaponAddress) == 1u && g_notes == 1, "while a gun still picks a gun");
    }
    prepare_weapon_input();
    psx_write_byte(kLevel, 14u);
    g_keys[SDL_SCANCODE_1] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 0u && g_notes == 1, "mission 12's empty start still takes the baton");
}

void test_weapon_key_edges_through_menus() {
    prepare_weapon_input();
    g_host_ui_captured = 1;
    g_keys[SDL_SCANCODE_2] = 1;
    mouse_aim_frame();
    expect(g_notes == 0, "settings consume weapon keys");
    g_host_ui_captured = 0;
    mouse_aim_frame();
    expect(g_notes == 0, "a number held while closing settings cannot select");
    g_keys[SDL_SCANCODE_2] = 0;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_2] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u, "a fresh press after closing settings selects the pistol");
    psx_write_byte(kCurrentWeaponAddress, 6u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 6u,
           "holding a shortcut leaves subsequent native weapon changes alone");

    prepare_weapon_input();
    g_keys[SDL_SCANCODE_2] = 1;
    g_typed_with[SDL_SCANCODE_2] = true;
    mouse_aim_frame();
    expect(g_notes == 0, "a number typed into a save name cannot select a weapon");
    g_typed_with[SDL_SCANCODE_2] = false;
    mouse_aim_frame();
    expect(g_notes == 0, "a typing key still held when the name screen closes remains inert");

    prepare_weapon_input();
    g_window_flags = 0;
    g_keys[SDL_SCANCODE_KP_2] = 1;
    mouse_aim_frame();
    g_window_flags = SDL_WINDOW_INPUT_FOCUS;
    mouse_aim_frame();
    expect(g_notes == 0, "focus returning cannot turn a held keypad key into a selection");
}

void test_weapon_keys_follow_their_option() {
    prepare_weapon_input();
    disruptor_number_keys_set_enabled(0);
    g_keys[SDL_SCANCODE_2] = 1;
    mouse_aim_frame();
    expect(g_notes == 0, "with their option off the number keys leave digits alone");
    disruptor_number_keys_set_enabled(1);
    mouse_aim_frame();
    expect(g_notes == 0, "turning the option on while a number is held does not select");
    g_keys[SDL_SCANCODE_2] = 0;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_2] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u,
           "the option on, a fresh press selects");
}

void test_weapon_selection_with_mouse_aim() {
    prepare_weapon_input();
    g_mouse.mouse_aim_enabled = g_mouse.captured = true;
    g_relative_mode = true;
    psx_write_byte(kTestYawAddress, 100u);
    g_relative_x = 25.0f;
    g_keys[SDL_SCANCODE_2] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 1u && psx_read_byte(kTestYawAddress) == 98u && g_notes == 2,
           "selecting a weapon and aiming in the same frame apply and record both writes");
}

void test_wheel_consumes_camera_and_keyboard_input() {
    prepare_weapon_input();
    g_mouse.mouse_aim_enabled = g_mouse.captured = true;
    g_relative_mode = true;
    psx_write_byte(kTestYawAddress, 100u);
    g_relative_x = 25.0f;
    g_keys[SDL_SCANCODE_2] = g_keys[SDL_SCANCODE_W] = g_keys[SDL_SCANCODE_ESCAPE] = 1;
    g_wheel_consuming = true;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 100u && g_pad_buttons == 0xFFFFu && g_notes == 0,
           "wheel input cannot turn the camera, move the player or select by a held number key");
    g_wheel_consuming = false;
    mouse_aim_frame();
    expect(g_mouse.captured && g_notes == 0,
           "closing a wheel leaves Escape and number keys already held inert until their next press");
}

void test_high_precision_camera_residual() {
    reset_state();
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.high_precision_camera = true;
    g_mouse.configured = true;
    g_mouse.horizontal_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    psx_write_byte(kTestYawAddress, 100);

    mouse_aim_frame();
    expect_close(g_camera_yaw_residual, 0.0,
                 "capture starts with zero presentation residual");

    g_relative_x = 6.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 100,
           "sub-step high-precision motion leaves retail yaw unchanged");
    expect_close(g_camera_yaw_residual, 0.0,
                 "the remainder reaches the presentation camera a frame after the yaw it belongs to is written");

    g_relative_x = 7.0f;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 99,
           "crossing the byte boundary still advances retail yaw");
    expect_close(g_camera_yaw_residual, -0.48,
                 "the frame that still shows the old yaw keeps its own remainder");
    mouse_aim_frame();
    expect_close(g_camera_yaw_residual, -0.04,
                 "presentation residual is continuous across byte boundary");
    expect_close(g_noted_residual, -0.04, "a capsule keeps the remainder the picture is turned by");
    g_replay_gives = true;
    g_replayed_residual = 0.31;
    mouse_aim_frame();
    expect_close(g_camera_yaw_residual, 0.31, "a capsule's replay turns the picture by its recording's remainder");
    expect_close(g_noted_residual, 0.31, "and a recording made inside the replay keeps that one");
    g_replay_gives = false;

    g_buttons = SDL_BUTTON_MMASK;
    mouse_aim_frame();
    expect(!g_mouse.captured, "high-precision test releases capture");
    expect_close(g_camera_yaw_residual, 0.0,
                 "release restores the exact retail presentation camera");
}

void test_selection_lists_hold_camera_yaw() {
    reset_state();
    g_mouse.enabled = g_mouse.mouse_aim_enabled = g_mouse.high_precision_camera = g_mouse.configured = true;
    g_mouse.vertical_look_enabled = true;
    g_mouse.horizontal_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    psx_write_byte(kTestYawAddress, 100u);
    mouse_aim_frame();
    g_relative_x = -5.0f;
    mouse_aim_frame();
    mouse_aim_frame();
    expect_close(g_camera_yaw_residual, 0.4, "the Dream recording's stationary camera has a fractional yaw");

    for (const uint8_t scene : {disruptor::weapon_list::kWeaponList, disruptor::weapon_list::kPsionicList}) {
        psx_write_byte(kSceneModeAddress, scene);
        for (int frame = 0; frame < 3; ++frame) {
            g_relative_x = g_relative_y = 25.0f;
            mouse_aim_frame();
            expect_close(g_camera_yaw_residual, 0.4, "a selection list preserves the stationary view");
            expect(psx_read_byte(kTestYawAddress) == 100u, "a selection list consumes no yaw input");
            expect_close(g_mouse.vertical_pitch, 0.0, "a selection list consumes no mouse pitch input");
        }
        psx_write_byte(kSceneModeAddress, 0u);
        mouse_aim_frame();
        expect_close(g_camera_yaw_residual, 0.4, "closing a selection list does not shift the picture");
        expect(psx_read_byte(kTestYawAddress) == 100u, "discarded menu motion cannot turn the returning camera");
    }

    psx_write_byte(kSceneModeAddress, disruptor::weapon_list::kPsionicList);
    g_vertical_input_allowed = 0;
    mouse_aim_frame();
    expect_close(g_camera_yaw_residual, 0.0, "a list without a live player keeps the retail camera");
    g_vertical_input_allowed = 1;
    g_front_end = 1;
    mouse_aim_frame();
    expect_close(g_camera_yaw_residual, 0.0, "the front end cannot retain the game's yaw remainder");
    g_front_end = 0;
    mouse_aim_frame();
    expect_close(g_camera_yaw_residual, 0.0, "a stale list cannot restore the view before gameplay is drawn");
}

void expect_pressed(std::uint16_t mask, const char *message) {
    expect((g_pad_buttons & mask) == 0, message);
}

void expect_released(std::uint16_t mask, const char *message) {
    expect((g_pad_buttons & mask) == mask, message);
}

void test_modern_keyboard_mapping_and_merge() {
    reset_state();
    g_mouse.modern_controls_enabled = true;

    /* keybinds.ini, read by the runtime's own sampler, holds the keys: the scheme adds none of them. */
    g_pad_buttons = static_cast<std::uint16_t>(0xFFFFu & ~kPadSelect);
    for (const int key : {SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_SPACE,
                          SDL_SCANCODE_E, SDL_SCANCODE_F, SDL_SCANCODE_Q, SDL_SCANCODE_R, SDL_SCANCODE_P,
                          SDL_SCANCODE_RETURN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_TAB})
        g_keys[static_cast<std::size_t>(key)] = 1;
    apply_modern_controls(g_keys.data(), 0);
    expect_pressed(kPadSelect, "existing sampled controller action is preserved");
    expect(g_pad_buttons == static_cast<std::uint16_t>(0xFFFFu & ~kPadSelect),
           "the scheme presses no button for a key keybinds.ini may have moved");

    reset_state();
    g_mouse.modern_controls_enabled = true;
    g_keys[SDL_SCANCODE_UP] = 1;
    g_keys[SDL_SCANCODE_DOWN] = 1;
    apply_modern_controls(g_keys.data(), 0);
    expect_pressed(kPadUp, "the Up arrow also walks forward while it is bound to nothing");
    expect_pressed(kPadDown, "the Down arrow also walks back while it is bound to nothing");

    reset_state();
    g_mouse.modern_controls_enabled = true;
    g_bound[SDL_SCANCODE_UP] = true;
    g_keys[SDL_SCANCODE_UP] = 1;
    g_keys[SDL_SCANCODE_DOWN] = 1;
    apply_modern_controls(g_keys.data(), 0);
    expect_released(kPadUp, "an arrow the player bound does only what keybinds.ini says");
    expect_pressed(kPadDown, "the other arrow still walks");

    reset_state();
    g_mouse.modern_controls_enabled = g_mouse.number_keys_enabled = true;
    g_mouse.pick_keys[3] = SDL_SCANCODE_UP;
    g_keys[SDL_SCANCODE_UP] = 1;
    g_keys[SDL_SCANCODE_DOWN] = 1;
    apply_modern_controls(g_keys.data(), 0);
    expect_released(kPadUp, "an arrow a weapon has does not walk");
    expect_pressed(kPadDown, "while the other arrow still does");
    psx_write_byte(kSceneModeAddress, 4u);
    apply_modern_controls(g_keys.data(), 0);
    expect_pressed(kPadUp, "in the pause, where no weapon is picked, the arrow keeps its input");
    psx_write_byte(kSceneModeAddress, 0u);
    g_mouse.number_keys_enabled = false;
    apply_modern_controls(g_keys.data(), 0);
    expect_pressed(kPadUp, "with weapon keys off the arrow walks again");

    reset_state();
    g_mouse.modern_controls_enabled = true;
    g_typed_with[SDL_SCANCODE_DOWN] = true;
    g_keys[SDL_SCANCODE_DOWN] = 1;
    g_keys[SDL_SCANCODE_UP] = 1;
    apply_modern_controls(g_keys.data(), 0);
    expect_released(kPadDown, "a key a name is being typed with is no button");
    expect_pressed(kPadUp, "the keys beside it still are");
    expect(g_keys[SDL_SCANCODE_DOWN] == 1, "the keyboard's own state is left as it was");

    reset_state();
    g_keys[SDL_SCANCODE_UP] = 1;
    apply_modern_controls(g_keys.data(), 0);
    expect_released(kPadUp, "the classic scheme adds nothing");
}

void test_modern_mouse_buttons_require_capture() {
    reset_state();
    g_mouse.modern_controls_enabled = true;
    const std::uint32_t actions = SDL_BUTTON_LMASK | SDL_BUTTON_RMASK |
                                  SDL_BUTTON_X1MASK | SDL_BUTTON_X2MASK;

    apply_modern_controls(g_keys.data(), actions);
    expect_released(kPadCross | kPadSquare | kPadL1 | kPadR1,
                    "desktop mouse clicks do not reach the game while released");

    g_mouse.captured = true;
    apply_modern_controls(g_keys.data(), actions);
    expect_pressed(kPadCross, "left mouse maps to fire");
    expect_pressed(kPadSquare, "right mouse maps to psionic attack");
    expect_pressed(kPadL1, "mouse X1 maps to weapon selection");
    expect_pressed(kPadR1, "mouse X2 maps to psionic selection");
}

void test_second_keys_in_either_scheme() {
    reset_state();
    const auto field = [](std::string_view name) { return static_cast<int>(*disruptor::settings::key_field(name)); };
    disruptor::settings::SecondCodes modern{}, classic{};
    modern[static_cast<size_t>(field("cross"))] = -3;
    modern[static_cast<size_t>(field("square"))] = SDL_SCANCODE_Z;
    classic[static_cast<size_t>(field("up"))] = SDL_SCANCODE_KP_8;
    disruptor_second_keys_set(modern.data(), classic.data(), static_cast<int>(modern.size()));

    g_keys[SDL_SCANCODE_KP_8] = 1;
    apply_modern_controls(g_keys.data(), 0);
    expect_pressed(kPadUp, "a classic second key presses its action");
    expect(disruptor_second_key_bound(SDL_SCANCODE_KP_8) == 1 && disruptor_second_key_bound(SDL_SCANCODE_Z) == 0,
           "a second key is bound under its own scheme only");

    g_pad_buttons = 0xFFFFu;
    g_keys.fill(0);
    g_mouse.modern_controls_enabled = true;
    apply_modern_controls(g_keys.data(), SDL_BUTTON_RMASK);
    expect_released(kPadCross | kPadSquare, "a second mouse button waits for the game to hold the mouse");
    g_mouse.captured = true;
    apply_modern_controls(g_keys.data(), SDL_BUTTON_RMASK | SDL_BUTTON_LMASK | SDL_BUTTON_X1MASK);
    expect_pressed(kPadCross, "the right button fires once it is fire's second key");
    expect_released(kPadSquare | kPadL1, "and the buttons no action has press nothing");
    g_pad_buttons = 0xFFFFu;
    g_keys[SDL_SCANCODE_Z] = 1;
    apply_modern_controls(g_keys.data(), 0);
    expect_pressed(kPadSquare, "a modern second key presses its action");
    expect(disruptor_second_key_held(field("cross"), g_keys.data(), static_cast<int>(g_keys.size()), SDL_BUTTON_RMASK) == 1 &&
               disruptor_second_key_held(field("l1"), g_keys.data(), static_cast<int>(g_keys.size()), SDL_BUTTON_X1MASK) == 0,
           "the wheels ask the same second keys");

    disruptor_second_keys_set(nullptr, nullptr, 0);
    g_pad_buttons = 0xFFFFu;
    g_keys.fill(0);
    apply_modern_controls(g_keys.data(), SDL_BUTTON_X1MASK);
    expect_pressed(kPadL1, "no list brings the modern mouse buttons back");
}

void test_the_click_that_takes_the_mouse_is_no_shot() {
    reset_state();
    g_mouse.enabled = true;
    g_mouse.modern_controls_enabled = true;
    g_mouse.configured = true;
    g_mouse.log = std::tmpfile();
    const auto frame = [](std::uint32_t buttons, bool escape = false, SDL_WindowFlags flags = SDL_WINDOW_INPUT_FOCUS) {
        g_pad_buttons = 0xFFFFu;
        g_window_flags = flags;
        g_buttons = buttons;
        g_keys[SDL_SCANCODE_ESCAPE] = escape ? 1 : 0;
        mouse_aim_frame();
    };

    frame(0);
    expect(g_mouse.captured, "modern controls alone hold the mouse");
    frame(SDL_BUTTON_LMASK);
    expect_pressed(kPadCross, "a left click of a held mouse fires");
    frame(0, true);
    frame(0);
    expect(!g_mouse.captured, "Escape lets the mouse go");
    frame(SDL_BUTTON_LMASK);
    expect(g_mouse.captured, "a left click takes it back");
    expect_released(kPadCross, "and that click does not fire");
    frame(SDL_BUTTON_LMASK);
    expect_released(kPadCross, "nor while the button stays down");
    frame(0);
    frame(SDL_BUTTON_LMASK);
    expect_pressed(kPadCross, "the next click fires");
    frame(0);

    frame(0, false, 0);
    expect(!g_mouse.captured, "the mouse is free without focus");
    frame(SDL_BUTTON_LMASK);
    expect(g_mouse.captured, "the click that brings focus back takes the mouse with it");
    expect_released(kPadCross, "and is no shot either");
    frame(0);

    g_buttons = SDL_BUTTON_LMASK;
    (void)disruptor_mouse_set_captured(0);
    (void)disruptor_mouse_set_captured(1);
    frame(SDL_BUTTON_LMASK);
    expect(g_mouse.captured, "a menu that closes hands the mouse back");
    expect_released(kPadCross, "and the click that closed it is no shot");
    frame(0);
    frame(SDL_BUTTON_LMASK);
    expect_pressed(kPadCross, "the click after it fires");
    frame(0);

    g_mouse.modern_controls_enabled = false;
    refresh_live_control_state("test-off");
    expect(!g_mouse.captured && !g_relative_mode, "switching every mouse feature off frees the mouse");
    frame(0);
    frame(SDL_BUTTON_LMASK);
    frame(0);
    expect(!g_mouse.captured && !g_relative_mode, "with every mouse feature off nothing takes the mouse, a click neither");
    g_mouse.high_precision_camera = true;
    refresh_live_control_state("test-camera-alone");
    frame(0);
    frame(0);
    expect(!g_mouse.captured && !g_relative_mode, "smooth turning alone, with nothing to turn by, takes no mouse");
    g_mouse.modern_controls_enabled = true;
    refresh_live_control_state("test-on");
    frame(0);
    expect(g_mouse.captured && g_relative_mode, "and switching a feature on again takes it, with no click");
}

void test_rebound_weapon_keys() {
    prepare_weapon_input();
    std::array<int, 30> keys{};
    keys[2] = SDL_SCANCODE_Z;             // the 18mm Auto's first key
    keys[15 + 4] = SDL_SCANCODE_KP_PLUS;  // the Phase Repeater's second
    disruptor_pick_keys_set(keys.data(), static_cast<int>(keys.size()));
    g_keys[SDL_SCANCODE_1] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 0xFFu && g_notes == 0, "a number no weapon has picks nothing");
    g_keys[SDL_SCANCODE_1] = 0;
    g_keys[SDL_SCANCODE_Z] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 2u, "a key set for a weapon picks it");
    g_keys[SDL_SCANCODE_Z] = 0;
    psx_write_byte(kHeldWeaponAddress, 2u);
    g_keys[SDL_SCANCODE_KP_PLUS] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 4u, "and so does its second key");
    g_keys[SDL_SCANCODE_KP_PLUS] = 0;
    psx_write_byte(kHeldWeaponAddress, 4u);
    g_keys[SDL_SCANCODE_LALT] = 1;
    g_keys[SDL_SCANCODE_Z] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 4u, "with Alt held no key picks a weapon");
    g_keys[SDL_SCANCODE_LALT] = 0;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 4u, "nor the key held while Alt is let go");
    g_keys[SDL_SCANCODE_Z] = 0;
    disruptor_pick_keys_set(nullptr, 0);
    g_keys[SDL_SCANCODE_KP_6] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 5u, "no table gives the number row and the keypad back");
}

void test_psionic_keys() {
    prepare_weapon_input();
    g_psionic_list_shows = 0;
    std::array<int, 30> keys{};
    keys[10 + 2] = SDL_SCANCODE_Z;            // Heal's first key
    keys[15 + 10 + 4] = SDL_SCANCODE_KP_PLUS; // Blast's second
    keys[10 + 1] = SDL_SCANCODE_W;            // Drain's first, not owned
    disruptor_pick_keys_set(keys.data(), static_cast<int>(keys.size()));
    psx_write_byte(kCurrentPsionicAddress, 0u);
    psx_write_byte(kHeldPsionicAddress, 0u);
    psx_write_byte(kPsionicHandAddress, 1u);
    for (const unsigned power : {0u, 2u, 4u}) psx_write_byte(kPsionicOwnershipBase + power * 4u, 1u);
    g_keys[SDL_SCANCODE_W] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 0u && g_psionic_list_shows == 0 && g_notes == 0,
           "a power the player lacks is not picked");
    g_keys[SDL_SCANCODE_W] = 0;
    g_keys[SDL_SCANCODE_Z] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 2u && g_noted_at == kCurrentPsionicAddress && g_noted == 2u &&
               g_psionic_list_shows == 1 && g_list_shows == 0,
           "a power's key picks it, a capsule records it and the psionics list shows");
    g_keys[SDL_SCANCODE_Z] = 0;
    g_keys[SDL_SCANCODE_KP_PLUS] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 2u && g_psionic_list_shows == 2,
           "while the power changes a pick waits, with the list shown");
    g_keys[SDL_SCANCODE_KP_PLUS] = 0;
    psx_write_byte(kHeldPsionicAddress, 2u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 4u, "and is made once the change is done");
    psx_write_byte(kHeldPsionicAddress, 5u);
    const int notes = g_notes, shows = g_psionic_list_shows;
    g_keys[SDL_SCANCODE_KP_PLUS] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 4u && g_notes == notes && g_psionic_list_shows == shows,
           "Blast held as TeraBlast is Blast, and the power in hand shows no list");
    g_keys[SDL_SCANCODE_KP_PLUS] = 0;
    psx_write_byte(kHeldPsionicAddress, 4u);
    psx_write_byte(kPsionicHandAddress, 0u);
    g_keys[SDL_SCANCODE_Z] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 4u, "while a power's pictures load a pick waits");
    g_keys[SDL_SCANCODE_Z] = 0;
    g_window_flags = 0;
    mouse_aim_frame();
    g_window_flags = SDL_WINDOW_INPUT_FOCUS;
    psx_write_byte(kPsionicHandAddress, 1u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 4u, "a waiting power is forgotten when focus goes");
    psx_write_byte(kSceneModeAddress, 3u);
    g_keys[SDL_SCANCODE_Z] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentPsionicAddress) == 4u, "in the game's own lists no power is picked");
}

void test_psionic_use() {
    prepare_weapon_input();
    expect(disruptor_psionic_keys_use_enabled() == 0, "a power's key only picks it at first");
    disruptor_psionic_keys_use_set_enabled(1);
    std::array<int, 30> keys{};
    keys[10 + 0] = SDL_SCANCODE_Z;  // Shock's first key
    keys[10 + 2] = SDL_SCANCODE_W;  // Heal's first
    disruptor_pick_keys_set(keys.data(), static_cast<int>(keys.size()));
    for (const unsigned power : {0u, 2u}) psx_write_byte(kPsionicOwnershipBase + power * 4u, 1u);
    psx_write_byte(kCurrentPsionicAddress, 0u);
    psx_write_byte(kHeldPsionicAddress, 0u);
    psx_write_byte(kPsionicHandAddress, 1u);
    const auto used = [] {
        g_pad_buttons = 0xFFFFu;
        mouse_aim_frame();
        return (g_pad_buttons & kPadSquare) == 0;
    };
    g_keys[SDL_SCANCODE_Z] = 1;
    expect(used(), "the key of the power in hand uses it at once");
    expect(used() && used(), "and keeps using it while held");
    g_keys[SDL_SCANCODE_Z] = 0;
    expect(!used(), "a released key lets go once the power had its frames");
    keys[15 + 10 + 0] = SDL_SCANCODE_UP;  // Shock's second, an action's in another scheme
    disruptor_pick_keys_set(keys.data(), static_cast<int>(keys.size()));
    g_bound[SDL_SCANCODE_UP] = true;
    g_keys[SDL_SCANCODE_UP] = 1;
    used();
    g_keys[SDL_SCANCODE_Z] = 1;
    used();
    g_keys[SDL_SCANCODE_Z] = 0;
    used();
    used();
    expect(!used(), "a second key an action holds keeps no power in use");
    g_keys[SDL_SCANCODE_UP] = 0;
    g_bound[SDL_SCANCODE_UP] = false;

    g_keys[SDL_SCANCODE_W] = 1;
    expect(!used() && psx_read_byte(kCurrentPsionicAddress) == 2u, "a change starts with the old power left alone");
    g_keys[SDL_SCANCODE_W] = 0;
    psx_write_byte(kHeldPsionicAddress, 2u);
    psx_write_byte(kLoadKindAddress, 2u);
    psx_write_byte(kPsionicHandAddress, 0u);
    expect(used(), "once the game takes the change the power is used through its load");
    psx_write_byte(kLoadKindAddress, 0u);
    psx_write_byte(kPsionicHandAddress, 1u);
    expect(used() && used(), "a tap still has the power used on its first ready frames");
    expect(!used(), "and then lets go");

    psx_write_byte(kCurrentPsionicAddress, 0u);
    psx_write_byte(kHeldPsionicAddress, 0u);
    psx_write_byte(kPsionicHandAddress, 0u);
    g_keys[SDL_SCANCODE_W] = 1;
    used();
    g_keys[SDL_SCANCODE_W] = 0;
    for (int frame = 0; frame < kUsePatience + 1; ++frame) used();
    psx_write_byte(kPsionicHandAddress, 1u);
    used();
    psx_write_byte(kHeldPsionicAddress, 2u);
    expect(psx_read_byte(kCurrentPsionicAddress) == 2u && !used(), "a key that waited too long for its power uses nothing");

    g_keys[SDL_SCANCODE_W] = 1;
    used();
    psx_write_byte(kSceneModeAddress, 4u);
    expect(!used(), "the pause lets the power go");
    g_keys[SDL_SCANCODE_W] = 0;
    psx_write_byte(kSceneModeAddress, 0u);
    used();
    disruptor_psionic_keys_use_set_enabled(0);
    g_keys[SDL_SCANCODE_W] = 1;
    expect(!used() && disruptor_psionic_keys_use_enabled() == 0, "with the setting off a power's key only picks it");
}

void test_waiting_pick_forgotten() {
    prepare_weapon_input();
    psx_write_byte(kCurrentWeaponAddress, 3u);
    psx_write_byte(kHeldWeaponAddress, 6u);
    g_keys[SDL_SCANCODE_5] = 1;
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 3u && g_notes == 0, "a pick while the weapon changes waits");
    g_keys[SDL_SCANCODE_5] = 0;
    g_window_flags = 0;
    mouse_aim_frame();
    g_window_flags = SDL_WINDOW_INPUT_FOCUS;
    psx_write_byte(kHeldWeaponAddress, 3u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 3u && g_notes == 0, "a waiting pick is forgotten when focus goes");
    psx_write_byte(kHeldWeaponAddress, 6u);
    g_keys[SDL_SCANCODE_5] = 1;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_5] = 0;
    psx_write_byte(kSceneModeAddress, 4u);
    mouse_aim_frame();
    psx_write_byte(kSceneModeAddress, 0u);
    psx_write_byte(kHeldWeaponAddress, 3u);
    mouse_aim_frame();
    expect(psx_read_byte(kCurrentWeaponAddress) == 3u && g_notes == 0, "and when the game pauses or opens its own list");}

void test_live_settings_api() {
    reset_state();
    g_mouse.configured = true;

    expect(!disruptor_mouse_aim_enabled(),
           "mouse aim starts disabled in live settings test");
    expect(!disruptor_modern_controls_enabled(),
           "modern controls start disabled in live settings test");
    expect(!disruptor_mouse_set_captured(1),
           "capture is rejected while input features are disabled");

    disruptor_mouse_aim_set_enabled(1);
    expect(disruptor_mouse_aim_enabled() && g_mouse.enabled,
           "live mouse-aim enable wakes the dormant frame hook");
    expect(disruptor_mouse_set_captured(1) && g_relative_mode,
           "live API captures after mouse aim is enabled");

    expect_close(disruptor_mouse_set_horizontal_sensitivity(0.25), 0.25,
                 "live sensitivity accepts an in-range value");
    expect_close(disruptor_mouse_set_horizontal_sensitivity(99.0), 2.0,
                 "live sensitivity clamps to its safe maximum");
    expect_close(disruptor_mouse_set_horizontal_sensitivity(NAN), 2.0,
                 "live sensitivity rejects non-finite values");

    disruptor_mouse_set_vertical_look_enabled(1);
    expect(disruptor_mouse_vertical_look_enabled(),
           "live vertical-look enable is observable");
    expect(g_free_aim == 1 && !disruptor_mouse_auto_aim(), "vertical look without Auto-aim sends shots where the view looks");
    disruptor_mouse_set_auto_aim(1);
    expect(g_free_aim == 0 && disruptor_mouse_auto_aim(), "Auto-aim gives the shots back to the game's target");
    disruptor_mouse_set_auto_aim(0);
    disruptor_mouse_set_vertical_look_enabled(0);
    expect(g_free_aim == 0, "without vertical look the game aims as it always did");
    disruptor_mouse_set_vertical_look_enabled(1);
    disruptor_mouse_set_crosshair(1);
    expect(disruptor_mouse_crosshair() && !disruptor_mouse_crosshair_shown(), "a crosshair asked for waits for play to show");
    disruptor_mouse_set_crosshair(1);
    const int pitch_calls = g_vertical_pitch_calls;
    disruptor_mouse_set_vertical_pitch(5.0);
    expect(g_vertical_pitch_calls == pitch_calls + 1 && g_requested_vertical_pitch == 5.0,
           "a replayed pitch reaches the camera with vertical look on");
    disruptor_mouse_set_vertical_look_enabled(0);
    disruptor_mouse_set_vertical_pitch(7.0);
    expect(g_requested_vertical_pitch == 0.0, "and stays out of it with vertical look off");
    disruptor_mouse_set_vertical_look_enabled(1);
    expect_close(disruptor_mouse_set_vertical_sensitivity(0.25), 0.25,
                 "live vertical sensitivity accepts an in-range value");
    expect_close(disruptor_mouse_set_vertical_sensitivity(99.0), 2.0,
                 "live vertical sensitivity clamps to its safe maximum");
    expect_close(disruptor_mouse_set_vertical_sensitivity(NAN), 2.0,
                 "live vertical sensitivity rejects non-finite values");
    disruptor_mouse_set_invert_vertical(1);
    expect(disruptor_mouse_invert_vertical(),
           "live vertical inversion is observable");
    apply_mouse_y(-1.0);
    disruptor_mouse_recenter_vertical();
    expect_close(disruptor_mouse_vertical_pitch(), 0.0,
                 "live recenter clears requested vertical pitch");

    disruptor_mouse_set_invert_horizontal(1);
    expect(disruptor_mouse_invert_horizontal(),
           "live horizontal inversion is observable");
    disruptor_high_precision_camera_set_enabled(1);
    expect(disruptor_high_precision_camera_enabled(),
           "live high-precision camera is observable");

    g_mouse.fractional_yaw = 0.375;
    g_camera_yaw_residual = 0.375;
    disruptor_high_precision_camera_set_enabled(0);
    expect_close(g_mouse.fractional_yaw, 0.0,
                 "disabling high precision clears fractional yaw");
    expect_close(g_camera_yaw_residual, 0.0,
                 "disabling high precision clears presentation residual");

    disruptor_modern_controls_set_enabled(1);
    disruptor_mouse_set_vertical_pitch(5.0);
    disruptor_mouse_aim_set_enabled(0);
    expect(disruptor_mouse_captured(),
           "modern controls keep an existing capture after mouse aim is disabled");
    expect(g_requested_vertical_pitch == 0.0 && g_free_aim == 0 && disruptor_mouse_vertical_look_enabled(),
           "vertical look goes with mouse aim: the camera recentres and the game aims, the choice is kept");
    disruptor_modern_controls_set_enabled(0);
    expect(!disruptor_mouse_captured() && !g_relative_mode,
           "disabling the last input feature releases capture, vertical look on or not");
    disruptor_mouse_set_vertical_look_enabled(0);
}

void test_vertical_look_needs_mouse_aim() {
    reset_state();
    g_mouse.configured = true;
    disruptor_mouse_set_vertical_look_enabled(1);
    expect(!disruptor_mouse_set_captured(1) && !g_relative_mode, "vertical look without mouse aim takes no capture");
    disruptor_mouse_set_vertical_pitch(5.0);
    expect(g_requested_vertical_pitch == 0.0 && g_free_aim == 0, "and neither tilts the camera nor aims the shots");
    disruptor_mouse_aim_set_enabled(1);
    expect(g_requested_vertical_pitch == 5.0 && g_free_aim == 1 && disruptor_mouse_set_captured(1) && g_relative_mode,
           "mouse aim brings it in at the pitch it keeps");
    disruptor_mouse_aim_set_enabled(0);
    expect(!g_mouse.captured && !g_relative_mode && g_requested_vertical_pitch == 0.0 && g_free_aim == 0,
           "and takes it out again");
    disruptor_mouse_set_vertical_look_enabled(0);
}

void test_tilt_and_crosshair_need_mouse_aim() {
    reset_state();
    g_mouse.enabled = g_mouse.vertical_look_enabled = g_mouse.configured = g_mouse.captured = true;
    g_mouse.horizontal_sensitivity = g_mouse.vertical_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    g_live_frames = 1;
    disruptor_mouse_set_crosshair(1);
    g_relative_y = -25.0f;
    mouse_aim_frame();
    expect_close(g_mouse.vertical_pitch, 0.0, "with mouse aim off the mouse does not tilt");
    expect(!disruptor_mouse_crosshair_shown(), "and no crosshair shows");
    g_mouse.mouse_aim_enabled = true;
    ++g_live_frames;
    g_relative_y = -25.0f;
    mouse_aim_frame();
    expect_close(g_mouse.vertical_pitch, 2.0, "with it on the same motion tilts");
    expect(disruptor_mouse_crosshair_shown(), "and the crosshair shows");
}

void test_crosshair_comes_with_vertical_look_switched_on_in_play() {
    reset_state();
    g_mouse.enabled = g_mouse.mouse_aim_enabled = g_mouse.configured = g_mouse.captured = true;
    g_mouse.log = std::tmpfile();
    g_live_frames = 1;
    mouse_aim_frame();
    expect(disruptor_mouse_crosshair() && !disruptor_mouse_crosshair_shown(), "a fresh crosshair waits for vertical look");
    disruptor_mouse_set_vertical_look_enabled(1);
    ++g_live_frames;
    mouse_aim_frame();
    expect(disruptor_mouse_crosshair_shown(), "and shows as soon as vertical look is switched on in play, no restart");
    disruptor_mouse_set_vertical_look_enabled(0);
}

void test_the_renderer_reads_the_mouse_again() {
    reset_state();
    g_mouse.enabled = g_mouse.mouse_aim_enabled = g_mouse.vertical_look_enabled = g_mouse.configured = g_mouse.captured = true;
    g_mouse.horizontal_sensitivity = g_mouse.vertical_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    psx_write_byte(kTestYawAddress, 100);
    mouse_aim_frame();
    const int pumps = g_pumps;
    g_relative_x = 25.0f;
    g_relative_y = -25.0f;
    disruptor_mouse_late_tilt();
    expect(g_pumps == pumps + 1 && g_noted_early == 0.0, "the renderer's entry takes the window's events and tells a recording the look before");
    expect_close(g_mouse.vertical_pitch, 2.0, "the vertical motion since the VBlank tilts the frame about to be drawn");
    expect(g_requested_vertical_pitch == 2.0, "and reaches the camera");
    expect(psx_read_byte(kTestYawAddress) == 100, "the turn waits for the VBlank, the game's own moment for it");
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 98, "where it comes in whole");
    g_relative_x = 25.0f;
    disruptor_mouse_late_tilt();
    g_mouse.captured = false;
    g_mouse.given_up = true;
    mouse_aim_frame();
    g_mouse.captured = true;
    g_mouse.given_up = false;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 98, "a turn read late is dropped when the mouse was let go before the VBlank");
    g_relative_y = -25.0f;
    g_mouse.vertical_look_enabled = false;
    disruptor_mouse_late_tilt();
    expect(g_pumps == pumps + 2 && g_relative_y == -25.0f, "without vertical look the renderer's entry reads nothing");
    g_mouse.vertical_look_enabled = true;
    psx_write_byte(kSceneModeAddress, 4u);
    disruptor_mouse_late_tilt();
    expect(g_pumps == pumps + 2, "nor in the pause");
    psx_write_byte(kSceneModeAddress, 0u);
    g_relative_y = 0.0f;
    g_late_replayed = true;
    g_replayed_late = -7.5;
    disruptor_mouse_late_tilt();
    g_late_replayed = false;
    expect(g_pumps == pumps + 2 && g_mouse.vertical_pitch == -7.5 && g_requested_vertical_pitch == -7.5,
           "a replay puts back the look its recording drew with and reads no mouse");
}

void test_stick_tilt_needs_mouse_aim() {
    reset_state();
    g_mouse.configured = g_mouse.vertical_look_enabled = true;
    g_mouse.log = std::tmpfile();
    g_pad_open = true;
    g_sticks = {0, 0, 0, -32767};
    mouse_aim_frame();
    expect_close(g_mouse.vertical_pitch, 0.0, "without mouse aim the turning stick does not tilt");
    g_mouse.enabled = g_mouse.mouse_aim_enabled = true;
    mouse_aim_frame();
    expect(g_mouse.vertical_pitch != 0.0, "with it the stick tilts");
}

void test_host_ui_blocks_polled_mod_input() {
    reset_state();
    g_mouse.configured = true;
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.vertical_look_enabled = true;
    g_mouse.modern_controls_enabled = true;
    g_mouse.captured = true;
    g_relative_mode = true;
    g_mouse.fractional_yaw = 0.5;
    g_camera_yaw_residual = 0.5;
    psx_write_byte(kTestYawAddress, 77);
    g_keys[SDL_SCANCODE_W] = 1;
    g_buttons = SDL_BUTTON_LMASK;
    g_relative_x = 12.0f;
    g_relative_y = -12.0f;
    g_host_ui_captured = 1;

    mouse_aim_frame();

    expect(psx_read_byte(kTestYawAddress) == 77,
           "host UI blocks mouse yaw writes");
    expect(g_pad_buttons == 0xFFFFu,
           "host UI blocks modern-control button injection");
    expect_close(g_relative_x, 0.0,
                 "host UI drains relative motion while captured");
    expect_close(g_relative_y, 0.0,
                 "host UI drains relative vertical motion while captured");
    expect_close(g_mouse.vertical_pitch, 0.0,
                 "host UI blocks vertical camera changes");
    expect_close(g_camera_yaw_residual, 0.0,
                 "host UI clears presentation residual while captured");
}

void test_host_ui_escape_close_restores_capture() {
    reset_state();
    g_mouse.configured = true;
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.log = std::tmpfile();

    /* Closing the host UI happens inside the Escape key event callback.  The
     * key is still down when its frame hook next polls SDL state. */
    g_keys[SDL_SCANCODE_ESCAPE] = 1;
    expect(disruptor_mouse_set_captured(1) && g_relative_mode,
           "host UI restores relative capture while Escape is held");
    mouse_aim_frame();
    expect(g_mouse.captured && g_relative_mode,
           "held close key does not immediately release restored capture");

    g_keys[SDL_SCANCODE_ESCAPE] = 0;
    mouse_aim_frame();
    g_keys[SDL_SCANCODE_ESCAPE] = 1;
    mouse_aim_frame();
    expect(!g_mouse.captured && !g_relative_mode,
           "a later Escape press still releases capture normally");
}

void test_netplay_recenters_and_blocks_vertical_motion() {
    reset_state();
    g_mouse.configured = true;
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.vertical_look_enabled = true;
    g_mouse.captured = true;
    g_mouse.vertical_pitch = 4.0;
    g_requested_vertical_pitch = 4.0;
    g_relative_y = -25.0f;
    g_netplay_active = 1;
    g_mouse.log = std::tmpfile();

    mouse_aim_frame();

    expect_close(g_mouse.vertical_pitch, 0.0,
                 "netplay transition clears host vertical pitch");
    expect_close(g_requested_vertical_pitch, 0.0,
                 "netplay transition recenters the camera sink");
    expect_close(g_relative_y, 0.0,
                 "netplay still drains relative vertical motion");
    expect(disruptor_mouse_vertical_look_enabled(),
           "netplay guard preserves the user's vertical preference");
}

void test_gameplay_gate_discards_new_vertical_motion() {
    reset_state();
    g_mouse.configured = true;
    g_mouse.enabled = true;
    g_mouse.mouse_aim_enabled = true;
    g_mouse.vertical_look_enabled = true;
    g_mouse.captured = true;
    g_mouse.vertical_pitch = 3.0;
    g_requested_vertical_pitch = 3.0;
    g_vertical_input_allowed = 0;
    g_relative_y = -25.0f;
    g_mouse.log = std::tmpfile();

    mouse_aim_frame();

    expect_close(g_mouse.vertical_pitch, 3.0,
                 "scripted/non-gameplay gate preserves existing pitch");
    expect_close(g_requested_vertical_pitch, 3.0,
                 "scripted/non-gameplay gate preserves the sink request");
    expect_close(g_relative_y, 0.0,
                 "scripted/non-gameplay gate discards new mouse Y");
}

void test_gamepad_sticks() {
    reset_state();
    g_mouse.configured = true;
    g_pad_open = true;
    g_mouse.sticks.analog_movement = false;
    psx_write_byte(kTestYawAddress, 100);
    g_sticks = {-32767, 0, 32767, 0};
    mouse_aim_frame();
    expect_pressed(kPadL2, "with every mouse option off the left stick still strafes in Dual analog");
    expect_released(kPadLeft, "and does not turn");
    expect(psx_read_byte(kTestYawAddress) == 98 && g_noted_at == kTestYawAddress && g_noted == 98,
           "a full push of the right stick turns two steps a VBlank, as the D-pad, and a recording is told");

    g_window_flags = 0;
    g_pad_buttons = 0xFFFFu;
    mouse_aim_frame();
    expect(g_pad_buttons == 0xFFFFu && psx_read_byte(kTestYawAddress) == 98,
           "the same sticks neither turn the player nor press buttons while another window has focus");
    g_window_flags = SDL_WINDOW_INPUT_FOCUS;
    g_pad_buttons = 0xFFFFu;
    psx_write_byte(kSceneModeAddress, 4u);
    mouse_aim_frame();
    expect_pressed(kPadLeft, "in the pause the left stick is the D-pad");
    expect_released(kPadL2, "and strafes nowhere");
    expect(psx_read_byte(kTestYawAddress) == 98, "and the right stick turns nothing");
    psx_write_byte(kSceneModeAddress, 0u);

    g_pad_buttons = 0xFFFFu;
    g_front_end = 1;
    mouse_aim_frame();
    expect_pressed(kPadLeft, "the main menu runs in scene mode 0, and there the left stick is the D-pad too");
    expect(psx_read_byte(kTestYawAddress) == 98, "and nothing turns");
    g_front_end = 0;

    g_pad_buttons = 0xFFFFu;
    g_vertical_input_allowed = 0;
    mouse_aim_frame();
    expect_pressed(kPadLeft, "so it is wherever the player is not in live play, a cutscene or a death among them");
    g_vertical_input_allowed = 1;

    g_pad_buttons = 0xFFFFu;
    g_mouse.sticks.layout = disruptor::sticks::Layout::classic;
    mouse_aim_frame();
    expect_pressed(kPadLeft, "Classic: the left stick turns as the D-pad does");
    expect(psx_read_byte(kTestYawAddress) == 98, "and the right stick does nothing");
    g_mouse.sticks.layout = disruptor::sticks::Layout::dual_analog;

    g_pad_buttons = 0xFFFFu;
    g_netplay_active = 1;
    mouse_aim_frame();
    expect(g_pad_buttons == 0xFFFFu && psx_read_byte(kTestYawAddress) == 98,
           "a network game leaves the sticks to the runtime's map: the game presses and turns nothing");
    g_netplay_active = 0;

    g_pad_open = false;
    mouse_aim_frame();
    expect(g_pad_buttons == 0xFFFFu && psx_read_byte(kTestYawAddress) == 98, "without a gamepad nothing presses or turns");

    g_pad_open = true;
    g_mouse.sticks.analog_movement = true;
    psx_write_byte(disruptor::streamed_reads::kPosition, 0x18u);
    g_sticks = {0, -22000, 32767, 0};
    mouse_aim_frame();
    const auto move = disruptor::sticks::movement();
    expect(g_pad_buttons == 0xFFFFu && move.forward > 0 && move.forward < 32767 && move.strafe == 0,
           "disc position 18 keeps analog movement in a live mission");
    expect(psx_read_byte(kTestYawAddress) == 96, "disc position 18 keeps right-stick turning");
}

void test_mouse_and_stick_turn_together() {
    reset_state();
    g_mouse.enabled = g_mouse.mouse_aim_enabled = g_mouse.captured = g_mouse.configured = true;
    g_mouse.horizontal_sensitivity = 0.08;
    g_mouse.log = std::tmpfile();
    g_pad_open = true;
    psx_write_byte(kTestYawAddress, 100);
    g_sticks = {0, 0, 32767, 0};
    g_relative_x = 25.0f;
    g_notes = 0;
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 96 && g_notes == 1, "the mouse and the stick turn in one write and one note");
}

void test_stick_turn_is_smooth() {
    reset_state();
    g_mouse.configured = g_mouse.high_precision_camera = true;
    g_pad_open = true;
    psx_write_byte(kTestYawAddress, 100);
    g_sticks = {0, 0, 16383, 0};
    const double rest = (16383 / 32767.0 - 0.2) / 0.8, step = -disruptor::sticks::kTurnUnits * rest * rest;
    mouse_aim_frame();
    mouse_aim_frame();
    expect(psx_read_byte(kTestYawAddress) == 99, "two VBlanks of a half push make one step");
    expect_close(g_camera_yaw_residual, step, "the picture turns between the steps without the mouse");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc == 2 && std::strcmp(argv[1], "--replay") == 0) {
        const bool given_up = g_mouse.given_up, replaying = g_mouse.replaying;
        reset_state();
        g_mouse.given_up = given_up;
        g_mouse.replaying = replaying;
        g_pad_open = true;
        g_sticks = {-32767, 0, 32767, 0};
        psx_write_byte(kTestYawAddress, 100);
        g_mouse.enabled = g_mouse.mouse_aim_enabled = g_mouse.configured = true;
        g_mouse.log = std::tmpfile();
        mouse_aim_frame();
        mouse_aim_frame();
        expect(!g_mouse.captured && !g_relative_mode, "a capsule's replay leaves the mouse alone though its window has focus");
        expect(replaying && g_pad_buttons == 0xFFFFu && psx_read_byte(kTestYawAddress) == 100,
               "and the live sticks press and turn nothing: the recording moves");
        g_buttons = SDL_BUTTON_MMASK;
        mouse_aim_frame();
        expect(g_mouse.captured && g_relative_mode, "until the viewer clicks for it");
    } else if (argc == 2 && std::strcmp(argv[1], "--registration") == 0) {
        expect(g_registered_hook != nullptr,
               "environment opt-in registers the frame hook");
    } else {
        expect(g_registered_hook != nullptr,
               "normal launch installs a dormant hook for live settings");
        expect(g_game_sticks == 1, "the game takes the sticks before the first sample: the runtime's map folds none");
        g_mouse.vertical_pitch = 4.0;
        disruptor_mouse_set_vertical_pitch(-12.5);
        expect(disruptor_mouse_vertical_pitch() == -12.5, "a replay puts the pitch back");
        g_mouse.vertical_pitch = 0.0;
        test_parsing();
        test_menu_pointer();
        test_menu_keys();
        test_escape_on_credits();
        test_ini_configuration();
        test_direction_fraction_and_wrap();
        test_nearest_step_diffusion_and_conservation();
        test_motion_safety_clamp();
        test_vertical_direction_inversion_and_clamp();
        test_simultaneous_relative_axes_sample();
        test_pause_holds_the_camera();
        test_the_crosshair_waits_for_drawn_frames();
    test_mouse_waits_for_the_first_gameplay_draw();
        test_demo_leaves_the_camera();
        test_capture_release_and_frame_motion();
        test_focus_and_the_players_choice();
        test_high_precision_camera_residual();
        test_selection_lists_hold_camera_yaw();
        test_modern_keyboard_mapping_and_merge();
        test_direct_weapon_mapping();
        test_mouse_wheel_modifier_order();
        test_mouse_wheel_weapon_cycle();
        test_mouse_wheel_coalesces_and_cancels();
        test_mouse_wheel_preserves_psionic_key_intent();
        test_mouse_wheel_psionics();
        test_mouse_wheel_guards();
        test_weapon_selection_guards();
        test_empty_handed_missions();
        test_weapon_key_edges_through_menus();
        test_weapon_keys_follow_their_option();
        test_weapon_selection_with_mouse_aim();
        test_wheel_consumes_camera_and_keyboard_input();
        test_modern_mouse_buttons_require_capture();
        test_second_keys_in_either_scheme();
        test_the_click_that_takes_the_mouse_is_no_shot();
        test_rebound_weapon_keys();
    test_waiting_pick_forgotten();
    test_psionic_keys();
    test_psionic_use();
    test_live_settings_api();
        test_vertical_look_needs_mouse_aim();
    test_tilt_and_crosshair_need_mouse_aim();
    test_stick_tilt_needs_mouse_aim();
    test_the_renderer_reads_the_mouse_again();
    test_crosshair_comes_with_vertical_look_switched_on_in_play();
        test_host_ui_blocks_polled_mod_input();
        test_host_ui_escape_close_restores_capture();
        test_netplay_recenters_and_blocks_vertical_motion();
        test_gameplay_gate_discards_new_vertical_motion();
        test_gamepad_sticks();
        test_mouse_and_stick_turn_together();
        test_stick_turn_is_smooth();
    }

    if (g_mouse.log) {
        std::fclose(g_mouse.log);
        g_mouse.log = nullptr;
    }
    if (g_failures != 0) return 1;
    std::cout << "Disruptor mouse-aim tests passed\n";
    return 0;
}
