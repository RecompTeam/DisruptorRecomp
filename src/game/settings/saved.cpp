#include "config_loader.h"
#include "game/session/mission_select.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <iomanip>
#include <limits>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

// Defined as the framework's reader defines it: toml11's inline code must be one in a program.
#define TOML11_USE_UNRELEASED_TOML_FEATURES
#include "toml.hpp"

namespace PSXRecompV4 {
namespace {

bool valid_sky_light_offset(SkyLightOffset offset) {
    return offset.turn >= 0 && offset.turn <= 360 && offset.raise >= -45 && offset.raise <= 45;
}

} // namespace

void read_game_user_settings(const toml::value& doc, UserSettings& s) {
    auto try_get = [](auto&& fn) { try { fn(); } catch (const std::exception&) {} };
    if (doc.contains("disruptor")) {
        const toml::value& d = toml::find(doc, "disruptor");
        if (d.contains("settings_menu_size")) try_get([&]{
            const auto size = toml::find<std::vector<int>>(d, "settings_menu_size");
            if (size.size() == 2 && size[0] > 0 && size[1] > 0) s.settings_menu_size = {size[0], size[1]};
        });
        if (d.contains("mouse_aim")) try_get([&]{
            s.mouse_aim = toml::find<bool>(d, "mouse_aim");
            s.has_mouse_aim = true;
        });
        if (d.contains("hide_mouse_cursor")) try_get([&]{
            s.hide_mouse_cursor = toml::find<bool>(d, "hide_mouse_cursor");
            s.has_hide_mouse_cursor = true;
        });
        if (d.contains("auto_switch_weapons")) try_get([&]{
            s.auto_switch_weapons = toml::find<bool>(d, "auto_switch_weapons");
            s.has_auto_switch_weapons = true;
        });
        if (d.contains("mouse_wheel_switching")) try_get([&]{
            s.mouse_wheel_switching = toml::find<bool>(d, "mouse_wheel_switching");
            s.has_mouse_wheel_switching = true;
        });
        if (d.contains("modern_controls")) try_get([&]{
            s.modern_controls = toml::find<bool>(d, "modern_controls");
            s.has_modern_controls = true;
        });
        if (d.contains("selection_wheels")) try_get([&]{
            s.selection_wheels = toml::find<bool>(d, "selection_wheels");
            s.has_selection_wheels = true;
        });
        if (d.contains("number_keys")) try_get([&]{
            s.number_keys = toml::find<bool>(d, "number_keys");
            s.has_number_keys = true;
        });
        if (d.contains("psionic_keys_use")) try_get([&]{
            s.psionic_keys_use = toml::find<bool>(d, "psionic_keys_use");
            s.has_psionic_keys_use = true;
        });
        for (const auto& entry : {std::pair{"weapon_keys", &s.weapon_keys}, std::pair{"weapon_keys_second", &s.weapon_keys_second},
                                  std::pair{"psionic_keys", &s.psionic_keys}, std::pair{"psionic_keys_second", &s.psionic_keys_second}})
            if (d.contains(entry.first)) try_get([&]{
                *entry.second = toml::find<std::vector<std::string>>(d, entry.first);
                s.has_pick_keys = true;
            });
        if (d.contains("key_second")) try_get([&]{
            s.key_second = toml::find<std::vector<std::string>>(d, "key_second");
            s.has_key_second = true;
        });
        if (d.contains("horizontal_sensitivity")) try_get([&]{
            double n = 0.0;
            try {
                n = toml::find<double>(d, "horizontal_sensitivity");
            } catch (const std::exception&) {
                n = static_cast<double>(
                    toml::find<int64_t>(d, "horizontal_sensitivity"));
            }
            if (std::isfinite(n) && n >= 0.005 && n <= 2.0) {
                s.horizontal_sensitivity = n;
                s.has_horizontal_sensitivity = true;
            }
        });
        if (d.contains("invert_horizontal")) try_get([&]{
            s.invert_horizontal = toml::find<bool>(d, "invert_horizontal");
            s.has_invert_horizontal = true;
        });
        if (d.contains("vertical_look")) try_get([&]{
            s.vertical_look = toml::find<bool>(d, "vertical_look");
            s.has_vertical_look = true;
        });
        if (d.contains("vertical_sensitivity")) try_get([&]{
            double n = 0.0;
            try {
                n = toml::find<double>(d, "vertical_sensitivity");
            } catch (const std::exception&) {
                n = static_cast<double>(
                    toml::find<int64_t>(d, "vertical_sensitivity"));
            }
            if (std::isfinite(n) && n >= 0.005 && n <= 2.0) {
                s.vertical_sensitivity = n;
                s.has_vertical_sensitivity = true;
            }
        });
        if (d.contains("invert_vertical")) try_get([&]{
            s.invert_vertical = toml::find<bool>(d, "invert_vertical");
            s.has_invert_vertical = true;
        });
        if (d.contains("auto_aim")) try_get([&]{
            s.auto_aim = toml::find<bool>(d, "auto_aim");
            s.has_auto_aim = true;
        });
        if (d.contains("crosshair")) try_get([&]{
            s.crosshair = toml::find<bool>(d, "crosshair");
            s.has_crosshair = true;
        });
        if (d.contains("crosshair_shape")) try_get([&]{
            const std::string shape = toml::find<std::string>(d, "crosshair_shape");
            for (int index = 0; index < kDisruptorCrosshairShapeCount; ++index) {
                if (shape == kDisruptorCrosshairShapes[index]) {
                    s.crosshair_shape = index;
                    s.has_crosshair_shape = true;
                }
            }
        });
        if (d.contains("crosshair_size")) try_get([&]{
            const int size = toml::find<int>(d, "crosshair_size");
            if (size >= 50 && size <= 300) {
                s.crosshair_size = size;
                s.has_crosshair_size = true;
            }
        });
        if (d.contains("crosshair_colour")) try_get([&]{
            const std::string colour = toml::find<std::string>(d, "crosshair_colour");
            for (int index = 0; index < kDisruptorCrosshairColourCount; ++index) {
                if (colour == kDisruptorCrosshairColours[index]) {
                    s.crosshair_colour = index;
                    s.has_crosshair_colour = true;
                }
            }
        });
        if (d.contains("crosshair_opacity")) try_get([&]{
            const int opacity = toml::find<int>(d, "crosshair_opacity");
            if (opacity >= 20 && opacity <= 100) {
                s.crosshair_opacity = opacity;
                s.has_crosshair_opacity = true;
            }
        });
        if (d.contains("impact_indicator")) try_get([&]{
            s.impact_indicator = toml::find<bool>(d, "impact_indicator");
            s.has_impact_indicator = true;
        });
        if (d.contains("impact_size")) try_get([&]{
            const int size = toml::find<int>(d, "impact_size");
            if (size >= 50 && size <= 300) { s.impact_size = size; s.has_impact_size = true; }
        });
        if (d.contains("impact_colour")) try_get([&]{
            const std::string colour = toml::find<std::string>(d, "impact_colour");
            for (int index = 0; index < kDisruptorCrosshairColourCount; ++index) {
                if (colour == kDisruptorCrosshairColours[index]) {
                    s.impact_colour = index;
                    s.has_impact_colour = true;
                }
            }
        });
        if (d.contains("impact_opacity")) try_get([&]{
            const int opacity = toml::find<int>(d, "impact_opacity");
            if (opacity >= 10 && opacity <= 100) { s.impact_opacity = opacity; s.has_impact_opacity = true; }
        });
        // A legacy enabled marker inherited the centre style and used 60% of its alpha.
        if (s.has_impact_indicator && s.impact_indicator && !s.has_impact_size && !s.has_impact_colour && !s.has_impact_opacity &&
            !d.contains("impact_size") &&
            !d.contains("impact_colour") && !d.contains("impact_opacity")) {
            s.impact_size = s.crosshair_size;
            s.impact_colour = s.crosshair_colour;
            s.impact_opacity = static_cast<int>(std::lround(0.6 * s.crosshair_opacity));
            s.has_impact_size = s.has_impact_colour = s.has_impact_opacity = true;
        }
        if (d.contains("separate_vertical_speed")) try_get([&]{
            s.separate_vertical_speed = toml::find<bool>(d, "separate_vertical_speed");
            s.has_separate_vertical_speed = true;
        });
        if (d.contains("high_precision_camera")) try_get([&]{
            s.high_precision_camera = toml::find<bool>(d, "high_precision_camera");
            s.has_high_precision_camera = true;
        });
        if (d.contains("geometry_correction")) try_get([&]{
            s.geometry_correction = toml::find<bool>(d, "geometry_correction");
            s.has_geometry_correction = true;
        });
        if (d.contains("perspective_textures")) try_get([&]{
            s.perspective_textures = toml::find<bool>(d, "perspective_textures");
            s.has_perspective_textures = true;
        });
        if (d.contains("frame_unlock")) try_get([&]{
            s.frame_unlock = toml::find<bool>(d, "frame_unlock");
            s.has_frame_unlock = true;
        });
        if (d.contains("skip_intro")) try_get([&]{
            s.skip_intro = toml::find<bool>(d, "skip_intro");
            s.has_skip_intro = true;
        });
        if (d.contains("render_thread")) try_get([&]{
            s.render_thread = toml::find<bool>(d, "render_thread");
            s.has_render_thread = true;
        });
        if (d.contains("resolution")) try_get([&]{
            s.resolution = toml::find<std::string>(d, "resolution");
            s.has_resolution = true;
        });
        if (d.contains("dynamic_resolution")) try_get([&]{
            s.dynamic_resolution = toml::find<bool>(d, "dynamic_resolution");
            s.has_dynamic_resolution = true;
        });
        if (d.contains("fast_disc_reads")) try_get([&]{
            s.fast_disc_reads = toml::find<bool>(d, "fast_disc_reads");
            s.has_fast_disc_reads = true;
        });
        if (d.contains("mute_in_background")) try_get([&]{
            s.mute_in_background = toml::find<bool>(d, "mute_in_background");
            s.has_mute_in_background = true;
        });
        if (d.contains("music_volume")) try_get([&]{
            const int volume = toml::find<int>(d, "music_volume");
            if (volume >= 0 && volume <= kDisruptorVolumeMaximum) {
                s.music_volume = volume;
                s.has_music_volume = true;
            }
        });
        if (d.contains("sound_volume")) try_get([&]{
            const int volume = toml::find<int>(d, "sound_volume");
            if (volume >= 0 && volume <= kDisruptorVolumeMaximum) {
                s.sound_volume = volume;
                s.has_sound_volume = true;
            }
        });
        if (d.contains("camera_sway")) try_get([&]{
            const int sway = toml::find<int>(d, "camera_sway");
            if (sway >= kDisruptorSwayOff && sway <= kDisruptorSwayNormal) {
                s.camera_sway = sway;
                s.has_camera_sway = true;
            }
        });
        if (d.contains("achievements")) try_get([&]{
            s.achievements = toml::find<bool>(d, "achievements");
            s.has_achievements = true;
        });
        if (d.contains("achievements_encore")) try_get([&]{
            s.achievements_encore = toml::find<bool>(d, "achievements_encore");
            s.has_achievements_encore = true;
        });
        if (d.contains("achievements_unofficial")) try_get([&]{
            s.achievements_unofficial = toml::find<bool>(d, "achievements_unofficial");
            s.has_achievements_unofficial = true;
        });
        if (d.contains("achievements_popups")) try_get([&]{
            s.achievements_popups = toml::find<bool>(d, "achievements_popups");
            s.has_achievements_popups = true;
        });
        if (d.contains("achievements_progress")) try_get([&]{
            s.achievements_progress = toml::find<bool>(d, "achievements_progress");
            s.has_achievements_progress = true;
        });
        if (d.contains("achievements_sound")) try_get([&]{
            s.achievements_sound = toml::find<bool>(d, "achievements_sound");
            s.has_achievements_sound = true;
        });
        if (d.contains("achievements_popup_time")) try_get([&]{
            const int seconds = toml::find<int>(d, "achievements_popup_time");
            for (int index = 0; index < kDisruptorPopupTimeCount; ++index) {
                if (seconds == kDisruptorPopupTimes[index]) {
                    s.achievements_popup_time = index;
                    s.has_achievements_popup_time = true;
                }
            }
        });
        if (d.contains("achievements_corner")) try_get([&]{
            const std::string corner = toml::find<std::string>(d, "achievements_corner");
            for (int index = 0; index < kDisruptorPopupCornerCount; ++index) {
                if (corner == kDisruptorPopupCorners[index]) {
                    s.achievements_corner = index;
                    s.has_achievements_corner = true;
                }
            }
        });
        if (d.contains("stick_layout")) try_get([&]{
            const std::string layout = toml::find<std::string>(d, "stick_layout");
            for (int index = 0; index < kDisruptorStickLayoutCount; ++index) {
                if (layout == kDisruptorStickLayouts[index]) {
                    s.stick_layout = index;
                    s.has_stick_layout = true;
                }
            }
        });
        if (d.contains("look_speed")) try_get([&]{
            const int percent = toml::find<int>(d, "look_speed");
            if (percent >= kDisruptorLookSpeedLowest && percent <= kDisruptorLookSpeedHighest) {
                s.look_speed = percent;
                s.has_look_speed = true;
            }
        });
        if (d.contains("look_deadzone")) try_get([&]{
            const int percent = toml::find<int>(d, "look_deadzone");
            if (percent >= 0 && percent <= kDisruptorLookDeadzoneHighest) {
                s.look_deadzone = percent;
                s.has_look_deadzone = true;
            }
        });
        if (d.contains("invert_look")) try_get([&]{
            s.invert_look = toml::find<bool>(d, "invert_look");
            s.has_invert_look = true;
        });
        if (d.contains("analog_movement")) try_get([&]{
            s.analog_movement = toml::find<bool>(d, "analog_movement");
            s.has_analog_movement = true;
        });
        if (d.contains("vibration")) try_get([&]{
            s.vibration = toml::find<bool>(d, "vibration");
            s.has_vibration = true;
        });
        if (d.contains("bass_cut")) try_get([&]{
            const std::string cut = toml::find<std::string>(d, "bass_cut");
            for (int index = 0; index < kDisruptorBassCutCount; ++index) {
                if (cut == kDisruptorBassCuts[index]) {
                    s.bass_cut = index;
                    s.has_bass_cut = true;
                }
            }
        });
        if (d.contains("language_disc")) try_get([&]{
            s.language_disc = toml::find<std::string>(d, "language_disc");
            s.has_language_disc = true;
        });
        if (d.contains("language_discs")) try_get([&]{
            s.language_discs = toml::find<std::vector<std::string>>(d, "language_discs");
            s.has_language_discs = true;
        });
        if (d.contains("hud_scale")) try_get([&]{
            const int percent = toml::find<int>(d, "hud_scale");
            if (percent >= 50 && percent <= 100) {
                s.hud_scale = percent;
                s.has_hud_scale = true;
            }
        });
        if (d.contains("ambient_occlusion")) try_get([&]{
            s.ambient_occlusion = toml::find<bool>(d, "ambient_occlusion");
            s.has_ambient_occlusion = true;
        });
        if (d.contains("smooth_fade")) try_get([&]{
            s.smooth_fade = toml::find<bool>(d, "smooth_fade");
            s.has_smooth_fade = true;
        });
        if (d.contains("multisampling")) try_get([&]{
            const int read = toml::find<int>(d, "multisampling");
            const int samples = read == 16 ? 8 : read;  // 16 was offered once: 40% more GPU work than 8 at 8x scale, no edge seen
            if (std::ranges::find(kDisruptorSampleCounts, samples) != std::end(kDisruptorSampleCounts)) {
                s.multisampling = samples;
                s.has_multisampling = true;
            }
        });
        if (d.contains("sample_shading")) try_get([&]{
            s.sample_shading = toml::find<bool>(d, "sample_shading");
            s.has_sample_shading = true;
        });
        if (d.contains("downscale_averaging")) try_get([&]{
            s.downscale_averaging = toml::find<bool>(d, "downscale_averaging");
            s.has_downscale_averaging = true;
        });
        if (d.contains("edge_smoothing")) try_get([&]{
            s.edge_smoothing = toml::find<bool>(d, "edge_smoothing");
            s.has_edge_smoothing = true;
        });
        if (d.contains("detailed_logging")) try_get([&]{
            s.detailed_logging = toml::find<bool>(d, "detailed_logging");
            s.has_detailed_logging = true;
        });
        if (d.contains("occlusion_reach")) try_get([&]{
            const int reach = toml::find<int>(d, "occlusion_reach");
            if (reach >= 50 && reach <= 160) {
                s.occlusion_reach = reach;
                s.has_occlusion_reach = true;
            }
        });
        if (d.contains("occlusion_strength")) try_get([&]{
            const int percent = toml::find<int>(d, "occlusion_strength");
            if (percent >= 0 && percent <= 100) {
                s.occlusion_strength = percent;
                s.has_occlusion_strength = true;
            }
        });
        if (d.contains("gap_filling")) try_get([&]{
            s.gap_filling = toml::find<bool>(d, "gap_filling");
            s.has_gap_filling = true;
        });
        if (d.contains("depth_sorted_world")) try_get([&]{
            s.depth_sorted_world = toml::find<bool>(d, "depth_sorted_world");
            s.has_depth_sorted_world = true;
        });
        if (d.contains("facing_sprites")) try_get([&]{
            s.facing_sprites = toml::find<bool>(d, "facing_sprites");
            s.has_facing_sprites = true;
        });
        if (d.contains("sprite_depth_read")) try_get([&]{
            s.sprite_depth_read = toml::find<bool>(d, "sprite_depth_read");
            s.has_sprite_depth_read = true;
        });
        if (d.contains("probe_lighting")) try_get([&]{
            s.probe_lighting = toml::find<bool>(d, "probe_lighting");
            s.has_probe_lighting = true;
        });
        if (d.contains("probe_strength")) try_get([&]{
            const int amount = toml::find<int>(d, "probe_strength");
            if (amount >= 0 && amount <= 200) {
                s.probe_strength = amount;
                s.has_probe_strength = true;
            }
        });
        if (d.contains("field_of_view")) try_get([&]{
            const int amount = toml::find<int>(d, "field_of_view");
            if (amount >= PSXRecompV4::kDisruptorFovMinimum && amount <= PSXRecompV4::kDisruptorFovMaximum) {
                s.field_of_view = amount;
                s.has_field_of_view = true;
            }
        });
        if (d.contains("camera_projection")) try_get([&]{
            const int value = toml::find<int>(d, "camera_projection");
            if (value >= 0 && value <= 2) {
                s.camera_projection = value;
                s.has_camera_projection = true;
            }
        });
        if (d.contains("dynamic_shadows")) try_get([&]{
            s.dynamic_shadows = toml::find<bool>(d, "dynamic_shadows");
            s.has_dynamic_shadows = true;
        });
        if (d.contains("shadow_strength")) try_get([&]{
            const int amount = toml::find<int>(d, "shadow_strength");
            if (amount >= 0 && amount <= 400) {
                s.shadow_strength = amount;
                s.has_shadow_strength = true;
            }
        });
        if (d.contains("shadow_fill")) try_get([&]{
            const int amount = toml::find<int>(d, "shadow_fill");
            if (amount >= 0 && amount <= 100) {
                s.shadow_fill = amount;
                s.has_shadow_fill = true;
            }
        });
        if (d.contains("shadow_underneath")) try_get([&]{
            const int amount = toml::find<int>(d, "shadow_underneath");
            if (amount >= 0 && amount <= 200) {
                s.shadow_underneath = amount;
                s.has_shadow_underneath = true;
            }
        });
        if (d.contains("shot_lights")) try_get([&]{
            s.shot_lights = toml::find<bool>(d, "shot_lights");
            s.has_shot_lights = true;
        });
        if (d.contains("shot_light_strength")) try_get([&]{
            const int amount = toml::find<int>(d, "shot_light_strength");
            if (amount >= 0 && amount <= 400) {
                s.shot_light_strength = amount;
                s.has_shot_light_strength = true;
            }
        });
        if (d.contains("sun_lighting")) try_get([&]{
            s.sun_lighting = toml::find<bool>(d, "sun_lighting");
            s.has_sun_lighting = true;
        });
        if (d.contains("sun_turn")) try_get([&]{
            const int amount = toml::find<int>(d, "sun_turn");
            if (amount >= 0 && amount <= 360) {
                s.sun_turn = amount;
                s.has_sun_turn = true;
            }
        });
        if (d.contains("sun_raise")) try_get([&]{
            const int amount = toml::find<int>(d, "sun_raise");
            if (amount >= -45 && amount <= 45) {
                s.sun_raise = amount;
                s.has_sun_raise = true;
            }
        });
        if (d.contains("sky_light_offsets")) try_get([&]{
            const auto& offsets = toml::find(d, "sky_light_offsets");
            if (!offsets.is_table()) return;
            for (int mission = DISRUPTOR_FIRST_MISSION; mission <= DISRUPTOR_LAST_MISSION; ++mission) {
                const std::string key = std::to_string(mission);
                if (!offsets.contains(key)) continue;
                try_get([&]{
                    const auto angles = toml::find<std::vector<int>>(offsets, key);
                    if (angles.size() != 2) return;
                    const SkyLightOffset offset{angles[0], angles[1]};
                    if (valid_sky_light_offset(offset)) s.sky_light_offsets[mission] = offset;
                });
            }
        });
        if (d.contains("air_light")) try_get([&]{
            s.air_light = toml::find<bool>(d, "air_light");
            s.has_air_light = true;
        });
        if (d.contains("air_open")) try_get([&]{
            s.air_open = toml::find<bool>(d, "air_open");
            s.has_air_open = true;
        });
        if (d.contains("air_haze")) try_get([&]{
            const int amount = toml::find<int>(d, "air_haze");
            if (amount >= 0 && amount <= 400) {
                s.air_haze = amount;
                s.has_air_haze = true;
            }
        });
        if (d.contains("air_sun")) try_get([&]{
            const int amount = toml::find<int>(d, "air_sun");
            if (amount >= 0 && amount <= 400) {
                s.air_sun = amount;
                s.has_air_sun = true;
            }
        });
        if (d.contains("air_lamps")) try_get([&]{
            const int amount = toml::find<int>(d, "air_lamps");
            if (amount >= 0 && amount <= 400) {
                s.air_lamps = amount;
                s.has_air_lamps = true;
            }
        });
        if (d.contains("air_shots")) try_get([&]{
            const int amount = toml::find<int>(d, "air_shots");
            if (amount >= 0 && amount <= 400) {
                s.air_shots = amount;
                s.has_air_shots = true;
            }
        });
        if (d.contains("movie_fill")) try_get([&]{
            s.movie_fill = toml::find<bool>(d, "movie_fill");
            s.has_movie_fill = true;
        });
        if (d.contains("hd_movies")) try_get([&]{
            s.hd_movies = toml::find<bool>(d, "hd_movies");
            s.has_hd_movies = true;
        });
        /* The switch movie_filter replaced: off keeps the movies as they are, on takes the filter's default. */
        if (d.contains("smooth_movies") && !d.contains("movie_filter")) try_get([&]{
            if (!toml::find<bool>(d, "smooth_movies")) {
                s.movie_filter = 0;
                s.has_movie_filter = true;
            }
        });
        if (d.contains("movie_filter")) try_get([&]{
            const std::string filter = toml::find<std::string>(d, "movie_filter");
            for (int index = 0; index < kDisruptorMovieFilterCount; ++index) {
                if (filter == kDisruptorMovieFilters[index]) {
                    s.movie_filter = index;
                    s.has_movie_filter = true;
                }
            }
        });
        if (d.contains("draw_distance")) try_get([&]{
            int percent = toml::find<int>(d, "draw_distance");
            /* 250 and 300 were choices once: a file naming them draws at the longest kept. */
            if (percent == 250 || percent == 300) percent = kDisruptorDrawDistances[std::size(kDisruptorDrawDistances) - 1];
            if (std::ranges::find(kDisruptorDrawDistances, percent) != std::end(kDisruptorDrawDistances)) {
                s.draw_distance = percent;
                s.has_draw_distance = true;
            }
        });
        if (d.contains("fog_shape")) try_get([&]{
            const std::string shape = toml::find<std::string>(d, "fog_shape");
            for (int index = 0; index < kDisruptorFogShapeCount; ++index) {
                if (shape == kDisruptorFogShapes[index]) {
                    s.fog_shape = index;
                    s.has_fog_shape = true;
                }
            }
        });
        if (d.contains("texture_filtering")) try_get([&]{
            const std::string filter = toml::find<std::string>(d, "texture_filtering");
            for (int index = 0; index < kDisruptorTextureFilterCount; ++index) {
                if (filter == kDisruptorTextureFilters[index]) {
                    s.texture_filtering = index;
                    s.has_texture_filtering = true;
                }
            }
        });
        if (d.contains("enhanced_skyboxes")) try_get([&]{
            s.enhanced_skyboxes = toml::find<bool>(d, "enhanced_skyboxes");
            s.has_enhanced_skyboxes = true;
        });
        if (d.contains("diagnostic_view")) try_get([&]{
            const std::string view = toml::find<std::string>(d, "diagnostic_view");
            for (int index = 0; index < kDisruptorDiagnosticViewCount; ++index) {
                if (view == kDisruptorDiagnosticViews[index]) {
                    s.diagnostic_view = index;
                    s.has_diagnostic_view = true;
                }
            }
        });
    }
}

void write_game_user_settings(std::ostream& f, const UserSettings& s) {
    auto quoted = [](const std::string& text) {
        std::string out = "\"";
        for (const char letter : text) {
            const unsigned code = static_cast<unsigned char>(letter);
            char escape[8];
            if (letter == '\\' || letter == '"') std::snprintf(escape, sizeof(escape), "\\%c", letter);
            else if (code < 0x20 || code == 0x7F) std::snprintf(escape, sizeof(escape), "\\u%04X", code);
            else std::snprintf(escape, sizeof(escape), "%c", letter);
            out += escape;
        }
        return out + "\"";
    };

    const auto [menu_width, menu_height] = s.settings_menu_size;
    const bool menu_size_saved = menu_width > 0 && menu_height > 0;
    if (s.has_mouse_aim || s.has_hide_mouse_cursor || s.has_mouse_wheel_switching || s.has_modern_controls || s.has_selection_wheels || s.has_number_keys || s.has_pick_keys ||
        s.has_key_second || s.has_psionic_keys_use || s.has_auto_switch_weapons || menu_size_saved ||
        s.has_horizontal_sensitivity || s.has_invert_horizontal ||
        s.has_vertical_look || s.has_vertical_sensitivity ||
        s.has_invert_vertical || s.has_auto_aim || s.has_crosshair || s.has_crosshair_shape || s.has_crosshair_size ||
        s.has_crosshair_colour || s.has_crosshair_opacity || s.has_impact_indicator || s.has_impact_size ||
        s.has_impact_colour || s.has_impact_opacity || s.has_separate_vertical_speed ||
        s.has_stick_layout || s.has_look_speed || s.has_look_deadzone || s.has_invert_look || s.has_analog_movement || s.has_vibration ||
        s.has_field_of_view || s.has_camera_projection || s.has_probe_lighting || s.has_probe_strength ||
        s.has_dynamic_shadows || s.has_shadow_strength || s.has_shadow_fill || s.has_shadow_underneath ||
        s.has_shot_lights || s.has_shot_light_strength || s.has_sun_lighting || s.has_sun_turn ||
        s.has_sun_raise || !s.sky_light_offsets.empty() ||
        s.has_air_light || s.has_air_open || s.has_air_haze || s.has_air_sun || s.has_air_lamps || s.has_air_shots ||
        s.has_dynamic_resolution || s.has_resolution || s.has_render_thread ||
        s.has_high_precision_camera || s.has_geometry_correction ||
        s.has_perspective_textures || s.has_frame_unlock ||
        s.has_ambient_occlusion || s.has_occlusion_reach || s.has_occlusion_strength || s.has_smooth_fade ||
        s.has_multisampling || s.has_sample_shading || s.has_downscale_averaging || s.has_edge_smoothing ||
        s.has_gap_filling || s.has_depth_sorted_world || s.has_facing_sprites || s.has_sprite_depth_read || s.has_movie_filter || s.has_movie_fill || s.has_hd_movies || s.has_draw_distance || s.has_fog_shape || s.has_texture_filtering || s.has_enhanced_skyboxes || s.has_diagnostic_view || s.has_detailed_logging ||
        s.has_language_discs || s.has_mute_in_background || s.has_achievements || s.has_bass_cut ||
        s.has_music_volume || s.has_sound_volume || s.has_camera_sway ||
        s.has_achievements_encore || s.has_achievements_unofficial || s.has_achievements_popups || s.has_achievements_progress || s.has_achievements_sound || s.has_achievements_popup_time || s.has_achievements_corner ||
        s.has_language_disc || s.has_skip_intro || s.has_fast_disc_reads ||
        s.has_hud_scale) {
        f << "\n[disruptor]\n";
        if (menu_size_saved)
            f << "settings_menu_size = [" << menu_width << ", " << menu_height << "]\n";
        if (s.has_mouse_aim)
            f << "mouse_aim = " << (s.mouse_aim ? "true" : "false") << "\n";
        if (s.has_hide_mouse_cursor)
            f << "hide_mouse_cursor = " << (s.hide_mouse_cursor ? "true" : "false") << "\n";
        if (s.has_auto_switch_weapons)
            f << "auto_switch_weapons = " << (s.auto_switch_weapons ? "true" : "false") << "\n";
        if (s.has_mouse_wheel_switching)
            f << "mouse_wheel_switching = " << (s.mouse_wheel_switching ? "true" : "false") << "\n";
        if (s.has_modern_controls)
            f << "modern_controls = " << (s.modern_controls ? "true" : "false") << "\n";
        if (s.has_selection_wheels)
            f << "selection_wheels = " << (s.selection_wheels ? "true" : "false") << "\n";
        if (s.has_number_keys)
            f << "number_keys = " << (s.number_keys ? "true" : "false") << "\n";
        if (s.has_psionic_keys_use)
            f << "psionic_keys_use = " << (s.psionic_keys_use ? "true" : "false") << "\n";
        if (s.has_pick_keys) {
            for (const auto& [name, list] : {std::pair{"weapon_keys", &s.weapon_keys}, std::pair{"weapon_keys_second", &s.weapon_keys_second},
                                             std::pair{"psionic_keys", &s.psionic_keys}, std::pair{"psionic_keys_second", &s.psionic_keys_second}}) {
                f << name << " = [";
                for (size_t index = 0; index < list->size(); ++index) f << (index ? ", " : "") << quoted((*list)[index]);
                f << "]\n";
            }
        }
        if (s.has_key_second) {
            f << "key_second = [";
            for (size_t index = 0; index < s.key_second.size(); ++index) f << (index ? ", " : "") << quoted(s.key_second[index]);
            f << "]\n";
        }
        if (s.has_horizontal_sensitivity &&
            std::isfinite(s.horizontal_sensitivity) &&
            s.horizontal_sensitivity >= 0.005 &&
            s.horizontal_sensitivity <= 2.0) {
            f << "horizontal_sensitivity = "
              << std::setprecision(std::numeric_limits<double>::max_digits10)
              << s.horizontal_sensitivity << "\n";
        }
        if (s.has_invert_horizontal)
            f << "invert_horizontal = " << (s.invert_horizontal ? "true" : "false") << "\n";
        if (s.has_vertical_look)
            f << "vertical_look = " << (s.vertical_look ? "true" : "false") << "\n";
        if (s.has_vertical_sensitivity &&
            std::isfinite(s.vertical_sensitivity) &&
            s.vertical_sensitivity >= 0.005 &&
            s.vertical_sensitivity <= 2.0) {
            f << "vertical_sensitivity = "
              << std::setprecision(std::numeric_limits<double>::max_digits10)
              << s.vertical_sensitivity << "\n";
        }
        if (s.has_invert_vertical)
            f << "invert_vertical = " << (s.invert_vertical ? "true" : "false") << "\n";
        if (s.has_auto_aim) f << "auto_aim = " << (s.auto_aim ? "true" : "false") << "\n";
        if (s.has_crosshair) f << "crosshair = " << (s.crosshair ? "true" : "false") << "\n";
        if (s.has_crosshair_shape && s.crosshair_shape >= 0 && s.crosshair_shape < kDisruptorCrosshairShapeCount)
            f << "crosshair_shape = " << quoted(kDisruptorCrosshairShapes[s.crosshair_shape]) << "\n";
        if (s.has_crosshair_size && s.crosshair_size >= 50 && s.crosshair_size <= 300)
            f << "crosshair_size = " << s.crosshair_size << "\n";
        if (s.has_crosshair_colour && s.crosshair_colour >= 0 && s.crosshair_colour < kDisruptorCrosshairColourCount)
            f << "crosshair_colour = " << quoted(kDisruptorCrosshairColours[s.crosshair_colour]) << "\n";
        if (s.has_crosshair_opacity && s.crosshair_opacity >= 20 && s.crosshair_opacity <= 100)
            f << "crosshair_opacity = " << s.crosshair_opacity << "\n";
        if (s.has_impact_indicator)
            f << "impact_indicator = " << (s.impact_indicator ? "true" : "false") << "\n";
        if (s.has_impact_size && s.impact_size >= 50 && s.impact_size <= 300)
            f << "impact_size = " << s.impact_size << "\n";
        if (s.has_impact_colour && s.impact_colour >= 0 && s.impact_colour < kDisruptorCrosshairColourCount)
            f << "impact_colour = " << quoted(kDisruptorCrosshairColours[s.impact_colour]) << "\n";
        if (s.has_impact_opacity && s.impact_opacity >= 10 && s.impact_opacity <= 100)
            f << "impact_opacity = " << s.impact_opacity << "\n";
        if (s.has_separate_vertical_speed)
            f << "separate_vertical_speed = " << (s.separate_vertical_speed ? "true" : "false") << "\n";
        if (s.has_stick_layout && s.stick_layout >= 0 && s.stick_layout < kDisruptorStickLayoutCount)
            f << "stick_layout = " << quoted(kDisruptorStickLayouts[s.stick_layout]) << "\n";
        if (s.has_look_speed && s.look_speed >= kDisruptorLookSpeedLowest && s.look_speed <= kDisruptorLookSpeedHighest)
            f << "look_speed = " << s.look_speed << "\n";
        if (s.has_look_deadzone && s.look_deadzone >= 0 && s.look_deadzone <= kDisruptorLookDeadzoneHighest)
            f << "look_deadzone = " << s.look_deadzone << "\n";
        if (s.has_invert_look)
            f << "invert_look = " << (s.invert_look ? "true" : "false") << "\n";
        if (s.has_analog_movement)
            f << "analog_movement = " << (s.analog_movement ? "true" : "false") << "\n";
        if (s.has_vibration)
            f << "vibration = " << (s.vibration ? "true" : "false") << "\n";
        if (s.has_high_precision_camera)
            f << "high_precision_camera = " << (s.high_precision_camera ? "true" : "false") << "\n";
        if (s.has_geometry_correction)
            f << "geometry_correction = " << (s.geometry_correction ? "true" : "false") << "\n";
        if (s.has_perspective_textures)
            f << "perspective_textures = " << (s.perspective_textures ? "true" : "false") << "\n";
        if (s.has_frame_unlock)
            f << "frame_unlock = " << (s.frame_unlock ? "true" : "false") << "\n";
        if (s.has_skip_intro)
            f << "skip_intro = " << (s.skip_intro ? "true" : "false") << "\n";
        if (s.has_render_thread)
            f << "render_thread = " << (s.render_thread ? "true" : "false") << "\n";
        if (s.has_resolution)
            f << "resolution = " << quoted(s.resolution) << "\n";
        if (s.has_dynamic_resolution)
            f << "dynamic_resolution = " << (s.dynamic_resolution ? "true" : "false") << "\n";
        if (s.has_fast_disc_reads)
            f << "fast_disc_reads = " << (s.fast_disc_reads ? "true" : "false") << "\n";
        if (s.has_mute_in_background)
            f << "mute_in_background = " << (s.mute_in_background ? "true" : "false") << "\n";
        if (s.has_music_volume && s.music_volume >= 0 && s.music_volume <= kDisruptorVolumeMaximum)
            f << "music_volume = " << s.music_volume << "\n";
        if (s.has_sound_volume && s.sound_volume >= 0 && s.sound_volume <= kDisruptorVolumeMaximum)
            f << "sound_volume = " << s.sound_volume << "\n";
        if (s.has_camera_sway && s.camera_sway >= kDisruptorSwayOff && s.camera_sway <= kDisruptorSwayNormal)
            f << "camera_sway = " << s.camera_sway << "\n";
        if (s.has_achievements)
            f << "achievements = " << (s.achievements ? "true" : "false") << "\n";
        if (s.has_achievements_encore)
            f << "achievements_encore = " << (s.achievements_encore ? "true" : "false") << "\n";
        if (s.has_achievements_unofficial)
            f << "achievements_unofficial = " << (s.achievements_unofficial ? "true" : "false") << "\n";
        if (s.has_achievements_popups)
            f << "achievements_popups = " << (s.achievements_popups ? "true" : "false") << "\n";
        if (s.has_achievements_progress)
            f << "achievements_progress = " << (s.achievements_progress ? "true" : "false") << "\n";
        if (s.has_achievements_sound)
            f << "achievements_sound = " << (s.achievements_sound ? "true" : "false") << "\n";
        if (s.has_achievements_popup_time && s.achievements_popup_time >= 0 &&
            s.achievements_popup_time < kDisruptorPopupTimeCount)
            f << "achievements_popup_time = " << kDisruptorPopupTimes[s.achievements_popup_time] << "\n";
        if (s.has_achievements_corner && s.achievements_corner >= 0 &&
            s.achievements_corner < kDisruptorPopupCornerCount)
            f << "achievements_corner = " << quoted(kDisruptorPopupCorners[s.achievements_corner]) << "\n";
        if (s.has_bass_cut && s.bass_cut >= 0 && s.bass_cut < kDisruptorBassCutCount)
            f << "bass_cut = " << quoted(kDisruptorBassCuts[s.bass_cut]) << "\n";
        if (s.has_language_disc)
            f << "language_disc = " << quoted(s.language_disc) << "\n";
        if (s.has_language_discs) {
            f << "language_discs = [";
            for (size_t index = 0; index < s.language_discs.size(); ++index)
                f << (index ? ", " : "") << quoted(s.language_discs[index]);
            f << "]\n";
        }
        if (s.has_hud_scale && s.hud_scale >= 50 && s.hud_scale <= 100)
            f << "hud_scale = " << s.hud_scale << "\n";
        if (s.has_ambient_occlusion)
            f << "ambient_occlusion = " << (s.ambient_occlusion ? "true" : "false") << "\n";
        if (s.has_occlusion_reach && s.occlusion_reach >= 50 && s.occlusion_reach <= 160)
            f << "occlusion_reach = " << s.occlusion_reach << "\n";
        if (s.has_occlusion_strength && s.occlusion_strength >= 0 && s.occlusion_strength <= 100)
            f << "occlusion_strength = " << s.occlusion_strength << "\n";
        if (s.has_smooth_fade)
            f << "smooth_fade = " << (s.smooth_fade ? "true" : "false") << "\n";
        if (s.has_multisampling)
            f << "multisampling = " << s.multisampling << "\n";
        if (s.has_sample_shading)
            f << "sample_shading = " << (s.sample_shading ? "true" : "false") << "\n";
        if (s.has_downscale_averaging)
            f << "downscale_averaging = " << (s.downscale_averaging ? "true" : "false") << "\n";
        if (s.has_edge_smoothing)
            f << "edge_smoothing = " << (s.edge_smoothing ? "true" : "false") << "\n";
        if (s.has_detailed_logging)
            f << "detailed_logging = " << (s.detailed_logging ? "true" : "false") << "\n";
        if (s.has_gap_filling)
            f << "gap_filling = " << (s.gap_filling ? "true" : "false") << "\n";
        if (s.has_depth_sorted_world)
            f << "depth_sorted_world = " << (s.depth_sorted_world ? "true" : "false") << "\n";
        if (s.has_facing_sprites)
            f << "facing_sprites = " << (s.facing_sprites ? "true" : "false") << "\n";
        if (s.has_sprite_depth_read)
            f << "sprite_depth_read = " << (s.sprite_depth_read ? "true" : "false") << "\n";
        if (s.has_field_of_view && s.field_of_view >= PSXRecompV4::kDisruptorFovMinimum &&
            s.field_of_view <= PSXRecompV4::kDisruptorFovMaximum)
            f << "field_of_view = " << s.field_of_view << "\n";
        if (s.has_camera_projection && s.camera_projection >= 0 && s.camera_projection <= 2)
            f << "camera_projection = " << s.camera_projection << "\n";
        if (s.has_probe_lighting)
            f << "probe_lighting = " << (s.probe_lighting ? "true" : "false") << "\n";
        if (s.has_probe_strength && s.probe_strength >= 0 && s.probe_strength <= 200)
            f << "probe_strength = " << s.probe_strength << "\n";
        if (s.has_dynamic_shadows)
            f << "dynamic_shadows = " << (s.dynamic_shadows ? "true" : "false") << "\n";
        if (s.has_shadow_strength && s.shadow_strength >= 0 && s.shadow_strength <= 400)
            f << "shadow_strength = " << s.shadow_strength << "\n";
        if (s.has_shadow_fill && s.shadow_fill >= 0 && s.shadow_fill <= 100)
            f << "shadow_fill = " << s.shadow_fill << "\n";
        if (s.has_shadow_underneath && s.shadow_underneath >= 0 && s.shadow_underneath <= 200)
            f << "shadow_underneath = " << s.shadow_underneath << "\n";
        if (s.has_shot_lights)
            f << "shot_lights = " << (s.shot_lights ? "true" : "false") << "\n";
        if (s.has_shot_light_strength && s.shot_light_strength >= 0 && s.shot_light_strength <= 400)
            f << "shot_light_strength = " << s.shot_light_strength << "\n";
        if (s.has_sun_lighting)
            f << "sun_lighting = " << (s.sun_lighting ? "true" : "false") << "\n";
        if (s.has_sun_turn && s.sun_turn >= 0 && s.sun_turn <= 360)
            f << "sun_turn = " << s.sun_turn << "\n";
        if (s.has_sun_raise && s.sun_raise >= -45 && s.sun_raise <= 45)
            f << "sun_raise = " << s.sun_raise << "\n";
        if (!s.sky_light_offsets.empty()) {
            f << "sky_light_offsets = {";
            const char* separator = "";
            for (const auto& [mission, offset] : s.sky_light_offsets) {
                if (mission < DISRUPTOR_FIRST_MISSION || mission > DISRUPTOR_LAST_MISSION || !valid_sky_light_offset(offset)) continue;
                f << separator << '"' << mission << "\" = [" << offset.turn << ", " << offset.raise << ']';
                separator = ", ";
            }
            f << "}\n";
        }
        if (s.has_air_light)
            f << "air_light = " << (s.air_light ? "true" : "false") << "\n";
        if (s.has_air_open)
            f << "air_open = " << (s.air_open ? "true" : "false") << "\n";
        if (s.has_air_haze && s.air_haze >= 0 && s.air_haze <= 400)
            f << "air_haze = " << s.air_haze << "\n";
        if (s.has_air_sun && s.air_sun >= 0 && s.air_sun <= 400)
            f << "air_sun = " << s.air_sun << "\n";
        if (s.has_air_lamps && s.air_lamps >= 0 && s.air_lamps <= 400)
            f << "air_lamps = " << s.air_lamps << "\n";
        if (s.has_air_shots && s.air_shots >= 0 && s.air_shots <= 400)
            f << "air_shots = " << s.air_shots << "\n";
        if (s.has_movie_fill)
            f << "movie_fill = " << (s.movie_fill ? "true" : "false") << "\n";
        if (s.has_hd_movies)
            f << "hd_movies = " << (s.hd_movies ? "true" : "false") << "\n";
        if (s.has_movie_filter && s.movie_filter >= 0 && s.movie_filter < kDisruptorMovieFilterCount)
            f << "movie_filter = " << quoted(kDisruptorMovieFilters[s.movie_filter]) << "\n";
        if (s.has_draw_distance &&
            std::ranges::find(kDisruptorDrawDistances, s.draw_distance) != std::end(kDisruptorDrawDistances))
            f << "draw_distance = " << s.draw_distance << "\n";
        if (s.has_fog_shape && s.fog_shape >= 0 && s.fog_shape < kDisruptorFogShapeCount)
            f << "fog_shape = " << quoted(kDisruptorFogShapes[s.fog_shape]) << "\n";
        if (s.has_texture_filtering && s.texture_filtering >= 0 && s.texture_filtering < kDisruptorTextureFilterCount)
            f << "texture_filtering = " << quoted(kDisruptorTextureFilters[s.texture_filtering]) << "\n";
        if (s.has_enhanced_skyboxes)
            f << "enhanced_skyboxes = " << (s.enhanced_skyboxes ? "true" : "false") << "\n";
        if (s.has_diagnostic_view && s.diagnostic_view >= 0 && s.diagnostic_view < kDisruptorDiagnosticViewCount)
            f << "diagnostic_view = " << quoted(kDisruptorDiagnosticViews[s.diagnostic_view]) << "\n";
    }
}

}  // namespace PSXRecompV4
