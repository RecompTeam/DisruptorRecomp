#ifndef PSXRECOMP_GPU_DDGI_WORK_H
#define PSXRECOMP_GPU_DDGI_WORK_H

#include <math.h>
#include <stdint.h>
#include <string.h>
#include "gpu_ddgi.h"

#define DDGI_WORK_SIDE 64
#define DDGI_WORK_CAPACITY (DDGI_WORK_SIDE * DDGI_WORK_SIDE)

#define DDGI_CASTER_GRID_X 16
#define DDGI_CASTER_GRID_Y 8
#define DDGI_CASTER_GRID_Z 16
#define DDGI_CASTER_GRID_CELL 2048
#define DDGI_CASTER_GRID_WORDS (DDGI_CASTER_GRID_X * DDGI_CASTER_GRID_Y * DDGI_CASTER_GRID_Z * 2)

/* The selected mask and box stay together; only its card anchor moves between presentation endpoints. */
static inline void psx_ddgi_picture_between(GpuDdgiCaster *shown, const GpuDdgiCaster *before, float keep) {
    for (int axis = 0; axis < 3; ++axis) {
        const float delta = (before->anchor[axis] - shown->anchor[axis]) * keep;
        shown->picture[axis] += delta;
        shown->anchor[axis] += delta;
    }
}

static inline float psx_ddgi_probe_half_elapsed(float age[2], int half, float dt) {
    age[0] += dt;
    age[1] += dt;
    const float elapsed = age[half];
    age[half] = 0.0f;
    return elapsed;
}

/* Six 64x64 masks fit in a single extra row of the existing R32UI texture. */
#define DDGI_MOVER_MAPS 6
#define DDGI_MOVER_WORDS 1024
#define DDGI_MOVER_ROW ((GPU_DDGI_SCENE_MASK_WORDS + DDGI_CASTER_GRID_WORDS) / 1024)
typedef struct {
    int active;
    uint32_t bits[DDGI_MOVER_WORDS];
} DdgiMoverCoverage;

static inline void psx_ddgi_cover_mover(DdgiMoverCoverage *coverage, int map, const float rows[3][4],
                                        const GpuDdgiTriangle *triangle) {
    int low[2], high[2];
    for (int axis = 0; axis < 2; ++axis) {
        const float *row = rows[axis];
        float lo = 1.0f, hi = 0.0f;
        for (int corner = 0; corner < 3; ++corner) {
            const float *point = triangle->world[corner];
            const float value = point[0]*row[0] + point[1]*row[1] + point[2]*row[2] + row[3];
            if (value < lo) lo = value;
            if (value > hi) hi = value;
        }
        /* Include the filter footprint and both sides of a cell boundary. */
        low[axis] = lo <= 0.002f ? 0 : (int)((lo - 0.002f) * 64.0f);
        high[axis] = hi >= 0.998f ? 63 : (int)((hi + 0.002f) * 64.0f);
    }
    coverage->active = 1;
    for (int y = low[1]; y <= high[1]; ++y)
        for (int x = low[0]; x <= high[0]; ++x)
            coverage->bits[map * 128 + y * 2 + x / 32] |= 1u << (x & 31);
}

typedef struct DdgiCasterGrid {
    int active, origin[3];
    uint32_t before_pose;
    uint32_t cells[DDGI_CASTER_GRID_WORDS];
} DdgiCasterGrid;

/* A cell keeps every possible caster within the shader's 4000-unit neighbourhood, throughout the native pair. */
static inline void psx_ddgi_caster_grid(DdgiCasterGrid *grid, const GpuDdgiScene *after, const GpuDdgiScene *before,
                                       const float eye[3]) {
    grid->active = 0;
    grid->before_pose = 0;
    if (!after || after->casters < 8 || after->casters > GPU_DDGI_CASTERS) return;
    const int dims[3] = {DDGI_CASTER_GRID_X, DDGI_CASTER_GRID_Y, DDGI_CASTER_GRID_Z};
    for (int axis = 0; axis < 3; ++axis) {
        if (!isfinite(eye[axis]) || fabsf(eye[axis]) > 1e9f) return;
        grid->origin[axis] = (int)floorf(eye[axis] / DDGI_CASTER_GRID_CELL) - dims[axis] / 2;
    }
    memset(grid->cells, 0, sizeof grid->cells);
    const int paired = before && before->epoch == after->epoch && before->pose == after->before;
    if (paired) grid->before_pose = before->pose;
    for (int index = 0; index < after->casters; ++index) {
        const GpuDdgiCaster *caster = &after->caster[index], *previous = caster;
        if (paired && caster->previous >= 0 && caster->previous < before->casters)
            previous = &before->caster[caster->previous];
        int lo[3], hi[3];
        double distance2[3][DDGI_CASTER_GRID_X];
        for (int axis = 0; axis < 3; ++axis) {
            const float a = caster->centre[axis], b = previous->centre[axis];
            if (!isfinite(a) || !isfinite(b) || fabsf(a) > 1e9f || fabsf(b) > 1e9f) return;
            const double padding = 16.0 + 1e-6 * (fabs((double)a) + fabs((double)b) + fabs((double)eye[axis]));
            const double low = fminf(a, b) - padding, high = fmaxf(a, b) + padding;
            lo[axis] = (int)floor((low - 4000.0) / DDGI_CASTER_GRID_CELL) - grid->origin[axis];
            hi[axis] = (int)floor((high + 4000.0) / DDGI_CASTER_GRID_CELL) - grid->origin[axis];
            if (lo[axis] < 0) lo[axis] = 0;
            if (hi[axis] >= dims[axis]) hi[axis] = dims[axis] - 1;
            /* Minimum separation from the padded box swept by both endpoints, including every interpolated centre. */
            for (int cell = lo[axis]; cell <= hi[axis]; ++cell) {
                const double start = (double)(grid->origin[axis] + cell) * DDGI_CASTER_GRID_CELL;
                const double end = start + DDGI_CASTER_GRID_CELL;
                const double gap = start > high ? start - high : low > end ? low - end : 0.0;
                distance2[axis][cell] = gap * gap;
            }
        }
        for (int z = lo[2]; z <= hi[2]; ++z)
            for (int y = lo[1]; y <= hi[1]; ++y)
                for (int x = lo[0]; x <= hi[0]; ++x) {
                    if (distance2[0][x] + distance2[1][y] + distance2[2][z] > 4000.0 * 4000.0) continue;
                    const int at = (x + DDGI_CASTER_GRID_X * (y + DDGI_CASTER_GRID_Y * z)) * 2 + index / 32;
                    grid->cells[at] |= 1u << (index & 31);
                }
    }
    grid->active = 1;
}

/* Conservative CPU counterpart of the trace shader's lamp_near, allowing for its float arithmetic. */
static inline int psx_ddgi_probe_near(const int cell[3], float spacing, const float *lamps, int count) {
    for (int lamp = 0; lamp < count; ++lamp) {
        const float *light = lamps + lamp * 12;
        const double reach = (double)light[3] + 2.0 * spacing;
        double distance2 = 0.0;
        double magnitude = fabs(reach) + 1.0;
        for (int axis = 0; axis < 3; ++axis) {
            const float world = (float)cell[axis] * spacing;
            const double delta = (double)world - light[axis];
            distance2 += delta * delta;
            magnitude += fabs((double)world) + fabs((double)light[axis]);
        }
        const double bound = reach + 1.0 + 1e-6 * magnitude;
        if (!isfinite(distance2) || !isfinite(bound) || bound <= 0.0 || distance2 <= bound * bound) return 1;
    }
    return 0;
}

/* First half maps probe to row + 1 (zero is an inactive probe), second half maps row to probe. */
static inline int psx_ddgi_probe_work(uint32_t work[DDGI_WORK_CAPACITY * 2], const int (*cells)[3], int count,
                                      int half, float spacing, const float *lamps, int lamp_count) {
    memset(work, 0, sizeof(uint32_t) * DDGI_WORK_CAPACITY * 2u);
    if (count < 0 || count > DDGI_WORK_CAPACITY || (half != 0 && half != 1)) return -1;
    int active = 0;
    for (int probe = half; probe < count; probe += 2) {
        if (!psx_ddgi_probe_near(cells[probe], spacing, lamps, lamp_count)) continue;
        work[probe] = (uint32_t)active + 1u;
        work[DDGI_WORK_CAPACITY + active++] = (uint32_t)probe;
    }
    return active;
}

#endif
