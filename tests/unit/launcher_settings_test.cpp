#include "launcher_settings.h"
#include "game/render/sky_lighting.h"
#include "startup_log.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
int renderer_shadows = -1;
int renderer_sun = -1;
}

extern "C" void gl_renderer_set_ddgi_shadows(int enabled) { renderer_shadows = enabled; }
extern "C" void gl_renderer_set_ddgi_sun(int enabled) { renderer_sun = enabled; }

namespace fs = std::filesystem;
using namespace disruptor::launcher;
namespace {
const std::string french = "C:\\Games \"old\"\\Disruptor (France).cue";
#ifdef _WIN32
const std::string german = "D:\\\xD0\x94\xD0\xB8\xD1\x81\xD0\xBA\xD0\xB8\\Disruptor (Germany).cue";
#else
const std::string german = "/media/\xD0\x94\xD0\xB8\xD1\x81\xD0\xBA\xD0\xB8/Disruptor (Germany).cue";
#endif

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void write(const fs::path& path, const std::string& contents) {
    std::ofstream out(path, std::ios::binary);
    out << contents;
    out.close();
    require(static_cast<bool>(out), "fixture write failed");
}
std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}
bool has(const fs::path& path, std::string_view text) { return read(path).find(text) != std::string::npos; }
const Option& option(const char* key) {
    const Option* found = find_option(key);
    require(found != nullptr, "an option the test names is not in the table");
    return *found;
}
int other_value(const SettingsFile& settings, const Option& one) {
    if (one.kind == Kind::toggle) return 1 - one.initial;
    if (one.kind == Kind::choice) return (one.initial + 1) % static_cast<int>(one.choices.size());
    return one.initial == one.lowest + 7 ? one.lowest + 8 : std::min(one.lowest + 7, settings.highest(one));
}

void table() {
    std::set<std::string> keys;
    for (const auto& one : options()) {
        require(keys.insert(one.key).second, "two options have one key");
        require(std::string_view(one.key).find('.') != std::string_view::npos, "a key lacks its section");
        if (one.kind == Kind::choice)
            require(!one.choices.empty() && one.initial >= 0 && one.initial < static_cast<int>(one.choices.size()) &&
                    one.initial <= one.highest && one.highest < static_cast<int>(one.choices.size()), "a choice starts outside its list");
        if (one.kind == Kind::choice && one.highest < static_cast<int>(one.choices.size()) - 1)
            require(std::string_view(one.key) == "disruptor.draw_distance" || std::string_view(one.key) == "video.renderer",
                    "only draw distance and the renderer can limit their choices");
        require(!one.notice || std::string_view(one.key) == "disruptor.multisampling" ||
                    (one.kind == Kind::choice && one.highest < static_cast<int>(one.choices.size()) - 1) ||
                    (one.kind == Kind::toggle && one.highest == 0),
                "a notice describes limited choices, a disabled switch or the cost of anti-aliasing");
        if (one.kind == Kind::toggle) require(one.initial == 0 || one.initial == 1, "a toggle starts as neither");
        for (const char* need : one.needs)
            require((option(need).kind == Kind::toggle || option(need).kind == Kind::choice) && &option(need) != &one,
                    "a row needs a toggle, or a choice whose first entry reads as off");
        require(one.hint && (!*one.hint || (std::strlen(one.hint) >= 20 && std::strlen(one.hint) <= 240)),
                "a row's description is empty or of 20 to 240 characters");
    }
}

// The in-game menu saves a staged value by get and set from one settings to another.
void carried() {
    for (const auto& one : options()) {
        std::set<int> values{one.initial};
        for (int value = one.lowest; value <= one.highest; ++value) values.insert(value);
        for (const int value : values) {
            Settings staged{}, file{};
            one.set(staged, value);
            one.set(file, one.get(staged));
            require(one.saved(file) && one.get(file) == value, "a staged value is not carried whole");
        }
    }
    const Option& aspect = option("video.aspect_ratio");
    const int shapes[][3] = {{4, 3, 0}, {16, 9, 0}, {21, 9, 0}, {32, 9, 0}, {32, 9, 1}};
    for (const auto& shape : shapes) {
        Settings staged{}, file{};
        staged.has_aspect_ratio = staged.has_adaptive_view = true;
        staged.aspect_num = shape[0];
        staged.aspect_den = shape[1];
        staged.adaptive_view = shape[2] != 0;
        aspect.set(file, aspect.get(staged));
        require(file.has_aspect_ratio && file.has_adaptive_view && file.aspect_num == shape[0] &&
                file.aspect_den == shape[1] && file.adaptive_view == staged.adaptive_view,
                "an aspect the menu stages is not carried whole");
    }
    Settings probe{};
    option("video.vsync").set(probe, 0);
    option("video.supersampling").set(probe, 3);
    option("disruptor.horizontal_sensitivity").set(probe, 83);
    require(probe.vsync == -1 && probe.supersampling == 4 && probe.horizontal_sensitivity == 0.083,
            "the menu's own values are not the table's");
    const Option& turn = option("disruptor.horizontal_sensitivity");
    Settings typed{}, written{};
    typed.has_horizontal_sensitivity = true;
    typed.horizontal_sensitivity = 0.0834;
    turn.set(written, turn.get(typed));
    require(written.has_horizontal_sensitivity && written.horizontal_sensitivity == 0.083,
            "a sensitivity is not written in whole thousandths");
}

// The rule both front ends ask: every toggle an option needs is on, and so is what those need.
void needed() {
    const auto on = [](std::set<std::string> keys) {
        return [keys = std::move(keys)](const Option& toggle) { return keys.contains(toggle.key); };
    };
    const Option& smooth = option("disruptor.high_precision_camera");
    const Option& reach = option("disruptor.occlusion_reach");
    require(disruptor::settings::applies(option("video.vsync"), on({})), "an option that needs nothing always applies");
    require(disruptor::settings::applies(smooth, on({"disruptor.mouse_aim", "disruptor.geometry_correction"})) &&
            !disruptor::settings::applies(smooth, on({"disruptor.mouse_aim"})) &&
            !disruptor::settings::applies(smooth, on({"disruptor.geometry_correction"})),
            "an option applies only with every toggle it needs");
    require(disruptor::settings::applies(reach, on({"disruptor.ambient_occlusion", "disruptor.geometry_correction"})) &&
            !disruptor::settings::applies(reach, on({"disruptor.ambient_occlusion"})) &&
            !disruptor::settings::applies(reach, on({"disruptor.geometry_correction"})),
            "and only when what it needs applies itself");
    for (const char* key : {"disruptor.vertical_look", "disruptor.invert_horizontal", "disruptor.horizontal_sensitivity",
                            "disruptor.crosshair_opacity", "disruptor.invert_look"})
        require(!disruptor::settings::applies(
                    option(key), on({"disruptor.vertical_look", "disruptor.crosshair", "disruptor.stick_layout"})),
                "nothing of the mouse look applies without Mouse turning");
    require(disruptor::settings::applies(option("disruptor.crosshair_opacity"),
                                         on({"disruptor.mouse_aim", "disruptor.vertical_look", "disruptor.crosshair"})) &&
                option("disruptor.crosshair").initial == 1,
            "with it the crosshair applies, on at first");
    require(!disruptor::settings::applies(option("disruptor.impact_size"),
                                         on({"disruptor.mouse_aim", "disruptor.vertical_look", "disruptor.crosshair"})) &&
                disruptor::settings::applies(option("disruptor.impact_size"),
                                             on({"disruptor.mouse_aim", "disruptor.vertical_look", "disruptor.crosshair",
                                                 "disruptor.impact_indicator"})),
            "the secondary marker style applies only with the enabled impact indicator");
}

void impact_style_from_file(const fs::path& folder) {
    const fs::path path = folder / "legacy-impact.toml";
    write(path, "[disruptor]\nimpact_indicator = true\ncrosshair_size = 175\ncrosshair_colour = \"cyan\"\ncrosshair_opacity = 35\n");
    auto loaded = PSXRecompV4::load_user_settings(path);
    require(loaded.has_impact_size && loaded.impact_size == 175 && loaded.has_impact_colour && loaded.impact_colour == 4 &&
                loaded.has_impact_opacity && loaded.impact_opacity == 21,
            "a legacy enabled marker preserves its old inherited size, colour and effective opacity");
    write(path, "[disruptor]\nimpact_indicator = true\ncrosshair_size = 175\nimpact_size = 85\nimpact_colour = \"red\"\nimpact_opacity = 73\n");
    loaded = PSXRecompV4::load_user_settings(path);
    require(loaded.impact_size == 85 && loaded.impact_colour == 2 && loaded.impact_opacity == 73,
            "an explicitly customized second marker is not replaced by the main crosshair style");
}

// A settings.toml written before the list, as replay capsules carry it too, read by the game's own reader.
void antialiasing_from_file(const fs::path& folder) {
    const Option& list = option("disruptor.multisampling");
    const std::pair<const char*, int> files[] = {
        {"[disruptor]\nmultisampling = 8\nsample_shading = true\n", 6},
        {"[disruptor]\nmultisampling = 16\n", 3},
        {"[disruptor]\nmultisampling = 16\nsample_shading = true\n", 6},
        {"[disruptor]\nsample_shading = true\n", 0},
        {"[disruptor]\nmultisampling = 5\nsample_shading = true\n", 0},
    };
    for (const auto& [contents, level] : files) {
        const fs::path file = folder / "antialiasing.toml";
        write(file, contents);
        const Settings loaded = PSXRecompV4::load_user_settings(file);
        require(!loaded.parse_error && list.saved(loaded) && list.get(loaded) == level,
                "a file of the two keys from before the list reads as the level they make");
        SettingsFile settings(file);
        require(settings.load() && settings.shown(list) == level, "and the launcher shows that level");
    }
}

void separate_vertical_from_file(const fs::path& folder) {
    const Option& separate = option("disruptor.separate_vertical_speed");
    const std::pair<const char*, int> files[] = {
        {"[disruptor]\nvertical_sensitivity = 0.120\n", 1},
        {"[disruptor]\nhorizontal_sensitivity = 0.200\nvertical_sensitivity = 0.200\n", 0},
        {"[disruptor]\nhorizontal_sensitivity = 0.200\n", 0},
        {"[disruptor]\nvertical_sensitivity = 0.080\n", 0},
        {"[disruptor]\nvertical_sensitivity = 0.120\nseparate_vertical_speed = false\n", 0},
        {"[disruptor]\nseparate_vertical_speed = true\n", 1},
    };
    for (const auto& [contents, shown] : files) {
        const fs::path file = folder / "separate.toml";
        write(file, contents);
        SettingsFile settings(file);
        require(settings.load() && settings.shown(separate) == shown,
                "a file from before the switch keeps a vertical speed of its own where it set one unlike the "
                "horizontal, and the switch once saved decides");
    }
    SettingsFile settings(folder / "separate.toml");
    require(settings.load() && settings.set(separate, 1) && settings.shown(separate) == 1 &&
                settings.set(separate, 0) && settings.shown(separate) == 0,
            "the switch writes both ways");
    const Option& horizontal = option("disruptor.horizontal_sensitivity");
    write(folder / "separate.toml", "[disruptor]\nvertical_sensitivity = 0.120\n");
    SettingsFile older(folder / "separate.toml");
    require(older.load() && older.shown(separate) == 1 && older.set(horizontal, 120) && older.shown(separate) == 1 &&
                older.set(horizontal, 150) && older.shown(separate) == 1 && has(folder / "separate.toml", "separate_vertical_speed = true"),
            "a speed written once writes down the switch the older file implied, so the next speeds leave it");
}

void draw_distance_list() {
    const Option& list = option("disruptor.draw_distance");
    require(list.kind == Kind::choice && list.initial == 0 && list.choices.size() == 4 && list.needs.empty() &&
                std::string_view(list.choices[0]) == "Original",
            "the draw distance is a list of four that starts at the original and needs nothing");
    Settings fresh;
    require(!list.saved(fresh) && list.get(fresh) == 0, "a file that does not name it draws at the original distance");
    const int percents[] = {100, 125, 150, 200};
    for (int index = 0; index < 4; ++index) {
        Settings chosen;
        list.set(chosen, index);
        require(list.saved(chosen) && chosen.draw_distance == percents[index] && list.get(chosen) == index,
                "each choice is written as its percent and read back as itself");
    }
    Settings odd;
    odd.has_draw_distance = true;
    odd.draw_distance = 110;
    require(list.get(odd) == -1, "a percent the list does not have is no choice");
    require(list.highest == 1 && !list.notice, "the original distance and 1.25x are offered, with no notice of more");
    Settings quarter;
    list.set(quarter, 1);
    require(stored(quarter, list) == 1, "1.25x is kept as chosen");
    Settings farther;
    list.set(farther, 2);
    require(stored(farther, list) == 0, "a longer distance saved by an older build starts at the original");
}

void field_of_view_in_degrees(const fs::path& folder) {
    const Option& slider = option("disruptor.field_of_view");
    require(slider.kind == Kind::slider && slider.unit == Unit::degrees &&
                slider.lowest == 81 && slider.initial == 90 && slider.highest == 103,
            "FoV offers horizontal degrees from 81 to 103 with an original view of 90");
    require(disruptor::settings::with_defaults(Settings{}).field_of_view == 100,
            "the default angle uses the original projection");

    const fs::path path = folder / "fov.toml";
    write(path, "[disruptor]\nfield_of_view = 110\n");
    SettingsFile file(path, folder);
    require(file.load() && file.shown(slider) == 96, "legacy percentages display as the camera's rounded angle");
    require(file.set(option("audio.master_volume"), 70) && has(path, "field_of_view = 110"),
            "saving another setting preserves the legacy FoV percentage exactly");

    for (int degrees = slider.lowest; degrees <= slider.highest; ++degrees) {
        Settings staged;
        slider.set(staged, degrees);
        require(slider.saved(staged) && slider.get(staged) == degrees, "every selectable FoV round-trips in the menu");
    }
    for (const auto& [degrees, percent] : {std::pair{81, 85}, std::pair{90, 100}, std::pair{103, 125}}) {
        require(file.set(slider, degrees) && file.load() && file.shown(slider) == degrees &&
                    has(path, "field_of_view = " + std::to_string(percent)),
                "the endpoint and original angles persist as compatible percentages");
    }
}

void antialiasing_list() {
    const Option& list = option("disruptor.multisampling");
    require(list.kind == Kind::choice && list.initial == 0 && list.choices.size() == 7 &&
                std::string_view(list.choices[0]) == "Off" && std::string_view(list.choices[1]) == "2x MSAA" &&
                std::string_view(list.choices[3]) == "8x MSAA" && std::string_view(list.choices[4]) == "2x SSAA" &&
                std::string_view(list.choices[6]) == "8x SSAA",
            "anti-aliasing is one list: off, three counts of MSAA, the same three of SSAA");
    Settings fresh;
    require(!list.saved(fresh) && list.get(fresh) == 0, "a file that names neither key is off");
    const int samples[] = {0, 2, 4, 8};
    for (int level = 0; level <= 6; ++level) {
        Settings chosen;
        list.set(chosen, level);
        require(chosen.has_multisampling && chosen.has_sample_shading && list.saved(chosen) &&
                    chosen.multisampling == samples[level > 3 ? level - 3 : level] && chosen.sample_shading == (level > 3) &&
                    list.get(chosen) == level,
                "each level is written as the two saved keys and read back as itself");
    }
    Settings old;
    old.has_multisampling = old.has_sample_shading = true;
    old.multisampling = 8;
    old.sample_shading = true;
    require(list.get(old) == 6, "a file of the two settings before the list reads as the level they make");
    old.sample_shading = false;
    require(list.get(old) == 3, "and without shading as that count of MSAA");
    old.multisampling = 0;
    old.sample_shading = true;
    require(list.get(old) == 0, "shading without samples is off, as the renderer has it");
    Settings shading_only;
    shading_only.has_sample_shading = true;
    require(list.saved(shading_only), "either key saved counts as the list saved");
    Settings odd;
    odd.has_multisampling = true;
    odd.multisampling = 3;
    require(list.get(odd) == 0, "a count the list does not have reads as off");
    list.set(odd, 42);
    require(odd.multisampling == 8 && odd.sample_shading, "a level past the list is its last");
    list.set(odd, -3);
    require(odd.multisampling == 0 && !odd.sample_shading, "and one before it is off");
}

void described() {
    Settings settings;
    const Option& logging = *find_option("disruptor.detailed_logging");
    const Option& volume = *find_option("audio.master_volume");
    const Option& wheels = *find_option("disruptor.selection_wheels");
    require(wheels.kind == Kind::toggle && wheels.initial == 0 && stored(settings, wheels) == 0,
            "one option controls both wheels and starts disabled");
    const Option& numbers = *find_option("disruptor.number_keys");
    require(numbers.kind == Kind::toggle && numbers.initial == 0 && stored(settings, numbers) == 0,
            "the number keys pick no weapon until their option is on");
    const Option& use = *find_option("disruptor.psionic_keys_use");
    require(use.kind == Kind::toggle && use.initial == 0 && stored(settings, use) == 0 && use.needs.size() == 1 &&
                std::string_view(use.needs[0]) == "disruptor.number_keys",
            "a power's key only picks the power at first, and uses it only under the weapon and psionic keys");
    require(logging.kind == Kind::toggle && logging.initial == 0 && stored(settings, logging) == 0 && stored(settings, volume) == 100,
            "an option the file does not name has a fresh installation's value, and the detailed log starts off");
    logging.set(settings, 1);
    volume.set(settings, 40);
    require(stored(settings, logging) == 1 && stored(settings, volume) == 40, "a named one has the file's");
    const std::string text = disruptor::settings::describe(settings);
    size_t at = 0, count = 0;
    for (const auto& option : options()) {
        const std::string entry = std::string(count++ ? " " : "") + option.key + "=" + std::to_string(stored(settings, option));
        require(text.compare(at, entry.size(), entry) == 0, "the settings line names every option with its value, in the table's order");
        at += entry.size();
    }
    require(at == text.size() && text.find(" audio.master_volume=40 ") != std::string::npos &&
                text.find(" disruptor.detailed_logging=1 ") != std::string::npos,
            "and nothing else");
}

void placements() {
    std::set<std::string> placed;
    for (const auto& row : layout()) {
        require(find_option(row.key) != nullptr, "a row names no option");
        require(placed.insert(row.key).second, "an option is on two rows");
        require(static_cast<size_t>(row.page) < page_labels().size(), "a row is on no page");
    }
    require(placed.size() == options().size(), "an option is on no page");
    for (const char* key : {"disruptor.air_light", "disruptor.air_open", "disruptor.air_haze", "disruptor.air_sun",
                            "disruptor.air_lamps", "disruptor.air_shots", "disruptor.sun_turn", "disruptor.sun_raise",
                            "disruptor.probe_lighting", "disruptor.sun_lighting"})
        require(placed.contains(key) && !row_shown(key), "lighting authoring controls stay off the launcher pages");
    require(row_shown("disruptor.shot_lights") && row_shown("disruptor.dynamic_shadows"),
            "the ordinary lighting switches remain available");
    require(!row_shown("disruptor.render_thread"), "the render thread starts automatically without a launcher switch");
    std::vector<std::string_view> display;
    for (const auto& row : layout())
        if (row.page == Page::display && row_shown(row.key)) display.emplace_back(row.key);
    require(display == std::vector<std::string_view>{"disruptor.frame_unlock", "video.frame_interpolation", "video.vsync",
                                              "video.fullscreen", "disruptor.resolution", "video.aspect_ratio",
                                              "video.supersampling", "disruptor.dynamic_resolution", "disruptor.field_of_view", "disruptor.camera_sway", "disruptor.hud_scale"},
            "Display combines the output window, camera and HUD");
    constexpr std::wstring_view pages[] = {L"Display", L"Graphics", L"Audio", L"Controls", L"Keybindings",
                                          L"System", L"Movies", L"Troubleshooting", L"Achievements"};
    require(std::ranges::equal(page_labels(), pages, {}, [](const wchar_t* label) { return std::wstring_view(label); }),
            "The shared PC categories precede the launcher utilities");
    for (const auto& row : layout())
        require((std::string_view(row.key) == "disruptor.detailed_logging") == (row.page == Page::troubleshooting),
                "the Troubleshooting page holds the detailed log's switch and nothing else");
    require(wide("caf\xC3\xA9") == L"café" && wide("").empty(), "an option's text is read as UTF-8");
    require(wide("a\xFF" "b\xC3") == L"a\uFFFDb\uFFFD" && wide("\xE0\x80\x80") == L"\uFFFD\uFFFD\uFFFD" &&
                wide("\xED\xA0\x80") == L"\uFFFD\uFFFD\uFFFD",
            "bytes that are not UTF-8, overlong forms and surrogates come out as U+FFFD, one a byte");
    for (const char* text : {"caf\xC3\xA9", "\xF0\x9F\x8E\xAE game", "\xE6\x97\xA5\xE6\x9C\xAC", "plain"})
        require(narrow(wide(text)) == text, "UTF-8 goes to wide and back unchanged, beyond the basic plane too");
    const auto rows = layout();
    for (std::size_t index = 0; index < rows.size(); ++index) {
        require(rows[index].depth >= 0 && rows[index].depth <= 3, "a row stands at depth 0 through 3");
        if (rows[index].depth == 0) continue;
        require(index > 0 && rows[index - 1].page == rows[index].page && rows[index].depth <= rows[index - 1].depth + 1,
                "a row hangs at most one step deeper than the row above it");
        const auto& needs = option(rows[index].key).needs;
        bool found = false;
        for (std::size_t above = index; above-- > 0 && rows[above].page == rows[index].page;) {
            found = found || std::find(needs.begin(), needs.end(), std::string_view(rows[above].key)) != needs.end();
            if (rows[above].depth == 0) break;
        }
        require(!rows[index].group && found, "a child row stands under a row of its group that it needs");
    }
    const auto at = [&rows](std::string_view key) {
        return static_cast<std::size_t>(std::find_if(rows.begin(), rows.end(), [key](const Placement& row) { return row.key == key; }) -
                                        rows.begin());
    };
    const std::size_t aim_row = at("disruptor.mouse_aim");
    const std::size_t vertical_row = at("disruptor.vertical_look");
    require(rows[aim_row].group && std::string_view(rows[aim_row].group) == "Mouse" && rows[vertical_row].depth == 0 &&
                !rows[vertical_row].group,
            "Mouse turning and Vertical mouse look share the Mouse look group");
    const std::pair<std::string_view, int> mouse_look[] = {
        {"disruptor.mouse_aim", 0}, {"disruptor.high_precision_camera", 1}, {"disruptor.invert_horizontal", 1},
        {"disruptor.horizontal_sensitivity", 1}, {"disruptor.vertical_look", 0}, {"disruptor.invert_vertical", 1},
        {"disruptor.separate_vertical_speed", 1}, {"disruptor.vertical_sensitivity", 1}, {"disruptor.hide_mouse_cursor", 0},
        {"disruptor.stick_layout", 0}, {"disruptor.look_speed", 1},
        {"disruptor.look_deadzone", 1}, {"disruptor.invert_look", 1}, {"controller.deadzone", 0},
        {"disruptor.analog_movement", 0}, {"disruptor.vibration", 0}, {"disruptor.auto_aim", 0},
        {"disruptor.crosshair", 0}, {"disruptor.crosshair_shape", 1}, {"disruptor.crosshair_size", 1},
        {"disruptor.crosshair_colour", 1}, {"disruptor.crosshair_opacity", 1}, {"disruptor.impact_indicator", 1},
        {"disruptor.impact_size", 2}, {"disruptor.impact_colour", 2}, {"disruptor.impact_opacity", 2}};
    for (std::size_t index = 0; index < std::size(mouse_look); ++index)
        require(aim_row + index < rows.size() && rows[aim_row + index].key == mouse_look[index].first &&
                    rows[aim_row + index].depth == mouse_look[index].second,
                "the Mouse rows stand in the agreed order and depths, the crosshair's style under Crosshair");
    require(rows[at("disruptor.auto_aim")].group && std::string_view(rows[at("disruptor.auto_aim")].group) == "Aiming" &&
                !rows[at("disruptor.mouse_wheel_switching")].group,
            "Aiming is independent of the mouse section");
    require(aim_row + std::size(mouse_look) < rows.size() && rows[aim_row + std::size(mouse_look)].depth == 0,
            "and no other row hangs at their end");
    std::vector<std::string_view> movies, graphics;
    for (const auto& row : rows) {
        if (row.page == Page::movies) movies.emplace_back(row.key);
        if (row.page == Page::graphics && row_shown(row.key)) graphics.emplace_back(row.key);
    }
    require(!row_shown("video.frame_interpolation_fps"), "Display has a combined interpolation control");
    require(at("disruptor.camera_sway") == at("disruptor.field_of_view") + 1,
            "Camera sway follows field of view");
    require(movies == std::vector<std::string_view>{"disruptor.movie_filter", "disruptor.movie_fill", "disruptor.hd_movies"},
            "Movies holds the filter, screen filling and optional HD pack controls");
    require(graphics == std::vector<std::string_view>{"disruptor.multisampling",
            "disruptor.texture_filtering", "disruptor.draw_distance", "disruptor.enhanced_skyboxes", "disruptor.facing_sprites",
            "disruptor.ambient_occlusion", "disruptor.occlusion_reach", "disruptor.occlusion_strength",
            "disruptor.dynamic_shadows", "disruptor.shot_lights", "video.renderer"}, "Graphics includes lighting and renderer");
}

void absent(const fs::path& folder) {
    if (const auto* renderer = find_option("video.renderer")) {
        const auto path = folder / "vulkan.toml";
        SettingsFile profile(path);
        require(profile.load() && profile.shown(*renderer) == 1, "new profiles start in OpenGL");
        require(renderer->choices.size() == 3 && std::string_view(renderer->choices[2]) == "Vulkan",
                "Vulkan remains visible when unavailable");
        if (DISRUPTOR_TEST_VULKAN) {
            require(profile.set(*renderer, 2) && profile.load() && profile.shown(*renderer) == 2 &&
                        has(path, "\"vulkan\""), "the development build can still select Vulkan");
        } else {
            write(path, "[video]\nrenderer = \"vulkan\"\n");
            require(profile.load() && profile.shown(*renderer) == 1 && !profile.set(*renderer, 2) &&
                        has(path, "\"vulkan\""), "a saved Vulkan choice falls back to OpenGL without rewriting the profile");
            require(profile.set(*renderer, 1) && has(path, "\"opengl\""), "OpenGL remains available");
        }
    }
    SettingsFile settings(folder / "none" / "settings.toml");
    require(settings.load() && settings.readable(), "a missing file must read as defaults");
    require(settings.shown(option("disruptor.crosshair_size")) == 70 && Settings{}.crosshair_size == 70,
            "a new profile uses a 70 percent crosshair in the launcher and the game");
    for (const auto& one : options()) {
        require(settings.shown(one) == one.initial, "a missing key must show what a new installation has");
    }
    const Option& rate = option("video.frame_interpolation_fps");
    require(settings.shown(option("disruptor.ambient_occlusion")) == 1 && Settings{}.ambient_occlusion,
            "Ambient occlusion is enabled for a fresh profile");
    require(settings.highest(rate) == 320 && settings.shown(rate) == 60 && settings.interpolation_rate() == 60,
            "an unknown display defaults to 60 FPS with the fixed 320 FPS maximum");
    settings.set_display_rate(143.9);
    require(settings.highest(rate) == 320 && settings.shown(rate) == 60, "a display does not change the explicit default");
    settings.set_display_rate(359.9);
    require(settings.highest(rate) == 320 && settings.shown(rate) == 60, "a faster display must keep the same maximum");
    require(!fs::exists(folder / "none"), "reading must write nothing");
    require(settings.saves_folder() == folder / "none", "saves are beside the settings by default");
}

void one_change(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    write(file, "[video]\nrenderer = \"opengl\"\n\n[controller]\np1_device = \"keyboard\"\n\n"
                "[memcard]\ndir = \"cards\"\n\n[disruptor]\nhigh_precision_camera = true\n");
    SettingsFile settings(file);
    require(settings.load(), "the fixture must load");
    require(settings.saves_folder() == folder / "cards", "a relative saves folder is beside the settings");
#ifdef _WIN32
    constexpr const char* absolute_saves = "D:/Saves";
#else
    constexpr const char* absolute_saves = "/srv/Saves";
#endif
    write(file, std::string("[memcard]\ndir = \"") + absolute_saves + "\"\n");
    require(settings.load() && settings.saves_folder() == fs::path(absolute_saves), "an absolute saves folder is itself");
    write(file, "[video]\nrenderer = \"opengl\"\n\n[controller]\np1_device = \"keyboard\"\n\n"
                "[memcard]\ndir = \"cards\"\n\n[disruptor]\nhigh_precision_camera = true\n");
    require(settings.load(), "the fixture must load again");
    require(settings.set(option("disruptor.hud_scale"), 70), "a change must be saved");
    require(has(file, "hud_scale = 70") && !has(file, "mouse_aim") && !has(file, "supersampling"),
            "one change must write one key");
    require(has(file, "renderer          = \"opengl\"") && has(file, "p1_device = \"keyboard\"") &&
            has(file, "high_precision_camera = true") && has(file, "dir     = \"cards\""),
            "keys the launcher does not show must be kept");

    write(file, read(file) + "frame_unlock = true\n");
    require(settings.set(option("audio.muted"), 1) && settings.shown(option("disruptor.frame_unlock")) == 1,
            "a change must start from the file as it is now");
    fs::remove(file);
}

void pick_keys_saved(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    SettingsFile settings(file);
    require(settings.load() && settings.pick_lists().weapons.empty() && settings.pick_lists().psionics_second.empty(),
            "a new file lists no keys");
    disruptor::settings::PickKeys keys = disruptor::settings::default_pick_keys();
    keys[0][0] = "Z";
    keys[9][1] = "None";
    keys[12][0] = "H";
    require(settings.set_pick_keys(keys), "the keys must be written");
    SettingsFile again(file);
    require(again.load(), "the file must load again");
    const disruptor::settings::PickLists lists = again.pick_lists();
    require(lists.weapons.size() == 10 && lists.weapons[0] == "Z" && lists.weapons_second[9] == "None" &&
                lists.weapons_second[0] == "Keypad 1" && lists.psionics.size() == 5 && lists.psionics[2] == "H" &&
                lists.psionics_second.size() == 5 && lists.psionics_second[0] == "None",
            "and read back as written, the powers' lists and no key included");
    require(again.set(option("disruptor.number_keys"), 1) && again.pick_lists().weapons[0] == "Z" &&
                again.pick_lists().psionics[2] == "H",
            "another setting keeps them");
    fs::remove(file);
}

void second_keys_saved(const fs::path& folder) {
    namespace keys = disruptor::settings;
    const fs::path file = folder / "settings.toml";
    SettingsFile settings(file);
    require(settings.load() && settings.second_keys(true) == keys::default_second_keys(true) &&
                settings.second_keys(false) == keys::default_second_keys(false),
            "a new file has each scheme's own second keys");
    keys::KeyLayout second = keys::default_second_keys(true);
    second[*keys::key_field("square")] = "None";
    second[*keys::key_field("up")] = "Up";
    require(settings.set_second_keys(second, true), "the second keys must be written");
    SettingsFile again(file);
    require(again.load() && again.second_keys(true) == second && again.second_keys(false) == second,
            "the player's list reads back and stays whatever the scheme");
    require(again.set(option("disruptor.number_keys"), 1) && again.second_keys(true) == second, "another setting keeps it");
    require(again.set_second_keys(keys::default_second_keys(false), false) && again.second_keys(false) == keys::default_second_keys(false) &&
                again.second_keys(true) == keys::default_second_keys(true),
            "the scheme's own leaves no list, so a change of scheme brings the other's own");
    fs::remove(file);
}
void round_trip(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    for (const auto& one : options()) {
        if (!row_shown(one.key)) continue;
        SettingsFile settings(file);
        settings.set_display_rate(240.0);
        require(settings.load(), "the file must load");
        if ((one.kind == Kind::choice && one.highest < static_cast<int>(one.choices.size()) - 1) ||
            (one.kind == Kind::toggle && one.highest == 0)) {
            if (std::string_view(one.key) == "video.renderer") {
                require(!settings.set(one, 2) && settings.shown(one) == 1, "an unavailable renderer cannot be selected");
                continue;
            }
            require(settings.set(one, one.highest + 1) && settings.shown(one) == one.initial,
                    "a value past the offered ones, written by an older build, shows as the first");
            fs::remove(file);
            continue;
        }
        const int value = other_value(settings, one);
        require(value != settings.shown(one), "the test value must differ from the one shown");
        require(settings.set(one, value) && settings.shown(one) == value, "a set value must be the one shown");
        SettingsFile again(file);
        again.set_display_rate(240.0);
        require(again.load() && again.shown(one) == value, "a set value must be read back");
        fs::remove(file);
    }
}

void whole_range(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    SettingsFile settings(file);
    settings.set_display_rate(1000.0);
    require(settings.set(option("video.frame_interpolation"), 1), "in-between frames must switch on");
    for (const auto& one : options()) {
        if (!row_shown(one.key)) continue;
        const int highest = settings.highest(one);
        const int step = one.kind == Kind::slider ? highest - one.lowest : 1;
        for (int value = one.lowest; value <= highest; value += step) {
            SettingsFile again(file);
            again.set_display_rate(1000.0);
            const bool saved = settings.set(one, value);
            const int save_error = errno;
            const bool loaded = again.load();
            if (!saved || !loaded || again.shown(one) != value)
                throw std::runtime_error(std::string("settings round-trip failed for ") + one.key +
                    "=" + std::to_string(value) + ": saved=" + std::to_string(saved) +
                    ", loaded=" + std::to_string(loaded) + ", actual=" + std::to_string(again.shown(one)) +
                    ", error=" + std::to_string(save_error));
        }
    }
    fs::remove(file);
}

void dependants(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    SettingsFile settings(file);
    const Option& frames = option("video.frame_interpolation");
    const Option& rate = option("video.frame_interpolation_fps");
    write(file, "[video]\nframe_interpolation = true\n\n[disruptor]\ngeometry_correction = false\n"
                "perspective_textures = false\ngap_filling = false\ndepth_sorted_world = false\nhigh_precision_camera = false\n"
                "smooth_fade = false\n");
    require(settings.load(), "older options still load");
    const std::string old_values = read(file);
    for (const char* key : {"disruptor.geometry_correction", "disruptor.perspective_textures", "disruptor.gap_filling",
                            "disruptor.depth_sorted_world", "disruptor.smooth_fade"}) {
        const Option& fixed = option(key);
        require(!row_shown(key) && settings.shown(fixed) == 1 && !settings.set(fixed, 0),
                "geometry improvements are active even when an old file switched them off");
    }
    require(settings.shown(frames) == 1 && settings.applies(frames) && settings.applies(rate) && read(file) == old_values,
            "older values leave the geometry dependencies available and are not rewritten");
    const Option& aim = option("disruptor.mouse_aim");
    const Option& smooth = option("disruptor.high_precision_camera");
    const Option& vertical = option("disruptor.vertical_look");
    const Option& crosshair = option("disruptor.crosshair");
    const Option& occlusion = option("disruptor.ambient_occlusion");
    const Option& reach = option("disruptor.occlusion_reach");
    require(!row_shown(smooth.key) && !settings.set(smooth, 0) && settings.set(aim, 1) && settings.shown(smooth) == 1 &&
                settings.set(aim, 0) && settings.shown(smooth) == 0 && settings.set(aim, 1) && settings.shown(smooth) == 1 &&
                has(file, "high_precision_camera = false"),
            "smooth turning follows mouse turning independently of the stored legacy choice");
    require(settings.set(vertical, 1) && settings.shown(crosshair) == 1 && settings.set(aim, 0) && settings.shown(vertical) == 1 &&
                settings.shown(crosshair) == 1 && !settings.applies(vertical) && !settings.applies(crosshair) &&
                settings.set(aim, 1) && settings.applies(crosshair) && !has(file, "vertical_look = false") &&
                !has(file, "crosshair = false"),
            "Mouse turning off and on again leaves Vertical mouse look and the crosshair as they were");
    require(settings.set(occlusion, 1) && settings.applies(reach) && settings.set(occlusion, 0) &&
            !settings.applies(reach), "the occlusion's sliders need its switch");
    const std::string before = read(file);
#ifdef _WIN32
    const fs::path locked = file;
#else
    const fs::path locked = file.parent_path();  // a rename replaces a read-only file here: the folder refuses it
#endif
    fs::permissions(locked, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
    const bool written = settings.set(frames, 0);
    fs::permissions(locked, fs::perms::owner_write, fs::perm_options::add);
#ifdef _WIN32
    const bool refusable = true;
#else
    const bool refusable = geteuid() != 0;  // root writes into any folder, so there this save cannot be made to fail
#endif
    require(!refusable || (!written && settings.readable() && settings.shown(frames) == 1 && read(file) == before),
            "a save that fails must be reported and must not be shown as done");
    fs::remove(file);
}

void reset_to_new(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    SettingsFile settings(file);
    const auto& sway = option("disruptor.camera_sway");
    require(sway.choices.size() == 3 && std::string_view(sway.choices[0]) == "Original" &&
                std::string_view(sway.choices[1]) == "Light" && std::string_view(sway.choices[2]) == "Off" &&
                settings.shown(sway) == 1,
            "Camera sway shows Original, Light and Off, starting at Light");
    Settings old_normal;
    old_normal.has_camera_sway = true;
    old_normal.camera_sway = PSXRecompV4::kDisruptorSwayNormal;
    require(stored(old_normal, sway) == 0, "an existing Normal value keeps its meaning");
    require(settings.set(option("disruptor.hud_scale"), 60) && settings.set(option("audio.master_volume"), 30) &&
                settings.set(option("disruptor.facing_sprites"), 1) && settings.set(option("video.aspect_ratio"), 1) &&
                settings.set(option("disruptor.music_volume"), 7) && settings.set(option("disruptor.sound_volume"), 0) &&
                settings.set(sway, 2),
            "changes must be saved");

    require(settings.choose_language_disc(french) && settings.reset(Page::display), "a reset must be saved");
    require(settings.shown(option("disruptor.hud_scale")) == option("disruptor.hud_scale").initial &&
                settings.shown(option("video.aspect_ratio")) == option("video.aspect_ratio").initial &&
                settings.shown(option("audio.master_volume")) == 30 && settings.shown(option("disruptor.facing_sprites")) == 1,
            "a reset of one page leaves the other pages as they were");
    require(has(file, "music_volume = 7") && has(file, "sound_volume = 0") && has(file, "camera_sway = 1") &&
                settings.shown(option("disruptor.music_volume")) == 7 && settings.shown(option("disruptor.sound_volume")) == 0 &&
                settings.shown(sway) == sway.initial,
            "Display resets camera sway without changing the original audio levels");
    const Option& movie_filter = option("disruptor.movie_filter");
    const Option& movie_fill = option("disruptor.movie_fill");
    const Option& hd_movies = option("disruptor.hd_movies");
    require(settings.set(movie_filter, 0) && settings.set(movie_fill, 0) && settings.set(hd_movies, 1) &&
                settings.shown(movie_filter) == 0 && settings.shown(hd_movies) == 1 && settings.reset(Page::movies) &&
                settings.shown(movie_filter) == movie_filter.initial && settings.shown(movie_fill) == movie_fill.initial &&
                settings.shown(hd_movies) == 0 &&
                settings.shown(sway) == sway.initial && settings.shown(option("audio.master_volume")) == 30,
            "resetting Movies restores the playback defaults and preserves camera sway and audio");
    for (const auto& row : layout())
        require(settings.reset(row.page), "every page can be reset");
    for (const auto& one : options())
        require(settings.shown(one) == one.initial,
                "every page reset shows what a new installation has");
    require(has(file, "mouse_aim = true") && has(file, "master_volume = 100") && has(file, "frame_interpolation = true") &&
            has(file, "frame_interpolation_fps = 60") && has(file, "ambient_occlusion = true") &&
            settings.language_disc() == french, "a reset writes the page's rows and leaves the language");

    write(file, "[disruptor]\nfield_of_view = 125\ndynamic_shadows = true\nshot_lights = true\n"
                "air_light = true\nair_haze = 66\nsun_turn = 24\nsun_raise = -12\nsun_lighting = true\n");
    require(settings.load() && settings.shown(option("disruptor.field_of_view")) == 103 &&
                settings.shown(option("disruptor.dynamic_shadows")) == 1 && settings.shown(option("disruptor.shot_lights")) == 1 &&
                settings.reset(Page::display) && settings.shown(option("disruptor.field_of_view")) == 90 &&
                settings.shown(option("disruptor.shot_lights")) && settings.reset(Page::graphics) &&
                settings.shown(option("disruptor.dynamic_shadows")) && settings.shown(option("disruptor.shot_lights")) &&
                has(file, "sun_lighting = true") && has(file, "air_light = true") &&
                has(file, "air_haze = 66") && has(file, "sun_turn = 24") && has(file, "sun_raise = -12"),
            "resetting Graphics enables the displayed effects and preserves hidden replay settings");
    fs::remove(file);
}

void unreadable(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    const std::string broken = "[video\nsupersampling = 2\n";
    write(file, broken);
    SettingsFile settings(file);
    require(!settings.load() && !settings.readable(), "a file that is not TOML must be reported");
    require(!settings.set(option("audio.muted"), 1) && !settings.reset(Page::audio) &&
            !settings.choose_language_disc(french) && !settings.forget_language_disc(french),
            "nothing may be saved over a file that could not be read");
    require(read(file) == broken, "the unreadable file must be left as it is");
    write(file, "[video]\nsupersampling = 2\n");
    require(settings.set(option("audio.muted"), 1) && settings.readable() &&
            settings.shown(option("video.supersampling")) == 1, "a mended file must be taken again");
    fs::remove(file);
}

void started_over(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    const fs::path first = folder / "settings.unreadable.toml", second = folder / "settings.unreadable-2.toml";
    const std::string broken = "[video\nsupersampling = 2\n", later = "[audio\nmuted = true\n";
    write(file, "[video]\nsupersampling = 2\n");
    SettingsFile settings(file);
    fs::path kept;
    require(!settings.start_over(kept) && read(file) == "[video]\nsupersampling = 2\n",
            "a file that reads is never moved aside");
    write(file, broken);
    require(!settings.load(), "the broken file is unreadable");
    require(settings.start_over(kept) && kept == first && read(first) == broken && !fs::exists(file) && settings.readable() &&
                settings.shown(option("video.supersampling")) == option("video.supersampling").initial,
            "an unreadable file is kept whole under its own name and the settings are a new installation's");
    write(file, later);
    require(settings.start_over(kept) && kept == second && read(second) == later && read(first) == broken,
            "a second unreadable file takes the next free name and the first one stays");
    require(settings.set(option("audio.muted"), 1) && has(file, "muted = true"), "after starting over a change writes a new file");
    fs::remove(file);
    fs::remove(first);
    fs::remove(second);
}

void aspects(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    const Option& aspect = option("video.aspect_ratio");
    write(file, "[video]\naspect_ratio = \"16:10\"\n");
    SettingsFile settings(file);
    require(settings.load() && settings.shown(aspect) == -1, "a ratio outside the list must select nothing");
    write(file, "[video]\naspect_ratio = \"64:27\"\n");
    require(settings.load() && settings.shown(aspect) == -1, "64:27 is not 21:9");
    write(file, "[video]\naspect_ratio = \"8:6\"\n");
    require(settings.load() && settings.shown(aspect) == 0, "a ratio is matched by its value");
    write(file, "[video]\naspect_ratio = \"32:9\"\nadaptive_view = true\n");
    require(settings.load() && settings.shown(aspect) == 4, "the adaptive view is the last choice");
    require(settings.set(aspect, 2) && has(file, "aspect_ratio      = \"21:9\"") && has(file, "adaptive_view     = false"),
            "a fixed ratio must switch the adaptive view off");
    require(settings.set(aspect, 4) && has(file, "aspect_ratio      = \"32:9\"") && has(file, "adaptive_view     = true"),
            "matching the window is 32:9 with the adaptive view on");
    write(file, "[video]\nadaptive_view = true\n");
    require(settings.load() && settings.shown(aspect) == 4, "the adaptive view alone is the game matching its window");
    write(file, "[video]\nadaptive_view = false\n");
    require(settings.load() && settings.shown(aspect) == 0, "without a ratio and the adaptive view the game is 4:3");
    write(file, "[video]\nsupersampling = 9\nvsync = \"immediate\"\n");
    require(settings.load() && settings.shown(option("video.supersampling")) == 3 && settings.shown(option("video.vsync")) == 1,
            "a scale the game refuses is shown as the game's own");
    fs::remove(file);
}

// The row shows what the in-game control shows: both go through disruptor_present_rate_shown.
void rates(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    const Option& rate = option("video.frame_interpolation_fps");
    const auto choices = interpolation_rate_choices(320, 118);
    const auto retained = std::ranges::find(choices, 118);
    require(choices.front() == 30 && choices.back() == 0 && retained != choices.end() &&
                std::next(retained) != choices.end() && *std::next(retained) == 120 &&
                std::ranges::find(choices, 144) != choices.end() && std::ranges::find(choices, 165) != choices.end(),
            "the sparse slider retains a custom rate and makes common refresh rates adjacent, with Display last");
    const auto fast = interpolation_rate_choices(320, 777);
    require(fast[fast.size() - 2] == 320 && fast.back() == 0 &&
                std::ranges::find(fast, 777) == fast.end(),
            "a previous excessive rate cannot extend the slider range");
    write(file, "[video]\nframe_interpolation = true\nframe_interpolation_fps = 1000\n");
    SettingsFile settings(file);
    settings.set_display_rate(144.0);
    require(settings.load() && settings.shown(rate) == 320, "a rate over the control's top is shown as the top");
    settings.set_display_rate(480.0);
    require(settings.shown(rate) == 320 && settings.highest(rate) == 320 &&
                settings.interpolation_target() == 320 && settings.interpolation_rate() == 320,
            "a faster display still clamps an old excessive rate to 320");
    write(file, "[video]\nframe_interpolation_fps = 300\n");
    settings.set_display_rate(144.0);
    require(settings.load() && settings.shown(rate) == 300, "a rate over the display's and under 320 is shown as it is");
    write(file, "[video]\nframe_interpolation_fps = 0\n");
    settings.set_display_rate(60.0);
    require(settings.load() && settings.shown(rate) == 320, "the display's own rate is shown as the top of the control");
    write(file, "[video]\nframe_interpolation = true\nframe_interpolation_fps = 120\n");
    require(settings.load() && settings.interpolation_rate() == 120, "the merged control preserves a previously chosen explicit rate");
    require(settings.set_interpolation_rate(-1) && settings.interpolation_rate() == -1 && has(file, "frame_interpolation = false") &&
                settings.interpolation_target() == 120 && has(file, "frame_interpolation_fps = 120"),
            "Off disables interpolation without losing the displayed explicit rate");
    require(settings.set_interpolation_rate(settings.interpolation_target()) && settings.interpolation_rate() == 120,
            "enabling with the stored target restores the previous rate directly");
    require(settings.set_interpolation_rate(0) && settings.interpolation_rate() == 0 && has(file, "frame_interpolation = true") &&
                has(file, "frame_interpolation_fps = 0"), "Display enables interpolation and preserves the automatic rate sentinel");
    require(settings.set_interpolation_rate(144) && settings.interpolation_rate() == 144 && has(file, "frame_interpolation_fps = 144"),
            "selecting explicit FPS updates both fields together");
    require(settings.set_interpolation_rate(320) && settings.interpolation_rate() == 320 && has(file, "frame_interpolation_fps = 320"),
            "the maximum explicit rate can be saved");
    const std::string before = read(file);
    require(!settings.set_interpolation_rate(29) && !settings.set_interpolation_rate(321) &&
                !settings.set_interpolation_rate(1000) && !settings.set(rate, 1000) && read(file) == before,
            "invalid targets do not write either field");
    require(settings.reset(Page::display) && settings.interpolation_rate() == 60 && has(file, "frame_interpolation = true") &&
                has(file, "frame_interpolation_fps = 60"),
            "resetting Display resets the hidden rate together with the merged control");
    fs::remove(file);
}

void set_variable(const char* name, const char* value) {
#ifdef _WIN32
    SetEnvironmentVariableA(name, value);
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

void overrides() {
    set_variable("PSX_LAUNCHER_TEST_ONE", nullptr);
    set_variable("psx_launcher_test_two", nullptr);
    const std::wstring before = environment_overrides();
    require(before.find(L"LAUNCHER_TEST") == std::wstring::npos, "a variable that is not set is not named");
    set_variable("PSX_LAUNCHER_TEST_ONE", "1");
    set_variable("psx_launcher_test_two", "a=b");
    set_variable("NOT_PSX_LAUNCHER_TEST", "1");
    const std::wstring named = environment_overrides();
    set_variable("PSX_LAUNCHER_TEST_ONE", nullptr);
    set_variable("psx_launcher_test_two", nullptr);
    set_variable("NOT_PSX_LAUNCHER_TEST", nullptr);
    require(named.find(L"PSX_LAUNCHER_TEST_ONE") != std::wstring::npos &&
            named.find(L"psx_launcher_test_two") != std::wstring::npos && named.find(L"NOT_PSX") == std::wstring::npos &&
            named.find(L'=') == std::wstring::npos && named.find(L", ") != std::wstring::npos,
            "the PSX_ variables are named, whatever their case, and nothing else");
}

void languages(const fs::path& folder) {
    const fs::path file = folder / "settings.toml";
    write(file, "[disruptor]\nlanguage_disc = 'C:\\Games \"old\"\\Disruptor (France).cue'\n");
    SettingsFile settings(file);
    require(settings.load() && settings.language_disc() == french && settings.language_discs() == std::vector{french},
            "a disc named by the in-game menu must be offered");
    require(settings.choose_language_disc(german) && settings.language_disc() == german &&
            settings.language_discs() == (std::vector{french, german}) && has(file, "language_discs = [\"C:"),
            "choosing another disc must keep the one the in-game menu named");
    require(settings.choose_language_disc(french) && settings.choose_language_disc(french) &&
            settings.language_discs() == (std::vector{french, german}), "a disc is listed once");
    require(settings.choose_language_disc({}) && settings.language_disc().empty() &&
            settings.language_discs() == (std::vector{french, german}), "English keeps the discs for later");
    SettingsFile again(file);
    require(again.load() && again.language_disc().empty() && again.language_discs() == (std::vector{french, german}),
            "the discs must be read back, letters outside ASCII included");
    require(again.choose_language_disc(german) && again.forget_language_disc(french) &&
            again.language_disc() == german && again.language_discs() == std::vector{german},
            "forgetting another disc leaves the language");
    require(again.forget_language_disc(german) && again.language_disc().empty() && again.language_discs().empty() &&
            has(file, "language_disc = \"\"") && has(file, "language_discs = []"), "forgetting the disc in use is English");
    require(utf8(from_utf8(german)) == german && from_utf8(german).filename() == L"Disruptor (Germany).cue",
            "paths are UTF-8 in the file");
    fs::remove(file);
}

void log(const fs::path& folder) {
    const fs::path file = folder / "startup.log";
    require(log_tail(file, 3).empty(), "no log is no tail");
    write(file, "one\ntwo\r\n\r\nthree\nfour\n");
    require(log_tail(file, 3) == L"two\r\nthree\r\nfour\r\n", "the tail is the last lines that say something");
    require(log_tail(file, 9) == L"one\r\ntwo\r\nthree\r\nfour\r\n", "a short log is shown whole");
    write(file, "caf\xC3\xA9\n");
    require(log_tail(file, 1) == L"caf\u00E9\r\n", "the log is UTF-8");
    write(file, "caf\xE9\n");
    require(log_tail(file, 1) == L"caf�\r\n", "a log that is not UTF-8 is still shown");
    write(file, std::string(20000, 'x') + "\xD0\x94\nlast\n");
    require(log_tail(file, 5) == L"last\r\n", "a line cut by the read is not shown");
    write(file, "the game's last line\n");
    note_exit(file, 0, 125);
    require(log_tail(file, 2) == L"the game's last line\r\nlauncher: the game ended with code 0x00000000 after 125 s\r\n",
            "the launcher adds how the game ended to its log");
    std::string raw(200, '\0');
    raw.resize(static_cast<size_t>(std::ifstream(file, std::ios::binary).read(raw.data(), 200).gcount()));
    require(raw == "the game's last line\nlauncher: the game ended with code 0x00000000 after 125 s\r\n",
            "straight after a whole line, with no empty one between");
    write(file, "cut mid-li");
    note_exit(file, 0xC0000005ul, 3);
    require(log_tail(file, 2) == L"cut mid-li\r\nlauncher: the game ended with code 0xC0000005 after 3 s\r\n",
            "on a line of its own where the game was cut mid-line");
    fs::remove(file);
    note_exit(file, 1, 0);
    require(log_tail(file, 2) == L"launcher: the game ended with code 0x00000001 after 0 s\r\n", "and in a log that was not there");
    fs::remove(file);
}

// The game fills in each of its own options the file does not name, and the window shows what it runs with.
void defaults_filled(const fs::path& folder) {
    const Settings empty;
    const Settings filled = disruptor::settings::with_defaults(empty);
    require(filled.has_ambient_occlusion && filled.ambient_occlusion &&
                empty.occlusion_reach == 100 && filled.has_occlusion_reach && filled.occlusion_reach == 100 &&
                filled.has_occlusion_strength && filled.occlusion_strength == 100,
            "ambient occlusion starts enabled with reach 100 and strength 100 percent");
    require(filled.has_enhanced_skyboxes && filled.enhanced_skyboxes, "skyboxes start enhanced in the game");
    require(empty.vertical_look && filled.has_vertical_look && filled.vertical_look, "vertical mouse look starts enabled");
    const Settings old_replay = disruptor::settings::with_defaults(empty, true);
    require(old_replay.has_vertical_look && !old_replay.vertical_look &&
                disruptor::settings::with_defaults(filled, true).vertical_look &&
                disruptor::settings::describe(empty, true).find("disruptor.vertical_look=0") != std::string::npos,
            "older recordings without the field retain horizontal-only look, while explicit choices stay recorded");
    require(filled.has_mouse_wheel_switching && filled.mouse_wheel_switching, "mouse wheel switching starts enabled");
    require(filled.has_auto_switch_weapons && filled.auto_switch_weapons, "new weapons equip by default");
    require(filled.has_impact_indicator && !filled.impact_indicator, "impact indicator starts disabled");
    require(filled.has_impact_size && filled.impact_size == PSXRecompV4::kDisruptorImpactSizeDefault &&
                filled.has_impact_colour && filled.impact_colour == 0 && filled.has_impact_opacity &&
                filled.impact_opacity == PSXRecompV4::kDisruptorImpactOpacityDefault,
            "the second marker has separate defaults while remaining disabled");
    require(filled.has_camera_projection && filled.camera_projection == PSXRecompV4::kDisruptorCameraProjectionDefault,
            "the new camera starts with the fitted Panini projection");
    require(filled.probe_lighting && filled.dynamic_shadows && filled.shot_lights && filled.sun_lighting && !filled.air_light,
            "player lighting starts on without the retired air light");
    require(!old_replay.dynamic_shadows && !old_replay.shot_lights && !old_replay.probe_lighting && !old_replay.sun_lighting,
            "older recordings without lighting settings keep their original result");
    auto manual = empty;
    manual.has_dynamic_shadows = manual.has_shot_lights = true;
    manual.dynamic_shadows = manual.shot_lights = false;
    const auto manual_lights = disruptor::settings::with_defaults(manual);
    require(!manual_lights.dynamic_shadows && !manual_lights.shot_lights, "explicit lighting settings take priority over defaults");
    require(filled.probe_strength == 100 && filled.shadow_strength == 180 && filled.shadow_fill == 50 &&
                filled.shadow_underneath == 100 && filled.shot_light_strength == 100,
            "the lighting controls have the defaults for first use");
    require(empty.shadow_strength == filled.shadow_strength && empty.shadow_fill == filled.shadow_fill,
            "the stored settings and option table start with the same shadows");
    for (const auto& one : options()) {
        const bool ours = std::string_view(one.key).starts_with("disruptor.");
        require(one.saved(filled) == ours, "only the game's own options are filled in, the runtime's keep game.toml's");
        if (ours) require(one.get(filled) == one.initial, "a filled option holds its initial value");
    }
    Settings chosen;
    option("disruptor.smooth_fade").set(chosen, 0);
    option("disruptor.horizontal_sensitivity").set(chosen, 300);
    option("disruptor.ambient_occlusion").set(chosen, 0);
    option("disruptor.occlusion_reach").set(chosen, 130);
    option("disruptor.enhanced_skyboxes").set(chosen, 0);
    option("disruptor.vertical_look").set(chosen, 0);
    option("disruptor.mouse_wheel_switching").set(chosen, 0);
    option("video.frame_interpolation").set(chosen, 0);
    const Settings kept = disruptor::settings::with_defaults(chosen);
    require(stored(kept, option("disruptor.smooth_fade")) == 0 && stored(kept, option("disruptor.horizontal_sensitivity")) == 300,
            "what the file names stays as it was");
    require(kept.has_ambient_occlusion && !kept.ambient_occlusion &&
                kept.has_occlusion_reach && kept.occlusion_reach == 130 &&
                kept.has_enhanced_skyboxes && !kept.enhanced_skyboxes &&
                kept.has_vertical_look && !kept.vertical_look &&
                kept.has_mouse_wheel_switching && !kept.mouse_wheel_switching &&
                kept.has_frame_interpolation && !kept.frame_interpolation,
            "saved disabled effects remain disabled");
    const Option& rate = option("video.frame_interpolation_fps");
    for (const auto& [saved_rate, expected] : std::array{std::pair{0, 0}, std::pair{120, 120}, std::pair{1000, 320}}) {
        rate.set(chosen, saved_rate);
        const Settings normalized = disruptor::settings::with_defaults(chosen);
        require(rate.saved(normalized) && rate.get(normalized) == expected,
                "game defaults enforce the player maximum while preserving Display and valid rates");
    }

    const fs::path file = folder / "defaults.toml";
    fs::remove(file);
    SettingsFile fresh(file);
    require(fresh.load(), "a missing file is read as empty");
    for (const auto& one : options())
        if (std::string_view(one.key).starts_with("disruptor."))
            require(fresh.shown(one) == one.get(filled), "the window shows each of the game's rows as the game runs it");
    require(!fs::exists(file), "and nothing is written for it");
    const Option& vertical = option("disruptor.vertical_look");
    require(fresh.set(vertical, 0) && fresh.shown(vertical) == 0 &&
                fresh.reset(Page::controls) && fresh.shown(vertical) == 1 && has(file, "vertical_look = true"),
            "resetting Controls returns vertical mouse look to its enabled default");

    Settings shading;
    shading.has_sample_shading = shading.sample_shading = true;
    const Settings half = disruptor::settings::with_defaults(shading);
    require(!half.has_multisampling && half.multisampling == 0 && half.sample_shading,
            "a file naming one half of anti-aliasing keeps it, the other half is off as the list starts");
}

void sky_lighting_switches() {
    PSXRecompV4::UserSettings preferences;
    const auto apply = [&](bool shadows, bool replay, bool expected_sun) {
        renderer_shadows = renderer_sun = -1;
        disruptor::render::apply_shadow_lighting(preferences, shadows, replay);
        require(renderer_shadows == shadows && renderer_sun == expected_sun, "both renderer switches match the profile");
    };
    apply(false, false, false);
    apply(true, false, true);
    apply(true, true, false);
    preferences.has_sun_lighting = true;
    apply(true, false, false);
    apply(false, false, false);
    apply(true, false, false);
    preferences.sun_lighting = true;
    apply(false, false, false);
    apply(true, false, true);
    apply(false, true, true);
    apply(true, true, true);
}

void fixed_lighting_amounts(const fs::path& folder) {
    const fs::path file = folder / "old-lighting.toml";
    const std::string previous = "[disruptor]\nprobe_lighting = false\ndynamic_shadows = true\nshot_lights = true\nsun_lighting = false\n"
                                 "probe_strength = 150\nshadow_strength = 230\nshadow_fill = 30\n"
                                 "shadow_underneath = 150\nshot_light_strength = 215\n";
    write(file, previous);
    SettingsFile settings(file);
    require(settings.load(), "a profile with stored lighting amounts still loads");
    const std::pair<const char*, int> expected[] = {{"disruptor.probe_strength", 100}, {"disruptor.shadow_strength", 180},
                                                    {"disruptor.shadow_fill", 50}, {"disruptor.shadow_underneath", 100},
                                                    {"disruptor.shot_light_strength", 100}};
    for (const auto& [key, amount] : expected) {
        const Option& control = option(key);
        require(!row_shown(key) && settings.shown(control) == amount && !settings.set(control, 0),
                "a fixed amount has no row and resolves to the preset even for an old profile");
    }
    require(settings.shown(option("disruptor.probe_lighting")) && settings.shown(option("disruptor.dynamic_shadows")) &&
                settings.shown(option("disruptor.shot_lights")) && read(file) == previous,
            "the enabled effects stay available and inspecting the file does not rewrite it");
    const std::pair<const char*, const char*> dependencies[] = {{"disruptor.shot_lights", "disruptor.probe_lighting"},
                                                                {"disruptor.dynamic_shadows", "disruptor.sun_lighting"}};
    for (const auto& [parent, child] : dependencies) {
        const bool follows_parent = std::string_view(child) == "disruptor.probe_lighting";
        require(settings.applies(option(child)) && settings.shown(option(child)) == follows_parent && !settings.set(option(child), 0),
                "bounced light follows shots and a saved sky-light opt-out survives enabled shadows");
        require(settings.set(option(parent), 0) && !settings.applies(option(child)) && !settings.shown(option(child)),
                "switching the parent off disables the dependent effect");
        require(settings.set(option(parent), 1) && settings.applies(option(child)) && settings.shown(option(child)) == follows_parent,
                "toggling the parent preserves the sky-light opt-out");
    }
    write(file, "[disruptor]\ndynamic_shadows = true\n");
    require(settings.load() && settings.shown(option("disruptor.sun_lighting")) &&
                !disruptor::settings::sky_lighting_enabled(PSXRecompV4::load_user_settings(file), true, true),
            "a missing sky setting follows shadows in play and stays off in an older capsule");
    fs::remove(file);
}

void fixed_camera_projection(const fs::path& folder) {
    const auto file = folder / "old-camera.toml";
    const Option& projection = option("disruptor.camera_projection");
    for (int previous : {0, 1}) {
        const std::string contents = "[disruptor]\ncamera_projection = " + std::to_string(previous) + "\n";
        write(file, contents);
        SettingsFile settings(file);
        require(settings.load() && !row_shown(projection.key) && settings.shown(projection) == 2 &&
                    !settings.set(projection, previous) && read(file) == contents,
                "an old camera choice is hidden, fixed at Panini and not rewritten just by opening the launcher");
        const Settings saved = PSXRecompV4::load_user_settings(file);
        require(saved.has_camera_projection && saved.camera_projection == previous &&
                    disruptor::settings::with_defaults(saved).camera_projection == 2 &&
                    disruptor::settings::with_defaults(saved, true).camera_projection == previous,
                "normal play chooses Panini while a recorded developer replay can retain its previous lens");
        require(disruptor::settings::describe(saved).find("disruptor.camera_projection=2") != std::string::npos &&
                    disruptor::settings::describe(saved, true).find("disruptor.camera_projection=" + std::to_string(previous)) != std::string::npos,
                "the settings report names the effective player or recorded projection");
    }
    require(!disruptor::settings::camera_replay_override(), "the player launcher has no replay override");
    fs::remove(file);
}

// The game reads its saves folder from game.toml when settings.toml names none.
void saves_beside_game(const fs::path& folder) {
    const fs::path source = DISRUPTOR_SOURCE_DIR;
    const fs::path package = folder / "package";
    fs::create_directories(package);
    fs::copy_file(source / "game.toml", package / "game.toml", fs::copy_options::overwrite_existing);
    write(package / "settings.toml", "");
    SettingsFile settings(package / "settings.toml");
    require(settings.load() && settings.saves_folder() == package / "saves", "the saves are where game.toml puts them");
    write(package / "settings.toml", "[memcard]\ndir = \"cards\"\n");
    require(settings.load() && settings.saves_folder() == package / "cards", "and settings.toml's own folder wins");
    fs::remove_all(package);
}

// The runtime's own keys are not filled in: game.toml must give the game the values the table starts from.
void runtime_defaults() {
    const fs::path source = DISRUPTOR_SOURCE_DIR;
    for (const char* profile : {"game.toml", "game-widescreen.toml"}) {
        const auto game = PSXRecompV4::load_game_config(source / profile);
        Settings as_game;
        as_game.has_supersampling = as_game.has_aspect_ratio = as_game.has_frame_interpolation = as_game.has_frame_interpolation_fps = true;
        as_game.supersampling = game.runtime.video_supersampling;
        as_game.aspect_num = game.runtime.video_aspect_num;
        as_game.aspect_den = game.runtime.video_aspect_den;
        as_game.frame_interpolation = game.runtime.video_frame_interpolation;
        as_game.frame_interpolation_fps = game.runtime.video_frame_interpolation_fps;
        for (const char* key : {"video.supersampling", "video.frame_interpolation", "video.frame_interpolation_fps"})
            require(option(key).get(as_game) == option(key).initial, "a row starts from another value than the runtime config gives the game");
        if (std::string_view(profile) == "game.toml")
            require(option("video.aspect_ratio").get(as_game) == option("video.aspect_ratio").initial,
                    "the default aspect ratio matches the launcher");
    }
}
} // namespace

void controls_tabs() {
    constexpr std::string_view tabs[] = {"Gameplay", "Mouse", "Controller", "Aiming"};
    require(std::ranges::equal(kControlsTabs, tabs, {}, [](const char* label) { return std::string_view(label); }),
            "the Controls tabs cover gameplay, input devices and aiming");
    require(controls_tab_of("disruptor.mouse_aim") == ControlsTab::mouse &&
                controls_tab_of("disruptor.auto_aim") == ControlsTab::aiming &&
                controls_tab_of("disruptor.mouse_wheel_switching") == ControlsTab::gameplay &&
                controls_tab_of("disruptor.stick_layout") == ControlsTab::gamepad &&
                controls_tab_of("disruptor.number_keys") == ControlsTab::gameplay && controls_tab_of("disruptor.modern_controls") == ControlsTab::gameplay,
            "each group belongs to the right tab");
    constexpr std::string_view binding_tabs[] = {"Keyboard & Mouse", "Controller", "Quick Select"};
    require(std::ranges::equal(kBindingTabs, binding_tabs), "Profiles opens separately from the three binding tabs");
    std::set<ControlsTab> shown;
    std::vector<std::string_view> bindings;
    ControlsTab tab = ControlsTab::gameplay;
    for (const auto& row : layout()) {
        if (row.page != Page::controls) continue;
        if (row.group) tab = controls_tab_of(row.key);
        shown.insert(tab);
        if (tab == ControlsTab::gameplay) bindings.emplace_back(row.key);
    }
    require(shown.size() == std::size(kControlsTabs), "every tab of the Controls page holds rows");
    require(bindings == std::vector<std::string_view>{"disruptor.modern_controls", "disruptor.auto_switch_weapons",
                                                      "disruptor.mouse_wheel_switching", "disruptor.number_keys",
                                                      "disruptor.psionic_keys_use", "disruptor.selection_wheels"},
            "Gameplay groups the scheme and weapon behaviour");
}

int main() {
    const fs::path folder = fs::temp_directory_path() /
                            ("disruptor-launcher-settings-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    int result = 0;
    try {
        fs::remove_all(folder);
        fs::create_directories(folder);
        table();
        carried();
        needed();
        placements();
        controls_tabs();
        antialiasing_list();
        draw_distance_list();
        field_of_view_in_degrees(folder);
        require(!find_option("disruptor.fog_shape"), "the original fog is fixed");
        described();
        absent(folder);
        antialiasing_from_file(folder);
        impact_style_from_file(folder);
        separate_vertical_from_file(folder);
        one_change(folder);
        saves_beside_game(folder);
        round_trip(folder);
    pick_keys_saved(folder);
    second_keys_saved(folder);
        whole_range(folder);
        dependants(folder);
        reset_to_new(folder);
        unreadable(folder);
    started_over(folder);
        aspects(folder);
        rates(folder);
        overrides();
        languages(folder);
        log(folder);
        defaults_filled(folder);
        fixed_lighting_amounts(folder);
        fixed_camera_projection(folder);
        sky_lighting_switches();
        runtime_defaults();
        std::cout << "Launcher settings, reset, language discs and log tail tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << "\n";
        result = 1;
    }
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    return result;
}
