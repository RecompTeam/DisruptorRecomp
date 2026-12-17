#pragma once

#include <cstdint>

/* SAVE STATES in the pause menu, a line the game does not have, under RESUME MISSION. While it is chosen the game's
 * cursor stays on RESUME, and the presses it would act on there are taken from the game. */
namespace disruptor::states_row {

/* The game's button bits, as the pause tick sees a press. */
inline constexpr uint32_t kUp = 0x1000u, kRight = 0x2000u, kDown = 0x4000u, kLeft = 0x8000u, kStart = 0x0800u;
inline constexpr uint32_t kCancel = 0x0020u;  // Logical Circle after applying the player bindings.
inline constexpr uint32_t kChoices = 0x09F0u; /* what the pause takes as a choice: Start, Select and the face buttons */
inline constexpr uint32_t kResume = 0u, kAbort = 1u, kOptions = 2u;

/* Keep the visible rows centred in the original pause box, with SAVE STATES between RESUME and ABORT. */
inline constexpr int32_t kPauseY = 120, kPauseStep = 14;
constexpr int32_t pause_line_y(uint32_t line, bool offered) {
    const int32_t first = offered ? 106 : 113;
    return first + kPauseStep * (line == kResume ? 0 : line == kOptions ? (offered ? 2 : 1) : (offered ? 3 : 2));
}

struct Step {
    uint32_t cursor = 0;
    bool on = false;
    uint32_t pressed = 0;
    bool open = false;
    bool open_options = false;
};

/* The native SOUND cursor is now OPTIONS, and all moves follow the visible order before the guest reads the choice. */
constexpr Step pause(uint32_t cursor, bool on, uint32_t pressed, bool asking, bool offered = true) {
    // The guest accepts every face button as confirm. Route cancel before the selected row can consume it.
    if (pressed & kCancel) return {asking ? kAbort : kResume, false, kCancel, false, false};
    if (asking) return {cursor <= kAbort ? cursor : kAbort, false, pressed, false, false};
    Step step{cursor <= kOptions ? cursor : kResume, offered && on && cursor == kResume, pressed, false, false};
    uint32_t up = pressed & kUp, down = pressed & kDown;
    if (up && down) {
        step.pressed &= ~(kUp | kDown);
        up = down = 0u;
    }
    if (up || down) {
        const uint32_t count = offered ? 4u : 3u;
        const uint32_t options_row = offered ? 2u : 1u;
        const uint32_t at = step.on ? 1u : step.cursor == kResume ? 0u : step.cursor == kOptions ? options_row : count - 1u;
        const uint32_t next = (at + (down ? 1u : count - 1u)) % count;
        step.on = offered && next == 1u;
        step.cursor = next == options_row ? kOptions : next == count - 1u ? kAbort : kResume;
        step.pressed &= ~(kUp | kDown);
    }
    if (step.on || step.cursor == kOptions) step.pressed &= ~(kLeft | kRight);
    if ((step.on || step.cursor == kOptions) && (step.pressed & kChoices & ~kStart) != 0u) {
        step.open = step.on;
        step.open_options = step.cursor == kOptions;
        step.pressed &= ~kChoices;
    }
    return step;
}

}  // namespace disruptor::states_row
