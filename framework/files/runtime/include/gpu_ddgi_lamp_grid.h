#ifndef PSXRECOMP_GPU_DDGI_LAMP_GRID_H
#define PSXRECOMP_GPU_DDGI_LAMP_GRID_H

#include "gpu_ddgi_fit.h"

#include <stdlib.h>

#define DDGI_LAMP_GRID_ROWS 72 /* Mars uses 70797 texels with diffuse returns. */
#define DDGI_LAMP_GRID_CELL 4096
#define DDGI_LAMP_GRID_META 3
#define DDGI_LAMP_GRID_STRIDE 3

typedef struct {
    int lamp;
    float upper;
} DdgiLampCandidate;

static inline int psx_ddgi_lamp_order(const void *lhs, const void *rhs) {
    const DdgiLampCandidate *a = (const DdgiLampCandidate *)lhs, *b = (const DdgiLampCandidate *)rhs;
    return a->upper > b->upper ? -1 : a->upper < b->upper ? 1 : a->lamp - b->lamp;
}

/* Header, compact lamps, then (first,count) per world cell and two (lamp,upper) pairs per texel. */
static inline int psx_ddgi_pack_lamp_grid(float *packed, int capacity, const DdgiFit *fit) {
    if (!packed || capacity < DDGI_LAMP_GRID_META + DDGI_FIT_LAMPS * DDGI_LAMP_GRID_STRIDE) return 0;
    float low[3] = {INFINITY, INFINITY, INFINITY}, high[3] = {-INFINITY, -INFINITY, -INFINITY};
    memset(packed, 0, DDGI_LAMP_GRID_META * 4 * sizeof *packed);
    int lamps = 0;
    for (int i = 0; i < fit->lamps && i < DDGI_FIT_LAMPS; ++i) {
        const DdgiLevelLamp *lamp = &fit->lamp[i];
        if (!(lamp->power > 0.0f && isfinite(lamp->power) && lamp->size > 0.0f && isfinite(lamp->size))) continue;
        if (!isfinite(lamp->position[0]) || !isfinite(lamp->position[1]) || !isfinite(lamp->position[2])) continue;
        float *at = packed + (DDGI_LAMP_GRID_META + lamps++ * DDGI_LAMP_GRID_STRIDE) * 4;
        for (int axis = 0; axis < 3; ++axis) {
            at[axis] = lamp->position[axis];
            at[4 + axis] = lamp->normal[axis];
            at[8 + axis] = lamp->colour[axis];
            if (at[axis] < low[axis]) low[axis] = at[axis];
            if (at[axis] > high[axis]) high[axis] = at[axis];
        }
        at[3] = lamp->size;
        at[7] = lamp->power;
        at[11] = 0.0f;
    }
    packed[1] = (float)lamps;
    const int lamp_end = DDGI_LAMP_GRID_META + lamps * DDGI_LAMP_GRID_STRIDE;
    if (!lamps) return lamp_end;
    int origin[3], span[3], cells = 0;
    int width = DDGI_LAMP_GRID_CELL;
    for (; width <= 32768; width *= 2) {
        cells = 1;
        for (int axis = 0; axis < 3; ++axis) {
            const double start = floor(((double)low[axis] - DDGI_FIT_REACH) / width);
            const double end = floor(((double)high[axis] + DDGI_FIT_REACH) / width);
            if (start < -1048576.0 || end > 1048576.0 || end - start + 1 > 4096) { cells = 0; break; }
            origin[axis] = (int)start;
            span[axis] = (int)(end - start + 1);
            if (cells > 4096 / span[axis]) { cells = 0; break; }
            cells *= span[axis];
        }
        if (cells) break;
    }
    if (!cells || lamp_end + cells >= capacity) return lamp_end;
    const int lists = lamp_end + cells;
    int entries = 0;
    for (int cell = 0; cell < cells; ++cell) {
        const int coordinate[3] = {cell % span[0], (cell / span[0]) % span[1], cell / (span[0] * span[1])};
        DdgiLampCandidate candidates[DDGI_FIT_LAMPS];
        int count = 0;
        for (int i = 0; i < lamps; ++i) {
            const float *lamp = packed + (DDGI_LAMP_GRID_META + i * DDGI_LAMP_GRID_STRIDE) * 4;
            double distance2 = 0.0;
            for (int axis = 0; axis < 3; ++axis) {
                const double lo = (double)(origin[axis] + coordinate[axis]) * width;
                const double hi = lo + width;
                const double distance = lamp[axis] < lo ? lo - lamp[axis] : lamp[axis] > hi ? lamp[axis] - hi : 0.0;
                distance2 += distance * distance;
            }
            if (distance2 >= (double)DDGI_FIT_REACH * DDGI_FIT_REACH) continue;
            const double normal2 = (double)lamp[4] * lamp[4] + (double)lamp[5] * lamp[5] + (double)lamp[6] * lamp[6];
            const double scale = normal2 > 1.0 ? sqrt(normal2) : 1.0;
            const double highest = scale * lamp[7] / (distance2 + (double)lamp[3] * lamp[3]);
            const DdgiLampCandidate candidate = {i, (float)(highest * 1.00001 + 1e-12)};
            candidates[count++] = candidate;
        }
        if (lists + (entries + count + 1) / 2 > capacity) return lamp_end;
        qsort(candidates, (size_t)count, sizeof candidates[0], psx_ddgi_lamp_order);
        float *header = packed + (lamp_end + cell) * 4;
        header[0] = (float)entries;
        header[1] = (float)count;
        header[2] = header[3] = 0.0f;
        for (int i = 0; i < count; ++i, ++entries) {
            packed[lists * 4 + entries * 2] = (float)candidates[i].lamp;
            packed[lists * 4 + entries * 2 + 1] = candidates[i].upper;
        }
    }
    packed[0] = (float)width;
    packed[3] = (float)entries;
    for (int axis = 0; axis < 3; ++axis) {
        packed[4 + axis] = (float)origin[axis];
        packed[8 + axis] = (float)span[axis];
    }
    packed[11] = (float)lists;
    if (entries & 1) packed[lists * 4 + entries * 2] = packed[lists * 4 + entries * 2 + 1] = 0.0f;
    return lists + (entries + 1) / 2;
}

/* After packing the emitters, use spare texels for each cell's weight operands in traversal order. */
static inline int psx_ddgi_append_lamp_weights(float *packed, int used, int capacity) {
    if (!packed || used < DDGI_LAMP_GRID_META || used > capacity || packed[0] == 0.0f) return used;
    const int entries = (int)packed[3], lists = (int)packed[11];
    if (entries <= 0 || entries > (capacity - used) / 2 || packed[7] != 0.0f) return used;
    for (int i = 0; i < entries; ++i) {
        const int lamp = (int)packed[4 * lists + 2 * i];
        const int source = DDGI_LAMP_GRID_META + lamp * DDGI_LAMP_GRID_STRIDE;
        memcpy(packed + 4 * (used + 2 * i), packed + 4 * source, 8 * sizeof(*packed));
    }
    packed[7] = (float)used;
    return used + 2 * entries;
}

#endif
