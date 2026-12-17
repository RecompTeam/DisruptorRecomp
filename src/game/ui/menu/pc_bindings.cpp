#include "game/ui/menu/menu.h"
#include "game/ui/menu/pc_bindings.h"

void disruptor_apply_shortcuts(const PSXRecompV4::UserSettings &settings);
extern "C" void psx_input_set_pad_sources(const char *, const char *);

namespace disruptor::menu {
namespace {
bool known(std::string_view name) {
    return SDL_GetScancodeFromName(std::string(name).c_str()) != SDL_SCANCODE_UNKNOWN;
}
constexpr const char *failed = "BINDINGS NOT SAVED";
}  // namespace

std::string pad_label(std::string_view source, settings::PadFamily family) {
    const auto *button = settings::pad_source(source);
    return button ? settings::printed(*button, family) : "NONE";
}

void Bindings::read_navigation() {
    navigation = {};
    for (const auto &action : settings::pad_actions)
        if (const char *source = psx_input_pad_source(action.field)) navigation.bind(action.source, source);
}

void Bindings::read() {
    const auto &current = g_preferences.pending;
    modern = disruptor_modern_controls_enabled() != 0;
    const auto folder = g_preferences.path.parent_path();
    keys = launcher::KeyBindings(folder / "keybinds.ini");
    keys.load();
    keys.use(settings::layout_for_scheme(keys.layout(), modern));
    keys.use_second(settings::second_keys_from(current.key_second, current.has_key_second, modern, known));
    picks = settings::pick_keys_from(
        {current.weapon_keys, current.weapon_keys_second, current.psionic_keys, current.psionic_keys_second}, known);
    pad = launcher::PadBindings(folder / "input.ini");
    pad.load();
    for (int slot : {1, 2}) {
        std::error_code error;
        exists[slot - 1] = fs::is_regular_file(folder / ("keys-" + std::to_string(slot) + ".ini"), error);
    }
}

std::string Bindings::label(Binding type, int index, int column, settings::PadFamily family) const {
    switch (type) {
    case Binding::action:
        return keys.key(launcher::key_actions()[index].field, column);
    case Binding::pad:
        return pad_label(pad.source(settings::pad_actions[index].field), family);
    case Binding::pick:
        return picks[index][column];
    default:
        return {};
    }
}

const char *Bindings::failure() const {
    return partial ? "BINDINGS PARTLY SAVED" : failed;
}

bool Bindings::store_pad(const launcher::PadBindings &next) {
    if (!g_preferences.loaded || !next.save()) return false;
    pad = next;
    pad.apply(psx_input_set_pad_sources);
    read_navigation();
    return true;
}

bool Bindings::store(const launcher::KeyBindings &next, const settings::PickKeys &next_picks) {
    using namespace settings;
    partial = false;
    if (!g_preferences.loaded || !flush_preferences()) return false;
    auto saved = PSXRecompV4::load_user_settings(g_preferences.path);
    if (saved.parse_error) return false;
    saved.has_key_second = next.second() != default_second_keys(modern);
    saved.key_second.assign(next.second().begin(), next.second().end());
    if (!saved.has_key_second) saved.key_second.clear();
    saved.has_pick_keys = true;
    saved.weapon_keys = pick_key_list(next_picks, 0, 0, weapon_count);
    saved.weapon_keys_second = pick_key_list(next_picks, 1, 0, weapon_count);
    saved.psionic_keys = pick_key_list(next_picks, 0, weapon_count, psionic_count);
    saved.psionic_keys_second = pick_key_list(next_picks, 1, weapon_count, psionic_count);
    const bool primary = next.layout() != keys.layout();
    if (primary && !next.save()) return false;
    if (!PSXRecompV4::save_user_settings(g_preferences.path, saved)) {
        if (primary && !keys.save()) {
            partial = true;
            keys.use(next.layout());
            psx_keybinds_init(utf8(g_preferences.path.parent_path()).c_str());
        }
        return false;
    }
    keys = next;
    picks = next_picks;
    if (primary) psx_keybinds_init(utf8(g_preferences.path.parent_path()).c_str());
    disruptor_apply_shortcuts(saved);
    saved.sky_light_offsets.clear();
    g_preferences.pending = std::move(saved);
    return true;
}

std::string Bindings::conflict(Binding type, int index, int column, const std::string &name) const {
    if (type == Binding::pad) {
        for (const auto &item : settings::pad_actions)
            if (item.field != std::string_view(settings::pad_actions[index].field) && pad.source(item.field) == name)
                return item.action;
        return {};
    }
    if (name == "Delete" || settings::reserved_key(name) || (type == Binding::pick && settings::refused_pick_key(name)) ||
        (settings::mouse_button(name) && (type == Binding::pick || !column)))
        return {};
    if (const auto owner = keys.holder(name)) {
        if (type == Binding::action && owner->field == launcher::key_actions()[index].field && int(owner->which) == column) return {};
        for (const auto &item : launcher::key_actions())
            if (owner->field == item.field) return item.label;
        return owner->field;
    }
    if (const auto pick = settings::pick_with(picks, name))
        if (type != Binding::pick || int(pick->row) != index || int(pick->which) != column) return settings::pick_names[pick->row];
    return {};
}

std::string Bindings::assign(Binding type, int index, int column, const std::string &name) {
    if (type == Binding::pad) {
        if (!settings::pad_source(name)) return "USE A CONTROLLER BUTTON";
        auto next = pad;
        const auto swapped = next.assign(settings::pad_actions[index].field, name);
        if (!store_pad(next)) return failed;
        return swapped ? "BUTTONS SWAPPED" : "BUTTON SAVED";
    }
    if (settings::reserved_key(name)) return "RESERVED KEY";
    auto next = keys;
    auto shortcuts = picks;
    bool swapped = false;
    if (type == Binding::action) {
        const auto field = launcher::key_actions()[index].field;
        if (settings::mouse_button(name) && column == 0) return "USE THE SECOND COLUMN FOR MOUSE";
        if (name == "Delete")
            next.clear(field, column);
        else if (settings::pick_with(shortcuts, name)) {
            launcher::give_to_action(next, shortcuts, field, name, column);
            swapped = true;
        } else
            swapped = next.assign(field, column, name).has_value();
    } else if (type == Binding::pick) {
        if (settings::mouse_button(name)) return "USE A KEY";
        const auto result = settings::change_pick_key(shortcuts, index, column, name, keys.layout(), {}, keys.second());
        using Result = settings::PickKeyChange::Kind;
        if (result.kind == Result::fixed || result.kind == Result::modifier) return "RESERVED KEY";
        if (result.kind == Result::taken) {
            launcher::give_to_pick(next, shortcuts, index, column, settings::key_fields[result.field], result.column);
            swapped = true;
        } else
            swapped = result.swapped.has_value();
    } else
        return failed;
    if (!store(next, shortcuts)) return failure();
    return swapped ? "KEYS SWAPPED" : "KEY SAVED";
}

std::string Bindings::profile(Binding type, int slot) {
    const auto file = g_preferences.path.parent_path() / ("keys-" + std::to_string(slot) + ".ini");
    if (type == Binding::save) {
        if (!launcher::save_profile(file, {keys.layout(), picks, keys.second()})) return failed;
        exists[slot - 1] = true;
        return "PROFILE SAVED";
    }
    const auto saved = launcher::load_profile(file, known);
    if (!saved) return "PROFILE NOT AVAILABLE";
    auto next = keys;
    next.use(saved->layout);
    if (saved->second) next.use_second(*saved->second);
    return store(next, saved->picks) ? "PROFILE LOADED" : failure();
}

std::string Bindings::reset(int tab) {
    if (tab == 1) {
        auto controller = pad;
        controller.use_defaults();
        return store_pad(controller) ? "BINDINGS RESET" : failed;
    }
    auto defaults = keys;
    auto shortcuts = picks;
    if (tab == 0) {
        defaults.use(settings::layout_of(modern ? settings::modern_keys : settings::classic_keys));
        defaults.use_second(settings::default_second_keys(modern));
    } else if (tab == 2) {
        shortcuts = settings::default_pick_keys();
        for (auto &pair : shortcuts)
            for (auto &key : pair)
                if (defaults.holder(key)) key = "None";
    } else
        return {};
    return store(defaults, shortcuts) ? "BINDINGS RESET" : failure();
}
}  // namespace disruptor::menu
