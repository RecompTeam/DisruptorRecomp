#include "game/session/main_menu_exit.h"

#include "cpu_state.h"
#include "func_override.h"
#include "game/input/menu_pointer.h"
#include "game/input/mouse_aim.h"
#include "game/language/language.h"
#include "game/session/capsule.h"
#include "game/session/menu_pointing.h"
#include "game/ui/options_hint.h"
#include "lockstep.h"
#include "mod_plugins.h"
#include "psx_netplay.h"
#include "psx_sdl.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <optional>
#include <utility>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace {

namespace menu_exit = disruptor::main_menu_exit;
namespace pointer = disruptor::menu_pointer;
namespace pointing = disruptor::menu_pointing;

uint32_t g_word = 0u;
/* Each shown item as it was drawn last, where the pointer was, the item a press asked for and when the menu ran. */
std::array<pointer::Box, menu_exit::kItems> g_boxes{};
std::optional<pointer::Point> g_pointed;
int g_clicked = -1;
std::atomic<std::chrono::steady_clock::rep> g_shown{0}; /* asked by the frame's drawing on another thread too */
constexpr std::chrono::milliseconds kStillShown{200};
constexpr uint32_t kScreen = 0x800715B0u; /* gp+1124: 0 while the main menu is the screen */

/* The row nearest the pointer within reach, as wide as the widest item: the items stand centred one under another. */
int item_under(const pointer::Point& point) {
    int widest = 0;
    for (const pointer::Box& box : g_boxes) widest = std::max(widest, box.w);
    int nearest = -1;
    double best = 0.0;
    for (uint32_t item = 0; item < menu_exit::kItems; ++item) {
        if (g_boxes[item].w <= 0 || menu_exit::hidden(item)) continue;
        const std::optional<double> near = pointer::reach(pointer::centred(widest, g_boxes[item].y), point);
        if (near && (nearest < 0 || *near < best)) {
            nearest = static_cast<int>(item);
            best = *near;
        }
    }
    return nearest;
}

/* Noted for a capsule, as a turn of the view is: a replay puts the item back where the pointer put it. */
bool put_cursor(int item) {
    if (psx_mod_read_word(menu_exit::kCursor) == static_cast<uint32_t>(item)) return false;
    psx_mod_write_word(menu_exit::kCursor, static_cast<uint32_t>(item));
    disruptor_capsule_note_byte(menu_exit::kCursor, static_cast<uint8_t>(item));
    return true;
}

/* A press's item first, held until this entry, whatever the button did since. Else an item the pointer moved onto. */
bool hover_changed() {
    const int clicked = pointing::allowed() ? std::exchange(g_clicked, -1) : (g_clicked = -1);
    const std::optional<pointer::Point> at = pointing::now();
    const bool moved = at && g_pointed && (at->x != g_pointed->x || at->y != g_pointed->y);
    g_pointed = at;
    if (clicked >= 0) {
        put_cursor(clicked);
    } else if (moved) {
        if (const int item = item_under(*at); item >= 0) return put_cursor(item);
    }
    return false;
}

/* Before the guest runs, as long as any word: taken at the first draw it left states saved earlier unloadable. */
void reserve_word() {
    if (g_word == 0u) g_word = psx_mod_alloc_guest_memory(static_cast<uint32_t>(menu_exit::kLongestWord) + 1u, 4u);
}

uint32_t write_menu_word(std::string_view word) {
    if (g_word == 0u || word.size() > menu_exit::kLongestWord) return 0u;
    for (size_t index = 0; index < word.size(); ++index)
        psx_mod_write_byte(g_word + static_cast<uint32_t>(index), static_cast<uint8_t>(word[index]));
    psx_mod_write_byte(g_word + static_cast<uint32_t>(word.size()), 0u);
    return g_word;
}

void draw_entry(CPUState *cpu, uint32_t) {
    if (cpu->gpr[menu_exit::kReturn] != menu_exit::kItemDrawn) return;
    const uint32_t item = cpu->gpr[menu_exit::kItem];
    if (disruptor::menu::pc_parent.load() == disruptor::menu::ReturnTo::title || menu_exit::hidden(item)) {
        cpu->gpr[2] = 0u;
        psx_mod_finish_function(cpu);
        return;
    }
    cpu->gpr[menu_exit::kY] -= menu_exit::raised(item);
    if (item == menu_exit::kOptions) {
        if (const uint32_t word = disruptor_options_word()) cpu->gpr[menu_exit::kString] = word;
    } else if (menu_exit::draws_exit(cpu->gpr[menu_exit::kReturn], item)) {
        if (const uint32_t word = write_menu_word(menu_exit::word(disruptor_language_disc_name()))) cpu->gpr[menu_exit::kString] = word;
    }
    if (item < menu_exit::kItems)
        g_boxes[item] = pointer::centred(pointer::guest_text_width(cpu->gpr[menu_exit::kString], psx_mod_read_byte),
                                         static_cast<int32_t>(cpu->gpr[menu_exit::kY]));
}

void default_layout(CPUState *cpu) {
    if (psx_mod_read_word(menu_exit::kLayout) == 0u && psx_mod_read_byte(menu_exit::kLayoutChanged) == 0u) return;
    psx_mod_write_word(menu_exit::kLayout, 0u);
    psx_mod_write_byte(menu_exit::kLayoutChanged, 0u);
    std::array<uint32_t, 32> saved{};
    std::copy(std::begin(cpu->gpr), std::end(cpu->gpr), saved.begin());
    const uint32_t hi = cpu->hi, lo = cpu->lo, pc = cpu->pc;
    cpu->gpr[4] = 0u;
    func_override_guest_call(cpu, menu_exit::kApplyLayout, menu_exit::kApplyReturn);
    std::copy(saved.begin(), saved.end(), std::begin(cpu->gpr));
    cpu->hi = hi;
    cpu->lo = lo;
    cpu->pc = pc;
}

void menu_entry(CPUState *cpu, uint32_t) {
    g_shown.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
    using namespace disruptor::menu;
    if (pc_parent.load() == ReturnTo::title) {
        psx_mod_write_word(0x80071428u, 0u); // Do not enter the attract demo while the player is adjusting a setting.
        cpu->gpr[menu_exit::kButtons] = 0;
        const Cue cue = pc_sound.exchange(Cue::silent);
        if (cue != Cue::silent)
            psx_mod_call_guest(cpu, 0x80012A0Cu, 0x8001C464u, cue == Cue::move ? 0u : cue == Cue::accept ? 2u : 1u, 0, 0, 0);
        return;
    }
    default_layout(cpu);
    const bool hover = hover_changed();
    if (!psx_netplay_active() && !g_ls_mode && !g_ls_replay_active) {
        using disruptor::capsule::TitleSound;
        // The guest handles navigation and selection. Opening PC Options queues its own accept cue.
        const bool move = hover && !(cpu->gpr[menu_exit::kButtons] & (menu_exit::kUp | menu_exit::kDown | menu_exit::kChoose));
        const auto sound = disruptor::capsule::title_sound(take_back_sound(ReturnTo::title) ? TitleSound::back :
                                                           move ? TitleSound::move : TitleSound::quiet);
        if (sound == TitleSound::move)
            psx_mod_call_guest(cpu, 0x80012A0Cu, 0x8001C1E8u, 0u, 0, 0, 0);
        else if (sound == TitleSound::back)
            psx_mod_call_guest(cpu, 0x80012A0Cu, 0x8001C464u, 1u, 0, 0, 0);
    }
    const uint32_t cursor = psx_mod_read_word(menu_exit::kCursor);
    const menu_exit::Handed hand = menu_exit::handed(cursor, cpu->gpr[menu_exit::kButtons]);
    if (hand.cursor != cursor) psx_mod_write_word(menu_exit::kCursor, hand.cursor);
    const uint32_t pressed = cpu->gpr[menu_exit::kButtons] = hand.pressed;
    const bool options = menu_exit::opens_options(hand.cursor, pressed);
    if (!options && !menu_exit::exits(hand.cursor, pressed)) return;
    cpu->gpr[menu_exit::kButtons] = menu_exit::kept(pressed);
    if (pointing::replaying() || psx_netplay_active() || g_ls_mode != 0 || g_ls_replay_active != 0) return;
    if (options) {
        disruptor_options_hint_open();
        return;
    }
    SDL_Event quit{};
    quit.type = SDL_QUIT;
    SDL_PushEvent(&quit);
}

extern "C" int disruptor_main_menu_pointing(void) {
    if (!pointing::allowed() || psx_mod_read_word(kScreen) != 0u) return 0;
    const std::chrono::steady_clock::duration shown{g_shown.load(std::memory_order_relaxed)};
    return std::chrono::steady_clock::now().time_since_epoch() - shown < kStillShown ? 1 : 0;
}

extern "C" uint32_t disruptor_options_word(void) { return write_menu_word("OPTIONS"); }

extern "C" int disruptor_main_menu_shown(void) {
    const std::chrono::steady_clock::duration shown{g_shown.load(std::memory_order_relaxed)};
    return psx_mod_read_word(kScreen) == 0u && std::chrono::steady_clock::now().time_since_epoch() - shown < kStillShown ? 1 : 0;
}

extern "C" int disruptor_main_menu_click(void) {
    const std::optional<pointer::Point> at = disruptor_main_menu_pointing() ? pointing::now() : std::nullopt;
    g_clicked = at ? item_under(*at) : -1;
    return g_clicked;
}

PSX_MOD_CONSTRUCTOR(register_disruptor_main_menu_exit) {
    if (psx_mod_register_activation_plugin("disruptor.main_menu_exit.draw", reserve_word) &&
        psx_mod_register_function_entry_plugin("disruptor.main_menu_exit.draw", menu_exit::kItemDraw, draw_entry) &&
        psx_mod_register_function_entry_plugin("disruptor.main_menu_exit.menu", menu_exit::kHandler, menu_entry))
        return;
    std::fprintf(stderr, "disruptor: no EXIT hooks, the patched main menu at %08X would open the death screen\n",
                 menu_exit::kHandler);
    std::abort();
}

}  // namespace
