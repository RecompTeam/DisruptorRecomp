/* Short-range light from the level's luminous surfaces, packed after the fitted lamps. */
#ifndef PSXRECOMP_GPU_DDGI_EMITTERS_H
#define PSXRECOMP_GPU_DDGI_EMITTERS_H

#include "gpu_ddgi_fit.h"
#include "gpu_world_texel.h"

#define DDGI_EMITTER_CELL 1024
#define DDGI_EMITTER_STRIDE 3
#define DDGI_EMITTER_LIMIT 128

#define DDGI_PANEL 0
#define DDGI_LAVA 1
#define DDGI_RIVER 2
#define DDGI_PORTAL 3
#define DDGI_BOUNCE 5
#define DDGI_BOUNCE_LIMIT 4096

/* Fixed-point turns wrap with the game's tick counter, including UINT32_MAX to zero. */
static inline float psx_ddgi_emitter_phase(uint32_t tick, int hz, float back) {
    const uint32_t period = hz == 50 ? 800u : 960u;
    const uint32_t step = (uint32_t)(((UINT64_C(1) << 32) + period / 2u) / period);
    return (float)(((double)(tick * step) - (double)back * step) * (6.283185307179586 / 4294967296.0));
}

/* Animated tiles can be dark at load time. Match the same palettes and atlas families as the flow shader. */
static inline int psx_ddgi_emitter_kind(const GpuDdgiTriangle *face, int mission) {
    const uint16_t page = face->texpage;
    const int u = face->uv[0][0], v = face->uv[0][1];
    if (((page >> 7) & 3) != 1 || (u & 31) || (v & 31)) return DDGI_PANEL;
    if (mission == 6 && face->clut == 264 * 64 + 20 && psx_mars_river_atlas_index(page, u, v) >= 0)
        return DDGI_RIVER;
    if ((mission == 9 && face->clut == 204 * 64 + 20 && psx_io_lava_atlas_index(page, u, v) >= 0) ||
        (mission == 12 && face->clut == 228 * 64 + 20 && psx_dream_lava_atlas_index(page, u, v) >= 0))
        return DDGI_LAVA;
    return DDGI_PANEL;
}

/* The level reader emits pairs (0,1,2), (2,1,3). Sample the common diagonal so the ray ends on the source. */
static inline int psx_ddgi_emitter(float *out, const GpuDdgiTriangle *pair, const float (*emission)[3], int mission) {
    if (pair[0].flags != 1 || pair[1].flags != 1 || pair[0].clut != pair[1].clut ||
        pair[0].texpage != pair[1].texpage ||
        memcmp(pair[0].world[2], pair[1].world[0], sizeof pair[0].world[2]) ||
        memcmp(pair[0].world[1], pair[1].world[1], sizeof pair[0].world[1])) return 0;
    const int kind = psx_ddgi_emitter_kind(pair, mission);
    float reach = 1180.0f;
    float colour[3];
    if (kind == DDGI_LAVA) {
        colour[0] = mission == 9 ? 1.08f : 0.88f;
        colour[1] = mission == 9 ? 0.30f : 0.24f;
        colour[2] = 0.025f;
        reach = mission == 9 ? 1350.0f : 1140.0f;
    } else if (kind == DDGI_RIVER) {
        colour[0] = 0.06f; colour[1] = 0.52f; colour[2] = 0.025f;
        reach = 1160.0f;
    } else {
        /* Io's banks are painted with the same orange highlights as the molten rock. */
        if (mission == 9 && pair->clut == 0x3914) return 0;
        float baked = 0.0f;
        for (int vertex = 0; vertex < 3; ++vertex)
            for (int half = 0; half < 2; ++half) {
                const uint8_t *rgb = pair[half].colour[vertex];
                baked += fmaxf(rgb[0], fmaxf(rgb[1], rgb[2]));
            }
        float peak = 0.0f;
        for (int channel = 0; channel < 3; ++channel) {
            colour[channel] = 0.5f * (emission[0][channel] + emission[1][channel]);
            peak = fmaxf(peak, colour[channel]);
        }
        /* Bright stone in a dark room and ordinary metal under a bright lamp are both non-emitters. */
        if (baked < 6.0f * 148.0f || peak < 0.045f) return 0;
        const float gain = fminf(0.7f, 0.42f + peak) / peak;
        for (int channel = 0; channel < 3; ++channel) colour[channel] *= gain;
        /* Reactor has no open sky. Separate the cold rings from the warm service lights. */
        if (mission == 7 && pair->clut == 0x3f14 && colour[2] > 1.25f * colour[0]) {
            colour[0] *= 0.72f;
            colour[1] *= 1.12f;
            colour[2] *= 1.32f;
            reach = 1400.0f;
        } else if (mission == 7 && pair->clut == 0x3914 && colour[0] > colour[1]) {
            colour[1] *= 0.75f;
            colour[2] *= 0.60f;
        }
    }
    float normals[2][3];
    const float area0 = psx_ddgi_face_normal(pair, -1.0f, normals[0]);
    const float area1 = psx_ddgi_face_normal(pair + 1, -1.0f, normals[1]);
    const float area = 0.5f * (area0 + area1);
    if (!(area > 256.0f && area <= 1024.0f * 1024.0f)) return 0;
    float normal[3];
    for (int axis = 0; axis < 3; ++axis)
        normal[axis] = normals[0][axis] * area0 + normals[1][axis] * area1;
    const float length = sqrtf(psx_ddgi_dot3(normal, normal));
    if (!(length >= area) || !isfinite(length)) return 0;
    for (int axis = 0; axis < 3; ++axis) {
        out[axis] = 0.5f * (pair->world[1][axis] + pair->world[2][axis]);
        if (!isfinite(out[axis]) || fabsf(out[axis]) > 1.0e8f || !isfinite(colour[axis])) return 0;
        out[4 + axis] = normal[axis] / length;
        out[8 + axis] = colour[axis] * fminf(1.3f, sqrtf(area) / 512.0f);
    }
    out[3] = reach;
    out[7] = (float)kind;
    out[11] = 0.0f;
    return 1;
}

/* Exit pads have a twelve-sector fan and a concentric rim. Different missions reorder the corners. */
#define DDGI_PAD_TRIANGLES 48
static inline int psx_ddgi_portal(float out[12], const GpuDdgiTriangle *faces,
                                  const float (*emission)[3], int remaining) {
    if (remaining < DDGI_PAD_TRIANGLES || faces->flags != 1) return 0;
    const float *corners[] = {faces[0].world[0],faces[0].world[1],faces[0].world[2],faces[1].world[2]};
    if (corners[0][1] != corners[1][1] || corners[0][1] != corners[2][1] ||
        corners[0][1] != corners[3][1]) return 0;
    const float *centre = NULL;
    for (int i = 0; i < 4; ++i) {
        const float *point = corners[i];
        if (memcmp(point,faces[2].world[0],sizeof(float)*3) &&
            memcmp(point,faces[2].world[1],sizeof(float)*3) &&
            memcmp(point,faces[2].world[2],sizeof(float)*3) &&
            memcmp(point,faces[3].world[2],sizeof(float)*3)) continue;
        int inner = 0;
        for (int j = 0; j < 4; ++j) {
            const float dx = corners[j][0]-point[0], dz = corners[j][2]-point[2];
            const float r2 = dx*dx+dz*dz;
            inner += r2 >= 390.f*390.f && r2 <= 450.f*450.f;
        }
        if (inner == 3) { centre = point; break; }
    }
    if (!centre) return 0;
    /* Each sector must join the next, with exactly the same vertices on the fan and rim. */
    const float *vertices[2][12] = {{0}};
    float colour[3] = {0}, phase = 0.f;
    unsigned sectors[2] = {0};
    for (int i = 0; i < DDGI_PAD_TRIANGLES; i += 2) {
        const GpuDdgiTriangle *pair = faces + i;
        if (pair[0].flags != 1 || pair[1].flags != 1 ||
            memcmp(pair[0].world[2],pair[1].world[0],sizeof pair[0].world[2]) ||
            memcmp(pair[0].world[1],pair[1].world[1],sizeof pair[0].world[1])) return 0;
        unsigned edges[2] = {0};
        int hub = 0;
        for (int j = 0; j < 4; ++j) {
            const float *point = j < 3 ? pair[0].world[j] : pair[1].world[2];
            if (point[1] != centre[1]) return 0;
            const float dx = point[0]-centre[0], dz = point[2]-centre[2], r2 = dx*dx+dz*dz;
            if (r2 == 0.f) { ++hub; continue; }
            const int rim = r2 >= 480.f*480.f && r2 <= 544.f*544.f;
            if (!rim && !(r2 >= 390.f*390.f && r2 <= 450.f*450.f)) return 0;
            const float angle = atan2f(dz,dx) * 1.9098593171f;  /* twelve sectors per turn */
            if (!i && !edges[0] && !edges[1]) phase = angle;
            const unsigned slot = (unsigned)floorf(12.5f+angle-phase) % 12u;
            if (vertices[rim][slot] && memcmp(vertices[rim][slot],point,3*sizeof(float))) return 0;
            vertices[rim][slot] = point;
            edges[rim] |= 1u << slot;
        }
        if (hub > 1 || (hub ? edges[1] != 0 : edges[1] != edges[0])) return 0;
        /* Consecutive slots form one edge, including the wrap from 11 to 0. */
        const unsigned edge = edges[0];
        const unsigned first = edge & (0u - edge);
        if (!edge || (edge != 0x801u && edge != 3u*first)) return 0;
        sectors[hub] |= edge == 0x801u ? 0x800u : first;
        for (int channel = 0; channel < 3; ++channel)
            colour[channel] += emission[i][channel] + emission[i+1][channel];
    }
    if (sectors[0] != 0xfffu || sectors[1] != 0xfffu) return 0;
    const float peak = fmaxf(colour[0],fmaxf(colour[1],colour[2]));
    if (!(peak > 0.001f) || !isfinite(colour[0]+colour[1]+colour[2])) return 0;
    const float pad[12] = {centre[0],centre[1],centre[2],1920.f,0,0,0,DDGI_PORTAL,
                           colour[0]/peak,colour[1]/peak,colour[2]/peak,phase};
    memcpy(out,pad,sizeof pad);
    return 1;
}

/* One diffuse return from a stationary face. A moving or translucent first hit cannot be a stable reflector. */
static inline int psx_ddgi_bounce(float out[12], const float source[12], const DdgiNode *nodes,
                                   const DdgiBuildFace *order, const GpuDdgiTriangle *tris, int index) {
    if (source[7] > DDGI_RIVER) return 0;
    const GpuDdgiTriangle *face = NULL;
    float best = 0.0f;
    /* A river in the open illuminates its banks even when the normal ray sees only sky. */
    const int rays = source[7] == DDGI_PANEL ? 1 : 5;
    for (int ray = 0; ray < rays; ++ray) {
        float dir[3] = {source[4], source[5], source[6]};
        if (ray) {
            dir[ray <= 2 ? 0 : 2] += (ray & 1) ? 1.25f : -1.25f;
            const float length = sqrtf(psx_ddgi_dot3(dir, dir));
            for (int axis = 0; axis < 3; ++axis) dir[axis] /= length;
        }
        const float facing = psx_ddgi_dot3(dir, source + 4);
        if (facing < 0.25f) continue;
        float reach, normal[3];
        const int hit = psx_ddgi_bvh_trace(nodes, order, tris, source, dir, 1.0f, 2800.0f, &reach);
        if (hit < 0 || reach < 96.0f || tris[hit].flags != 1 ||
            psx_ddgi_face_normal(tris + hit, -1.0f, normal) < 256.0f) continue;
        const float incidence = -psx_ddgi_dot3(dir, normal);
        const float weight = incidence * facing / (1.0f + reach * reach / (1100.0f * 1100.0f));
        if (!(incidence > 0.25f && weight > best)) continue;
        best = weight;
        face = tris + hit;
        for (int axis = 0; axis < 3; ++axis) {
            out[axis] = source[axis] + reach * dir[axis] + 4.0f * normal[axis];
            out[4 + axis] = normal[axis];
        }
    }
    if (!face) return 0;
    const float gain = (source[7] == DDGI_PANEL ? 0.26f : 0.41f) * best;
    float peak = 0.0f;
    for (int axis = 0; axis < 3; ++axis) {
        const float tint = (float)(face->colour[0][axis] + face->colour[1][axis] + face->colour[2][axis]) / 384.0f;
        out[8 + axis] = source[8 + axis] * gain * (0.45f + 0.55f * fminf(1.0f, tint));
        peak = fmaxf(peak, out[8 + axis]);
    }
    out[3] = 1024.0f;
    out[7] = DDGI_BOUNCE;
    out[11] = (float)index;
    return peak >= 0.01f;
}

/* Bound the extra work in dense banks of lights. Keep a real hit position, never a centroid across a wall. */
static inline int psx_ddgi_reflectors(float *sources, int direct, int capacity, const DdgiNode *nodes,
                                       const DdgiBuildFace *order, const GpuDdgiTriangle *tris) {
    int bins[DDGI_BOUNCE_LIMIT] = {0}, used = direct;
    for (int i = 0; i < direct; ++i) {
        float bounce[12];
        if (!psx_ddgi_bounce(bounce, sources + i*12, nodes, order, tris, i)) continue;
        uint32_t key = 2166136261u;
        for (int axis = 0; axis < 3; ++axis)
            key = (key ^ (uint32_t)(int)floorf(bounce[axis] / 768.0f)) * 16777619u;
        int *slot = &bins[key % DDGI_BOUNCE_LIMIT];
        for (int probe = 0; *slot; ++probe) {
            const float *candidate = sources + *slot * 12;
            int same = 1;
            for (int axis = 0; axis < 3; ++axis)
                if (floorf(candidate[axis] / 768.0f) != floorf(bounce[axis] / 768.0f)) same = 0;
            if (same) break;
            if (probe == 15) { slot = NULL; break; }
            slot = &bins[++key % DDGI_BOUNCE_LIMIT];
        }
        if (!slot) continue;
        const int occupied = *slot != 0;
        if (!occupied) {
            if (used == capacity) return direct;
            *slot = used++;
        }
        float *at = sources + *slot * 12;
        if (occupied && psx_ddgi_dot3(at + 8, at + 8) >= psx_ddgi_dot3(bounce + 8, bounce + 8)) continue;
        memcpy(at, bounce, sizeof bounce);
    }
    return used;
}

/* A grid of prefix offsets and packed indices shares the level texture and its presentation lifetime. */
static inline int psx_ddgi_index_emitters(float *packed, int capacity, int sources) {
    int lo[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, hi[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
    for (int i = 0; i < sources; ++i) {
        const float *source = packed + 8 + i * DDGI_EMITTER_STRIDE * 4;
        for (int axis = 0; axis < 3; ++axis) {
            const int start = (int)floorf((source[axis] - source[3]) / DDGI_EMITTER_CELL);
            const int end = (int)floorf((source[axis] + source[3]) / DDGI_EMITTER_CELL);
            if (start < lo[axis]) lo[axis] = start;
            if (end > hi[axis]) hi[axis] = end;
        }
    }
    int dims[3], cells = 1;
    const int head = 8 + sources * DDGI_EMITTER_STRIDE * 4;
    for (int axis = 0; axis < 3; ++axis) {
        dims[axis] = hi[axis] - lo[axis] + 1;
        if (dims[axis] > (capacity * 4 - head - 1) / cells) return 0;
        cells *= dims[axis];
        packed[axis] = (float)lo[axis];
        packed[4 + axis] = (float)dims[axis];
    }
    packed[3] = (float)sources;
    packed[7] = (float)head;
    float *offset = packed + head;
    memset(offset, 0, (size_t)(cells + 1) * sizeof(float));
    int end = head + cells + 1;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < sources; ++i) {
            const float *source = packed + 8 + i * DDGI_EMITTER_STRIDE * 4;
            int first[3], last[3];
            for (int axis = 0; axis < 3; ++axis) {
                first[axis] = (int)floorf((source[axis] - source[3]) / DDGI_EMITTER_CELL) - lo[axis];
                last[axis] = (int)floorf((source[axis] + source[3]) / DDGI_EMITTER_CELL) - lo[axis];
            }
            for (int z = first[2]; z <= last[2]; ++z)
                for (int y = first[1]; y <= last[1]; ++y)
                    for (int x = first[0]; x <= last[0]; ++x) {
                        const int coordinate[3] = {x, y, z};
                        float distance2 = 0.0f, forward = 0.0f;
                        for (int axis = 0; axis < 3; ++axis) {
                            const float left = (float)(lo[axis] + coordinate[axis]) * DDGI_EMITTER_CELL - source[axis];
                            const float right = left + DDGI_EMITTER_CELL;
                            const float gap = fmaxf(0.0f, fmaxf(left, -right));
                            distance2 += gap * gap;
                            forward += source[4 + axis] * (source[4 + axis] >= 0.0f ? right : left);
                        }
                        /* Beyond 90% of the reach, the squared falloff is below the shader's 0.05 cutoff. */
                        if (distance2 >= 0.81f * source[3] * source[3] ||
                            (forward <= (source[7] == DDGI_BOUNCE ? -8.0f : 0.0f) && source[7] != DDGI_PORTAL)) continue;
                        const int cell = x + dims[0] * (y + dims[1] * z);
                        if (!pass) {
                            if (++offset[cell] > DDGI_EMITTER_LIMIT) return 0;
                        } else packed[(int)--offset[cell]] = (float)i;
                    }
        }
        if (!pass) for (int cell = 0; cell <= cells; ++cell) {
            end += (int)offset[cell];
            if (end > capacity * 4) return 0;
            offset[cell] = (float)end;
        }
    }
    while (end % 4) packed[end++] = 0.0f;
    return end / 4;
}

static inline int psx_ddgi_pack_emitters(float *packed, int capacity, const GpuDdgiTriangle *tris,
                                         const float (*emission)[3], int count, int mission,
                                         const DdgiNode *nodes, const DdgiBuildFace *order) {
    if (!packed || !tris || !emission || capacity < 2 || capacity > 1048576 ||
        count < 2 || count > GPU_DDGI_LEVEL_TRIS) return 0;
    int sources = 0;
    for (int i = 0; i + 1 < count; i += 2) {
        float source[DDGI_EMITTER_STRIDE * 4];
        if (psx_ddgi_portal(source, tris + i, emission + i, count - i))
            i += DDGI_PAD_TRIANGLES - 2;
        else if (!psx_ddgi_emitter(source, tris + i, emission + i, mission)) continue;
        if (2 + (sources + 1) * DDGI_EMITTER_STRIDE > capacity) return 0;
        memcpy(packed + 8 + sources++ * DDGI_EMITTER_STRIDE * 4, source, sizeof source);
    }
    if (!sources) return 0;
    if (nodes && order) {
        const int combined = psx_ddgi_reflectors(packed + 8, sources, (capacity - 2) / DDGI_EMITTER_STRIDE, nodes, order, tris);
        if (combined > sources) {
            const int used = psx_ddgi_index_emitters(packed, capacity, combined);
            if (used) return used;
        }
    }
    return psx_ddgi_index_emitters(packed, capacity, sources);
}

/* The reflected lights are last, so counting back from the end gives a dense bit index. */
typedef struct {
    float start[3], direction[3], stop;
} DdgiBouncePath;

static inline int psx_ddgi_bounce_paths(DdgiBouncePath *paths, const float *packed) {
    if (!packed) return 0;
    const int count = (int)packed[3];
    int used = 0;
    for (int i = count - 1; i >= 0 && used < DDGI_BOUNCE_LIMIT; --i) {
        const float *bounce = packed + 8 + 12*i;
        if (bounce[7] != DDGI_BOUNCE) break;
        const float *parent = packed + 8 + 12*(int)bounce[11];
        DdgiBouncePath *path = paths + used++;
        for (int axis = 0; axis < 3; ++axis) {
            path->start[axis] = bounce[axis];
            path->direction[axis] = parent[axis] - bounce[axis];
        }
        const float length = sqrtf(psx_ddgi_dot3(path->direction, path->direction));
        path->stop = length - 2.0f;
        for (int axis = 0; axis < 3; ++axis) path->direction[axis] /= length;
    }
    return used;
}

#endif
