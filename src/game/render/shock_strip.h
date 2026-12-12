#pragma once

#include <stdint.h>

/* Ten pairs of triangles share one continuous 200 by 64 additive strip. */
static inline int shock_segment(uint32_t strip, uint16_t page, uint16_t x, uint16_t y, const int u[3], const int v[3]) {
    if (!strip || (strip & 0x1ffu) != (page & 0x1ffu) || x != ((strip >> 16) & 63u) * 16u ||
        y != ((strip >> 22) & 511u)) return 0;
    const int low = u[1];
    if (low < 0 || low > 180 || low % 20 || v[0] != 0 || v[1] != 63) return 0;
    const int high = low == 180 ? 199 : low + 20;
    return u[2] == high && ((u[0] == low && v[2] == 0) || (u[0] == high && v[2] == 63));
}
