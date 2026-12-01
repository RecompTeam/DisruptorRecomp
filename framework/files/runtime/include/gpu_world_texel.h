/* A world face's texture on the mirror, free of the whole-pixel rule for mirrored 2D pictures (gpu_uv.h). */
#ifndef PSXRECOMP_GPU_WORLD_TEXEL_H
#define PSXRECOMP_GPU_WORLD_TEXEL_H

#include <math.h>
#include <stdint.h>

/* A triangle's bounds with a quarter on each one the rule tightened by a texel: the canonical picture rounds it off. */
static inline void psx_world_texel_mark(const int ruled[4], const int plain[4], float bounds[4]) {
    for (int i = 0; i < 4; ++i)
        bounds[i] = (float)ruled[i] + (ruled[i] == plain[i] + (i < 2 ? 1 : -1) ? 0.25f : 0.0f);
}

/* A recorded corner with whole bounds: `take` as the mirror shows it, a lower bound's texel back on the texture too. */
static inline void psx_world_texel_settle(int take, float uv[2], float bounds[4]) {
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
