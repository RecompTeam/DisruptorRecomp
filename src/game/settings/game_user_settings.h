#ifndef DISRUPTOR_GAME_USER_SETTINGS_H
#define DISRUPTOR_GAME_USER_SETTINGS_H

#include <array>
#include <map>
#include <string>
#include <vector>

namespace PSXRecompV4 {

inline constexpr int kDisruptorFovOriginal = 100;
inline constexpr int kDisruptorFovMinimum = 85;
inline constexpr int kDisruptorFovMaximum = 125;
inline constexpr int kDisruptorCameraProjectionDefault = 2;
inline constexpr int kDisruptorReferenceFocalLength = 160;
inline constexpr int kDisruptorCrosshairSizeDefault = 70;
inline constexpr int kDisruptorImpactSizeDefault = 70;
inline constexpr int kDisruptorImpactOpacityDefault = 54;
inline constexpr int kDisruptorVolumeDefault = 5;
inline constexpr int kDisruptorVolumeMaximum = 7;
inline constexpr int kDisruptorSwayOff = 0;
inline constexpr int kDisruptorSwayLight = 1;
inline constexpr int kDisruptorSwayNormal = 2;

constexpr int disruptor_fov_focal_length(int original, int percent) {
    return (original * kDisruptorFovOriginal + percent / 2) / percent;
}

struct SkyLightOffset {
    int turn = 0;
    int raise = 0;
    bool operator==(const SkyLightOffset&) const = default;
};

/// The game's fields of the [disruptor] section of settings.toml, which the framework's UserSettings derives from.
struct GameUserSettings {
    std::array<int, 2> settings_menu_size{};
    bool has_mouse_aim = false; bool mouse_aim = false;
    bool has_hide_mouse_cursor = false; bool hide_mouse_cursor = false;
    bool has_mouse_wheel_switching = false; bool mouse_wheel_switching = true;
    bool has_auto_switch_weapons = false; bool auto_switch_weapons = true;
    bool has_modern_controls = false; bool modern_controls = false;
    bool has_selection_wheels = false; bool selection_wheels = false;
    bool has_number_keys = false; bool number_keys = false;
    bool has_psionic_keys_use = false; bool psionic_keys_use = false;
    // Two keys a weapon and a psionic power as written, pick_keys.h reads them. Empty without the file's lists.
    bool has_pick_keys = false;
    std::vector<std::string> weapon_keys, weapon_keys_second, psionic_keys, psionic_keys_second;
    // Every keybinds.ini field's second key as written, second_keys.h reads it. Without it the scheme's own.
    bool has_key_second = false; std::vector<std::string> key_second;
    bool has_horizontal_sensitivity = false; double horizontal_sensitivity = 0.1;
    bool has_invert_horizontal = false; bool invert_horizontal = false;
    bool has_vertical_look = false; bool vertical_look = true;
    bool has_vertical_sensitivity = false; double vertical_sensitivity = 0.08;
    bool has_invert_vertical = false; bool invert_vertical = false;
    bool has_auto_aim = false; bool auto_aim = false;
    bool has_crosshair = false; bool crosshair = true;
    bool has_crosshair_shape = false; int crosshair_shape = 0;  // an index into kDisruptorCrosshairShapes
    bool has_crosshair_size = false; int crosshair_size = kDisruptorCrosshairSizeDefault;  // percent of the plain dot
    bool has_crosshair_colour = false; int crosshair_colour = 0;  // an index into kDisruptorCrosshairColours
    bool has_crosshair_opacity = false; int crosshair_opacity = 90;
    bool has_impact_indicator = false; bool impact_indicator = false;
    bool has_impact_size = false; int impact_size = kDisruptorImpactSizeDefault;
    bool has_impact_colour = false; int impact_colour = 0;
    bool has_impact_opacity = false; int impact_opacity = kDisruptorImpactOpacityDefault;
    bool has_separate_vertical_speed = false; bool separate_vertical_speed = false;
    bool has_stick_layout = false; int stick_layout = 1;     // an index into kDisruptorStickLayouts
    bool has_look_speed = false; int look_speed = 100;       // percent of the D-pad's turn at a full push
    bool has_look_deadzone = false; int look_deadzone = 20;  // percent of the stick's length
    bool has_invert_look = false; bool invert_look = false;
    bool has_analog_movement = false; bool analog_movement = true;
    bool has_vibration = false; bool vibration = false;
    bool has_high_precision_camera = false; bool high_precision_camera = false;
    bool has_field_of_view = false; int field_of_view = kDisruptorFovOriginal;  // percent in settings.toml
    bool has_camera_projection = false; int camera_projection = kDisruptorCameraProjectionDefault;
    bool has_frame_unlock = false; bool frame_unlock = false;
    bool has_skip_intro = false; bool skip_intro = false;
    bool has_fast_disc_reads = false; bool fast_disc_reads = false;
    bool has_mute_in_background = false; bool mute_in_background = false;
    bool has_music_volume = false; int music_volume = kDisruptorVolumeDefault;
    bool has_sound_volume = false; int sound_volume = kDisruptorVolumeDefault;
    bool has_camera_sway = false; int camera_sway = kDisruptorSwayLight;
    bool has_achievements = false; bool achievements = true;  // RetroAchievements with the launcher's account
    bool has_achievements_encore = false; bool achievements_encore = false;
    bool has_achievements_unofficial = false; bool achievements_unofficial = true;
    bool has_achievements_popups = false; bool achievements_popups = true;
    bool has_achievements_popup_time = false; int achievements_popup_time = 3;  // an index into kDisruptorPopupTimes
    bool has_achievements_corner = false; int achievements_corner = 0;  // an index into kDisruptorPopupCorners
    bool has_achievements_progress = false; bool achievements_progress = false;
    bool has_achievements_sound = false; bool achievements_sound = true;
    bool has_bass_cut = false; int bass_cut = 0;  // an index into kDisruptorBassCuts
    bool has_language_disc = false; std::string language_disc;  // image of another region's disc, "" for none
    bool has_language_discs = false; std::vector<std::string> language_discs;  // the ones named before, for a launcher to offer again
    bool has_hud_scale = false; int hud_scale = 100;
    bool has_ambient_occlusion = false; bool ambient_occlusion = true;
    bool has_occlusion_reach = false; int occlusion_reach = 100;       // camera depth units, 50..160
    bool has_occlusion_strength = false; int occlusion_strength = 100; // percent, 0..100
    bool has_smooth_fade = false; bool smooth_fade = false;
    bool has_dynamic_resolution = false; bool dynamic_resolution = false;
    bool has_resolution = false; std::string resolution;  // "1920x1080", "" the desktop's
    bool has_multisampling = false; int multisampling = 0;  // samples a pixel, one of kDisruptorSampleCounts
    bool has_sample_shading = false; bool sample_shading = false;
    bool has_downscale_averaging = false; bool downscale_averaging = false;
    bool has_edge_smoothing = false; bool edge_smoothing = false;
    bool has_gap_filling = false; bool gap_filling = true;
    bool has_depth_sorted_world = false; bool depth_sorted_world = false;
    bool has_facing_sprites = false; bool facing_sprites = false;
    bool has_sprite_depth_read = false; bool sprite_depth_read = true;  // no menu entry: a way out on a driver that misreads
    bool has_movie_filter = false; int movie_filter = 1;  // an index into kDisruptorMovieFilters
    bool has_movie_fill = false; bool movie_fill = true;
    bool has_hd_movies = false; bool hd_movies = false;
    bool has_detailed_logging = false; bool detailed_logging = false;
    bool has_draw_distance = false; int draw_distance = 100;  // percent of the game's own, one of kDisruptorDrawDistances
    bool has_fog_shape = false; int fog_shape = 0;  // an index into kDisruptorFogShapes
    bool has_texture_filtering = false; int texture_filtering = 0;  // an index into kDisruptorTextureFilters
    bool has_enhanced_skyboxes = false; bool enhanced_skyboxes = true;
    // The Experimental tab's lighting, amounts in percent. The sun is the second mission's, the one open level with one.
    bool has_probe_lighting = false; bool probe_lighting = false;
    bool has_probe_strength = false; int probe_strength = 100;
    bool has_dynamic_shadows = false; bool dynamic_shadows = false;
    bool has_shadow_strength = false; int shadow_strength = 180;  // 0..400
    bool has_shadow_fill = false; int shadow_fill = 50;  // 0..100
    bool has_shadow_underneath = false; int shadow_underneath = 100;
    bool has_shot_lights = false; bool shot_lights = false;
    bool has_shot_light_strength = false; int shot_light_strength = 100;
    bool has_sun_lighting = false; bool sun_lighting = false;
    bool has_sun_turn = false; int sun_turn = 0;              // degrees the found sun is turned round, 0..360
    bool has_sun_raise = false; int sun_raise = 0;            // degrees it is raised, -45..45
    std::map<int, SkyLightOffset> sky_light_offsets;          // per-mission turn and raise in degrees
    bool has_air_light = false; bool air_light = false;       // light scattered in the air
    bool has_air_open = false; bool air_open = false;         // sunlit air in the open as haze too
    bool has_air_haze = false; int air_haze = 200;            // percent, 0..400, as the next three
    bool has_air_sun = false; int air_sun = 200;
    bool has_air_lamps = false; int air_lamps = 50;
    bool has_air_shots = false; int air_shots = 100;
    // An index into kDisruptorDiagnosticViews. A session's own: at start only a capsule's replay takes it from the file.
    bool has_diagnostic_view = false; int diagnostic_view = 0;
};
inline constexpr const char* kDisruptorDiagnosticViews[] = {"off", "shading", "depth", "normals", "fade", "mesh", "uv", "zbuffer"};
inline constexpr int kDisruptorDiagnosticViewCount = 8;
inline constexpr int kDisruptorSampleCounts[] = {0, 2, 4, 8};
inline constexpr int kDisruptorDrawDistances[] = {100, 125, 150, 200};
inline constexpr const char* kDisruptorFogShapes[] = {"even", "soft", "late"};
inline constexpr int kDisruptorFogShapeCount = 3;
inline constexpr const char* kDisruptorTextureFilters[] = {"nearest", "bilinear", "trilinear", "anisotropic_2x",
                                                           "anisotropic_4x", "anisotropic_8x", "anisotropic_16x", "xbr"};
inline constexpr int kDisruptorTextureFilterCount = 8;
// Each one's renderer filter (PSX_TEXTURE_FILTER_*), mip levels from the footprint and anisotropy.
struct DisruptorTextureFilter { int filter, levels, anisotropy; };
inline constexpr DisruptorTextureFilter kDisruptorTextureFilterModes[] = {{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {1, 1, 2},
                                                                           {1, 1, 4}, {1, 1, 8}, {1, 1, 16}, {3, 0, 1}};
// The entry the renderer's state is, or -1 for a state set elsewhere, such as a debug key's stable world.
constexpr int disruptor_texture_filter_index(int filter, int levels, int anisotropy) {
    for (int index = 0; index < kDisruptorTextureFilterCount; ++index) {
        const DisruptorTextureFilter& mode = kDisruptorTextureFilterModes[index];
        if (mode.filter == filter && mode.levels == (levels != 0 ? 1 : 0) && (mode.levels == 0 || mode.anisotropy == anisotropy))
            return index;
    }
    return -1;
}
inline constexpr const char* kDisruptorBassCuts[] = {"original", "reduced", "tv_speaker"};
inline constexpr int kDisruptorBassCutCount = 3;
inline constexpr int kDisruptorBassCutDefault = 1;  // reduced: the owner's choice of 2026-11-03
inline constexpr int kDisruptorPopupTimes[] = {3, 5, 8, 12, 15, 30};  // seconds
inline constexpr int kDisruptorPopupTimeCount = 6;
inline constexpr const char* kDisruptorPopupCorners[] = {"top_right", "top_left", "bottom_right", "bottom_left"};
inline constexpr const char* kDisruptorCrosshairShapes[] = {"dot", "plus", "ring"};
inline constexpr int kDisruptorCrosshairShapeCount = 3;
inline constexpr const char* kDisruptorCrosshairColours[] = {"white", "green", "red", "yellow", "cyan"};
inline constexpr int kDisruptorCrosshairColourCount = 5;
inline constexpr int kDisruptorPopupCornerCount = 4;
inline constexpr const char* kDisruptorMovieFilters[] = {"original", "smooth"};
inline constexpr int kDisruptorMovieFilterCount = 2;
inline constexpr const char* kDisruptorStickLayouts[] = {"classic", "dual_analog", "southpaw"};
inline constexpr int kDisruptorStickLayoutCount = 3;
inline constexpr int kDisruptorLookSpeedLowest = 25, kDisruptorLookSpeedHighest = 300;
inline constexpr int kDisruptorLookDeadzoneHighest = 50;

}  // namespace PSXRecompV4

#endif
