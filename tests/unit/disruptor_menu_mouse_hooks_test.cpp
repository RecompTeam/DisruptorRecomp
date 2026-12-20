#include "game/input/menu_pointer.h"
#include "game/input/menu_rows.h"
#include "game/session/main_menu_exit.h"
#include "game/session/menu_mouse.h"
#include "game/session/capsule.h"
#include "game/ui/options_hint.h"
#include "game/session/state_screen.h"
#include "game/language/language.h"

#include "cpu_state.h"
#include "gpu.h"
#include "mod_plugins.h"
#include "psx_netplay.h"
#include "savestate.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <utility>
#include <string>
#include <thread>
#include <vector>

extern "C" {
int g_ls_mode = 0;
int g_ls_replay_active = 0;
}

namespace disruptor::capsule {
std::optional<PauseTick> replay_pause() { return {}; }
MenuSound pause_sound(PauseTick tick) { return tick.sound; }
}

namespace {

namespace rows = disruptor::menu_rows;
namespace pointer = disruptor::menu_pointer;

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL: " << message << '\n';
}

constexpr uint32_t kItemDraw = 0x8001A46Cu;
constexpr uint32_t kTick = 0x80039450u;
constexpr uint32_t kStrings = 0x80120000u;
constexpr uint32_t kText = 0x80100000u, kOffsets = 0x80110000u;

/* Built on first use: the module registers its hooks from a constructor, which GCC may run before this file's globals. */
std::map<uint32_t, PSXModFunctionEntryCallback> &hooks() {
    static std::map<uint32_t, PSXModFunctionEntryCallback> registered;
    return registered;
}
std::map<uint32_t, uint32_t> g_words;
std::map<uint32_t, uint8_t> g_bytes;
std::map<uint32_t, int> g_notes;
bool g_pointer = false;
double g_pointer_x = 0.0, g_pointer_y = 0.0;
int g_main_pointing = 0;
int g_main_item = -1;
int g_title_blocked = 0;
/* What the screen was asked and given, and the draws the hooks finished without drawing. */
int g_pause_opens = 0, g_fonts = 0, g_menu_fonts = 0, g_finished = 0, g_refused = 0;
int g_pause_releases = 0;
bool g_pause_panel_hidden = false;
disruptor::state_browser::PauseGeneration g_pause_browser;
std::vector<uint32_t> g_cues;
int g_options_opens = 0;
bool g_screen_ready = false;
std::vector<disruptor::state_screen::Run> g_runs;
std::optional<disruptor::state_screen::GameSaves> g_saves;
disruptor::state_screen::GameAsk g_ask;

/* A string of the guest's memory, a glyph 10 wide. */
uint32_t put(uint32_t slot, const char *text) {
    const uint32_t address = kStrings + slot * 64u;
    for (size_t index = 0; index <= std::strlen(text); ++index) g_bytes[address + static_cast<uint32_t>(index)] = static_cast<uint8_t>(text[index]);
    return address;
}

void draw(uint32_t returns, int32_t x, int32_t y, uint32_t string, uint32_t counter = 0u) {
    CPUState cpu{};
    cpu.gpr[31] = returns;
    cpu.gpr[4] = string;
    cpu.gpr[5] = static_cast<uint32_t>(x);
    cpu.gpr[6] = static_cast<uint32_t>(y);
    cpu.gpr[16] = counter;
    hooks()[kItemDraw](&cpu, kItemDraw);
}

/* A pause line as the pause menu's function calls 0x800429DC: (list, string, x, y). */
void pause_line(uint32_t returns, int32_t x, int32_t y, uint32_t string) {
    CPUState cpu{};
    cpu.gpr[31] = returns;
    cpu.gpr[5] = string;
    cpu.gpr[6] = static_cast<uint32_t>(x);
    cpu.gpr[7] = static_cast<uint32_t>(y);
    hooks()[rows::kPauseDraw](&cpu, rows::kPauseDraw);
}

void tick() {
    CPUState cpu{};
    hooks()[kTick](&cpu, kTick);
}

/* GENERAL OPTIONS as the game draws it: a title right of 208, its value from 220, RETURN TO MAIN MENU at 204. */
void options_pass() {
    draw(0x8001F248u, -208, 80, put(0, "SOUND"));
    draw(0x8001F268u, 220, 80, put(1, "eee"));
    draw(0x8001F2E4u, -208, 110, put(2, "MUSIC"));
    draw(0x8001F308u, 220, 110, put(3, "ee"));
    draw(0x8001F328u, -208, 140, put(4, "SWAY"));
    draw(0x8001F368u, 220, 140, put(5, "LIGHT"));
    draw(0x8001F394u, 0, 204, put(6, "RETURN"));
}

/* The pointer at a point of the front end's frame, the window four times as big. */
void point_at(double x, double y) {
    g_pointer = true;
    g_pointer_x = x * 4.0;
    g_pointer_y = y * 4.0;
}

uint32_t cursor() { return g_words[rows::kCursor]; }

}  // namespace

/* DISRUPTOR_HOOK_REFUSED names, in hex, an address whose hook the runtime refuses. */
int psx_mod_register_function_entry_plugin(const char *, uint32_t address, PSXModFunctionEntryCallback callback) {
    if (const char *refused = std::getenv("DISRUPTOR_HOOK_REFUSED"); refused && std::strtoul(refused, nullptr, 16) == address) return 0;
    hooks()[address] = callback;
    return 1;
}

uint32_t psx_mod_read_word(uint32_t address) { return g_words[address]; }
uint32_t psx_mod_call_guest(CPUState *cpu, uint32_t function, uint32_t resume, uint32_t cue, uint32_t, uint32_t, uint32_t) {
    expect(cpu && function == 0x80012A0Cu && ((cue == 27u && resume == 0x800395B4u) ||
           (cue == 28u && resume == 0x80039730u) || (cue == 29u && resume == 0x80039718u)), "use the game's pause sounds and return sites");
    g_cues.push_back(cue);
    return 0;
}
void psx_mod_write_word(uint32_t address, uint32_t value) { g_words[address] = value; }
uint8_t psx_mod_read_byte(uint32_t address) {
    if (address >= pointer::kGlyphWidths && address < pointer::kGlyphWidths + 64u) return 10u;
    if (address >= pointer::kSmallGlyphWidths && address < pointer::kSmallGlyphWidths + 128u) return 8u;
    const auto found = g_bytes.find(address);
    return found == g_bytes.end() ? uint8_t{0} : found->second;
}

int psx_netplay_active(void) { return 0; }
void psx_mod_write_byte(uint32_t address, uint8_t value) { g_bytes[address] = value; }
const uint16_t *gpu_get_vram() {
    static uint16_t vram[1024 * 512]{};
    vram[177 * 1024 + 512 + 1] = 0x001Fu;
    return vram;
}
uint16_t gpu_vram_peek(int, int y) {
    expect(y != 177, "the pause font must not force a GPU readback");
    return 0x7FFFu;
}
int savestate_title_blocked(void) { return g_title_blocked; }
const char *savestate_dir(void) { return "saves"; }
const char *disruptor_language_disc_name(void) { return ""; }
extern "C" uint32_t disruptor_options_word(void) { return put(31, "OPTIONS"); }
extern "C" void disruptor_options_hint_open(void) { ++g_options_opens; }

int psx_mod_finish_function(CPUState *) {
    ++g_finished;
    return 1;
}

namespace disruptor::state_screen {
uint64_t slot_reads = 0;
void prepare_front_slots() { ++slot_reads; }
void publish_font(Font) { ++g_fonts; }
void publish_menu_font(Font font) { g_menu_fonts += font.menu ? 1 : 0; }
void publish_pause_row(std::vector<Run> runs) { g_runs = std::move(runs); }
void publish_game_saves(GameSaves saves) { g_saves = std::move(saves); }
GameAsk take_game_ask() { return std::exchange(g_ask, GameAsk{}); }
void note_ask_refused() { ++g_refused; }
bool screen_ready() { return g_screen_ready; }
void note_mission_names(const std::array<std::string, 13> &) {}
void ask_open(state_browser::Place place) {
    if (place != state_browser::Place::pause || g_pause_panel_hidden) return;
    ++g_pause_opens;
    g_pause_panel_hidden = true;
    g_pause_browser.acquire();
}
state_browser::PauseCue take_pause_cue() { return g_pause_browser.take_cue(); }
bool pause_panel_hidden() { return g_pause_panel_hidden; }
void release_pause_panel(uint64_t) {
    g_pause_panel_hidden = false;
    g_pause_browser.release();
    ++g_pause_releases;
}
void note_context(state_browser::Place) {}
void note_load_left() { g_saves.reset(); }
}  // namespace disruptor::state_screen

extern "C" {
int disruptor_mouse_menu_pointer(double *x, double *y, int *width, int *height) {
    if (!g_pointer) return 0;
    *x = g_pointer_x;
    *y = g_pointer_y;
    *width = 1280;
    *height = 960;
    return 1;
}
void psx_host_video_get_display_aspect(int *numerator, int *denominator) {
    *numerator = 4;
    *denominator = 3;
}
void disruptor_capsule_note_byte(uint32_t address, uint8_t) { ++g_notes[address]; }
int disruptor_main_menu_pointing(void) { return g_main_pointing; }
int disruptor_main_menu_click(void) { return g_main_item; }
int disruptor_language_words(const char *, char *, uint32_t) { return 0; }
int disruptor_main_menu_shown(void) { return 0; }
int psx_host_ui_game_input_captured(void) { return 0; }
}

namespace {

void test_registration() {
    expect(hooks().size() == 5 && hooks().count(kItemDraw) && hooks().count(rows::kPauseDraw) && hooks().count(kTick) &&
               hooks().count(0x8001D3D8u) && hooks().count(0x8001A794u),
           "hooks on the item draw, the pause line draw, the tick, LOAD GAME's handler and the mission icons' draw");
    expect(disruptor_menu_pointing() == 0, "no screen has drawn: nothing points");
}

void test_practice_cancel() {
    const auto buttons = [](uint32_t pressed, uint32_t returns = 0x8001C37Cu) {
        CPUState cpu{};
        cpu.gpr[31] = returns;
        cpu.gpr[19] = pressed;
        cpu.gpr[4] = put(0, "RETURN");
        hooks().at(kItemDraw)(&cpu, kItemDraw);
        return cpu.gpr[19];
    };
    g_words[rows::kScreen] = rows::kPractice;
    for (const uint32_t pressed : {0x20u, 0x60u, 0x4020u})
        expect(buttons(pressed) == 0x10u, "Practice cancel takes priority over confirm and movement");
    for (const uint32_t pressed : {0u, 0x40u, 0x10u, 0x4000u})
        expect(buttons(pressed) == pressed, "Practice keeps ordinary confirmation, navigation and native back");
    g_words[rows::kScreen] = rows::kPassword;
    expect(buttons(0x20u, 0x8001E830u) == 0x20u, "Password still accepts Circle as a symbol");
    g_words[rows::kScreen] = 0u;
}

void test_hover(bool replaying) {
    g_words[rows::kScreen] = rows::kOptions;
    g_words[rows::kCursor] = 3u;
    point_at(240.0, 86.0);
    options_pass();
    options_pass();
    expect(disruptor_menu_pointing() == (replaying ? 0 : 1), replaying ? "a replay points nowhere" : "GENERAL OPTIONS points");
    options_pass();
    expect(cursor() == 3u && g_notes.empty(), "a pointer seen, not moved, leaves the cursor the keys put");
    point_at(240.0, 116.0);
    options_pass();
    expect(cursor() == (replaying ? 3u : 1u) && g_notes[rows::kCursor] == (replaying ? 0 : 1),
           replaying ? "a replay leaves the cursor to its recording" : "moved onto MUSIC VOLUME, the cursor goes there at its draw, noted");
    g_words[rows::kCursor] = 3u;
    options_pass();
    expect(cursor() == 3u, "a pointer resting there leaves the keys' move");
    point_at(240.0, 170.0);
    options_pass();
    expect(cursor() == 3u, "between rows the cursor stays");
}

void test_presses(bool replaying) {
    g_words[rows::kCursor] = 3u;
    point_at(240.0, 116.0);
    options_pass();
    const uint16_t step = disruptor_menu_buttons(1, 0);
    expect(step == (replaying ? 0u : rows::kRight), "a left press on a volume's bar steps it up");
    expect(disruptor_menu_buttons(1, 0) == step, "and holds Right while the button is down");
    point_at(240.0, 146.0);
    options_pass();
    options_pass();
    expect(cursor() == (replaying ? 3u : 1u), "the press puts the cursor on its row, the pointer moved while held moves it no more");
    expect(disruptor_menu_buttons(0, 0) == 0u, "the release lets it go");
    options_pass();
    expect(cursor() == (replaying ? 3u : 2u), "after it the move made meanwhile moves the cursor");
    expect(disruptor_menu_buttons(0, 1) == (replaying ? 0u : rows::kLeft), "a right press on a value steps it down");
    disruptor_menu_buttons(0, 0);
    point_at(180.0, 146.0);
    expect(disruptor_menu_buttons(1, 0) == 0u, "a press on a title holds nothing");
    disruptor_menu_buttons(0, 0);
    point_at(160.0, 210.0);
    options_pass();
    g_words[rows::kCursor] = 0u;
    options_pass();
    expect(cursor() == 0u, "the keys moved the cursor off the row the pointer rests on");
    expect(disruptor_menu_buttons(1, 0) == (replaying ? 0u : rows::kCross), "a press on RETURN TO MAIN MENU holds Cross");
    disruptor_menu_buttons(0, 0);
    options_pass();
    expect(cursor() == (replaying ? 0u : 3u), "and puts the cursor there at its next draw, before the game reads Cross");
    point_at(160.0, 30.0);
    expect(disruptor_menu_buttons(1, 0) == 0u, "a press off the rows holds nothing");
    disruptor_menu_buttons(0, 0);
}

void test_lost_press(bool replaying) {
    point_at(160.0, 210.0);
    options_pass();
    g_words[rows::kCursor] = 0u;
    disruptor_menu_buttons(1, 0);
    disruptor_menu_buttons(0, 0);
    for (int pass = 0; pass < 2; ++pass) {
        draw(0x8001F248u, -208, 80, put(0, "SOUND"));
        draw(0x8001F268u, 220, 80, put(1, "eee"));
    }
    options_pass();
    expect(cursor() == 0u, replaying ? "a replay keeps its cursor" : "a press whose row a whole pass did not draw is dropped");
}

void test_screens(bool replaying) {
    g_words[rows::kScreen] = rows::kDeath;
    g_words[rows::kMenuText] = kText;
    g_words[rows::kMenuOffsets] = kOffsets;
    g_words[kOffsets + 180u] = 0x40u;
    g_words[kOffsets + 184u] = 0x80u;
    g_words[rows::kCursor] = 0u;
    const auto death_pass = [] {
        draw(0x8001AD58u, 28, 144, put(0, "CONTINUE"));
        draw(0x8001ADE0u, 0, 164, put(1, "RESTART"));
        draw(0x8001AE08u, 0, 184, kText + 0x80u);
        draw(0x8001AE34u, 0, 204, put(2, "RETURN"));
    };
    for (uint32_t at = 0; at < 8; ++at) g_bytes[kText + 0x80u + at] = static_cast<uint8_t>("MOVIE\0\0\0"[at]);
    point_at(160.0, 150.0);
    death_pass();
    death_pass();
    point_at(160.0, 190.0);
    death_pass();
    expect(cursor() == (replaying ? 0u : 2u), "on YOU DIED the movie's call draws REVIEW MOVIE, the third row");
    g_words[rows::kScreen] = 0u;
    expect(disruptor_menu_pointing() == 0 && disruptor_menu_buttons(1, 0) == 0u, "another screen's word: the rows point no more");
    disruptor_menu_buttons(0, 0);

    g_words[rows::kScreen] = rows::kNewGame;
    g_words[rows::kCursor] = 6u;
    g_words[rows::kSlotSide] = 0u;
    const auto name_pass = [] {
        draw(0x8001CA50u, 0, 204, put(0, "RETURN"));
        draw(0x8001D12Cu, 0, 156, put(1, "ACCEPT"));
    };
    point_at(160.0, 160.0);
    name_pass();
    name_pass();
    point_at(160.0, 208.0);
    name_pass();
    expect(cursor() == (replaying ? 6u : 7u) && g_words[rows::kSlotSide] == 0u,
           "beside the name RETURN TO MAIN MENU is the cursor's seventh place");
    g_words[rows::kCursor] = 2u;
    const auto slot_pass = [] {
        draw(0x8001CA50u, 0, 204, put(0, "RETURN"));
        draw(0x8001CD64u, 16, 124, put(1, "NAME"), 1u);
    };
    point_at(30.0, 128.0);
    slot_pass();
    slot_pass();
    point_at(160.0, 208.0);
    slot_pass();
    expect(cursor() == 2u && g_words[rows::kSlotSide] == (replaying ? 0u : 1u), "beside the slots it is the slot side's");
    point_at(30.0, 128.0);
    slot_pass();
    expect(cursor() == (replaying ? 2u : 1u) && g_words[rows::kSlotSide] == 0u, "a slot takes the cursor and the slot side back");
    expect(g_notes[rows::kSlotSide] == (replaying ? 0 : 2), "both writes noted for a capsule");

    g_words[rows::kCursor] = 4u;
    g_bytes[rows::kPauseState] = rows::kPaused;
    for (int pass = 0; pass < 2; ++pass) {
        draw(0x8001CA50u, 0, 204, put(0, "RETURN"));
        draw(0x8001CA88u, 48, 110, put(1, "DIFFICULTY MODE"));
        draw(0x8001CAD0u, 198, 110, put(2, "REGULAR"));
    }
    expect(disruptor_menu_sides(1, 0) == (replaying ? 0u : rows::kLeft) && disruptor_menu_sides(0, 1) == (replaying ? 0u : rows::kRight),
           "both strafe keys reach New Game even when its saved pause byte is set");
    for (const double x : {50.0, 220.0, 10.0}) {
        point_at(x, 115.0);
        expect(disruptor_menu_buttons(0, 1) == (replaying ? 0u : rows::kLeft), "right-click cycles the focused difficulty");
        disruptor_menu_buttons(0, 0);
    }
    point_at(10.0, 80.0);
    expect(disruptor_menu_buttons(0, 1) == 0u, "right-click above the difficulty leaves it alone");
    disruptor_menu_buttons(0, 0);
    point_at(160.0, 208.0);
    expect(disruptor_menu_buttons(0, 1) == 0u, "right-click on Return leaves the difficulty alone");
    disruptor_menu_buttons(0, 0);
    g_bytes[rows::kPauseState] = 0u;
}

/* A press waiting for its row's draw while lockstep starts, and a press on a row the game left since its pass. */
void test_closed_gates(bool replaying) {
    g_words[rows::kScreen] = rows::kOptions;
    point_at(240.0, 116.0);
    options_pass();
    options_pass();
    g_words[rows::kCursor] = 3u;
    disruptor_menu_buttons(1, 0);
    disruptor_menu_buttons(0, 0);
    g_ls_mode = 1;
    options_pass();
    g_ls_mode = 0;
    options_pass();
    expect(cursor() == 3u, "a press made before lockstep writes nothing once it runs, nor after");

    g_words[rows::kScreen] = rows::kLoadGame;
    g_words[rows::kLoadMessage] = 0u;
    g_words[rows::kCursor] = 0u;
    g_bytes[rows::kSlots + 1u] = 1u;
    const auto load_pass = [] {
        draw(0x8001D6F8u, 0, 204, put(0, "RETURN"));
        draw(0x8001D7C8u, 16, 124, put(1, "NAME"), 1u);
    };
    point_at(30.0, 128.0);
    load_pass();
    load_pass();
    g_words[rows::kLoadMessage] = 3u;
    expect(disruptor_menu_buttons(1, 0) == 0u, "a saved game's name the game has since covered with a message holds nothing");
    disruptor_menu_buttons(0, 0);
    g_words[rows::kLoadMessage] = 0u;
    expect(disruptor_menu_buttons(1, 0) == (replaying ? 0u : rows::kCross), "the name still drawn holds Cross");
    disruptor_menu_buttons(0, 0);
}

/* The pause menu in play: its lines in the small font, 8 a glyph here, the tick reading its buttons before they are drawn. */
void test_pause(bool replaying) {
    g_cues.clear();
    g_words[rows::kScreen] = 0u;
    g_bytes[rows::kPauseState] = rows::kPaused;
    g_words[rows::kPauseAsks] = 0u;
    g_words[rows::kPauseCursor] = 0u;
    g_notes.clear();
    const auto lines = [] {
        pause_line(0x80042DE0u, 0, 106, put(0, "RESUME"));
        pause_line(0x80042E1Cu, 0, 120, put(1, "ABORT"));
        pause_line(0x80042EB0u, 0, 134, put(2, "SOUND"));
        pause_line(0x80042F48u, 0, 148, put(3, "MUSIC"));
    };
    point_at(160.0, 117.0);
    lines();
    lines();
    tick();
    expect(disruptor_menu_pointing() == (replaying ? 0 : 1) && g_words[rows::kPauseCursor] == 0u,
           replaying ? "a replay points nowhere in the pause menu" : "the pause menu points, a pointer seen first moves nothing");
    point_at(160.0, 153.0);
    tick();
    expect(g_words[rows::kPauseCursor] == (replaying ? 0u : 1u) && g_notes[rows::kPauseCursor] == (replaying ? 0 : 1),
           "moved onto ABORT MISSION the cursor goes there at the tick, before the game reads its buttons, noted");
    tick();
    lines();
    expect(g_words[rows::kPauseCursor] == (replaying ? 0u : 1u), "a second tick and the draw leave it");
    expect(replaying ? g_cues.empty() : g_cues == std::vector<uint32_t>{27u},
           "moving the pointer onto another line sounds once, and a stationary pointer stays silent");
    expect(disruptor_menu_buttons(1, 0) == (replaying ? 0u : rows::kCross) && disruptor_menu_buttons(0, 0) == 0u &&
               disruptor_menu_buttons(0, 1) == 0u, "only the left button selects ABORT");
    disruptor_menu_buttons(0, 0);
    tick();
    point_at(160.0, 173.0);
    expect(disruptor_menu_buttons(1, 0) == 0u && disruptor_menu_buttons(0, 0) == 0u, "empty space below the remaining rows cannot select a volume");
    g_words[rows::kPauseCursor] = 3u;
    tick();
    expect(g_words[rows::kPauseCursor] == 0u, "an old state selecting MUSIC is returned to RESUME");
    g_words[rows::kPauseCursor] = 1u;
    point_at(160.0, 111.0);
    expect(disruptor_menu_buttons(1, 0) == (replaying ? 0u : rows::kCross), "a press on RESUME MISSION holds Cross");
    disruptor_menu_buttons(0, 0);
    tick();
    expect(g_words[rows::kPauseCursor] == (replaying ? 1u : 0u), "and the next tick puts the cursor on it first");

    g_words[rows::kPauseAsks] = 1u;
    g_words[rows::kPauseCursor] = 1u;
    const auto question = [&lines] {
        pause_line(0x80042C44u, 141, 106, put(4, "ABORT"));
        pause_line(0x80042C70u, 136, 126, put(5, "YES"));
        pause_line(0x80042CA0u, 169, 126, put(6, "NO"));
        lines();
    };
    question();
    question();
    point_at(160.0, 110.0);
    expect(disruptor_menu_buttons(1, 0) == 0u, "while ABORT asks, RESUME MISSION under it is no row");
    disruptor_menu_buttons(0, 0);
    point_at(146.0, 130.0);
    tick();
    expect(g_words[rows::kPauseCursor] == (replaying ? 1u : 0u), "moved onto YES the cursor goes there");
    point_at(178.0, 130.0);
    expect(disruptor_menu_buttons(1, 0) == (replaying ? 0u : rows::kCross), "a press on NO holds Cross");
    disruptor_menu_buttons(0, 0);
    tick();
    expect(g_words[rows::kPauseCursor] == 1u, "and puts the cursor on NO, the nearer of the two answers");

    g_bytes[rows::kPauseState] = 0u;
    expect(disruptor_menu_pointing() == 0 && disruptor_menu_buttons(1, 0) == 0u, "out of the pause the pointer is no menu's");
    disruptor_menu_buttons(0, 0);
    g_words[rows::kPauseCursor] = 2u;
    tick();
    expect(g_words[rows::kPauseCursor] == 2u, "and the tick writes nothing in play");
}

constexpr uint32_t kLoadHandler = 0x8001D3D8u, kIconDraw = 0x8001A794u, kRecords = 0x800776D4u, kLevels = 0x80071504u, kLoadSetUp = 0x800714FCu;
constexpr uint32_t kDown = 0x4000u, kUp = 0x1000u, kChoice = 0x0040u, kTriangle = 0x0010u, kPadNow = 0x80077670u, kPadBefore = 0x80077674u;

/* One frame of LOAD GAME: the handler's entry with its presses, then the title, RETURN and a saved game's two draws. */
uint32_t load_frame(uint32_t pressed) {
    CPUState handler{};
    handler.gpr[4] = pressed;
    hooks()[kLoadHandler](&handler, kLoadHandler);
    draw(rows::kTitleDrawn, 0, 74, put(0, "SELECT SAVED GAME"));
    draw(rows::kReturnDrawn, 0, 204, put(1, "RETURN TO MAIN MENU"));
    CPUState name{};
    name.gpr[31] = rows::kNameDrawn;
    name.gpr[4] = put(2, "HELLO");
    name.gpr[7] = 6u;
    name.gpr[16] = 1u;
    hooks()[kItemDraw](&name, kItemDraw);
    draw(rows::kSecondDrawn, 138, 124, put(3, "TRITON"), 1u);
    CPUState icon{};
    hooks()[kIconDraw](&icon, kIconDraw);
    return handler.gpr[4];
}

CPUState pause_line_at(uint32_t returns, uint32_t y, const char *text, uint32_t slot) {
    CPUState cpu{};
    cpu.gpr[31] = returns;
    cpu.gpr[5] = put(slot, text);
    cpu.gpr[7] = y;
    cpu.gpr[29] = 0x801FFF00u;
    g_words[cpu.gpr[29] + 16u] = 1u;
    hooks()[rows::kPauseDraw](&cpu, rows::kPauseDraw);
    return cpu;
}

void test_load_game(bool replaying) {
    g_pointer = false;
    g_words[rows::kScreen] = rows::kLoadGame;
    g_words[rows::kLoadMessage] = 0u;
    g_words[rows::kCursor] = 4u;
    g_words[kRecords] = 0x80140000u;
    g_bytes[0x80140000u + 256u + 5u] = 4u;
    g_bytes[kLevels + 1u] = 2u;
    for (uint32_t slot = 0; slot < 4u; ++slot) g_bytes[rows::kSlots + slot] = slot == 1u ? 1u : 0u;
    g_screen_ready = false;
    g_finished = 0;
    g_saves.reset();
    load_frame(0u);
    expect(g_finished == 0 && !g_saves, "without the screen LOAD GAME is the game's own");
    g_screen_ready = true;
    g_words[kLoadSetUp] = 0u;
    const uint64_t previous_reads = disruptor::state_screen::slot_reads;
    load_frame(0u);
    expect(disruptor::state_screen::slot_reads == previous_reads + (replaying ? 0u : 1u), "start reading state slots on entry");
    expect(!g_saves, "on the handler's first entry, which reads the card under the main menu's last frame, nothing is shown yet");
    g_words[kLoadSetUp] = 1u;
    g_words[rows::kMenuText] = kText;
    g_words[rows::kMenuOffsets] = kOffsets;
    g_words[kOffsets + 276u] = 0x200u;
    for (uint32_t at = 0; at < 6; ++at) g_bytes[kText + 0x200u + at] = static_cast<uint8_t>("EMPTY"[at]);
    load_frame(0u);
    g_finished = 0;
    const uint32_t a0 = load_frame(0u);
    expect(disruptor::state_screen::slot_reads == previous_reads + (replaying ? 0u : 1u), "do not rescan on subsequent menu frames");
    expect(g_finished == (replaying ? 0 : 5), replaying ? "a replay keeps the game's own LOAD GAME" : "with it the game draws none of its lines or icons");
    if (!replaying) {
        expect(g_saves && g_saves->title == "SELECT SAVED GAME" && g_saves->back == "RETURN TO MAIN MENU" && g_saves->slots[1].name == "HELLO" &&
                   g_saves->slots[1].second == "TRITON" && g_saves->slots[1].hard && g_saves->slots[1].state == 1u && g_saves->slots[1].level == 2u &&
                   g_saves->slots[1].most == 4u && g_saves->slots[0].state == 0u && g_menu_fonts > 0 && g_saves->empty == "EMPTY",
               "the screen gets what the game would have drawn, the records' missions and the menu font");
        expect(a0 == 0u, "with nothing asked the handler gets no press");
    }
    g_words[kLoadSetUp] = 0u;
    g_ask = {disruptor::state_screen::GameAsk::Kind::play, 1, 3u};
    uint32_t pressed = load_frame(0u);
    expect(pressed == 0u && g_ask.kind == disruptor::state_screen::GameAsk::Kind::play,
           "on the handler's first entry, which sets LOAD GAME up, a choice waits");
    g_words[kLoadSetUp] = 1u;
    pressed = load_frame(0u);
    expect(replaying ? pressed == 0u : pressed == kChoice && cursor() == 1u && g_bytes[kLevels + 1u] == 3u,
           "a saved game asked to start: its slot under the cursor, the mission chosen, then Cross");
    g_ask = {disruptor::state_screen::GameAsk::Kind::play, 1, 5u};
    g_words[rows::kCursor] = 4u;
    pressed = load_frame(0u);
    expect(pressed == 0u && cursor() == 4u && g_refused == (replaying ? 0 : 1), "a mission past the furthest reached is refused, and the screen told");
    g_ask = {disruptor::state_screen::GameAsk::Kind::play, 0, 1u};
    pressed = load_frame(0u);
    expect(pressed == 0u && cursor() == 4u, "so is an empty slot");
    g_words[rows::kLoadMessage] = 3u;
    g_ask = {disruptor::state_screen::GameAsk::Kind::play, 1, 1u};
    pressed = load_frame(0u);
    expect(pressed == 0u, "and a saved game while the game shows a message");
    g_words[rows::kLoadMessage] = 0u;
    g_ask = {disruptor::state_screen::GameAsk::Kind::back, 0, 1u};
    pressed = load_frame(0u);
    expect(pressed == (replaying ? 0u : kTriangle), "back asked: Triangle, the game's way back");
    g_title_blocked = 1;
    g_finished = 0;
    load_frame(0u);
    expect(g_finished == 0, "with save states blocked LOAD GAME is the game's own");
    g_title_blocked = 0;
    load_frame(0u);
    g_words[rows::kScreen] = rows::kOptions;
    options_pass();
    expect(replaying || !g_saves, "the first draw of another screen takes LOAD GAME's saves off at once");
    g_screen_ready = false;
    g_words[rows::kScreen] = 0u;
}

void test_pause_row(bool replaying) {
    g_cues.clear();
    g_pointer = false;
    disruptor_states_row_reset();
    g_bytes[rows::kPauseState] = rows::kPaused;
    g_words[rows::kPauseAsks] = 0u;
    g_words[rows::kPauseCursor] = 0u;
    g_finished = 0;
    const CPUState options = pause_line_at(rows::kSoundDrawn, 134u, "SOUND", 2);
    pause_line_at(rows::kMusicDrawn, 148u, "MUSIC", 3);
    expect(g_finished == 1 && options.gpr[5] == disruptor_options_word() && options.gpr[7] == 134u,
           "SOUND is replaced by OPTIONS and MUSIC is suppressed");
    g_words[0x80071398u] = 0x80130000u;
    g_bytes[0x80130000u + 44u * 88u] = 1u;
    g_words[kPadNow] = kDown;
    g_words[kPadBefore] = 0u;
    tick();
    expect(g_words[kPadBefore] == kDown && g_words[rows::kPauseCursor] == 0u,
           "Down from RESUME comes onto the pause's row: the press is marked down a frame before");
    tick();
    expect(g_cues == std::vector<uint32_t>{27u}, "the two rows sharing the resume cursor sound once per move");
    const CPUState resume = pause_line_at(rows::kResumeDrawn, 106u, "RESUME", 0);
    expect(g_words[resume.gpr[29] + 16u] == 0u && resume.gpr[7] == 106u, "RESUME is not lit while the row is, and stands at 106");
    expect(!g_runs.empty() && g_fonts > 0 && g_runs.front().y >= 120, "the row is given to the host to draw under RESUME in the pause's font");
    expect(!g_runs.empty() && g_runs.front().r > 0 && g_runs.front().g == 0 && g_runs.front().b == 0,
           "the pause row uses the uploaded play palette");
    g_words[kPadNow] = kChoice;
    g_words[kPadBefore] = 0u;
    tick();
    expect(g_words[kPadBefore] == kChoice && g_pause_opens == (replaying ? 0 : 1), "a choice on it opens the screen, the game never sees it");
    expect(g_pause_panel_hidden == !replaying, "only an accepted pause browser request hides the panel");
    expect(g_cues == std::vector<uint32_t>{27u}, "a pending request does not yet sound");
    g_words[kPadNow] = 0;
    disruptor::menu::back_sound.store(disruptor::menu::ReturnTo::pause);
    tick();
    tick();
    expect(g_cues == std::vector<uint32_t>{27u, 29u}, "one return cue even if the player leaves the cursor still");
    g_words[kPadNow] = kChoice;
    if (!replaying) {
        g_cues.clear();
        g_words[kPadBefore] = 0u;
        tick();
        expect(g_cues.empty(), "an already open state browser cannot play another confirmation");
        const auto owner = g_pause_browser.active();
        g_pause_browser.shown(owner);
        g_pause_browser.moved(owner);
        g_pause_browser.moved(owner);
        tick();
        tick();
        tick();
        tick();
        expect(g_cues == std::vector<uint32_t>{28u, 27u, 27u}, "the browser opens once and sounds both moves between ticks");
    } else {
        g_cues.clear();
        disruptor_states_row_reset();
        g_words[kPadNow] = kDown | kChoice;
        g_words[kPadBefore] = 0u;
        tick();
        expect(g_cues == std::vector<uint32_t>{27u}, "a replay moves even when the simultaneous choice opens no browser");
    }
    g_words[kPadNow] = kUp;
    g_words[kPadBefore] = 0u;
    tick();
    expect(g_words[kPadBefore] == kUp, "Up from it is RESUME");
    g_options_opens = 0;
    g_words[rows::kPauseCursor] = 2u;
    g_words[kPadNow] = kChoice | 0x8000u | 0x2000u;
    g_words[kPadBefore] = 0u;
    tick();
    expect(g_words[kPadBefore] == (kChoice | 0x8000u | 0x2000u) && g_options_opens == (replaying ? 0 : 1),
           "OPTIONS opens only the hint and consumes the original volume directions");
    g_words[rows::kPauseAsks] = 1u;
    g_words[kPadNow] = 0u;
    g_cues.clear();
    tick();
    expect(g_runs.empty(), "while ABORT asks there is no row");
    expect(g_cues.empty(), "the guest handles its own abort dialog sound");
    g_words[rows::kPauseAsks] = 0u;
    g_words[rows::kPauseCursor] = 0u;
    g_words[kPadBefore] = 0u;
    g_words[kPadNow] = kDown;
    tick();
    const int opens = g_pause_opens;
    g_words[kPadBefore] = 0u;
    g_words[kPadNow] = 0x20u;
    tick();
    expect(g_pause_opens == opens && g_words[kPadBefore] == 0u && g_words[rows::kPauseCursor] == 0u,
           "cancel on SAVE STATES passes through to RESUME without reopening the browser");
    g_words[rows::kPauseCursor] = 2u;
    const int previous_opens = g_options_opens;
    tick();
    expect(g_options_opens == previous_opens && g_words[kPadBefore] == 0u && g_words[rows::kPauseCursor] == 0u,
           "cancel on OPTIONS cannot reopen or edit it");
    g_words[kPadNow] = 0u;
    g_words[rows::kPauseAsks] = 0u;
    g_title_blocked = 1;
    g_finished = 0;
    const CPUState without_states = pause_line_at(rows::kSoundDrawn, 134u, "SOUND", 2);
    pause_line_at(rows::kMusicDrawn, 148u, "MUSIC", 3);
    expect(g_finished == 1 && without_states.gpr[7] == 127u && pause_line_at(rows::kResumeDrawn, 106u, "RESUME", 0).gpr[7] == 113u &&
        pause_line_at(rows::kAbortDrawn, 120u, "ABORT", 1).gpr[7] == 141u, "without SAVE STATES the three visible rows remain centred");
    g_words[rows::kPauseCursor] = 1u;
    g_words[kPadNow] = kDown | kChoice;
    g_words[kPadBefore] = 0u;
    tick();
    expect(g_words[rows::kPauseCursor] == 0u && g_words[kPadBefore] == kDown, "wrapping cannot choose a hidden volume even with states blocked");
    expect(!g_pause_panel_hidden && g_pause_releases == (replaying ? 0 : 1), "blocking states while still paused cancels the browser and restores the native panel");
    g_title_blocked = 0;
    g_words[kPadNow] = 0u;
    g_words[kPadBefore] = 0u;
    g_bytes[rows::kPauseState] = 0u;
    tick();
}

/* A row not drawn again for a while, as while a screen saves, is gone. */
void test_stale_rows(bool replaying) {
    g_words[rows::kScreen] = rows::kOptions;
    point_at(160.0, 210.0);
    options_pass();
    options_pass();
    expect(disruptor_menu_buttons(1, 0) == (replaying ? 0u : rows::kCross), "RETURN TO MAIN MENU drawn now holds Cross");
    disruptor_menu_buttons(0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    expect(disruptor_menu_buttons(1, 0) == 0u, "drawn a moment ago and no more, it holds nothing");
    disruptor_menu_buttons(0, 0);
}

/* Esc chooses where it went down the back row, as a click would, and lets it go where that place is left. */
void test_idle(bool replaying) {
    constexpr uint32_t kIdleFrames = 0x80071428u;
    g_words[rows::kScreen] = rows::kOptions;
    g_words[kIdleFrames] = 800u;
    options_pass();
    expect(g_words[kIdleFrames] == 800u, "with nothing used the demo's count runs on");
    disruptor_menu_activity();
    options_pass();
    expect(g_words[kIdleFrames] == (replaying ? 800u : 0u),
           replaying ? "a replay leaves the demo's count to its recording" : "the mouse used in a menu starts the demo's count again");
    g_words[kIdleFrames] = 800u;
    options_pass();
    expect(g_words[kIdleFrames] == 800u, "once: the next pass counts on");
    g_words[rows::kScreen] = 0u;
    g_words[kIdleFrames] = 0u;
}

void test_escape(bool replaying) {
    g_pointer = false;
    const uint16_t cross = replaying ? 0u : rows::kCross;
    g_words[rows::kScreen] = rows::kOptions;
    g_words[rows::kCursor] = 0u;
    g_notes.clear();
    options_pass();
    options_pass();
    disruptor_menu_cancel(0, 1);
    expect(disruptor_menu_cancel(1, 1) == 0u, "holding jump across menu entry does not go back");
    disruptor_menu_cancel(1, 0);
    expect(disruptor_menu_cancel(1, 1) == cross, "a fresh cancel chooses the return row");
    disruptor_menu_cancel(1, 0);
    expect(disruptor_menu_back(1, 1, 0) == cross, "Esc on GENERAL OPTIONS holds Cross");
    expect(disruptor_menu_back(1, 1, 0) == cross, "and holds it while it is down");
    options_pass();
    expect(cursor() == (replaying ? 0u : 3u) && g_notes[rows::kCursor] == (replaying ? 0 : 1),
           "its RETURN TO MAIN MENU takes the cursor at its draw, before the game reads Cross, noted");
    g_words[rows::kScreen] = 0u;
    expect(disruptor_menu_back(1, 1, 0) == 0u, "the screen left, Cross is let go though Esc is still down");
    expect(disruptor_menu_back(1, 0, 0) == 0u, "Esc up holds nothing");
    expect(disruptor_menu_back(1, 1, 0) == 0u, "on the main menu Esc chooses nothing");
    disruptor_menu_back(1, 0, 0);

    g_words[rows::kScreen] = rows::kOptions;
    options_pass();
    options_pass();
    expect(disruptor_menu_back(0, 1, 0) == 0u, "Esc down while the menus may not be pointed at holds nothing");
    expect(disruptor_menu_back(1, 1, 0) == 0u, "nor once they may, while it stays down: it is no new press");
    disruptor_menu_back(1, 0, 0);
    disruptor_menu_back_taken();
    expect(disruptor_menu_back(1, 1, 0) == 0u, "Esc that closed a menu of the host's chooses nothing behind it");
    disruptor_menu_back(1, 0, 0);

    g_words[rows::kScreen] = rows::kDeath;
    g_words[rows::kCursor] = 0u;
    const auto death_pass = [] {
        draw(0x8001AD58u, 28, 144, put(0, "CONTINUE"));
        draw(0x8001ADE0u, 0, 164, put(1, "RESTART"));
        draw(0x8001AE34u, 0, 204, put(2, "RETURN"));
    };
    death_pass();
    death_pass();
    expect(disruptor_menu_back(1, 1, 0) == cross, "on YOU DIED Esc holds Cross");
    disruptor_menu_back(1, 0, 0);
    death_pass();
    expect(cursor() == (replaying ? 0u : 3u), "for its RETURN TO MAIN MENU");

    g_words[rows::kScreen] = rows::kNewGame;
    g_words[rows::kCursor] = 6u;
    const auto name_pass = [] {
        draw(0x8001CA50u, 0, 204, put(0, "RETURN"));
        draw(0x8001D12Cu, 0, 156, put(1, "ACCEPT"));
    };
    name_pass();
    name_pass();
    expect(disruptor_menu_back(1, 1, 0) == cross, "beside the name too");
    disruptor_menu_back(1, 0, 0);
    name_pass();
    expect(cursor() == (replaying ? 6u : 7u), "RETURN TO MAIN MENU there, never ACCEPT NAME");

    expect(disruptor_menu_sides(1, 0) == (replaying ? 0u : rows::kLeft) && disruptor_menu_sides(0, 1) == (replaying ? 0u : rows::kRight),
           "on a screen the strafe keys are Left and Right");
    g_words[rows::kScreen] = 0u;
    g_main_pointing = 1;
    expect(disruptor_menu_sides(1, 1) == (rows::kLeft | rows::kRight), "and on the main menu");
    g_main_pointing = 0;
    expect(disruptor_menu_sides(1, 0) == 0u, "elsewhere they are nothing");
    g_words[rows::kScreen] = rows::kPassword;
    draw(0x8001E830u, 0, 204, put(0, "RETURN"));
    draw(0x8001E830u, 0, 204, put(0, "RETURN"));
    expect(disruptor_menu_cancel(1, 1) == 0u, "Circle remains a password symbol");
    disruptor_menu_cancel(1, 0);
    expect(disruptor_menu_back(1, 1, 0) == (replaying ? 0u : rows::kStart), "Esc on PASSWORD confirms RETURN without typing Cross");
    disruptor_menu_back(1, 0, 0);
    expect(disruptor_menu_delete(1) == (replaying ? 0u : rows::kLeft) && disruptor_menu_delete(0) == 0u,
           "on PASSWORD Backspace is Left, which takes a symbol back");
    g_words[rows::kScreen] = rows::kOptions;
    expect(disruptor_menu_delete(1) == 0u, "on another screen Backspace is nothing");
    g_words[rows::kScreen] = rows::kCredits;
    expect(disruptor_menu_cancel(1, 1) == (replaying ? 0u : rows::kStart), "mapped cancel exits credits without a row");
    disruptor_menu_cancel(1, 0);
    expect(disruptor_menu_back(0, 1, 0) == 0u, "captured Esc does not dismiss the credits");
    disruptor_menu_back(1, 0, 0);
    expect(disruptor_menu_back(1, 1, 0) == (replaying ? 0u : rows::kStart), "Esc exits the credits without a RETURN row");
    g_words[rows::kScreen] = 0u;
    expect(disruptor_menu_back(1, 1, 0) == 0u, "held Esc does not choose an item after leaving the credits");
    disruptor_menu_back(1, 0, 0);
    expect(disruptor_menu_back(1, 1, 1) == (replaying ? 0u : rows::kStart), "Esc pauses a live mission");
    g_bytes[rows::kPauseState] = rows::kPaused;
    expect(disruptor_menu_back(1, 1, 0) == 0u, "holding Esc into the pause never resumes it");
    disruptor_menu_back(1, 0, 0);

    g_bytes[rows::kPauseState] = rows::kPaused;
    g_words[rows::kPauseAsks] = 0u;
    g_words[rows::kPauseCursor] = 2u;
    const auto lines = [] {
        pause_line(0x80042DE0u, 0, 106, put(0, "RESUME"));
        pause_line(0x80042E1Cu, 0, 120, put(1, "ABORT"));
        pause_line(0x80042EB0u, 0, 134, put(2, "SOUND"));
        pause_line(0x80042F48u, 0, 148, put(3, "MUSIC"));
    };
    lines();
    lines();
    g_words[rows::kScreen] = rows::kNewGame;
    expect(disruptor_menu_sides(1, 0) == 0u, "in the pause the strafe keys are left alone, a screen drawn a moment before or not");
    expect(disruptor_menu_back(1, 1, 0) == cross, "in the pause Esc holds Cross");
    tick();
    expect(g_words[rows::kPauseCursor] == (replaying ? 2u : 0u), "for RESUME MISSION, leaving OPTIONS when the real Escape is pressed");
    g_bytes[rows::kPauseState] = 0u;
    expect(disruptor_menu_back(1, 1, 0) == 0u, "back in play Cross is let go: it would fire");
    disruptor_menu_back(1, 0, 0);

    g_bytes[rows::kPauseState] = rows::kPaused;
    g_words[rows::kPauseAsks] = 1u;
    g_words[rows::kPauseCursor] = 0u;
    const auto question = [&lines] {
        pause_line(0x80042C44u, 141, 106, put(4, "ABORT"));
        pause_line(0x80042C70u, 136, 126, put(5, "YES"));
        pause_line(0x80042CA0u, 169, 126, put(6, "NO"));
        lines();
    };
    question();
    question();
    expect(disruptor_menu_back(1, 1, 0) == cross, "while ABORT asks Esc holds Cross");
    tick();
    expect(g_words[rows::kPauseCursor] == (replaying ? 0u : 1u), "for NO");
    disruptor_menu_back(1, 0, 0);
    g_words[rows::kPauseAsks] = 0u;
    g_bytes[rows::kPauseState] = 0u;
}

void test_main_menu() {
    g_main_pointing = 1;
    g_main_item = 2;
    expect(disruptor_menu_pointing() == 1, "the main menu points");
    expect(disruptor_menu_buttons(1, 0) == rows::kCross, "a press on its item holds Cross");
    disruptor_menu_buttons(0, 0);
    expect(disruptor_menu_buttons(0, 1) == 0u, "a right press there holds nothing");
    disruptor_menu_buttons(0, 0);
    g_main_item = -1;
    expect(disruptor_menu_buttons(1, 0) == 0u, "nor a press beside its items");
    disruptor_menu_buttons(0, 0);
    g_main_pointing = 0;
}

}  // namespace

/* With LOAD GAME's handler hook refused the screen cannot open there: the game draws its own LOAD GAME. */
int refused_handler() {
    expect(!hooks().count(0x8001D3D8u) && hooks().count(kItemDraw), "the handler's hook was refused, the item draw's not");
    g_words[rows::kScreen] = rows::kLoadGame;
    g_screen_ready = true;
    g_finished = 0;
    draw(rows::kTitleDrawn, 0, 74, put(0, "SELECT SAVED GAME"));
    draw(rows::kReturnDrawn, 0, 204, put(1, "RETURN TO MAIN MENU"));
    expect(g_finished == 0, "without the handler's hook LOAD GAME is the game's own");
    if (g_failures != 0) return 1;
    std::cout << "disruptor menu mouse hooks without LOAD GAME's handler: PASS\n";
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && std::strcmp(argv[1], "--refused") == 0) return refused_handler();
    const bool replaying = argc == 2 && std::strcmp(argv[1], "--replay") == 0;
    expect((std::getenv("PSX_DISRUPTOR_CAPSULE_REPLAY") != nullptr) == replaying, "ctest sets the replay variable for --replay only");
    test_registration();
    test_practice_cancel();
    test_hover(replaying);
    test_presses(replaying);
    test_lost_press(replaying);
    test_screens(replaying);
    test_closed_gates(replaying);
    test_pause(replaying);
    test_stale_rows(replaying);
    test_load_game(replaying);
    test_pause_row(replaying);
    test_escape(replaying);
    test_idle(replaying);
    test_main_menu();
    if (g_failures != 0) return 1;
    std::cout << "disruptor menu mouse hooks" << (replaying ? " in a replay" : "") << ": PASS\n";
    return 0;
}
