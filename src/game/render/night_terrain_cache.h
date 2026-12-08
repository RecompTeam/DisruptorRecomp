#ifndef DISRUPTOR_NIGHT_TERRAIN_CACHE_H
#define DISRUPTOR_NIGHT_TERRAIN_CACHE_H

#include "game_host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    PsxNightVertex *source;
    int area, count, solid_count, source_count;
    float ceiling;
    uint64_t retry_at;
    int source_warned;
} NightTerrainCache;

typedef const PsxNightVertex *(*NightTerrainLookup)(int area, int *count);
typedef int (*NightTerrainUpload)(void *context, const PsxNightVertex *vertices, int count);
typedef void *(*NightTerrainResize)(void *buffer, size_t bytes);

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
        for (int i = 1; i < count; ++i)
            if (vertices[i].position[1] > mesh->ceiling) mesh->ceiling = vertices[i].position[1];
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
