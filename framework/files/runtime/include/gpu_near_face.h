/* A world face with a corner at or behind the viewer's plane: the mirror takes it with a real w and the rasterizer clips it. */
#ifndef PSXRECOMP_GPU_NEAR_FACE_H
#define PSXRECOMP_GPU_NEAR_FACE_H

#include "gte_precision.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

/* On a level point that only the view gave, for a corner the GTE's own lookup refuses: the presenter's mesh pairs no face by it. */
#define PSX_NEAR_IDENTITY UINT64_C(0x0800000000000000)

/* The GTE's divide stops at such a depth, the viewer's plane and what lies behind it included. */
static inline int psx_near_depth(int32_t w, uint16_t focal) { return (int64_t)w * 2 <= (int64_t)focal; }

/* All corners come from one projection, and one of them lies that near or was pinned by the game: neither has a pixel of its own. */
static inline int psx_near_polygon(const GtePrecisionView *corner, const int *pinned, int count) {
    int near_one = 0;
    for (int i = 0; i < count; ++i) {
        if (corner[i].focal == 0 || corner[i].focal != corner[0].focal || corner[i].centre_x != corner[0].centre_x ||
            corner[i].centre_y != corner[0].centre_y)
            return 0;
        near_one |= pinned[i] || psx_near_depth(corner[i].w, corner[i].focal);
    }
    return near_one;
}

/* Only a projection of one genuine world polygon may replace the PS1's saturated screen coordinates. */
static inline int psx_projected_world_polygon(const GtePrecisionView *corner, const GtePacketCorner *source, int count) {
    if (count < 3 || count > 4 || !source[0].pose) return 0;
    int ahead = 0;
    for (int i = 0; i < count; ++i) {
        if (!source[i].viewed || source[i].pose != source[0].pose || !(source[i].identity >> 63) ||
            !corner[i].focal || corner[i].focal != corner[0].focal ||
            corner[i].centre_x != corner[0].centre_x || corner[i].centre_y != corner[0].centre_y ||
            !isfinite(corner[i].hx) || !isfinite(corner[i].hy) ||
            !isfinite(corner[i].centre_x) || !isfinite(corner[i].centre_y)) return 0;
        ahead |= corner[i].w > 0;
    }
    return ahead;
}

/* Projected extrema of a triangle clipped to positive w, including its limits at the camera plane. */
static inline int psx_homogeneous_interval(const double h[3], const double w[3], double *low, double *high) {
    *low = INFINITY;
    *high = -INFINITY;
    int ahead = 0;
    for (int i = 0; i < 3; ++i) {
        if (!isfinite(h[i]) || !isfinite(w[i])) return 0;
        if (w[i] <= 0.0) continue;
        const double value = h[i] / w[i];
        if (!isfinite(value)) return 0;
        *low = fmin(*low, value);
        *high = fmax(*high, value);
        ahead = 1;
    }
    if (!ahead) return 0;
    for (int i = 0; i < 3; ++i) {
        if (w[i] <= 0.0) continue;
        for (int j = 0; j < 3; ++j) {
            if (w[j] > 0.0) continue;
            const double first = -h[i] * w[j], second = h[j] * w[i];
            const double at_plane = first + second, magnitude = fabs(first) + fabs(second);
            if (!isfinite(magnitude) || (magnitude > 0.0 && fabs(at_plane) <= 1e-12 * magnitude)) return 0;
            if (at_plane < 0.0) *low = -INFINITY;
            if (at_plane > 0.0) *high = INFINITY;
        }
    }
    return 1;
}

static inline int psx_projected_world_rows(const GtePrecisionView *corner, int count, int32_t top, int32_t bottom) {
    if (count < 3 || count > 4) return 0;
    int reaches = 0;
    static const int triangles[2][3] = {{0, 1, 2}, {2, 1, 3}};
    for (int triangle = 0; triangle < (count == 4 ? 2 : 1); ++triangle) {
        double h[3], w[3];
        int ahead = 0;
        for (int i = 0; i < 3; ++i) {
            const GtePrecisionView *point = &corner[triangles[triangle][i]];
            w[i] = point->w;
            h[i] = point->hy + point->centre_y * w[i];
            ahead |= w[i] > 0.0;
        }
        if (!ahead) continue;
        double low, high;
        if (!psx_homogeneous_interval(h, w, &low, &high)) return 0;
        reaches |= (top < 0 && low < 0.0 && high >= top) || (bottom > 240 && high > 240.0 && low <= bottom);
    }
    return reaches;
}

/* An unprovable crossing conservatively retains the strict two-edge policy. */
static inline int psx_near_spans_both(const float *a, const float *b, const float *c, int32_t left, int32_t right) {
    const double h[3] = {(double)a[0] * a[2], (double)b[0] * b[2], (double)c[0] * c[2]};
    const double w[3] = {a[2], b[2], c[2]};
    double low, high;
    return !psx_homogeneous_interval(h, w, &low, &high) || (low < left && high > right);
}

/* Where a corner projects, through the centre when behind, and its w. On the viewer's plane it counts as a quarter behind: a face wholly there is not drawn. */
static inline void psx_near_place(const GtePrecisionView *corner, double shift_x, double shift_y, float place[3]) {
    const double w = corner->w != 0 ? (double)corner->w : -0.25;
    place[0] = (float)(corner->centre_x + shift_x + corner->hx / w);
    place[1] = (float)(corner->centre_y + shift_y + corner->hy / w);
    place[2] = (float)w;
}

/* A corner the camera carried from (nx, ny) over weight, in the terms of its place and w now: a share of the way on. */
static inline void psx_near_between(double nx, double ny, double weight, double share, float place[3]) {
    const double x = nx + ((double)place[0] - nx) * share, y = ny + ((double)place[1] - ny) * share;
    double w = weight + (1.0 - weight) * share;
    if (w == 0.0) w = -1e-6;
    place[0] = (float)(x / w);
    place[1] = (float)(y / w);
    place[2] = (float)((double)place[2] * w);
}

/* Whether a corner found in the other frame stands where the camera, (nx, ny) over weight, expects this one of depth w. */
static inline int psx_near_agrees(const float found[3], double nx, double ny, double weight, double w) {
    const double x = nx / weight, y = ny / weight, depth = weight * w;
    if (weight == 0.0 || !isfinite(x + y + depth)) return 0;
    return (found[2] > 0.0f) == (depth > 0.0) && fabs((double)found[2] - depth) <= 0.2 * fabs(depth) + 8.0 &&
           fabs((double)found[0] - x) + fabs((double)found[1] - y) <= 0.2 * (fabs(x - 160.0) + fabs(y - 120.0)) + 16.0;
}

/* The same towards the corner's own place and w in the other frame. */
static inline void psx_near_towards(const float other[3], double share, float place[3]) {
    const double ratio = (double)other[2] / (double)place[2];
    psx_near_between((double)other[0] * ratio, (double)other[1] * ratio, ratio, share, place);
}

/* A corner of a near face that is not drawn: one place and one w for all three, since unlike w at one place are no point to the rasterizer. */
static inline void psx_near_hide(float place[3]) {
    place[0] = place[1] = 0.0f;
    place[2] = 1.0f;
}

/* The corner handed over that much farther: a larger w at the same projected place. */
static inline void psx_near_farther(float place[3], float clearance) { place[2] *= clearance; }

/* A near corner is turned at any angle: where the turn's denominator passes zero it keeps a hundredth and its sign, and the w takes it. */
static inline float psx_near_turn(float den) { return fabsf(den) < 0.01f ? (den < 0.0f ? -0.01f : 0.01f) : den; }

/* How far a corner that agrees stands from where the camera expects it, in pixels and units of depth together. */
static inline double psx_near_miss(const float found[3], double nx, double ny, double weight, double w) {
    return fabs((double)found[0] - nx / weight) + fabs((double)found[1] - ny / weight) + fabs((double)found[2] - weight * w);
}

typedef struct PsxNearCorner {
    int vertex;       /* its number in the frame, rising through the table */
    int16_t model[3]; /* its point of the level */
    float place[3];
} PsxNearCorner;

/* The other frame's corner at this vertex's level point, its model a camera's step away: rooms repeat models, so the nearest that agrees. */
static inline int psx_near_find(const PsxNearCorner *own, int own_count, int vertex, const PsxNearCorner *other, int other_count,
                                const int step[3], int sign, double nx, double ny, double weight, double w, float place[3]) {
    const int16_t *model = NULL;
    double least = 0.0;
    int best = -1;
    for (int low = 0, high = own_count - 1; low <= high && !model;) {
        const int middle = low + (high - low) / 2;
        if (own[middle].vertex == vertex) model = own[middle].model;
        else if (own[middle].vertex < vertex) low = middle + 1;
        else high = middle - 1;
    }
    for (int i = 0; model && i < other_count; ++i) {
        const int16_t *there = other[i].model;
        double miss;
        if (there[0] != model[0] + sign * step[0] || there[1] != model[1] + sign * step[1] || there[2] != model[2] + sign * step[2] ||
            !psx_near_agrees(other[i].place, nx, ny, weight, w))
            continue;
        miss = psx_near_miss(other[i].place, nx, ny, weight, w);
        if (best < 0 || miss < least) {
            best = i;
            least = miss;
        }
    }
    if (best < 0) return 0;
    memcpy(place, other[best].place, sizeof(other[best].place));
    return 1;
}

#endif
