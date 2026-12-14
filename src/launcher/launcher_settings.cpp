#include "launcher_settings.h"

#include "disc_import.h"
#include "game/frame/present_rate.h"
#include "game/settings/user_folder.h"
#include "platform.h"

#include <algorithm>
#include <cctype>
#include <cwchar>
#include <string_view>
#include <utility>

namespace fs = std::filesystem;
namespace disruptor::launcher {
namespace {
constexpr const wchar_t* pages[] = {L"Display", L"Enhancements", L"Controls", L"Movies", L"Audio", L"Experimental",
                                    L"Troubleshooting", L"Achievements"};
constexpr const char* rate_key = "video.frame_interpolation_fps";
constexpr const char* frames_key = "video.frame_interpolation";

constexpr const char* automatic_parent(std::string_view key) {
    if (key == "disruptor.high_precision_camera") return "disruptor.mouse_aim";
    if (key == "disruptor.probe_lighting") return "disruptor.shot_lights";
    if (key == "disruptor.sun_lighting") return "disruptor.dynamic_shadows";
    return nullptr;
}

constexpr Placement placed[] = {
    {"video.renderer", Page::experimental, "Graphics"},
    {"video.fullscreen", Page::display},
    {"video.vsync", Page::display},
    {"disruptor.resolution", Page::display},
    {"video.aspect_ratio", Page::display},
    {"video.supersampling", Page::display},
    {"disruptor.render_thread", Page::display},
    {"disruptor.hud_scale", Page::display},
    {"disruptor.dynamic_resolution", Page::display},
    {"disruptor.frame_unlock", Page::enhancements, "Frame rate"},
    {"video.frame_interpolation", Page::enhancements},
    {"video.frame_interpolation_fps", Page::enhancements, nullptr, 1},
    {"disruptor.geometry_correction", Page::enhancements},
    {"disruptor.perspective_textures", Page::enhancements},
    {"disruptor.gap_filling", Page::enhancements},
    {"disruptor.smooth_fade", Page::enhancements},
    {"disruptor.draw_distance", Page::enhancements, "Picture"},
    {"disruptor.camera_sway", Page::enhancements},
    {"disruptor.depth_sorted_world", Page::enhancements},
    {"disruptor.multisampling", Page::enhancements},
    {"disruptor.texture_filtering", Page::enhancements},
    {"disruptor.enhanced_skyboxes", Page::enhancements},
    {"disruptor.facing_sprites", Page::enhancements},
    {"disruptor.ambient_occlusion", Page::enhancements, "Shading"},
    {"disruptor.occlusion_reach", Page::enhancements, nullptr, 1},
    {"disruptor.occlusion_strength", Page::enhancements, nullptr, 1},
    {"disruptor.skip_intro", Page::enhancements, "Startup"},
    {"disruptor.modern_controls", Page::controls, "Scheme"},
    {"disruptor.auto_switch_weapons", Page::controls, "Weapons and psionics"},
    {"disruptor.number_keys", Page::controls},
    {"disruptor.psionic_keys_use", Page::controls, nullptr, 1},
    {"disruptor.mouse_aim", Page::controls, "Mouse look"},
    {"disruptor.high_precision_camera", Page::controls, nullptr, 1},
    {"disruptor.invert_horizontal", Page::controls, nullptr, 1},
    {"disruptor.horizontal_sensitivity", Page::controls, nullptr, 1},
    {"disruptor.vertical_look", Page::controls},
    {"disruptor.invert_vertical", Page::controls, nullptr, 1},
    {"disruptor.separate_vertical_speed", Page::controls, nullptr, 1},
    {"disruptor.vertical_sensitivity", Page::controls, nullptr, 1},
    {"disruptor.hide_mouse_cursor", Page::controls},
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
    {"disruptor.mouse_wheel_switching", Page::controls, "Weapons and psionics"},
    {"disruptor.stick_layout", Page::controls, "Gamepad"},
    {"disruptor.look_speed", Page::controls, nullptr, 1},
    {"disruptor.look_deadzone", Page::controls, nullptr, 1},
    {"disruptor.invert_look", Page::controls, nullptr, 1},
    {"controller.deadzone", Page::controls},
    {"disruptor.analog_movement", Page::controls},
    {"disruptor.vibration", Page::controls},
    {"disruptor.movie_filter", Page::movies},
    {"disruptor.movie_fill", Page::movies},
    {"disruptor.hd_movies", Page::movies},
    {"audio.master_volume", Page::audio},
    {"disruptor.music_volume", Page::audio},
    {"disruptor.sound_volume", Page::audio},
    {"disruptor.bass_cut", Page::audio},
    {"disruptor.mute_in_background", Page::audio},
    {"audio.muted", Page::audio},
    {"disruptor.field_of_view", Page::experimental, "Camera"},
    {"disruptor.camera_projection", Page::experimental},
    {"disruptor.shot_lights", Page::experimental, "Dynamic shadows and lighting"},
    {"disruptor.shot_light_strength", Page::experimental, nullptr, 1},
    {"disruptor.probe_lighting", Page::experimental, nullptr, 1},
    {"disruptor.probe_strength", Page::experimental, nullptr, 2},
    {"disruptor.dynamic_shadows", Page::experimental},
    {"disruptor.shadow_strength", Page::experimental, nullptr, 1},
    {"disruptor.shadow_fill", Page::experimental, nullptr, 1},
    {"disruptor.shadow_underneath", Page::experimental, nullptr, 1},
    {"disruptor.sun_lighting", Page::experimental, nullptr, 1},
    {"disruptor.sun_turn", Page::experimental, nullptr, 2},
    {"disruptor.sun_raise", Page::experimental, nullptr, 2},
    {"disruptor.air_light", Page::experimental, nullptr, 1},
    {"disruptor.air_open", Page::experimental, nullptr, 1},
    {"disruptor.air_haze", Page::experimental, nullptr, 1},
    {"disruptor.air_sun", Page::experimental, nullptr, 1},
    {"disruptor.air_lamps", Page::experimental, nullptr, 1},
    {"disruptor.air_shots", Page::experimental, nullptr, 1},
    {"disruptor.selection_wheels", Page::experimental, "Controls"},
    {"disruptor.detailed_logging", Page::troubleshooting, "Logging"},
    {"disruptor.achievements", Page::achievements, "Unlocks"},
    {"disruptor.achievements_encore", Page::achievements},
    {"disruptor.achievements_unofficial", Page::achievements},
    {"disruptor.achievements_sound", Page::achievements},
    {"disruptor.achievements_popups", Page::achievements, "Notifications"},
    {"disruptor.achievements_popup_time", Page::achievements, nullptr, 1},
    {"disruptor.achievements_corner", Page::achievements},
    {"disruptor.achievements_progress", Page::achievements},
};

bool listed(const std::vector<std::string>& discs, const std::string& path) {
    return std::find(discs.begin(), discs.end(), path) != discs.end();
}
} // namespace

ControlsTab controls_tab_of(std::string_view section_key) {
    if (section_key == "disruptor.mouse_aim" || section_key == "disruptor.auto_aim" ||
        section_key == "disruptor.mouse_wheel_switching") return ControlsTab::mouse;
    if (section_key == "disruptor.stick_layout") return ControlsTab::gamepad;
    return ControlsTab::keys;
}

std::span<const Placement> layout() { return placed; }
bool row_shown(std::string_view key) {
    return !settings::always_enabled(key) && !settings::fixed_player_value(key) && !automatic_parent(key) &&
           (settings::kAirLightControlsVisible || !key.starts_with("disruptor.air_")) &&
           key != "disruptor.sun_turn" && key != "disruptor.sun_raise" && key != rate_key;
}
std::vector<int> interpolation_rate_choices(int top, int retained) {
    top = std::clamp(std::max(top, retained), kDisruptorPresentRateLowest, kDisruptorPresentRateHighest);
    std::vector<int> rates;
    for (int rate = kDisruptorPresentRateLowest; rate <= top; rate += 5) rates.push_back(rate);
    for (const int rate : {48, 72, 144, retained, top})
        if (rate >= kDisruptorPresentRateLowest && rate <= top) rates.push_back(rate);
    std::sort(rates.begin(), rates.end());
    rates.erase(std::unique(rates.begin(), rates.end()), rates.end());
    rates.push_back(0);
    return rates;
}
std::span<const wchar_t* const> page_labels() { return pages; }

std::wstring wide(std::string_view utf8_text) {
    std::wstring text;
    const auto byte = [&](std::size_t at) { return static_cast<unsigned char>(utf8_text[at]); };
    for (std::size_t at = 0; at < utf8_text.size();) {
        const unsigned char lead = byte(at);
        const std::size_t length = lead < 0x80 ? 1 : (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF8) == 0xF0 ? 4 : 0;
        char32_t code = length == 1 ? lead : length == 2 ? lead & 0x1Fu : length == 3 ? lead & 0x0Fu : lead & 0x07u;
        bool whole = length > 0 && at + length <= utf8_text.size();
        for (std::size_t next = 1; whole && next < length; ++next) {
            whole = (byte(at + next) & 0xC0) == 0x80;
            code = (code << 6) | (byte(at + next) & 0x3Fu);
        }
        constexpr char32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
        if (!whole || code < least[length] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
            text.push_back(static_cast<wchar_t>(0xFFFD));
            ++at;
            continue;
        }
        if constexpr (sizeof(wchar_t) == 2) {
            if (code >= 0x10000) {
                text.push_back(static_cast<wchar_t>(0xD800 + ((code - 0x10000) >> 10)));
                text.push_back(static_cast<wchar_t>(0xDC00 + ((code - 0x10000) & 0x3FF)));
                at += length;
                continue;
            }
        }
        text.push_back(static_cast<wchar_t>(code));
        at += length;
    }
    return text;
}

std::string narrow(std::wstring_view text) {
    std::string out;
    for (std::size_t at = 0; at < text.size(); ++at) {
        char32_t code = static_cast<char32_t>(text[at]);
        if constexpr (sizeof(wchar_t) == 2) {
            if (code >= 0xD800 && code <= 0xDBFF && at + 1 < text.size() && text[at + 1] >= 0xDC00 && text[at + 1] <= 0xDFFF) {
                code = 0x10000 + ((code - 0xD800) << 10) + (static_cast<char32_t>(text[at + 1]) - 0xDC00);
                ++at;
            }
        }
        if (code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) code = 0xFFFD;
        if (code < 0x80) {
            out.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }
    return out;
}

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::wstring environment_overrides() {
    std::wstring names;
    for (const auto& [name, value] : platform::environment()) {
        std::string upper = name.substr(0, 4);
        for (char& letter : upper) letter = static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
        if (upper != "PSX_") continue;
        if (!names.empty()) names += L", ";
        names += wide(name);
    }
    return names;
}

SettingsFile::SettingsFile(fs::path path, fs::path program) : path_(std::move(path)), program_(std::move(program)) {}

bool SettingsFile::load() {
    settings_ = PSXRecompV4::load_user_settings(path_);
    readable_ = !settings_.parse_error;
    if (!readable_) settings_ = Settings{};
    return readable_;
}

bool SettingsFile::start_over(fs::path& kept) {
    if (load()) return false;
    // One rename that refuses a taken name: a check before it, or a copy and a removal, could each lose a version.
    for (int number = 1; number < 1000; ++number) {
        const std::string suffix = number > 1 ? "-" + std::to_string(number) : std::string();
        kept = path_.parent_path() / from_utf8(utf8(path_.stem()) + ".unreadable" + suffix + utf8(path_.extension()));
        switch (platform::move_new(path_, kept)) {
        case platform::Moved::done: load(); return true;
        case platform::Moved::taken: break;
        case platform::Moved::failed: return false;
        }
    }
    return false;
}

int SettingsFile::highest(const Option& option) const {
    return std::string_view(option.key) == rate_key ? disruptor_present_rate_top(display_rate_) : option.highest;
}

int SettingsFile::shown(const Option& option) const {
    if (settings::always_enabled(option.key)) return 1;
    if (std::string_view(option.key) == "disruptor.sun_lighting")
        return settings::sky_lighting_enabled(settings_, settings_.dynamic_shadows);
    if (const char* parent = automatic_parent(option.key)) return shown(*find_option(parent));
    const int value = stored(settings_, option);
    if (option.kind == Kind::toggle) return value != 0;
    if (option.kind == Kind::choice) return value >= 0 && value <= option.highest ? value : -1;
    if (std::string_view(option.key) == rate_key) return disruptor_present_rate_shown(value, highest(option));
    return std::clamp(value, option.lowest, highest(option));
}

bool SettingsFile::applies(const Option& option) const {
    return settings::applies(option, [this](const Option& needed) { return shown(needed) != 0; });
}

template <typename Change> bool SettingsFile::change(Change&& alter) {
    Settings fresh = PSXRecompV4::load_user_settings(path_);
    readable_ = !fresh.parse_error;
    if (!readable_) return false;
    alter(fresh);
    if (!PSXRecompV4::save_user_settings(path_, fresh)) return false;
    settings_ = std::move(fresh);
    return true;
}

bool SettingsFile::set(const Option& option, int value) {
    if (std::string_view(option.key) == "video.renderer" && (value < 0 || value > option.highest)) return false;
    if (settings::always_enabled(option.key) || settings::fixed_player_value(option.key) || automatic_parent(option.key)) return false;
    if (std::string_view(option.key) == rate_key && !disruptor_present_rate_accepted(value)) return false;
    return change([&](Settings& settings) { option.set(settings, value); });
}

int SettingsFile::interpolation_rate() const {
    return shown(*find_option(frames_key)) ? interpolation_target() : -1;
}

int SettingsFile::interpolation_target() const {
    const int rate = stored(settings_, *find_option(rate_key));
    return disruptor_present_rate_normalized(rate);
}

bool SettingsFile::set_interpolation_rate(int rate) {
    if (rate != -1 && !disruptor_present_rate_accepted(rate)) return false;
    return change([rate](Settings& settings) {
        find_option(frames_key)->set(settings, rate >= 0);
        if (rate >= 0) find_option(rate_key)->set(settings, rate);
    });
}

bool SettingsFile::reset(Page page) {
    return change([page](Settings& settings) {
        for (const auto& option : options()) {
            const auto row = std::ranges::find_if(placed, [&](const Placement& one) { return std::string_view(one.key) == option.key; });
            if (row != std::end(placed) && row->page == page && (row_shown(row->key) || std::string_view(row->key) == rate_key))
                option.set(settings, option.initial);
        }
    });
}

std::vector<std::string> SettingsFile::language_discs() const {
    auto discs = settings_.language_discs;
    if (!settings_.language_disc.empty() && !listed(discs, settings_.language_disc))
        discs.push_back(settings_.language_disc);
    return discs;
}

bool SettingsFile::choose_language_disc(const std::string& path) {
    return change([&](Settings& settings) {
        for (const std::string& disc : {settings.language_disc, path}) {
            if (disc.empty() || listed(settings.language_discs, disc)) continue;
            settings.has_language_discs = true;
            settings.language_discs.push_back(disc);
        }
        settings.has_language_disc = true;
        settings.language_disc = path;
    });
}

bool SettingsFile::forget_language_disc(const std::string& path) {
    return change([&](Settings& settings) {
        std::erase(settings.language_discs, path);
        settings.has_language_discs = true;
        if (settings.language_disc != path) return;
        settings.has_language_disc = true;
        settings.language_disc.clear();
    });
}

bool SettingsFile::set_pick_keys(const settings::PickKeys& keys) {
    using settings::pick_key_list, settings::psionic_count, settings::weapon_count;
    return change([&](Settings& settings) {
        settings.has_pick_keys = true;
        settings.weapon_keys = pick_key_list(keys, 0, 0, weapon_count);
        settings.weapon_keys_second = pick_key_list(keys, 1, 0, weapon_count);
        settings.psionic_keys = pick_key_list(keys, 0, weapon_count, psionic_count);
        settings.psionic_keys_second = pick_key_list(keys, 1, weapon_count, psionic_count);
    });
}

bool SettingsFile::set_second_keys(const settings::KeyLayout& second, bool modern) {
    return change([&](Settings& settings) {
        settings.has_key_second = second != settings::default_second_keys(modern);
        settings.key_second = settings.has_key_second ? std::vector<std::string>(second.begin(), second.end())
                                                      : std::vector<std::string>();
    });
}
// As the game decides: the settings' folder, else game.toml's, else the build folder itself.
fs::path SettingsFile::saves_folder() const {
    const fs::path beside = path_.parent_path();
    if (settings_.has_memcard_dir) return beside / settings_.memcard_dir;
    const fs::path program = program_.empty() ? beside : program_;
    const fs::path game = program / supported_discs().front().game_config;
    std::error_code missing;
    if (!fs::is_regular_file(game, missing)) return beside;
    try {
        const auto config = PSXRecompV4::load_game_config(game);
        if (config.runtime.has_memcard_dir) return user_folder::moved_out(config.runtime.memcard_dir, program, beside);
    } catch (const std::exception&) {
    }
    return beside;
}

} // namespace disruptor::launcher
