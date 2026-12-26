/* A world face's texture on the mirror, free of the whole-pixel rule for mirrored 2D pictures (gpu_uv.h). */
#ifndef PSXRECOMP_GPU_WORLD_TEXEL_H
#define PSXRECOMP_GPU_WORLD_TEXEL_H

#include <math.h>
#include <stdint.h>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

/* A triangle's bounds with a quarter on each one the rule tightened by a texel: the canonical picture rounds it off. */
static inline void psx_world_texel_mark(const int ruled[4], const int plain[4], float bounds[4]) {
    for (int i = 0; i < 4; ++i)
        bounds[i] = (float)ruled[i] + (ruled[i] == plain[i] + (i < 2 ? 1 : -1) ? 0.25f : 0.0f);
}

/* A recorded corner with whole bounds: `take` as the mirror shows it, a lower bound's texel back on the texture too. */
static inline void psx_world_texel_settle(int take, float uv[2], float bounds[4]) {
#if defined(__SSE2__) || defined(_M_X64)
    // Each bound is a texel in 0..255 with an optional quarter-texel mark.
    const __m128 source = _mm_loadu_ps(bounds);
    const __m128 shifted = _mm_add_ps(source, _mm_set1_ps(0.5f));
    if (_mm_movemask_ps(_mm_and_ps(_mm_cmpge_ps(shifted, _mm_setzero_ps()), _mm_cmplt_ps(shifted, _mm_set1_ps(256.f)))) == 15) {
        __m128 whole = _mm_cvtepi32_ps(_mm_cvttps_epi32(shifted));
        if (take) {
            const __m128 marked = _mm_cmpgt_ps(_mm_sub_ps(source, whole), _mm_set1_ps(0.125f));
            const int mask = _mm_movemask_ps(marked);
            if (mask & 1) uv[0] -= 1.f;
            if (mask & 2) uv[1] -= 1.f;
            whole = _mm_add_ps(whole, _mm_and_ps(marked, _mm_setr_ps(-1.f, -1.f, 1.f, 1.f)));
        }
        _mm_storeu_ps(bounds, whole);
        return;
    }
#endif
    for (int i = 0; i < 4; ++i) {
        const float whole = floorf(bounds[i] + 0.5f);
        const int marked = take && bounds[i] - whole > 0.125f;
        if (marked && i < 2) uv[i] -= 1.0f;
        bounds[i] = whole + (marked ? (i < 2 ? -1.0f : 1.0f) : 0.0f);
    }
}

static inline int psx_fortress_pool_atlas_index(uint16_t page, int u, int v) {
    const int column = (((page & 15) * 4) + ((u & 224) / 32)) & 63;
    const int row = (((page & 16) / 2) + ((v & 224) / 32)) & 15;
    const int index = (column - 36) * 10 + row - 13;
    return row >= 6 && row < 16 && (unsigned)index < 27u ? index : -1;
}

/* Dream's four tiles each occupy 23 consecutive cells, running down rows 15..6 from (45,13). */
static inline int psx_dream_lava_atlas_index(uint16_t page, int u, int v) {
    const int column = (((page & 15) * 4) + ((u & 224) / 32)) & 63;
    const int row = (((page & 16) / 2) + ((v & 224) / 32)) & 15;
    const int index = (45 - column) * 10 + 13 - row;
    return row >= 6 && row < 16 && (unsigned)index < 92u ? index : -1;
}

/* Mars's final tile skips four cells reserved for other textures. */
static inline int psx_mars_river_atlas_index(uint16_t page, int u, int v) {
    const int column = (((page & 15) * 4) + ((u & 224) / 32)) & 63;
    const int row = (((page & 16) / 2) + ((v & 224) / 32)) & 15;
    const int address = (45 - column) * 10 + 15 - row;
    if (row < 6 || row >= 16 || address < 17 || address > 112 || (address >= 106 && address < 110))
        return -1;
    return address - 17 - (address >= 110 ? 4 : 0);
}

/* Io has nine five-frame tiles, with five gaps in the descending atlas columns. */
static inline int psx_io_lava_atlas_index(uint16_t page, int u, int v) {
    const int column = (((page & 15) * 4) + ((u & 224) / 32)) & 63;
    const int row = (((page & 16) / 2) + ((v & 224) / 32)) & 15;
    const int address = (63 - column) * 10 + 15 - row;
    if (row < 6 || row >= 16 || address < 26 || address > 88 ||
        (address >= 30 && address < 36) || (address >= 40 && address < 43) ||
        (address >= 50 && address < 53) || (address >= 60 && address < 63) ||
        (address >= 70 && address < 73)) return -1;
    return address - 26 - (address >= 36 ? 6 : 0) - (address >= 43 ? 3 : 0) -
           (address >= 53 ? 3 : 0) - (address >= 63 ? 3 : 0) - (address >= 73 ? 3 : 0);
}

static inline int psx_world_flow_mission(int mission) { return mission == 6 || mission == 9 || mission == 12; }

static inline int psx_flow_layout(const uint32_t words[8], int mission) {
    if (mission != 6 && mission != 12) return 0;
    const uint32_t palette = (mission == 6 ? 264u : 228u) * 64u + 20u;
    int phase = -1;
    for (int tile = 0; tile < 4; ++tile) {
        const uint32_t first = words[2 * tile], second = words[2 * tile + 1];
        const uint16_t page = (uint16_t)(second >> 16);
        const int u = first & 255, v = (first >> 8) & 255;
        if ((first >> 16) != palette || ((page >> 7) & 3) != 1 ||
            (u & 31) || (v & 31) || (second & 65535) != (uint32_t)(u + 31 + 256 * v)) return 0;
        const int index = mission == 6 ? psx_mars_river_atlas_index(page, u, v) : psx_dream_lava_atlas_index(page, u, v);
        if (index < 0 || index / 23 != tile || (phase >= 0 && index % 23 != phase)) return 0;
        phase = index % 23;
    }
    return 1;
}

static inline int psx_dream_lava_layout(const uint32_t words[8]) { return psx_flow_layout(words, 12); }
static inline int psx_mars_river_layout(const uint32_t words[8]) { return psx_flow_layout(words, 6); }

static inline int psx_io_lava_layout(const uint32_t words[18]) {
    int phase = -1;
    for (int tile = 0; tile < 9; ++tile) {
        const uint32_t first = words[2 * tile], second = words[2 * tile + 1];
        const uint16_t page = (uint16_t)(second >> 16);
        const int u = first & 255, v = (first >> 8) & 255;
        if ((first >> 16) != 204u * 64u + 20u || ((page >> 7) & 3) != 1 ||
            (u & 31) || (v & 31) || (second & 65535) != (uint32_t)(u + 31 + 256 * v)) return 0;
        const int index = psx_io_lava_atlas_index(page, u, v);
        if (index < 0 || index / 5 != tile || (phase >= 0 && index % 5 != phase)) return 0;
        phase = index % 5;
    }
    return 1;
}

/* Shared world vertices have the same oblique material position regardless of the mesh's tile orientation. */
static inline int psx_dream_lava_point(uint64_t identity, const int32_t origin[3], float point[2]) {
    if (!(identity >> 63)) return 0;
    const int64_t x = (int64_t)origin[0] + (int16_t)identity;
    const int64_t y = (int64_t)origin[1] + (int16_t)(identity >> 16);
    const int64_t z = (int64_t)origin[2] + (int16_t)(identity >> 32);
    point[0] = (float)(2 * x + y) * (1.0f / 32.0f);
    point[1] = (float)(z + y) * (1.0f / 16.0f);
    return 1;
}

/* Mars's river lies in the XZ plane; its original tiles span 512 world units. */
static inline int psx_mars_river_point(uint64_t identity, const int32_t origin[3], float point[2]) {
    if (!(identity >> 63)) return 0;
    point[0] = (float)((int64_t)origin[0] + (int16_t)identity) * (1.0f / 16.0f);
    point[1] = (float)((int64_t)origin[2] + (int16_t)(identity >> 32)) * (1.0f / 16.0f);
    return 1;
}

/* Io's tile grid uses X and minus Z, offset by one column and two rows of the 96-texel mosaic. */
static inline int psx_io_lava_point(uint64_t identity, const int32_t origin[3], float point[2]) {
    if (!(identity >> 63)) return 0;
    point[0] = (float)((int64_t)origin[0] + (int16_t)identity) * (1.0f / 16.0f) + 32.0f;
    point[1] = -(float)((int64_t)origin[2] + (int16_t)(identity >> 32)) * (1.0f / 16.0f) + 64.0f;
    return 1;
}

/* Io's 512-unit lava tiles can cross the periodic grid seam in the guest's wrapped coordinates. */
static inline int psx_io_lava_stretched(const uint64_t identity[3]) {
    if(!identity || !(identity[0]>>63) || !(identity[1]>>63) || !(identity[2]>>63))return 0;
    int lo_x=(int16_t)identity[0],hi_x=lo_x;
    int lo_z=(int16_t)(identity[0]>>32),hi_z=lo_z;
    for(int corner=1;corner<3;++corner){
        const int x=(int16_t)identity[corner],z=(int16_t)(identity[corner]>>32);
        if(x<lo_x)lo_x=x;if(x>hi_x)hi_x=x;
        if(z<lo_z)lo_z=z;if(z>hi_z)hi_z=z;
    }
    // A rotated 512-unit square still fits comfortably within a 1024-unit horizontal extent.
    return hi_x-lo_x>1024 || hi_z-lo_z>1024;
}

/* A distant, partially resolved Io tile cannot reach a saturated corner over 512 screen pixels away. */
static inline int psx_io_lava_partial_spike(const int xs[3],const int ys[3],const float depth[3],int off_x,int off_y,
                                             float centre_x,float centre_y,float focal_x,float focal_y) {
    if(!(focal_x>0.0f && focal_y>0.0f) || !isfinite(centre_x+centre_y+focal_x+focal_y))return 0;
    const double focal_bound=2.0*fmaxf(focal_x,focal_y)+64.0;
    int missing=-1,known[2],count=0;
    for(int corner=0;corner<3;++corner){
        if(!isfinite(depth[corner]))return 0;
        if(!(depth[corner]>0.0f)){
            if(missing>=0)return 0;
            missing=corner;
            continue;
        }
        if(!(depth[corner]>=2048.0f) || count>=2)return 0;
        const int64_t x=(int64_t)xs[corner]-off_x,y=(int64_t)ys[corner]-off_y;
        if(x< -64 || x>384 || y< -64 || y>320)return 0;
        known[count++]=corner;
    }
    if(missing<0 || count!=2)return 0;
    const int64_t x=(int64_t)xs[missing]-off_x,y=(int64_t)ys[missing]-off_y;
    const int axis_x=x==-1024 || x==1023,axis_y=y==-1024 || y==1023;
    if(!axis_x && !axis_y)return 0;
    const int64_t dx=(int64_t)xs[known[0]]-xs[known[1]],dy=(int64_t)ys[known[0]]-ys[known[1]];
    if(dx< -128 || dx>128 || dy< -128 || dy>128)return 0;
    int impossible_x=axis_x,impossible_y=axis_y;
    for(int i=0;i<2;++i){
        const int corner=known[i];
        const double z=depth[corner];
        const int64_t ex=(int64_t)xs[missing]-xs[corner],ey=(int64_t)ys[missing]-ys[corner];
        // Allow a full 1024-unit camera-space edge and extra focal/centre error for the partial projection.
        const double bound_x=((fabs(xs[corner]-centre_x)+64.0)*z+focal_bound*1024.0)/(z-1024.0)+64.0;
        const double bound_y=((fabs(ys[corner]-centre_y)+64.0)*z+focal_bound*1024.0)/(z-1024.0)+64.0;
        impossible_x &= (ex< -512 || ex>512) && fabs(xs[missing]-centre_x)>bound_x;
        impossible_y &= (ey< -512 || ey>512) && fabs(ys[missing]-centre_y)>bound_y;
    }
    return impossible_x || impossible_y;
}

/* The family tag and palette identify which display vertices carry world-aligned flow coordinates. */
static inline int psx_world_flow_material(float tag, float palette) {
    return tag > 0.0f && ((uint32_t)tag & 3u) == 1u &&
           ((palette >= 204.0f && palette < 216.0f) ||
            (palette >= 228.0f && palette < 240.0f) || (palette >= 264.0f && palette < 276.0f));
}
static inline int psx_world_flow_material_vertex(const float *vertex) {
    return psx_world_flow_material(vertex[28],vertex[11]);
}

static inline int psx_plain_world_vertex(const float *vertex) {
    return vertex[13] == 0.0f && vertex[27] == 0.0f && vertex[28] == 0.0f && vertex[29] == 0.0f &&
           (vertex[12] == 0.0f || vertex[12] == 1.0f || vertex[12] == 2.0f);
}

/* A billboard has no world fade or sky column. Blast tags still use the animated colour sampler. */
static inline int psx_nearest_sprite_vertex(const float *vertex) {
    const float raw = vertex[13];
    if (vertex[19] != 1.0f || vertex[27] != 0.0f || !(raw >= 0.0f && raw < 16384.0f) || raw != (float)(int)raw)
        return 0;
    if (raw >= 2.0f && !((int)raw & 2)) return 0;
    return (vertex[28] == 0.0f && vertex[29] == 0.0f) || vertex[28] <= -1048577.0f;
}

static inline int psx_fortress_pool_grid(int64_t world, int uv) {
    const int scale = 512 * 31;
    const int64_t position = -31 * world - 512 * (uv & 31);
    const int64_t tile = (position + (position < 0 ? -scale / 2 : scale / 2)) / scale;
    const int64_t error = position - tile * scale;
    if (error < -620 || error > 620) return -1;
    return (int)((tile % 3 + 3) % 3);
}

static inline int psx_fortress_pool_shift(int index, int u, int v, int64_t world_x, int64_t world_z) {
    const int column = psx_fortress_pool_grid(world_z, u);
    const int row = psx_fortress_pool_grid(world_x, v);
    if (column < 0 || row < 0) return -1;
    const int tile = 8 - index % 9;
    const int shift_u = (column + 4 - tile % 3) % 3;
    const int shift_v = (row + 3 - tile / 3) % 3;
    return shift_v * 3 + shift_u;
}

#endif
