/* A real hidden Vulkan surface exercises the command buffer and the guest-visible VRAM mirror together. */
#include "gpu.h"
#include "gpu_render.h"
#include "gpu_vk_renderer.h"
#include "gpu_vk_surface.h"
#include "gpu_vk_light_graph.h"
#include "gpu_vram_dirty.h"
#include "host_osd.h"
#include "psx_host_menu.h"
#include "psx_rewind.h"
#include "psx_sdl.h"
#include "video_telemetry.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const GpuRenderBackend *vk_backend_get(void);
static uint16_t vram[1024 * 512], movie[480 * 240];
static uint32_t picture[400 * 64 * 4 * 4];
static int scale = 1, accepted_presents, draw_osd, overlays_written;
static uint32_t text_pixels[256 * 48], volume_pixels[256 * 32], rewind_pixels[128 * 272], menu_pixels[80 * 32];
static GpuDisplayInfo display = {.width = 320, .height = 240};
int g_psx_vram_dirty_tracking, g_ws_bd_stretch_on, g_ws_bd_stretch_pct;

static int want_thumbnail, got_thumbnail, color_request, color_result;
int gpu_shown_snapshot_claim(void) {
    int width = want_thumbnail;
    want_thumbnail = 0;
    return width;
}
void gpu_shown_snapshot_store(uint8_t *rgb, int w, int h, int sequence) {
    if (color_request) {
        if (rgb && w == 320 && h == 240) {
            const uint8_t *pixel = rgb + 3 * (120 * w + 160);
            color_result = color_request == 1
                               ? (pixel[0] > 40 && abs((int)pixel[0] - (int)pixel[2]) < 3 && pixel[1] < 3)
                               : (pixel[0] < 3 && pixel[1] < 3 && pixel[2] > 245);
        }
        color_request = 0;
        free(rgb);
        return;
    }

    if (rgb && w == 320 && h == 240 && sequence == -1) {
        const unsigned char *red = rgb + 3 * (14 * w + 12), *green = rgb + 3 * (115 * w + 70);
        got_thumbnail = red[0] == 255 && !red[1] && !red[2] && !green[0] && green[1] == 255 && !green[2];
    }
    free(rgb);
}
void psx_ddgi_end_vk(void) {}
int psx_ddgi_render_vk(int source_y, int height, int width, int scale, int target_w, int target_h, int x, int y,
                       int mode, float fx, float fy, float sine, float cosine, int between, float alpha, int samples,
                       const float clear[3]) {
    (void)source_y;
    (void)height;
    (void)width;
    (void)scale;
    (void)target_w;
    (void)target_h;
    (void)x;
    (void)y;
    (void)mode;
    (void)fx;
    (void)fy;
    (void)sine;
    (void)cosine;
    (void)between;
    (void)alpha;
    (void)samples;
    (void)clear;
    return 0;
}

void gpu_get_display_info(GpuDisplayInfo *out) {
    *out = display;
}
int gpu_display_is_depth24(void) {
    return display.depth24;
}
void gpu_depth24_upload_span_reset(void) {}
void gpu_vram_dirty_mark_row_impl(uint32_t y) {
    (void)y;
}
void gpu_vram_dirty_mark_rect(int x, int y, int w, int h) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}
void gpu_vram_dirty_mark_all(void) {}
int psx_ws_prim_in_backdrop(void) {
    return 0;
}
int psx_netplay_active(void) {
    return 0;
}
int host_osd_image(const uint32_t **pixels, int *w, int *h) {
    if (!draw_osd)
        return 0;
    *pixels = text_pixels;
    *w = 256;
    *h = 48;
    return 1;
}
int host_osd_volume_image(const uint32_t **pixels, int *w, int *h) {
    *pixels = volume_pixels;
    *w = 256;
    *h = 32;
    return draw_osd;
}
int psx_host_menu_overlay_image(const uint32_t **pixels, int *w, int *h) {
    *pixels = menu_pixels;
    *w = 80;
    *h = 32;
    return draw_osd;
}
int psx_rewind_overlay_image(const uint32_t **pixels, int *w, int *h) {
    *pixels = rewind_pixels;
    *w = 128;
    *h = 272;
    return draw_osd;
}
float psx_rewind_slide(void) {
    return 1.0f;
}
void host_osd_present_done(void) {
    overlays_written += draw_osd;
}
void psx_video_telemetry_compose(int renderer, int scale, int sw, int sh, int dw, int dh, int vw, int vh) {
    (void)renderer;
    (void)scale;
    (void)sw;
    (void)sh;
    (void)vw;
    (void)vh;
    printf("test drawable %d %d\n", dw, dh);
}
void psx_video_telemetry_present(int result) {
    accepted_presents += result == 1;
}
void psx_fatal_halt(const char *reason) {
    fprintf(stderr, "%s\n", reason);
    exit(1);
}

static int expect_pixel(const GpuRenderBackend *gpu, int x, int y, uint16_t expected, const char *scenario) {
    const uint16_t actual = gpu->vram_read(x, y);
    if (actual == expected)
        return 1;
    fprintf(stderr, "%s at %d,%d: got %04x, expected %04x\n", scenario, x, y, actual, expected);
    return 0;
}

static void textured(const GpuRenderBackend *gpu, int x, int page, int u, int v) {
    gpu->draw_textured_triangle(x, 8, u, v, x + 12, 8, u, v, x, 20, u, v, 0, 0, (uint16_t)page);
}

static int gpu_packets(const GpuRenderBackend *gpu) {
    gpu->set_draw_area(0, 0, 1023, 511);
    gpu->set_color_modulation(128, 128, 128, 1);
    gpu->draw_flat_triangle(4, 4, 20, 4, 4, 20, 0x001f);
    if (!expect_pixel(gpu, 7, 7, 0x001f, "GP0 read before present"))
        return 0;

    const uint16_t texels[2] = {0x801f, 0x03e0};
    gpu->vram_transfer_in(640, 0, 2, 1, texels);
    for (int order = 0; order < 2; ++order) {
        const int x = 30 + order * 20;
        gpu->set_mask_bits(0, 0);
        textured(gpu, x, 0x10a, order, 0);
        textured(gpu, x, 0x10a, 1 - order, 0);
        gpu->set_mask_bits(0, 1);
        gpu->draw_flat_triangle(x, 8, x + 12, 8, x, 20, 0x7c00);
        if (!expect_pixel(gpu, x + 2, 10, order ? 0x801f : 0x7c00, "overlapping STP mask"))
            return 0;
    }
    gpu->set_mask_bits(0, 0);
    const uint16_t indices = 0x1111;
    uint16_t palette[16] = {0};
    gpu->vram_transfer_in(640, 32, 1, 1, &indices);
    for (int pass = 0; pass < 3; ++pass) {
        const int x = 110 + pass * 20;
        palette[1] = pass == 1 ? 0x801f : 0x03e0;
        if (pass == 2) gpu->vram_transfer_in(705, 32, 1, 1, palette + 1);
        else gpu->vram_transfer_in(704, 32, 16, 1, palette);
        for (int repeat = 0; repeat < 2; ++repeat)
            gpu->draw_textured_triangle(x, 8, 0, 32, x + 12, 8, 0, 32, x, 20, 0, 32, 704, 32, 10);
        gpu->set_mask_bits(0, 1);
        gpu->draw_flat_triangle(x, 8, x + 7, 8, x, 15, 0x7c00);
        if (!expect_pixel(gpu, x + 7, 10, palette[1], "indexed color after palette replacement") ||
            !expect_pixel(gpu, x + 2, 10, pass == 1 ? 0x801f : 0x7c00, "indexed stencil after palette replacement"))
            return 0;
        gpu->set_mask_bits(0, 0);
    }
    const uint16_t wrap[] = {0x1122, 0x3344};
    gpu->vram_transfer_in(1023, 100, 2, 1, wrap);
    gpu->copy_rect(1023, 100, 180, 90, 2, 1);
    gpu->copy_rect(180, 90, 1023, 91, 2, 1);
    if (!expect_pixel(gpu, 180, 90, wrap[0], "wrapped GPU source") ||
        !expect_pixel(gpu, 0, 91, wrap[1], "wrapped GPU destination"))
        return 0;
    gpu->copy_rect(180, 90, 180, 91, 2, 3);
    if (!expect_pixel(gpu, 181, 93, wrap[1], "forward overlapping GPU rows"))
        return 0;

    display.depth24 = 1;
    gpu->display_mode_changed();
    for (size_t i = 0; i < sizeof movie / sizeof *movie; ++i)
        movie[i] = 0x2314;
    gpu->vram_transfer_in(0, 0, 480, 240, movie);
    gpu->copy_rect(0, 2, 650, 265, 2, 2);
    gpu->vram_transfer_in(1023, 302, 2, 1, wrap);
    gpu->copy_rect(1023, 302, 1023, 305, 2, 1);
    gpu->draw_textured_triangle(680, 270, 0, 2, 692, 270, 0, 2, 680, 282, 0, 2, 0, 0, 0x100);
    display.depth24 = 0;
    gpu->display_mode_changed();
    textured(gpu, 80, 0x11a, 10, 9);
    textured(gpu, 100, 0x11a, 42, 16);
    textured(gpu, 210, 0x100, 7, 3);
    return expect_pixel(gpu, 212, 10, 0x2314, "packed movie words survive GP1 mode switch") &&
           expect_pixel(gpu, 82, 10, 0x2314, "RGB888 movie copy sampled as a texture") &&
           expect_pixel(gpu, 102, 10, 0x2314, "RGB888 raster output sampled as a texture") &&
           expect_pixel(gpu, 0, 305, wrap[1], "wrapped RGB888 destination");
}

static int read_display(const GpuRenderBackend *gpu, int width) {
    return gpu->render_wide_display(picture, width * scale * 4, 0, 0, 64) == width * 64 * scale * scale;
}

static uint32_t display_pixel(int width, int x, int y) {
    return picture[(size_t)y * width * scale * scale + x * scale] & 0x00ffffff;
}

static int geometry(const GpuRenderBackend *gpu, int width) {
    const int margin = (width - 320) / 2;
    gpu->wide_configure(width, margin);
    gpu->wide_set_target(0);
    gpu->wide_clear(0, 0, 64, 0);
    gpu->set_geometry_correction(1);
    gpu->set_world_triangle(1);
    gpu->set_precise_triangle(1, (150 << 16) + 16384, 8 << 16, (165 << 16) + 16384, 8 << 16, (150 << 16) + 16384,
                              23 << 16);
    gpu->draw_flat_triangle(120, 8, 135, 8, 120, 23, 0x001f);
    if (!expect_pixel(gpu, 122, 10, 0x001f, "canonical triangle") ||
        !expect_pixel(gpu, 152, 10, 0x2314, "display-only coordinates preserve previous VRAM"))
        return 0;
    if (!read_display(gpu, width) || (display_pixel(width, margin + 152, 10) & 0x00ff0000) == 0 ||
        display_pixel(width, margin + 122, 10) != 0) {
        fprintf(stderr, "display-only geometry failed at width %d\n", width);
        return 0;
    }
    const uint16_t texels[] = {0x001f, 0x7c00};
    gpu->vram_transfer_in(640, 0, 2, 1, texels);
    const float sides[4] = {8.25f, 0.5f, 8.75f, 0.25f};
    const float card[10] = {12.25f, 12.5f, 0.0f, 0.5f, 0.25f, 0.0f, 0.75f, 1.5f, 0.0f, 0.0f};
    gpu->set_temporal_sprite(100.0f, sides);
    gpu->draw_textured_rect_scaled(230, 24, 5, 6, 0, 0, 1, 1, 0, 0, 0x10a);
    gpu->set_temporal_sprite(100.0f, sides);
    gpu->set_sprite_card(card, 0);
    gpu->draw_textured_rect_scaled(250, 24, 5, 6, 0, 0, 1, 1, 0, 0, 0x10a);
    gpu->set_flat_sides(1.0f, 1.0f);
    gpu->draw_textured_rect_scaled(280, 24, 5, 6, 0, 0, 1, 1, 0, 0, 0x10a);
    if (!read_display(gpu, width))
        return 0;
    if (!(display_pixel(width, margin + 240, 26) & 0x00ff0000) ||
        !(display_pixel(width, margin + 264, 26) & 0x00ff0000) ||
        !(display_pixel(width, margin + 285, 26) & 0x00ff0000) || (display_pixel(width, margin + 232, 26) & 0xffffff) ||
        (display_pixel(width, margin + 252, 26) & 0xffffff) ||
        !expect_pixel(gpu, 232, 26, 0x001f, "sprite keeps its GP0 rectangle"))
        return 0;
    if (scale == 4) {
        const size_t edge = (size_t)26 * width * scale * scale + (238 + margin) * scale;
        if ((picture[edge] & 0xffffff) || !(picture[edge + 2] & 0xff0000)) {
            fprintf(stderr, "fractional sprite edge did not move between native pixels\n");
            return 0;
        }
    }
    uint32_t nearest[24 * 4];
    uint16_t native[2][24];
    for (int filter = 0; filter < 2; ++filter) {
        gpu->set_texture_filter(filter);
        gpu->draw_textured_rect_scaled(192, 38, 24, 4, 0, 0, 2, 1, 0, 0, 0x10a);
        gpu->vram_transfer_out(192, 39, 24, 1, native[filter]);
        if (!read_display(gpu, width))
            return 0;
        const uint32_t *row = picture + (size_t)39 * width * scale * scale + (margin + 192) * scale;
        const size_t row_bytes = (size_t)24 * scale * sizeof *row;
        if (filter == 0)
            memcpy(nearest, row, row_bytes);
        else if (memcmp(nearest, row, row_bytes) == 0 || memcmp(native[0], native[1], sizeof native[0]) != 0) {
            fprintf(stderr, "display-only texture filtering failed at width %d\n", width);
            return 0;
        }
    }
    return 1;
}

static int color_mode_case(const GpuRenderBackend *gpu, int mode, int pixels) {
    const PsxShownPicture plan[] = {{.frame = 0, .kind = 0, .alpha = 1},
                                    {.frame = 1, .kind = 1, .alpha = .5f},
                                    {.frame = 1, .kind = 0, .alpha = 1}};
    const int live = vk_renderer_set_interpolation(1, 120, 120, mode);
    if (live != vk_renderer_interpolation_enabled() ||
        (!live && vk_renderer_shown_script(plan, 3, 1000, 100)) ||
        !vk_renderer_configure_interpolation(1, 120, 120, mode) || !vk_renderer_shown_script(plan, 3, 1000, 100) ||
        !vk_renderer_interpolation_enabled())
        return 0;
    gpu->wide_set_target(0);
    vk_renderer_before_pace(0, 0, 1000, NULL, 0, 0);
    gpu->wide_clear(0, 0, 240, 0x001f);
    vk_renderer_present_wide(0, 0, 240, 0);
    color_request = pixels ? mode + 1 : 0;
    want_thumbnail = pixels ? 320 : 0;
    color_result = 0;
    vk_renderer_before_pace(0, 0, 1100, NULL, 0, 0);
    gpu->wide_clear(0, 0, 240, 0x7c00);
    vk_renderer_present_wide(0, 0, 240, 0);
    if (!read_display(gpu, 400))
        return 0;
    vk_renderer_snapshot_poll();
    unsigned shown, missed, left;
    vk_renderer_shown_counts(&shown, &missed, NULL, NULL, &left);
    vk_renderer_set_interpolation(0, 120, 120, mode);
    if ((pixels && !color_result) || shown != 3 || missed || left) {
        fprintf(stderr, "colour interpolation %d: pixel=%d, shown=%u, missed=%u, left=%u\n", mode, color_result, shown,
                missed, left);
        return 0;
    }
    return 1;
}

static int pitched_wall(const GpuRenderBackend *gpu) {
    vk_renderer_set_world_depth(1);
    gpu->wide_configure(320, 0);
    gpu->wide_set_target(0);
    gpu->set_mask_bits(0, 0);
    gpu->set_geometry_correction(1);
    gpu->set_presentation_yaw(0, 256, 160, 120, 96.06667, 128);
    vk_renderer_begin_view_faces(0, 1);
    if (vk_renderer_collecting_view_faces())
        return 0;
    gpu->set_presentation_yaw(0, 256, 160, 144.41731, 96.06667, 128);
    vk_renderer_begin_view_faces(0, 1);
    const int xy[4][3] = {{465, -96, 1056}, {323, -6, 1464}, {339, -69, 1056}, {646, -327, 336}};
    uint32_t packed[4];
    PsxViewQuad face = {.page = 0x10a, .command = 0x3d, .left = -1048576, .right = 1048576};
    for (int i = 0; i < 4; ++i) {
        packed[i] = (uint16_t)xy[i][0] | ((uint32_t)(uint16_t)xy[i][1] << 16);
        face.corner[i] =
            (PsxVkViewCorner){.x = (float)xy[i][0], .y = (float)xy[i][1], .depth = (float)xy[i][2], .rgb = 0x808080};
    }
    if (!vk_renderer_collecting_view_faces() || !vk_renderer_view_bounds_intersect(packed))
        return 0;
    const uint16_t red = 0x001f;
    gpu->vram_transfer_in(640, 0, 1, 1, &red);
    const uint16_t original = gpu->vram_read(310, 3);
    gpu->wide_clear(0, 0, 240, 0x2288);
    if (!read_display(gpu, 320))
        return 0;
    uint32_t background = display_pixel(320, 310, 3);
    for (unsigned command = 0x3e; command <= 0x3f; ++command) {
        vk_renderer_begin_view_faces(0, 1);
        face.command = (uint8_t)command;
        vk_renderer_stage_view_quad(&face);
        gpu->wide_clear(0, 0, 240, 0x2288);
        if (!read_display(gpu, 320) || display_pixel(320, 310, 3) != background)
            return 0;
    }
    vk_renderer_begin_view_faces(0, 1);
    face.command = 0x3d;
    vk_renderer_stage_view_quad(&face);
    gpu->wide_clear(0, 0, 240, 0x2288);
    if (!read_display(gpu, 320) || display_pixel(320, 310, 3) != 0xff0000u || gpu->vram_read(310, 3) != original) {
        fprintf(stderr, "recovered ceiling face did not cover the visual pixel independently of canonical VRAM\n");
        return 0;
    }
    vk_renderer_set_world_depth(0);
    face.order = 10;
    face.bucket = 0x10028;
    face.before = 0x800028;
    vk_renderer_begin_view_faces(0, 1);
    vk_renderer_stage_view_quad(&face);
    gpu->wide_clear(0, 0, 240, 0x2288);
    gpu->draw_flat_rect(310, 3, 1, 1, 0x7c00);
    vk_renderer_visit_view_link(face.before);
    if (!read_display(gpu, 320) || display_pixel(320, 310, 3) != 0x0000ffu)
        return 0;
    vk_renderer_visit_view_link(face.bucket);
    vk_renderer_visit_view_link(face.before);
    if (!read_display(gpu, 320) || display_pixel(320, 310, 3) != 0xff0000u || gpu->vram_read(310, 3) != 0x7c00)
        return 0;
    gpu->draw_flat_rect(310, 3, 1, 1, 0x03e0);
    if (!read_display(gpu, 320) || display_pixel(320, 310, 3) != 0x00ff00u)
        return 0;
    gpu->wide_clear(0, 0, 240, 0x2288);
    vk_renderer_visit_view_link(face.bucket);
    vk_renderer_visit_view_link(face.before);
    if (vk_renderer_pending_view_links || !read_display(gpu, 320) || display_pixel(320, 310, 3) != background)
        return 0;
    vk_renderer_begin_view_faces(0, 1);
    vk_renderer_stage_view_quad(&face);
    PsxViewQuad later = face;
    later.before += 52;
    vk_renderer_stage_view_quad(&later);
    gpu->wide_clear(0, 0, 240, 0x2288);
    vk_renderer_visit_view_link(face.bucket);
    vk_renderer_visit_view_link(face.before);
    if (!vk_renderer_pending_view_links || !read_display(gpu, 320) || display_pixel(320, 310, 3) != 0xff0000u)
        return 0;
    vk_renderer_begin_view_faces(240, 1);
    gpu->wide_clear(0, 0, 240, 0x2288);
    vk_renderer_visit_view_link(face.before);
    if (!read_display(gpu, 320) || display_pixel(320, 310, 3) != background)
        return 0;
    vk_renderer_visit_view_link(later.before);
    if (vk_renderer_pending_view_links || !vk_renderer_collecting_view_faces() || !read_display(gpu, 320) ||
        display_pixel(320, 310, 3) != 0xff0000u)
        return 0;
    return 1;
}

int main(int argc, char **argv) {
    const int require_capture = argc > 1 && strcmp(argv[1], "pixels") == 0;
    if (argc > 1 && strcmp(argv[1], "4") == 0)
        scale = 4;
#ifdef _WIN32
    /* Global window hooks can inject a third-party render pass into this hidden test's presentation. */
    PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY policy = {0};
    policy.DisableExtensionPoints = 1;
    SetProcessMitigationPolicy(ProcessExtensionPointDisablePolicy, &policy, sizeof policy);
#endif
    const VkSurfaceFormatKHR formats[] = {{VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
                                          {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
                                          {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};
    if (vk_surface_choose(formats, 3).format != VK_FORMAT_R8G8B8A8_UNORM)
        return 1;
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
        return 77;
    SDL_Window *window =
        SDL_CreateWindow("Vulkan renderer test", 0, 0, 320, 240, SDL_WINDOW_HIDDEN | SDL_WINDOW_VULKAN);
    if (!window) {
        fprintf(stderr, "%s\n", SDL_GetError());
        SDL_Quit();
        return 77;
    }
    const GpuRenderBackend *gpu = vk_backend_get();
    gpu->init(vram);
    gpu->set_scale(scale);
    const int initialized = vk_renderer_init_context(window);
    const int pixels = initialized && vk_renderer_snapshot_supported();
    if (require_capture && initialized && !pixels) {
        fprintf(stderr, "Surface does not support Vulkan image capture\n");
        vk_renderer_shutdown();
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 77;
    }
    int ok = initialized && gpu_packets(gpu) && geometry(gpu, 320) && geometry(gpu, 400);
    if (ok && scale == 4 && vk_renderer_internal_scale_live_capable()) {
        uint16_t before[24], after[24];
        gpu->vram_transfer_out(192, 39, 24, 1, before);
        vk_renderer_set_multisampling(4, 1);
        gpu->set_mask_bits(1, 0);
        gpu->wide_set_target(0);
        gpu->draw_flat_rect(8, 8, 2, 2, 0x801f);
        ok = vk_renderer_set_internal_scale_live(2) == 2;
        scale = 2;
        if (ok)
            ok = read_display(gpu, 400) && (display_pixel(400, 192, 10) & 0xff0000u) != 0;
        vk_renderer_set_multisampling(1, 0);
        gpu->wide_set_target(0);
        gpu->set_mask_bits(0, 1);
        gpu->draw_flat_rect(8, 8, 2, 2, 0x7c00);
        if (ok)
            ok = read_display(gpu, 400) && (display_pixel(400, 48, 8) & 0xff0000u) != 0 &&
                 (display_pixel(400, 48, 8) & 0xffu) == 0;
        gpu->set_mask_bits(0, 0);
        gpu->wide_copy_rows(0, 8, 8, 16, 8, 2, 2);
        gpu->set_mask_bits(0, 1);
        gpu->draw_flat_rect(16, 8, 2, 2, 0x7c00);
        if (ok)
            ok = read_display(gpu, 400) && (display_pixel(400, 56, 8) & 0xff0000u) != 0 &&
                 (display_pixel(400, 56, 8) & 0xffu) == 0;
        gpu->set_mask_bits(0, 0);
        gpu->draw_flat_rect(12, 8, 2, 2, 0x03e0);
        if (ok)
            ok = vk_renderer_set_internal_scale_live(4) == 4;
        scale = 4;
        gpu->vram_transfer_out(192, 39, 24, 1, after);
        ok = ok && !memcmp(before, after, sizeof before);
        if (!ok)
            fprintf(stderr, "live scale lost a displayed triangle or guest VRAM words\n");
    }
    if (ok) {
        for (size_t i = 0; i < sizeof text_pixels / sizeof *text_pixels; ++i)
            text_pixels[i] = 0xffff0000u;
        for (size_t i = 0; i < sizeof volume_pixels / sizeof *volume_pixels; ++i)
            volume_pixels[i] = 0xff00ff00u;
        for (size_t i = 0; i < sizeof rewind_pixels / sizeof *rewind_pixels; ++i)
            rewind_pixels[i] = i < 128 * 32 ? 0xffff00ffu : 0xff0000ffu;
        for (size_t i = 0; i < sizeof menu_pixels / sizeof *menu_pixels; ++i)
            menu_pixels[i] = 0xffffff00u;
        vk_renderer_gpu_busy_enable(1);
        draw_osd = 1;
        want_thumbnail = pixels ? 320 : 0;
        vk_renderer_set_present_mode(0);
        vk_renderer_present_wide(0, 0, 64, 0);
        vk_renderer_set_present_mode(1);
        vk_renderer_present_vram(0, 0, 320, 64, 1, 1);
        ok = accepted_presents == 2 && overlays_written == 2;
        if (ok)
            ok = read_display(gpu, 400) != 0;
        int timed = 0;
        double milliseconds = vk_renderer_gpu_busy_ms(&timed);
        if (timed)
            ok = ok && milliseconds > 0;
        vk_renderer_gpu_busy_enable(0);
    }
    if (ok) {
        draw_osd = 0;
        ok = color_mode_case(gpu, 0, pixels) && color_mode_case(gpu, 1, pixels) && pitched_wall(gpu);
    }
    if (initialized)
        vk_renderer_shutdown();
    ok = ok && (!pixels || got_thumbnail);
    SDL_DestroyWindow(window);
    SDL_Quit();
    if (ok)
        puts("VRAM, STP, RGB888, 4:3 and wide geometry/filtering passed");
    return ok ? 0 : 1;
}
