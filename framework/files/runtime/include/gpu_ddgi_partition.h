#ifndef PSXRECOMP_GPU_DDGI_PARTITION_H
#define PSXRECOMP_GPU_DDGI_PARTITION_H

#include "gpu_ddgi.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PSX_DDGI_NEARER(t, rank, best, best_rank) ((t) < (best) || ((t) == (best) && (best_rank) >= 0 && (rank) > (best_rank)))

typedef struct DdgiStaticOverride {
    float clut, rank;
} DdgiStaticOverride;

static inline int psx_ddgi_frame_rank(const GpuDdgiTriangle *triangle, int index) {
    return triangle->flags & GPU_DDGI_TRI_MOVING ? 0 : index + 1;
}

typedef struct DdgiStaticFaceKey {
    uint32_t vertex[3][4];
    uint32_t material;
} DdgiStaticFaceKey;

typedef struct DdgiStaticRoster {
    DdgiStaticFaceKey *keys;
    uint32_t *slots;
    uint8_t *unique;
    int faces, key_capacity, slot_capacity, mask;
} DdgiStaticRoster;

/* Position order finds coincident faces even if their winding, flags or texture differ. */
static inline int psx_ddgi_static_face_key(const GpuDdgiTriangle *triangle, DdgiStaticFaceKey *key) {
    uint32_t vertices[3][4];
    for (int corner = 0; corner < 3; ++corner) {
        for (int axis = 0; axis < 3; ++axis) {
            const float value = triangle->world[corner][axis];
            if (!isfinite(value)) return 0;
            const float normalized = value == 0.0f ? 0.0f : value;
            memcpy(&vertices[corner][axis], &normalized, sizeof normalized);
        }
        vertices[corner][3] = (uint32_t)triangle->uv[corner][0] | (uint32_t)triangle->uv[corner][1] << 8u;
    }
    int order[3] = {0, 1, 2};
    for (int corner = 1; corner < 3; ++corner)
        for (int left = corner; left > 0 && memcmp(vertices[order[left]], vertices[order[left - 1]], sizeof vertices[0]) < 0; --left) {
            const int swap = order[left];
            order[left] = order[left - 1];
            order[left - 1] = swap;
        }
    for (int corner = 0; corner < 3; ++corner)
        memcpy(key->vertex[corner], vertices[order[corner]], sizeof vertices[0]);
    /* A different first vertex can change rounded ray depth at a tie. */
    key->material = (uint32_t)triangle->texpage | (uint32_t)triangle->flags << 16u |
                    (uint32_t)order[0] << 24u | (uint32_t)order[1] << 26u;
    return 1;
}

static inline uint32_t psx_ddgi_static_face_hash(const DdgiStaticFaceKey *key) {
    uint32_t hash = 2166136261u;
    for (int corner = 0; corner < 3; ++corner)
        for (int word = 0; word < 3; ++word) hash = (hash ^ key->vertex[corner][word]) * 16777619u;
    hash ^= hash >> 16u;
    return hash;
}

static inline int psx_ddgi_static_same_geometry(const DdgiStaticFaceKey *a, const DdgiStaticFaceKey *b) {
    for (int corner = 0; corner < 3; ++corner)
        if (memcmp(a->vertex[corner], b->vertex[corner], 3 * sizeof(uint32_t))) return 0;
    return 1;
}

static inline int psx_ddgi_static_roster_begin(DdgiStaticRoster *roster, int faces) {
    roster->faces = 0;
    if (faces <= 0 || faces > GPU_DDGI_LEVEL_TRIS) return 0;
    int slots = 2;
    while (slots < faces * 2) slots *= 2;
    if (faces > roster->key_capacity) {
        DdgiStaticFaceKey *keys = (DdgiStaticFaceKey *)realloc(roster->keys, (size_t)faces * sizeof *keys);
        if (!keys) return 0;
        roster->keys = keys;
        uint8_t *unique = (uint8_t *)realloc(roster->unique, (size_t)faces);
        if (!unique) return 0;
        roster->unique = unique;
        roster->key_capacity = faces;
    }
    if (slots > roster->slot_capacity) {
        uint32_t *table = (uint32_t *)realloc(roster->slots, (size_t)slots * sizeof *table);
        if (!table) return 0;
        roster->slots = table;
        roster->slot_capacity = slots;
    }
    memset(roster->slots, 0, (size_t)slots * sizeof *roster->slots);
    memset(roster->unique, 0, (size_t)faces);
    roster->mask = slots - 1;
    roster->faces = faces;
    return 1;
}

static inline void psx_ddgi_static_roster_add(DdgiStaticRoster *roster, int face, const GpuDdgiTriangle *triangle) {
    DdgiStaticFaceKey key;
    if (face < 0 || face >= roster->faces || !psx_ddgi_static_face_key(triangle, &key)) return;
    int slot = (int)(psx_ddgi_static_face_hash(&key) & (uint32_t)roster->mask);
    while (roster->slots[slot]) {
        const uint32_t old = roster->slots[slot] - 1u;
        if (psx_ddgi_static_same_geometry(&roster->keys[old], &key)) {
            roster->unique[old] = 0;
            return;
        }
        slot = (slot + 1) & roster->mask;
    }
    roster->keys[face] = key;
    roster->unique[face] = (triangle->flags & 1u) && !(triangle->flags & GPU_DDGI_TRI_MOVING);
    roster->slots[slot] = (uint32_t)face + 1u;
}

static inline int psx_ddgi_static_roster_find(const DdgiStaticRoster *roster, const GpuDdgiTriangle *triangle) {
    DdgiStaticFaceKey key;
    if (!roster->faces || !(triangle->flags & 1u) || (triangle->flags & GPU_DDGI_TRI_MOVING) ||
        !psx_ddgi_static_face_key(triangle, &key)) return -1;
    int slot = (int)(psx_ddgi_static_face_hash(&key) & (uint32_t)roster->mask);
    while (roster->slots[slot]) {
        const uint32_t face = roster->slots[slot] - 1u;
        if (psx_ddgi_static_same_geometry(&roster->keys[face], &key))
            return roster->unique[face] && !memcmp(&roster->keys[face], &key, sizeof key) ? (int)face : -1;
        slot = (slot + 1) & roster->mask;
    }
    return -1;
}

static inline void psx_ddgi_static_roster_free(DdgiStaticRoster *roster) {
    free(roster->keys);
    free(roster->slots);
    free(roster->unique);
    memset(roster, 0, sizeof *roster);
}

/* A positive override carries the displayed palette and packet order, independent of either tree's layout. */
static inline int psx_ddgi_partition_frame(const DdgiStaticRoster *roster, const GpuDdgiTriangle *input, int count,
                                           GpuDdgiTriangle *remaining, int *matches, uint16_t *ranks,
                                           DdgiStaticOverride *overrides, int *mapped) {
    memset(overrides, 0, (size_t)roster->faces * sizeof *overrides);
    *mapped = 0;
    for (int i = 0; i < count; ++i) {
        const int face = psx_ddgi_static_roster_find(roster, &input[i]);
        matches[i] = face;
        if (face < 0) continue;
        ++*mapped;
        const float clut = (float)input[i].clut + 1.0f;
        if (overrides[face].clut == 0.0f || overrides[face].clut == clut) {
            overrides[face].clut = clut;
            overrides[face].rank = (float)psx_ddgi_frame_rank(&input[i], i);
        } else {
            overrides[face].clut = -1.0f;
            overrides[face].rank = 0.0f;
        }
    }
    int kept = 0;
    for (int i = 0; i < count; ++i) if (matches[i] < 0 || overrides[matches[i]].clut <= 0.0f) {
        if (remaining) {
            ranks[kept] = (uint16_t)psx_ddgi_frame_rank(&input[i], i);
            remaining[kept] = input[i];
        }
        ++kept;
    }
    return kept;
}

#endif
