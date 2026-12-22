#include "game/settings/snapshot_compat.h"
#include "game_host.h"

#include "config_loader.h"
#include "game/achievements/game_client.h"
#include "game/audio/bass_cut.h"
#include "game/frame/stock_frames.h"
#include "game/frame/frame_rate.h"
#include "game/language/language.h"
#include "game/input/baton_choice.h"
#include "game/input/gamepad.h"
#include "game/input/menu_rows.h"
#include "game/input/mouse_aim.h"
#include "game/input/selection_wheel.h"
#include "game/input/sticks.h"
#include "game/input/weapon_list.h"
#include "game/render/far_rendering.h"
#include "game/render/archive_terminal.h"
#include "game/render/ddgi_level.h"
#include "game/render/dynamic_sky.h"
#include "game/render/movie_smoothing.h"
#include "game/movies/runtime.h"
#include "game/session/capsule.h"
#include "game/session/diagnostics.h"
#include "game/session/state_screen.h"
#include "game/settings/game_mark.h"
#include "game/settings/game_package.h"
#include "game/settings/options.h"
#include "game/settings/retail_options.h"
#include "game/settings/pick_keys.h"
#include "game/settings/second_keys.h"
#include "game/settings/user_folder.h"
#include "game/render/precision_routes.h"
#include "game/render/sky_grower.h"
#include "game/render/sky_panorama.h"
#include "game/render/impact_indicator.h"
#include "game/input/vertical_camera.h"
#include "gpu.h"
#include "gpu_ddgi.h"
#include "host_ui.h"
#include "host_osd.h"
#include "mod_plugins.h"
#include "mod_runtime.h"
#include "psx_keybinds.h"
#include "render_thread.h"
#include "savestate.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <span>
#include <string>
#include <string_view>

extern "C" int disruptor_name_entry_key(int scancode, uint32_t keycode, int down, int plain);
extern "C" int disruptor_name_entry_taking_text(void);
extern "C" int disruptor_name_entry_withholds(int scancode);
extern "C" void disruptor_name_entry_keys_for_pad(const uint8_t *keys, uint8_t *kept, int count);
extern "C" void disruptor_name_entry_state_loaded(void);
extern "C" void disruptor_reset_draw_headings();
extern "C" int disruptor_draw_camera(int top, int fallback, int32_t *eye, int64_t *tick);
extern "C" void disruptor_mover_motion_state_loaded(void);
extern "C" void disruptor_mover_motion_state_saving(void);
extern "C" void disruptor_stock_frames_state_loaded(void);
extern "C" void disruptor_sprite_depth_state_loaded(void);
extern "C" void disruptor_stock_frames_state_saving(void);
extern "C" int disruptor_stock_frames_save_deferred(void);
extern "C" int disruptor_grown_quad_sources(uint32_t command_address, const uint32_t *packet, uint32_t source_address[4],
                                            uint32_t source_word[4]);

static constexpr std::string_view frame_pipeline = "704b844b0e41685f6383304663bbe89e2c41b12ca9a78f5e86aff35eaff99b15";
// The SPU's new group-state trailer accepts the previous native snapshot wire.
static constexpr std::string_view drain_audio_pipeline = "198cbc4ad18127a860cb9dadc37776736f9e1de235be35eba02f4d913ed57f8e";
// Native GPU-list planning adds no serialized state. Only these full execution identities share save slots.
static constexpr std::string_view native_list_pipeline = "7e9a7be88aee74e4245c168bd42c1f8004de20f206f8b97c2483c7318c68c9e0";
// The impact preview only reads existing pose/primitive data and adds no snapshot state.
static constexpr std::string_view impact_preview_pipeline = "65f2e26b88525aa57bb4b39d9dea36818b6ccc1bf06b41cf7c72aeb21d3d5b19";
static constexpr std::string_view camera_projection_pipeline = "7798a48c49341d3469479778f3abe008d17dfd832664d6fe9858c9b4bff9f37c";
// Framebuffer camera bindings are derived presentation state, not snapshot fields.
static constexpr std::string_view camera_frame_pipeline = "17f48bd640a7a3d39f9b9edb6fbb0697e09dca2c88d5add8ef41c35c119df265";
// The projected light-table guard changes only the mesh emission path.
static constexpr std::string_view projected_light_pipeline = "e3346e688e9307fb46ad88806b6b96b27add2f1b6ead576eea469c6dfa9014e3";
// The actor role uses existing tag padding. Lava alignment is transient presentation data.
static constexpr std::string_view actor_material_pipeline = "bb97d6b6cea33e4c5b34f710c09fb492c0e85c817b003d1912d92fe79f0b02c3";
// Projected size recovery only changes the independent presentation mesh.
static constexpr std::string_view projected_size_pipeline = "04c0b6435a6adf7c64658a05d75ea4bd465cd5ba3a3783e811156516188e6941";
// The projected portal guard and full-view recovery are transient renderer metadata.
static constexpr std::string_view projected_visibility_pipeline = "72d60dc098b3165ef702d4e3480d1735256dd7d79b9e53389aa5bd8b464f31d3";
static constexpr std::string_view relocated_visibility_pipeline = "f3f18815cbbb3bb62325357ccb7e60f41f899c5997027946abaad567048afd3d";
static constexpr std::string_view projected_backdrop_pipeline = "b8140436afcc1355485c0730dd6304943b95e4eeef99be759b6762f4c0133a63";
static constexpr std::string_view blast_animation_pipeline = "453c2984727138dba33e1e8e8ab171f379b187f0f82cef733e127aca04cafa27";
static constexpr std::string_view drain_animation_pipeline = "c0ad41773e7b5023e200a7c1c2eba7b18776ff996d8b3bed8d71ec62057f17f7";
static constexpr std::string_view drain_source_animation_pipeline = "4bfc9bccf6ce5013c922611840b5615f8247845aa28432f818ba644b604eb590";
// Blast's three renderer-local wave-mode loads do not change the serialized machine layout.
static constexpr std::string_view blast_wave_pipeline = "3f803c09fcf9adbc62275cebe59a155d94767a9a39862c636c90035070b3e9cf";
// The menu light mask is transient GPU presentation data, not part of a saved machine.
static constexpr std::string_view menu_light_pipeline = "e08dec15f44edce4ef7cf16b7907406cc3e6b7f647a1095428812eec5cc17e0b";
// Source anchors and the presenter mode are derived renderer data outside the serialized machine.
static constexpr std::string_view temporal_world_pipeline = "336d8d0fc743b8f76db613268233843cb9650a70645fe5ef1f2b4317c588ce39";
// Lighting identities and native-tick stamps are transient host presentation data.
static constexpr std::string_view lighting_scene_pipeline = "8bd590ecd3beaad01d94f9c9241d183b02c40a7cf31d1844c9f12d29e2e88b8b";
// The final actor row comparisons change renderer admission, not the serialized machine layout.
static constexpr std::string_view sprite_clip_pipeline = "661520a00343d510133dbc102db658c5afc276cff935602abd2de43c77192954";
// Adjacent picture bounds live only in the transient sprite tags and draw commands.
static constexpr std::string_view impact_art_pipeline = "f70d6b3e49d0def3308523114a8f6e6be6cb51dd90849dd6add6376cb3f6e41a";
// The GP1 mode-change notification updates renderer-owned resources. The guest and provider layouts are identical.
static constexpr std::string_view vulkan_scanout_pipeline = "4bca85527013efb08d0977bbb5179fa6d4baad12c404eb16cfeae1be92f9e523";
// The rotated display culls GP0 submissions without changing the state wire or any provider schema.
static constexpr std::string_view unordered_view_pipeline = "21851713fc5df3089775b1eb3e94f6d3ed5d2316a74f4a25ff3e2b97be5cf691";
static constexpr std::string_view rotating_view_pipeline = "7852815cabaea5f06c5746d8f987091dd08440d9c7f508ff77a4f4b3eaf27f3d";
// Vulkan presentation changes the display only, leaving the snapshot providers unchanged.
static constexpr std::string_view vulkan_display_pipeline = "897adc6fc571c3b077d118c7ba1fd8678177577d553758c52d54699018482bf5";
// Excluding front-end quads from HUD scaling changes only display coordinates.
static constexpr std::string_view menu_hud_pipeline = "941409eb8767bb6c5706c07f9ec3c64f84082ad0f885f8500d1e57e7fb2feba2";
// Packet filtering and specialized projection keep the same serialized registers and snapshot layout.
static constexpr std::string_view packet_fade_pipeline = "e66d50408e31125809ef3575556a40e80206a6df91f72277001512114daa693a";
static bool frame_state_layout(std::string_view id) {
    return id == frame_pipeline || id == drain_audio_pipeline || id == native_list_pipeline || id == impact_preview_pipeline ||
        id == camera_projection_pipeline || id == camera_frame_pipeline || id == projected_light_pipeline ||
        id == actor_material_pipeline || id == projected_size_pipeline || id == projected_visibility_pipeline ||
        id == relocated_visibility_pipeline || id == projected_backdrop_pipeline || id == blast_animation_pipeline ||
        id == drain_animation_pipeline || id == drain_source_animation_pipeline || id == blast_wave_pipeline ||
        id == menu_light_pipeline || id == temporal_world_pipeline || id == lighting_scene_pipeline || id == sprite_clip_pipeline ||
        id == impact_art_pipeline || id == menu_hud_pipeline || id == packet_fade_pipeline ||
        id == vulkan_display_pipeline || id == vulkan_scanout_pipeline || id == rotating_view_pipeline || id == unordered_view_pipeline;
}
extern "C" uint32_t psx_game_state_codegen_hash(uint32_t hash) { return disruptor_state_codegen_hash(hash); }
extern "C" uint32_t psx_game_state_execution_cookie(const char *execution_id, uint32_t cookie) {
    return frame_state_layout(execution_id) ? 0x401149ddu : cookie;
}

extern "C" uint32_t psx_game_snapshot_compatible_execution_cookie(const char *execution_id) {
    // The Blast projection tags live outside the serialized machine state.
    constexpr std::string_view blast_projection = "401149dd842dbe135e819f256e1b9ea54d21e3e199c6441ab3ce876f3764c3ec";
    return (execution_id == blast_projection || frame_state_layout(execution_id)) ? 0x0b905921u : 0u;
}

std::filesystem::path psx_game_user_folder(const std::filesystem::path &program, std::string &problem) {
    try {
        std::filesystem::path folder = disruptor::user_folder::prepare(program);
        static const disruptor::game_mark::Mark mark(folder);
        return folder;
    } catch (const std::exception &error) {
        problem = error.what();
        return {};
    }
}

namespace {

// The keys settings.toml gives the weapons and the psionic powers, as scancodes: every first key, then every second.
void apply_pick_keys(const PSXRecompV4::UserSettings &settings) {
    namespace keys = disruptor::settings;
    const auto scancode = [](std::string_view name) { return SDL_GetScancodeFromName(std::string(name).c_str()); };
    const keys::PickKeys chosen = keys::pick_keys_from(
        {settings.weapon_keys, settings.weapon_keys_second, settings.psionic_keys, settings.psionic_keys_second},
        [&](std::string_view name) { return scancode(name) != SDL_SCANCODE_UNKNOWN; });
    std::array<int, 2 * keys::pick_count> scancodes{};
    for (std::size_t row = 0; row < keys::pick_count; ++row)
        for (std::size_t which = 0; which < 2; ++which)
            scancodes[which * keys::pick_count + row] =
                keys::no_key(chosen[row][which]) ? SDL_SCANCODE_UNKNOWN : scancode(chosen[row][which]);
    disruptor_pick_keys_set(scancodes.data(), static_cast<int>(scancodes.size()));
}

// Every field's second key under each scheme: settings.toml's list where it has one, else the scheme's own.
void apply_second_keys(const PSXRecompV4::UserSettings &settings) {
    namespace keys = disruptor::settings;
    const auto scancode = [](std::string_view name) { return static_cast<int>(SDL_GetScancodeFromName(std::string(name).c_str())); };
    const auto known = [&](std::string_view name) { return scancode(name) != SDL_SCANCODE_UNKNOWN; };
    const auto codes = [&](bool modern) {
        return keys::second_codes(keys::second_keys_from(settings.key_second, settings.has_key_second, modern, known), scancode);
    };
    const keys::SecondCodes modern = codes(true), classic = codes(false);
    disruptor_second_keys_set(modern.data(), classic.data(), static_cast<int>(modern.size()));
}

}  // namespace

void disruptor_apply_shortcuts(const PSXRecompV4::UserSettings &settings) {
    apply_pick_keys(settings);
    apply_second_keys(settings);
}

void psx_game_settings_defaults(PSXRecompV4::UserSettings &settings) {
    settings = disruptor::settings::with_defaults(settings, disruptor::settings::camera_replay_override());
}

bool psx_game_settings_loaded(const PSXRecompV4::UserSettings &settings) {
    disruptor_diagnostics_configure(settings.has_detailed_logging && settings.detailed_logging);
    disruptor::sky_grower::configure(settings.enhanced_skyboxes);
    disruptor_camera_projection_set(disruptor::settings::camera_projection_for(settings, disruptor::settings::camera_replay_override()));
    disruptor_mouse_cursor_set_hidden(settings.hide_mouse_cursor);
    disruptor_mouse_wheel_switching_set_enabled(settings.mouse_wheel_switching);
    disruptor_auto_switch_weapons_set_enabled(settings.auto_switch_weapons);
    disruptor::impact_indicator::set_enabled(settings.impact_indicator);
    disruptor::movies::enable(settings.has_hd_movies && settings.hd_movies);
    (void)psx_host_audio_set_mute_in_background(settings.has_mute_in_background && settings.mute_in_background);
    disruptor_bass_cut_set(settings.has_bass_cut ? settings.bass_cut : PSXRecompV4::kDisruptorBassCutDefault);
    disruptor_achievements_configure(!settings.has_achievements || settings.achievements);
    disruptor::achievements::configure(settings);
    disruptor::gamepad::apply_settings(settings);
    disruptor_apply_shortcuts(settings);
    if (settings.has_language_disc && !std::getenv("PSX_DISRUPTOR_LANGUAGE_DISC"))
        disruptor_language_set_disc(settings.language_disc.c_str());
    return settings.has_skip_intro && settings.skip_intro && !std::getenv("PSX_DISRUPTOR_SKIP_INTRO");
}

extern "C" {

int psx_game_configure(const char *game_id, size_t length) {
    return disruptor_precision_routes_configure(game_id, length);
}

const char *psx_game_session_problem(int netplay) {
    return disruptor::game_package_problem(netplay != 0, mod_runtime_snapshot_package_active(disruptor::kGamePackage) != 0);
}

const PsxNightVertex *psx_game_night_geometry(int area, int *vertices) {
    return disruptor::ddgi_level::night_geometry(area, vertices);
}

static uint32_t triton_room(uint8_t sector) {
    const uint32_t room = psx_mod_read_word(0x800776E4u + 4u * sector);
    return !(room & 3u) && room >= 0x80000000u && room <= 0x801FFFD4u ? room : 0u;
}

using TritonPortal = std::array<int, 4>;

static float triton_portal_sky(int32_t x, int32_t z, std::span<const TritonPortal> exits) {
    constexpr double width = 256.0;
    double nearest = width * width;
    for (const auto &[x0, z0, x1, z1] : exits) {
        const double dx = x1 - x0, dz = z1 - z0;
        const double px = static_cast<double>(x) - x0, pz = static_cast<double>(z) - z0;
        const double along = std::clamp((px * dx + pz * dz) / (dx * dx + dz * dz), 0.0, 1.0);
        const double across_x = px - along * dx, across_z = pz - along * dz;
        nearest = std::min(nearest, across_x * across_x + across_z * across_z);
    }
    const double amount = std::sqrt(nearest) / width;
    return static_cast<float>(std::lround(255.0 * amount * amount * (3.0 - 2.0 * amount))) / 255.0f;
}

static float triton_outdoor_sky(int32_t x, int32_t z) {
    constexpr std::array<TritonPortal, 11> basin_exits{{
        {11840, 10400, 11840, 11352}, {11456, 10400, 11840, 10400}, {11456, 11352, 11456, 10400},
        {8992, 11762, 9672, 11264}, {8879, 12611, 8992, 11762},
        {8776, 12880, 8879, 12611}, {7816, 12952, 8496, 13104}, {7440, 12888, 7456, 12632},
        {8776, 12880, 8840, 13200}, {8496, 13104, 8640, 13256}, {8640, 13256, 8840, 13200}
    }};
    constexpr std::array<TritonPortal, 4> valley_exits{{
        {4984, 12656, 5864, 12656}, {3088, 5952, 3088, 6176}, {5428, 5952, 5428, 6176}, {4224, 4064, 4352, 4064}
    }};
    const uint8_t sector = psx_mod_read_byte(0x80077630u);
    const uint32_t room = triton_room(sector);
    if (!room) return 0.0f;
    const uint32_t entry = psx_mod_read_word(room + 40u);
    if ((entry & 255u) != sector) return 0.0f;
    const uint32_t source = entry >> 16u;
    if (source == 4u && (sector <= 4u || (sector >= 7u && sector <= 17u) || sector == 21u || sector == 22u || sector == 27u))
        return triton_portal_sky(x, z, basin_exits);
    if ((source == 5u && sector >= 69u && sector <= 79u) ||
        (source == 6u && ((sector >= 128u && sector <= 136u) || (sector >= 143u && sector <= 147u))))
        return triton_portal_sky(x, z, valley_exits);
    return 0.0f;
}

static float triton_open_sky(int32_t x, int32_t y, int32_t z, int *balcony, float &basin) {
    *balcony = 0;
    basin = triton_outdoor_sky(x, z);
    const uint32_t room = triton_room(86u);
    if (!room || psx_mod_read_word(room + 24u) != 12224u || psx_mod_read_word(room + 28u) != 11616u ||
        psx_mod_read_word(room + 32u) != 1408u) return basin;
    const double distance = std::max({11776.0 - x, x - 12736.0, 11616.0 - z, z - 12288.0,
                                      1408.0 - y, y - 1664.0});
    const double t = std::clamp(1.0 - distance / 256.0, 0.0, 1.0);
    const float opening = static_cast<float>(t * t * (3.0 - 2.0 * t));
    *balcony = opening > 0.0f;
    return std::max(opening, basin);
}

static int sky_direction() {
    const double angle = disruptor_mouse_vertical_pitch();
    if (!std::isfinite(angle)) return -1;
    const double pitch = std::clamp(angle, -22.0, 22.0) * (6.283185307179586 / 256.0);
    const int horizon = static_cast<int>(std::lround(120.0 + 160.0 * std::tan(pitch)));
    return (horizon << 8) | psx_mod_read_byte(0x80077624u);
}

static const int chemical_preview_start = [] {
    const char *value = std::getenv("DISRUPTOR_CHEMICAL_SKY_PREVIEW");
    if (!value) return 0;
    return value[0] >= '1' && value[0] <= '3' && !value[1] ? value[0] - '0' : -1;
}();
static std::atomic<int> chemical_variant{std::max(1, chemical_preview_start)};

static bool sky_level_visible(uint8_t level) {
    if (!psx_mod_game_started() || psx_mod_read_byte(0x80071354u) != level ||
        psx_mod_read_byte(0x80071518u) != level || psx_mod_read_byte(0x800715FCu) == 0x18u) return false;
    const uint8_t scene = psx_mod_read_byte(disruptor::menu_rows::kPauseState);
    return scene == 0u || scene == disruptor::menu_rows::kPaused ||
           scene == disruptor::weapon_list::kWeaponList || scene == disruptor::weapon_list::kPsionicList;
}

static bool chemical_factory_playing() {
    return sky_level_visible(2u) && psx_mod_read_byte(0x8007145Cu) == 0u;
}

static int sky_draw_camera(int top, int yaw, int32_t camera[3], int64_t *tick = nullptr) {
    camera[0] = static_cast<int32_t>(psx_mod_read_word(0x800775BCu));
    camera[1] = static_cast<int32_t>(psx_mod_read_word(0x800775D0u));
    camera[2] = static_cast<int32_t>(psx_mod_read_word(0x800775C0u));
    return disruptor_draw_camera(top, yaw, camera, tick);
}

int psx_game_chemical_sky_view(int top, int32_t camera[4], int64_t *smoke_tick) {
    if (chemical_preview_start < 0 || !sky_level_visible(2u)) return -1;
    const int view = sky_direction();
    if (view < 0) return -1;
    camera[3] = -chemical_variant.load(std::memory_order_relaxed);
    const bool world = psx_mod_read_byte(0x8007145Cu) == 0u;
    return (view & ~255) | sky_draw_camera(top, view & 255, camera, world ? smoke_tick : nullptr);
}

int psx_game_rooftops_sky_view(int top, int32_t camera[4]) {
    if (!sky_level_visible(3u)) return -1;
    const int direction = sky_direction();
    if (direction < 0) return -1;
    camera[3] = PSX_ROOFTOPS_SKY;
    return (direction & ~255) | disruptor_draw_camera(top, direction & 255, nullptr, nullptr);
}

int psx_game_draw_heading(int top) {
    return disruptor_draw_camera(top, -1, nullptr, nullptr);
}

int psx_game_jupiter_deck_view(int top, int32_t camera[4], int *yaw, uint32_t *tick) {
    if (!sky_level_visible(4u)) return 0;
    int64_t draw_tick = psx_mod_read_word(disruptor::stock_frames::kTicks);
    const int heading = sky_draw_camera(top, psx_mod_read_byte(0x80077624u), camera, &draw_tick);
    if (!jupiter_window_deck(camera)) return 0;
    *yaw = heading;
    *tick = static_cast<uint32_t>(draw_tick);
    return 1;
}

int psx_game_sky_atmosphere_view(int top, int *yaw, uint32_t *tick, int *clut_x, int *clut_y) {
    if (!psx_mod_game_started() || psx_mod_read_byte(0x800715FCu) == 0x18u) return 0;
    const uint8_t mission = psx_mod_read_byte(0x80071354u);
    const uint8_t level = psx_mod_read_byte(0x80071518u);
    if (mission < 1u || mission > 13u || psx_mod_read_byte(0x80056D24u + mission) != level) return 0;
    const uint8_t scene = psx_mod_read_byte(disruptor::menu_rows::kPauseState);
    if (scene != 0u && scene != disruptor::menu_rows::kPaused &&
        scene != disruptor::weapon_list::kWeaponList && scene != disruptor::weapon_list::kPsionicList) return 0;
    const SkyAtmosphereProfile *profile = sky_atmosphere_profile(level);
    if (!profile) return 0;
    *clut_x = *clut_y = -1;
    if (profile->tiled) {
        const uint32_t descriptor = psx_mod_read_word(disruptor::sky_panorama::kDescriptorPointer);
        if (!disruptor::sky_panorama::in_ram(descriptor)) return 0;
        const uint32_t column = psx_mod_read_word(descriptor + 1280u), row = psx_mod_read_word(descriptor + 1284u);
        if (column > 1024u - 256u || row > 511u) return 0;
        *clut_x = static_cast<int>(column);
        *clut_y = static_cast<int>(row);
    }
    int64_t draw_tick = psx_mod_read_word(disruptor::stock_frames::kTicks);
    *yaw = disruptor_draw_camera(top, psx_mod_read_byte(0x80077624u), nullptr, &draw_tick);
    *tick = static_cast<uint32_t>(draw_tick);
    return level;
}

int psx_game_night_sky_view(int top, int32_t camera[4], int *balcony) {
    if (!sky_level_visible(5u)) return -1;
    const int direction = sky_direction();
    if (direction < 0) return -1;
    const int yaw = sky_draw_camera(top, direction & 255, camera);
    RtStats render{};
    rt_get_stats(&render);
    camera[3] = disruptor::ddgi_level::night_area(render.running ? static_cast<size_t>(render.max_frames) : 0u);
    float basin;
    const float clear = triton_open_sky(camera[0], camera[1], camera[2], balcony, basin);
    const int opening = static_cast<int>(std::lround(127.0f * clear));
    return (opening << 24) | (static_cast<int>(std::lround(255.0f * basin)) << 16) | (direction & ~255) | yaw;
}

int psx_game_fast_boot_forced(void) {
    const char *forced = std::getenv("PSX_DISRUPTOR_SKIP_INTRO");
    return forced && forced[0] && forced[0] != '0';
}

int psx_game_menu_active(void) {
    if (!psx_mod_game_started()) return 0;
    if (psx_mod_read_byte(0x800715FCu) == 0x18u) return 1;
    // Recorded pause transitions can reference the world frame on the other side of the pause.
    return psx_mod_read_byte(disruptor::menu_rows::kPauseState) == disruptor::menu_rows::kPaused &&
           !disruptor_capsule_replaying_as_shown();
}

int psx_game_native_frame_cadence(void) {
    return !disruptor_capsule_replaying_as_shown() && disruptor_frame_rate_native_ready();
}

int psx_game_states_configured(void) { return disruptor_language_settle(); }

void psx_game_state_loaded(void) {
    disruptor_frame_rate_reset_native_cadence();
    disruptor::movies::clear();
    disruptor::retail_options::state_loaded();
    disruptor::sticks::set_movement({});
    disruptor::gamepad::stop_vibration();
    disruptor::ddgi_level::invalidate_night_area();
    gl_renderer_set_ddgi_mission(-1);
    disruptor::impact_indicator::reset();
    disruptor::archive_terminal::state_loaded();
    disruptor_sprite_depth_state_loaded();
    disruptor_reset_draw_headings();
    disruptor_capsule_state_loaded();
    disruptor_selection_wheel_cancel();
    disruptor_name_entry_state_loaded();
    disruptor_weapon_choice_state_loaded();
    disruptor_weapon_keys_state_loaded();
    disruptor_weapon_list_state_loaded();
    disruptor_mover_motion_state_loaded();
    disruptor_stock_frames_state_loaded();
    disruptor_list_message_state_loaded();
    disruptor_language_movie_sound_state_loaded();
    disruptor_achievements_state_loaded(savestate_active_path());
    disruptor_state_screen_loaded();
    disruptor_far_rendering_abandon_metrics();
}

void psx_game_state_saving(void) {
    disruptor_mover_motion_state_saving();
    disruptor_stock_frames_state_saving();
    disruptor_far_rendering_state_saving();
}

void psx_game_state_saved(int written) {
    disruptor_achievements_state_saved(savestate_active_path(), written);
    disruptor_state_screen_saved(savestate_active_path(), written);
}

int psx_game_state_load_allowed(void) { return disruptor_achievements_allows(DISRUPTOR_ACHIEVEMENTS_LOAD_STATE); }

int psx_game_state_save_deferred(void) {
    return disruptor_far_rendering_save_deferred() || disruptor_language_movie_sound_save_deferred() ||
           disruptor_stock_frames_save_deferred() || disruptor_list_message_save_deferred();
}

int psx_game_packet_fade(uint32_t resolved_packet, const uint32_t* words, int count) {
    return disruptor_far_rendering_command_fraction(resolved_packet, words, count);
}

// Whether player 1's keybinds.ini or the second keys put the key on a button.
int disruptor_key_bound(int scancode) {
    for (int index = 0; index < PSX_KB_COUNT; ++index)
        if (psx_keybinds_get_button(1, index) == static_cast<SDL_Scancode>(scancode)) return 1;
    return disruptor_second_key_bound(scancode);
}

int psx_game_key(int scancode, uint32_t keycode, int down, int plain) {
    if (scancode == SDL_SCANCODE_PAGEDOWN || scancode == SDL_SCANCODE_PAGEUP) {
        static bool held[2]{};
        bool &pressed = held[scancode == SDL_SCANCODE_PAGEUP];
        const bool first_press = down && !pressed;
        pressed = down != 0;
        if (down && plain && chemical_preview_start > 0 && chemical_factory_playing()) {
            if (first_press) {
                const int variant = chemical_variant.load(std::memory_order_relaxed);
                const int next = 1 + (variant - 1 + (scancode == SDL_SCANCODE_PAGEUP ? 2 : 1)) % 3;
                chemical_variant.store(next, std::memory_order_relaxed);
                constexpr const char *names[] = {"Sky 1/3: Sulphur clouds", "Sky 2/3: Factory smog", "Sky 3/3: Dusty sun"};
                host_osd_push(names[next - 1], 1800);
            }
            return 1;
        }
    }
    return disruptor_name_entry_key(scancode, keycode, down, plain);
}

int psx_game_grown_quad_sources(uint32_t command_address, const uint32_t *packet, uint32_t source_address[4],
                                uint32_t source_word[4]) {
    return disruptor_grown_quad_sources(command_address, packet, source_address, source_word);
}

void psx_game_mouse_wheel_modifiers(int modifiers) { disruptor_mouse_wheel_modifiers(modifiers); }
int psx_game_mouse_wheel(float amount) { return disruptor_mouse_wheel_scroll(amount); }
void psx_game_mouse_wheel_cancel(void) { disruptor_mouse_wheel_cancel(); }

int psx_game_fast_forward_key(void) {
    if (disruptor_name_entry_taking_text() || disruptor_name_entry_withholds(SDL_SCANCODE_B)) return -1;
    return SDL_SCANCODE_B;
}

void psx_game_keys_for_pad(const uint8_t *keys, uint8_t *kept, int count) {
    disruptor_name_entry_keys_for_pad(keys, kept, count);
}

void psx_game_before_input(void) {
    disruptor_capsule_before_input();
    disruptor::sticks::set_movement({});
}

void psx_game_after_input(void) {
    disruptor_capsule_after_input();
    disruptor::gamepad::update_vibration();
    disruptor_selection_wheel_guard_input();
    disruptor::archive_terminal::after_input();
    disruptor_achievements_frame();
    disruptor_state_screen_frame();
}

int psx_game_blank_display(void) {
    constexpr uint32_t game_mode = 0x800716F0u;
    constexpr uint32_t menu_screen = 0x800715FCu;
    constexpr uint32_t demo_cancel = 0x80077634u;  /* the demo loop sets this at 0x800439B8 after a pad press */
    return psx_mod_game_started() && psx_mod_read_byte(game_mode) == 3u &&
           psx_mod_read_byte(menu_screen) == 0x10u && psx_mod_read_byte(demo_cancel) != 0u;
}

int psx_game_enhanced_audio(void) { return 1; }

void psx_game_audio_output(int16_t *stereo, int frames, int rate) {
    disruptor::audio::shape_output(stereo, frames, rate);
    disruptor_achievements_audio(stereo, frames, rate);
}

int psx_game_smooth_movies(void) { return disruptor_smooth_movies_enabled(); }
int psx_game_movie_fill(void) { return disruptor_movie_fill_enabled(); }

}  // extern "C"

