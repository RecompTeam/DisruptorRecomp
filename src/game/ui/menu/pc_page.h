#pragma once
#include "game/ui/menu/menu.h"
#include "game/ui/menu/pc_bindings.h"
#include "game/settings/pages.h"
#include "game/ui/menu/pc_words.h"

namespace disruptor::menu::pc {
using namespace std::string_view_literals;
using settings::Kind;
using Tick = std::chrono::steady_clock;
inline constexpr const char *sections[] = {"DISPLAY", "GRAPHICS", "AUDIO", "CONTROLS", "KEYBINDINGS", "SYSTEM"};
inline constexpr int count = int(std::size(sections));
enum class Device { keyboard, mouse, pad };
enum class Action {
    none,
    alternate,
    default_value,
    up,
    down,
    left,
    right,
    enter,
    back,
    next,
    previous,
    reset,
    next_tab,
    prev_tab,
    test_sticks,
    profiles
};
struct Box {
    int x, y, w, h;
    bool contains(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};
enum class HitKind { category, tab, row, track, number, command, choice, scroll, pick };
struct Hit {
    Box box;
    HitKind kind;
    int index;
    Action action = Action::enter;
};
struct Row {
    std::string label, help;
    const Option *option = nullptr;
    bool heading = false;
    bool restart = false;
    Binding binding = Binding::none;
    int index = 0;
    bool language = false;
    bool sign_out = false;
    int achievement = -1;
};
enum class Dialog { none, reset, profiles, profile, logout, conflict };
struct Position {
    int cursor = 0, first = 0;
};
struct Page {
    uint64_t layout = 0;
    int category = 0;
    state_browser::TriggerPresses triggers;
    Dialog dialog = Dialog::none;
    bool affirmative = false;
    int profile_cell = 0;
    int profile_slot() const { return 1 + profile_cell / 2; }
    Binding profile_action() const { return profile_cell % 2 == 0 ? Binding::save : Binding::load; }
    bool profile_available(int cell) const { return cell % 2 == 0 || bindings.profile_exists(1 + cell / 2); }
    std::string conflict, proposed;
    int tabs[count]{};
    Position positions[count][4]{};
    int visible = 0;
    Box list{}, scrollbar{};
    bool scrolling = false;
    int scroll_offset = 0;
    std::map<std::string, int> active;
    std::string active_disc;
    settings::PadFamily family = settings::PadFamily::xbox;
    int64_t pad_id = 0;
    std::array<int, 4> axes{};
    bool pad_connected = false, testing = false, wait_for_center = false;
    bool cursor_visible = false, font_dirty = true;
    int press_x = -1, press_y = -1;
    int hover_row = -1;
    Tick::time_point hover_after{}, pressed_until{};
    int tab() const { return tabs[category]; }
    int picker = -1;
    bool modal() const { return dialog != Dialog::none || preview || capturing || picker >= 0; }
    int x = 0, y = 0, width = 0, height = 0, drag = -1;
    Device device = Device::keyboard;
    Bindings bindings;
    std::vector<achievements::Entry> entries;
    int column = 0;
    bool capturing = false;
    bool entering = false;
    int release_code = 0;
    int back_button = 0;
    bool close_on_release = false;
    Uint32 release_type = 0;
    int64_t release_device = 0;
    std::string number;
    std::vector<std::string> discs;
    const Option *preview = nullptr;
    struct {
        int mode, width, height, x, y, window_width, window_height;
        bool maximized;
    } before{};
    int trial = 0, mode_choice = -1;
    bool resetting_display = false;
#if defined(PSX_SDL3)
    SDL_TimerID timer = 0;
#endif

    uint64_t deadline = 0, reject_through = 0;
    bool changed = false;
    std::vector<Row> rows;
    state_screen::Font font;
    std::vector<Hit> hits;
    Box slider{};
    std::string message;
    Action repeat = Action::none;
    Tick::time_point next{}, started{};
    Position &pos() { return positions[category][tab()]; }
};
extern Page page;
struct PresentedLayout {
    uint64_t id;
    int width, height, hidden;
};
extern std::mutex layout_mutex;
extern PresentedLayout shown_layout;

std::span<const char *const> tabs_for(int category);
std::string upper(std::string text);
void rows();
int value(const Option &option);
bool editable(const Row &row);
std::string reason(const Row &row);
std::string printed(const Option &option, int current);
bool pending_restart(const Row &row);
void reset();
void save();
void finish_mode(bool keep);
void change(const Option &option, int requested);
void update();
void refresh_family();
void invalidate();
bool allow_reset();
void show_dialog(Dialog dialog);
uint64_t event_clock();
bool has_picker(const Row &row);
void preview_panel(ImDrawList *, Box, int, int, const Row &, int);
bool controller_tab();
void sticks_panel(ImDrawList *, Box, int, const Row &, int);
int paragraph(ImDrawList *, Box, int, std::string_view, ImU32);
int measure(std::string_view text);
void line(ImDrawList *, Box, std::string_view, int, ImU32, int alignment = 0);
void rect(ImDrawList *, Box, ImU32);
}  // namespace disruptor::menu::pc
