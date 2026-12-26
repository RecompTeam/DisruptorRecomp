#ifndef PSXRECOMP_GPU_TEMPORAL_MESH_H
#define PSXRECOMP_GPU_TEMPORAL_MESH_H

#include "gpu_temporal_match.h"
#include "gpu_temporal_sprite.h"
#include "gte_pose.h"
#include <string.h>

/* A supplemental command can follow the screen overlay without extending the ordinary world's draw order. */
static inline int gpu_temporal_last_ordinary_world(const GpuTemporalTriangle *triangles, int first, int count,
                                                    int supplemental) {
    if (supplemental) return -1;
    for (int index = first + count - 1; index >= first; --index)
        if (triangles[index].world) return index;
    return -1;
}

#if !defined(GPU_TEMPORAL_CAMERA_SCALAR) && (defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64))
#define GPU_TEMPORAL_CAMERA_SSE2 1
#include <emmintrin.h>
#else
#define GPU_TEMPORAL_CAMERA_SSE2 0
#endif

/* Welds need exact current XY and GTE depth, or a complete oppositely traversed shared edge. Texture q is never a key. */
typedef struct GpuTemporalMeshStats {
    int seeded_vertices;
    int shared_vertices;
    int propagated_vertices;
    int conflicting_vertices;
    int held_vertices;
    int anchored_junctions;
    int camera_samples;
    int camera_inliers;
    int reprojected_vertices;
    int departed_faces;
    int welded_corners;
    int twin_faces;
    int camera_pose;
} GpuTemporalMeshStats;

#define GPU_TEMPORAL_MESH_VOTE_EPSILON (1.0 / 64.0)

/* A group holds at most three corners per triangle. Zero denotes an empty one-based corner slot. */
#if GPU_TEMPORAL_MAX_TRIANGLES * 3 > UINT16_MAX || GPU_TEMPORAL_MAX_TRIANGLES > INT16_MAX
#error Temporal mesh indices need wider storage
#endif

typedef struct GpuTemporalMeshNodes {
    double *min_dx, *max_dx, *min_dy, *max_dy;
    double *nx, *ny, *weight;
    double *dx, *dy;
    int *parent, *first, *next, *pending_next, *link;
    float *depth;
    uint16_t *size, *votes, *statics;
    uint8_t *conflict, *held, *pending, *camera, *near_anchor;
    size_t clear_bytes;
} GpuTemporalMeshNodes;

/* Keep the doubles first so odd corner counts need no alignment padding. */
static inline int gpu_temporal_mesh_reserve_nodes(GpuTemporalBuffer *storage, GpuTemporalMeshNodes *nodes, int count) {
    if (count <= 0 || count > GPU_TEMPORAL_MAX_TRIANGLES * 3) return 0;
    const size_t clear_bytes = (size_t)count * (2 * sizeof(double) + 5 * sizeof(int) + sizeof(float) +
                                                 3 * sizeof(uint16_t) + 5 * sizeof(uint8_t));
    const size_t bytes = (size_t)count * 7 * sizeof(double) + clear_bytes;
    /* This is the largest mesh allocation. Keep its existing exact growth policy. */
    if (bytes > storage->capacity) {
        void *grown = realloc(storage->data, bytes);
        if (!grown) return 0;
        storage->data = grown;
        storage->capacity = bytes;
    }

    /* The first vote writes all four bounds. Only projected corners read homogeneous coordinates. */
    nodes->min_dx = (double *)storage->data;
    nodes->max_dx = nodes->min_dx + count;
    nodes->min_dy = nodes->max_dx + count;
    nodes->max_dy = nodes->min_dy + count;
    nodes->nx = nodes->max_dy + count;
    nodes->ny = nodes->nx + count;
    nodes->weight = nodes->ny + count;

    nodes->dx = nodes->weight + count;
    nodes->dy = nodes->dx + count;
    nodes->parent = (int *)(nodes->dy + count);
    nodes->first = nodes->parent + count;
    nodes->next = nodes->first + count;
    nodes->pending_next = nodes->next + count;
    nodes->link = nodes->pending_next + count;
    nodes->depth = (float *)(nodes->link + count);
    nodes->size = (uint16_t *)(nodes->depth + count);
    nodes->votes = nodes->size + count;
    nodes->statics = nodes->votes + count;
    nodes->conflict = (uint8_t *)(nodes->statics + count);
    nodes->held = nodes->conflict + count;
    nodes->pending = nodes->held + count;
    nodes->camera = nodes->pending + count;
    nodes->near_anchor = nodes->camera + count;
    nodes->clear_bytes = clear_bytes;
    return 1;
}

struct GpuTemporalCameraJob;
typedef struct GpuTemporalMeshWorkspace {
    void (*dispatch_camera)(struct GpuTemporalCameraJob *job);
    void (*join_camera)(void);
    GpuTemporalBuffer nodes;
    GpuTemporalBuffer arrays, pair_tables, reverse_index, world_pairs, source_matches;
    GpuTemporalBuffer camera_samples, face_tables[2], corner_table, point_groups;
    GpuTemporalBuffer sprite_cards, sprite_candidates;
} GpuTemporalMeshWorkspace;

static inline void gpu_temporal_mesh_workspace_release(GpuTemporalMeshWorkspace *work) {
    free(work->nodes.data);
    free(work->arrays.data);
    free(work->pair_tables.data);
    free(work->reverse_index.data);
    free(work->world_pairs.data);
    free(work->source_matches.data);
    free(work->camera_samples.data);
    free(work->face_tables[0].data);
    free(work->face_tables[1].data);
    free(work->corner_table.data);
    free(work->point_groups.data);
    free(work->sprite_cards.data);
    free(work->sprite_candidates.data);
    memset(work, 0, sizeof(*work));
}

/* Rigid camera motion maps a current corner to its previous screen position by a ratio of linear forms in (x, y, 1, 1/depth). */
#define GPU_TEMPORAL_CAMERA_TERMS 11
#define GPU_TEMPORAL_CAMERA_MIN_INLIERS 24
#define GPU_TEMPORAL_CAMERA_TOLERANCE 0.75 /* px; matched motion this close to the model is static world */
#define GPU_TEMPORAL_CAMERA_MIN_DENOMINATOR 0.25

/* Refuse a turn whose source viewport reaches the unstable part of the previous camera's projection. */
static inline int gpu_temporal_yaw_interval_safe(double before, double after, double width, double focal) {
    if (!isfinite(before) || !isfinite(after) || !isfinite(width) || !isfinite(focal) || width <= 0.0 || focal <= 0.0)
        return 0;
    const double units = fabs(remainder(after - before, 256.0));
    if (units == 0.0) return 1;
    if (units >= 64.0) return 0;
    const double angle = units * (6.28318530717958647692 / 256.0);
    const double centre = cos(angle);
    return centre - sin(angle) * (width / (2.0 * focal)) > GPU_TEMPORAL_CAMERA_MIN_DENOMINATOR * centre;
}

/* For either direction the worst corner weight over [1/4,3/4] is at the farthest sampled phase. */
static inline int gpu_temporal_yaw_quarters_safe(double before, double after, double width, double focal) {
    if (!isfinite(before) || !isfinite(after) || !isfinite(width) || !isfinite(focal) || width <= 0.0 || focal <= 0.0)
        return 0;
    const double units = fabs(remainder(after - before, 256.0));
    if (!(units < 64.0)) return 0;
    const double angle = units * (6.28318530717958647692 / 256.0);
    const double edge = cos(angle) - sin(angle) * (width / (2.0 * focal));
    return 0.25 + 0.75 * edge > 0.1;
}

typedef struct GpuTemporalCamera {
    double m[GPU_TEMPORAL_CAMERA_TERMS];
    int samples, inliers;
    int shift[3]; /* camera step in level units, see gpu_temporal_mesh_pairs */
    double scale; /* previous depth / current depth = denominator * scale */
    int stationary, pose_exact, pose_seed;
} GpuTemporalCamera;

typedef struct GpuTemporalViewPose {
    GteCameraPose pose;
    double centre_x, centre_y, focal_x, focal_y, sine, cosine;
    int full_yaw;
} GpuTemporalViewPose;

static inline int gpu_temporal_inverse3(const double a[3][3], double inverse[3][3]) {
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                       a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!(fabs(det) > 1e-9)) return 0;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            const int r0 = (j + 1) % 3, r1 = (j + 2) % 3, c0 = (i + 1) % 3, c1 = (i + 2) % 3;
            inverse[i][j] = (a[r0][c0] * a[r1][c1] - a[r0][c1] * a[r1][c0]) / det;
        }
    return 1;
}

static inline int gpu_temporal_view_matrix(const GpuTemporalViewPose *view, double rotation[3][3], double translation[3]) {
    if (!view || !view->pose.sequence || !view->full_yaw || view->pose.squash_num <= 0 || view->pose.squash_den <= 0 ||
        view->focal_x <= 1.0 || view->focal_y <= 1.0 || !isfinite(view->centre_x + view->centre_y + view->focal_x + view->focal_y) ||
        fabs(view->sine * view->sine + view->cosine * view->cosine - 1.0) > 0.001 ||
        fabs((double)view->pose.focal * view->pose.squash_num / view->pose.squash_den - view->focal_x) > 0.1 ||
        fabs((double)view->pose.focal - view->focal_y) > 0.1 ||
        fabs((double)view->pose.centre_y16 / 65536.0 - view->centre_y) > 0.1) return 0;
    const int16_t *r = view->pose.rotation;
    const int32_t *t = view->pose.translation;
    for (int column = 0; column < 3; ++column) {
        rotation[0][column] = (view->cosine * r[column] + view->sine * r[6 + column]) / 4096.0;
        rotation[1][column] = r[3 + column] / 4096.0;
        rotation[2][column] = (view->cosine * r[6 + column] - view->sine * r[column]) / 4096.0;
    }
    translation[0] = view->cosine * t[0] + view->sine * t[2];
    translation[1] = t[1];
    translation[2] = view->cosine * t[2] - view->sine * t[0];
    return 1;
}

/* The exact model twins give the translation between the two GTE input coordinate systems. */
static inline int gpu_temporal_camera_from_views(const GpuTemporalViewPose *before, const GpuTemporalViewPose *now,
                                                  const int shift[3], GpuTemporalCamera *camera) {
    double previous[3][3], current[3][3], inverse[3][3], old_translation[3], new_translation[3];
    double relative[3][3], coefficients[3][4];
    if (!gpu_temporal_view_matrix(before, previous, old_translation) ||
        !gpu_temporal_view_matrix(now, current, new_translation) || !gpu_temporal_inverse3(current, inverse)) return 0;
    const double basis[3][3] = {{320.0 / now->focal_x, 0.0, (160.0 - now->centre_x) / now->focal_x},
                               {0.0, 240.0 / now->focal_y, (120.0 - now->centre_y) / now->focal_y},
                               {0.0, 0.0, 1.0}};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            relative[row][column] = 0.0;
            for (int axis = 0; axis < 3; ++axis) relative[row][column] += previous[row][axis] * inverse[axis][column];
        }
        double delta = old_translation[row];
        for (int axis = 0; axis < 3; ++axis)
            delta += previous[row][axis] * shift[axis] - relative[row][axis] * new_translation[axis];
        for (int column = 0; column < 3; ++column) {
            coefficients[row][column] = 0.0;
            for (int axis = 0; axis < 3; ++axis) coefficients[row][column] += relative[row][axis] * basis[axis][column];
        }
        coefficients[row][3] = delta / 256.0;
    }
    const double scale = coefficients[2][2];
    if (!(scale > 0.1 && scale < 10.0)) return 0;
    memset(camera, 0, sizeof(*camera));
    for (int column = 0; column < 4; ++column) {
        camera->m[column] = (before->focal_x * coefficients[0][column] + before->centre_x * coefficients[2][column]) / scale;
        camera->m[4 + column] = (before->focal_y * coefficients[1][column] + before->centre_y * coefficients[2][column]) / scale;
    }
    camera->m[8] = coefficients[2][0] / scale;
    camera->m[9] = coefficients[2][1] / scale;
    camera->m[10] = coefficients[2][3] / scale;
    camera->scale = scale;
    for (int term = 0; term < GPU_TEMPORAL_CAMERA_TERMS; ++term)
        if (!isfinite(camera->m[term])) return 0;
    return 1;
}

/* Zero is the view axis, so the denominator stays positive up to a right-angle turn (from the corner it changed sign at 37 degrees). */
static inline double gpu_temporal_camera_u(float x) { return ((double)x - 160.0) / 320.0; }
static inline double gpu_temporal_camera_v(float y) { return ((double)y - 120.0) / 240.0; }

static inline int gpu_temporal_camera_project(const GpuTemporalCamera *camera,
                                              float x, float y, float depth,
                                              double *px, double *py) {
    if (camera->stationary) {
        if (depth == 0.0f || !gpu_temporal_finite(depth)) return 0;
        *px = x; *py = y;
        return gpu_temporal_finite(x) && gpu_temporal_finite(y);
    }
    const double u = gpu_temporal_camera_u(x), v = gpu_temporal_camera_v(y);
    const double w = 256.0 / (double)depth;
    const double *m = camera->m;
    const double denominator = m[8] * u + m[9] * v + 1.0 + m[10] * w;
    if (!(denominator > GPU_TEMPORAL_CAMERA_MIN_DENOMINATOR && denominator < 4.0)) return 0;
    *px = (m[0] * u + m[1] * v + m[2] + m[3] * w) / denominator;
    *py = (m[4] * u + m[5] * v + m[6] + m[7] * w) / denominator;
    return gpu_temporal_finite((float)*px) && gpu_temporal_finite((float)*py);
}

static inline int gpu_temporal_camera_project_h(const GpuTemporalCamera *camera,
                                                float x, float y, float depth,
                                                double *nx, double *ny, double *weight) {
    if (camera->stationary) {
        if (depth == 0.0f || !gpu_temporal_finite(depth)) return 0;
        *nx = x; *ny = y; *weight = 1.0;
        return gpu_temporal_finite(x) && gpu_temporal_finite(y);
    }
    const double u = gpu_temporal_camera_u(x), v = gpu_temporal_camera_v(y);
    const double w = 256.0 / (double)depth;
    const double *m = camera->m;
    *weight = (m[8] * u + m[9] * v + 1.0 + m[10] * w) * camera->scale;
    *nx = (m[0] * u + m[1] * v + m[2] + m[3] * w) * camera->scale;
    *ny = (m[4] * u + m[5] * v + m[6] + m[7] * w) * camera->scale;
    return gpu_temporal_finite((float)*nx) && gpu_temporal_finite((float)*ny) &&
           gpu_temporal_finite((float)*weight);
}

/* The exact inverse of the fitted camera, so faces placed by either meet along shared edges. */
static inline int gpu_temporal_camera_invert(const GpuTemporalCamera *camera,
                                             GpuTemporalCamera *inverse) {
    if (camera->stationary && camera->scale == 1.0) { *inverse = *camera; return 1; }
    const double *m = camera->m;
    const double a[3][3] = {
        {(m[0] - 160.0 * m[8]) / 320.0, (m[1] - 160.0 * m[9]) / 320.0, (m[2] - 160.0) / 320.0},
        {(m[4] - 120.0 * m[8]) / 240.0, (m[5] - 120.0 * m[9]) / 240.0, (m[6] - 120.0) / 240.0},
        {m[8], m[9], 1.0}};
    const double t[3] = {(m[3] - 160.0 * m[10]) / 320.0, (m[7] - 120.0 * m[10]) / 240.0, m[10]};
    const double pixels[3] = {320.0, 240.0, 0.0}, centre[3] = {160.0, 120.0, 1.0};
    double b[3][3], shift[3], row[3][4];
    if (!(camera->scale > 0.0) || !gpu_temporal_inverse3(a, b)) return 0;
    if (!(fabs(b[2][2]) > 1e-9)) return 0;
    for (int i = 0; i < 3; ++i)
        shift[i] = -camera->scale * (b[i][0] * t[0] + b[i][1] * t[1] + b[i][2] * t[2]);
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            row[i][j] = (pixels[i] * b[i][j] + centre[i] * b[2][j]) / b[2][2];
        row[i][3] = (pixels[i] * shift[i] + centre[i] * shift[2]) / b[2][2];
    }
    *inverse = *camera;
    memcpy(&inverse->m[0], row[0], 4 * sizeof(double));
    memcpy(&inverse->m[4], row[1], 4 * sizeof(double));
    inverse->m[8] = row[2][0]; inverse->m[9] = row[2][1]; inverse->m[10] = row[2][3];
    inverse->scale = b[2][2] / camera->scale;
    for (int term = 0; term < GPU_TEMPORAL_CAMERA_TERMS; ++term)
        if (!gpu_temporal_finite((float)inverse->m[term])) return 0;
    return inverse->scale > 0.0;
}

static inline int gpu_temporal_camera_solve(double (*normal)[GPU_TEMPORAL_CAMERA_TERMS + 1],
                                            double *solution) {
    enum { N = GPU_TEMPORAL_CAMERA_TERMS };
    double scale = 0.0;
    for (int row = 0; row < N; ++row)
        if (fabs(normal[row][row]) > scale) scale = fabs(normal[row][row]);
    if (scale <= 0.0) return 0;
    for (int column = 0; column < N; ++column) {
        int pivot = column;
        for (int row = column + 1; row < N; ++row)
            if (fabs(normal[row][column]) > fabs(normal[pivot][column])) pivot = row;
        /* One visible plane makes 1/depth an affine function of x and y. */
        if (fabs(normal[pivot][column]) < scale * 1e-10) return 0;
        if (pivot != column)
            for (int k = column; k <= N; ++k) {
                const double swap = normal[column][k];
                normal[column][k] = normal[pivot][k];
                normal[pivot][k] = swap;
            }
        for (int row = column + 1; row < N; ++row) {
            const double factor = normal[row][column] / normal[column][column];
            for (int k = column; k <= N; ++k) normal[row][k] -= factor * normal[column][k];
        }
    }
    for (int row = N - 1; row >= 0; --row) {
        double value = normal[row][N];
        for (int k = row + 1; k < N; ++k) value -= normal[row][k] * solution[k];
        solution[row] = value / normal[row][row];
    }
    return 1;
}

static inline int gpu_temporal_mesh_known_depth(float depth);

/* One array a field, so two samples take the same arithmetic at once. */
typedef struct GpuTemporalCameraSamples {
    double *u, *v, *w, *tx, *ty;
} GpuTemporalCameraSamples;

typedef struct GpuTemporalMeshIndices {
    const GpuTemporalIndex *before, *now;
} GpuTemporalMeshIndices;

static inline int gpu_temporal_camera_pair_indexed(const GpuTemporalTriangle *before, const GpuTemporalTriangle *now,
                                                    const GpuTemporalMeshIndices *indices, int previous, int current) {
    double area_before, area_now;
    if (indices) {
        if (indices->before->cell_x[previous] == INT_MIN || indices->now->cell_x[current] == INT_MIN) return 0;
        area_before = indices->before->area[previous];
        area_now = indices->now->area[current];
    } else if (!gpu_temporal_valid_area(before, NULL, NULL, &area_before) ||
               !gpu_temporal_valid_area(now, NULL, NULL, &area_now)) return 0;
    if ((area_before < 0.0) != (area_now < 0.0) || !gpu_temporal_same_actor(before,now)) return 0;
    const double ratio = fabs(area_now / area_before);
    return ratio >= 0.25 && ratio <= 4.0;
}

static inline int gpu_temporal_camera_pair_valid(const GpuTemporalTriangle *before,
                                                 const GpuTemporalTriangle *now) {
    return gpu_temporal_camera_pair_indexed(before, now, NULL, 0, 0);
}

static inline int gpu_temporal_camera_agrees(const double *m, const GpuTemporalCameraSamples *samples, int index,
                                             double limit) {
    const double u = samples->u[index], v = samples->v[index], w = samples->w[index];
    const double denominator = m[8] * u + m[9] * v + 1.0 + m[10] * w;
    double dx, dy;
    if (!(denominator > GPU_TEMPORAL_CAMERA_MIN_DENOMINATOR && denominator < 4.0)) return 0;
    dx = (m[0] * u + m[1] * v + m[2] + m[3] * w) / denominator - samples->tx[index];
    dy = (m[4] * u + m[5] * v + m[6] + m[7] * w) / denominator - samples->ty[index];
    return dx * dx + dy * dy <= limit * limit;
}

#if GPU_TEMPORAL_CAMERA_SSE2
/* Bits 0 and 1 for samples `index` and `index + 1`: the scalar test's operations in its order, so the same answer. */
static inline int gpu_temporal_camera_agrees2(const __m128d *m, const GpuTemporalCameraSamples *samples, int index,
                                              __m128d limit2) {
    const __m128d u = _mm_loadu_pd(samples->u + index), v = _mm_loadu_pd(samples->v + index);
    const __m128d w = _mm_loadu_pd(samples->w + index);
    const __m128d denominator = _mm_add_pd(
        _mm_add_pd(_mm_add_pd(_mm_mul_pd(m[8], u), _mm_mul_pd(m[9], v)), _mm_set1_pd(1.0)), _mm_mul_pd(m[10], w));
    const __m128d valid = _mm_and_pd(_mm_cmpgt_pd(denominator, _mm_set1_pd(GPU_TEMPORAL_CAMERA_MIN_DENOMINATOR)),
                                     _mm_cmplt_pd(denominator, _mm_set1_pd(4.0)));
    const __m128d dx = _mm_sub_pd(
        _mm_div_pd(_mm_add_pd(_mm_add_pd(_mm_add_pd(_mm_mul_pd(m[0], u), _mm_mul_pd(m[1], v)), m[2]),
                              _mm_mul_pd(m[3], w)), denominator),
        _mm_loadu_pd(samples->tx + index));
    const __m128d dy = _mm_sub_pd(
        _mm_div_pd(_mm_add_pd(_mm_add_pd(_mm_add_pd(_mm_mul_pd(m[4], u), _mm_mul_pd(m[5], v)), m[6]),
                              _mm_mul_pd(m[7], w)), denominator),
        _mm_loadu_pd(samples->ty + index));
    const __m128d within = _mm_cmple_pd(_mm_add_pd(_mm_mul_pd(dx, dx), _mm_mul_pd(dy, dy)), limit2);
    return _mm_movemask_pd(_mm_and_pd(valid, within));
}
#endif

/* Samples within `limit`, or any number not above `floor` once the rest could no longer lift the count above it. */
static inline int gpu_temporal_camera_count(const double *m, const GpuTemporalCameraSamples *samples, int count,
                                            double limit, int floor) {
    int agreeing = 0, index = 0;
#if GPU_TEMPORAL_CAMERA_SSE2
    __m128d terms[GPU_TEMPORAL_CAMERA_TERMS];
    const __m128d limit2 = _mm_set1_pd(limit * limit);
    for (int term = 0; term < GPU_TEMPORAL_CAMERA_TERMS; ++term) terms[term] = _mm_set1_pd(m[term]);
    for (; index + 2 <= count; index += 2) {
        int mask;
        if (!(index & 63) && agreeing + (count - index) <= floor) return agreeing;
        mask = gpu_temporal_camera_agrees2(terms, samples, index, limit2);
        agreeing += (mask & 1) + (mask >> 1);
    }
#endif
    for (; index < count; ++index) {
        if (!(index & 63) && agreeing + (count - index) <= floor) return agreeing;
        agreeing += gpu_temporal_camera_agrees(m, samples, index, limit);
    }
    return agreeing;
}

/* The normal equations' distinct sums, each lane summed in sample order, so every entry is the full sum's bits:
 * 0..9 the (u, v, 1, w) products, 10..25 and 26..41 those times the x and y row ends, 42..50 the two rows' shared terms. */
#define GPU_TEMPORAL_CAMERA_SUMS 52
typedef struct GpuTemporalCameraSums {
    double sum[GPU_TEMPORAL_CAMERA_SUMS];
} GpuTemporalCameraSums;

static const unsigned char gpu_temporal_camera_plain_left[10] = {0, 0, 0, 0, 1, 1, 1, 2, 2, 3};
static const unsigned char gpu_temporal_camera_plain_right[10] = {0, 1, 2, 3, 1, 2, 3, 2, 3, 3};
static const unsigned char gpu_temporal_camera_shared_left[9] = {0, 0, 0, 1, 1, 2, 0, 1, 2};
static const unsigned char gpu_temporal_camera_shared_right[9] = {0, 1, 2, 1, 2, 2, 3, 3, 3};

static inline void gpu_temporal_camera_sums_add(GpuTemporalCameraSums *sums, const GpuTemporalCameraSamples *samples,
                                                int index) {
    const double u = samples->u[index], v = samples->v[index], w = samples->w[index];
    const double tx = samples->tx[index], ty = samples->ty[index];
    const double a[4] = {u, v, 1.0, w};
    const double c[4] = {-tx * u, -tx * v, -tx * w, tx}, d[4] = {-ty * u, -ty * v, -ty * w, ty};
    double *s = sums->sum;
#if GPU_TEMPORAL_CAMERA_SSE2
#define GPU_TEMPORAL_CAMERA_LANES(at, x, y) \
    _mm_storeu_pd(s + (at), _mm_add_pd(_mm_loadu_pd(s + (at)), _mm_mul_pd((x), (y))))
#define GPU_TEMPORAL_CAMERA_SHARED(at, cx, cy, dx, dy) \
    _mm_storeu_pd(s + (at), _mm_add_pd(_mm_add_pd(_mm_loadu_pd(s + (at)), _mm_mul_pd((cx), (cy))), _mm_mul_pd((dx), (dy))))
    const __m128d c01 = _mm_set_pd(c[1], c[0]), c2x = _mm_set_pd(tx, c[2]);
    const __m128d d01 = _mm_set_pd(d[1], d[0]), d2y = _mm_set_pd(ty, d[2]);
    GPU_TEMPORAL_CAMERA_LANES(0, _mm_set1_pd(u), _mm_set_pd(v, u));
    GPU_TEMPORAL_CAMERA_LANES(2, _mm_set1_pd(u), _mm_set_pd(w, 1.0));
    GPU_TEMPORAL_CAMERA_LANES(4, _mm_set1_pd(v), _mm_set_pd(1.0, v));
    GPU_TEMPORAL_CAMERA_LANES(6, _mm_set_pd(1.0, v), _mm_set_pd(1.0, w));
    GPU_TEMPORAL_CAMERA_LANES(8, _mm_set_pd(w, 1.0), _mm_set1_pd(w));
    for (int i = 0; i < 4; ++i) {
        const __m128d ai = _mm_set1_pd(a[i]);
        GPU_TEMPORAL_CAMERA_LANES(10 + 4 * i, ai, c01);
        GPU_TEMPORAL_CAMERA_LANES(12 + 4 * i, ai, c2x);
        GPU_TEMPORAL_CAMERA_LANES(26 + 4 * i, ai, d01);
        GPU_TEMPORAL_CAMERA_LANES(28 + 4 * i, ai, d2y);
    }
    GPU_TEMPORAL_CAMERA_SHARED(42, _mm_set1_pd(c[0]), c01, _mm_set1_pd(d[0]), d01);
    GPU_TEMPORAL_CAMERA_SHARED(44, c01, _mm_set_pd(c[1], c[2]), d01, _mm_set_pd(d[1], d[2]));
    GPU_TEMPORAL_CAMERA_SHARED(46, _mm_set_pd(c[2], c[1]), _mm_set1_pd(c[2]), _mm_set_pd(d[2], d[1]),
                               _mm_set1_pd(d[2]));
    GPU_TEMPORAL_CAMERA_SHARED(48, c01, _mm_set1_pd(tx), d01, _mm_set1_pd(ty));
    s[50] = s[50] + c[2] * tx + d[2] * ty;
#undef GPU_TEMPORAL_CAMERA_LANES
#undef GPU_TEMPORAL_CAMERA_SHARED
#else
    for (int lane = 0; lane < 10; ++lane)
        s[lane] += a[gpu_temporal_camera_plain_left[lane]] * a[gpu_temporal_camera_plain_right[lane]];
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) {
            s[10 + 4 * i + k] += a[i] * c[k];
            s[26 + 4 * i + k] += a[i] * d[k];
        }
    for (int lane = 0; lane < 9; ++lane) {
        const int i = gpu_temporal_camera_shared_left[lane], k = gpu_temporal_camera_shared_right[lane];
        s[42 + lane] = s[42 + lane] + c[i] * c[k] + d[i] * d[k];
    }
#endif
}

/* Rows (u, v, 1, w, 0, 0, 0, 0, -tx u, -tx v, -tx w | tx) and (0, 0, 0, 0, u, v, 1, w, -ty u, -ty v, -ty w | ty). */
static inline void gpu_temporal_camera_normal(const GpuTemporalCameraSums *sums,
                                              double (*normal)[GPU_TEMPORAL_CAMERA_TERMS + 1]) {
    const double *s = sums->sum;
    memset(normal, 0, sizeof(double) * GPU_TEMPORAL_CAMERA_TERMS * (GPU_TEMPORAL_CAMERA_TERMS + 1));
    for (int lane = 0; lane < 10; ++lane) {
        const int i = gpu_temporal_camera_plain_left[lane], k = gpu_temporal_camera_plain_right[lane];
        normal[i][k] = s[lane];
        normal[k][i] = s[lane];
        normal[4 + i][4 + k] = s[lane];
        normal[4 + k][4 + i] = s[lane];
    }
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) {
            normal[i][8 + k] = s[10 + 4 * i + k];
            normal[4 + i][8 + k] = s[26 + 4 * i + k];
            if (k < 3) {
                normal[8 + k][i] = s[10 + 4 * i + k];
                normal[8 + k][4 + i] = s[26 + 4 * i + k];
            }
        }
    for (int lane = 0; lane < 9; ++lane) {
        const int i = 8 + gpu_temporal_camera_shared_left[lane], k = 8 + gpu_temporal_camera_shared_right[lane];
        normal[i][k] = s[42 + lane];
        if (k < GPU_TEMPORAL_CAMERA_TERMS) normal[k][i] = s[42 + lane];
    }
}

/* `agreeing`, when given, gets how many samples `reference` puts within `limit`. */
static inline int gpu_temporal_camera_refit(const double *reference, double limit,
                                            const GpuTemporalCameraSamples *samples, int count, double *out,
                                            int *agreeing) {
    GpuTemporalCameraSums sums;
    double normal[GPU_TEMPORAL_CAMERA_TERMS][GPU_TEMPORAL_CAMERA_TERMS + 1];
    int used = 0, index = 0;
    memset(&sums, 0, sizeof(sums));
    if (!reference) {
        for (; index < count; ++index) gpu_temporal_camera_sums_add(&sums, samples, index);
        used = count;
    } else {
#if GPU_TEMPORAL_CAMERA_SSE2
        __m128d terms[GPU_TEMPORAL_CAMERA_TERMS];
        const __m128d limit2 = _mm_set1_pd(limit * limit);
        for (int term = 0; term < GPU_TEMPORAL_CAMERA_TERMS; ++term) terms[term] = _mm_set1_pd(reference[term]);
        for (; index + 2 <= count; index += 2) {
            const int mask = gpu_temporal_camera_agrees2(terms, samples, index, limit2);
            if (mask & 1) { gpu_temporal_camera_sums_add(&sums, samples, index); ++used; }
            if (mask & 2) { gpu_temporal_camera_sums_add(&sums, samples, index + 1); ++used; }
        }
#endif
        for (; index < count; ++index)
            if (gpu_temporal_camera_agrees(reference, samples, index, limit)) {
                gpu_temporal_camera_sums_add(&sums, samples, index);
                ++used;
            }
    }
    if (agreeing) *agreeing = used;
    if (used < GPU_TEMPORAL_CAMERA_MIN_INLIERS) return 0;
    gpu_temporal_camera_normal(&sums, normal);
    return gpu_temporal_camera_solve(normal, out);
}

#define GPU_TEMPORAL_CAMERA_DRAWS 64
#define GPU_TEMPORAL_CAMERA_TRUSTED_CORNERS 36

/* RANSAC over the first `voters` samples, then refits over all `count`. */
static inline int gpu_temporal_camera_search(const GpuTemporalCameraSamples *samples, int count, int voters,
                                             const GpuTemporalCamera *prior, GpuTemporalCamera *camera) {
    static const double limits[4] = {2.0, 1.0, GPU_TEMPORAL_CAMERA_TOLERANCE,
                                     GPU_TEMPORAL_CAMERA_TOLERANCE};
    double best[GPU_TEMPORAL_CAMERA_TERMS], trial[GPU_TEMPORAL_CAMERA_TERMS];
    int faces = voters / 3, best_count = -1, agreeing;
    unsigned random = 0x9E3779B9u;
    if (prior && prior->inliers > 0) {
        memcpy(best, prior->m, sizeof(best));
        best_count = gpu_temporal_camera_count(best, samples, voters, 1.0, -1);
    }
    if (gpu_temporal_camera_refit(NULL, 0.0, samples, voters, trial, NULL)) {
        if (voters == count && gpu_temporal_camera_count(trial, samples, count, GPU_TEMPORAL_CAMERA_TOLERANCE, count - 1) == count) {
            memcpy(camera->m, trial, sizeof(camera->m));
            camera->inliers = count;
            return 1;
        }
        agreeing = gpu_temporal_camera_count(trial, samples, voters, 1.0, best_count);
        if (agreeing > best_count) { best_count = agreeing; memcpy(best, trial, sizeof(best)); }
    }
    for (int draw = 0; draw < GPU_TEMPORAL_CAMERA_DRAWS && faces >= 3 && best_count < voters; ++draw) {
        GpuTemporalCameraSums sums;
        double normal[GPU_TEMPORAL_CAMERA_TERMS][GPU_TEMPORAL_CAMERA_TERMS + 1];
        int picked[3];
        for (int slot = 0; slot < 3; ++slot) {
            random = random * 1664525u + 1013904223u;
            picked[slot] = (int)((random >> 8) % (unsigned)faces);
        }
        if (picked[0] == picked[1] || picked[0] == picked[2] || picked[1] == picked[2]) continue;
        memset(&sums, 0, sizeof(sums));
        for (int slot = 0; slot < 3; ++slot)
            for (int vertex = 0; vertex < 3; ++vertex)
                gpu_temporal_camera_sums_add(&sums, samples, picked[slot] * 3 + vertex);
        gpu_temporal_camera_normal(&sums, normal);
        if (!gpu_temporal_camera_solve(normal, trial)) continue;
        agreeing = gpu_temporal_camera_count(trial, samples, voters, 1.0, best_count);
        if (agreeing > best_count) { best_count = agreeing; memcpy(best, trial, sizeof(best)); }
    }
    if (best_count < GPU_TEMPORAL_CAMERA_MIN_INLIERS || best_count * 3 < voters) return 0;
    int all_inliers = 0;
    for (int pass = 0; pass < 4; ++pass) {
        int held;
        if (gpu_temporal_camera_refit(best, limits[pass], samples, count, trial, &held) &&
            gpu_temporal_camera_count(trial, samples, count, limits[pass], held - 1) >= held) {
            memcpy(best, trial, sizeof(best));
            /* A refit of the same complete sample set at any remaining limit has the same normal equations. */
            if (held == count && gpu_temporal_camera_count(best, samples, count, GPU_TEMPORAL_CAMERA_TOLERANCE, -1) == count) {
                all_inliers = 1;
                break;
            }
        }
    }
    memcpy(camera->m, best, sizeof(best));
    camera->inliers = all_inliers ? count : gpu_temporal_camera_count(best, samples, count, GPU_TEMPORAL_CAMERA_TOLERANCE, -1);
    return camera->inliers >= GPU_TEMPORAL_CAMERA_MIN_INLIERS;
}

/* Repeated textures on a fast turn make a wall of wrong picks agree with itself, so `trusted` pairs vote when there are enough. */
static inline int gpu_temporal_camera_fit(
        const GpuTemporalTriangle *prev, int prev_n,
        const GpuTemporalTriangle *curr, int curr_n, const int *pairs,
        const int *trusted, const GpuTemporalCamera *prior,
        GpuTemporalCamera *camera, GpuTemporalBuffer *scratch, int known_stationary,
        const GpuTemporalCamera *pose_hint, const int shift[3], const GpuTemporalMeshIndices *indices) {
    GpuTemporalCameraSamples samples;
    double *store;
    const size_t room = (size_t)(curr_n > 0 ? curr_n : 0) * 3;
    int count = 0, voters = 0, found, stationary = 1;
    memset(camera, 0, sizeof(*camera));
    camera->scale = 1.0;
    if (curr_n <= 0) return 0;
    store = (double *)gpu_temporal_reserve(scratch, room * 5 * sizeof(*store));
    if (!store) return 0;
    samples.u = store;
    samples.v = store + room;
    samples.w = store + room * 2;
    samples.tx = store + room * 3;
    samples.ty = store + room * 4;
    for (int pass = 0; pass < 2; ++pass)
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        const int previous = pairs[triangle];
        if (trusted && trusted[triangle] >= 2) continue; /* a moving object says nothing about the camera */
        if ((trusted && trusted[triangle] == 1) != (pass == 0)) continue;
        if (previous < 0 || previous >= prev_n ||
            !gpu_temporal_camera_pair_indexed(&prev[previous], &curr[triangle], indices, previous, triangle) ||
            !gpu_temporal_mesh_known_depth(curr[triangle].depth[0]) ||
            !gpu_temporal_mesh_known_depth(curr[triangle].depth[1]) ||
            !gpu_temporal_mesh_known_depth(curr[triangle].depth[2])) continue;
        for (int vertex = 0; vertex < 3; ++vertex, ++count) {
            if (pass == 0 && (curr[triangle].x[vertex] != prev[previous].x[vertex] ||
                              curr[triangle].y[vertex] != prev[previous].y[vertex] ||
                              curr[triangle].depth[vertex] != prev[previous].depth[vertex]))
                stationary = 0;
            samples.u[count] = gpu_temporal_camera_u(curr[triangle].x[vertex]);
            samples.v[count] = gpu_temporal_camera_v(curr[triangle].y[vertex]);
            samples.w[count] = 256.0 / (double)curr[triangle].depth[vertex];
            samples.tx[count] = prev[previous].x[vertex];
            samples.ty[count] = prev[previous].y[vertex];
        }
        if (pass == 0) voters = count;
    }
    camera->samples = count;
    if (count < GPU_TEMPORAL_CAMERA_MIN_INLIERS) return 0;
    if (known_stationary || (stationary && voters >= GPU_TEMPORAL_CAMERA_TRUSTED_CORNERS)) {
        double solved[GPU_TEMPORAL_CAMERA_TERMS];
        /* Identical 3D anchors still need a full-rank fit: one plane cannot prove the camera. */
        if (known_stationary || gpu_temporal_camera_refit(NULL, 0.0, &samples, voters, solved, NULL)) {
            camera->m[0] = 320.0; camera->m[2] = 160.0;
            camera->m[5] = 240.0; camera->m[6] = 120.0;
            camera->inliers = gpu_temporal_camera_count(camera->m, &samples, count, GPU_TEMPORAL_CAMERA_TOLERANCE, -1);
            if (camera->inliers >= GPU_TEMPORAL_CAMERA_MIN_INLIERS) {
                camera->stationary = 1;
                return 1;
            }
            memset(camera->m, 0, sizeof camera->m);
            camera->inliers = 0;
        }
    }
    if (pose_hint && voters >= GPU_TEMPORAL_CAMERA_TRUSTED_CORNERS &&
        gpu_temporal_camera_count(pose_hint->m, &samples, voters, 1.0, voters - 1) == voters) {
        if (gpu_temporal_camera_count(pose_hint->m, &samples, count, 0.125, count - 1) == count) {
            int confirmed = 0, depths_agree = 1;
            for (int triangle = 0; triangle < curr_n && depths_agree; ++triangle) {
                const int previous = pairs[triangle];
                if (!trusted || trusted[triangle] != 1 || previous < 0 || previous >= prev_n ||
                    !prev[previous].modelled || !curr[triangle].modelled) continue;
                int exact = 1;
                for (int vertex = 0; vertex < 3; ++vertex)
                    for (int axis = 0; axis < 3; ++axis)
                        exact &= prev[previous].model[vertex][axis] == curr[triangle].model[vertex][axis] + shift[axis];
                if (!exact) continue;
                for (int vertex = 0; vertex < 3; ++vertex) {
                    const float depth = curr[triangle].depth[vertex], prior_depth = prev[previous].depth[vertex];
                    if (!gpu_temporal_mesh_known_depth(depth) || !gpu_temporal_mesh_known_depth(prior_depth)) continue;
                    double x, y, weight;
                    if (!gpu_temporal_camera_project_h(pose_hint, curr[triangle].x[vertex], curr[triangle].y[vertex], depth,
                                                       &x, &y, &weight) || weight <= 0.0 ||
                        fabs(depth * weight - prior_depth) > 2.0 + 0.0001 * prior_depth) {
                        depths_agree = 0;
                        break;
                    }
                    ++confirmed;
                }
            }
            if (depths_agree && confirmed >= GPU_TEMPORAL_CAMERA_MIN_INLIERS) {
                *camera = *pose_hint;
                camera->samples = camera->inliers = count;
                camera->pose_exact = 1;
                return 1;
            }
        }
        /* A pose that explains all trusted corners permits a single full-sample refit, without searching hypotheses. */
        double solved[GPU_TEMPORAL_CAMERA_TERMS];
        if (gpu_temporal_camera_refit(NULL, 0.0, &samples, count, solved, NULL) &&
            gpu_temporal_camera_count(solved, &samples, count, GPU_TEMPORAL_CAMERA_TOLERANCE, count - 1) == count) {
            memcpy(camera->m, solved, sizeof camera->m);
            camera->samples = camera->inliers = count;
            camera->pose_seed = 1;
            return 1;
        }
    }
    if (voters < GPU_TEMPORAL_CAMERA_TRUSTED_CORNERS) voters = count;
    found = gpu_temporal_camera_search(&samples, count, voters, prior, camera);
    return found;
}

#define GPU_TEMPORAL_CAMERA_SCALE_CORNERS 12

/* The value a sort would leave at `rank`; the rest end in no particular order. */
static inline double gpu_temporal_select_double(double *values, int count, int rank) {
    int low = 0, high = count - 1;
    while (low < high) {
        const double pivot = values[low + (high - low) / 2];
        int i = low, j = high;
        while (i <= j) {
            while (values[i] < pivot) ++i;
            while (values[j] > pivot) --j;
            if (i <= j) {
                const double swap = values[i];
                values[i++] = values[j];
                values[j--] = swap;
            }
        }
        if (rank <= j) high = j;
        else if (rank >= i) low = i;
        else break;
    }
    return values[rank];
}

/* Median of the depth ratios identical faces give, 0 when too few. */
static inline double gpu_temporal_camera_depth_scale(
        const GpuTemporalCamera *camera, const GpuTemporalTriangle *prev, int prev_n,
        const GpuTemporalTriangle *curr, int curr_n, const int *pairs, const int *trusted, GpuTemporalBuffer *scratch) {
    double *ratios = (double *)gpu_temporal_reserve(scratch, (size_t)curr_n * 3 * sizeof(*ratios));
    double scale = 0.0;
    int count = 0;
    if (!ratios) return 0.0;
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        const int previous = pairs[triangle];
        if (trusted[triangle] != 1 || previous < 0 || previous >= prev_n) continue;
        for (int vertex = 0; vertex < 3; ++vertex) {
            const float before = prev[previous].depth[vertex], now = curr[triangle].depth[vertex];
            double denominator;
            if (!gpu_temporal_mesh_known_depth(before) || !gpu_temporal_mesh_known_depth(now)) continue;
            denominator = camera->m[8] * gpu_temporal_camera_u(curr[triangle].x[vertex]) +
                          camera->m[9] * gpu_temporal_camera_v(curr[triangle].y[vertex]) + 1.0 +
                          camera->m[10] * 256.0 / now;
            if (denominator > 0.0) ratios[count++] = (double)before / ((double)now * denominator);
        }
    }
    if (count >= GPU_TEMPORAL_CAMERA_SCALE_CORNERS) {
        scale = gpu_temporal_select_double(ratios, count, count / 2);
    }
    return gpu_temporal_finite((float)scale) && scale > 0.0 ? scale : 0.0;
}

typedef struct GpuTemporalCornerEntry {
    uint64_t key;
    int corner;
} GpuTemporalCornerEntry;

static inline uint64_t gpu_temporal_corner_key(const int16_t *model, const int *shift) {
    uint64_t key = 1;
    for (int axis = 0; axis < 3; ++axis)
        key = (key << 21) | ((uint64_t)(uint32_t)(model[axis] - shift[axis]) & 0x1FFFFFu);
    return key;
}

static inline GpuTemporalCornerEntry *gpu_temporal_corner_find(GpuTemporalCornerEntry *table,
                                                               unsigned mask, uint64_t key) {
    uint64_t hash = key * UINT64_C(0x9E3779B97F4A7C15);
    unsigned slot = (unsigned)(hash >> 32) & mask;
    while (table[slot].key && table[slot].key != key) slot = (slot + 1) & mask;
    return &table[slot];
}

/* A static face keeps its three input vertices up to one integer shift per frame, so it has at most one twin. */
#define GPU_TEMPORAL_TWIN_CANDIDATES 32
#define GPU_TEMPORAL_TWIN_TRIALS 8
#define GPU_TEMPORAL_TWIN_MINIMUM 8
#define GPU_TEMPORAL_TWIN_OBJECT_MINIMUM 4
#define GPU_TEMPORAL_TWIN_OBJECT_REACH 24 /* level units a moving object may gain on the camera per frame */

typedef struct GpuTemporalTwinEntry {
    uint64_t key;
    uint16_t index, count;
    int16_t claim;  /* -1 for an ambiguous source, otherwise a triangle number or a candidate pass */
    uint16_t spent;
} GpuTemporalTwinEntry;

/* An ordered triangle's shape and material are invariant under a translation of its GTE input origin. */
static inline uint64_t gpu_temporal_shape_for_material(const GpuTemporalTriangle *triangle, uint64_t material) {
    uint64_t key = material ^ UINT64_C(0x9E3779B97F4A7C15);
    for (int vertex = 1; vertex < 3; ++vertex)
        for (int axis = 0; axis < 3; ++axis) {
            key ^= (uint64_t)(uint32_t)(triangle->model[vertex][axis] - triangle->model[0][axis]);
            key *= UINT64_C(0x100000001B3);
            key ^= key >> 29;
        }
    return key ? key : 1;
}

static inline uint64_t gpu_temporal_twin_shape(const GpuTemporalTriangle *triangle) {
    return triangle->model_shape ? triangle->model_shape : gpu_temporal_shape_for_material(triangle, triangle->material);
}

static inline uint64_t gpu_temporal_twin_key_at(uint64_t key, const int16_t anchor[3], const int *shift) {
    for (int axis = 0; axis < 3; ++axis) {
        key ^= (uint64_t)(uint32_t)(anchor[axis] + shift[axis]);
        key *= UINT64_C(0x100000001B3);
        key ^= key >> 29;
    }
    return key ? key : 1;
}

static inline int gpu_temporal_twin_geometry(const GpuTemporalTriangle *before,
                                             const GpuTemporalTriangle *now, const int *shift) {
    for (int vertex = 0; vertex < 3; ++vertex)
        for (int axis = 0; axis < 3; ++axis)
            if (before->model[vertex][axis] != now->model[vertex][axis] + shift[axis]) return 0;
    return 1;
}

static inline int gpu_temporal_twin_same(const GpuTemporalTriangle *before,
                                         const GpuTemporalTriangle *now, const int *shift) {
    return before->material == now->material && gpu_temporal_twin_geometry(before, now, shift);
}

static inline GpuTemporalTwinEntry *gpu_temporal_twin_find(GpuTemporalTwinEntry *table, unsigned mask,
                                                           uint64_t key) {
    unsigned slot = (unsigned)(key ^ (key >> 32)) & mask;
    while (table[slot].key && table[slot].key != key) slot = (slot + 1) & mask;
    return &table[slot];
}

static inline uint64_t gpu_temporal_world_key(const GpuTemporalTriangle *triangle) {
    uint64_t key = gpu_temporal_twin_shape(triangle) ^ triangle->world_anchor;
    key ^= key >> 30; key *= UINT64_C(0xbf58476d1ce4e5b9); key ^= key >> 27;
    return key ? key : 1;
}

static inline int gpu_temporal_world_same(const GpuTemporalTriangle *before, const GpuTemporalTriangle *now) {
    if (!now->world_anchor || before->world_anchor != now->world_anchor) return 0;
    int shift[3];
    for (int axis = 0; axis < 3; ++axis) shift[axis] = before->model[0][axis] - now->model[0][axis];
    return gpu_temporal_twin_same(before, now, shift);
}

/* Exact world corners and ordered source edges identify a face before any screen-space search. */
static inline int gpu_temporal_world_pairs_indexed(const GpuTemporalTriangle *prev, int prev_n,
                                            const GpuTemporalTriangle *curr, int curr_n, int *matches,
                                            GpuTemporalBuffer *storage, const GpuTemporalIndex *previous_index,
                                            const GpuTemporalIndex *current_index) {
    if (!matches || curr_n <= 0 || curr_n > GPU_TEMPORAL_MAX_TRIANGLES) return 0;
    for (int triangle = 0; triangle < curr_n; ++triangle) matches[triangle] = -1;
    if (!prev || !curr || prev_n <= 0 || prev_n > GPU_TEMPORAL_MAX_TRIANGLES) return 0;
    unsigned capacity = 1;
    while (capacity < (unsigned)prev_n * 2u) capacity <<= 1;
    const size_t bytes = (size_t)capacity * sizeof(GpuTemporalTwinEntry);
    GpuTemporalTwinEntry *table = (GpuTemporalTwinEntry *)gpu_temporal_reserve(storage, bytes);
    if (!table) return 0;
    memset(table, 0, bytes);
    const unsigned mask = capacity - 1u;
    for (int triangle = 0; triangle < prev_n; ++triangle) {
        const GpuTemporalTriangle *face = &prev[triangle];
        if (!face->world_anchor || !face->world || !face->modelled ||
            (previous_index ? previous_index->cell_x[triangle]==INT_MIN : !gpu_temporal_valid(face, NULL, NULL))) continue;
        const uint64_t key = gpu_temporal_world_key(face);
        GpuTemporalTwinEntry *entry = gpu_temporal_twin_find(table, mask, key);
        if (!entry->key) { entry->key = key; entry->index = triangle; }
        ++entry->count;
    }
    int found = 0;
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        const GpuTemporalTriangle *face = &curr[triangle];
        if (!face->world_anchor || !face->world || !face->modelled ||
            (current_index ? current_index->cell_x[triangle]==INT_MIN : !gpu_temporal_valid(face, NULL, NULL))) continue;
        GpuTemporalTwinEntry *entry = gpu_temporal_twin_find(table, mask, gpu_temporal_world_key(face));
        if (entry->count != 1 || !gpu_temporal_world_same(&prev[entry->index], face)) continue;
        if (!entry->claim) {
            entry->claim = triangle + 1;
            matches[triangle] = entry->index;
            ++found;
        } else if (entry->claim > 0) {
            matches[entry->claim - 1] = -1;
            entry->claim = -1;
            --found;
        }
    }
    return found;
}

static inline int gpu_temporal_world_pairs(const GpuTemporalTriangle *prev, int prev_n,
                                           const GpuTemporalTriangle *curr, int curr_n, int *matches,
                                           GpuTemporalBuffer *storage) {
    return gpu_temporal_world_pairs_indexed(prev,prev_n,curr,curr_n,matches,storage,NULL,NULL);
}

static inline void gpu_temporal_twin_index(GpuTemporalTwinEntry *faces, unsigned mask,
                                          const GpuTemporalTriangle *prev, int prev_n,
                                          const uint8_t *reserved, int fog) {
    static const int zero[3] = {0, 0, 0};
    for (int triangle = 0; triangle < prev_n; ++triangle) {
        const GpuTemporalTriangle *face = &prev[triangle];
        if (!face->world || !face->modelled) continue;
        if (fog && (!face->model_material || reserved[triangle])) continue;
        const uint64_t shape = fog ? gpu_temporal_shape_for_material(face, face->model_material) : gpu_temporal_twin_shape(face);
        const uint64_t key = gpu_temporal_twin_key_at(shape, face->model[0], zero);
        GpuTemporalTwinEntry *entry = gpu_temporal_twin_find(faces, mask, key);
        /* Reserved faces still count towards ambiguity in the regular pass. */
        if (reserved && reserved[triangle]) entry->spent = 1;
        /* Only unique keys are consumed, with a full material and geometry check. */
        entry->key = key;
        entry->index = triangle;
        ++entry->count;
    }
}

/* Each pass uses a fresh claim number, followed by one for multiple claimants. */
static inline int gpu_temporal_twin_count(GpuTemporalTwinEntry *table, unsigned mask,
                                          const GpuTemporalTriangle *prev,
                                          const GpuTemporalTriangle *curr, int curr_n,
                                          const int *shift, const int *taken, int *slots, int pass,
                                          const uint64_t *shapes, const int *source_pairs, int fog) {
    const int claim = 2 * pass;
    int found = 0;
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        if (slots) slots[triangle] = -1;
        if (source_pairs && source_pairs[triangle] >= 0) {
            const GpuTemporalTriangle *before = &prev[source_pairs[triangle]];
            int agrees = 1;
            for (int axis = 0; axis < 3; ++axis)
                agrees &= before->model[0][axis] == curr[triangle].model[0][axis] + shift[axis];
            found += agrees;
            continue;
        }
        if (fog ? (!curr[triangle].world || !curr[triangle].modelled) : !shapes[triangle]) continue;
        if (taken && taken[triangle] >= 0) continue;
        const GpuTemporalTriangle *face = &curr[triangle];
        if (fog && !face->model_material) continue;
        const uint64_t shape = fog ? gpu_temporal_shape_for_material(face, face->model_material) : shapes[triangle];
        const uint64_t key = gpu_temporal_twin_key_at(shape, face->model[0], shift);
        GpuTemporalTwinEntry *entry = gpu_temporal_twin_find(table, mask, key);
        if (entry->count != 1 || entry->spent) continue;
        const GpuTemporalTriangle *before = &prev[entry->index];
        if (fog ? before->model_material != face->model_material : before->material != face->material) continue;
        if (!gpu_temporal_twin_geometry(before, face, shift)) continue;
        if (entry->claim < claim) {
            entry->claim = claim;
            ++found;
            if (slots) slots[triangle] = (int)(entry - table);
        } else if (entry->claim == claim) {
            entry->claim = claim + 1;
            --found;
        }
    }
    if (slots)
        for (int triangle = 0; triangle < curr_n; ++triangle)
            if (slots[triangle] >= 0 && table[slots[triangle]].claim != claim) slots[triangle] = -1;
    return found;
}

typedef struct GpuTemporalTwinCandidate {
    int shift[3], votes;
} GpuTemporalTwinCandidate;

static inline int gpu_temporal_twin_candidates(const GpuTemporalTriangle *prev, int prev_n,
                                               const GpuTemporalTriangle *curr, int curr_n,
                                               const int *pairs, GpuTemporalTwinCandidate *candidates) {
    int count = 0;
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        const int previous = pairs[triangle];
        int proposed[3], known = -1;
        if (previous < 0 || previous >= prev_n || !curr[triangle].modelled || !prev[previous].modelled) continue;
        for (int axis = 0; axis < 3; ++axis)
            proposed[axis] = prev[previous].model[0][axis] - curr[triangle].model[0][axis];
        if (!gpu_temporal_twin_same(&prev[previous], &curr[triangle], proposed)) continue;
        for (int index = 0; index < count && known < 0; ++index)
            if (!memcmp(candidates[index].shift, proposed, sizeof proposed)) known = index;
        if (known < 0 && count < GPU_TEMPORAL_TWIN_CANDIDATES) {
            known = count++;
            memcpy(candidates[known].shift, proposed, sizeof proposed);
            candidates[known].votes = 0;
        }
        if (known >= 0) ++candidates[known].votes;
    }
    return count;
}

/* Preserve the full-key shift and pairs; painted fog may only recover free faces of the same static model. */
static inline int gpu_temporal_fog_twins(GpuTemporalTwinEntry *faces, unsigned mask,
                                         const GpuTemporalTriangle *prev, int prev_n,
                                         const GpuTemporalTriangle *curr, int curr_n, int *pairs, int *trusted,
                                         int *shift, int strict_twins, const int *camera_shift,
                                         uint8_t *reserved, int *slots) {
    const int known = strict_twins >= GPU_TEMPORAL_TWIN_MINIMUM;
    if (!camera_shift || (known && memcmp(shift, camera_shift, 3 * sizeof(int)))) return 0;
    const int minimum = known ? 1 : GPU_TEMPORAL_TWIN_MINIMUM;
    int available = 0, recovered = 0;
    for (int triangle = 0; triangle < curr_n && available < minimum; ++triangle)
        available += pairs[triangle] < 0 && curr[triangle].world &&
                     curr[triangle].modelled && curr[triangle].model_material != 0;
    if (available < minimum) return 0;

    /* The model material changes only the comparison key. Keep both projected scenes in place. */
    memset(reserved, 0, (size_t)prev_n);
    for (int triangle = 0; triangle < curr_n; ++triangle)
        if (pairs[triangle] >= 0 && pairs[triangle] < prev_n) reserved[pairs[triangle]] = 1;
    memset(faces, 0, ((size_t)mask + 1u) * sizeof(*faces));
    gpu_temporal_twin_index(faces, mask, prev, prev_n, reserved, 1);
    gpu_temporal_twin_count(faces, mask, prev, curr, curr_n, camera_shift, pairs, slots, 1, NULL, NULL, 1);
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        if (slots[triangle] < 0) continue;
        const GpuTemporalTriangle *before = &prev[faces[slots[triangle]].index];
        if (before->material == curr[triangle].material || !gpu_temporal_camera_pair_valid(before, &curr[triangle]))
            slots[triangle] = -1;
        else ++recovered;
    }
    if (recovered >= minimum) {
        for (int triangle = 0; triangle < curr_n; ++triangle) {
            if (slots[triangle] < 0) continue;
            pairs[triangle] = faces[slots[triangle]].index;
            trusted[triangle] = 1;
        }
        memcpy(shift, camera_shift, 3 * sizeof(int));
    } else recovered = 0;
    return recovered;
}

/* trusted: 1 may vote for the camera, 2 a twin under a second shift (moving object), 3 a rider. With twins, a modelled
 * face without one has no previous self. `shift` carries the last interval's in and this one's out. */
static inline int gpu_temporal_mesh_pairs_with_storage(const GpuTemporalTriangle *prev, int prev_n,
                                          const GpuTemporalTriangle *curr, int curr_n,
                                          const int *matches, int *pairs, int *trusted,
                                          int *shift, const int *fog_shift, GpuTemporalBuffer *storage,
                                          const int *source_pairs) {
    typedef struct { uint64_t material; uint16_t before, now, index, used; } Entry;
    if (prev_n > GPU_TEMPORAL_MAX_TRIANGLES || curr_n > GPU_TEMPORAL_MAX_TRIANGLES) return 0;
    static const int zero[3] = {0, 0, 0};
    Entry *table;
    GpuTemporalTwinEntry *faces;
    GpuTemporalTwinCandidate candidates[GPU_TEMPORAL_TWIN_CANDIDATES];
    int candidate_count = 0, best_twins = 0, best_shift[3] = {0, 0, 0}, claim_pass = 0;
    int modelled_before = 0, modelled_now = 0;
    int source_shift[3] = {0, 0, 0}, source_count = 0, source_mixed = 0;
    unsigned mask = 1, face_mask = 1;
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        const int confirmed = source_pairs && source_pairs[triangle] >= 0;
        pairs[triangle] = confirmed ? source_pairs[triangle] : matches[triangle];
        trusted[triangle] = confirmed;
        const int previous = pairs[triangle];
        if (confirmed) {
            int step[3];
            for (int axis = 0; axis < 3; ++axis) step[axis] = prev[previous].model[0][axis] - curr[triangle].model[0][axis];
            if (!source_count) memcpy(source_shift, step, sizeof step);
            else source_mixed |= memcmp(source_shift, step, sizeof step) != 0;
            ++source_count;
        }
    }
    while (mask < (unsigned)(prev_n + curr_n) * 2u) mask <<= 1;
    while (face_mask < (unsigned)prev_n * 2u) face_mask <<= 1;
    const size_t table_bytes = (size_t)mask * sizeof(*table);
    const size_t face_bytes = (size_t)face_mask * sizeof(*faces);
    const size_t bytes = table_bytes + face_bytes + (size_t)curr_n * (sizeof(uint64_t) + 2 * sizeof(int)) +
                         (source_pairs ? (size_t)prev_n : 0);
    table = (Entry *)gpu_temporal_reserve(storage, bytes);
    if (!table) return 0;
    memset(table, 0, table_bytes + face_bytes);
    faces = (GpuTemporalTwinEntry *)((char *)table + table_bytes);
    uint64_t *shapes = (uint64_t *)((char *)faces + face_bytes);
    int *world_slots = (int *)(shapes + curr_n), *object_slots = world_slots + curr_n;
    uint8_t *reserved = source_pairs ? (uint8_t *)(object_slots + curr_n) : NULL;
    if (reserved) {
        memset(reserved, 0, (size_t)prev_n);
        for (int triangle = 0; triangle < curr_n; ++triangle)
            if (source_pairs[triangle] >= 0) reserved[source_pairs[triangle]] = 1;
        for (int triangle = 0; triangle < curr_n; ++triangle)
            if (source_pairs[triangle] < 0 && pairs[triangle] >= 0 && pairs[triangle] < prev_n && reserved[pairs[triangle]])
                pairs[triangle] = -1;
    }
    for (int triangle = 0; triangle < prev_n; ++triangle)
        modelled_before += prev[triangle].world && prev[triangle].modelled;
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        shapes[triangle] = curr[triangle].world && curr[triangle].modelled ? gpu_temporal_twin_shape(&curr[triangle]) : 0;
        modelled_now += shapes[triangle] != 0;
    }
    --mask;
    --face_mask;
    for (int pass = 0; pass < 3; ++pass) {
        const GpuTemporalTriangle *list = pass == 0 ? prev : curr;
        const int count = pass == 0 ? prev_n : curr_n;
        for (int triangle = 0; triangle < count; ++triangle) {
            uint64_t hash = list[triangle].material;
            unsigned slot;
            if (!list[triangle].world || (pass == 2 && source_pairs && source_pairs[triangle] >= 0)) continue;
            hash ^= hash >> 30; hash *= UINT64_C(0xbf58476d1ce4e5b9); hash ^= hash >> 27;
            slot = (unsigned)hash & mask;
            while (table[slot].used && table[slot].material != list[triangle].material)
                slot = (slot + 1) & mask;
            if (pass == 2) {
                if (table[slot].before == 1 && table[slot].now == 1 &&
                    (!reserved || !reserved[table[slot].index]) &&
                    gpu_temporal_same_actor(&prev[table[slot].index], &curr[triangle])) {
                    pairs[triangle] = table[slot].index;
                    trusted[triangle] = 1;
                }
                continue;
            }
            table[slot].used = 1;
            table[slot].material = list[triangle].material;
            if (pass == 0) { ++table[slot].before; table[slot].index = triangle; }
            else ++table[slot].now;
        }
    }

    gpu_temporal_twin_index(faces, face_mask, prev, prev_n, reserved, 0);
    candidate_count = gpu_temporal_twin_candidates(prev, prev_n, curr, curr_n, pairs, candidates);
    /* A unique source shape gives an exact proposed offset even when repeated textures defeated screen matching. */
    if (!candidate_count && modelled_before && modelled_now) {
        memset(table, 0, table_bytes);
        for (int pass = 0; pass < 2; ++pass) {
            const GpuTemporalTriangle *list = pass == 0 ? prev : curr;
            const int count = pass == 0 ? prev_n : curr_n;
            for (int triangle = 0; triangle < count; ++triangle) {
                if (!list[triangle].world || !list[triangle].modelled) continue;
                const uint64_t shape = pass == 0 ? gpu_temporal_twin_shape(&list[triangle]) : shapes[triangle];
                unsigned slot = (unsigned)(shape ^ (shape >> 32)) & mask;
                while (table[slot].used && table[slot].material != shape) slot = (slot + 1) & mask;
                table[slot].used = 1; table[slot].material = shape;
                if (pass == 0) { ++table[slot].before; table[slot].index = triangle; }
                else ++table[slot].now;
            }
        }
        for (int triangle = 0; triangle < curr_n; ++triangle) {
            const uint64_t shape = shapes[triangle];
            if (!shape) continue;
            unsigned slot = (unsigned)(shape ^ (shape >> 32)) & mask;
            while (table[slot].used && table[slot].material != shape) slot = (slot + 1) & mask;
            if (table[slot].before != 1 || table[slot].now != 1) continue;
            const int previous = table[slot].index;
            int proposed[3], known = -1;
            for (int axis = 0; axis < 3; ++axis) proposed[axis] = prev[previous].model[0][axis] - curr[triangle].model[0][axis];
            if (!gpu_temporal_twin_same(&prev[previous], &curr[triangle], proposed)) continue;
            for (int index = 0; index < candidate_count && known < 0; ++index)
                if (!memcmp(candidates[index].shift, proposed, sizeof proposed)) known = index;
            if (known < 0 && candidate_count < GPU_TEMPORAL_TWIN_CANDIDATES) {
                known = candidate_count++;
                memcpy(candidates[known].shift, proposed, sizeof proposed);
                candidates[known].votes = 0;
            }
            if (known >= 0) ++candidates[known].votes;
        }
        int strongest = 0;
        for (int index = 0; index < candidate_count; ++index)
            if (candidates[index].votes > strongest) strongest = candidates[index].votes;
        if (strongest < GPU_TEMPORAL_TWIN_MINIMUM) candidate_count = 0;
    }
    /* No pair proposed a shift (fast turn, repeated textures): ask a few faces against each look-alike. */
    for (int triangle = 0, asked = 0; !candidate_count && triangle < curr_n && asked < 8; ++triangle) {
        if (!curr[triangle].world || !curr[triangle].modelled) continue;
        ++asked;
        for (int previous = 0; previous < prev_n && candidate_count < GPU_TEMPORAL_TWIN_CANDIDATES; ++previous) {
            int proposed[3], known = 0;
            if (!prev[previous].world || !prev[previous].modelled ||
                prev[previous].material != curr[triangle].material) continue;
            for (int axis = 0; axis < 3; ++axis)
                proposed[axis] = prev[previous].model[0][axis] - curr[triangle].model[0][axis];
            if (!gpu_temporal_twin_same(&prev[previous], &curr[triangle], proposed)) continue;
            for (int index = 0; index < candidate_count; ++index)
                known |= !memcmp(candidates[index].shift, proposed, sizeof(proposed));
            if (known) continue;
            memcpy(candidates[candidate_count].shift, proposed, sizeof(proposed));
            candidates[candidate_count++].votes = 1;
        }
    }
    const int source_seed = source_count >= GPU_TEMPORAL_TWIN_MINIMUM && !source_mixed;
    // Every other shift loses all source-confirmed faces. A tie keeps the initial candidate.
    const int decided = source_seed && source_count >= modelled_now - source_count;
    if (source_seed) {
        best_twins = decided ? source_count :
            gpu_temporal_twin_count(faces, face_mask, prev, curr, curr_n, source_shift, NULL, NULL, ++claim_pass, shapes, source_pairs, 0);
        memcpy(best_shift, source_shift, sizeof best_shift);
    }
    const int max_twins = modelled_before < modelled_now ? modelled_before : modelled_now;
    for (int trial = -2; !decided && trial < GPU_TEMPORAL_TWIN_TRIALS && best_twins < max_twins; ++trial) {
        const int *proposed = zero;
        int twins;
        if (trial == -1) proposed = shift;
        if (trial >= 0) {
            int top = -1;
            for (int index = 0; index < candidate_count; ++index)
                if (candidates[index].votes > 0 && (top < 0 || candidates[index].votes > candidates[top].votes))
                    top = index;
            if (top < 0) break;
            candidates[top].votes = -candidates[top].votes;
            proposed = candidates[top].shift;
        }
        if ((trial > -2 && !memcmp(proposed, zero, sizeof(zero))) ||
            (trial >= 0 && !memcmp(proposed, shift, sizeof(zero))) ||
            (source_seed && !memcmp(proposed, source_shift, sizeof(zero)))) continue;
        twins = gpu_temporal_twin_count(faces, face_mask, prev, curr, curr_n, proposed, NULL, NULL, ++claim_pass, shapes, source_pairs, 0);
        if (twins > best_twins) { best_twins = twins; memcpy(best_shift, proposed, sizeof(best_shift)); }
    }
    if (best_twins >= GPU_TEMPORAL_TWIN_MINIMUM) {
        {
            best_twins = gpu_temporal_twin_count(faces, face_mask, prev, curr, curr_n, best_shift, NULL, world_slots, ++claim_pass, shapes, source_pairs, 0);
            for (int triangle = 0; triangle < curr_n; ++triangle) {
                if (source_pairs && source_pairs[triangle] >= 0) continue;
                if (curr[triangle].modelled) pairs[triangle] = -1, trusted[triangle] = 0;
                if (world_slots[triangle] < 0) continue;
                GpuTemporalTwinEntry *entry = &faces[world_slots[triangle]];
                pairs[triangle] = entry->index;
                trusted[triangle] = 1;
                entry->spent = 1;
            }
            /* A vertically carried group may claim faces left by the ordinary object pass. */
            for (int lift_pass = 0; lift_pass < 2; ++lift_pass) {
                for (int index = 0; index <= candidate_count; ++index) {
                    const int *proposed = index < candidate_count ? candidates[index].shift : zero;
                    const int zero_shift = !proposed[0] && !proposed[1] && !proposed[2];
                    const int same_horizontal = proposed[0] == best_shift[0] && proposed[2] == best_shift[2];
                    const int follows_lift = !zero_shift && same_horizontal &&
                        abs(proposed[1]) <= GPU_TEMPORAL_TWIN_OBJECT_REACH && abs(proposed[1]) < abs(best_shift[1]) &&
                        abs(proposed[1] - best_shift[1]) > GPU_TEMPORAL_TWIN_OBJECT_REACH;
                    if (follows_lift != lift_pass) continue;
                    const int rides = zero_shift || follows_lift;
                    int near_camera = 1;
                    for (int axis = 0; axis < 3; ++axis)
                        near_camera &= rides || abs(proposed[axis] - best_shift[axis]) <= GPU_TEMPORAL_TWIN_OBJECT_REACH;
                    if (!near_camera || !memcmp(proposed, best_shift, sizeof(best_shift)) ||
                        gpu_temporal_twin_count(faces, face_mask, prev, curr, curr_n, proposed, pairs,
                                                object_slots, ++claim_pass, shapes, NULL, 0) <
                            GPU_TEMPORAL_TWIN_OBJECT_MINIMUM) continue;
                    for (int triangle = 0; triangle < curr_n; ++triangle) {
                        if (object_slots[triangle] < 0) continue;
                        GpuTemporalTwinEntry *entry = &faces[object_slots[triangle]];
                        pairs[triangle] = entry->index;
                        trusted[triangle] = rides ? 3 : 2;
                        entry->spent = 1;
                    }
                }
            }
        }
        memcpy(shift, best_shift, sizeof(best_shift));
    } else {
        best_twins = 0;
        shift[0] = shift[1] = shift[2] = 0;
    }
    /* The material table and world slots are now free for the fog reservation map and claims. */
    best_twins += gpu_temporal_fog_twins(faces, face_mask, prev, prev_n, curr, curr_n, pairs, trusted,
                                        shift, best_twins, fog_shift, (uint8_t *)table, world_slots);
    return best_twins;
}

static inline int gpu_temporal_mesh_pairs(const GpuTemporalTriangle *prev, int prev_n,
        const GpuTemporalTriangle *curr, int curr_n, const int *matches, int *pairs, int *trusted,
        int *shift, const int *fog_shift) {
    GpuTemporalBuffer storage = {0};
    int twins = gpu_temporal_mesh_pairs_with_storage(prev, prev_n, curr, curr_n, matches, pairs, trusted,
                                                      shift, fog_shift, &storage, NULL);
    free(storage.data);
    return twins;
}

#define GPU_TEMPORAL_SPRITE_DEPTH_RATIO 0.75

typedef struct GpuTemporalSpriteBox {
    double left, top, right, bottom;
} GpuTemporalSpriteBox;

/* A billboard's rectangle from its upper half {x, x+w, x},{y, y, y+h} and lower half {x+w, x, x+w},{y, y+h, y+h}. */
static inline int gpu_temporal_sprite_box(const GpuTemporalTriangle *faces, int count, int first,
                                          GpuTemporalSpriteBox *box) {
    const GpuTemporalTriangle *upper = &faces[first], *lower = upper + 1;
    if (first + 1 >= count || !upper->sprite || upper->sprite != lower->sprite ||
        !gpu_temporal_mesh_known_depth(upper->depth[0]) || !gpu_temporal_mesh_known_depth(upper->depth[1]) ||
        upper->depth[2] != upper->depth[0] || lower->depth[1] != upper->depth[0] ||
        lower->depth[0] != upper->depth[1] || lower->depth[2] != upper->depth[1] ||
        !(upper->x[0] < upper->x[1]) || !(upper->x[2] < lower->x[2]) ||
        !(upper->y[0] < upper->y[2]) || !(lower->y[0] < lower->y[2]) ||
        lower->x[0] != upper->x[1] || lower->y[0] != upper->y[1] ||
        lower->x[1] != upper->x[2] || lower->y[1] != upper->y[2]) return 0;
    if (upper->sprite >= GPU_TEMPORAL_SPRITE_ACTOR_BASE) {
        box->left = (upper->x[0] + upper->x[2]) * 0.5;
        box->right = (upper->x[1] + lower->x[2]) * 0.5;
        box->top = (upper->y[0] + upper->y[1]) * 0.5;
        box->bottom = (upper->y[2] + lower->y[2]) * 0.5;
        return 1;
    }
    if (upper->x[2] != upper->x[0] || lower->x[2] != upper->x[1]) return 0;
    box->left = upper->x[0]; box->top = upper->y[0];
    box->right = upper->x[1]; box->bottom = upper->y[2];
    return 1;
}

typedef struct GpuTemporalSpritePair {
    double distance;
    int now, was;
} GpuTemporalSpritePair;

typedef struct GpuTemporalSpriteCard {
    int first, actor;
    double centre_x, centre_y;
} GpuTemporalSpriteCard;

static inline int gpu_temporal_compare_sprite_card(const void *left, const void *right) {
    const GpuTemporalSpriteCard *a = (const GpuTemporalSpriteCard *)left, *b = (const GpuTemporalSpriteCard *)right;
    return a->actor != b->actor ? (a->actor < b->actor ? -1 : 1) : a->first - b->first;
}

static inline int gpu_temporal_sprite_card_start(const GpuTemporalSpriteCard *cards, int count, int actor) {
    int low = 0, high = count;
    while (low < high) {
        const int middle = low + (high - low) / 2;
        if (cards[middle].actor < actor) low = middle + 1;
        else high = middle;
    }
    return low;
}

enum { GPU_TEMPORAL_POSE_MOTION = 4 };

static inline int gpu_temporal_compare_sprite_pair(const void *left, const void *right) {
    const GpuTemporalSpritePair *a = (const GpuTemporalSpritePair *)left, *b = (const GpuTemporalSpritePair *)right;
    if (a->distance != b->distance) return a->distance < b->distance ? -1 : 1;
    return a->now != b->now ? a->now - b->now : a->was - b->was;
}

/* Billboards are paired by place, not picture: pictures change per animation frame and look-alikes stand side by side.
 * Nearest pairs first, within its own size of where the camera puts the centre and at a like depth. */
static inline void gpu_temporal_mesh_pair_sprites_with_storage(
        const GpuTemporalTriangle *prev, int prev_n,
        const GpuTemporalTriangle *curr, int curr_n,
        const GpuTemporalCamera *camera, int *pairs, int *trusted, int *reverse, GpuTemporalTriangle *from,
        GpuTemporalBuffer *card_buffer, GpuTemporalBuffer *candidate_buffer) {
    GpuTemporalSpritePair *candidates = NULL;
    int before = 0, count = 0, card_count = 0;
    for (int triangle = 0; triangle < prev_n; ++triangle) before += prev[triangle].sprite != 0;
    if (!before) return;
    GpuTemporalSpriteCard *cards = (GpuTemporalSpriteCard *)gpu_temporal_reserve(card_buffer, (size_t)before * sizeof(*cards));
    if (!cards) return;
    for (int triangle = 0; triangle < prev_n; ++triangle) {
        GpuTemporalSpriteBox box;
        if (!gpu_temporal_sprite_box(prev, prev_n, triangle, &box)) continue;
        const GpuTemporalSpriteCard card = {triangle, prev[triangle].sprite & ~GPU_TEMPORAL_SPRITE_KEEP_ART,
            (box.left + box.right) * 0.5, (box.top + box.bottom) * 0.5};
        cards[card_count++] = card;
    }
    if (!card_count) return;
    qsort(cards, (size_t)card_count, sizeof(*cards), gpu_temporal_compare_sprite_card);
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        GpuTemporalSpriteBox now;
        double px = 0.0, py = 0.0, reach;
        if (!gpu_temporal_sprite_box(curr, curr_n, triangle, &now) ||
            !gpu_temporal_camera_project(camera, (float)((now.left + now.right) * 0.5),
                                         (float)((now.top + now.bottom) * 0.5), curr[triangle].depth[0],
                                         &px, &py)) continue;
        reach = now.right - now.left > now.bottom - now.top ? now.right - now.left : now.bottom - now.top;
        const int actor = curr[triangle].sprite & ~GPU_TEMPORAL_SPRITE_KEEP_ART;
        for (int card = gpu_temporal_sprite_card_start(cards, card_count, actor);
             card < card_count && cards[card].actor == actor; ++card) {
            const int previous = cards[card].first;
            double dx, dy, ratio;
            ratio = (double)prev[previous].depth[0] / curr[triangle].depth[0];
            if (ratio < GPU_TEMPORAL_SPRITE_DEPTH_RATIO || ratio > 1.0 / GPU_TEMPORAL_SPRITE_DEPTH_RATIO) continue;
            dx = cards[card].centre_x - px;
            dy = cards[card].centre_y - py;
            if (dx * dx + dy * dy > reach * reach) continue;
            if (count >= GPU_TEMPORAL_MAX_TRIANGLES * 32) return;
            candidates = (GpuTemporalSpritePair *)gpu_temporal_reserve(candidate_buffer, (size_t)(count + 1) * sizeof(*candidates));
            if (!candidates) return;
            candidates[count].distance = dx * dx + dy * dy;
            candidates[count].now = triangle;
            candidates[count++].was = previous;
        }
    }
    if (!count) return;
    qsort(candidates, (size_t)count, sizeof(*candidates), gpu_temporal_compare_sprite_pair);
    for (int index = 0; index < count; ++index) {
        const GpuTemporalSpritePair *pair = &candidates[index];
        int available = 1;
        for (int half = 0; half < 2; ++half) {
            const int other = reverse[pair->was + half];
            if (trusted[pair->now + half] >= 2 || (other >= 0 && trusted[other] >= 2)) available = 0;
        }
        if (!available) continue;
        const GpuTemporalTriangle *now = &curr[pair->now], *was = &prev[pair->was];
        if (!gpu_temporal_camera_pair_valid(&was[0], &now[0]) || !gpu_temporal_camera_pair_valid(&was[1], &now[1])) continue;
        GpuTemporalSpriteBox prior_box, current_box;
        const int preserve = (now->sprite & GPU_TEMPORAL_SPRITE_KEEP_ART) &&
            (now[0].material != was[0].material || now[1].material != was[1].material) &&
            gpu_temporal_sprite_box(prev, prev_n, pair->was, &prior_box) &&
            gpu_temporal_sprite_box(curr, curr_n, pair->now, &current_box);
        for (int half = 0; half < 2; ++half) {
            const int current = pair->now + half, previous = pair->was + half;
            const int old_previous = pairs[current], old_current = reverse[previous];
            if (old_previous >= 0 && old_previous < prev_n && reverse[old_previous] == current)
                reverse[old_previous] = -1;
            if (old_current >= 0 && pairs[old_current] == previous) {
                pairs[old_current] = -1;
                trusted[old_current] = 0;
            }
        }
        for (int half = 0; half < 2; ++half) {
            pairs[pair->now + half] = pair->was + half;
            trusted[pair->now + half] = preserve ? GPU_TEMPORAL_POSE_MOTION : 2;
            reverse[pair->was + half] = pair->now + half;
            if (preserve) {
                const double scale = ((double)now->depth[0] + now->depth[1]) / ((double)was->depth[0] + was->depth[1]);
                /* Leaning keeps the feet fixed. A change of picture height adds or removes padding around the centre. */
                const double x = (was[0].x[2] + was[1].x[2] - scale * (now[0].x[2] + now[1].x[2])) * 0.5;
                const int resized = was->sprite_height && now->sprite_height && was->sprite_height != now->sprite_height;
                const double y = resized
                    ? (prior_box.top + prior_box.bottom - scale * (current_box.top + current_box.bottom)) * 0.5
                    : prior_box.bottom - scale * current_box.bottom;
                GpuTemporalTriangle *start = &from[pair->now + half];
                for (int vertex = 0; vertex < 3; ++vertex) {
                    start->x[vertex] = (float)(x + scale * now[half].x[vertex]);
                    start->y[vertex] = (float)(y + scale * now[half].y[vertex]);
                }
            }
        }
    }
}

static inline void gpu_temporal_mesh_pair_sprites(
        const GpuTemporalTriangle *prev, int prev_n, const GpuTemporalTriangle *curr, int curr_n,
        const GpuTemporalCamera *camera, int *pairs, int *trusted, int *reverse, GpuTemporalTriangle *from) {
    GpuTemporalBuffer cards = {0}, candidates = {0};
    gpu_temporal_mesh_pair_sprites_with_storage(prev, prev_n, curr, curr_n, camera, pairs, trusted, reverse, from,
                                                 &cards, &candidates);
    free(cards.data);
    free(candidates.data);
}

static inline int gpu_temporal_camera_projects(const GpuTemporalCamera *camera, const GpuTemporalTriangle *triangle,
                                               double px[3], double py[3]) {
    for (int vertex = 0; vertex < 3; ++vertex)
        if (!gpu_temporal_mesh_known_depth(triangle->depth[vertex]) ||
            !gpu_temporal_camera_project(camera, triangle->x[vertex], triangle->y[vertex],
                                         triangle->depth[vertex], &px[vertex], &py[vertex])) return 0;
    return 1;
}

static inline int gpu_temporal_camera_coincides(const GpuTemporalTriangle *candidate, const GpuTemporalTriangle *triangle,
                                                const double px[3], const double py[3]) {
    if (candidate->material != triangle->material || !candidate->world || !gpu_temporal_same_actor(candidate,triangle)) return 0;
    for (int vertex = 0; vertex < 3; ++vertex) {
        const double dx = candidate->x[vertex] - px[vertex];
        const double dy = candidate->y[vertex] - py[vertex];
        if (!(dx * dx + dy * dy <= GPU_TEMPORAL_CAMERA_TOLERANCE * GPU_TEMPORAL_CAMERA_TOLERANCE)) return 0;
    }
    return 1;
}

/* A previous same-material face where the camera puts this one marks a wrong pick in the static world, not a moving object. */
static inline int gpu_temporal_camera_rematch(
        const GpuTemporalCamera *camera, const GpuTemporalTriangle *prev,
        int prev_n, const GpuTemporalTriangle *triangle) {
    double px[3], py[3];
    if (!gpu_temporal_camera_projects(camera, triangle, px, py)) return -1;
    for (int candidate = 0; candidate < prev_n; ++candidate)
        if (gpu_temporal_camera_coincides(&prev[candidate], triangle, px, py)) return candidate;
    return -1;
}

#define GPU_TEMPORAL_FACE_CELL 4.0  /* px: a corner within the tolerance of a point lies in at most two cells a side */
#define GPU_TEMPORAL_FACE_FAR 1.0e9 /* px: past this the index is not asked */

/* A frame's world faces by material and the cell of their first corner: the answer of gpu_temporal_camera_rematch, the
 * lowest index that coincides, without its scan of every face, which grew with the square of the faces drawn. */
typedef struct GpuTemporalFaceIndex {
    const GpuTemporalTriangle *faces;
    int count, mask, failed;
    int *head, *next;
    GpuTemporalBuffer *storage;
} GpuTemporalFaceIndex;

static inline uint64_t gpu_temporal_face_bucket(uint64_t material, int64_t column, int64_t row) {
    uint64_t hash = material * 0x9E3779B97F4A7C15ull;
    hash ^= (uint64_t)column * 0xC2B2AE3D27D4EB4Full + (hash << 6) + (hash >> 2);
    hash ^= (uint64_t)row * 0x165667B19E3779F9ull + (hash << 6) + (hash >> 2);
    return hash ^ (hash >> 29);
}

static inline int gpu_temporal_face_indexable(double x, double y) {
    return fabs(x) < GPU_TEMPORAL_FACE_FAR && fabs(y) < GPU_TEMPORAL_FACE_FAR;
}

static inline void gpu_temporal_face_index_free(GpuTemporalFaceIndex *index) {
    if (!index->storage) {
        free(index->head);
        free(index->next);
    }
    memset(index, 0, sizeof(*index));
}

static inline int gpu_temporal_face_index_build(GpuTemporalFaceIndex *index, const GpuTemporalTriangle *faces, int count) {
    int buckets = 1;
    GpuTemporalBuffer *storage = index->storage;
    gpu_temporal_face_index_free(index);
    index->storage = storage;
    while (buckets < 2 * count) buckets <<= 1;
    if (storage) {
        index->head = (int *)gpu_temporal_reserve(storage, ((size_t)buckets + (size_t)(count > 0 ? count : 1)) * sizeof(int));
        index->next = index->head ? index->head + buckets : NULL;
    } else {
        index->head = (int *)malloc((size_t)buckets * sizeof(*index->head));
        index->next = (int *)malloc((size_t)(count > 0 ? count : 1) * sizeof(*index->next));
    }
    if (!index->head || !index->next) {
        gpu_temporal_face_index_free(index);
        index->storage = storage;
        index->failed = 1;
        return 0;
    }
    index->faces = faces;
    index->count = count;
    index->mask = buckets - 1;
    for (int bucket = 0; bucket < buckets; ++bucket) index->head[bucket] = -1;
    for (int face = 0; face < count; ++face) {
        const GpuTemporalTriangle *triangle = &faces[face];
        const double x = triangle->x[0], y = triangle->y[0];
        if (!triangle->world || !gpu_temporal_face_indexable(x, y)) continue;
        const uint64_t bucket = gpu_temporal_face_bucket(triangle->material, (int64_t)floor(x / GPU_TEMPORAL_FACE_CELL),
                                                         (int64_t)floor(y / GPU_TEMPORAL_FACE_CELL)) & (uint64_t)index->mask;
        index->next[face] = index->head[bucket];
        index->head[bucket] = face;
    }
    return 1;
}

/* gpu_temporal_camera_rematch through `index`, made of `faces` on first use. */
static inline int gpu_temporal_camera_rematch_in(GpuTemporalFaceIndex *index, const GpuTemporalTriangle *faces, int count,
                                                 const GpuTemporalCamera *camera, const GpuTemporalTriangle *triangle) {
    double px[3], py[3];
    const double reach = GPU_TEMPORAL_CAMERA_TOLERANCE;
    int best = -1;
    if (index->faces != faces && (index->failed || !gpu_temporal_face_index_build(index, faces, count)))
        return gpu_temporal_camera_rematch(camera, faces, count, triangle);
    if (!gpu_temporal_camera_projects(camera, triangle, px, py)) return -1;
    if (!gpu_temporal_face_indexable(px[0] - reach, py[0] - reach) || !gpu_temporal_face_indexable(px[0] + reach, py[0] + reach))
        return gpu_temporal_camera_rematch(camera, faces, count, triangle);
    const int64_t first_column = (int64_t)floor((px[0] - reach) / GPU_TEMPORAL_FACE_CELL);
    const int64_t last_column = (int64_t)floor((px[0] + reach) / GPU_TEMPORAL_FACE_CELL);
    const int64_t first_row = (int64_t)floor((py[0] - reach) / GPU_TEMPORAL_FACE_CELL);
    const int64_t last_row = (int64_t)floor((py[0] + reach) / GPU_TEMPORAL_FACE_CELL);
    for (int64_t column = first_column; column <= last_column; ++column)
        for (int64_t row = first_row; row <= last_row; ++row) {
            const uint64_t bucket = gpu_temporal_face_bucket(triangle->material, column, row) & (uint64_t)index->mask;
            for (int face = index->head[bucket]; face >= 0; face = index->next[face])
                if ((best < 0 || face < best) && gpu_temporal_camera_coincides(&faces[face], triangle, px, py))
                    best = face;
        }
    return best;
}

typedef struct GpuTemporalMeshEdge {
    int a, b, triangle, direction;
} GpuTemporalMeshEdge;

typedef struct GpuTemporalMeshFace {
    int topology, eligible, matched, queued;
} GpuTemporalMeshFace;

typedef struct GpuTemporalMeshLink {
    int vertex, next;
} GpuTemporalMeshLink;

/* For finite values the keys order and equal as the floats do: -0 is +0. */
static inline uint32_t gpu_temporal_mesh_float_key(float value) {
    uint32_t bits;
    if (value == 0.0f) value = 0.0f;
    memcpy(&bits, &value, sizeof(bits));
    return bits & 0x80000000u ? ~bits : bits | 0x80000000u;
}

static inline uint64_t gpu_temporal_mesh_pair_key(float first, float second) {
    return (uint64_t)gpu_temporal_mesh_float_key(first) << 32 | gpu_temporal_mesh_float_key(second);
}

#define GPU_TEMPORAL_MESH_RADIX_BITS 11
#define GPU_TEMPORAL_MESH_RADIX_DIGITS ((64 + GPU_TEMPORAL_MESH_RADIX_BITS - 1) / GPU_TEMPORAL_MESH_RADIX_BITS)
#define GPU_TEMPORAL_MESH_RADIX_BUCKETS (1 << GPU_TEMPORAL_MESH_RADIX_BITS)

/* Orders `order` by keys[order[i]], equal keys keeping their order. A digit that is the same everywhere costs no pass. */
static inline void gpu_temporal_mesh_radix(const uint64_t *keys, int *order, int *spare, int count) {
    uint32_t counts[GPU_TEMPORAL_MESH_RADIX_DIGITS][GPU_TEMPORAL_MESH_RADIX_BUCKETS];
    const uint64_t mask = GPU_TEMPORAL_MESH_RADIX_BUCKETS - 1;
    int *from = order, *to = spare;
    if (count < 2) return;
    memset(counts, 0, sizeof(counts));
    for (int index = 0; index < count; ++index) {
        const uint64_t key = keys[order[index]];
        for (int digit = 0; digit < GPU_TEMPORAL_MESH_RADIX_DIGITS; ++digit)
            ++counts[digit][(key >> (digit * GPU_TEMPORAL_MESH_RADIX_BITS)) & mask];
    }
    for (int digit = 0; digit < GPU_TEMPORAL_MESH_RADIX_DIGITS; ++digit) {
        const int shift = digit * GPU_TEMPORAL_MESH_RADIX_BITS;
        uint32_t *bucket = counts[digit];
        uint32_t start = 0;
        int *swap;
        if (bucket[(keys[from[0]] >> shift) & mask] == (uint32_t)count) continue;
        for (int value = 0; value < GPU_TEMPORAL_MESH_RADIX_BUCKETS; ++value) {
            const uint32_t held = bucket[value];
            bucket[value] = start;
            start += held;
        }
        for (int index = 0; index < count; ++index) {
            const int item = from[index];
            to[bucket[(keys[item] >> shift) & mask]++] = item;
        }
        swap = from; from = to; to = swap;
    }
    if (from != order) memcpy(order, from, (size_t)count * sizeof(*order));
}

/* Orders by `major`, then by `minor`, then by the place in `order` on entry. */
static inline void gpu_temporal_mesh_sort(const uint64_t *major, const uint64_t *minor, int *order, int *spare,
                                          int count) {
    gpu_temporal_mesh_radix(minor, order, spare, count);
    gpu_temporal_mesh_radix(major, order, spare, count);
}

static inline unsigned gpu_temporal_position_bit(uint64_t position) {
    return (unsigned)gpu_temporal_face_bucket(position, 0, 0) & 16383u;
}

static inline int gpu_temporal_mesh_root(GpuTemporalMeshNodes *nodes, int corner) {
    int root = corner;
    while (nodes->parent[root] != root) root = nodes->parent[root];
    while (nodes->parent[corner] != corner) {
        const int next = nodes->parent[corner];
        nodes->parent[corner] = root;
        corner = next;
    }
    return root;
}

static inline void gpu_temporal_mesh_union(GpuTemporalMeshNodes *nodes,
                                            int left, int right) {
    int a = gpu_temporal_mesh_root(nodes, left);
    int b = gpu_temporal_mesh_root(nodes, right);
    if (a == b) return;
    if (nodes->depth[a] > 0.0f && nodes->depth[b] > 0.0f &&
        nodes->depth[a] != nodes->depth[b]) return;
    if (nodes->size[a] < nodes->size[b]) { const int swap = a; a = b; b = swap; }
    nodes->parent[b] = a;
    nodes->size[a] += nodes->size[b];
    nodes->held[a] |= nodes->held[b];
    nodes->conflict[a] |= nodes->conflict[b];
    if (nodes->depth[a] == 0.0f) nodes->depth[a] = nodes->depth[b];
}

typedef struct GpuTemporalPointGroup {
    uint64_t position;
    uint32_t depth;
    uint16_t last[2];
} GpuTemporalPointGroup;

/* Point groups are disjoint before edge welding, so only the order within each exact group matters. */
static inline int gpu_temporal_mesh_weld_points(GpuTemporalMeshNodes *nodes, const uint64_t *position,
                                                const uint64_t *depth, const int *order, const int *trusted,
                                                int count, GpuTemporalBuffer *storage) {
    if (count < 2) return 1;
    if (count > GPU_TEMPORAL_MAX_TRIANGLES * 3) return 0;
    unsigned capacity = 1;
    while (capacity < (unsigned)count * 2u) capacity <<= 1;
    const size_t bytes = (size_t)capacity * sizeof(GpuTemporalPointGroup);
    GpuTemporalPointGroup *groups = (GpuTemporalPointGroup *)gpu_temporal_reserve(storage, bytes);
    if (!groups) return 0;
    memset(groups, 0, bytes);
    const unsigned mask = capacity - 1u;
    for (int point = 0; point < count; ++point) {
        const int corner = order[point];
        if ((unsigned)corner >= UINT16_MAX || depth[corner] > UINT32_MAX) return 0;
        const uint64_t xy = position[corner];
        const uint32_t z = (uint32_t)depth[corner];
        unsigned slot = (unsigned)gpu_temporal_face_bucket(xy, (int64_t)z, 0) & mask;
        int probes = 0;
        GpuTemporalPointGroup *group = &groups[slot];
        while ((group->last[0] || group->last[1]) && (group->position != xy || group->depth != z)) {
            if (++probes == GPU_TEMPORAL_MAX_PROBES) return 0;
            slot = (slot + 1u) & mask;
            group = &groups[slot];
        }
        group->position = xy;
        group->depth = z;
        const int rides = trusted[corner / 3] == 3;
        if (group->last[rides]) gpu_temporal_mesh_union(nodes, group->last[rides] - 1, corner);
        group->last[rides] = (uint16_t)(corner + 1);
    }
    return 1;
}

static inline void gpu_temporal_mesh_weld_sorted_points(GpuTemporalMeshNodes *nodes, const uint64_t *position,
                                                        const uint64_t *depth, int *order, int *spare,
                                                        const int *trusted, int count) {
    gpu_temporal_mesh_sort(position, depth, order, spare, count);
    for (int point = 0, last[2] = {-1, -1}; point < count; ++point) {
        const int corner = order[point];
        const int rides = trusted[corner / 3] == 3;
        if (point && (position[corner] != position[order[point - 1]] || depth[corner] != depth[order[point - 1]]))
            last[0] = last[1] = -1;
        if (last[rides] >= 0) gpu_temporal_mesh_union(nodes, last[rides], corner);
        last[rides] = corner;
    }
}

static inline int gpu_temporal_mesh_valid(const GpuTemporalTriangle *triangle) {
    return gpu_temporal_valid(triangle, NULL, NULL);
}

static inline int gpu_temporal_mesh_topology(const GpuTemporalTriangle *triangle) {
    if (!triangle->world) return 0;
    for (int vertex = 0; vertex < 3; ++vertex)
        if (!gpu_temporal_finite(triangle->x[vertex]) ||
            !gpu_temporal_finite(triangle->y[vertex])) return 0;
    return 1;
}

/* The renderer's signed-w faces follow the camera in a separate presentation path. */
static inline int gpu_temporal_mesh_near(const GpuTemporalTriangle *triangle) {
    return triangle->world && !triangle->sprite &&
        triangle->q[0] == -1.0f && triangle->q[1] == -1.0f && triangle->q[2] == -1.0f;
}

static inline int gpu_temporal_near_share(const GpuTemporalTriangle *from, int vertex,
                                          double *nx, double *ny, double *weight) {
    if (!(from->near_shared & (1u << vertex))) return 0;
    *nx = from->x[vertex];
    *ny = from->y[vertex];
    *weight = from->w[vertex] != 0.0f ? from->w[vertex] : 1.0;
    return 1;
}

static inline int gpu_temporal_mesh_known_depth(float depth) {
    /* SZ=65535 may be a saturated distant projection, not a shared 3D point. */
    return gpu_temporal_finite(depth) && depth > 0.0f && depth < 65535.0f;
}

static inline int gpu_temporal_mesh_depth_compatible(
        const GpuTemporalTriangle *triangles, int a, int b) {
    const float da = triangles[a / 3].depth[a % 3];
    const float db = triangles[b / 3].depth[b % 3];
    return !gpu_temporal_mesh_known_depth(da) ||
           !gpu_temporal_mesh_known_depth(db) || da == db;
}

static inline int gpu_temporal_mesh_group_depth_compatible(
        GpuTemporalMeshNodes *nodes, int a, int b) {
    const int ra = gpu_temporal_mesh_root(nodes, a);
    const int rb = gpu_temporal_mesh_root(nodes, b);
    if (nodes->depth[ra] == 0.0f || nodes->depth[rb] == 0.0f ||
        nodes->depth[ra] == nodes->depth[rb]) return 1;
    /* An unknown corner must not bridge two known-depth surfaces: keep the groups distinct and pin the endpoints. */
    nodes->held[ra] = nodes->held[rb] = 1;
    nodes->conflict[ra] = nodes->conflict[rb] = 1;
    return 0;
}

static inline int gpu_temporal_mesh_compare_connection(const void *left,
                                                       const void *right) {
    const GpuTemporalMeshEdge *a = (const GpuTemporalMeshEdge *)left;
    const GpuTemporalMeshEdge *b = (const GpuTemporalMeshEdge *)right;
    if (a->a != b->a) return a->a < b->a ? -1 : 1;
    return a->b < b->b ? -1 : a->b > b->b ? 1 : 0;
}

static inline int gpu_temporal_mesh_has_connection(
        const GpuTemporalMeshEdge *edges, int count, int a, int b) {
    int lo = 0, hi = count;
    if (a > b) { const int swap = a; a = b; b = swap; }
    while (lo < hi) {
        const int middle = lo + (hi - lo) / 2;
        const GpuTemporalMeshEdge *edge = &edges[middle];
        if (edge->a < a || (edge->a == a && edge->b < b)) lo = middle + 1;
        else hi = middle;
    }
    return lo < count && edges[lo].a == a && edges[lo].b == b;
}

/* A-M/M-B plus A-B is a T junction when collinear and depth agrees projectively: pin the three groups, since independent
 * lerps need not keep M on the long edge. Degree is bounded to 16. */
static inline void gpu_temporal_mesh_anchor_junctions(
        const GpuTemporalTriangle *curr, int vertex_count,
        GpuTemporalMeshNodes *nodes, GpuTemporalMeshEdge *edges, int edge_count,
        GpuTemporalMeshLink *links, GpuTemporalMeshStats *stats) {
    int link_count = 0;
    for (int index = 0; index < edge_count; ++index) {
        int a = gpu_temporal_mesh_root(nodes, edges[index].a);
        int b = gpu_temporal_mesh_root(nodes, edges[index].b);
        if (a > b) { const int swap = a; a = b; b = swap; }
        edges[index].a = a; edges[index].b = b;
    }
    qsort(edges, (size_t)edge_count, sizeof(*edges), gpu_temporal_mesh_compare_connection);
    for (int index = 0; index < edge_count; ++index) {
        const int a = edges[index].a, b = edges[index].b;
        if (a == b || (index && a == edges[index - 1].a && b == edges[index - 1].b)) continue;
        links[link_count].vertex = b; links[link_count].next = nodes->link[a];
        nodes->link[a] = link_count++;
        links[link_count].vertex = a; links[link_count].next = nodes->link[b];
        nodes->link[b] = link_count++;
    }
    for (int middle = 0; middle < vertex_count; ++middle) {
        int neighbors[16], degree = 0;
        double mx, my;
        if (nodes->parent[middle] != middle || nodes->depth[middle] <= 0.0f) continue;
        for (int link = nodes->link[middle]; link >= 0; link = links[link].next) {
            if (degree == 16) { ++degree; break; }
            neighbors[degree++] = links[link].vertex;
        }
        if (degree > 16) continue;
        mx = curr[middle / 3].x[middle % 3];
        my = curr[middle / 3].y[middle % 3];
        for (int first = 0; first < degree; ++first) for (int second = first + 1; second < degree; ++second) {
            const int a = neighbors[first], b = neighbors[second];
            double ax, ay, dx, dy, length2, parameter, cross, expected_depth;
            if (nodes->depth[a] <= 0.0f || nodes->depth[b] <= 0.0f ||
                !gpu_temporal_mesh_has_connection(edges, edge_count, a, b)) continue;
            ax = curr[a / 3].x[a % 3]; ay = curr[a / 3].y[a % 3];
            dx = (double)curr[b / 3].x[b % 3] - ax;
            dy = (double)curr[b / 3].y[b % 3] - ay;
            length2 = dx * dx + dy * dy;
            if (length2 <= 0.0) continue;
            parameter = ((mx - ax) * dx + (my - ay) * dy) / length2;
            if (parameter <= 0.000001 || parameter >= 0.999999) continue;
            cross = (mx - ax) * dy - (my - ay) * dx;
            if (cross * cross > length2 / (32.0 * 32.0)) continue;
            expected_depth = 1.0 / ((1.0 - parameter) / nodes->depth[a] + parameter / nodes->depth[b]);
            if (fabs(expected_depth - nodes->depth[middle]) > 2.0) continue;
            nodes->held[a] = nodes->held[middle] = nodes->held[b] = 1;
            if (stats) ++stats->anchored_junctions;
        }
    }
}

#define GPU_TEMPORAL_CAMERA_MAX_MOTION 1024.0

#define GPU_TEMPORAL_MIN_WEIGHT 0.02

/* Camera motion has no search window: any finite weighted corner is usable, gpu_temporal_mesh_facing skips the rest. */
static inline int gpu_temporal_mesh_camera_safe(const GpuTemporalTriangle *curr,
                                                const GpuTemporalTriangle *from) {
    (void)curr;
    for (int vertex = 0; vertex < 3; ++vertex)
        if (!gpu_temporal_finite(from->x[vertex]) || !gpu_temporal_finite(from->y[vertex]) ||
            !gpu_temporal_finite(from->w[vertex])) return 0;
    return 1;
}

/* The game culls back faces, so a lerped face with flipped winding or a corner behind the viewer was not visible yet. */
static inline int gpu_temporal_mesh_facing(const GpuTemporalTriangle *curr,
                                           const GpuTemporalTriangle *lerped) {
    const double now = gpu_temporal_area(curr), then = gpu_temporal_area(lerped);
    for (int vertex = 0; vertex < 3; ++vertex)
        if (lerped->w[vertex] != 0.0f && lerped->w[vertex] < GPU_TEMPORAL_MIN_WEIGHT) return 0;
    return now == 0.0 || (now < 0.0) == (then < 0.0);
}

/* The determinant of the three (x*w,y*w,w) rows keeps its sign when a corner crosses the camera plane. */
static inline int gpu_temporal_near_orientation(const float *place, int stride) {
    const float *a = place, *b = place + stride, *c = place + 2 * stride;
    for (int i = 0; i < 3; ++i) {
        const float *point = place + i * stride;
        if (!gpu_temporal_finite(point[0]) || !gpu_temporal_finite(point[1]) ||
            !gpu_temporal_finite(point[2]) || point[2] == 0.0f) return 0;
    }
    const double area = ((double)b[0] - a[0]) * ((double)c[1] - a[1]) -
                        ((double)c[0] - a[0]) * ((double)b[1] - a[1]);
    const double determinant = area * a[2] * b[2] * c[2];
    return (determinant > 0.0) - (determinant < 0.0);
}

static inline int gpu_temporal_near_phase_facing(const float *source, const float *phase, int stride) {
    const int orientation = gpu_temporal_near_orientation(source, stride);
    return orientation && orientation == gpu_temporal_near_orientation(phase, stride) &&
           (phase[2] > 0.0f || phase[stride + 2] > 0.0f || phase[2 * stride + 2] > 0.0f);
}

static inline int gpu_temporal_phase_facing(const GpuTemporalTriangle *source,
                                             const GpuTemporalTriangle *phase, int bounded_turn) {
    if (bounded_turn) {
        if (!gpu_temporal_mesh_camera_safe(source, phase)) return 0;
        for (int vertex = 0; vertex < 3; ++vertex)
            if (!gpu_temporal_finite(phase->q[vertex])) return 0;
    }
    return gpu_temporal_mesh_facing(source, phase);
}

static inline void gpu_temporal_mesh_write_triangle(
        const GpuTemporalTriangle *current, int triangle,
        GpuTemporalMeshNodes *nodes, GpuTemporalTriangle *out) {
    for (int vertex = 0; vertex < 3; ++vertex) {
        const int root = gpu_temporal_mesh_root(nodes, triangle * 3 + vertex);
        if (nodes->camera[root] && nodes->weight[root] != 0.0) {
            out->x[vertex] = (float)nodes->nx[root];
            out->y[vertex] = (float)nodes->ny[root];
            const float weight = (float)nodes->weight[root];
            out->w[vertex] = weight == 1.0f ? 0.0f : weight;
            continue;
        }
        out->x[vertex] = (float)((double)current->x[vertex] + nodes->dx[root]);
        out->y[vertex] = (float)((double)current->y[vertex] + nodes->dy[root]);
        out->w[vertex] = 0.0f;
    }
}

/* Returns the number of current triangles with retained XY or texture-q motion. `from` has current indexing and starts as
 * current. Only a matched face gets its own prior q. HUD, invalid inputs and allocation failure hold. Stats count unique
 * eligible vertex groups, except propagated_vertices (unmatched corners receiving shared motion). */
typedef struct GpuTemporalPairJob {
    const int *matches, *fog_shift, *source_pairs;
    int *pairs, *trusted, *shift;
    GpuTemporalBuffer *storage;
    int twins;
} GpuTemporalPairJob;

typedef struct GpuTemporalCameraJob {
    const GpuTemporalTriangle *prev, *curr;
    int prev_n, curr_n;
    const int *pairs, *trusted, *shift;
    const GpuTemporalCamera *prior, *hint;
    const GpuTemporalMeshIndices *indices;
    GpuTemporalBuffer *scratch;
    int stationary, fitted, inverted;
    GpuTemporalCamera *camera, *forward;
    GpuTemporalFaceIndex *rematch_index;
    int *rematches;
    GpuTemporalPairJob *pairing;
} GpuTemporalCameraJob;

enum { GPU_REMATCH_UNKNOWN = -2, GPU_REMATCH_PENDING = -3 };

static inline void gpu_temporal_camera_job_run(GpuTemporalCameraJob *job) {
    if (job->pairing) {
        GpuTemporalPairJob *pairing = job->pairing;
        pairing->twins = gpu_temporal_mesh_pairs_with_storage(job->prev, job->prev_n, job->curr, job->curr_n,
            pairing->matches, pairing->pairs, pairing->trusted, pairing->shift, pairing->fog_shift,
            pairing->storage, pairing->source_pairs);
        return;
    }
    if (job->rematches) {
        for (int face = 0; face < job->prev_n; ++face) {
            if (job->rematches[face] != GPU_REMATCH_PENDING) continue;
            job->rematches[face] = gpu_temporal_camera_rematch_in(job->rematch_index, job->curr, job->curr_n,
                                                                 job->forward, &job->prev[face]);
        }
        return;
    }
    GpuTemporalCamera *camera = job->camera;
    job->fitted = gpu_temporal_camera_fit(job->prev, job->prev_n, job->curr, job->curr_n, job->pairs, job->trusted,
        job->prior, camera, job->scratch, job->stationary, job->hint, job->shift, job->indices);
    memcpy(camera->shift, job->shift, sizeof(camera->shift));
    if (!job->fitted) return;
    const double scale = camera->stationary ? 1.0 : camera->pose_exact ? camera->scale :
        gpu_temporal_camera_depth_scale(camera, job->prev, job->prev_n, job->curr, job->curr_n, job->pairs,
                                        job->trusted, job->scratch);
    if (scale > 0.0) {
        camera->scale = scale;
        job->inverted = gpu_temporal_camera_invert(camera, job->forward);
    }
}

/* `departed*` have previous indexing and may be NULL: a previous face the game no longer submits is flagged and given its
 * path's two ends (a shared corner takes the current face's path). The flag is 2 for a corner without depth: it stays put. */
static inline int gpu_temporal_mesh_prepare_scene_with_pose(
        const GpuTemporalTriangle *prev, int prev_n,
        const GpuTemporalTriangle *curr, int curr_n,
        const int *matches, GpuTemporalTriangle *from,
        GpuTemporalMeshStats *stats,
        GpuTemporalTriangle *departed_from, GpuTemporalTriangle *departed_to, int *departed,
        GpuTemporalCamera *prior, GpuTemporalMeshWorkspace *workspace, const int *fog_shift, int known_stationary,
        float stationary_motion_floor, const GpuTemporalViewPose *before_view, const GpuTemporalViewPose *now_view,
        const int *source_pairs, const GpuTemporalMeshIndices *indices) {
    GpuTemporalMeshWorkspace local = {0};
    GpuTemporalMeshWorkspace *work = workspace ? workspace : &local;
    GpuTemporalMeshNodes node_arrays, *nodes = &node_arrays;
    uint64_t *major = NULL, *minor = NULL;
    int *order = NULL, *spare = NULL;
    GpuTemporalMeshEdge *edges = NULL;
    GpuTemporalMeshFace *faces = NULL;
    GpuTemporalMeshLink *links = NULL;
    GpuTemporalCornerEntry *corners = NULL;
    int *queue = NULL, *reverse = NULL, *pairs = NULL, *trusted = NULL;
    int point_count = 0, edge_count = 0, queue_head = 0, queue_tail = 0;
    uint64_t unknown_positions[256] = {0};
    int queue_count = 0, moving_triangles = 0;
    int vertex_count, has_camera = 0, has_forward = 0, twins = 0;
    int shift[3] = {0, 0, 0};
    unsigned corner_mask = 1;
    GpuTemporalCamera camera, forward, pose_hint;
    int have_pose_hint = 0;
    GpuTemporalFaceIndex prev_faces, curr_faces;
    memset(&prev_faces, 0, sizeof(prev_faces));
    memset(&curr_faces, 0, sizeof(curr_faces));
    prev_faces.storage = &work->face_tables[0];
    curr_faces.storage = &work->face_tables[1];
    if (stats) memset(stats, 0, sizeof(*stats));
    if (!departed_to || !departed_from) departed = NULL;
    if (departed && prev)
        for (int triangle = 0; triangle < prev_n; ++triangle) departed[triangle] = 0;
    if (!curr || !from || curr_n <= 0) return 0;
    memmove(from, curr, (size_t)curr_n * sizeof(*curr));
    if (!prev || !matches || prev_n <= 0 ||
        curr_n > GPU_TEMPORAL_MAX_TRIANGLES ||
        prev_n > GPU_TEMPORAL_MAX_TRIANGLES) return 0;
    vertex_count = curr_n * 3;
    if (!gpu_temporal_mesh_reserve_nodes(&work->nodes, nodes, vertex_count)) return 0;
    const int parallel = curr_n >= 2048 && work->dispatch_camera && work->join_camera;
    const int parallel_departures = parallel && departed && prev_n >= 2048;
    const size_t keys_bytes = (size_t)vertex_count * (2 * sizeof(*major) + 2 * sizeof(*order));
    const size_t bytes = keys_bytes + (size_t)vertex_count * (sizeof(*edges) + 2 * sizeof(*links)) +
                         (size_t)curr_n * (sizeof(*faces) + 3 * sizeof(int)) +
                         (size_t)prev_n * (parallel_departures ? 2u : 1u) * sizeof(int);
    major = (uint64_t *)gpu_temporal_reserve(&work->arrays, bytes);
    if (!major) {
        if (!workspace) gpu_temporal_mesh_workspace_release(&local);
        return 0;
    }
    edges = (GpuTemporalMeshEdge *)((char *)major + keys_bytes);
    links = (GpuTemporalMeshLink *)(edges + vertex_count);
    faces = (GpuTemporalMeshFace *)(links + 2 * vertex_count);
    memset(faces, 0, (size_t)curr_n * sizeof(*faces));
    queue = (int *)(faces + curr_n);
    pairs = queue + curr_n;
    trusted = pairs + curr_n;
    reverse = trusted + curr_n;
    minor = major + vertex_count;
    order = (int *)(minor + vertex_count);
    spare = order + vertex_count;

    if (prior) memcpy(shift, prior->shift, sizeof(shift));
    /* Pairing writes only its tables, pairs, trusted and shift. The first weld consumes trusted. */
    GpuTemporalPairJob pairing = {matches, fog_shift, source_pairs, pairs, trusted, shift, &work->pair_tables, 0};
    GpuTemporalCameraJob job = {prev, curr, prev_n, curr_n, pairs, trusted, shift, prior,
        NULL, indices, &work->camera_samples, known_stationary, 0, 0, &camera, &forward,
        NULL, NULL, &pairing};
    if (parallel) work->dispatch_camera(&job);
    else gpu_temporal_camera_job_run(&job);
    memset(nodes->dx, 0, nodes->clear_bytes);
    for (int corner = 0; corner < vertex_count; ++corner) {
        nodes->parent[corner] = corner;
        nodes->size[corner] = 1;
        nodes->first[corner] = -1;
        nodes->link[corner] = -1;
        if (gpu_temporal_mesh_known_depth(curr[corner / 3].depth[corner % 3]))
            nodes->depth[corner] = curr[corner / 3].depth[corner % 3];
    }
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        const GpuTemporalTriangle *t = &curr[triangle];
        faces[triangle].topology = gpu_temporal_mesh_topology(t);
        faces[triangle].eligible = indices ? indices->now->cell_x[triangle] != INT_MIN : gpu_temporal_mesh_valid(t);
        if (!faces[triangle].topology) continue;
        for (int vertex = 0; vertex < 3; ++vertex) {
            const int next = (vertex + 1) % 3;
            GpuTemporalMeshEdge *edge = &edges[edge_count++];
            int a = vertex, b = next;
            edge->direction = 1;
            if (t->x[a] > t->x[b] || (t->x[a] == t->x[b] && t->y[a] > t->y[b])) {
                a = next; b = vertex; edge->direction = -1;
            }
            edge->a = triangle * 3 + a; edge->b = triangle * 3 + b;
            edge->triangle = triangle;
            if (gpu_temporal_mesh_known_depth(t->depth[vertex])) {
                const int corner = triangle * 3 + vertex;
                major[corner] = gpu_temporal_mesh_pair_key(t->x[vertex], t->y[vertex]);
                minor[corner] = gpu_temporal_mesh_float_key(t->depth[vertex]);
                order[point_count++] = corner;
            } else {
                const unsigned bit = gpu_temporal_position_bit(gpu_temporal_mesh_pair_key(t->x[vertex], t->y[vertex]));
                unknown_positions[bit / 64] |= UINT64_C(1) << (bit % 64);
            }
        }
    }

    if (parallel) work->join_camera();
    twins = pairing.twins;
    job.pairing = NULL;
    if (!known_stationary && twins >= GPU_TEMPORAL_TWIN_MINIMUM && before_view && now_view)
        have_pose_hint = gpu_temporal_camera_from_views(before_view, now_view, shift, &pose_hint);
    job.hint = have_pose_hint ? &pose_hint : NULL;
    /* The camera reads confirmed pairs until welding finishes. Join before any rematching. */
    if (parallel) work->dispatch_camera(&job);
    else gpu_temporal_camera_job_run(&job);
    if (!gpu_temporal_mesh_weld_points(nodes, major, minor, order, trusted, point_count, &work->point_groups)) {
        /* Exact point unions already made by the fast path are idempotent. */
        gpu_temporal_mesh_weld_sorted_points(nodes, major, minor, order, spare, trusted, point_count);
    }
    /* Known endpoints already share their exact point group. Keep every incidence at an unknown position. */
    int candidates = 0;
    if (point_count < edge_count) for (int edge = 0; edge < edge_count; ++edge) {
        const int a = edges[edge].a, b = edges[edge].b;
        major[edge] = gpu_temporal_mesh_pair_key(curr[a / 3].x[a % 3], curr[a / 3].y[a % 3]);
        minor[edge] = gpu_temporal_mesh_pair_key(curr[b / 3].x[b % 3], curr[b / 3].y[b % 3]);
        const unsigned left = gpu_temporal_position_bit(major[edge]), right = gpu_temporal_position_bit(minor[edge]);
        if (((unknown_positions[left / 64] >> (left % 64)) | (unknown_positions[right / 64] >> (right % 64))) & 1u)
            order[candidates++] = edge;
    }
    gpu_temporal_mesh_sort(major, minor, order, spare, candidates);
    for (int first = 0; first < candidates;) {
        int end = first + 1;
        while (end < candidates && major[order[first]] == major[order[end]] && minor[order[first]] == minor[order[end]])
            ++end;
        if (end - first == 2) {
            const GpuTemporalMeshEdge *a = &edges[order[first]], *b = &edges[order[first + 1]];
            if (a->triangle != b->triangle && a->direction != b->direction &&
                (trusted[a->triangle] == 3) == (trusted[b->triangle] == 3) &&
                gpu_temporal_mesh_depth_compatible(curr, a->a, b->a) &&
                gpu_temporal_mesh_depth_compatible(curr, a->b, b->b)) {
                const int compatible_a = gpu_temporal_mesh_group_depth_compatible(nodes, a->a, b->a);
                const int compatible_b = gpu_temporal_mesh_group_depth_compatible(nodes, a->b, b->b);
                if (!compatible_a || !compatible_b) {
                    /* Reject the edge atomically: pinning one endpoint would let the other separate. */
                    const int endpoints[4] = {a->a, a->b, b->a, b->b};
                    for (int endpoint = 0; endpoint < 4; ++endpoint) {
                        const int root = gpu_temporal_mesh_root(nodes, endpoints[endpoint]);
                        nodes->held[root] = nodes->conflict[root] = 1;
                    }
                    first = end;
                    continue;
                }
                gpu_temporal_mesh_union(nodes, a->a, b->a);
                gpu_temporal_mesh_union(nodes, a->b, b->b);
            }
        }
        first = end;
    }

    /* Incidence lists after welding bound propagation: each group is pinned once. */
    for (int corner = 0; corner < vertex_count; ++corner) {
        int root;
        if (!faces[corner / 3].topology) continue;
        root = gpu_temporal_mesh_root(nodes, corner);
        nodes->next[corner] = nodes->first[root];
        nodes->first[root] = corner;
        if (!faces[corner / 3].eligible) {
            if (gpu_temporal_mesh_near(&curr[corner / 3]) && gpu_temporal_mesh_known_depth(curr[corner / 3].depth[corner % 3])) {
                nodes->near_anchor[root] = 1;
                continue;
            }
            /* A collapsed rider edge cannot open while its endpoints share a node. */
            if (trusted[corner / 3] == 3) {
                const int first = corner - corner % 3;
                const int a = gpu_temporal_mesh_root(nodes, first);
                const int b = gpu_temporal_mesh_root(nodes, first + 1);
                const int c = gpu_temporal_mesh_root(nodes, first + 2);
                if (a == b || a == c || b == c) continue;
            }
            nodes->held[root] = 1;
        }
    }
    if (parallel) work->join_camera();
    has_camera = job.fitted;
    has_forward = job.inverted;
    if (prior) {
        if (has_camera) *prior = camera;
        else prior->inliers = 0;
    }
    if (stats) stats->twin_faces = twins;
    if (stats) {
        stats->camera_samples = camera.samples;
        stats->camera_inliers = has_camera ? camera.inliers : 0;
        stats->camera_pose = camera.pose_exact ? 2 : camera.pose_seed;
    }
    if (!has_camera) {
        if (fog_shift) for (int triangle = 0; triangle < curr_n; ++triangle) {
            const int previous = pairs[triangle];
            if (trusted[triangle] == 1 && previous >= 0 && previous < prev_n &&
                prev[previous].material != curr[triangle].material) {
                pairs[triangle] = -1;
                trusted[triangle] = 0;
            }
        }
        gpu_temporal_mesh_anchor_junctions(curr, vertex_count, nodes, edges, edge_count, links, stats);
    } else {
        for (int triangle = 0; triangle < prev_n; ++triangle) reverse[triangle] = -1;
        for (int triangle = 0; triangle < curr_n; ++triangle)
            if (pairs[triangle] >= 0 && pairs[triangle] < prev_n) reverse[pairs[triangle]] = triangle;
        gpu_temporal_mesh_pair_sprites_with_storage(prev, prev_n, curr, curr_n, &camera, pairs, trusted, reverse, from,
                                                     &work->sprite_cards, &work->sprite_candidates);
    }
    if (parallel_departures && has_forward) {
        int *rematches = reverse + prev_n;
        int pending = 0;
        for (int face = 0; face < prev_n; ++face) {
            const int candidate = prev[face].world && reverse[face] < 0;
            rematches[face] = candidate ? GPU_REMATCH_PENDING : GPU_REMATCH_UNKNOWN;
            pending += candidate;
        }
        /* Both threads may read this index. Build it before dispatch, never lazily on either reader. */
        if (pending >= 64 && gpu_temporal_face_index_build(&curr_faces, curr, curr_n)) {
            job.rematch_index = &curr_faces;
            job.rematches = rematches;
            work->dispatch_camera(&job);
        }
    }
    for (int triangle = 0; triangle < curr_n; ++triangle) {
        int previous = has_camera ? pairs[triangle] : matches[triangle];
        int dynamic = !has_camera, aliased = 0;
        if (!faces[triangle].eligible || previous < 0 || previous >= prev_n ||
            (has_camera ? !gpu_temporal_camera_pair_indexed(&prev[previous], &curr[triangle], indices, previous, triangle)
                        : !gpu_temporal_mesh_valid(&prev[previous]) ||
                          !gpu_temporal_compatible(&prev[previous], &curr[triangle]))) continue;
        if (has_camera && trusted[triangle] >= 2) dynamic = 1;
        for (int vertex = 0; vertex < 3 && !dynamic; ++vertex) {
            double px, py;
            if (!gpu_temporal_mesh_known_depth(curr[triangle].depth[vertex]) ||
                !gpu_temporal_camera_project(&camera, curr[triangle].x[vertex],
                                             curr[triangle].y[vertex],
                                             curr[triangle].depth[vertex], &px, &py)) {
                dynamic = 1;
                break;
            }
            px -= prev[previous].x[vertex]; py -= prev[previous].y[vertex];
            dynamic = px * px + py * py >
                      GPU_TEMPORAL_CAMERA_TOLERANCE * GPU_TEMPORAL_CAMERA_TOLERANCE;
        }
        if (has_camera && dynamic && trusted[triangle] == 1 &&
            prev[previous].material != curr[triangle].material) {
            pairs[triangle] = -1;
            trusted[triangle] = 0;
            reverse[previous] = -1;
            continue;
        }
        if (has_camera && dynamic && !trusted[triangle]) {
            const int rematched = gpu_temporal_camera_rematch_in(&prev_faces, prev, prev_n, &camera, &curr[triangle]);
            if (rematched >= 0 && (!source_pairs || reverse[rematched] < 0 ||
                                  source_pairs[reverse[rematched]] != rematched)) { previous = rematched; dynamic = 0; }
        }
        if (dynamic && has_forward && !trusted[triangle]) {
            /* The past face still stands where the camera takes it: a look-alike, and the face itself is new. */
            const int stayed = gpu_temporal_camera_rematch_in(&curr_faces, curr, curr_n, &forward, &prev[previous]);
            if (stayed >= 0 && stayed != triangle) dynamic = 0, aliased = 1;
        }
        faces[triangle].matched = !aliased;
        const GpuTemporalTriangle *motion = trusted[triangle] == GPU_TEMPORAL_POSE_MOTION ? &from[triangle] : &prev[previous];
        for (int vertex = 0; vertex < 3; ++vertex) {
            const int root = gpu_temporal_mesh_root(nodes, triangle * 3 + vertex);
            const double dx = (double)motion->x[vertex] - curr[triangle].x[vertex];
            const double dy = (double)motion->y[vertex] - curr[triangle].y[vertex];
            if (!aliased) from[triangle].q[vertex] = motion->q[vertex];
            if (!dynamic) { ++nodes->statics[root]; continue; }
            if (!nodes->votes[root]) {
                nodes->min_dx[root] = nodes->max_dx[root] = dx;
                nodes->min_dy[root] = nodes->max_dy[root] = dy;
            } else {
                if (dx < nodes->min_dx[root]) nodes->min_dx[root] = dx;
                if (dx > nodes->max_dx[root]) nodes->max_dx[root] = dx;
                if (dy < nodes->min_dy[root]) nodes->min_dy[root] = dy;
                if (dy > nodes->max_dy[root]) nodes->max_dy[root] = dy;
            }
            ++nodes->votes[root];
        }
    }
    for (int corner = 0; corner < vertex_count; ++corner) {
        double spread_x = 0.0, spread_y = 0.0;
        int consistent;
        if (nodes->parent[corner] != corner || nodes->first[corner] < 0) continue;
        if (nodes->near_anchor[corner]) {
            if (!has_camera) nodes->held[corner] = 1;
            else for (int member = nodes->first[corner]; member >= 0; member = nodes->next[member]) {
                const GpuTemporalTriangle *face = &curr[member / 3];
                if (faces[member / 3].eligible && !face->sprite && face->depth[member % 3] == nodes->depth[corner] &&
                    gpu_temporal_mesh_known_depth(nodes->depth[corner])) {
                    nodes->near_anchor[corner] = 2;
                    break;
                }
            }
        }
        if (nodes->votes[corner]) {
            spread_x = nodes->max_dx[corner] - nodes->min_dx[corner];
            spread_y = nodes->max_dy[corner] - nodes->min_dy[corner];
        }
        consistent = nodes->votes[corner] &&
            spread_x * spread_x + spread_y * spread_y <=
            GPU_TEMPORAL_MESH_VOTE_EPSILON * GPU_TEMPORAL_MESH_VOTE_EPSILON;
        /* Only a group every matched face around it moves alike, and unlike the camera, is a moving object. */
        if (has_camera && trusted[corner / 3] != 3 && nodes->depth[corner] > 0.0f && !(consistent && !nodes->statics[corner])) {
            const float x = curr[corner / 3].x[corner % 3];
            const float y = curr[corner / 3].y[corner % 3];
            if (gpu_temporal_camera_project_h(&camera, x, y, nodes->depth[corner],
                                              &nodes->nx[corner], &nodes->ny[corner], &nodes->weight[corner]) &&
                nodes->weight[corner] != 0.0) {
                /* dx and dy only tell the passes below that this group moves. */
                nodes->dx[corner] = nodes->nx[corner] / nodes->weight[corner] - x;
                nodes->dy[corner] = nodes->ny[corner] / nodes->weight[corner] - y;
                if (nodes->dx[corner] == 0.0 && nodes->dy[corner] == 0.0 && nodes->weight[corner] != 1.0) nodes->dx[corner] = 1e-9;
                nodes->conflict[corner] = nodes->votes[corner] && !consistent;
                nodes->held[corner] = 0; nodes->camera[corner] = 1;
                if (stats) ++stats->reprojected_vertices;
                continue;
            }
        }
        if (!nodes->votes[corner]) continue;
        if (!consistent) {
            nodes->conflict[corner] = nodes->held[corner] = 1;
        } else if (!nodes->held[corner]) {
            /* A bounding-box midpoint keeps consensus independent of submission order. */
            nodes->dx[corner] = (nodes->min_dx[corner] + nodes->max_dx[corner]) * 0.5;
            nodes->dy[corner] = (nodes->min_dy[corner] + nodes->max_dy[corner]) * 0.5;
        }
    }

    for (int triangle = 0; triangle < curr_n; ++triangle) {
        if (!faces[triangle].eligible) continue;
        queue[queue_tail] = triangle;
        queue_tail = (queue_tail + 1) % curr_n;
        ++queue_count;
        faces[triangle].queued = 1;
    }
    while (queue_count) {
        const int batch_count = queue_count;
        int pending_head = -1;
        /* Evaluate a whole batch before pinning: safety cannot depend on submission order. */
        for (int item = 0; item < batch_count; ++item) {
            const int triangle = queue[queue_head];
            GpuTemporalTriangle candidate = from[triangle];
            queue_head = (queue_head + 1) % curr_n;
            --queue_count;
            faces[triangle].queued = 0;
            int by_camera = has_camera;
            const int previous = pairs[triangle];
            const GpuTemporalTriangle *past = trusted[triangle] == 3 && previous >= 0 && previous < prev_n
                ? &prev[previous] : NULL;
            int exact_rider = past != NULL;
            gpu_temporal_mesh_write_triangle(&curr[triangle], triangle, nodes, &candidate);
            for (int vertex = 0; vertex < 3; ++vertex) {
                by_camera &= nodes->camera[gpu_temporal_mesh_root(nodes, triangle * 3 + vertex)];
                if (exact_rider) {
                    const double dx = (double)candidate.x[vertex] - past->x[vertex];
                    const double dy = (double)candidate.y[vertex] - past->y[vertex];
                    exact_rider = candidate.w[vertex] == 0.0f &&
                        dx * dx + dy * dy <= GPU_TEMPORAL_MESH_VOTE_EPSILON * GPU_TEMPORAL_MESH_VOTE_EPSILON;
                }
            }
            if (by_camera ? gpu_temporal_mesh_camera_safe(&curr[triangle], &candidate)
                          : gpu_temporal_mesh_valid(&candidate) &&
                            gpu_temporal_compatible_pose(&curr[triangle], &candidate, exact_rider)) continue;
            for (int vertex = 0; vertex < 3; ++vertex) {
                const int root = gpu_temporal_mesh_root(nodes, triangle * 3 + vertex);
                if (nodes->pending[root] || (nodes->dx[root] == 0.0 && nodes->dy[root] == 0.0)) continue;
                /* A voted corner that fails must not stop the camera's. */
                if (!by_camera && nodes->camera[root]) continue;
                nodes->pending[root] = 1;
                nodes->pending_next[root] = pending_head;
                pending_head = root;
            }
        }
        while (pending_head >= 0) {
            const int root = pending_head;
            const float x = curr[root / 3].x[root % 3], y = curr[root / 3].y[root % 3];
            pending_head = nodes->pending_next[root];
            nodes->pending[root] = 0;
            if (has_camera && trusted[root / 3] != 3 && !nodes->camera[root] && nodes->depth[root] > 0.0f &&
                gpu_temporal_camera_project_h(&camera, x, y, nodes->depth[root],
                                              &nodes->nx[root], &nodes->ny[root], &nodes->weight[root]) &&
                nodes->weight[root] != 0.0) {
                nodes->dx[root] = nodes->nx[root] / nodes->weight[root] - x;
                nodes->dy[root] = nodes->ny[root] / nodes->weight[root] - y;
                if (nodes->dx[root] == 0.0 && nodes->dy[root] == 0.0 && nodes->weight[root] != 1.0) nodes->dx[root] = 1e-9;
                nodes->camera[root] = 1;
                if (stats) ++stats->reprojected_vertices;
            } else {
                nodes->dx[root] = nodes->dy[root] = 0.0;
                nodes->held[root] = 1;
            }
            for (int corner = nodes->first[root]; corner >= 0; corner = nodes->next[corner]) {
                const int affected = corner / 3;
                if (!faces[affected].eligible || faces[affected].queued) continue;
                queue[queue_tail] = affected;
                queue_tail = (queue_tail + 1) % curr_n;
                ++queue_count;
                faces[affected].queued = 1;
            }
        }
    }

    for (int triangle = 0; triangle < curr_n; ++triangle) {
        int moving = 0, position_motion = 0;
        /* With a camera a tiny face follows its corners instead of pinning them. */
        if (!faces[triangle].eligible && !(has_camera && faces[triangle].topology)) continue;
        gpu_temporal_mesh_write_triangle(&curr[triangle], triangle, nodes, &from[triangle]);
        for (int vertex = 0; vertex < 3; ++vertex) {
            const int root = gpu_temporal_mesh_root(nodes, triangle * 3 + vertex);
            if (has_camera && nodes->near_anchor[root] == 2 && gpu_temporal_mesh_near(&curr[triangle]) &&
                curr[triangle].depth[vertex] == nodes->depth[root])
                from[triangle].near_shared |= 1u << vertex;
            const int changed = from[triangle].x[vertex] != curr[triangle].x[vertex] ||
                                from[triangle].y[vertex] != curr[triangle].y[vertex] ||
                                from[triangle].w[vertex] != 0.0f;
            position_motion |= changed;
            if (stats && !faces[triangle].matched && changed && nodes->votes[root])
                ++stats->propagated_vertices;
        }
        /* A completely held face keeps its current perspective mapping too. */
        if (!position_motion)
            for (int vertex = 0; vertex < 3; ++vertex)
                from[triangle].q[vertex] = curr[triangle].q[vertex];
        const float motion_floor = camera.stationary && known_stationary ? stationary_motion_floor : 0.0f;
        for (int vertex = 0; vertex < 3; ++vertex)
            moving |= !(fabsf(from[triangle].x[vertex] - curr[triangle].x[vertex]) <= motion_floor) ||
                      !(fabsf(from[triangle].y[vertex] - curr[triangle].y[vertex]) <= motion_floor) ||
                      from[triangle].w[vertex] != 0.0f ||
                      from[triangle].q[vertex] != curr[triangle].q[vertex];
        moving_triangles += moving != 0;
    }
    if (stats) for (int corner = 0; corner < vertex_count; ++corner) {
        if (nodes->parent[corner] != corner || nodes->first[corner] < 0) continue;
        stats->seeded_vertices += nodes->votes[corner] > 0;
        stats->shared_vertices += nodes->size[corner] > 1;
        stats->conflicting_vertices += nodes->conflict[corner] != 0;
        stats->held_vertices += nodes->held[corner] || (!nodes->votes[corner] && !nodes->camera[corner]);
    }
    int need_corners = 0;
    if (departed && has_forward) for (int triangle = 0; triangle < prev_n; ++triangle) {
        if (prev[triangle].world && prev[triangle].modelled && reverse[triangle] < 0) { need_corners = 1; break; }
    }
    if (need_corners) {
        static const int zero[3] = {0, 0, 0};
        while (corner_mask < (unsigned)vertex_count * 2u) corner_mask <<= 1;
        const size_t corner_bytes = (size_t)corner_mask * sizeof(*corners);
        corners = (GpuTemporalCornerEntry *)gpu_temporal_reserve(&work->corner_table, corner_bytes);
        if (corners) memset(corners, 0, corner_bytes);
        --corner_mask;
        for (int corner = 0; corners && corner < vertex_count; ++corner) {
            const GpuTemporalTriangle *face = &curr[corner / 3];
            GpuTemporalCornerEntry *entry;
            if (!face->world || !face->modelled) continue;
            entry = gpu_temporal_corner_find(corners, corner_mask,
                                             gpu_temporal_corner_key(face->model[corner % 3], zero));
            if (entry->key) continue;
            entry->key = gpu_temporal_corner_key(face->model[corner % 3], zero);
            entry->corner = corner;
        }
    }
    if (job.rematches) work->join_camera();
    if (departed && has_forward) for (int triangle = 0; triangle < prev_n; ++triangle) {
        if (!prev[triangle].world || reverse[triangle] >= 0) continue;
        /* Matching can release a previously paired face after dispatch. Only those need a fresh lookup. */
        const int rematched = job.rematches ? job.rematches[triangle] : GPU_REMATCH_UNKNOWN;
        GpuTemporalTriangle start = prev[triangle], to = prev[triangle];
        int known = 1;
        int carried = 0;
        for (int vertex = 0; vertex < 3 && known; ++vertex) {
            const float x = prev[triangle].x[vertex], y = prev[triangle].y[vertex];
            double nx = 0.0, ny = 0.0, weight = 0.0;
            const GpuTemporalCornerEntry *entry = NULL;
            start.w[vertex] = 0.0f;
            if (prev[triangle].depth[vertex] == 0.0f) { to.w[vertex] = 0.0f; continue; }
            known = gpu_temporal_mesh_known_depth(prev[triangle].depth[vertex]);
            if (!known) break;
            ++carried;
            if (corners && prev[triangle].modelled)
                entry = gpu_temporal_corner_find(
                    corners, corner_mask, gpu_temporal_corner_key(prev[triangle].model[vertex], shift));
            if (entry && entry->key) {
                const int root = gpu_temporal_mesh_root(nodes, entry->corner);
                if (nodes->camera[root] && nodes->weight[root] != 0.0) {
                    const double dx = nodes->nx[root] / nodes->weight[root] - x;
                    const double dy = nodes->ny[root] / nodes->weight[root] - y;
                    /* The same level corner starts where this one stands. */
                    if (dx * dx + dy * dy <= 4.0 * GPU_TEMPORAL_CAMERA_TOLERANCE * GPU_TEMPORAL_CAMERA_TOLERANCE) {
                        start.x[vertex] = (float)nodes->nx[root];
                        start.y[vertex] = (float)nodes->ny[root];
                        start.w[vertex] = (float)nodes->weight[root];
                        to.x[vertex] = curr[entry->corner / 3].x[entry->corner % 3];
                        to.y[vertex] = curr[entry->corner / 3].y[entry->corner % 3];
                        to.w[vertex] = 0.0f;
                        to.depth[vertex] = curr[entry->corner / 3].depth[entry->corner % 3];
                        if (stats) ++stats->welded_corners;
                        continue;
                    }
                }
            }
            known = gpu_temporal_camera_project_h(&forward, x, y, prev[triangle].depth[vertex],
                                                  &nx, &ny, &weight) && weight != 0.0;
            to.x[vertex] = (float)nx; to.y[vertex] = (float)ny; to.w[vertex] = (float)weight;
            to.depth[vertex] = (float)(prev[triangle].depth[vertex] * weight);
        }
        /* A face still submitted has its own interpolated copy on top. */
        if (!known || !carried || !gpu_temporal_mesh_camera_safe(&prev[triangle], &to)) continue;
        if (rematched >= 0 || (rematched < -1 &&
            gpu_temporal_camera_rematch_in(&curr_faces, curr, curr_n, &forward, &prev[triangle]) >= 0)) continue;
        departed_from[triangle] = start;
        departed_to[triangle] = to;
        departed[triangle] = carried == 3 ? 1 : 2;
        if (stats) ++stats->departed_faces;
    }

    gpu_temporal_face_index_free(&prev_faces);
    gpu_temporal_face_index_free(&curr_faces);
    if (!workspace) gpu_temporal_mesh_workspace_release(&local);
    return moving_triangles;
}

static inline int gpu_temporal_mesh_prepare_scene(
        const GpuTemporalTriangle *prev, int prev_n,
        const GpuTemporalTriangle *curr, int curr_n,
        const int *matches, GpuTemporalTriangle *from,
        GpuTemporalMeshStats *stats,
        GpuTemporalTriangle *departed_from, GpuTemporalTriangle *departed_to, int *departed,
        GpuTemporalCamera *prior, GpuTemporalMeshWorkspace *workspace, const int *fog_shift) {
    return gpu_temporal_mesh_prepare_scene_with_pose(prev, prev_n, curr, curr_n, matches, from, stats, departed_from,
                                                      departed_to, departed, prior, workspace, fog_shift, 0, 0.0f, NULL, NULL, NULL, NULL);
}

static inline int gpu_temporal_mesh_prepare(
        const GpuTemporalTriangle *prev, int prev_n,
        const GpuTemporalTriangle *curr, int curr_n,
        const int *matches, GpuTemporalTriangle *from,
        GpuTemporalMeshStats *stats) {
    return gpu_temporal_mesh_prepare_scene(prev, prev_n, curr, curr_n, matches,
                                           from, stats, NULL, NULL, NULL, NULL, NULL, NULL);
}

#endif /* PSXRECOMP_GPU_TEMPORAL_MESH_H */
