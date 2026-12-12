/* A world sprite's silhouette for the shadow it throws: the texels that block light, taken from VRAM as the sprite is drawn. */
#ifndef PSXRECOMP_GPU_DDGI_MASK_H
#define PSXRECOMP_GPU_DDGI_MASK_H

#include "gpu_ddgi.h"

#include <math.h>
#include <string.h>

/* The texel's 15-bit colour with its mask bit through the page's depth and CLUT, 0 where it is transparent. vram: 1024 by 512. */
static inline uint16_t psx_ddgi_texel(const uint16_t *vram, int u, int v, uint16_t texpage, uint16_t clut) {
    u &= 255;
    v &= 255;
    const int tx = (texpage & 15) * 64, ty = ((texpage >> 4) & 1) * 256, depth = (texpage >> 7) & 3;
    const int cx = (clut & 63) * 16, cy = (clut >> 6) & 511, row = ((ty + v) & 511) * 1024;
    if (depth == 0) {
        const uint16_t px = vram[row + ((tx + (u >> 2)) & 1023)];
        return vram[cy * 1024 + ((cx + ((px >> ((u & 3) * 4)) & 15)) & 1023)];
    }
    if (depth == 1) {
        const uint16_t px = vram[row + ((tx + (u >> 1)) & 1023)];
        return vram[cy * 1024 + ((cx + ((px >> ((u & 1) * 8)) & 255)) & 1023)];
    }
    return vram[row + ((tx + u) & 1023)];
}

/* A texel blocks light unless it is transparent, or it blends: a semi-transparent sprite's texel with the mask bit. */
static inline int psx_ddgi_blocks(uint16_t texel, int semi) { return texel && !(semi && (texel & 0x8000u)); }

static inline int psx_ddgi_native_stride(int width) { return (width + 31) / 32; }

/* Keep every source texel, with the same UV interval and transparency convention as the legacy mask. */
static inline void psx_ddgi_native_mask(const uint16_t *vram, const GpuDdgiCard *card, int semi, GpuDdgiNativeMask *mask) {
    memset(mask, 0, sizeof *mask);
    const int du = card->uv[2] - card->uv[0], dv = card->uv[3] - card->uv[1];
    const int width = du < 0 ? -du : du, height = dv < 0 ? -dv : dv;
    if (!width || !height || width > 256 || height > 256) return;
    mask->width = width;
    mask->height = height;
    int left = width, top = height, right = 0, bottom = 0, count = 0;
    const int stride = psx_ddgi_native_stride(width);
    for (int row = 0; row < height; ++row) {
        const int v = card->uv[1] + (dv > 0 ? row : -row - 1);
        for (int column = 0; column < width; ++column) {
            const int u = card->uv[0] + (du > 0 ? column : -column - 1);
            if (!psx_ddgi_blocks(psx_ddgi_texel(vram, u, v, card->texpage, card->clut), semi)) continue;
            mask->bits[row * stride + column / 32] |= 1u << (column & 31);
            left = column < left ? column : left;
            top = row < top ? row : top;
            right = column + 1 > right ? column + 1 : right;
            bottom = row + 1 > bottom ? row + 1 : bottom;
            ++count;
        }
    }
    if (count) {
        mask->bounds[0] = (float)left / (float)width;
        mask->bounds[1] = (float)top / (float)height;
        mask->bounds[2] = (float)right / (float)width;
        mask->bounds[3] = (float)bottom / (float)height;
        mask->coverage = (float)count / (float)(width * height);
    }
}

/* The raw source extends to whole texture-page rows and the palette, so equality is independent of packed index width. */
static inline int psx_ddgi_native_source_words(const GpuDdgiCard *card) {
    const int height = card->uv[3] - card->uv[1], rows = height < 0 ? -height : height;
    const int depth = (card->texpage >> 7) & 3;
    return rows > 0 && rows <= 256 ? rows * (depth == 0 ? 64 : depth == 1 ? 128 : 256) +
           (depth == 0 ? 16 : depth == 1 ? 256 : 0) : 0;
}

static inline int psx_ddgi_native_source_row(const uint16_t *vram, int x, int y, int words, uint16_t *snapshot, int copy) {
    x &= 1023;
    const int first = words < 1024 - x ? words : 1024 - x;
    const uint16_t *row = vram + (y & 511) * 1024;
    if (copy) {
        memcpy(snapshot, row + x, (size_t)first * sizeof(uint16_t));
        if (words > first) memcpy(snapshot + first, row, (size_t)(words - first) * sizeof(uint16_t));
        return 1;
    }
    return !memcmp(snapshot, row + x, (size_t)first * sizeof(uint16_t)) &&
           (words == first || !memcmp(snapshot + first, row, (size_t)(words - first) * sizeof(uint16_t)));
}

static inline int psx_ddgi_native_source(const uint16_t *vram, const GpuDdgiCard *card, uint16_t *snapshot, int copy) {
    const int depth = (card->texpage >> 7) & 3, words = depth == 0 ? 64 : depth == 1 ? 128 : 256;
    const int first = card->uv[1] < card->uv[3] ? card->uv[1] : card->uv[3];
    const int last = card->uv[1] > card->uv[3] ? card->uv[1] : card->uv[3];
    if (!snapshot || !psx_ddgi_native_source_words(card)) return 0;
    for (int row = first; row < last; ++row, snapshot += words)
        if (!psx_ddgi_native_source_row(vram, (card->texpage & 15) * 64, ((card->texpage >> 4) & 1) * 256 + (row & 255),
                                        words, snapshot, copy)) return 0;
    return depth >= 2 || psx_ddgi_native_source_row(vram, (card->clut & 63) * 16, (card->clut >> 6) & 511,
                                                   depth == 0 ? 16 : 256, snapshot, copy);
}

/* What a card's picture is as drawn, from VRAM now: by the next present the game has put the next frames of its animations
 * where these were. A 16 by 16 grid gives the share of texels not clear (cover), the share of those with the mask bit
 * (blended), their mean colour, and the box of the texels that block light; with `masked`, 32 by 32 bits over that box padded
 * by a cell and a half, and the bounds of the bits set. Without, the bounds are the grid's texels not clear. */
static inline void psx_ddgi_card_look(const uint16_t *vram, GpuDdgiCard *card, int semi, int masked) {
    memset(card->mask, 0, sizeof card->mask);
    memset(card->box, 0, sizeof card->box);
    memset(card->bounds, 0, sizeof card->bounds);
    memset(card->texels, 0, sizeof card->texels);
    card->cover = card->blended = 0.0f;
    const float du = (float)(card->uv[2] - card->uv[0]), dv = (float)(card->uv[3] - card->uv[1]);
    float lo[2] = {1.0f, 1.0f}, hi[2] = {0.0f, 0.0f}, seen_lo[2] = {1.0f, 1.0f}, seen_hi[2] = {0.0f, 0.0f}, sum[3] = {0.0f, 0.0f, 0.0f};
    int opaque = 0, marked = 0;
    for (int j = 0; j < 16; ++j)
        for (int i = 0; i < 16; ++i) {
            const float fx = ((float)i + 0.5f) / 16.0f, fy = ((float)j + 0.5f) / 16.0f;
            const uint16_t texel = psx_ddgi_texel(vram, card->uv[0] + (int)floorf(fx * du), card->uv[1] + (int)floorf(fy * dv),
                                                  card->texpage, card->clut);
            if (!texel) continue;
            ++opaque;
            marked += (texel & 0x8000u) != 0;
            sum[0] += (float)(texel & 31) / 31.0f;
            sum[1] += (float)((texel >> 5) & 31) / 31.0f;
            sum[2] += (float)((texel >> 10) & 31) / 31.0f;
            seen_lo[0] = fminf(seen_lo[0], fx - 0.5f / 16.0f);
            seen_lo[1] = fminf(seen_lo[1], fy - 0.5f / 16.0f);
            seen_hi[0] = fmaxf(seen_hi[0], fx + 0.5f / 16.0f);
            seen_hi[1] = fmaxf(seen_hi[1], fy + 0.5f / 16.0f);
            if (!psx_ddgi_blocks(texel, semi)) continue;
            lo[0] = fminf(lo[0], fx - 1.5f / 16.0f);
            lo[1] = fminf(lo[1], fy - 1.5f / 16.0f);
            hi[0] = fmaxf(hi[0], fx + 1.5f / 16.0f);
            hi[1] = fmaxf(hi[1], fy + 1.5f / 16.0f);
        }
    if (!opaque) return;
    card->cover = (float)opaque / 256.0f;
    card->blended = (float)marked / (float)opaque;
    for (int k = 0; k < 3; ++k) card->texels[k] = sum[k] / (float)opaque;
    if (!masked) {
        card->bounds[0] = seen_lo[0];
        card->bounds[1] = seen_lo[1];
        card->bounds[2] = seen_hi[0];
        card->bounds[3] = seen_hi[1];
        return;
    }
    if (hi[0] <= lo[0] || hi[1] <= lo[1]) return;
    for (int a = 0; a < 2; ++a) {
        lo[a] = fmaxf(lo[a], 0.0f);
        hi[a] = fminf(hi[a], 1.0f);
    }
    int us[32], first_column = 32, last_column = -1, first_row = GPU_DDGI_MASK_ROWS, last_row = -1;
    for (int column = 0; column < 32; ++column)
        us[column] = card->uv[0] + (int)floorf((lo[0] + ((float)column + 0.5f) / 32.0f * (hi[0] - lo[0])) * du);
    for (int row = 0; row < GPU_DDGI_MASK_ROWS; ++row) {
        const float fy = lo[1] + ((float)row + 0.5f) / (float)GPU_DDGI_MASK_ROWS * (hi[1] - lo[1]);
        const int v = card->uv[1] + (int)floorf(fy * dv);
        uint32_t bits = 0;
        for (int column = 0; column < 32; ++column) {
            const uint16_t texel = psx_ddgi_texel(vram, us[column], v, card->texpage, card->clut);
            if (psx_ddgi_blocks(texel, semi)) {
                bits |= 1u << column;
                first_column = column < first_column ? column : first_column;
                last_column = column > last_column ? column : last_column;
            }
        }
        card->mask[row] = bits;
        if (bits) {
            first_row = row < first_row ? row : first_row;
            last_row = row;
        }
    }
    card->box[0] = lo[0];
    card->box[1] = lo[1];
    card->box[2] = hi[0];
    card->box[3] = hi[1];
    if (last_row < 0) return;
    card->bounds[0] = lo[0] + (float)first_column / 32.0f * (hi[0] - lo[0]);
    card->bounds[1] = lo[1] + (float)first_row / (float)GPU_DDGI_MASK_ROWS * (hi[1] - lo[1]);
    card->bounds[2] = lo[0] + (float)(last_column + 1) / 32.0f * (hi[0] - lo[0]);
    card->bounds[3] = lo[1] + (float)(last_row + 1) / (float)GPU_DDGI_MASK_ROWS * (hi[1] - lo[1]);
}

/* The share of a card's texels that block light: a semi-transparent sprite's with the mask bit blend. An enemy with
 * translucent parts blends more than half of them in some frames of its animation and still throws a shadow. */
static inline float psx_ddgi_card_blocking(const GpuDdgiCard *card) {
    return card->cover * ((card->flags & 1) ? 1.0f - card->blended : 1.0f);
}

static inline float psx_ddgi_caster_coverage(const GpuDdgiCard *card, int native_kept) {
    const float previous = psx_ddgi_card_blocking(card);
    return native_kept ? fmaxf(previous, card->native_mask.coverage) : previous;
}

/* Where a caster's picture stands: the centre of the card's box and its half sizes, the card's own halves wide and tall. */
static inline void psx_ddgi_box_picture(const GpuDdgiCard *card, float wide, float tall, float picture[3], float *half_width,
                                        float *half_height) {
    const float bx = card->box[0] + card->box[2] - 1.0f, by = card->box[1] + card->box[3] - 1.0f;
    for (int a = 0; a < 3; ++a) picture[a] = card->centre[a] + card->across[a] * bx + card->down[a] * by;
    *half_width = wide * (card->box[2] - card->box[0]);
    *half_height = tall * (card->box[3] - card->box[1]);
}

#endif
