#ifndef DISRUPTOR_NIGHT_TERRAIN_CACHE_H
#define DISRUPTOR_NIGHT_TERRAIN_CACHE_H

#include "game_host.h"
#include "gpu_view_projection.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    PsxNightVertex *source;
    int area, count, solid_count, source_count;
    float ceiling;
    uint64_t retry_at;
    int source_warned, fog_coordinates_safe;
} NightTerrainCache;

typedef const PsxNightVertex *(*NightTerrainLookup)(int area, int *count);
typedef int (*NightTerrainUpload)(void *context, const PsxNightVertex *vertices, int count);
typedef void *(*NightTerrainResize)(void *buffer, size_t bytes);

static inline int night_terrain_position_safe(const float point[3]) {
    return fabsf(point[0]) <= 65536.0f && fabsf(point[1]) <= 65536.0f && fabsf(point[2]) <= 65536.0f;
}

/* Without a window overlay the sky and opaque terrain both write haze with zero alpha below the fog exit. */
static inline int night_terrain_fog_covers_horizon(PsxCameraProjection lens, double half_x, double ceiling,
                                                    double start, double end, float windows) {
    const double sine = lens.sine, cosine = lens.cosine, d = lens.compression;
    if (windows != 0.0f || !(d > 0.0 && d <= 0.5 && half_x >= 1.0 && half_x <= 2.0 &&
        lens.focal_y >= 64.0 && lens.focal_y <= 512.0 && sine >= -0.4 && sine <= 0.0 && cosine >= 0.9 &&
        start >= 0.0 && end >= start + 1.0 && end <= 65536.0 && ceiling >= 1.0 && ceiling <= end)) return 0;
    /* Each Panini strip lies below 1 + max(0, |u| - edge), bounding the inverse ray's Z from below. */
    const double min_z = (1.0 + d - d * half_x) / (1.0 + d - d * PSX_CAMERA_PLANAR_EDGE);
    /* Below eye level, normalized screen Y >= sine/cosine. Allow four rows for sample positions and rounding. */
    const double max_rise = -sine * (1.0 - min_z) + 4.0 / lens.focal_y;
    return max_rise * end < ceiling * cosine * min_z;
}

/* First logical row where the whole sky already contains the opaque terrain's haze and zero alpha. */
static inline int night_terrain_fog_row(PsxCameraProjection lens, double half_x, double ceiling,
                                         double start, double end, int window_count) {
    if (window_count != 0 || !(lens.compression > 0.0 && lens.compression <= 0.5 && half_x >= 1.0 && half_x <= 2.0 &&
        lens.focal_y >= 64.0 && lens.focal_y <= 512.0 && fabs(lens.sine) <= 0.4 && lens.cosine >= 0.9 &&
        lens.cosine <= 1.0 && start >= 0.0 && end >= start + 1.0 && end <= 65536.0 && ceiling >= 1.0 && ceiling <= end))
        return -1;
    /* Fog covers the ray when ray.y + (ceiling/end)*ray.z >= 0. Use the worst strip across the viewport. */
    const double d = lens.compression, ratio = ceiling / end;
    const double min_z = (1.0 + d - d * half_x) / (1.0 + d - d * PSX_CAMERA_PLANAR_EDGE);
    const double rise = lens.sine - ratio * lens.cosine;
    const double slope = lens.cosine + ratio * lens.sine;
    const double row = 124.0 + ceil(lens.focal_y * rise * (rise < 0.0 ? min_z : 1.0) / slope);
    return row > 0.0 ? (int)row : 0;
}

static inline int night_terrain_below_eye(const PsxNightVertex *face, float eye_y) {
    /* Leave three world units between every corner and the horizon, also after strip clipping. */
    for (int i = 0; i < 3; ++i)
        if (face[i].page == 0xffffu || !(eye_y - face[i].position[1] > 3.0f)) return 0;
    return 1;
}

static inline int night_terrain_source_ready(const NightTerrainCache *mesh) {
    return mesh->count > 0 && mesh->source_count == mesh->count && mesh->source;
}

static inline int night_terrain_needs_refresh(const NightTerrainCache *mesh, int area, int wants_source) {
    return area != mesh->area || !mesh->count || (wants_source && !night_terrain_source_ready(mesh));
}

static inline void night_terrain_refresh(NightTerrainCache *mesh, int area, uint64_t now,
                                         NightTerrainLookup lookup, NightTerrainUpload upload, void *context,
                                         NightTerrainResize resize) {
    if (area != mesh->area) {
        mesh->area = area;
        mesh->count = mesh->solid_count = mesh->source_count = 0;
        mesh->retry_at = 0;
    }
    if (now < mesh->retry_at) return;

    int count = 0;
    const PsxNightVertex *vertices = lookup(area, &count);
    // A positive area identifies a nonempty, immutable mesh in the host cache, which may have been evicted.
    if (area <= 0 || !vertices || count <= 0 || count % 3 || (size_t)count > PTRDIFF_MAX / sizeof(*vertices)) {
        mesh->retry_at = now + 500u;
        return;
    }
    if (count != mesh->count) {
        mesh->count = mesh->solid_count = mesh->source_count = 0;
        if (!upload(context, vertices, count)) {
            mesh->retry_at = now + 500u;
            return;
        }
        mesh->solid_count = count;
        while (mesh->solid_count && vertices[mesh->solid_count - 1].page == 0xFFFFu) --mesh->solid_count;
        mesh->ceiling = vertices[0].position[1];
        mesh->fog_coordinates_safe = 1;
        for (int i = 0; i < count; ++i) {
            if (vertices[i].position[1] > mesh->ceiling) mesh->ceiling = vertices[i].position[1];
            if (!night_terrain_position_safe(vertices[i].position) ||
                (i < mesh->solid_count && vertices[i].page == 0xffffu)) mesh->fog_coordinates_safe = 0;
        }
        mesh->count = count;
    }
    if (mesh->source_count != count) {
        PsxNightVertex *copy = (PsxNightVertex *)resize(mesh->source, (size_t)count * sizeof(*vertices));
        if (!copy) {
            mesh->retry_at = now + 500u;
            if (!mesh->source_warned) {
                fprintf(stderr, "psxrecomp: could not retain terrain mesh for Panini; will retry\n");
                mesh->source_warned = 1;
            }
            return;
        }
        mesh->source = copy;
        memcpy(copy, vertices, (size_t)count * sizeof(*vertices));
        mesh->source_count = count;
    }
    mesh->retry_at = 0;
}

#endif
