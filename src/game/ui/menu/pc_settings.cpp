#include "game/ui/menu/menu.h"
#include "game/ui/menu/pc_page.h"
#include <charconv>
namespace disruptor::menu {
namespace pc {
Page page;
std::mutex layout_mutex;
PresentedLayout shown_layout{};
constexpr int trigger_release = 8000, trigger_press = 16384;
bool controller_tab() {
    return page.category == int(settings::Page::controls) && page.tab() == 2;
}
void invalidate() {
    page.hover_row = -1;
    page.hits.clear();
    page.press_x = page.press_y = -1;
    page.repeat = Action::none;
    page.drag = -1;
    page.scrolling = false;
}
void refresh_family() {
#if defined(PSX_SDL3)
    const auto id = settings::pad_shown(g_menu.pad_in_use);
    page.pad_id = id;
    page.pad_connected = id != 0;
    page.family = id ? settings::family_of(SDL_GetGamepadTypeForID(id)) : settings::PadFamily::xbox;
    page.axes.fill(0);
    if (auto *pad = id ? SDL_GetGamepadFromID(id) : nullptr)
        for (int i = 0; i < 4; ++i)
            page.axes[i] = SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(i));
#endif
}
void show_dialog(Dialog dialog) {
    save();
    invalidate();
    page.dialog = dialog;
    page.affirmative = false;
}
void adjust(const Row &row, int direction) {
    const auto &option = *row.option;
    int now = value(option);
    int target = now + direction;
    const int minimum = option.key == "video.renderer"sv ? 1 : option.lowest;
    if (option.kind == Kind::slider) {
        target = std::clamp(target, minimum, option.highest);
        if (option.unit == Unit::frames && now == minimum && direction < 0) target = 0;
    } else if (target > option.highest)
        target = minimum;
    else if (target < minimum)
        target = option.highest;
    if (target != now) change(option, target);
}
int wrap(int index, int total) {
    return (index + total) % total;
}

void select(int index, int tab = -1) {
    save();
    const int category = wrap(index, count);
    if (category == int(settings::Page::bindings) && page.category != category) page.bindings.read();
    page.category = category;
    if (tab >= 0) page.tabs[category] = tab;
    rows();
}
void focus(int index) {
    if (page.pos().cursor != index) page.message.clear();
    page.pos().cursor = index;
    if (page.visible > 0) page.pos().first = std::clamp(page.pos().first, index - page.visible + 1, index);
}
void step(int direction) {
    int index = page.pos().cursor;
    do
        index = wrap(index + direction, int(page.rows.size()));
    while (page.rows[index].heading);
    focus(index);
}
void confirm(bool yes) {
    const auto dialog = std::exchange(page.dialog, Dialog::none);
    const auto &row = page.rows[page.pos().cursor];
    invalidate();
    if (page.preview)
        finish_mode(yes);
    else if (dialog == Dialog::profile) {
        if (yes)
            page.message = page.bindings.profile(page.profile_action(), page.profile_slot());
        else
            page.dialog = Dialog::profiles;
    } else if (yes)
        switch (dialog) {
        case Dialog::reset:
            reset();
            break;
        case Dialog::logout:
            disruptor_achievements_sign_out();
            page.message = "SIGNED OUT";
            break;
        case Dialog::conflict:
            page.message = page.bindings.assign(row.binding, row.index, page.column, page.proposed);
            break;
        default:
            break;
        }
    pc_sound = yes ? Cue::accept : Cue::back;
}
bool allow_reset() {
    return g_preferences.loaded;
}
bool has_picker(const Row &row) {
    return row.option && row.option->kind == Kind::choice && row.option->highest >= 2 && row.option->key != "video.fullscreen"sv &&
           row.option->key != "video.renderer"sv;
}
void act(Action action) {
    auto &row = page.rows[page.pos().cursor];
    if (page.testing) {
        if (action == Action::test_sticks || action == Action::back || action == Action::enter) {
            page.testing = false;
            page.wait_for_center = std::max(std::abs(page.axes[0]), std::abs(page.axes[1])) > 11000;
            invalidate();
            pc_sound = Cue::back;
        }
        return;
    }
    if (action == Action::test_sticks) {
        if (controller_tab() && page.pad_connected && !page.modal() && !page.entering && page.visible > 0) {
            invalidate();
            page.testing = true;
            pc_sound = Cue::accept;
        }
        return;
    }
    pc_sound = action == Action::back ? Cue::back : action == Action::enter ? Cue::accept : Cue::move;
    if (page.dialog == Dialog::profiles) {
        if (action == Action::back || action == Action::profiles) {
            page.dialog = Dialog::none;
            invalidate();
            pc_sound = Cue::back;
        } else if (action == Action::up || action == Action::down) {
            page.profile_cell ^= 2;
            if (!page.profile_available(page.profile_cell)) --page.profile_cell;
        } else if (action == Action::left || action == Action::right) {
            if (page.profile_available(page.profile_cell ^ 1)) page.profile_cell ^= 1;
        } else if (action == Action::enter && page.profile_available(page.profile_cell)) {
            show_dialog(Dialog::profile);
        }
        return;
    }
    if (action == Action::profiles) {
        if (page.category == int(settings::Page::bindings) && g_preferences.loaded && !page.modal()) {
            page.profile_cell = 0;
            show_dialog(Dialog::profiles);
            pc_sound = Cue::accept;
        }
        return;
    }
    if (page.picker >= 0) {
        const auto &option = *row.option;
        if (action == Action::back || action == Action::enter) {
            const int selection = std::exchange(page.picker, -1);
            invalidate();
            if (action == Action::enter && editable(row) && selection != value(option)) change(option, selection);
        } else if (action == Action::up || action == Action::down || action == Action::left || action == Action::right) {
            page.picker = wrap(page.picker + ((action == Action::up || action == Action::left) ? -1 : 1), option.highest + 1);
        }
        return;
    }
    if (page.preview || page.dialog != Dialog::none) {
        if (action == Action::left || action == Action::up) page.affirmative = true;
        if (action == Action::right || action == Action::down) page.affirmative = false;
        if (action == Action::back || action == Action::enter) confirm(action == Action::enter && page.affirmative);
        return;
    }
    if (page.mode_choice >= 0) {
        if (action == Action::left || action == Action::right)
            adjust(row, action == Action::left ? -1 : 1);
        else if (action == Action::enter) {
            const int choice = std::exchange(page.mode_choice, -1);
            page.repeat = Action::none;
            gl_renderer_render_thread_sync("fullscreen change");
            if (psx_host_video_set_fullscreen_mode(choice)) {
                mark_fullscreen(choice);
                page.changed = true;
                save();
            } else
                page.message = "MODE UNAVAILABLE";
            invalidate();
        } else if (action == Action::back) {
            page.mode_choice = -1;
            invalidate();
        }
        return;
    }
    if (page.entering) {
        if (action == Action::back || action == Action::enter) {
            page.entering = false;
            invalidate();
            if (action == Action::enter && !page.number.empty() && editable(row)) {
                double number = 0;
                const auto end = page.number.data() + page.number.size();
                const auto parsed = std::from_chars(page.number.data(), end, number);
                if (row.option->unit == Unit::thousandths) number = std::round(number * row.option->initial);
                if (parsed.ec == std::errc{} && parsed.ptr == end && number >= row.option->lowest && number <= row.option->highest)
                    change(*row.option, int(number));
                else
                    page.message = "VALUE OUT OF RANGE";
            }
            page.number.clear();
        }
        return;
    }
    const auto tabs = tabs_for(page.category);
    if (action == Action::default_value) {
        if (!editable(row)) return;
        if (row.option && value(*row.option) != row.option->initial) change(*row.option, row.option->initial);
        if (row.language && !g_language_disc.empty()) {
            mark_language_disc("");
            page.changed = true;
            save();
        }
    } else if (action == Action::back) {
        set_menu_open(false);
    } else if (action == Action::next || action == Action::previous) {
        select(page.category + (action == Action::next ? 1 : -1));
    } else if (action == Action::next_tab || action == Action::prev_tab) {
        const int offset = action == Action::next_tab ? 1 : -1;
        if (!tabs.empty()) select(page.category, wrap(page.tab() + offset, int(tabs.size())));
    } else if (action == Action::up || action == Action::down) {
        step(action == Action::up ? -1 : 1);
    } else if (action == Action::reset) {
        if (allow_reset()) show_dialog(Dialog::reset);
    } else if (!editable(row)) {
        page.message = reason(row);
    } else if (row.achievement >= 0)
        return;
    else if (row.language) {
        const auto current = std::find(page.discs.begin(), page.discs.end(), g_language_disc);
        const int index = int(current - page.discs.begin());
        mark_language_disc(page.discs[wrap(index + (action == Action::left ? -1 : 1), int(page.discs.size()))]);
        page.changed = true;
        save();
    } else if (row.sign_out) {
        if (action == Action::enter) show_dialog(Dialog::logout);
    } else if (row.binding != Binding::none) {
        if (action == Action::enter) {
            invalidate();
            page.capturing = true;
        } else if (row.binding != Binding::pad)
            page.column = action == Action::left ? 0 : 1;
    } else if (row.option) {
        if (has_picker(row) && action == Action::enter) {
            invalidate();
            page.picker = value(*row.option);
            page.message.clear();
        } else if (row.option->kind == Kind::slider && action == Action::enter) {
            if (page.device != Device::pad) {
                invalidate();
                page.entering = true;
                page.message.clear();
            }
        } else
            adjust(row, action == Action::left ? -1 : 1);
    }
}
void slider(int x) {
    if (page.drag < 0) return;
    const Option &option = *page.rows[page.drag].option;
    const float fraction = std::clamp(float(x - page.slider.x) / std::max(1, page.slider.w), 0.f, 1.f);
    const int low = settings::to_position(option, option.lowest, option.highest);
    const int high = settings::to_position(option, option.highest, option.highest);
    const int home = settings::to_position(option, option.initial, option.highest);
    const int home_pixel = page.slider.x + page.slider.w * (home - low) / std::max(1, high - low);
    const int position = option.unit == Unit::thousandths && x == home_pixel ? home : low + int(std::lround((high - low) * fraction));
    const int next = settings::from_position(option, position, option.highest);
    if (next != value(option)) change(option, next);
}

void scroll_to(int first) {
    page.hover_row = -1;
    auto &pos = page.pos();
    pos.first = std::clamp(first, 0, std::max(0, int(page.rows.size()) - page.visible));
    page.press_x = page.press_y = -1;
    page.hits.clear();
}
void scroll_drag() {
    const int range = page.list.h - page.scrollbar.h;
    if (range > 0)
        scroll_to(
            int(std::lround((page.y - page.list.y - page.scroll_offset) * double(int(page.rows.size()) - page.visible) / range)));
}
void point(float x, float y, bool click) {
    // Event coordinates must never select a row in a replacement layout still waiting for its first swap.
    int w = 0, h = 0;
#if defined(PSX_SDL3)
    double px = 0, py = 0;
    if (!disruptor_mouse_menu_position(x, y, &px, &py, &w, &h)) return;
    const int hidden = psx_host_ui_hidden_rows();
    {
        const std::scoped_lock lock(layout_mutex);
        if (page.layout && (page.layout != shown_layout.id || w != shown_layout.width ||
                            h != shown_layout.height || hidden != shown_layout.hidden)) return;
    }
    if (!page.width || !page.height) {
        page.width = w;
        page.height = h;
    }
    page.x = int(px * page.width / w);
    page.y = int(py * page.height / h);
#else
    SDL_GetWindowSize(g_menu.window, &w, &h);
    {
        const std::scoped_lock lock(layout_mutex);
        if (page.layout && page.layout != shown_layout.id) return;
    }
    page.x = int(x * page.width / std::max(1, w));
    page.y = int(y * page.height / std::max(1, h));
#endif
    page.device = Device::mouse;
    page.cursor_visible = true;
    const int previous_hover = std::exchange(page.hover_row, -1);
    if (page.scrolling) {
        scroll_drag();
        return;
    }
    if (page.drag >= 0) {
        slider(page.x);
        return;
    }
    for (int id = 0; id < int(page.hits.size()); ++id) {
        const auto hit = page.hits[id];
        if (!hit.box.contains(page.x, page.y)) continue;
        if (hit.kind == HitKind::pick) page.picker = hit.index;
        if (!click) {
            if (!page.modal() && !page.testing && !page.entering && page.mode_choice < 0 &&
                (hit.kind == HitKind::row || hit.kind == HitKind::number || hit.kind == HitKind::track)) {
                // Crossing other rows on the way to Default must not change its target.
                page.hover_row = hit.index;
                if (previous_hover != hit.index) page.hover_after = Tick::now() + std::chrono::milliseconds(85);
            }
            return;
        }
        if (page.testing && hit.kind != HitKind::command) return;
        if (page.mode_choice >= 0 && hit.kind == HitKind::row && hit.index == page.pos().cursor && hit.action == Action::enter) return;
        if (page.mode_choice >= 0 && hit.kind != HitKind::command && (hit.kind != HitKind::row || hit.index != page.pos().cursor)) {
            act(Action::back);
            return;
        }
        if (page.entering) {
            if (hit.kind == HitKind::command && (hit.action == Action::enter || hit.action == Action::back))
                act(hit.action);
            else
                act(Action::back);
            return;
        }
        page.press_x = page.x;
        page.press_y = page.y;
        page.pressed_until = Tick::now() + std::chrono::milliseconds(105);
        switch (hit.kind) {
        case HitKind::pick:
            act(Action::enter);
            break;
        case HitKind::choice:
            if (page.dialog == Dialog::profiles) {
                if (hit.index == 4) {
                    page.back_button = SDL_BUTTON_LEFT;
                } else if (page.profile_available(hit.index)) {
                    page.profile_cell = hit.index;
                    act(Action::enter);
                }
            } else
                confirm(hit.index == 0);
            break;
        case HitKind::category:
            select(hit.index);
            pc_sound = Cue::accept;
            break;
        case HitKind::tab:
            select(page.category, hit.index);
            pc_sound = Cue::accept;
            break;
        case HitKind::command:
            if (hit.action == Action::default_value) focus(hit.index);
            if (hit.action == Action::back)
                page.back_button = SDL_BUTTON_LEFT;
            else
                act(hit.action);
            break;
        case HitKind::scroll:
            page.scrolling = true;
            page.scroll_offset = page.y >= page.scrollbar.y && page.y < page.scrollbar.y + page.scrollbar.h ? page.y - page.scrollbar.y
                                                                                                            : page.scrollbar.h / 2;
            scroll_drag();
            break;
        default: {
            if (hit.index < 0 || hit.index >= int(page.rows.size())) return;
            focus(hit.index);
            const auto &row = page.rows[hit.index];
            if (!editable(row)) return;
            if (hit.kind == HitKind::track) {
                page.slider = hit.box;
                page.drag = hit.index;
                slider(page.x);
            } else if (hit.kind == HitKind::number) {
                invalidate();
                page.entering = true;
                page.message.clear();
            } else if (!row.option || row.option->kind != Kind::slider) {
                page.column = hit.action == Action::alternate ? 1 : 0;
                act(hit.action == Action::alternate ? Action::enter : hit.action);
            }
            break;
        }
        }
        return;
    }
}
Action key(SDL_Scancode code) {
    switch (code) {
    case SDL_SCANCODE_UP:
        return Action::up;
    case SDL_SCANCODE_DOWN:
        return Action::down;
    case SDL_SCANCODE_LEFT:
        return Action::left;
    case SDL_SCANCODE_RIGHT:
        return Action::right;
    case SDL_SCANCODE_ESCAPE:
#if DISRUPTOR_DEV_TOOLS
    case SDL_SCANCODE_GRAVE:
#endif
        return Action::back;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
    case SDL_SCANCODE_SPACE:
        return Action::enter;
    case SDL_SCANCODE_PAGEUP:
        return Action::prev_tab;
    case SDL_SCANCODE_PAGEDOWN:
        return Action::next_tab;
    case SDL_SCANCODE_TAB:
        return (SDL_GetModState() & KMOD_SHIFT) ? Action::previous : Action::next;
    case SDL_SCANCODE_BACKSPACE:
        return Action::default_value;
    case SDL_SCANCODE_P:
        return page.category == int(settings::Page::bindings) ? Action::profiles : Action::none;
    case SDL_SCANCODE_T:
        return Action::test_sticks;
    case SDL_SCANCODE_R:
        return Action::reset;
    default:
        return Action::none;
    }
}
#if defined(PSX_SDL3)
constexpr const char *buttons[] = {
    "a", "b", "x", "y", "back", "", "start", "leftstick", "rightstick", "leftshoulder", "rightshoulder"};

Action pad(std::string_view source) {
    const auto control = page.bindings.navigation.control(source);
    if (control == "a") return Action::enter;
    if (control == "b" || control == "start") return Action::back;
    if (control == "x") return Action::default_value;
    if (control == "y") return Action::reset;
    if (control == "lefttrigger") return Action::previous;
    if (control == "righttrigger") return Action::next;
    if (control == "leftshoulder") return Action::prev_tab;
    if (control == "rightshoulder") return Action::next_tab;
    if (control == "leftstick")
        return page.category == int(settings::Page::bindings) ? Action::profiles : Action::test_sticks;
    return Action::none;
}

Action pad_button(Uint8 button) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return Action::up;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return Action::down;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return Action::left;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return Action::right;
    default: return button < std::size(buttons) ? pad(buttons[button]) : Action::none;
    }
}
#endif

void update() {
    if (page.hover_row >= 0 && Tick::now() >= page.hover_after) {
        const int row = std::exchange(page.hover_row, -1);
        if (page.device == Device::mouse && !page.modal() && !page.entering && !page.testing && page.mode_choice < 0) focus(row);
    }
    if (page.preview && event_clock() >= page.deadline) finish_mode(false);
    if (page.changed && page.repeat == Action::none && page.drag < 0) save();
    if (page.repeat != Action::none && Tick::now() >= page.next) {
        act(page.repeat);
        page.next = Tick::now() + std::chrono::milliseconds(Tick::now() - page.started > std::chrono::seconds(1) ? 46 : 100);
    }
}
}  // namespace pc
using namespace pc;
void pc_start_session() {
    page.active_disc = g_language_disc;
    page.active.clear();
    for (const char *key :
         {"video.renderer", "disruptor.enhanced_skyboxes", "disruptor.achievements_encore", "disruptor.achievements_unofficial"})
        page.active[key] = settings::stored(g_preferences.pending, *find_option(key));
}
void pc_open(ReturnTo parent, bool playback) {
    auto active = std::move(page.active);
    auto active_disc = std::move(page.active_disc);
    page = {};
    page.active = std::move(active);
    page.active_disc = std::move(active_disc);
    refresh_family();
    page.bindings.read_navigation();
    page.discs.push_back("");
    for (const auto &disc : g_preferences.pending.language_discs)
        if (!disc.empty()) page.discs.push_back(disc);
    if (std::find(page.discs.begin(), page.discs.end(), g_language_disc) == page.discs.end()) page.discs.push_back(g_language_disc);
    prepare_pc_font(parent == ReturnTo::title);
    page.font = state_screen::font();
    if (page.font.ready()) {
        // Supply the missing punctuation with the current font palette.
        unsigned brightest = 1;
        for (unsigned entry = 2; entry < 16; ++entry)
            if ((page.font.palette[entry] & 32767) > (page.font.palette[brightest] & 32767)) brightest = entry;
        const auto symbol = [brightest](int glyph, std::array<unsigned, 7> pixels) {
            page.font.widths[glyph] = 8;
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x)
                    page.font.glyphs[glyph * 64 + y * 8 + x] =
                        y < 7 && (pixels[y] & (1u << (6 - std::min(x, 6)))) && x < 7 ? static_cast<uint8_t>(brightest) : 0;
        };
        symbol(0, {97, 98, 4, 8, 16, 35, 67});
        symbol(1, {0, 0, 0, 0, 0, 24, 24});
        symbol(2, {48, 72, 72, 48, 74, 68, 58});
        page.font.widths[1] = 5;
    }
    if (!playback) {
        // The parent polls the pad before SDL delivers all events from the same press.
        page.reject_through = event_clock();
        page.wait_for_center = std::max(std::abs(page.axes[0]), std::abs(page.axes[1])) > 11000;
        remember_held_triggers(page.triggers, trigger_release);
        pc_parent = parent;
        pc_sound = parent == ReturnTo::title ? Cue::accept : Cue::silent;
    }
#if defined(PSX_SDL3)
    if (g_menu.pad_in_use.pad_last()) {
        page.device = Device::pad;
    } else if (g_menu.pad_in_use.mouse_last() && !playback && !disruptor_mouse_cursor_hidden()) {
        double x = 0, y = 0;
        if (disruptor_mouse_menu_pointer(&x, &y, &page.width, &page.height)) {
            page.x = int(x);
            page.y = int(y);
            page.cursor_visible = true;
            page.device = Device::mouse;
        }
    }
#endif
    select(0);
}
void pc_close() {
    finish_mode(false);
    save();
    pc_parent = ReturnTo::none;
    pc_sound = Cue::silent;
    page.repeat = Action::none;
}
bool pc_event(const SDL_Event &event) {
    Action action = Action::none;
    if (page.preview && event_clock() >= page.deadline) finish_mode(false);
    // Drop stale presses on entry and after a display timeout, but always process releases.
#if defined(PSX_SDL3)
    if (page.reject_through && event.common.timestamp <= page.reject_through &&
        (event.type == SDL_KEYDOWN || event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
         (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && std::abs(int(event.gaxis.value)) > trigger_press)))
        return true;
#else
    // SDL2 events on the deadline tick are stale. Unsigned subtraction spans the tick counter wrap.
    const uint64_t now_ms = SDL_GetTicks64();
    const Uint32 age_ms = Uint32(now_ms) - event.common.timestamp;
    if (page.reject_through && now_ms >= age_ms && now_ms - age_ms <= page.reject_through / 1000000ULL &&
        (event.type == SDL_KEYDOWN || event.type == SDL_MOUSEBUTTONDOWN))
        return true;
#endif
    if (event.type == SDL_QUIT) return false;
    if (page.rows.empty()) return true;
#if defined(PSX_SDL3)
    if (event.type == SDL_EVENT_MOUSE_MOTION && (event.motion.xrel || event.motion.yrel)) page.repeat = Action::none;
    if (event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED || event.type == SDL_EVENT_GAMEPAD_REMAPPED)
        refresh_family();
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
        (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && std::abs(int(event.gaxis.value)) > 19000)) {
        const auto id = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? event.gbutton.which : event.gaxis.which;
        if (page.pad_id != id) {
            page.pad_id = id;
            refresh_family();
        }
    }
    if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && event.gaxis.axis <= SDL_GAMEPAD_AXIS_RIGHTY &&
        event.gaxis.which == page.pad_id) {
        page.axes[event.gaxis.axis] = event.gaxis.value;
        if (page.wait_for_center && std::max(std::abs(page.axes[0]), std::abs(page.axes[1])) <= 11000) page.wait_for_center = false;
        if (page.testing || page.wait_for_center) return true;
    }
    if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION &&
        (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || event.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) {
        const bool left = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
        const auto trigger = left ? state_browser::Trigger::left : state_browser::Trigger::right;
        const int value = event.gaxis.value;
        if (value >= trigger_release && value <= trigger_press) return true;
        const bool pressed = page.triggers.update(event.gaxis.which, trigger, value, trigger_release);
        if (!pressed && value > trigger_press) return true;
        if (pressed && !page.capturing) {
            page.device = Device::pad;
            action = pad(left ? "lefttrigger" : "righttrigger");
        }
    }
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return false;
    if (event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        page.testing = false;
        invalidate();
        return false;
    }
    if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED || event.type == SDL_EVENT_GAMEPAD_ADDED) {
        remember_held_triggers(page.triggers, trigger_release);
        return false;
    }
    if (event.type == SDL_EVENT_GAMEPAD_REMOVED) {
        page.triggers.remove(event.gdevice.which);
        if (page.close_on_release && event.gdevice.which != page.release_device) return false;
    }
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST || event.type == SDL_EVENT_GAMEPAD_REMOVED) {
        page.testing = page.wait_for_center = false;
        page.mode_choice = page.picker = -1;
        page.number.clear();
        page.entering = false;
        page.capturing = false;
        page.back_button = 0;
        page.release_type = 0;
        page.close_on_release = false;
        page.scrolling = false;
        page.drag = -1;
        page.repeat = Action::none;
        save();
        if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) finish_mode(false);
        return false;
    }
#endif
    if (page.back_button) {
        if (event.type == SDL_MOUSEBUTTONUP && event.button.button == page.back_button) {
            page.back_button = 0;
            act(Action::back);
        }
        return true;
    }
#if defined(PSX_SDL3)
    if (page.release_type) {
        const int code = page.release_code;
        if (event.type == page.release_type &&
            ((event.type == SDL_EVENT_KEY_UP && event.key.scancode == code) ||
             (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == code) ||
             (event.type == SDL_EVENT_GAMEPAD_BUTTON_UP && event.gbutton.which == page.release_device &&
              event.gbutton.button == code) ||
             (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && event.gaxis.which == page.release_device && event.gaxis.axis == code &&
              event.gaxis.value < trigger_release))) {
            page.release_type = 0;
            if (std::exchange(page.close_on_release, false)) act(Action::back);
        }
        return true;
    }
    if (page.capturing) {
        const Row &row = page.rows[page.pos().cursor];
        std::string name;
        if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
            page.device = Device::keyboard;
            if (event.key.scancode == SDL_SCANCODE_ESCAPE) {
                page.capturing = false;
                disruptor_menu_back_taken();
            } else if (row.binding == Binding::pad)
                return true;
            else
                name = SDL_GetScancodeName(event.key.scancode);
            page.release_type = SDL_EVENT_KEY_UP;
            page.release_code = event.key.scancode;
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            page.device = Device::mouse;
            if (row.binding == Binding::action && page.column == 1) {
                for (auto [label, button] : settings::mouse_buttons)
                    if (event.button.button == button) name = label;
            } else if (event.button.button == SDL_BUTTON_RIGHT)
                page.capturing = false;
            page.release_type = SDL_EVENT_MOUSE_BUTTON_UP;
            page.release_code = event.button.button;
        } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            page.device = Device::pad;
            if (event.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT)
                page.capturing = false;
            else if (row.binding == Binding::pad && event.gbutton.button < std::size(buttons))
                name = buttons[event.gbutton.button];
            else if (pad_button(event.gbutton.button) == Action::back)
                page.capturing = false;
            page.release_type = SDL_EVENT_GAMEPAD_BUTTON_UP;
            page.release_code = event.gbutton.button;
            page.release_device = event.gbutton.which;
        } else if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && event.gaxis.value > trigger_press &&
                   (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || event.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) {
            page.device = Device::pad;
            const auto *trigger = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? "lefttrigger" : "righttrigger";
            if (row.binding == Binding::pad)
                name = trigger;
            else if (pad(trigger) == Action::back)
                page.capturing = false;
            else
                return true;
            page.release_type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
            page.release_code = event.gaxis.axis;
            page.release_device = event.gaxis.which;
        }
        if (!name.empty()) {
            page.capturing = false;
            page.conflict = page.bindings.conflict(row.binding, row.index, page.column, name);
            if (!page.conflict.empty()) {
                page.proposed = name;
                show_dialog(Dialog::conflict);
            } else
                page.message = page.bindings.assign(row.binding, row.index, page.column, name);
        }
        return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
        const auto code = event.key.scancode;
        if (event.key.repeat && (key(code) < Action::up || key(code) > Action::right)) return true;
        if (!page.modal() && !page.testing) {
            const auto &row = page.rows[page.pos().cursor];
            if (row.option && row.option->kind == Kind::slider && editable(row)) {
                if (code == SDL_SCANCODE_BACKSPACE && !page.number.empty()) {
                    page.number.pop_back();
                    return true;
                }
                if ((code == SDL_SCANCODE_PERIOD || code == SDL_SCANCODE_COMMA || code == SDL_SCANCODE_KP_PERIOD) &&
                    row.option->unit == Unit::thousandths && page.number.find('.') == std::string::npos) {
                    page.entering = true;
                    page.device = Device::keyboard;
                    page.message.clear();
                    if (page.number.empty()) page.number = "0";
                    page.number += '.';
                    return true;
                }
                if ((code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_0) || (code >= SDL_SCANCODE_KP_1 && code <= SDL_SCANCODE_KP_0)) {
                    page.entering = true;
                    page.device = Device::keyboard;
                    page.message.clear();
                    const auto first = code >= SDL_SCANCODE_KP_1 ? SDL_SCANCODE_KP_1 : SDL_SCANCODE_1;
                    if (page.number.size() < 5) page.number += char('0' + (code - first + 1) % 10);
                    return true;
                }
            }
        }
    }
#endif
    // The parent menu also polls SDL_GetMouseState. Keep capture through the release of Back.
    if (event.type == SDL_MOUSEBUTTONUP) {
        page.scrolling = false;
        page.drag = -1;
        save();
        return true;
    }
    if (event.type == SDL_MOUSEBUTTONDOWN) {
        page.repeat = Action::none;
        if (event.button.button == SDL_BUTTON_RIGHT) {
            page.device = Device::mouse;
            page.scrolling = false;
            page.drag = -1;
            save();
            page.back_button = SDL_BUTTON_RIGHT;
        } else if (event.button.button == SDL_BUTTON_LEFT)
            point(event.button.x, event.button.y, true);
        return true;
    }
    if (event.type == SDL_MOUSEMOTION) {
        if (!event.motion.xrel && !event.motion.yrel) return true;
        point(event.motion.x, event.motion.y, false);
        return true;
    }
    if (event.type == SDL_MOUSEWHEEL && event.wheel.y != 0) {
        if (page.picker >= 0) {
            act(event.wheel.y > 0 ? Action::up : Action::down);
            return true;
        }
        page.repeat = Action::none;
        page.device = Device::mouse;
        if (!page.testing && !page.modal() && !page.entering && page.drag < 0 && int(page.rows.size()) > page.visible &&
            page.visible > 0) {
            int delta = std::clamp(int(std::lround(event.wheel.y * 3)), -page.visible, page.visible);
            if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) delta = -delta;
            scroll_to(page.pos().first - delta);
        }
        return true;
    }
#if defined(PSX_SDL3)
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
        page.repeat = Action::none;
        save();
    }
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        page.device = Device::pad;
        action = pad_button(event.gbutton.button);
    }
    if (action == Action::back && !page.modal() && !page.entering && !page.testing && page.mode_choice < 0) {
        // The parent polls the same button while it is held.
        const bool axis = event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION;
        page.repeat = Action::none;
        page.release_type = axis ? SDL_EVENT_GAMEPAD_AXIS_MOTION : SDL_EVENT_GAMEPAD_BUTTON_UP;
        page.release_device = axis ? event.gaxis.which : event.gbutton.which;
        page.release_code = axis ? event.gaxis.axis : event.gbutton.button;
        page.close_on_release = true;
        return true;
    }
    if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && event.gaxis.axis <= SDL_GAMEPAD_AXIS_LEFTY) {
        const bool horizontal = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX;
        if (std::abs(event.gaxis.value) < 11000) {
            if (horizontal == (page.repeat == Action::left || page.repeat == Action::right)) {
                page.repeat = Action::none;
                save();
            }
        } else if (std::abs(event.gaxis.value) > 19000) {
            action = horizontal ? (event.gaxis.value > 0 ? Action::right : Action::left)
                                : (event.gaxis.value > 0 ? Action::down : Action::up);
            if (action == page.repeat) return true;
            page.device = Device::pad;
        }
    }
    if (event.type == SDL_EVENT_KEY_DOWN) action = key(event.key.scancode);
#else
    if (event.type == SDL_KEYDOWN) action = key(event.key.keysym.scancode);
#endif
    if (event.type == SDL_KEYDOWN) {
        page.device = Device::keyboard;
        page.repeat = Action::none;
    }
    if (action != Action::none) {
        page.hover_row = -1;
        if (page.drag >= 0 || page.scrolling) {
            page.drag = -1;
            page.scrolling = false;
            save();
        }
        page.press_x = page.press_y = -1;
        if (!page.testing && !page.modal() && !page.entering && page.visible > 0 &&
            (page.pos().cursor < page.pos().first || page.pos().cursor >= page.pos().first + page.visible)) {
            int index = page.pos().first;
            while (index + 1 < int(page.rows.size()) && page.rows[index].heading)
                ++index;
            focus(index);
            if (action != Action::back && action != Action::next && action != Action::previous && action != Action::next_tab &&
                action != Action::prev_tab && action != Action::profiles)
                return true;
        }
        const auto *focused = page.rows[page.pos().cursor].option;
        const bool repeatable = action == Action::up || action == Action::down ||
                                (focused && focused->kind == Kind::slider && (action == Action::left || action == Action::right));
        if (page.device == Device::pad && !page.testing && !page.modal() && !page.entering && page.mode_choice < 0 && repeatable) {
            page.repeat = action;
            page.started = Tick::now();
            page.next = page.started + std::chrono::milliseconds(330);
        }
        if (action == Action::back) disruptor_menu_back_taken();
        act(action);
    }
    return true;
}

}  // namespace disruptor::menu
