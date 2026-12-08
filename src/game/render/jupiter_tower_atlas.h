#pragma once

#include <stddef.h>
#include <stdint.h>

#define PSX_JUPITER_ATLAS_WIDTH 1584
#define PSX_JUPITER_ATLAS_HEIGHT 732
#define PSX_JUPITER_INDEX_WIDTH 1280
#define PSX_JUPITER_INDEX_ROWS 408
#define PSX_JUPITER_INDEX_BAND 30

/* Generated from the restored visible RGBA pixels, ignoring RGB under zero alpha. */
static inline int psx_jupiter_tower_atlas_valid(const uint8_t *rgba, size_t size, int stride, int width, int height,
                                               const uint8_t *indices, int index_width, int rows, int band) {
    if (!rgba || !indices || width != PSX_JUPITER_ATLAS_WIDTH || height != PSX_JUPITER_ATLAS_HEIGHT ||
        index_width != PSX_JUPITER_INDEX_WIDTH || rows != PSX_JUPITER_INDEX_ROWS || band != PSX_JUPITER_INDEX_BAND ||
        stride != width * 4 || size < (size_t)stride * (size_t)height) return 0;
    for (int row = 0; row < rows; ++row) {
        const uint8_t *source = rgba + (size_t)row * (size_t)stride;
        const uint8_t *expected = indices + (size_t)row * (size_t)index_width;
        for (int column = 0; column < index_width; ++column)
            if (source[column * 4] != expected[column]) return 0;
    }
    uint64_t hash = UINT64_C(14695981039346656037);
    for (int row = rows; row < height; ++row) {
        const uint8_t *source = rgba + (size_t)row * (size_t)stride;
        for (int column = 0; column < width; ++column) {
            const uint8_t *pixel = source + column * 4;
            hash = (hash ^ pixel[3]) * UINT64_C(1099511628211);
            if (pixel[3])
                for (int channel = 0; channel < 3; ++channel)
                    hash = (hash ^ pixel[channel]) * UINT64_C(1099511628211);
        }
    }
    return hash == UINT64_C(0x8bf96a1e6e2776ec);
}
