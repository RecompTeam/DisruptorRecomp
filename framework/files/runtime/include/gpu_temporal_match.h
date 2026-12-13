#ifndef PSXRECOMP_GPU_TEMPORAL_MATCH_H
#define PSXRECOMP_GPU_TEMPORAL_MATCH_H

/* Conservative correspondence for retained, ordered render triangles. A material key must describe the complete ordered
 * UV/material topology. Ambiguous, discontinuous or dense geometry stays current. Coordinates are native display pixels.
 * q is the per-polygon reciprocal-depth attribute (three zeros: affine), depth is GTE camera depth (zero: unknown). */
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "gpu_temporal_sprite.h"

enum { GPU_TEMPORAL_SPRITE_ACTOR_BASE = 2 };

typedef struct GpuTemporalTriangle {
    uint64_t material;
    float x[3], y[3], q[3];
    int world;
    float depth[3];
    /* The GTE input vertex of each corner when `modelled`: one point of the level gives one value up to a per-frame shift. */
    int16_t model[3][3];
    uint16_t sprite_height; /* Sampled rows of the actor picture, before pose and camera transforms. */
    int modelled;
    int sprite; /* a CPU-projected billboard: one depth, no model */
    /* Nonzero: x and y are numerators over this weight. Zero: a plain screen position. */
    float w[3];
    uint32_t near_shared; /* on a from triangle: signed-w corners also owned by the ordinary mesh */
    uint64_t model_material;
    uint64_t world_anchor; /* exact first world corner from the source packet's pose */
    uint64_t model_shape; /* immutable ordered shape of this captured triangle */
    uint32_t effect_cell, effect_next;
} GpuTemporalTriangle;

static inline void gpu_temporal_effect_cells(GpuTemporalTriangle *face, const float *vertex, float animation) {
    if (animation > -1048577.f) return;
    const unsigned cell = (unsigned)vertex[8] / 64u | ((unsigned)vertex[14] & 255u) << 4 |
                          ((unsigned)vertex[15] & 255u) << 12;
    face->effect_cell = cell + 1u;
    face->effect_next = (((unsigned)-animation - 1u) & 0xfffffu) + 1u;
}

static inline void gpu_temporal_bounds(const GpuTemporalTriangle *face,float box[4]) {
    for (int k=0;k<3;++k) {
        const float w=face->w[k]!=0.0f ? face->w[k] : 1.0f, x=face->x[k]/w, y=face->y[k]/w;
        if (!k || x<box[0]) box[0]=x;
        if (!k || x>box[1]) box[1]=x;
        if (!k || y<box[2]) box[2]=y;
        if (!k || y>box[3]) box[3]=y;
    }
}
static inline int gpu_temporal_same_actor(const GpuTemporalTriangle *before, const GpuTemporalTriangle *now) {
    const int previous = before->sprite & ~GPU_TEMPORAL_SPRITE_KEEP_ART;
    const int current = now->sprite & ~GPU_TEMPORAL_SPRITE_KEEP_ART;
    return previous == current || (previous < GPU_TEMPORAL_SPRITE_ACTOR_BASE && current < GPU_TEMPORAL_SPRITE_ACTOR_BASE);
}

/* Overlapping actors cannot stand in for the next picture of a departing flash. */
static inline int gpu_temporal_sprite_replaced(const GpuTemporalTriangle *triangles, int count, const GpuTemporalTriangle *to) {
    float gone[4]={0}, now[4]={0};
    gpu_temporal_bounds(to,gone);
    for (int i=0;i<count;++i) {
        if (!triangles[i].sprite || !gpu_temporal_same_actor(to,&triangles[i])) continue;
        if (to->effect_cell && triangles[i].effect_cell != to->effect_cell &&
            triangles[i].effect_cell != to->effect_next) continue;
        gpu_temporal_bounds(&triangles[i],now);
        if (now[0]<gone[1] && gone[0]<now[1] && now[2]<gone[3] && gone[2]<now[3]) return 1;
    }
    return 0;
}

#define GPU_TEMPORAL_MAX_TRIANGLES 16384 /* a dense corridor filled 8558 at a 1.25x draw distance: at 8192 most frames fell back */
#define GPU_TEMPORAL_MAX_PROBES 256
#define GPU_TEMPORAL_MAX_MOTION 32.0
#define GPU_TEMPORAL_MIN_AREA 0.5

static inline uint64_t gpu_temporal_material_hash(uint64_t hash, const void *data, size_t size) {
    const unsigned char *bytes = (const unsigned char *)data;
    size_t index = 0;
    for (; index + sizeof(uint32_t) <= size; index += sizeof(uint32_t)) {
        uint32_t word;
        memcpy(&word, bytes + index, sizeof word);
        hash = (hash ^ word) * UINT64_C(1099511628211);
    }
    for (; index < size; ++index) hash = (hash ^ bytes[index]) * UINT64_C(1099511628211);
    return hash;
}

/* Detail fog is tagged on the room's mesh before its moving objects are drawn. */
static inline int gpu_temporal_static_fog(uint32_t raw) {
    return (raw & 0x200002u) == 0x200000u;
}

static inline uint32_t gpu_temporal_material_raw(uint32_t raw) {
    return gpu_temporal_static_fog(raw) ? raw & ~(511u << 2) : raw;
}

/* Animated liquid changes atlas cells while the triangle stays at the same world coordinates. */
static inline uint64_t gpu_temporal_flow_material(uint64_t hash, float palette, const float xy[6]) {
    const uint32_t key = 0x464c4f57u;
    hash = gpu_temporal_material_hash(hash,&key,sizeof key);
    hash = gpu_temporal_material_hash(hash,&palette,sizeof palette);
    return gpu_temporal_material_hash(hash,xy,6*sizeof(float));
}

static inline uint64_t gpu_temporal_texture_state(uint64_t hash, const float *vertex, uint32_t raw) {
    hash = gpu_temporal_material_hash(hash, vertex + 8, 5 * sizeof(float));
    hash = gpu_temporal_material_hash(hash, &raw, sizeof raw);
    return gpu_temporal_material_hash(hash, vertex + 14, 5 * sizeof(float));
}

static inline uint64_t gpu_temporal_textured_material(uint64_t hash, const float *first, size_t stride,
                                                      uint64_t *model_material) {
    const float *second = first + stride, *third = second + stride;
    const uint32_t packed[3] = {(uint32_t)first[13], (uint32_t)second[13], (uint32_t)third[13]};
    const uint32_t raw[3] = {gpu_temporal_material_raw(packed[0]), gpu_temporal_material_raw(packed[1]),
                             gpu_temporal_material_raw(packed[2])};
    const int shared = raw[0] == raw[1] && raw[0] == raw[2] &&
                       memcmp(first + 8, second + 8, 5 * sizeof(float)) == 0 &&
                       memcmp(first + 8, third + 8, 5 * sizeof(float)) == 0 &&
                       memcmp(first + 14, second + 14, 5 * sizeof(float)) == 0 &&
                       memcmp(first + 14, third + 14, 5 * sizeof(float)) == 0;
    const uint32_t states = shared ? 1u : 3u;
    if (shared) {
        hash = gpu_temporal_material_hash(hash, first + 2, 2 * sizeof(float));
        hash = gpu_temporal_material_hash(hash, second + 2, 2 * sizeof(float));
        hash = gpu_temporal_material_hash(hash, third + 2, 2 * sizeof(float));
        hash = gpu_temporal_texture_state(hash, first, raw[0]);
    } else {
        const float *vertices[3] = {first, second, third};
        for (int corner = 0; corner < 3; ++corner) {
            hash = gpu_temporal_material_hash(hash, vertices[corner] + 2, 2 * sizeof(float));
            hash = gpu_temporal_texture_state(hash, vertices[corner], raw[corner]);
        }
    }
    hash = gpu_temporal_material_hash(hash, &states, sizeof states);
    if (model_material)
        *model_material = gpu_temporal_static_fog(packed[0]) && gpu_temporal_static_fog(packed[1]) &&
                          gpu_temporal_static_fog(packed[2]) ? hash : 0;
    const uint32_t fog[3] = {packed[0] ^ raw[0], packed[1] ^ raw[1], packed[2] ^ raw[2]};
    return (fog[0] | fog[1] | fog[2]) ? gpu_temporal_material_hash(hash, fog, sizeof fog) : hash;
}

typedef struct GpuTemporalIndex {
    const GpuTemporalTriangle *triangles;
    int *heads, *next, *cell_x, *cell_y;
    double *area;
    unsigned mask;
} GpuTemporalIndex;

typedef struct GpuTemporalBuffer {
    void *data;
    size_t capacity;
} GpuTemporalBuffer;

static inline void *gpu_temporal_reserve(GpuTemporalBuffer *buffer, size_t bytes) {
    if (bytes > buffer->capacity) {
        size_t capacity = buffer->capacity + buffer->capacity / 2;
        if (capacity < bytes) capacity = bytes;
        void *grown = realloc(buffer->data, capacity);
        if (!grown) return NULL;
        buffer->data = grown;
        buffer->capacity = capacity;
    }
    return buffer->data;
}

/* Invalidate count before its triangle storage is filled with a different scene. */
typedef struct GpuTemporalCachedIndex {
    GpuTemporalIndex index;
    GpuTemporalBuffer storage;
    int count;
} GpuTemporalCachedIndex;

static inline int gpu_temporal_finite(float value) {
    return value == value && value >= -FLT_MAX && value <= FLT_MAX;
}

static inline double gpu_temporal_cross(double ax, double ay,
                                         double bx, double by) {
    return ax * by - ay * bx;
}

static inline double gpu_temporal_area(const GpuTemporalTriangle *triangle) {
    return gpu_temporal_cross(
        (double)triangle->x[1] - triangle->x[0],
        (double)triangle->y[1] - triangle->y[0],
        (double)triangle->x[2] - triangle->x[0],
        (double)triangle->y[2] - triangle->y[0]);
}

static inline int gpu_temporal_valid_area(const GpuTemporalTriangle *triangle,
                                          int *cell_x, int *cell_y, double *area_out) {
    double cx, cy, area;
    int positive_depths = 0;
    if (!triangle || !triangle->world) return 0;
    for (int vertex = 0; vertex < 3; ++vertex) {
        if (!gpu_temporal_finite(triangle->x[vertex]) ||
            !gpu_temporal_finite(triangle->y[vertex]) ||
            !gpu_temporal_finite(triangle->q[vertex]) ||
            triangle->q[vertex] < 0.0f) return 0;
        positive_depths += triangle->q[vertex] > 0.0f;
    }
    if (positive_depths != 0 && positive_depths != 3) return 0;
    area = gpu_temporal_area(triangle);
    if (fabs(area) < GPU_TEMPORAL_MIN_AREA) return 0;
    cx = floor(((double)triangle->x[0] + triangle->x[1] + triangle->x[2]) /
               (3.0 * GPU_TEMPORAL_MAX_MOTION));
    cy = floor(((double)triangle->y[0] + triangle->y[1] + triangle->y[2]) /
               (3.0 * GPU_TEMPORAL_MAX_MOTION));
    if (cx < (double)INT_MIN + 1.0 || cx > (double)INT_MAX - 1.0 ||
        cy < (double)INT_MIN + 1.0 || cy > (double)INT_MAX - 1.0) return 0;
    if (cell_x) *cell_x = (int)cx;
    if (cell_y) *cell_y = (int)cy;
    if (area_out) *area_out = area;
    return 1;
}

static inline int gpu_temporal_valid(const GpuTemporalTriangle *triangle, int *cell_x, int *cell_y) {
    return gpu_temporal_valid_area(triangle, cell_x, cell_y, NULL);
}

static inline unsigned gpu_temporal_hash(uint64_t material, int x, int y,
                                          unsigned mask) {
    uint64_t hash = material ^ ((uint64_t)(uint32_t)x << 32) ^ (uint32_t)y;
    hash ^= hash >> 30;
    hash *= UINT64_C(0xbf58476d1ce4e5b9);
    hash ^= hash >> 27;
    hash *= UINT64_C(0x94d049bb133111eb);
    hash ^= hash >> 31;
    return (unsigned)hash & mask;
}

static inline int gpu_temporal_compatible_pose_area(const GpuTemporalTriangle *a,
                                                    const GpuTemporalTriangle *b,
                                                    int allow_area_change, double area_a, double area_b) {
    double ex, ey, fx, fy, dex, dey, dfx, dfy, linear, quadratic;
    if (a->material != b->material || !gpu_temporal_same_actor(a,b)) return 0;
    if ((area_a < 0.0) != (area_b < 0.0)) return 0;
    if (!allow_area_change) {
        const double ratio = fabs(area_b / area_a);
        if (ratio < 0.5 || ratio > 2.0) return 0;
    }
    for (int vertex = 0; vertex < 3; ++vertex) {
        const double dx = (double)a->x[vertex] - b->x[vertex];
        const double dy = (double)a->y[vertex] - b->y[vertex];
        if (dx * dx + dy * dy >
            GPU_TEMPORAL_MAX_MOTION * GPU_TEMPORAL_MAX_MOTION) return 0;
        if ((a->q[vertex] == 0.0f) != (b->q[vertex] == 0.0f)) return 0;
        if (a->q[vertex] > 0.0f) {
            const double depth_ratio = (double)b->q[vertex] / a->q[vertex];
            if (depth_ratio < 0.5 || depth_ratio > 2.0) return 0;
        }
    }

    /* Equal winding permits a collapsing halfway triangle (180-degree rotation): check the quadratic area minimum over the interval. */
    ex = (double)a->x[1] - a->x[0];
    ey = (double)a->y[1] - a->y[0];
    fx = (double)a->x[2] - a->x[0];
    fy = (double)a->y[2] - a->y[0];
    dex = ((double)b->x[1] - b->x[0]) - ex;
    dey = ((double)b->y[1] - b->y[0]) - ey;
    dfx = ((double)b->x[2] - b->x[0]) - fx;
    dfy = ((double)b->y[2] - b->y[0]) - fy;
    linear = gpu_temporal_cross(dex, dey, fx, fy) +
             gpu_temporal_cross(ex, ey, dfx, dfy);
    quadratic = gpu_temporal_cross(dex, dey, dfx, dfy);
    if (quadratic != 0.0) {
        const double t = -linear / (2.0 * quadratic);
        if (t > 0.0 && t < 1.0) {
            const double middle_area = area_a + t * (linear + t * quadratic);
            if ((middle_area < 0.0) != (area_a < 0.0) ||
                fabs(middle_area) < GPU_TEMPORAL_MIN_AREA) return 0;
        }
    }
    return 1;
}

static inline int gpu_temporal_compatible_pose(const GpuTemporalTriangle *a,
                                               const GpuTemporalTriangle *b, int allow_area_change) {
    return a->material == b->material && gpu_temporal_compatible_pose_area(a,b,allow_area_change,
                                                                          gpu_temporal_area(a),gpu_temporal_area(b));
}

static inline int gpu_temporal_compatible(const GpuTemporalTriangle *a,
                                           const GpuTemporalTriangle *b) {
    return gpu_temporal_compatible_pose(a, b, 0);
}

static inline void gpu_temporal_index_build(GpuTemporalIndex *index, int count) {
    for (unsigned bucket = 0; bucket <= index->mask; ++bucket)
        index->heads[bucket] = -1;
    for (int triangle = 0; triangle < count; ++triangle) {
        unsigned bucket;
        if (!gpu_temporal_valid_area(&index->triangles[triangle],
                                 &index->cell_x[triangle],
                                 &index->cell_y[triangle], &index->area[triangle])) {
            index->cell_x[triangle] = INT_MIN;
            continue;
        }
        bucket = gpu_temporal_hash(index->triangles[triangle].material,
                                    index->cell_x[triangle],
                                    index->cell_y[triangle], index->mask);
        index->next[triangle] = index->heads[bucket];
        index->heads[bucket] = triangle;
    }
}

/* Find exactly one candidate. A probe limit fails closed on pathological collisions. */
static inline int gpu_temporal_unique(const GpuTemporalIndex *index,
                                       const GpuTemporalIndex *origin, int origin_index) {
    const int cell_x = origin->cell_x[origin_index];
    int match = -1, probes = 0;
    if (cell_x == INT_MIN) return -1;
    const int cell_y = origin->cell_y[origin_index];
    const GpuTemporalTriangle *triangle = &origin->triangles[origin_index];
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const int x = cell_x + dx, y = cell_y + dy;
            const unsigned bucket = gpu_temporal_hash(
                triangle->material, x, y, index->mask);
            for (int candidate = index->heads[bucket]; candidate >= 0;
                 candidate = index->next[candidate]) {
                if (++probes > GPU_TEMPORAL_MAX_PROBES) return -1;
                if (index->cell_x[candidate] != x ||
                    index->cell_y[candidate] != y ||
                    !gpu_temporal_compatible_pose_area(triangle,&index->triangles[candidate],0,
                                                        origin->area[origin_index],index->area[candidate]))
                    continue;
                if (match >= 0) return -1;
                match = candidate;
            }
        }
    }
    return match;
}

static inline const GpuTemporalIndex *gpu_temporal_scene_index(GpuTemporalCachedIndex *cache,
        const GpuTemporalTriangle *faces, int count, unsigned buckets) {
    GpuTemporalIndex *index = &cache->index;
    if (index->triangles == faces && cache->count == count && index->mask == buckets - 1) return index;
    const size_t int_bytes=(buckets + 3u * (size_t)count) * sizeof(int);
    const size_t area_offset=(int_bytes+sizeof(double)-1u)&~(sizeof(double)-1u);
    int *data = (int *)gpu_temporal_reserve(&cache->storage, area_offset+(size_t)count*sizeof(double));
    if (!data) return NULL;
    index->triangles = faces;
    cache->count = count;
    index->mask = buckets - 1;
    index->heads = data;
    index->next = data + buckets;
    index->cell_x = index->next + count;
    index->cell_y = index->cell_x + count;
    index->area = (double *)((char *)data+area_offset);
    gpu_temporal_index_build(index, count);
    return index;
}

/* Every output begins as -1. A match must be unique in both directions, draw order never breaks ties. A strict per-query
 * probe cap bounds the work. */
static inline unsigned gpu_temporal_match_buckets(int prev_n, int curr_n) {
    unsigned buckets=1;
    while(buckets<(unsigned)(prev_n>curr_n?prev_n:curr_n)*2u)buckets<<=1;
    return buckets;
}

static inline void gpu_temporal_match_cached_from_source(const GpuTemporalTriangle *prev,
                                       int prev_n,
                                       const GpuTemporalTriangle *curr,
                                       int curr_n, int *matches,
                                       GpuTemporalCachedIndex *prev_cache, GpuTemporalCachedIndex *curr_cache,
                                       GpuTemporalBuffer *reverse_buffer, int have_source) {
    if (!matches || curr_n <= 0) return;
    if (!have_source) for (int triangle = 0; triangle < curr_n; ++triangle) matches[triangle] = -1;
    if (!prev || !curr || prev_n <= 0 ||
        prev_n > GPU_TEMPORAL_MAX_TRIANGLES ||
        curr_n > GPU_TEMPORAL_MAX_TRIANGLES) return;
    const unsigned buckets=gpu_temporal_match_buckets(prev_n,curr_n);
    const GpuTemporalIndex *previous = gpu_temporal_scene_index(prev_cache, prev, prev_n, buckets);
    const GpuTemporalIndex *current = gpu_temporal_scene_index(curr_cache, curr, curr_n, buckets);
    int *reverse = (int *)gpu_temporal_reserve(reverse_buffer, (size_t)prev_n * sizeof(int));
    if (!previous || !current || !reverse) return;
    for (int triangle = 0; triangle < prev_n; ++triangle) reverse[triangle] = -2;
    if (have_source) for (int triangle = 0; triangle < curr_n; ++triangle)
        if (matches[triangle] >= 0 && matches[triangle] < prev_n) reverse[matches[triangle]] = triangle;
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        if (have_source && matches[triangle] >= 0) continue;
        const int candidate = gpu_temporal_unique(previous, current, triangle);
        if (candidate < 0) continue;
        if (reverse[candidate] == -2)
            reverse[candidate] = gpu_temporal_unique(current, previous, candidate);
        if (reverse[candidate] == triangle) matches[triangle] = candidate;
    }
}

static inline void gpu_temporal_match_cached(const GpuTemporalTriangle *prev, int prev_n,
                                             const GpuTemporalTriangle *curr, int curr_n, int *matches,
                                             GpuTemporalCachedIndex *prev_cache, GpuTemporalCachedIndex *curr_cache,
                                             GpuTemporalBuffer *reverse_buffer) {
    gpu_temporal_match_cached_from_source(prev, prev_n, curr, curr_n, matches, prev_cache, curr_cache, reverse_buffer, 0);
}

static inline void gpu_temporal_match(const GpuTemporalTriangle *prev, int prev_n, const GpuTemporalTriangle *curr,
                                      int curr_n, int *matches) {
    GpuTemporalCachedIndex previous = {0}, current = {0};
    GpuTemporalBuffer reverse = {0};
    gpu_temporal_match_cached(prev, prev_n, curr, curr_n, matches, &previous, &current, &reverse);
    free(reverse.data);
    free(current.storage.data);
    free(previous.storage.data);
}

/* Interpolate only a pair accepted by gpu_temporal_match. XY is projected-space motion, q stays reciprocal depth, never
 * camera Z. UV/material data stays current. */
static inline void gpu_temporal_lerp(const GpuTemporalTriangle *prev,
                                      const GpuTemporalTriangle *curr,
                                      float alpha,
                                      GpuTemporalTriangle *out) {
    GpuTemporalTriangle result;
    if (!out) return;
    if (!curr) { if (prev) *out = *prev; return; }
    if (!prev || !gpu_temporal_finite(alpha) || alpha >= 1.0f) {
        if (curr->w[0] == 0.0f && curr->w[1] == 0.0f && curr->w[2] == 0.0f) { *out = *curr; return; }
        if (!prev) prev = curr;
        alpha = 1.0f;
    }
    if (alpha <= 0.0f) {
        if (prev->w[0] == 0.0f && prev->w[1] == 0.0f && prev->w[2] == 0.0f) { *out = *prev; return; }
        alpha = 0.0f;
    }
    result = *curr;
    for (int vertex = 0; vertex < 3; ++vertex) {
        if (prev->w[vertex] != 0.0f || curr->w[vertex] != 0.0f) {
            /* Moves along its projection's line, so collinear corners stay collinear. The weight is kept, at or below 0 the corner is not in front yet. */
            const double before = prev->w[vertex] != 0.0f ? prev->w[vertex] : 1.0;
            const double after = curr->w[vertex] != 0.0f ? curr->w[vertex] : 1.0;
            const double weight = before + (after - before) * alpha;
            const double scale = weight > 1e-6 ? 1.0 / weight : 0.0;
            result.x[vertex] = (float)(((double)prev->x[vertex] +
                ((double)curr->x[vertex] - prev->x[vertex]) * alpha) * scale);
            result.y[vertex] = (float)(((double)prev->y[vertex] +
                ((double)curr->y[vertex] - prev->y[vertex]) * alpha) * scale);
            result.w[vertex] = (float)weight != 0.0f ? (float)weight : -1e-30f; /* 0 would read as a corner without a weight */
            result.q[vertex] = (float)((double)prev->q[vertex] +
                ((double)curr->q[vertex] - prev->q[vertex]) * alpha);
            continue;
        }
        result.x[vertex] = (float)((double)prev->x[vertex] +
            ((double)curr->x[vertex] - prev->x[vertex]) * alpha);
        result.y[vertex] = (float)((double)prev->y[vertex] +
            ((double)curr->y[vertex] - prev->y[vertex]) * alpha);
        result.q[vertex] = (float)((double)prev->q[vertex] +
            ((double)curr->q[vertex] - prev->q[vertex]) * alpha);
    }
    *out = result;
}

/* The depth of a corner gpu_temporal_lerp placed: a weight is the corner's depth there over its depth at an unweighted end. */
static inline float gpu_temporal_lerp_depth(const GpuTemporalTriangle *curr,
                                            const GpuTemporalTriangle *lerped, int vertex) {
    const float after = curr->w[vertex] != 0.0f ? curr->w[vertex] : 1.0f;
    const float here = lerped->w[vertex] != 0.0f ? lerped->w[vertex] : 1.0f;
    return here > 0.0f ? curr->depth[vertex] * here / after : curr->depth[vertex];
}

#endif /* PSXRECOMP_GPU_TEMPORAL_MATCH_H */
