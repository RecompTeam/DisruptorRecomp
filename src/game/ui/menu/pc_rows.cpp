#include "game/ui/menu/menu.h"
#include "game/ui/menu/pc_page.h"
#include <charconv>
namespace disruptor::menu {
namespace pc {
std::string upper(std::string text) {
    if (text.size() == 1 && !std::isalnum(static_cast<unsigned char>(text.front()))) {
        switch (text.front()) {
        case '-':
            return "MINUS";
        case '=':
            return "EQUALS";
        case ',':
            return "COMMA";
        case '.':
            return "PERIOD";
        case ';':
            return "SEMICOLON";
        case '/':
            return "SLASH";
        case '\\':
            return "BACKSLASH";
        case '[':
            return "LEFT BRACKET";
        case ']':
            return "RIGHT BRACKET";
        case '\'':
            return "QUOTE";
        default:
            return "KEY " + std::to_string(int(static_cast<unsigned char>(text.front())));
        }
    }
    for (char &ch : text) {
        if (ch >= 'a' && ch <= 'z')
            ch -= 32;
        else if ((ch < 'A' || ch > 'Z') && (ch < '0' || ch > '9') && ch != ' ' && ch != ':' && ch != '%' && ch != '.')
            ch = ' ';
    }
    return text;
}
std::span<const char *const> tabs_for(int category) {
    static constexpr const char *controls[] = {"GAMEPLAY", "MOUSE", "CONTROLLER", "AIMING"};
    static constexpr const char *bindings[] = {"KEYBOARD & MOUSE", "CONTROLLER", "QUICK SELECT"};
    static constexpr const char *system[] = {"GENERAL", "ACHIEVEMENTS"};
    switch (static_cast<settings::Page>(category)) {
    case settings::Page::controls:
        return controls;
    case settings::Page::bindings:
        return bindings;
    case settings::Page::system:
        return system;
    default:
        return {};
    }
}

void rows() {
    page.rows.clear();
    invalidate();
    page.drag = -1;
    page.message.clear();
    auto heading = [](const char *name) { page.rows.push_back({upper(name), {}, nullptr, true}); };
    page.entering = false;
    page.column = 0;
    page.repeat = Action::none;
    page.number.clear();
    using Category = settings::Page;
    const auto category = static_cast<Category>(page.category);
    static constexpr std::pair<std::string_view, std::string_view> help_text[] = {
        {"fullscreen", "PLAY IN A WINDOW OR USE THE WHOLE SCREEN"},
        {"resolution", "SETS THE SIZE OF THE GAME WINDOW OR DISPLAY"},
        {"aspect_ratio", "WIDER RATIOS SHOW MORE AT THE SIDES"},
        {"camera_sway", "CAMERA MOVEMENT WHILE WALKING"},
        {"hud_scale", "SCALES HEALTH AND AMMO IN WIDESCREEN"},
        {"supersampling", "HIGHER VALUES SHARPEN THE IMAGE AND USE MORE GPU POWER"},
        {"multisampling", "SMOOTHS JAGGED EDGES"},
        {"texture_filtering", "CHOOSE SHARP OR SMOOTH TEXTURES"},
        {"draw_distance", "SHOWS MORE OF THE LEVEL IN THE DISTANCE"},
        {"facing_sprites", "TURNS SPRITES TOWARD THE CAMERA"},
        {"ambient_occlusion", "DARKENS CORNERS AND CONTACT POINTS"},
        {"occlusion_reach", "HOW FAR SHADING EXTENDS FROM CORNERS"},
        {"occlusion_strength", "HOW DARK THE SHADING APPEARS"},
        {"dynamic_shadows", "LAMPS AND SUNLIGHT CAST SHADOWS"},
        {"shot_lights", "SHOTS AND BLASTS LIGHT NEARBY SURFACES"},
        {"frame_unlock", "RUNS THE GAME AT UP TO 60 FPS"},
        {"frame_interpolation", "ADDS FRAMES FOR SMOOTHER MOTION"},
        {"vsync", "SYNCHRONIZES FRAMES WITH YOUR DISPLAY"},
        {"dynamic_resolution", "LOWERS RESOLUTION WHEN THE GPU IS BUSY"},
        {"sound_volume", "ADJUSTS SHOTS AND OTHER SOUND EFFECTS"},
        {"bass_cut", "REDUCED SOFTENS LOW FREQUENCIES"},
        {"mute_in_background", "MUTES AUDIO WHEN SWITCHING WINDOWS"},
        {"muted", "SILENCES AUDIO WITHOUT CHANGING VOLUME"},
        {"modern_controls", "MODERN USES WASD AND MOUSE BUTTONS"},
        {"selection_wheels", "HOLD A SELECTION BUTTON TO OPEN THE WHEEL"},
        {"auto_switch_weapons", "EQUIP A NEW WEAPON WHEN YOU PICK IT UP"},
        {"number_keys", "USE SHORTCUTS FOR WEAPONS AND POWERS"},
        {"psionic_keys_use", "USE THE POWER AS SOON AS IT IS SELECTED"},
        {"mouse_aim", "TURN WITH THE MOUSE"},
        {"vertical_look", "LOOK UP AND DOWN"},
        {"separate_vertical_speed", "SET A SEPARATE SPEED FOR VERTICAL LOOK"},
        {"hide_mouse_cursor", "HIDE THE POINTER EVEN IN MENUS"},
        {"mouse_wheel_switching", "HOLD SHIFT TO SCROLL THROUGH POWERS"},
        {"auto_aim", "ADJUSTS SHOT HEIGHT AUTOMATICALLY"},
        {"crosshair", "MARKS THE CENTRE OF THE SCREEN"},
        {"impact_indicator", "ESTIMATES WHERE YOUR SHOT WILL LAND"},
        {"skip_intro", "GO STRAIGHT TO THE MAIN MENU"},
        {"movie_filter", "SMOOTH BLOCKS IN ORIGINAL VIDEOS"},
        {"movie_fill", "FILL THE DISPLAY DURING MOVIES"},
        {"detailed_logging", "RECORD MORE DETAILS FOR BUG REPORTS"},
    };
    int group = -1;
    for (const auto &item : settings::placed) {
        const auto key = std::string_view(item.key);
        const bool extra = category == Category::system && (item.page == Category::movies || item.page == Category::troubleshooting ||
                                                            item.page == Category::achievements);
        if ((item.page != category && !extra) || !settings::player_row(key) || key == "disruptor.hd_movies") continue;
        const Option *option = find_option(item.key);
        if (category == Category::controls) {
            if (item.group) ++group;
            if (group != page.tab()) continue;
        } else {
            if (category == Category::system && (item.page == Category::achievements) != (page.tab() == 1)) continue;
            if (item.group) heading(item.group);
        }
        if (key == "disruptor.skip_intro")
            page.rows.push_back({"LANGUAGE", "CHOOSE AN INSTALLED DISC", nullptr, false, true, Binding::none, 0, true});
        std::string help;
        for (auto [name, description] : help_text)
            if (key.substr(key.find('.') + 1) == name) help = description;
        if (key == "audio.master_volume") help = "ADJUSTS ALL GAME AUDIO";
        if (key == "disruptor.music_volume") help = "ADJUSTS THE SOUNDTRACK";
        if (key == "disruptor.field_of_view") help = "HORIZONTAL VIEW AT 4 BY 3";
        if (key == "video.frame_interpolation_fps") help = "ENTER A TARGET FROM 30 TO 320 FPS";
        page.rows.push_back({key == "disruptor.facing_sprites"      ? "SPRITE FACING"
                             : key == "disruptor.auto_switch_weapons" ? "AUTO SWITCH WEAPONS"
                                                                      : upper(option->label),
                             upper(help), option, false,
                             key == "disruptor.enhanced_skyboxes" || key == "video.renderer" ||
                                 key == "disruptor.achievements_encore" || key == "disruptor.achievements_unofficial"});
    }
    if (category == Category::bindings) {
        int index = 0;
        switch (page.tab()) {
        case 0:
            for (const auto &item : launcher::key_actions())
                page.rows.push_back(
                    {upper(item.label), "LEFT OR RIGHT SELECTS A COLUMN", nullptr, false, false, Binding::action, index++});
            break;
        case 1:
            for (const auto &item : settings::pad_actions)
                page.rows.push_back({upper(item.action), "SELECT A BUTTON OR TRIGGER", nullptr, false, false, Binding::pad, index++});
            break;
        case 2:
            for (const char *name : settings::pick_names) {
                if (index == 0) heading("WEAPONS");
                if (index == int(settings::weapon_count)) heading("PSIONICS");
                page.rows.push_back({upper(name), "LEFT OR RIGHT SELECTS A COLUMN", nullptr, false, false, Binding::pick, index++});
            }
            break;
        }
    }
    if (category == Category::system && page.tab() == 1) {
        const auto player = achievements::player();
        if (!player.empty()) {
            heading("RETROACHIEVEMENTS");
            page.rows.push_back({"SIGN OUT", upper(player), nullptr, false, false, Binding::none, 0, false, true});
            page.entries = achievements::achievement_list();
            for (int index = 0; index < int(page.entries.size()); ++index) {
                const auto &entry = page.entries[index];
                page.rows.push_back(
                    {upper(entry.title), upper(entry.description), nullptr, false, false, Binding::none, 0, false, false, index});
            }
        }
    }
    if (page.pos().cursor >= int(page.rows.size())) page.pos() = {};
    while (page.pos().cursor < int(page.rows.size()) && page.rows[page.pos().cursor].heading)
        ++page.pos().cursor;
}
int value(const Option &option) {
    if (option.key == "video.fullscreen"sv) return page.mode_choice >= 0 ? page.mode_choice : psx_host_video_get_fullscreen_mode();
    if (page.preview == &option) return page.trial;
    const int current = settings::stored(g_preferences.pending, option);
    const auto key = std::string_view(option.key);
    if (key == "video.renderer") return std::clamp(current, 1, option.highest);
    if (key == "video.frame_interpolation_fps" && !current) return 0;
    return std::clamp(current, option.lowest, option.highest);
}
// Use the clock and units of SDL event timestamps, including events queued before a delayed present.
uint64_t event_clock() {
#if defined(PSX_SDL3)
    return SDL_GetTicksNS();
#else
    return uint64_t(SDL_GetTicks64()) * 1000000ULL;
#endif
}
bool mode(const Option &option) {
    return option.key == "video.fullscreen"sv || option.key == "disruptor.resolution"sv;
}
bool try_mode(const Option &option, int index) {
    return option.key == "video.fullscreen"sv ? psx_host_video_set_fullscreen_mode(index) != 0
                                              : apply_resolution(disruptor::resolution::at(index)) != 0;
}
std::string reason(const Row &row) {
    if (!g_preferences.loaded) return "CANNOT READ SETTINGS";
    if (row.language && page.discs.size() < 2) return "ADD A DISC IN THE LAUNCHER";
    if (row.binding == Binding::pick && !value(*find_option("disruptor.number_keys"))) return "ENABLE QUICK SELECT KEYS";
    if (!row.option) return {};
    const auto key = std::string_view(row.option->key);
    if (key == "disruptor.resolution" && psx_host_video_get_fullscreen_mode() == 1) return "BORDERLESS USES DESKTOP RESOLUTION";
    if (key == "video.renderer" && row.option->highest < 2) return "VULKAN IS NOT AVAILABLE IN THIS VERSION";
    if (key == "disruptor.movie_filter" && g_preferences.pending.hd_movies) return "DISABLED FOR HD MOVIES";
    const auto enabled = [](const Option &parent) { return settings::always_enabled(parent.key) || value(parent) != 0; };
    if (!settings::applies(*row.option, enabled)) {
        for (auto need : row.option->needs) {
            const auto &parent = *find_option(need);
            if (!enabled(parent) || !settings::applies(parent, enabled))
                return std::string(local("ENABLE")) + " " + std::string(local(upper(parent.label)));
        }
        return "UNAVAILABLE";
    }
    return {};
}
bool pending_restart(const Row &row) {
    if (!row.restart) return false;
    if (row.language) return page.active_disc != g_language_disc;
    const auto found = page.active.find(row.option->key);
    return found != page.active.end() && found->second != value(*row.option);
}
bool editable(const Row &row) {
    return !row.heading && reason(row).empty();
}
void save() {
    if (!page.changed) return;
    page.changed = false;
    if (!flush_preferences()) page.message = "SETTINGS NOT SAVED";
}
#if defined(PSX_SDL3)
// Wake the main event loop even if the driver has stopped presenting.
Uint32 SDLCALL timeout_event(void *, SDL_TimerID, Uint32) {
    SDL_Event event{};
    event.type = SDL_EVENT_USER;
    return SDL_PushEvent(&event) ? 0u : 100u;
}
#endif
static void restore_defaults() {
    for (const Row &item : page.rows)
        if (item.option && !mode(*item.option) && (item.option->key != "video.renderer"sv || item.option->highest > 1))
            mark(item.option->key, item.option->initial);
    apply_pc_changes();
    page.changed = true;
    save();
}
void finish_mode(bool keep) {
    if (!page.preview) return;
    gl_renderer_render_thread_sync("display preview");
    invalidate();
    const Option &option = *page.preview;
    page.preview = nullptr;
    const bool reset_display = std::exchange(page.resetting_display, false);
#if defined(PSX_SDL3)
    if (page.timer) SDL_RemoveTimer(std::exchange(page.timer, 0));
#endif
    const auto now = event_clock();
    if (now >= page.deadline) page.reject_through = page.deadline;
    if (!keep || now >= page.deadline) {
        const auto &old = page.before;
        const bool restored = psx_host_video_set_resolution(old.width, old.height) != 0;
        if (!psx_host_video_set_fullscreen_mode(old.mode) || !restored) page.message = "COULD NOT RESTORE DISPLAY";
        if (!old.mode) {
#if defined(PSX_SDL3)
            const bool resized = SDL_SetWindowSize(g_menu.window, old.window_width, old.window_height);
            const bool moved = SDL_SetWindowPosition(g_menu.window, old.x, old.y);
            const bool state = !old.maximized || SDL_MaximizeWindow(g_menu.window);
            if (!resized || !moved || !state) page.message = "COULD NOT RESTORE DISPLAY";
#else
            SDL_SetWindowSize(g_menu.window, old.window_width, old.window_height);
            SDL_SetWindowPosition(g_menu.window, old.x, old.y);
            if (old.maximized) SDL_MaximizeWindow(g_menu.window);
#endif
        }
        return;
    }
    mark(option.key, page.trial);
    if (reset_display) {
        mark_fullscreen(find_option("video.fullscreen")->initial);
        restore_defaults();
        return;
    }
    page.changed = true;
    save();
}
void change(const Option &option, int requested) {
    gl_renderer_render_thread_sync("option change");
    if (!g_preferences.loaded) {
        page.message = "CANNOT READ SETTINGS";
        return;
    }
    if (option.key == "video.fullscreen"sv) {
        invalidate();
        page.mode_choice = requested == psx_host_video_get_fullscreen_mode() ? -1 : requested;
        page.message.clear();
        return;
    }
    if (mode(option)) {
        auto &old = page.before;
        old.mode = psx_host_video_get_fullscreen_mode();
        psx_host_video_get_resolution(&old.width, &old.height);
        SDL_GetWindowPosition(g_menu.window, &old.x, &old.y);
        SDL_GetWindowSize(g_menu.window, &old.window_width, &old.window_height);
        old.maximized = (SDL_GetWindowFlags(g_menu.window) & SDL_WINDOW_MAXIMIZED) != 0;
        if (!try_mode(option, requested)) {
            page.message = "MODE UNAVAILABLE";
            return;
        }
        page.affirmative = false;
        page.preview = &option;
        page.trial = requested;
        page.deadline = event_clock() + 15000000000ULL;
#if defined(PSX_SDL3)
        page.timer = SDL_AddTimer(15025, timeout_event, nullptr);
        if (!page.timer) {
            finish_mode(false);
            return;
        }
#endif
        page.repeat = Action::none;
        page.hits.clear();
        return;
    }
    if (option.key == "video.supersampling"sv && !disruptor_adaptive_resolution_set_scale(requested + 1)) {
        page.message = "MODE UNAVAILABLE";
        return;
    }
    if (option.key == "video.vsync"sv && !psx_host_video_set_vsync(requested - 1)) {
        page.message = "MODE UNAVAILABLE";
        return;
    }
    if (option.key == "disruptor.horizontal_sensitivity"sv)
        mark_sensitivity(requested / 1000.0);
    else
        mark(option.key, requested);
    if (option.key != "video.supersampling"sv && option.key != "video.vsync"sv) apply_pc_changes();
    page.message.clear();
    page.changed = true;
    if (page.drag < 0 && page.repeat == Action::none) save();
}
void reset() {
    gl_renderer_render_thread_sync("options reset");
    if (!g_preferences.loaded) {
        page.message = "CANNOT READ SETTINGS";
        return;
    }
    if (page.category == int(settings::Page::bindings)) {
        page.message = page.bindings.reset(page.tab());
        return;
    }
    if (page.category == int(settings::Page::display)) {
        const auto &fullscreen = *find_option("video.fullscreen");
        const auto &resolution = *find_option("disruptor.resolution");
        if (value(resolution) != resolution.initial) {
            // Save the whole display reset only after Keep. The trial captures the previous window first.
            change(resolution, resolution.initial);
            if (!page.preview) return;
            page.resetting_display = true;
            if (value(fullscreen) != fullscreen.initial && !try_mode(fullscreen, fullscreen.initial)) {
                finish_mode(false);
                page.message = "MODE UNAVAILABLE";
            }
            return;
        }
        if (value(fullscreen) != fullscreen.initial && !try_mode(fullscreen, fullscreen.initial)) {
            page.message = "MODE UNAVAILABLE";
            return;
        }
        mark_fullscreen(fullscreen.initial);
    }
    restore_defaults();
}

std::string printed(const Option &option, int current) {
    if (option.kind == Kind::toggle) return current ? "ON" : "OFF";
    if (option.kind == Kind::choice) {
        if (option.key == "video.aspect_ratio"sv && current == 4) return "MATCH WINDOW";
        if (option.key == "video.fullscreen"sv && current > 0) return current == 1 ? "BORDERLESS" : "FULLSCREEN";
        if (option.key == "video.vsync"sv) return current == 0 ? "ADAPTIVE" : current == 1 ? "OFF" : "ON";
        if (option.key == "disruptor.texture_filtering"sv && current == 0) return "NEAREST";
        return upper(option.choices[current]);
    }
    if (option.unit == Unit::frames && !current) return "AUTO";
    if (option.unit == Unit::thousandths) {
        char text[24]{};
        const auto result = std::to_chars(text, text + sizeof(text), double(current) / option.initial, std::chars_format::fixed, 2);
        return std::string(text, result.ptr) + "X";
    }
    return std::to_string(current) + (option.unit == Unit::percent ? "%" : option.unit == Unit::frames ? " FPS" : "");
}

}  // namespace pc
}  // namespace disruptor::menu
