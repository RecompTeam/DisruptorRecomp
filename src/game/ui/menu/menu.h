/*
 * Host-side in-game settings menu for Disruptor.
 *
 * This overlay is deliberately outside the emulated PlayStation.  It draws
 * after the completed host presentation. Normal settings never write guest
 * VRAM/RAM; the Cheats tab calls only the narrow, version-pinned Disruptor
 * gameplay APIs whose save consequences are stated in the UI.
 */

#ifndef DISRUPTOR_UI_MENU_H
#define DISRUPTOR_UI_MENU_H

#include "game/ui/crosshair_draw.h"
#include "game/achievements/game_client.h"
#include "game/audio/bass_cut.h"
#include "game/session/cheats.h"
#include "game/render/billboard_aspect.h"
#include "game/render/adaptive_resolution.h"
#include "game/settings/resolution.h"
#include "game/settings/retail_options.h"
#include "game/render/far_rendering.h"
#include "game/render/movie_smoothing.h"
#include "game/movies/runtime.h"
#include "game/frame/frame_rate.h"
#include "game/session/capsule.h"
#include "game/session/main_menu_exit.h"
#include "game/session/diagnostics.h"
#include "game/session/intro_skip.h"
#if DISRUPTOR_DEV_TOOLS
#include "game/session/mission_select.h"
#endif
#include "game/input/menu_pointer.h"
#include "game/language/language.h"
#include "game/settings/second_keys.h"
#include "game/ui/password_hint.h"
#include "cpu_state.h"
#include "mod_plugins.h"
#include "game/input/baton_choice.h"
#include "game/input/mouse_aim.h"
#include "game/input/vertical_camera.h"
#include "game/session/menu_mouse.h"
#include "game/session/state_screen.h"
#include "game/ui/state_browser.h"
#include "game/ui/pause_title_font.h"
#include "game/input/selection_wheel.h"
#include "game/input/gamepad.h"
#include "game/input/sticks.h"
#include "game/frame/present_rate.h"
#include "game/session/restart.h"
#include "game/settings/key_layouts.h"
#include "game/settings/pad_layout.h"
#if defined(PSX_SDL3)
#include "game/settings/pad_family.h"
#endif
#include "game/settings/options.h"
#include "game/ui/hint.h"
#include "game/ui/options_hint.h"
#include "config_loader.h"
#include "gpu.h"
#include "gpu_ddgi.h"
#include "game/render/sky_lighting.h"
#include "game/render/impact_indicator.h"
#include "host_ui.h"
#include "psx_keybinds.h"
#include "psx_netplay.h"

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#if defined(PSX_SDL3)
#include "imgui_impl_sdl3.h"
#else
#include "imgui_impl_sdl2.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <atomic>
#include <vector>
#include <mutex>
#include <deque>
#include <cctype>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <optional>
#include <utility>
#include <string>
#include <string_view>

extern "C" void gte_ws_set_far_threshold(int threshold);
extern "C" void gte_ws_set_backdrop_repair_enabled(int enabled);
extern "C" void gl_renderer_set_world_depth(int enabled);
extern "C" void gl_renderer_set_sprite_depth_read(int enabled);
extern "C" void gl_renderer_set_host_ui_suspended(int suspended);
extern "C" void gl_renderer_render_thread_sync(const char *reason);
extern "C" int gl_renderer_world_depth(void);
extern "C" void gl_renderer_set_full_yaw(int enabled);
extern "C" void gl_renderer_set_mesh_view(int enabled);
extern "C" unsigned gl_renderer_picture(const unsigned char *rgb, int width, int height);
extern "C" void gl_renderer_picture_free(unsigned picture);
extern "C" void gl_renderer_set_smooth_fade(int enabled);
extern "C" int gl_renderer_smooth_fade(void);
extern "C" void gl_renderer_set_multisampling(int samples);
extern "C" int gl_renderer_multisampling(void);
extern "C" void gl_renderer_set_sample_shading(int enabled);
extern "C" int gl_renderer_sample_shading(void);
extern "C" void gr_set_texture_filter(int filter);
extern "C" int gr_texture_filter(void);
extern "C" void gl_renderer_set_texture_lod(int mode, int aniso);
extern "C" int gl_renderer_texture_lod(void);
extern "C" int gl_renderer_anisotropy(void);
extern "C" int psx_input_deadzone(void);
extern "C" const char* psx_input_pad_name(int slot);
extern "C" const char* psx_input_pad_source(const char* field);
extern "C" void psx_input_set_deadzone(int raw);
extern "C" void gl_renderer_set_downscale_averaging(int enabled);
extern "C" int gl_renderer_downscale_averaging(void);
extern "C" void gl_renderer_set_edge_smoothing(int enabled);
extern "C" int gl_renderer_edge_smoothing(void);
extern "C" int gl_renderer_mesh_view(void);
extern "C" void gl_renderer_set_uv_view(int enabled);
extern "C" int gl_renderer_uv_view(void);
extern "C" void gl_renderer_set_zbuffer_oracle(int enabled);
extern "C" int gl_renderer_zbuffer_oracle(void);
extern "C" int gl_renderer_record_shown(const char *folder, int skip, int count, int width);
extern "C" int gl_renderer_recording_shown(void);
extern "C" void gl_renderer_set_gap_fill(int enabled);
extern "C" int gl_renderer_gap_fill(void);
extern "C" void gl_renderer_set_ssao(int enabled);
extern "C" void gl_renderer_set_ssao_view(int view);
extern "C" int gl_renderer_ssao_view(void);
extern "C" int gl_renderer_ssao(void);
extern "C" void gl_renderer_set_ssao_shape(float radius, float strength);
extern "C" float gl_renderer_ssao_radius(void);
extern "C" float gl_renderer_ssao_strength(void);

namespace disruptor::menu {

struct DevMenuState {
    SDL_Window *window = nullptr;
    int backend = PSX_HOST_UI_BACKEND_NONE;
    bool imgui_ready = false;
    bool open = false;
    bool options_hint = false;
    bool replay_shown = false;
    ImVec2 menu_size{}, menu_display{};
    bool restore_mouse_capture = false;
    bool aspect_apply_failed = false;
    bool internal_scale_apply_failed = false;
    bool fullscreen_apply_failed = false;
    bool record_shown = false;
    std::string shown_note;
    std::vector<disruptor::capsule::Stored> capsules;
    double capsules_read = -1.0;
    std::string capsule_asked, capsule_note;  // Delete pressed once, and the result of the second press
    struct CapsuleThumb {
        uint32_t pictures = 0;
        int64_t revised = 0;
        unsigned picture = 0;
        float tall = 0.5625f;
    };
    std::map<std::string, CapsuleThumb> capsule_thumbs;
    std::string capsule_film_of;
    uint32_t capsule_film_pictures = 0;
    int64_t capsule_film_revised = 0;
    std::vector<unsigned> capsule_film;
    int selected_wide_aspect = 0;
    std::string cheat_status;
#if defined(PSX_SDL3)
    disruptor::settings::PadInUse pad_in_use;
#endif
};

extern DevMenuState g_menu;
unsigned menu_picture(const unsigned char *rgb, int width, int height);
void menu_picture_free(unsigned picture);
ImTextureRef menu_texture(unsigned picture);
void reset_state_browser_ui();
void set_display_samples(int samples, bool per_sample);
int display_samples();
bool display_sample_shading();

namespace fs = std::filesystem;
using disruptor::settings::find_option;
using disruptor::settings::Option;
using disruptor::settings::Unit;

struct PreferenceState {
    fs::path path;
    PSXRecompV4::UserSettings pending;
    std::set<const Option *> changed;
    bool language_disc_changed = false;
    bool diagnostic_view_changed = false;
    bool menu_size_changed = false;
    bool loaded = false;
    bool save_failed = false;
    std::string status;

    bool dirty() const {
        return !changed.empty() || !pending.sky_light_offsets.empty() ||
               language_disc_changed || diagnostic_view_changed || menu_size_changed;
    }
    void clean() {
        changed.clear();
        pending.sky_light_offsets.clear();
        language_disc_changed = diagnostic_view_changed = menu_size_changed = false;
    }
};

extern PreferenceState g_preferences;
extern std::string g_language_disc;

std::string utf8(const fs::path &path);
void set_modern_controls_live(bool enabled);
void mark(const char *key, int value);
void set_crosshair_style(int shape, int size, int colour, int opacity);
int crosshair_shape();
int crosshair_size();
int crosshair_colour();
int crosshair_opacity();
void set_impact_style(int size, int colour, int opacity);
int impact_size();
int impact_colour();
int impact_opacity();
void mark_mouse_aim(bool value);
void mark_modern_controls(bool value);
void mark_sensitivity(double value);
void mark_invert_x(bool value);
void mark_vertical_look(bool value);
void mark_vertical_sensitivity(double value);
void mark_separate_vertical(bool value);
void set_deadzone_live(int percent);
void mark_invert_y(bool value);
void mark_vsync(int value);
void mark_aspect(int numerator, int denominator, bool adaptive);
void mark_supersampling(int value);
void mark_fullscreen(int value);
void mark_master_volume(int value);
void mark_audio_muted(bool value);
void mark_mute_in_background(bool value);
void mark_achievements(bool value);
void mark_bass_cut(int cut);
void mark_skip_intro(bool value);
void mark_language_disc(const std::string &path);
void mark_hud_scale(int value);
void mark_frame_unlock(bool value);
void mark_occlusion(bool value);
void mark_dynamic_resolution(bool value);
void mark_resolution(int index);
extern "C" void gl_renderer_render_thread_request(int on);
extern "C" int gl_renderer_render_thread_active(void);
int apply_resolution(std::string_view text);
void mark_antialiasing(int level);
void mark_texture_filtering(int index);
void set_texture_filtering(int index);
void mark_draw_distance(int preset);
void mark_detailed_logging(bool value);
void mark_occlusion_shape(int reach, int strength);
void mark_facing_sprites(bool value);
void set_dynamic_shadows(int enabled);
void mark_lighting();
void mark_sun(int mission, const int amounts[2]);
void apply_diagnostic_view(int view);
void mark_diagnostic_view(int value);
void mark_present_rate(int value);
void mark_present_enabled(bool value);
bool flush_preferences();
void load_preferences_for_session();

bool applies(const char *key);
bool option_toggle(const char *key, bool *value);
bool option_slider(const char *key, int *value);
bool option_slider(const char *key, float *value);
bool option_list(const char *key, int *index, size_t skipped = 0);
void draw_status_badge(const char *label, const ImVec4 &colour);
// The achievements overlay: whether it has something up, drawn inside the frame in progress, its pictures freed.
bool achievements_overlay_shown();
void draw_achievements_overlay(int width, int height);
/* The password screen ran a moment ago: its keys are drawn under the field. */
bool password_hint_shown();
void draw_password_hint(int width, int height);
/* What presses Cross, Circle, Square and Triangle now: the pad's buttons after a pad press, the player's keys else, empty
 * for one no key presses. A PlayStation pad's are named by words. */
std::array<std::string, 4> face_names(std::string_view language);
/* The menus' arrow at a point of the window, in whole pixels, in the menu letters' colours. */
void draw_arrow_at(float x, float y, int width, int height);
/* The save state screen over LOAD GAME or the pause: whether it holds the input, whether the host draws it or the pause's
 * row, a key, button or click it takes, and its drawing inside the frame in progress. */
bool state_browser_captures();
bool state_browser_shown();
bool pause_row_only();
void remember_held_triggers(state_browser::TriggerPresses &triggers, int deadzone);
bool state_browser_event(const SDL_Event *event, bool allow_actions);
void draw_state_browser(int width, int height);
void draw_pause_row_behind_menu(int width, int height);
void release_achievement_pictures();
// A badge's picture for ImGui, 0 until it is fetched or when it cannot be read. The render thread.
unsigned achievement_picture(const std::string &url);

void draw_controls_tab();
void draw_display_tab();
void draw_enhancements_tab();
void draw_audio_tab();
void draw_experimental_tab();
void draw_debug_tab();
void draw_cheats_tab();
void draw_achievements_tab();
void draw_system_tab();
void draw_language_tab();

void apply_pc_changes();
void pc_open(ReturnTo parent, bool playback = false);
void pc_start_session();
void pc_release_atlas();
void pc_close();
bool pc_event(const SDL_Event &event);
void pc_draw(int width, int height);
void set_menu_open(bool open);

}  // namespace disruptor::menu

#endif
