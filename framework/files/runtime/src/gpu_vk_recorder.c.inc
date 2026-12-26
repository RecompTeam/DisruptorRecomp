enum {
    VKRT_TRIANGLE = 1,
    VKRT_SET_TEXTURE_FILTER,
    VKRT_SET_SEMI_TRANSPARENCY,
    VKRT_SET_MASK_BITS,
    VKRT_SET_TEXTURE_WINDOW,
    VKRT_SET_COLOR_MODULATION,
    VKRT_SET_GEOMETRY_CORRECTION,
    VKRT_SET_WORLD_TRIANGLE,
    VKRT_SET_COLUMN_BAND,
    VKRT_SET_TEMPORAL_SPRITE_GROUND,
    VKRT_SET_SKY_COLUMN,
    VKRT_SET_UNPINNED_TRIANGLE,
    VKRT_SET_TEMPORAL_DEPTH_TRIANGLE,
    VKRT_SET_SURFACE_DEPTH_TRIANGLE,
    VKRT_SET_TEMPORAL_IDENTITY_TRIANGLE,
    VKRT_SET_FLAT_SIDES,
    VKRT_SET_PRECISE_TRIANGLE,
    VKRT_SET_PERSPECTIVE_TRIANGLE
};
/* Only the producer accesses guest memory. rt_drain hands renderer state back after all published blocks. */
#include "gpu_hd_textures.h"

static void vkrt_execute(void *, const RtCmd *, const void *);

static uint64_t vkrt_thread_id(void) {
#ifdef PSX_SDL3
    return (uint64_t)SDL_GetCurrentThreadID();
#else
    return (uint64_t)SDL_ThreadID();
#endif
}

static struct {
    int enabled, scopes;
    uint64_t producer;
} vkrt;

/* Vulkan needs no thread-specific context. Fences still control device resource lifetimes. */
static void vkrt_context(void *unused, int current) {
    (void)unused;
    (void)current;
}

static void vkrt_require_producer(void) {
    SDL_assert(vkrt_thread_id() == vkrt.producer);
}

/* Snapshot only the fields read from guest state while describing a rectangle. */
typedef struct {
    int semi, raw, held, geometry, window, wide;
    float sky_column;
} VkRtFront;
static VkRtFront vkrt_front;
static void vkrt_front_take(void) {
    vkrt_front = (VkRtFront){s_semi_en ? s_semi_mode : -1, s_mod_raw,       s_sprite_placed, s_geometry_corrected,
                             s_tw_mask_x || s_tw_mask_y,   s_wide_cur >= 0, s_sky_column};
}
typedef struct {
    int x, y, w, h, u0, v0, u1, v1;
    uint16_t cx, cy, page;
    int glyph;
    GpuSceneMaterial material[2];
} VkRtRectangle;

enum { VKRT_RECTANGLE = 0x7000, VKRT_BLOCK, VKRT_NEAR, VKRT_SPRITE, VKRT_CARD, VKRT_UPLOAD };
enum { VKRT_BYTES = 24576 };
typedef struct {
    uint16_t op, bytes;
    uint32_t reserved;
} VkRtEntry;
typedef struct {
    float point[3][3];
} VkRtNear;
static int vkrt_owned;
static unsigned char *vkrt_data;
static uint32_t vkrt_used;
typedef struct {
    float depth, sides[4];
    int placed;
} VkRtSprite;
typedef struct {
    float card[10];
    uint32_t actor;
    int placed;
} VkRtCard;

/* A pending ring reservation stays private until a barrier, a transfer, or the next batch. */
static void vkrt_submit(void) {
    if (vkrt_data) {
        rt_cmd_commit_bytes(vkrt_used);
        vkrt_data = NULL;
        vkrt_used = 0;
    }
}

int vk_renderer_recorder_start(void) {
    if (vkrt.enabled || rt_running() || !s_ctx_ok || !s_ready || gpu_display_is_depth24() || gpu_hd_textures_active())
        return 0;
    depth24_upload_policy();
    flush_cpu_upload();
    if (!s_ctx_ok || !s_ready || s_cpu_owns_rgb888 || s_up_nrects) return 0;
    const RtConfig cfg = {.ring_bytes = 4u << 20, .max_frames = 1, .exec = vkrt_execute, .ctx = vkrt_context};
    vkrt.producer = vkrt_thread_id();
    vkrt_front_take();
    vkrt_owned = 0;
    vkrt.enabled = rt_start(&cfg);
    return vkrt.enabled;
}

void vk_renderer_recorder_stop(void) {
    if (!vkrt.enabled) return;
    vkrt_require_producer();
    vkrt_submit();
    rt_stop();
    memset(&vkrt, 0, sizeof vkrt);
}

static void vkrt_barrier(void) {
    if (!vkrt.enabled || rt_on_render_thread() || vkrt_owned) return;
    vkrt_require_producer();
    vkrt_submit();
    rt_drain();
    vkrt_owned = 1;
}

int vk_renderer_recorder_enter(void) {
    if (!vkrt.enabled || rt_on_render_thread()) return 0;
    vkrt_barrier();
    ++vkrt.scopes;
    return 1;
}

static void vkrt_resume(void) {
    if (!vkrt.enabled || vkrt.scopes || rt_on_render_thread() || !vkrt_owned) return;
    if (!s_ctx_ok || !s_ready || gpu_display_is_depth24() || gpu_hd_textures_active()) return;
    /* The consumer can resume only after synchronous guest writes are visible on the device path. */
    if (!s_up_nrects && !s_cpu_owns_rgb888) {
        vkrt_front_take();
        vkrt_owned = 0;
    }
}

void vk_renderer_recorder_leave(int scope) {
    if (!scope || !vkrt.enabled) return;
    SDL_assert(vkrt.scopes > 0);
    --vkrt.scopes;
    vkrt_resume();
}

void vk_renderer_recorder_frame_end(void) {
    if (!vkrt.enabled || rt_on_render_thread()) return;
    vkrt_resume();
    vkrt_submit();
    rt_frame_end();
}

static int vkrt_can_queue(void) {
    if (!vkrt.enabled || vkrt.scopes || rt_on_render_thread()) return 0;
    vkrt_require_producer();
    if (gpu_display_is_depth24() || gpu_hd_textures_active()) return 0;
    if (vkrt_owned) vkrt_resume();
    return !vkrt_owned;
}

static void *vkrt_payload(uint16_t op, uint32_t size) {
    if (!vkrt_data && !vkrt_can_queue()) return NULL;
    uint32_t bytes = (size + sizeof(VkRtEntry) + 7u) & ~7u;
    if (bytes > VKRT_BYTES) return NULL;
    if (vkrt_used + bytes > VKRT_BYTES) vkrt_submit();
    if (!vkrt_data) {
        vkrt_data = rt_cmd_begin(VKRT_BLOCK, 0, VKRT_BYTES);
        if (!vkrt_data) return NULL;
    }
    VkRtEntry *item = (VkRtEntry *)(vkrt_data + vkrt_used);
    *item = (VkRtEntry){op, (uint16_t)bytes, 0};
    vkrt_used += bytes;
    return item + 1;
}

typedef struct {
    int x[3], y[3], u[3], v[3];
    uint32_t colour[3];
    uint16_t cx, cy, page;
    int shaded, raw;
    GpuSceneMaterial material;
} VkRtTriangle;

static int vkrt_classify(VkRtTriangle *triangle) {
    if (!vkrt_can_queue()) return 0;
#ifdef PSX_HAS_GAME_HOST
    /* Rectangles carry their exact materials. Keep address-dependent archive panels synchronous. */
    if (psx_game_archive_tile(triangle->page, triangle->cx, triangle->cy, triangle->u, triangle->v)) return 0;
    const uint64_t ids[3] = {0};
    /* Semi mode 1 also detects unpinned shock strips. Any special material takes the normal path. */
    gpu_scene_material(&triangle->material, triangle->page, triangle->cx, triangle->cy, triangle->u, triangle->v,
                       triangle->x, triangle->y, NULL, 1, 0, 0, 0, ids, NULL);
    if (triangle->material.tag != 0.0f || triangle->material.family || triangle->material.world_flow) {

        return 0;
    }
#else
    (void)triangle;
#endif
    return 1;
}

typedef struct {
    int x, y, w, h;
} VkRtUpload;
static int vkrt_upload(int x, int y, int w, int h, const uint16_t *source) {
    if (!source || !s_vram || w <= 0 || h <= 0 || w > VRAM_W || h > VRAM_H || (w == VRAM_W && h == VRAM_H) ||
        !vkrt_can_queue())
        return 0;
    size_t size = sizeof(VkRtUpload) + (size_t)w * h * sizeof(uint16_t);
    vkrt_submit();
    VkRtUpload *entry = rt_cmd_begin(VKRT_UPLOAD, 0, (uint32_t)size);
    if (!entry) return 0;
    /* Freeze the exact wrapped CPU words before the guest can reuse or overwrite them. */
    sw_vram_transfer_in(x, y, w, h, source);
    x &= VRAM_W - 1;
    y &= VRAM_H - 1;
    *entry = (VkRtUpload){x, y, w, h};
    uint16_t *frozen = (uint16_t *)(entry + 1);
    const int first = SDL_min(w, VRAM_W - x);
    for (int row = 0; row < h; ++row) {
        const uint16_t *data = s_vram + ((y + row) & (VRAM_H - 1)) * VRAM_W;
        memcpy(frozen + row * w, data + x, (size_t)first * 2);
        if (first < w) memcpy(frozen + row * w + first, data, (size_t)(w - first) * 2);
    }
    rt_cmd_commit();
    return 1;
}
static void vkrt_unpack(const VkRtUpload *entry) {
    const uint16_t *frozen = (const uint16_t *)(entry + 1);
    const int x = entry->x, y = entry->y, w = entry->w, h = entry->h;
    const int first = SDL_min(w, VRAM_W - x);
    for (int row = 0; row < h; ++row) {
        uint16_t *data = s_transfer_copy + ((y + row) & (VRAM_H - 1)) * VRAM_W;
        memcpy(data + x, frozen + row * w, (size_t)first * 2);
        if (first < w) memcpy(data, frozen + row * w + first, (size_t)(w - first) * 2);
    }
    up_add_transfer(x, y, w, h);
}

static int vkrt_push_triangle(VkRtTriangle *triangle) {
    if (!vkrt_classify(triangle)) return 0;
    VkRtTriangle *record = vkrt_payload(VKRT_TRIANGLE, sizeof *record);
    if (!record) return 0;
    *record = *triangle;
    return 1;
}

static void vkrt_draw_textured_triangle(int x0, int y0, int u0, int v0, int x1, int y1, int u1, int v1, int x2, int y2,
                                        int u2, int v2, uint16_t cx, uint16_t cy, uint16_t page) {
    VkRtTriangle triangle = {
        .x = {x0, x1, x2}, .y = {y0, y1, y2}, .u = {u0, u1, u2}, .v = {v0, v1, v2}, .cx = cx, .cy = cy, .page = page};
    if (vkrt_push_triangle(&triangle)) return;
    const int scope = vk_renderer_recorder_enter();
    vkb_draw_textured_triangle(x0, y0, u0, v0, x1, y1, u1, v1, x2, y2, u2, v2, cx, cy, page);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_draw_shaded_textured_triangle(int x0, int y0, int u0, int v0, uint32_t c0, int x1, int y1, int u1,
                                               int v1, uint32_t c1, int x2, int y2, int u2, int v2, uint32_t c2,
                                               uint16_t cx, uint16_t cy, uint16_t page, int raw) {
    VkRtTriangle triangle = {.x = {x0, x1, x2},
                             .y = {y0, y1, y2},
                             .u = {u0, u1, u2},
                             .v = {v0, v1, v2},
                             .colour = {c0, c1, c2},
                             .cx = cx,
                             .cy = cy,
                             .page = page,
                             .shaded = 1,
                             .raw = raw};
    if (vkrt_push_triangle(&triangle)) return;
    const int scope = vk_renderer_recorder_enter();
    vkb_draw_shaded_textured_triangle(x0, y0, u0, v0, c0, x1, y1, u1, v1, c1, x2, y2, u2, v2, c2, cx, cy, page, raw);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_replay_triangle(const VkRtTriangle *p) {
    SDL_assert(!s_cpu_owns_rgb888);
    vkrt_replay_material = &p->material;
    const int *x = p->x, *y = p->y, *u = p->u, *v = p->v;
    if (p->shaded)
        vkb_draw_shaded_textured_triangle(x[0], y[0], u[0], v[0], p->colour[0], x[1], y[1], u[1], v[1], p->colour[1],
                                          x[2], y[2], u[2], v[2], p->colour[2], p->cx, p->cy, p->page, p->raw);
    else
        vkb_draw_textured_triangle(x[0], y[0], u[0], v[0], x[1], y[1], u[1], v[1], x[2], y[2], u[2], v[2], p->cx, p->cy,
                                   p->page);
    vkrt_replay_material = NULL;
}

static int vkrt_push_rect(int x, int y, int w, int h, int u0, int v0, int u1, int v1, uint16_t cx, uint16_t cy,
                          uint16_t tp) {
    if (w <= 0 || h <= 0 || !vkrt_can_queue()) return 0;
    VkRtRectangle rect = {
        .x = x, .y = y, .w = w, .h = h, .u0 = u0, .v0 = v0, .u1 = u1, .v1 = v1, .cx = cx, .cy = cy, .page = tp};
#if defined(PSX_HAS_GAME_HOST) || defined(PSX_VK_RENDERER_TEST)
    if (vkrt_front.wide && !vkrt_front.window && !vkrt_front.held && !vkrt_front.sky_column)
        rect.glyph = gpu_current_hud_glyph();
#endif
#ifdef PSX_HAS_GAME_HOST
    if (vkrt_front.wide && !vkrt_front.window) {
        int limits[4];
        psx_uv_rect_limits(u0, v0, u1, v1, limits);
        psx_uv_rect_mirror_offset(&u0, &v0, &u1, &v1);
        const int xs[2][3] = {{x, x + w, x}, {x + w, x, x + w}}, ys[2][3] = {{y, y, y + h}, {y, y + h, y + h}};
        const int us[2][3] = {{u0, u1, u0}, {u1, u0, u1}}, vs[2][3] = {{v0, v0, v1}, {v0, v1, v1}};
        const uint64_t ids[3] = {0};
        for (int i = 0; i < 2; ++i)
            gpu_scene_material(&rect.material[i], tp, cx, cy, us[i], vs[i], xs[i], ys[i], limits, vkrt_front.semi,
                               vkrt_front.raw, vkrt_front.held, 0, ids, NULL);
    }
#endif
    VkRtRectangle *dst = vkrt_payload(VKRT_RECTANGLE, sizeof rect);
    if (!dst) return 0;
    *dst = rect;
    vkrt_front.held = 0;
    return 1;
}

static void vkrt_replay_rect(const VkRtRectangle *rect) {
    vkrt_replay_material = rect->material;
    vkrt_glyph = rect->glyph;
    vkb_draw_textured_rect_scaled(rect->x, rect->y, rect->w, rect->h, rect->u0, rect->v0, rect->u1, rect->v1, rect->cx,
                                  rect->cy, rect->page);
    vkrt_replay_material = NULL;
}

typedef struct {
    int b;
} VkRt_set_texture_filter;
static void vkrt_set_texture_filter(int b) {
    VkRt_set_texture_filter *payload = vkrt_payload(VKRT_SET_TEXTURE_FILTER, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_texture_filter){b};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_texture_filter(b);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int e;
    int m;
} VkRt_set_semi_transparency;

static void vkrt_set_semi_transparency(int e, int m) {
    VkRt_set_semi_transparency *payload = vkrt_payload(VKRT_SET_SEMI_TRANSPARENCY, sizeof *payload);
    if (payload) {
        sw_set_semi_transparency(e, m);
        *payload = (VkRt_set_semi_transparency){e, m};
        vkrt_front.semi = e ? (m & 3) : -1;
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_semi_transparency(e, m);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int s;
    int c;
} VkRt_set_mask_bits;

static void vkrt_set_mask_bits(int s, int c) {
    VkRt_set_mask_bits *payload = vkrt_payload(VKRT_SET_MASK_BITS, sizeof *payload);
    if (payload) {
        sw_set_mask_bits(s, c);
        *payload = (VkRt_set_mask_bits){s, c};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_mask_bits(s, c);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    uint32_t raw;
} VkRt_set_texture_window;

static void vkrt_set_texture_window(uint32_t raw) {
    VkRt_set_texture_window *payload = vkrt_payload(VKRT_SET_TEXTURE_WINDOW, sizeof *payload);
    if (payload) {
        sw_set_texture_window(raw);
        *payload = (VkRt_set_texture_window){raw};
        vkrt_front.window = (raw & 1023u) != 0;
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_texture_window(raw);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int r;
    int g;
    int b;
    int raw;
} VkRt_set_color_modulation;

static void vkrt_set_color_modulation(int r, int g, int b, int raw) {
    VkRt_set_color_modulation *payload = vkrt_payload(VKRT_SET_COLOR_MODULATION, sizeof *payload);
    if (payload) {
        sw_set_color_modulation(r, g, b, raw);
        *payload = (VkRt_set_color_modulation){r, g, b, raw};
        vkrt_front.raw = raw != 0;
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_color_modulation(r, g, b, raw);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int enabled;
} VkRt_set_geometry_correction;
static void vkrt_set_geometry_correction(int enabled) {
    VkRt_set_geometry_correction *payload = vkrt_payload(VKRT_SET_GEOMETRY_CORRECTION, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_geometry_correction){enabled};
        vkrt_front.geometry = enabled != 0;
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_geometry_correction(enabled);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int world;
} VkRt_set_world_triangle;
static void vkrt_set_world_triangle(int world) {
    VkRt_set_world_triangle *payload = vkrt_payload(VKRT_SET_WORLD_TRIANGLE, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_world_triangle){world};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_world_triangle(world);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int low;
    int high;
    int target;
} VkRt_set_column_band;
static void vkrt_set_column_band(int low, int high, int target) {
    VkRt_set_column_band *payload = vkrt_payload(VKRT_SET_COLUMN_BAND, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_column_band){low, high, target};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_column_band(low, high, target);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    float ground;
    float reach;
} VkRt_set_temporal_sprite_ground;
static void vkrt_set_temporal_sprite_ground(float ground, float reach) {
    VkRt_set_temporal_sprite_ground *payload = vkrt_payload(VKRT_SET_TEMPORAL_SPRITE_GROUND, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_temporal_sprite_ground){ground, reach};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_temporal_sprite_ground(ground, reach);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    float column;
} VkRt_set_sky_column;
static void vkrt_set_sky_column(float column) {
    VkRt_set_sky_column *payload = vkrt_payload(VKRT_SET_SKY_COLUMN, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_sky_column){column};
        vkrt_front.sky_column = column;
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_sky_column(column);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;
    int32_t x2;
    int32_t y2;
} VkRt_set_unpinned_triangle;
static void vkrt_set_unpinned_triangle(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    VkRt_set_unpinned_triangle *payload = vkrt_payload(VKRT_SET_UNPINNED_TRIANGLE, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_unpinned_triangle){x0, y0, x1, y1, x2, y2};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_unpinned_triangle(x0, y0, x1, y1, x2, y2);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int enabled;
    float a;
    float b;
    float c;
} VkRt_set_temporal_depth_triangle;
static void vkrt_set_temporal_depth_triangle(int enabled, float a, float b, float c) {
    VkRt_set_temporal_depth_triangle *payload = vkrt_payload(VKRT_SET_TEMPORAL_DEPTH_TRIANGLE, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_temporal_depth_triangle){enabled, a, b, c};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_temporal_depth(enabled, a, b, c);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    float a;
    float b;
    float c;
} VkRt_set_surface_depth_triangle;
static void vkrt_set_surface_depth_triangle(float a, float b, float c) {
    VkRt_set_surface_depth_triangle *payload = vkrt_payload(VKRT_SET_SURFACE_DEPTH_TRIANGLE, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_surface_depth_triangle){a, b, c};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_surface_depth(a, b, c);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    uint64_t a;
    uint64_t b;
    uint64_t c;
    uint64_t anchor;
} VkRt_set_temporal_identity_triangle;
static void vkrt_set_temporal_identity_triangle(uint64_t a, uint64_t b, uint64_t c, uint64_t anchor) {
    VkRt_set_temporal_identity_triangle *payload = vkrt_payload(VKRT_SET_TEMPORAL_IDENTITY_TRIANGLE, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_temporal_identity_triangle){a, b, c, anchor};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_identity(a, b, c, anchor);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    float left;
    float right;
} VkRt_set_flat_sides;
static void vkrt_set_flat_sides(float left, float right) {
    VkRt_set_flat_sides *payload = vkrt_payload(VKRT_SET_FLAT_SIDES, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_flat_sides){left, right};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_flat_sides(left, right);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int enabled;
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;
    int32_t x2;
    int32_t y2;
} VkRt_set_precise_triangle;
static void vkrt_set_precise_triangle(int enabled, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2,
                                      int32_t y2) {
    VkRt_set_precise_triangle *payload = vkrt_payload(VKRT_SET_PRECISE_TRIANGLE, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_precise_triangle){enabled, x0, y0, x1, y1, x2, y2};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_precise_triangle(enabled, x0, y0, x1, y1, x2, y2);
    vk_renderer_recorder_leave(scope);
}

typedef struct {
    int enabled;
    float q0;
    float q1;
    float q2;
} VkRt_set_perspective_triangle;
static void vkrt_set_perspective_triangle(int enabled, float q0, float q1, float q2) {
    VkRt_set_perspective_triangle *payload = vkrt_payload(VKRT_SET_PERSPECTIVE_TRIANGLE, sizeof *payload);
    if (payload) {
        *payload = (VkRt_set_perspective_triangle){enabled, q0, q1, q2};
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_perspective_triangle(enabled, q0, q1, q2);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_init(uint16_t *vram) {
    const int scope = vk_renderer_recorder_enter();
    vkb_init(vram);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_scale(int scale) {
    const int scope = vk_renderer_recorder_enter();
    vkb_set_scale(scale);
    vk_renderer_recorder_leave(scope);
}

static int vkrt_scale(void) {
    const int scope = vk_renderer_recorder_enter();
    const int result = vkb_scale();
    vk_renderer_recorder_leave(scope);
    return result;
}

static int vkrt_texture_filter(void) {
    const int scope = vk_renderer_recorder_enter();
    const int result = vkb_texture_filter();
    vk_renderer_recorder_leave(scope);
    return result;
}

static void vkrt_set_presentation_yaw(double yaw, double turn, double cx, double cy, double fx, double fy) {
    const int scope = vk_renderer_recorder_enter();
    vkb_set_presentation_yaw(yaw, turn, cx, cy, fx, fy);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_near_triangle(const float a[3], const float b[3], const float c[3]) {
    VkRtNear *record = vkrt_payload(VKRT_NEAR, sizeof *record);
    if (record) {
        if (a && b && c) {
            memcpy(record->point[0], a, 3 * sizeof(float));
            memcpy(record->point[1], b, 3 * sizeof(float));
            memcpy(record->point[2], c, 3 * sizeof(float));
        } else
            memset(record, 0, sizeof *record);
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_near_triangle(a, b, c);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_sky_cells(int rows, int columns, int tall, int period, int focal, const int32_t *cells,
                               int irregular) {
    const int scope = vk_renderer_recorder_enter();
    vkb_set_sky_cells(rows, columns, tall, period, focal, cells, irregular);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_sky_extension(int width, int rows, int band, const uint8_t *indices) {
    const int scope = vk_renderer_recorder_enter();
    vkb_set_sky_extension(width, rows, band, indices);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_sky_look(int size, int smooth) {
    const int scope = vk_renderer_recorder_enter();
    vkb_set_sky_look(size, smooth);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_screen_tile(const PsxWsPlacedTile *tile) {
    const int scope = vk_renderer_recorder_enter();
    vkb_set_screen_tile(tile);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_temporal_sprite(float depth, const float sides[4]) {
    VkRtSprite *item = vkrt_payload(VKRT_SPRITE, sizeof *item);
    if (item) {
        item->depth = depth;
        item->placed = sides != NULL;
        vkrt_front.held = vkrt_front.geometry && isfinite(depth) && depth > 0.f;
        if (sides) memcpy(item->sides, sides, sizeof item->sides);
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_temporal_sprite(depth, sides);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_sprite_card(const float card[10], uint32_t pose_actor) {
    VkRtCard *item = vkrt_payload(VKRT_CARD, sizeof *item);
    if (item) {
        item->actor = pose_actor;
        item->placed = card != NULL;
        if (card) memcpy(item->card, card, sizeof item->card);
        return;
    }
    const int scope = vk_renderer_recorder_enter();
    vkb_set_sprite_card(card, pose_actor);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_fill_rect(int x, int y, int w, int h, uint16_t color) {
    const int scope = vk_renderer_recorder_enter();
    vkb_fill_rect(x, y, w, h, color);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_copy_rect(int sx, int sy, int dx, int dy, int w, int h) {
    const int scope = vk_renderer_recorder_enter();
    vkb_copy_rect(sx, sy, dx, dy, w, h);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_draw_flat_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    const int scope = vk_renderer_recorder_enter();
    vkb_draw_flat_triangle(x0, y0, x1, y1, x2, y2, c);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_draw_gouraud_triangle(int x0, int y0, uint16_t c0, int x1, int y1, uint16_t c1, int x2, int y2,
                                       uint16_t c2) {
    const int scope = vk_renderer_recorder_enter();
    vkb_draw_gouraud_triangle(x0, y0, c0, x1, y1, c1, x2, y2, c2);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_draw_flat_rect(int x, int y, int w, int h, uint16_t c) {
    const int scope = vk_renderer_recorder_enter();
    vkb_draw_flat_rect(x, y, w, h, c);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_draw_textured_rect(int x, int y, int w, int h, int u, int v, uint16_t cx, uint16_t cy, uint16_t tp) {
    if (vkrt_push_rect(x, y, w, h, u, v, u + w, v + h, cx, cy, tp)) return;
    const int scope = vk_renderer_recorder_enter();
    vkb_draw_textured_rect(x, y, w, h, u, v, cx, cy, tp);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_draw_textured_rect_scaled(int x, int y, int w, int h, int u0, int v0, int u1, int v1, uint16_t cx,
                                           uint16_t cy, uint16_t tp) {
    if (vkrt_push_rect(x, y, w, h, u0, v0, u1, v1, cx, cy, tp)) return;
    const int scope = vk_renderer_recorder_enter();
    vkb_draw_textured_rect_scaled(x, y, w, h, u0, v0, u1, v1, cx, cy, tp);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_draw_line(int x0, int y0, int x1, int y1, uint16_t c) {
    const int scope = vk_renderer_recorder_enter();
    vkb_draw_line(x0, y0, x1, y1, c);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_draw_shaded_line(int x0, int y0, uint16_t c0, int x1, int y1, uint16_t c1) {
    const int scope = vk_renderer_recorder_enter();
    vkb_draw_shaded_line(x0, y0, c0, x1, y1, c1);
    vk_renderer_recorder_leave(scope);
}

static int vkrt_render_display(uint32_t *o, int p, int dx, int dy, int dw, int dh) {
    const int scope = vk_renderer_recorder_enter();
    const int result = vkb_render_display(o, p, dx, dy, dw, dh);
    vk_renderer_recorder_leave(scope);
    return result;
}

static int vkrt_render_display_hires(uint32_t *o, int p, int dx, int dy, int dw, int dh) {
    const int scope = vk_renderer_recorder_enter();
    const int result = vkb_render_display_hires(o, p, dx, dy, dw, dh);
    vk_renderer_recorder_leave(scope);
    return result;
}

static void vkrt_vram_write(int x, int y, uint16_t pixel) {
    const int scope = vk_renderer_recorder_enter();
    vkb_vram_write(x, y, pixel);
    vk_renderer_recorder_leave(scope);
}

static uint16_t vkrt_vram_read(int x, int y) {
    const int scope = vk_renderer_recorder_enter();
    const uint16_t result = vkb_vram_read(x, y);
    vk_renderer_recorder_leave(scope);
    return result;
}

static void vkrt_vram_transfer_in(int x, int y, int w, int h, const uint16_t *data) {
    if (vkrt_upload(x, y, w, h, data)) return;
    const int scope = vk_renderer_recorder_enter();
    vkb_vram_transfer_in(x, y, w, h, data);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_vram_transfer_out(int x, int y, int w, int h, uint16_t *data) {
    const int scope = vk_renderer_recorder_enter();
    vkb_vram_transfer_out(x, y, w, h, data);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_draw_area(int x1, int y1, int x2, int y2) {
    const int scope = vk_renderer_recorder_enter();
    vkb_set_draw_area(x1, y1, x2, y2);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_get_draw_area(int *x1, int *y1, int *x2, int *y2) {
    const int scope = vk_renderer_recorder_enter();
    vkb_get_draw_area(x1, y1, x2, y2);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_set_draw_offset(int x, int y) {
    const int scope = vk_renderer_recorder_enter();
    vkb_set_draw_offset(x, y);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_wide_configure(int wide_w, int offset) {
    const int scope = vk_renderer_recorder_enter();
    vkb_wide_configure(wide_w, offset);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_wide_set_view(int enabled, int shift, int pad_left, int pad_right) {
    const int scope = vk_renderer_recorder_enter();
    vkb_wide_set_view(enabled, shift, pad_left, pad_right);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_wide_set_target(int base_x) {
    const int scope = vk_renderer_recorder_enter();
    vkb_wide_set_target(base_x);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_wide_disable_target(void) {
    const int scope = vk_renderer_recorder_enter();
    vkb_wide_disable_target();
    vk_renderer_recorder_leave(scope);
}

static int vkrt_wide_copy_frame(int src_base, int sy, int dst_base, int dy, int height) {
    const int scope = vk_renderer_recorder_enter();
    const int result = vkb_wide_copy_frame(src_base, sy, dst_base, dy, height);
    vk_renderer_recorder_leave(scope);
    return result;
}

static void vkrt_wide_copy_rows(int base, int sx, int sy, int dx, int dy, int width, int height) {
    const int scope = vk_renderer_recorder_enter();
    vkb_wide_copy_rows(base, sx, sy, dx, dy, width, height);
    vk_renderer_recorder_leave(scope);
}

static int vkrt_wide_dump_full(uint32_t *out, int capacity, int *width, int *height, int base) {
    const int scope = vk_renderer_recorder_enter();
    const int result = vkb_wide_dump_full(out, capacity, width, height, base);
    vk_renderer_recorder_leave(scope);
    return result;
}

static void vkrt_wide_clear(int base_x, int y, int h, uint16_t color) {
    const int scope = vk_renderer_recorder_enter();
    vkb_wide_clear(base_x, y, h, color);
    vk_renderer_recorder_leave(scope);
}

static void vkrt_wide_clear_margins(int base_x, int y, int h, uint16_t color, int sides) {
    const int scope = vk_renderer_recorder_enter();
    vkb_wide_clear_margins(base_x, y, h, color, sides);
    vk_renderer_recorder_leave(scope);
}

static int vkrt_render_wide_display(uint32_t *out, int pitch, int base_x, int disp_y, int disp_h) {
    const int scope = vk_renderer_recorder_enter();
    const int result = vkb_render_wide_display(out, pitch, base_x, disp_y, disp_h);
    vk_renderer_recorder_leave(scope);
    return result;
}

static void vkrt_display_mode_changed(void) {
    const int scope = vk_renderer_recorder_enter();
    depth24_upload_policy();
    vk_renderer_recorder_leave(scope);
}
static inline void vkrt_one(void *user, uint16_t op, const void *payload) {
    (void)user;
    switch (op) {
    case VKRT_NEAR: {
        const VkRtNear *r = payload;
        vkb_set_near_triangle(r->point[0], r->point[1], r->point[2]);
        break;
    }
    case VKRT_SPRITE: {
        const VkRtSprite *r = payload;
        vkb_set_temporal_sprite(r->depth, r->placed ? r->sides : NULL);
        break;
    }
    case VKRT_CARD: {
        const VkRtCard *r = payload;
        vkb_set_sprite_card(r->placed ? r->card : NULL, r->actor);
        break;
    }
    case VKRT_TRIANGLE:
        vkrt_replay_triangle(payload);
        break;
    case VKRT_RECTANGLE:
        vkrt_replay_rect(payload);
        break;
    case VKRT_SET_TEXTURE_FILTER: {
        const VkRt_set_texture_filter *r = payload;
        vkb_set_texture_filter(r->b);
        break;
    }
    case VKRT_SET_SEMI_TRANSPARENCY: {
        const VkRt_set_semi_transparency *r = payload;
        vkrt_device_set_semi_transparency(r->e, r->m);
        break;
    }
    case VKRT_SET_MASK_BITS: {
        const VkRt_set_mask_bits *r = payload;
        vkrt_device_set_mask_bits(r->s, r->c);
        break;
    }
    case VKRT_SET_TEXTURE_WINDOW: {
        const VkRt_set_texture_window *r = payload;
        vkrt_device_set_texture_window(r->raw);
        break;
    }
    case VKRT_SET_COLOR_MODULATION: {
        const VkRt_set_color_modulation *r = payload;
        vkrt_device_set_color_modulation(r->r, r->g, r->b, r->raw);
        break;
    }
    case VKRT_SET_GEOMETRY_CORRECTION: {
        const VkRt_set_geometry_correction *r = payload;
        vkb_set_geometry_correction(r->enabled);
        break;
    }
    case VKRT_SET_WORLD_TRIANGLE: {
        const VkRt_set_world_triangle *r = payload;
        vkb_set_world_triangle(r->world);
        break;
    }
    case VKRT_SET_COLUMN_BAND: {
        const VkRt_set_column_band *r = payload;
        vkb_set_column_band(r->low, r->high, r->target);
        break;
    }
    case VKRT_SET_TEMPORAL_SPRITE_GROUND: {
        const VkRt_set_temporal_sprite_ground *r = payload;
        vkb_set_temporal_sprite_ground(r->ground, r->reach);
        break;
    }
    case VKRT_SET_SKY_COLUMN: {
        const VkRt_set_sky_column *r = payload;
        vkb_set_sky_column(r->column);
        break;
    }
    case VKRT_SET_UNPINNED_TRIANGLE: {
        const VkRt_set_unpinned_triangle *r = payload;
        vkb_set_unpinned_triangle(r->x0, r->y0, r->x1, r->y1, r->x2, r->y2);
        break;
    }
    case VKRT_SET_TEMPORAL_DEPTH_TRIANGLE: {
        const VkRt_set_temporal_depth_triangle *r = payload;
        vkb_set_temporal_depth(r->enabled, r->a, r->b, r->c);
        break;
    }
    case VKRT_SET_SURFACE_DEPTH_TRIANGLE: {
        const VkRt_set_surface_depth_triangle *r = payload;
        vkb_set_surface_depth(r->a, r->b, r->c);
        break;
    }
    case VKRT_SET_TEMPORAL_IDENTITY_TRIANGLE: {
        const VkRt_set_temporal_identity_triangle *r = payload;
        vkb_set_identity(r->a, r->b, r->c, r->anchor);
        break;
    }
    case VKRT_SET_FLAT_SIDES: {
        const VkRt_set_flat_sides *r = payload;
        vkb_set_flat_sides(r->left, r->right);
        break;
    }
    case VKRT_SET_PRECISE_TRIANGLE: {
        const VkRt_set_precise_triangle *r = payload;
        vkb_set_precise_triangle(r->enabled, r->x0, r->y0, r->x1, r->y1, r->x2, r->y2);
        break;
    }
    case VKRT_SET_PERSPECTIVE_TRIANGLE: {
        const VkRt_set_perspective_triangle *r = payload;
        vkb_set_perspective_triangle(r->enabled, r->q0, r->q1, r->q2);
        break;
    }
    default:
        SDL_assert(0);
        break;
    }
}
static void vkrt_execute(void *user, const RtCmd *cmd, const void *payload) {
    if (cmd->op == VKRT_UPLOAD) {
        vkrt_unpack(payload);
        return;
    }
    if (cmd->op != VKRT_BLOCK) abort();
    const unsigned char *data = payload;
    uint32_t left = cmd->payload;
    while (left) {
        const VkRtEntry *item = (const VkRtEntry *)data;
        if (left < sizeof *item || item->bytes <= sizeof *item || item->bytes > left) abort();
        vkrt_one(user, item->op, item + 1);
        left -= item->bytes;
        data += item->bytes;
    }
}
