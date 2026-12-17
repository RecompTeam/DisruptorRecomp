#include "game/input/states_row.h"

#include <iostream>

namespace {

namespace row = disruptor::states_row;

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL: " << message << '\n';
}

constexpr uint32_t kCross = 0x40u;

void test_places() {
    expect(row::pause_line_y(row::kResume, true) == 106 && row::kPauseY == 120 &&
               row::pause_line_y(row::kOptions, true) == 134 && row::pause_line_y(row::kAbort, true) == 148,
           "RESUME, SAVE STATES, OPTIONS and ABORT are centred in the original pause box");
    expect(row::pause_line_y(row::kResume, false) == 113 && row::pause_line_y(row::kOptions, false) == 127 &&
               row::pause_line_y(row::kAbort, false) == 141, "the three rows are centred when SAVE STATES is unavailable");
}

void test_steps() {
    row::Step step = row::pause(row::kResume, false, row::kDown, false);
    expect(step.on && step.pressed == 0u && step.cursor == row::kResume, "Down from RESUME comes onto the row");
    step = row::pause(row::kAbort, false, row::kUp, false);
    expect(!step.on && step.cursor == row::kOptions && step.pressed == 0u, "Up from ABORT comes back to OPTIONS");
    step = row::pause(row::kResume, true, row::kDown, false);
    expect(!step.on && step.cursor == row::kOptions && step.pressed == 0u, "Down from SAVE STATES moves to OPTIONS");
    step = row::pause(row::kResume, true, row::kUp, false);
    expect(!step.on && step.pressed == 0u, "Up from the row is RESUME");
    step = row::pause(row::kResume, false, row::kUp, false);
    expect(!step.on && step.pressed == 0u && step.cursor == row::kAbort, "Up from RESUME wraps to ABORT");
    step = row::pause(row::kAbort, false, row::kDown, false);
    expect(!step.on && step.pressed == 0u && step.cursor == row::kResume, "Down from ABORT wraps to RESUME");
    step = row::pause(row::kAbort, false, row::kDown | kCross, false);
    expect(!step.on && step.pressed == kCross && step.cursor == row::kResume, "the simultaneous choice is on the visible destination");
    step = row::pause(row::kResume, true, row::kLeft | row::kRight, false);
    expect(step.on && step.pressed == 0u, "Left and Right do nothing on the row");
    step = row::pause(row::kResume, true, kCross, false);
    expect(step.open && step.pressed == 0u, "a choice on the row opens the screen and RESUME never sees it");
    for (const auto cursor : {row::kResume, row::kOptions, row::kAbort}) {
        for (const auto buttons : {row::kCancel, row::kCancel | kCross | row::kDown}) {
            step = row::pause(cursor, cursor == row::kResume, buttons, false);
            expect(step.cursor == row::kResume && !step.on && !step.open && !step.open_options && step.pressed == row::kCancel,
                   "cancel resumes from every row even before the first redraw");
        }
    }
    step = row::pause(0u, false, row::kCancel | row::kLeft, true);
    expect(step.cursor == 1u && step.pressed == row::kCancel, "cancel answers No even when Yes was highlighted");
    step = row::pause(row::kResume, true, row::kStart, false);
    expect(!step.open && step.pressed == row::kStart, "Start keeps resuming");
    step = row::pause(row::kResume, true, kCross | row::kStart, false);
    expect(step.open && step.pressed == 0u, "a choice that opens the screen takes Start with it");
    step = row::pause(row::kResume, true, kCross, true);
    expect(!step.on && !step.open && step.pressed == kCross, "while ABORT asks there is no row");
    step = row::pause(row::kResume, true, row::kUp | row::kDown | row::kRight, false);
    expect(step.on && step.pressed == 0u, "Up with Down on the row steps nowhere");
    step = row::pause(row::kResume, false, row::kDown | kCross, false);
    expect(step.on && step.open && step.pressed == 0u, "a choice with the step onto the row is the row's, not RESUME's");
    step = row::pause(row::kOptions, false, row::kDown, false);
    expect(!step.on && step.cursor == row::kAbort && step.pressed == 0u, "Down from OPTIONS moves to ABORT");
    step = row::pause(row::kOptions, false, row::kLeft | row::kRight | kCross, false);
    expect(step.open_options && !step.open && step.pressed == 0u, "OPTIONS takes its choice and both old volume buttons from the game");
    step = row::pause(row::kResume, true, row::kDown | row::kLeft | kCross, false);
    expect(step.cursor == row::kOptions && step.open_options && step.pressed == 0u, "a simultaneous move and choice cannot change the old volume");
    step = row::pause(3u, false, row::kLeft | row::kRight, false);
    expect(!step.on && step.cursor == row::kResume, "an old MUSIC selection cannot change either volume");
    step = row::pause(row::kResume, false, row::kDown, false, false);
    expect(!step.on && step.cursor == row::kOptions && step.pressed == 0u, "with states blocked, Down moves directly to OPTIONS");
    step = row::pause(row::kAbort, false, row::kUp, false, false);
    expect(!step.on && step.cursor == row::kOptions && step.pressed == 0u, "with states blocked, Up moves directly to OPTIONS");
    step = row::pause(row::kAbort, false, row::kDown, false, false);
    expect(!step.on && step.cursor == row::kResume && step.pressed == 0u, "the volumes remain skipped when states are blocked");
}

}  // namespace

int main() {
    test_places();
    test_steps();
    if (g_failures != 0) return 1;
    std::cout << "disruptor states row: PASS\n";
    return 0;
}
