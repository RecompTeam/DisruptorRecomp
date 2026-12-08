#pragma once

#include "config_loader.h"

#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace disruptor::settings {

using Settings = PSXRecompV4::UserSettings;

enum class Kind { toggle, choice, slider };
enum class Unit { none, percent, frames, thousandths, degrees };

inline constexpr bool kAirLightControlsVisible = false;

// A value is 0 or 1 for a toggle, an index into `choices` for a choice and a whole number of `unit` for a slider. Text is UTF-8.
struct Option {
    const char* key;
    Kind kind;
    const char* label;
    bool (*saved)(const Settings&);
    int (*get)(const Settings&);
    void (*set)(Settings&, int);
    int initial;
    int lowest;
    int highest;
    std::span<const char* const> choices;
    std::span<const char* const> needs;
    Unit unit;
    const char* hint;
    const char* notice = nullptr;  // an amber warning shown apart from the hint
};

std::span<const Option> options();
const Option* find_option(const char* key);
bool applies(const Option& option, const std::function<bool(const Option&)>& on);
bool fixed_player_value(std::string_view key);
bool always_enabled(std::string_view key);
// The effective player value, with fixed choices and lighting amounts taken from the option table.
int stored(const Settings& settings, const Option& option);
int camera_projection_for(const Settings& settings, bool replay = false);
bool camera_replay_override();
bool sky_lighting_enabled(const Settings& settings, bool shadows, bool replay = false);
// The horizontal angle of the 4:3 camera, rounded to the nearest degree.
int field_of_view_degrees(int percent);
// `settings` with each disruptor option the file does not name at its initial value. The runtime's own keys keep game.toml's.
Settings with_defaults(Settings settings, bool replay = false);
// Every option as `key=value` in the table's order, for the game's log.
std::string describe(const Settings& settings, bool replay = false);

} // namespace disruptor::settings
