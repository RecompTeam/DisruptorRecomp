#ifdef _MSC_VER
#include <intrin.h>
#endif
/* Texture footprints are expressed in native R16 VRAM words. A page may cross either physical edge. */
enum {
    HISTORY_TILE_W = 32,
    HISTORY_TILE_H = 16,
    HISTORY_COLS = VRAM_W / HISTORY_TILE_W,
    HISTORY_ROWS = VRAM_H / HISTORY_TILE_H
};
typedef struct {
    uint32_t row[HISTORY_ROWS];
} VkTileMask;
static uint64_t s_tile_stamp[HISTORY_ROWS][HISTORY_COLS];
static int s_raw_tracking;
static unsigned first_tile(uint32_t bits) {
#ifdef _MSC_VER
    unsigned long first;
    _BitScanForward(&first, bits);
    return (unsigned)first;
#else
    return (unsigned)__builtin_ctz(bits);
#endif
}
static uint32_t tile_span(unsigned first, unsigned last) {
    return (UINT32_MAX << first) & (UINT32_MAX >> (31 - last));
}
static void tile_rect(VkTileMask *mask, int x, int y, int width, int height) {
    if (width <= 0 || height <= 0)
        return;
    width = SDL_min(width, VRAM_W);
    height = SDL_min(height, VRAM_H);
    int sx = x & (VRAM_W - 1), sy = y & (VRAM_H - 1);
    for (int dy = 0; dy < height;) {
        int height_here = SDL_min(height - dy, VRAM_H - sy);
        int start_x = sx;
        for (int dx = 0; dx < width;) {
            int width_here = SDL_min(width - dx, VRAM_W - start_x);
            uint32_t columns =
                tile_span((unsigned)start_x / HISTORY_TILE_W, (unsigned)(start_x + width_here - 1) / HISTORY_TILE_W);
            for (int j = sy / HISTORY_TILE_H; j <= (sy + height_here - 1) / HISTORY_TILE_H; ++j)
                mask->row[j] |= columns;
            dx += width_here;
            start_x = 0;
        }
        dy += height_here;
        sy = 0;
    }
}
static void raw_tracking_resume(void) {
    if (s_raw_tracking)
        return;
    ++s_raw_revision;
    for (int y = 0; y < HISTORY_ROWS; ++y)
        for (int x = 0; x < HISTORY_COLS; ++x)
            s_tile_stamp[y][x] = s_raw_revision;
    s_raw_tracking = 1;
}
static void raw_changed(int x, int y, int width, int height) {
    if (!between_recording() || s_between_mode != 2) {
        s_raw_tracking = 0;
        return;
    }
    raw_tracking_resume();
    ++s_raw_revision;
    /* CPU upload rectangles have already been split at the wrap. Compute packing writes complete 8x8 groups. */
    const int right = SDL_min(x + width, VRAM_W), end = SDL_min(y + height, VRAM_H);
    for (int j = y / HISTORY_TILE_H; j <= (end - 1) / HISTORY_TILE_H; ++j)
        for (int i = x / HISTORY_TILE_W; i <= (right - 1) / HISTORY_TILE_W; ++i)
            s_tile_stamp[j][i] = s_raw_revision;
}
