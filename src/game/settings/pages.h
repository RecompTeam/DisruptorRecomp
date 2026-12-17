#pragma once

#include "game/settings/options.h"

#include <algorithm>
#include <cmath>

namespace disruptor::settings {
enum class Page { display, graphics, audio, controls, bindings, system, movies, troubleshooting, achievements };
// A row of the settings pages. The rows of a page are shown in the order they are listed. A row with a group starts a
// group of that name, a row of depth 1 or 2 stands indented under the row it needs, right above it.
struct Placement {
    const char* key;
    Page page;
    const char* group = nullptr;
    int depth = 0;
};

inline constexpr Placement placed[] = {
    {"disruptor.frame_unlock", Page::display, "Frame rate"},
    {"video.frame_interpolation", Page::display},
    {"video.frame_interpolation_fps", Page::display, nullptr, 1},
    {"video.vsync", Page::display},
    {"video.fullscreen", Page::display, "Screen"},
    {"disruptor.resolution", Page::display},
    {"video.aspect_ratio", Page::display},
    {"video.supersampling", Page::display, "Rendering"},
    {"disruptor.dynamic_resolution", Page::display},
    {"disruptor.field_of_view", Page::display, "Camera and HUD"},
    {"disruptor.camera_sway", Page::display},
    {"disruptor.camera_projection", Page::display},
    {"disruptor.hud_scale", Page::display},
    {"disruptor.multisampling", Page::graphics, "Image quality"},
    {"disruptor.texture_filtering", Page::graphics},
    {"disruptor.draw_distance", Page::graphics},
    {"disruptor.enhanced_skyboxes", Page::graphics},
    {"disruptor.facing_sprites", Page::graphics},
    {"disruptor.ambient_occlusion", Page::graphics, "Lighting"},
    {"disruptor.occlusion_reach", Page::graphics, nullptr, 1},
    {"disruptor.occlusion_strength", Page::graphics, nullptr, 1},
    {"disruptor.dynamic_shadows", Page::graphics},
    {"disruptor.shot_lights", Page::graphics},
    {"video.renderer", Page::graphics, "Advanced"},
    {"audio.master_volume", Page::audio, "Volume"},
    {"disruptor.music_volume", Page::audio},
    {"disruptor.sound_volume", Page::audio},
    {"disruptor.bass_cut", Page::audio, "Output"},
    {"disruptor.mute_in_background", Page::audio},
    {"audio.muted", Page::audio},
    {"disruptor.modern_controls", Page::controls, "Gameplay"},
    {"disruptor.auto_switch_weapons", Page::controls},
    {"disruptor.mouse_wheel_switching", Page::controls},
    {"disruptor.number_keys", Page::controls},
    {"disruptor.psionic_keys_use", Page::controls, nullptr, 1},
    {"disruptor.selection_wheels", Page::controls},
    {"disruptor.mouse_aim", Page::controls, "Mouse"},
    {"disruptor.high_precision_camera", Page::controls, nullptr, 1},
    {"disruptor.invert_horizontal", Page::controls, nullptr, 1},
    {"disruptor.horizontal_sensitivity", Page::controls, nullptr, 1},
    {"disruptor.vertical_look", Page::controls},
    {"disruptor.invert_vertical", Page::controls, nullptr, 1},
    {"disruptor.separate_vertical_speed", Page::controls, nullptr, 1},
    {"disruptor.vertical_sensitivity", Page::controls, nullptr, 1},
    {"disruptor.hide_mouse_cursor", Page::controls},
    {"disruptor.stick_layout", Page::controls, "Controller"},
    {"disruptor.look_speed", Page::controls, nullptr, 1},
    {"disruptor.look_deadzone", Page::controls, nullptr, 1},
    {"disruptor.invert_look", Page::controls, nullptr, 1},
    {"controller.deadzone", Page::controls},
    {"disruptor.analog_movement", Page::controls},
    {"disruptor.vibration", Page::controls},
    {"disruptor.auto_aim", Page::controls, "Aiming"},
    {"disruptor.crosshair", Page::controls},
    {"disruptor.crosshair_shape", Page::controls, nullptr, 1},
    {"disruptor.crosshair_size", Page::controls, nullptr, 1},
    {"disruptor.crosshair_colour", Page::controls, nullptr, 1},
    {"disruptor.crosshair_opacity", Page::controls, nullptr, 1},
    {"disruptor.impact_indicator", Page::controls, nullptr, 1},
    {"disruptor.impact_size", Page::controls, nullptr, 2},
    {"disruptor.impact_colour", Page::controls, nullptr, 2},
    {"disruptor.impact_opacity", Page::controls, nullptr, 2},
    {"disruptor.skip_intro", Page::system, "Startup"},
    {"disruptor.movie_filter", Page::movies, "Playback"},
    {"disruptor.movie_fill", Page::movies},
    {"disruptor.hd_movies", Page::movies},
    {"disruptor.detailed_logging", Page::troubleshooting, "Logging"},
    {"disruptor.achievements", Page::achievements, "Unlocks"},
    {"disruptor.achievements_encore", Page::achievements},
    {"disruptor.achievements_unofficial", Page::achievements},
    {"disruptor.achievements_sound", Page::achievements},
    {"disruptor.achievements_popups", Page::achievements, "Notifications"},
    {"disruptor.achievements_popup_time", Page::achievements, nullptr, 1},
    {"disruptor.achievements_corner", Page::achievements},
    {"disruptor.achievements_progress", Page::achievements},
    {"disruptor.render_thread", Page::graphics},
    {"disruptor.geometry_correction", Page::graphics},
    {"disruptor.perspective_textures", Page::graphics},
    {"disruptor.gap_filling", Page::graphics},
    {"disruptor.smooth_fade", Page::graphics},
    {"disruptor.depth_sorted_world", Page::graphics},
    {"disruptor.shot_light_strength", Page::graphics},
    {"disruptor.probe_lighting", Page::graphics},
    {"disruptor.probe_strength", Page::graphics},
    {"disruptor.shadow_strength", Page::graphics},
    {"disruptor.shadow_fill", Page::graphics},
    {"disruptor.shadow_underneath", Page::graphics},
    {"disruptor.sun_lighting", Page::graphics},
    {"disruptor.sun_turn", Page::graphics},
    {"disruptor.sun_raise", Page::graphics},
    {"disruptor.air_light", Page::graphics},
    {"disruptor.air_open", Page::graphics},
    {"disruptor.air_haze", Page::graphics},
    {"disruptor.air_sun", Page::graphics},
    {"disruptor.air_lamps", Page::graphics},
    {"disruptor.air_shots", Page::graphics},
};

constexpr const char* automatic_parent(std::string_view key) {
    if (key == "disruptor.high_precision_camera") return "disruptor.mouse_aim";
    if (key == "disruptor.probe_lighting") return "disruptor.shot_lights";
    if (key == "disruptor.sun_lighting") return "disruptor.dynamic_shadows";
    return nullptr;
}

inline bool player_row(std::string_view key) {
    return !always_enabled(key) && !fixed_player_value(key) && !automatic_parent(key) &&
           (kAirLightControlsVisible || !key.starts_with("disruptor.air_")) &&
           key != "disruptor.sun_turn" && key != "disruptor.sun_raise";
}
// Use one logarithmic sensitivity scale in both interfaces.
inline constexpr int slider_steps = 200;
inline int to_position(const Option& option, int value, int highest) {
    if (option.unit != Unit::thousandths) return value;
    const double span = std::log(static_cast<double>(highest) / option.lowest);
    return static_cast<int>(std::lround(std::log(static_cast<double>(value) / option.lowest) / span * slider_steps));
}

inline int from_position(const Option& option, int position, int highest) {
    if (option.unit != Unit::thousandths) return position;
    if (position == to_position(option, option.initial, highest)) return option.initial;
    const double ratio = static_cast<double>(highest) / option.lowest;
    const double value = option.lowest * std::pow(ratio, static_cast<double>(position) / slider_steps);
    return std::clamp(static_cast<int>(std::lround(value)), option.lowest, highest);
}

} // namespace disruptor::settings
