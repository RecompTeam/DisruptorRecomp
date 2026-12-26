/* GP0 A0 and GPUREAD use these backend entries on either side of the recorder. */
#include "render_thread.h"

enum {
    RECORDER_TEXTURE_X = 1023, RECORDER_TEXTURE_Y = 40,
    RECORDER_CLUT_X = 512, RECORDER_CLUT_Y = 120,
    RECORDER_PAGE = 0x008f, RECORDER_U = 126,
    RECORDER_WIDTH = 6, RECORDER_HEIGHT = 2, RECORDER_TARGET_Y = 24,
    RECORDER_DISPLAY_WIDTH = 320
};

static const uint16_t recorder_texels_a[] = {0x0201, 0x0103, 0x0302, 0x0102, 0x0301, 0x0203};
static const uint16_t recorder_texels_b[] = {0x0303, 0x0201, 0x0302, 0x0302, 0x0101, 0x0203};
static const uint16_t recorder_palette_a[] = {0, 0x001f, 0x03e0, 0xfc00};
static const uint16_t recorder_palette_b[] = {0, 0x03ff, 0x7fe0, 0xfc1f};

static int test_hud_glyph;
int gpu_current_hud_glyph(void) { return rt_on_render_thread() ? 0 : test_hud_glyph; }

static uint64_t recorder_records(void) {
    RtStats stats;
    rt_get_stats(&stats);
    return stats.records;
}

static int recorder_isolated_command(int enabled, uint64_t before, const char *name) {
    if (!enabled) return 1;
    /* The frame marker is not counted as a record. This interval contains only the tested command. */
    vk_renderer_recorder_frame_end();
    rt_drain();
    RtStats stats;
    rt_get_stats(&stats);
    if (stats.running && stats.records > before && stats.frames_consumed == stats.frames_produced) return 1;
    fprintf(stderr, "%s did not complete through the recorder\n", name);
    return 0;
}

static void recorder_upload(const GpuRenderBackend *gpu, int x, int y, int w, int h, const uint16_t *data) {
    volatile uint16_t caller_words[6];
    const int words = w * h;
    for (int i = 0; i < words; ++i) caller_words[i] = data[i];
    gpu->vram_transfer_in(x, y, w, h, (const uint16_t *)caller_words);
    /* A deferred upload must not retain the caller's storage. */
    for (int i = 0; i < words; ++i) caller_words[i] = 0x4210;
}

static void recorder_draw_indexed(const GpuRenderBackend *gpu, int x) {
    gpu->draw_textured_rect(x, RECORDER_TARGET_Y, RECORDER_WIDTH, RECORDER_HEIGHT, RECORDER_U, RECORDER_TEXTURE_Y,
                            RECORDER_CLUT_X, RECORDER_CLUT_Y, RECORDER_PAGE);
}

static int recorder_expect_words(const GpuRenderBackend *gpu, int x, int y, int w, int h,
                                 const uint16_t *expected, const char *name) {
    uint16_t words[RECORDER_WIDTH * RECORDER_HEIGHT];
    gpu->vram_transfer_out(x, y, w, h, words);
    int ok = 1;
    for (int i = 0; i < w * h; ++i) {
        if (words[i] == expected[i]) continue;
        fprintf(stderr, "%s at %d,%d: got %04x, expected %04x\n", name, x + i % w, y + i / w,
                (unsigned)words[i], (unsigned)expected[i]);
        ok = 0;
    }
    return ok;
}

static int recorder_expect_indexed(const GpuRenderBackend *gpu, int x, const uint16_t *indices,
                                   const uint16_t *palette, const char *name, int checked_write) {
    uint16_t expected[RECORDER_WIDTH * RECORDER_HEIGHT];
    for (int i = 0; i < RECORDER_WIDTH * RECORDER_HEIGHT; ++i) {
        const uint16_t color = palette[(indices[i / 2] >> ((i & 1) * 8)) & 0xffu];
        expected[i] = checked_write && !(color & 0x8000u) ? 0x0010 : color;
    }
    return recorder_expect_words(gpu, x, RECORDER_TARGET_Y, RECORDER_WIDTH, RECORDER_HEIGHT, expected, name);
}

static int recorder_read_display_row(const GpuRenderBackend *gpu, int y, int factor) {
    const int width = RECORDER_DISPLAY_WIDTH * factor;
    return gpu->render_wide_display(picture, width * 4, 0, y, 1) == width * factor;
}

static int recorder_expect_display_pixel(const GpuRenderBackend *gpu, int x, int y, int factor, uint32_t expected) {
    if (!recorder_read_display_row(gpu, y, factor)) {
        fprintf(stderr, "Could not read wide display row %d at scale %d\n", y, factor);
        return 0;
    }
    const uint32_t actual = picture[x * factor] & 0xffffffu;
    if (actual == expected) return 1;
    fprintf(stderr, "Wide display at %d,%d scale %d: got %06x, expected %06x\n", x, y, factor,
            (unsigned)actual, (unsigned)expected);
    return 0;
}

static int recorder_hud_outline(const GpuRenderBackend *gpu, int enabled) {
    enum { X = 80, Y = 70, W = 5, H = 3, TEX_Y = 85 };
    const int factor = gpu->scale();
    uint16_t glyph[W * H] = {0};
    const uint16_t background[W] = {0x03e0, 0x03e0, 0x03e0, 0x03e0, 0x03e0};
    const uint16_t guest[W] = {0x03e0, 0x03e0, 0x7fff, 0x03e0, 0x03e0};
    glyph[W + 2] = 0x7fff;
    gpu->wide_clear(0, 0, 96, 0x03e0);
    gpu->vram_transfer_in(640, TEX_Y, W, H, glyph);
    gpu->vram_transfer_in(X, Y + 1, W, 1, background);
    int ok = recorder_expect_display_pixel(gpu, X, Y + 1, factor, 0x00ff00);
    if (enabled) vk_renderer_recorder_frame_end();
    const uint64_t before = recorder_records();
    test_hud_glyph = 64 << 8;  /* One dark texel around the ink. */
    gpu->draw_textured_rect(X, Y, W, H, 0, TEX_Y, 0, 0, 0x010a);
    test_hud_glyph = 0;         /* Replay uses the captured value. */
    ok &= recorder_isolated_command(enabled, before, "HUD glyph draw");
    ok &= recorder_expect_words(gpu, X, Y + 1, W, 1, guest, "Guest VRAM under HUD outline");
    if (!recorder_read_display_row(gpu, Y + 1, factor)) {
        fprintf(stderr, "Could not read HUD outline from the wide display\n");
        return 0;
    }
    const uint32_t expected[W] = {0x00ff00, 0x000000, 0xffffff, 0x000000, 0x00ff00};
    for (int i = 0; i < W; ++i) {
        const uint32_t actual = picture[(X + i) * factor] & 0xffffffu;
        if (actual == expected[i]) continue;
        fprintf(stderr, "HUD glyph at %d,%d: got %06x, expected %06x\n", X + i, Y + 1,
                (unsigned)actual, (unsigned)expected[i]);
        ok = 0;
    }
    return ok;
}

static int staging_retry(const GpuRenderBackend *gpu, int enabled) {
    /* One row larger than the work page can hold in its raw and RGBA representations. */
    static uint16_t upload[1024 * 257];
    for (int allocation = 1; allocation <= 2; ++allocation) {
        const uint16_t color = allocation == 1 ? 0x001f : 0x7c00;
        upload[128 * 1024 + 640] = color;
        if (vk_renderer_test_fail_staging(allocation)) return 0;
        const uint64_t before = recorder_records();
        gpu->vram_transfer_in(0, 0, 1024, 257, upload);
        if (!recorder_isolated_command(enabled, before, "Large A0")) return 0;
        gpu->draw_textured_rect(88, 20, 1, 1, 0, 128, 0, 0, 0x010a);
        if (vk_renderer_test_fail_staging(0)) {
            fprintf(stderr, "Upload did not reach staging allocation %d\n", allocation);
            return 0;
        }
        if (!recorder_expect_words(gpu, 88, 20, 1, 1, &color, "Texture after a staging allocation failure")) return 0;
        /* GPUREAD above repacks the RGBA surface. Its source must match the raw texel used by the draw. */
        if (!recorder_expect_words(gpu, 640, 128, 1, 1, &color, "RGBA source after a staging allocation failure")) return 0;
    }
    return 1;
}

static int recorder_packet_regression(const GpuRenderBackend *gpu, GpuDisplayInfo *display_info, int enabled) {
    gpu->set_draw_area(0, 0, 319, 239);
    gpu->set_draw_offset(0, 0);
    gpu->set_color_modulation(128, 128, 128, 1);
    gpu->set_texture_window(0);
    gpu->set_texture_filter(0);
    gpu->set_semi_transparency(0, 0);
    gpu->set_mask_bits(0, 0);
    gpu->set_geometry_correction(1);
    gpu->wide_configure(320, 0);
    gpu->wide_set_target(0);
    gpu->wide_clear(0, 0, 96, 0);
    if (!vk_renderer_internal_scale_live_capable()) {
        fprintf(stderr, "The recorder regression requires live scaling on the initialized Vulkan adapter\n");
        return 0;
    }
    const int initial_scale = gpu->scale();
    if (enabled && !vk_renderer_recorder_start()) {
        fprintf(stderr, "Vulkan recorder unavailable in the enabled run\n");
        return 0;
    }
    int ok = rt_running() == enabled;
    uint64_t before = recorder_records();
    recorder_upload(gpu, RECORDER_TEXTURE_X, RECORDER_TEXTURE_Y, 3, 2, recorder_texels_a);
    ok &= recorder_isolated_command(enabled, before, "Wrapped indexed A0");
    before = recorder_records();
    recorder_upload(gpu, RECORDER_CLUT_X, RECORDER_CLUT_Y, 4, 1, recorder_palette_a);
    ok &= recorder_isolated_command(enabled, before, "CLUT A0");
    before = recorder_records();
    recorder_draw_indexed(gpu, 20);
    ok &= recorder_isolated_command(enabled, before, "Indexed draw");

    recorder_upload(gpu, RECORDER_CLUT_X, RECORDER_CLUT_Y, 4, 1, recorder_palette_b);
    recorder_draw_indexed(gpu, 40);
    recorder_upload(gpu, RECORDER_TEXTURE_X, RECORDER_TEXTURE_Y, 3, 2, recorder_texels_b);
    recorder_draw_indexed(gpu, 60);
    ok &= recorder_expect_indexed(gpu, 20, recorder_texels_a, recorder_palette_a, "GPUREAD before CLUT replacement", 0);
    ok &= recorder_expect_indexed(gpu, 40, recorder_texels_a, recorder_palette_b, "GPUREAD after CLUT replacement", 0);
    ok &= recorder_expect_indexed(gpu, 60, recorder_texels_b, recorder_palette_b, "GPUREAD after wrapped A0 replacement", 0);

    const uint16_t replacement = 0x0010;
    recorder_upload(gpu, 640, 62, 1, 1, &replacement);
    gpu->set_mask_bits(0, 1);
    if (enabled) vk_renderer_recorder_frame_end();
    before = recorder_records();
    gpu->draw_textured_rect_scaled(60, RECORDER_TARGET_Y, RECORDER_WIDTH, RECORDER_HEIGHT, 0, 62, 1, 63, 0, 0, 0x010a);
    ok &= recorder_isolated_command(enabled, before, "Textured draw with PSX mask check");
    ok &= recorder_expect_indexed(gpu, 60, recorder_texels_b, recorder_palette_b, "GPUREAD after PSX mask check", 1);
    gpu->set_mask_bits(0, 0);

    recorder_upload(gpu, RECORDER_CLUT_X, RECORDER_CLUT_Y, 4, 1, recorder_palette_a);
    recorder_draw_indexed(gpu, 80);
    display_info->depth24 = 1;
    gpu->display_mode_changed();
    const uint16_t movie_words[] = {0x2211, 0x4433, 0x6655};
    recorder_upload(gpu, 360, 111, 3, 1, movie_words);
    display_info->depth24 = 0;
    gpu->display_mode_changed();
    before = recorder_records();
    gpu->draw_textured_rect(100, RECORDER_TARGET_Y, 3, 1, 40, 111, 0, 0, 0x0105);
    ok &= recorder_isolated_command(enabled, before, "Texture draw after the RGB888 transition");
    ok &= recorder_expect_indexed(gpu, 80, recorder_texels_b, recorder_palette_a, "Queued draw before the RGB888 transition", 0);
    ok &= recorder_expect_words(gpu, 100, RECORDER_TARGET_Y, 3, 1, movie_words, "Texture from RGB888 words after the transition");

    const int target = initial_scale == 1 ? 2 : 1;
    recorder_upload(gpu, RECORDER_CLUT_X, RECORDER_CLUT_Y, 4, 1, recorder_palette_b);
    recorder_draw_indexed(gpu, 120);
    const int resized = vk_renderer_set_internal_scale_live(target);
    if (resized != target || gpu->scale() != target) {
        fprintf(stderr, "Internal resize returned %d at scale %d, expected %d\n", resized, gpu->scale(), target);
        ok = 0;
    } else {
        before = recorder_records();
        recorder_draw_indexed(gpu, 140);
        ok &= recorder_isolated_command(enabled, before, "Indexed draw after internal resize");
        ok &= recorder_expect_display_pixel(gpu, 120, RECORDER_TARGET_Y, target, 0xff00ff);
        ok &= recorder_expect_display_pixel(gpu, 140, RECORDER_TARGET_Y, target, 0xff00ff);
        ok &= recorder_expect_indexed(gpu, 120, recorder_texels_b, recorder_palette_b, "Queued draw preserved by internal resize", 0);
        ok &= recorder_expect_indexed(gpu, 140, recorder_texels_b, recorder_palette_b, "GPUREAD from the resized renderer", 0);
        if (vk_renderer_set_internal_scale_live(initial_scale) != initial_scale || gpu->scale() != initial_scale) {
            fprintf(stderr, "Could not restore the initial internal scale %d\n", initial_scale);
            ok = 0;
        }
    }
    ok &= recorder_hud_outline(gpu, enabled);

    ok &= staging_retry(gpu, enabled);
    if (enabled) vk_renderer_recorder_stop();
    ok &= !rt_running();
    fprintf(stderr, "VK_RECORDER_TEST mode=%s A0/CLUT/GPUREAD/mask/RGB888/resize/HUD %s\n",
            enabled ? "on" : "off", ok ? "pass" : "FAIL");
    return ok;
}
