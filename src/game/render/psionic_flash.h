#pragma once

#include <stdint.h>

/* The draw at 0x800406B4 uses the remaining Heal ticks, then Shield if Heal is idle. */
static inline float psionic_flash(uint32_t timers, int semi, const int *x, const int *y, const uint16_t *colour) {
    if (!(timers & 0xffffu) || semi != 1 || colour[0] != colour[1] || colour[0] != colour[2]) return 0.f;
    const int top = y[1];
    if ((top != 0 && top != 240) || y[2] != top + 240 ||
        !((x[0] == 0 && x[1] == 320 && x[2] == 0 && y[0] == top) ||
          (x[0] == 0 && x[1] == 320 && x[2] == 320 && y[0] == top + 240))) return 0.f;
    const int heal = timers & 255, shield = (timers >> 8) & 255;
    if (heal > 21 || shield > 191) return 0.f;
    const int remaining = heal ? heal : shield;
    const int elapsed = (heal ? 22 : 192) - remaining;
    const int edge = remaining < elapsed ? remaining : elapsed;
    const int peak = heal ? 11 : 10;
    const int expected = heal ? edge << 10 : (edge < 5 ? (20 * edge - 10) / 8 : peak) << 5;
    if ((colour[0] & 0x7fff) != expected) return 0.f;
    const float t = heal ? edge / 11.f : edge >= 8 ? 1.f : edge / 8.f;
    return (peak * 8.f / 255.f) * t * t * (3.f - 2.f * t);
}
