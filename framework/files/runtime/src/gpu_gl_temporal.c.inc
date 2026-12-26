/* Geometry inter-frame presentation. Included by gpu_gl_renderer.c so the
 * capture sites use the exact same shader inputs as the live mirror. Guest
 * VRAM is never a replay destination. The presenter owns its own GL objects;
 * published scenes and texture snapshots are immutable until its fence retires.
 */
#include "gpu_temporal_mesh.h"

#define TEMP_BUILD_SLOTS (WIDE_MAX_SURF * 2)
#define TEMP_MAX_VERTS (GPU_TEMPORAL_MAX_TRIANGLES * 3)
#define TEMP_MAX_COMMANDS 2048
#define TEMP_MAX_TEXTURES 128 /* uploads between draws in one frame: 16 refused 135 of 1961 scenes of a crowd */
#define TEMP_KEPT_TEXTURES 16 /* a scene keeps the rest only while it lately needed them, 1 MiB each */
#define TEMP_QUIET_USES 600
#define TEMP_NEAR_CORNERS 384 /* of near faces in one frame, kept by the level's point: 30 were the most seen */
#define TEMP_BACKDROP_MOST 12.0f /* frame pixels the panorama is carried between two frames: a faster turn steps the rest */
#define TEMP_BACKDROP_END_CARRY 2.0f /* an end carried outward goes this many times the panorama's way: at 1 a window left 164 px */
typedef struct {
    int first, count, first_tri, textured, mode, semi, mask, check, filter;
    int twin[4], sy, sh, texture;
    int filler;  /* holds grown copies of the game's: they go under it, see s_crack_fill */
    int world;   /* holds only exact world polygons: drawn by depth when s_world_depth is on */
    int held;    /* holds only world sprites, see s_sprite_hold */
    int plain_depth; /* 1..3 for fixed texture depth, 4 for mixed depths, 0 for general materials. */
    int empty_rows;
    int animated_depth;
    int supp;    /* 1: holds only polygons the widened walk alone admits, 2: pieces past their span, see SUPPLEMENTAL_STENCIL */
    uint64_t coverage_revision;
} TemporalCommand;
typedef struct {
    GLuint capture_fbo;
    float *vertices;
    GpuTemporalTriangle *triangles;
    GpuTemporalTriangle *from;
    GpuTemporalTriangle *start, *gone_to; /* the two ends of a departed face's path, see temporal_underlay */
    int *gone;
    GpuTemporalMeshStats mesh_stats;
    GpuTemporalCachedIndex match_index;
    TemporalCommand *commands;
    int *matches;
    int nv, nt, nc, active, bad, clear_y, clear_h, width, height, scale;
    NightView night_view;
    GteCameraPose draw_pose;
    int night_raw;
    float focal_x, focal_y, focal_scale, centre_x, centre_y;
    int camera_mode, full_yaw;
    int origin_y, texture_count, texture_quiet, matched, world, moving, anchored, source_matched;
    int raster_stationary;
    int32_t static_fog_origin[3];
    int static_fog_origin_state;
    int backdrop;  /* it has placed backdrop tiles: the panorama's numbers below are theirs, see PsxWsPlacedTile */
    float backdrop_origin, backdrop_period, backdrop_scale, backdrop_column;
    float backdrop_back;  /* where the panorama stood a frame earlier, from where it stands */
    SkyPanorama sky;      /* the level's panorama as the frame had it */
    float sky_frame[4];   /* the projection's centre and focal in the presenter's units, the horizon's shift in rows */
    float sky_back;       /* that shift a frame earlier, from this frame's */
    int sky_known;        /* the panorama and frame above are this frame's */
    GpuTemporalCamera camera;  /* the camera fitted to the frame before, for a near face's corners */
    GpuTemporalCamera onward;  /* its inverse, for the corners of a near face the game dropped */
    PsxNearCorner near_corners[TEMP_NEAR_CORNERS];  /* in the order drawn: where each stands, and its w */
    int near_count;
    int onward_ok, matched_previous, bounded_turn;
    int64_t water_tick;  /* -1 without runoff, -2 when the draws use different ticks */
    int archive_terminal;
    int blast_animation;
    float psionic_flash[2]; /* Display-only blue and green overlays, encoded in flat vertices. */
    uint32_t scene_tick;
    int64_t blast_tick;  /* -1 without a tick, -2 if a captured band contains different game ticks */
    float clear[4], tint;
    GLuint textures[TEMP_MAX_TEXTURES];
    uint64_t texture_generation[TEMP_MAX_TEXTURES];
    DdgiFrame ddgi;  /* the probe lighting's camera, casters and lights of this frame */
} TemporalScene;
static TemporalScene s_temp_build[TEMP_BUILD_SLOTS], s_temp_prev, s_temp_curr;
/* Slots the builder skips (in matching, or a retired scene still sampled), apart since a publish copies scenes whole. */
static int s_temp_held[TEMP_BUILD_SLOTS];
static uint64_t s_temp_generation; /* a reset's count: a scene matched across one is not published */
static PsxTemporalPublication s_temp_publication;
static GpuTemporalCamera s_temp_camera; /* the last interval's camera, a hypothesis for the next */
static GpuTemporalMeshWorkspace s_temp_mesh_workspace;
static SDL_atomic_t s_temp_worker_ready;
static uint64_t s_temp_published, s_temp_replays, s_temp_fallbacks;
static uint64_t s_temp_pose_exact, s_temp_pose_seed;
static uint64_t s_temp_source_matches, s_temp_source_anchors;
static uint64_t s_temp_static_reuses, s_temp_partial_reuses;
static int s_temp_verify_left;
static int s_temp_last_matched, s_temp_last_world, s_temp_last_ready;
static GLuint s_temp_geo_prog, s_temp_tex_prog, s_temp_present_prog;
static GLint s_temp_present_uv_rect = -1;
static GLuint s_temp_vao[2], s_temp_vbo, s_temp_fbo, s_temp_tex, s_temp_depth;
static GLuint s_temp_under_vao[2], s_temp_under_vbo;
typedef struct { int first, count; } TemporalVertexRange;
static TemporalVertexRange s_temp_under_ranges[TEMP_MAX_COMMANDS];
static float *s_temp_under_vertices;
static int s_temp_under_capacity, s_temp_under_cached;
static TemporalVertexRange s_overlay_ranges[TEMP_MAX_COMMANDS];
static int s_overlay_ready, s_overlay_drawing;
static int s_temp_width, s_temp_scale, s_temp_rows;
static int s_temp_compact=1;
typedef struct { int width,rows,scale,samples; uint64_t until; } TemporalTargetRetry;
static TemporalTargetRetry s_temp_target_retry;
typedef struct {
    GLuint fbo, color, color_storage, depth, depth_storage;
    int height;
} TemporalMultisample;
static TemporalMultisample s_temp_ms;
static int s_temp_samples, s_temp_failed_ms_rows, s_temp_shading;
static int s_temp_early_depth;
static int s_temp_underlaying;  /* departed faces are being drawn: they keep the depth rule of their own pass */
static int s_temp_marked;       /* the textured program is the one that tells fillers apart */
typedef struct { int left, top, right, bottom, set; } TemporalSupplementalBounds;
static TemporalSupplementalBounds s_temp_supplemental_bounds;
static int s_temp_part;         /* what temporal_submit draws of a command: 0 all of it, 1 its fillers alone, 2 its polygons alone */
static float s_temp_sky_moved;  /* the in-between horizon's shift from the drawn scene's own, in rows */
static float s_temp_view_horizon; /* one projection for all geometry in this intermediate picture */
typedef struct { int left, top, right, bottom, set; } TemporalDamage;
static TemporalDamage s_temp_damage_clip;
static struct {
    uint64_t capture, scene, error_revision;
    GLuint fbo, color, depth;
    TemporalDamage damage;
    int valid;
} s_temp_partial_base;
static uint64_t s_temp_partial_full_copies,s_temp_partial_copies_avoided,s_temp_partial_bytes_avoided;
static uint64_t s_reuse_capture = UINT64_MAX;
static int s_reuse_plan;

static void temporal_scissor(int x, int y, int w, int h) {
    if (s_temp_damage_clip.set) {
        const int right = x + w, bottom = y + h;
        x = x > s_temp_damage_clip.left ? x : s_temp_damage_clip.left;
        y = y > s_temp_damage_clip.top ? y : s_temp_damage_clip.top;
        w = (right < s_temp_damage_clip.right ? right : s_temp_damage_clip.right) - x;
        h = (bottom < s_temp_damage_clip.bottom ? bottom : s_temp_damage_clip.bottom) - y;
    }
    glScissor(x, y, w > 0 ? w : 0, h > 0 ? h : 0);
}
static GLint s_temp_uPull=-1, s_temp_uHold=-1, s_temp_uWaterTick=-1, s_temp_uBlastBefore=-1;
static int s_temp_fill;         /* departed faces are leaving their depth where the scene left none, see temporal_submit */
/* In unprepared draws the current and departed commands each need one half. */
static float s_temp_scratch[2 * TEXBATCH_MAXV * TEXV];
static float *const s_temp_under=s_temp_scratch+TEXBATCH_MAXV*TEXV;
typedef struct {
    GLint shift, xhalf, visual, options, twin, mask, filter, pass, semi, fade, fade_at, fade_power, fade_blocks, fade_block_count, dissolve, clear;
    ViewLensUniforms lens;
    GLint ground_samples, ground_share, ground_view, sample_at, opaque_depth;
    GLint sky, sky_frame, sky_cells, sky_shape, sky_irregular, sky_grown, sky_focal_scale;
    const TemporalScene *sky_scene;
    int sky_sent;  /* the panorama generation its cells were sent for */
    int common_valid, common_width, common_scale, common_mode, coverage_active;
    float common_horizon, common_focal_x, common_focal_y;
} TemporalUniforms;
static TemporalUniforms s_temp_uniforms[2];
static GLuint s_temp_general_prog, s_temp_nearest_prog;
typedef struct {
    GLuint program;
    GLint pull;
    TemporalUniforms uniforms;
} TemporalWorldProgram;
enum { TEMP_WORLD_MIXED=4 };
static TemporalWorldProgram s_temp_world[TEMP_WORLD_MIXED];
static GLuint s_temp_solid_prog;
static TemporalUniforms s_temp_solid_uniforms;
static int s_temp_cloud_fog;
static GLuint s_temp_clear_prog;
static TemporalUniforms s_temp_clear_uniforms;
static GLuint s_temp_world_depth_prog, s_temp_sprite_prog;
static TemporalUniforms s_temp_world_depth_uniforms, s_temp_sprite_uniforms;
static GLint s_temp_sprite_blast;
static float s_temp_blast_phase;
static GLuint s_temp_restore_prog;
static TemporalUniforms s_temp_restore_uniforms;
enum { TEMP_STORAGE_BUFFER=0x90D2, TEMP_STORAGE_BARRIER=0x2000, TEMP_BUFFER_UPDATE_BARRIER=0x0200, TEMP_ELEMENT_BARRIER=0x0002 };
static struct {
    GLuint buffer;
    GLint enabled;
    void (APIENTRY *bind_base)(GLenum,GLuint,GLuint);
    void (APIENTRY *barrier)(GLbitfield);
} s_temp_probe;
enum { TEMP_ANY_SAMPLES = 0x8C2F, TEMP_QUERY_WAIT = 0x8E13, TEMP_QUERY_BITS = 0x8864 };
static struct {
    GLuint id, program;
    int automatic;
    void (APIENTRY *begin)(GLuint, GLenum);
    void (APIENTRY *end)(void);
} s_temp_visibility;
static struct {
    GLuint program, fbo, texture;
    GLint enabled;
    int active;
} s_restore_tiles;
static uint64_t s_temp_common_uniform_reuses;

#ifndef PSX_NO_DEBUG_TOOLS
static int s_temp_edge_diag = -1;
/* Clear-colour pixels in one column of the bound read framebuffer. */
static int temporal_edge_gap(int column,int y,int rows,const float *clear) {
    static uint8_t pixels[VRAM_H*16*4];
    int gap=0;
    if (rows>VRAM_H*16) rows=VRAM_H*16;
    glReadPixels(column,y,1,rows,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    for (int i=0;i<rows;++i) {
        int same=1;
        for (int k=0;k<3;++k)
            if (abs((int)pixels[i*4+k]-(int)(clear[k]*255.0f+0.5f))>2) same=0;
        gap+=same;
    }
    return gap;
}
/* Writes a run of real and presented in-between frames once the camera
 * turns fast. A negative alpha marks the real frame just captured. */
static int s_temp_dump_left=-1, s_temp_dump_index;
/* PSX_GL_TEMPORAL_FRAME_DUMP_AT pins the in-betweens of a dump to one alpha,
 * one per real frame, so that two builds dump the same pictures. Not with
 * PSX_GL_TEMPORAL_VERIFY: its alpha 1 picture would take a frame's place. */
static float temporal_dump_pin(void) {
    static float pin=-2.0f;
    if (pin<-1.5f) {
        const char *at=getenv("PSX_GL_TEMPORAL_FRAME_DUMP_AT");
        pin=at && at[0] ? (float)atof(at) : -1.0f;
    }
    return pin;
}
static float temporal_dump_alpha(float alpha) {
    return temporal_dump_pin()>=0.0f && s_temp_dump_left>0 && s_temp_dump_index ? temporal_dump_pin() : alpha;
}
static void temporal_dump_frame(int x,int y,int width,int height,float alpha,int departed) {
    static unsigned long long dumped=~0ull;
    const char *dir=getenv("PSX_GL_TEMPORAL_FRAME_DUMP");
    char path[512];
    uint8_t *pixels;
    FILE *file;
    static int threshold=-1, held=0;
    if (threshold<0) {
        const char *least=getenv("PSX_GL_TEMPORAL_FRAME_DUMP_DEPARTED"), *wait=getenv("PSX_GL_TEMPORAL_FRAME_DUMP_WAIT");
        threshold=least && least[0] ? atoi(least) : 300;
        held=wait && wait[0]=='1';
    }
    if (s_temp_dump_left<0) s_temp_dump_left=dir && dir[0] ? 48 : 0;
    /* PSX_GL_TEMPORAL_FRAME_DUMP_WAIT=1 holds the run back until a file named go appears in the directory. */
    if (held && s_temp_dump_left && !s_temp_dump_index && alpha<0.0f) {
        snprintf(path,sizeof(path),"%s/go",dir);
        file=fopen(path,"rb");
        if (file) { fclose(file); held=0; }
    }
    if (!s_temp_dump_left || (!s_temp_dump_index && (alpha>=0.0f || departed<threshold || held))) return;
    if (alpha>=0.0f && temporal_dump_pin()>=0.0f) {
        if (dumped==s_temp_published) return;
        dumped=s_temp_published;
    }
    pixels=(uint8_t *)malloc((size_t)width*height*3);
    if (!pixels) return;
    glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(x,y,width,height,GL_RGB,GL_UNSIGNED_BYTE,pixels);
    glPixelStorei(GL_PACK_ALIGNMENT,4);
    if (alpha<0.0f)
        snprintf(path,sizeof(path),"%s/real_%llu.ppm",dir,(unsigned long long)s_temp_published);
    else
    snprintf(path,sizeof(path),"%s/frame_%03d_%llu_%03d.ppm",dir,s_temp_dump_index,
             (unsigned long long)s_temp_published,(int)(alpha*100.0f));
    ++s_temp_dump_index;
    file=fopen(path,"wb");
    if (file) {
        fprintf(file,"P6\n%d %d\n255\n",width,height);
        fwrite(pixels,1,(size_t)width*height*3,file);
        fclose(file);
    }
    free(pixels);
    --s_temp_dump_left;
}
/* Keeps the first few real frames that reached the screen with an edge gap. */
static void temporal_dump_edge(int x,int y,int width,int height) {
    static int written;
    const char *dir=getenv("PSX_GL_TEMPORAL_EDGE_DUMP");
    char path[512];
    uint8_t *pixels;
    FILE *file;
    if (!dir || !dir[0] || written>=8) return;
    pixels=(uint8_t *)malloc((size_t)width*height*3);
    if (!pixels) return;
    glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(x,y,width,height,GL_RGB,GL_UNSIGNED_BYTE,pixels);
    glPixelStorei(GL_PACK_ALIGNMENT,4);
    snprintf(path,sizeof(path),"%s/edge_%llu.ppm",dir,(unsigned long long)s_temp_published);
    file=fopen(path,"wb");
    if (file) {
        fprintf(file,"P6\n%d %d\n255\n",width,height);
        fwrite(pixels,1,(size_t)width*height*3,file);
        fclose(file);
    }
    free(pixels);
    ++written;
}
static int temporal_edge_diag(void) {
    if (s_temp_edge_diag<0) {
        const char *e=getenv("PSX_GL_TEMPORAL_EDGE_DIAG");
        s_temp_edge_diag=e && e[0]=='1';
    }
    return s_temp_edge_diag;
}
#endif

static int temporal_recording(void) {
    return s_interp_enabled && s_interp_blend_mode == 2 &&
           !s_interp_suspended && s_geometry_correction && !s_ws_ablate;
}
static TemporalScene *temporal_builder(GLuint fbo, int y, int h) {
    for (int i=0;i<TEMP_BUILD_SLOTS;++i) {
        TemporalScene *s=&s_temp_build[i];
        if (!s_temp_held[i] && fbo && s->capture_fbo==fbo && s->active &&
            s->clear_y<=y && s->clear_y+s->clear_h>=y+h) return s;
    }
    return NULL;
}
static void temporal_note_blast_tick(uint32_t tick) {
    if (!temporal_recording()) return;
    TemporalScene *s = temporal_builder(g_wide_cur, s_area_y1, s_area_y2-s_area_y1+1);
    if (!s) return;
    gpu_scene_note_tick(&s->blast_tick,tick);
}
static void temporal_reset(void) {
    for (int i = 0; i < TEMP_BUILD_SLOTS; ++i)
        if (!s_temp_held[i]) { s_temp_build[i].active = 0; s_temp_build[i].capture_fbo=0; }
    s_temp_prev.active = s_temp_curr.active = 0;
    memset(&s_temp_publication, 0, sizeof s_temp_publication);
    s_reuse_capture=UINT64_MAX;s_reuse_plan=0;s_temp_damage_clip.set=0;s_temp_partial_base.valid=0;
    ++s_temp_generation;
}
static int temporal_allocate(TemporalScene *s) {
    if (!s->vertices) s->vertices = (float *)malloc(TEMP_MAX_VERTS * TEXV * sizeof(float));
    if (!s->triangles) s->triangles = (GpuTemporalTriangle *)malloc((TEMP_MAX_VERTS/3) * sizeof(GpuTemporalTriangle));
    if (!s->from) s->from = (GpuTemporalTriangle *)malloc((TEMP_MAX_VERTS/3) * sizeof(GpuTemporalTriangle));
    if (!s->start) s->start = (GpuTemporalTriangle *)malloc((TEMP_MAX_VERTS/3) * sizeof(GpuTemporalTriangle));
    if (!s->gone_to) s->gone_to = (GpuTemporalTriangle *)malloc((TEMP_MAX_VERTS/3) * sizeof(GpuTemporalTriangle));
    if (!s->gone) s->gone = (int *)malloc((TEMP_MAX_VERTS/3) * sizeof(int));
    if (!s->commands) s->commands = (TemporalCommand *)malloc(TEMP_MAX_COMMANDS * sizeof(TemporalCommand));
    if (!s->matches) s->matches = (int *)malloc((TEMP_MAX_VERTS/3) * sizeof(int));
    return s->vertices && s->triangles && s->from && s->start && s->gone_to && s->gone &&
           s->commands && s->matches;
}
static int temporal_texture(TemporalScene *s);
static void temporal_begin(GLuint fbo, int y, int h, uint16_t color, NightView sky_view) {
    TemporalScene *s=NULL;
    for (int i=0;i<TEMP_BUILD_SLOTS;++i)
        if (!s_temp_held[i] && s_temp_build[i].capture_fbo==fbo && s_temp_build[i].clear_y==y) { s=&s_temp_build[i]; break; }
    if (!s) for (int i=0;i<TEMP_BUILD_SLOTS;++i)
        if (!s_temp_held[i] && !s_temp_build[i].active) { s=&s_temp_build[i]; break; }
    if (!s) return;
    for (int i=0;i<TEMP_BUILD_SLOTS;++i) {
        TemporalScene *other=&s_temp_build[i];
        if (!s_temp_held[i] && other!=s && other->capture_fbo==fbo && other->active &&
            other->clear_y<y+h && y<other->clear_y+other->clear_h)
            other->active=0;
    }
    s->capture_fbo=fbo;
    s->active = 0;
    if (!temporal_recording() || !temporal_allocate(s)) return;
    s->match_index.count = 0;
    s->active = 1; s->bad = 0; s->nv = s->nt = s->nc = 0;
    s->world = s->anchored = 0;
    s->static_fog_origin_state = 0;
    s->backdrop = 0; s->backdrop_back = 0.0f; s->sky_known = 0; s->sky_frame[3] = 0.0f;
    s->near_count = 0;
    s->water_tick = -1;
    s->archive_terminal = 0;
    s->blast_animation = 0;
    s->psionic_flash[0] = s->psionic_flash[1] = 0.f;
    s->blast_tick = -1;
    s->scene_tick = s_factory_water_ticks;
    s->night_view = sky_view;
    s->focal_x = s_yaw_focal_x;
    s->focal_y = s_yaw_focal_y;
    s->focal_scale = presentation_focal_scale();
    s->centre_x = g_wide_off + s_yaw_center_x;
    s->centre_y = s_yaw_center_y_relative;
    s->camera_mode = s_geometry_correction?s_camera_mode:PSX_CAMERA_LEGACY;
    s->full_yaw = s_geometry_full_yaw;
    if (s->texture_count > TEMP_KEPT_TEXTURES) s->texture_quiet = 0;
    else if (s->texture_quiet < TEMP_QUIET_USES && ++s->texture_quiet == TEMP_QUIET_USES) {
        glDeleteTextures(TEMP_MAX_TEXTURES - TEMP_KEPT_TEXTURES, s->textures + TEMP_KEPT_TEXTURES);
        memset(s->textures + TEMP_KEPT_TEXTURES, 0, (TEMP_MAX_TEXTURES - TEMP_KEPT_TEXTURES) * sizeof(s->textures[0]));
    }
    s->texture_count = 0;
    s->night_raw = sky_view.view >= 0 && sky_view.camera[3] > 0 ? temporal_texture(s) : -1;
    s->clear_y = y; s->clear_h = h;
    s->width = g_wide_w; s->scale = s_scale;
    s->clear[0] = (color & 31) / 31.0f;
    s->clear[1] = ((color >> 5) & 31) / 31.0f;
    s->clear[2] = ((color >> 10) & 31) / 31.0f;
    s->clear[3] = (color & 0x8000) ? 1.0f : 0.0f;
    s->tint = s_geometry_coverage_tint ? 0.55f : 0.0f;
}
static void temporal_invalidate_surface(GLuint fbo) {
    for (int i=0;i<TEMP_BUILD_SLOTS;++i)
        if (!s_temp_held[i] && s_temp_build[i].capture_fbo==fbo) s_temp_build[i].bad=4;
}

/* Snapshot every distinct texture generation used by this scene. This also
 * handles texture uploads between draws, without sampling mutable VRAM from
 * the other context. A bounded overflow holds the real frame. A snapshot kept
 * from an earlier frame takes only what changed since, see PsxRawChanges. */
/* A failed copy may have left any pending snapshot incomplete, including a reused texture. */
static void temporal_coverage_failed(void) {
    for (int i = 0; i < TEMP_BUILD_SLOTS; ++i) {
        if (s_temp_held[i]) continue;
        TemporalScene *scene = &s_temp_build[i];
        if (scene->active) scene->bad = 6;
        memset(scene->texture_generation, 0, sizeof(scene->texture_generation));
    }
}

static int temporal_texture(TemporalScene *s) {
    for (int i = 0; i < s->texture_count; ++i)
        if (s->texture_generation[i] == s_temporal_raw.generation) return i;
    if (s->texture_count == TEMP_MAX_TEXTURES) { s->bad = 3; return -1; }
    int i = s->texture_count++;
    PsxRawRect rects[PSX_RAW_CHANGE_RECTS];
    int count = s->textures[i]
                    ? psx_raw_changes_since(&s_temporal_raw, s->texture_generation[i], (uint64_t)VRAM_W * VRAM_H, rects)
                    : -1;
    GLint read_fbo = 0, texture = 0;
    /* The queries wait for the driver's thread to drain: 4% of the emulation thread in a crowd, measured. */
    const int queried = !p_glCopyImageSubData || !s->textures[i];
    if (queried) {
        glGetIntegerv(0x8CAA /* GL_READ_FRAMEBUFFER_BINDING */, &read_fbo);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    }
    if (!s->textures[i])
        s->textures[i] = make_tex(PSXGL_R16UI, VRAM_W, VRAM_H,
                                  PSXGL_RED_INTEGER, GL_UNSIGNED_SHORT);
    if (count < 0) {
        rects[0].x = rects[0].y = 0; rects[0].w = VRAM_W; rects[0].h = VRAM_H;
        count = 1;
    }
    if (p_glCopyImageSubData) {
        for (int r = 0; r < count; ++r)
            p_glCopyImageSubData(s_raw_tex, GL_TEXTURE_2D, 0, rects[r].x, rects[r].y, 0, s->textures[i], GL_TEXTURE_2D, 0,
                                 rects[r].x, rects[r].y, 0, rects[r].w, rects[r].h, 1);
        if (queried) glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    } else {
        p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_raw_fbo);
        glBindTexture(GL_TEXTURE_2D, s->textures[i]);
        for (int r = 0; r < count; ++r)
            glCopyTexSubImage2D(GL_TEXTURE_2D, 0, rects[r].x, rects[r].y, rects[r].x, rects[r].y, rects[r].w, rects[r].h);
        p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, (GLuint)read_fbo);
        glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    }
    if (count) atomic_fetch_or(&s_depth_coverage_pending, COVERAGE_TEXTURE_COPY);
    s->texture_generation[i] = s_temporal_raw.generation;
    return i;
}

/* Bake the mirror's projection into local screen coordinates. Both the
 * canonical and precise slots get the baked value; texture perspective and
 * coverage flags remain exactly those selected for the original draw. */
static int temporal_near_find(const TemporalScene *own,int vertex,const TemporalScene *s,const int step[3],int sign,
                              double nx,double ny,double weight,double w,float place[3]) {
    return psx_near_find(own->near_corners,own->near_count,vertex,s->near_corners,s->near_count,step,sign,nx,ny,weight,w,place);
}
static void temporal_position(float *v, int textured, int gate, int direct) {
    int flags_at = textured ? 19 : 6, pos_at = textured ? 20 : 7;
    int corrected = !direct && s_geometry_correction && v[flags_at] > 0.5f;
    int placed = !direct && s_geometry_correction && textured && v[flags_at] < -1.5f;  /* a backdrop tile, see tile_corner */
    int flat = s_geometry_correction && textured && v[flags_at] < -0.5f && v[flags_at] > -1.5f;
    float x = corrected || placed || flat ? v[pos_at] : v[0], y = corrected ? v[pos_at+1] : v[1];
    const float want = placed ? v[pos_at+1] : 0.0f;  /* a tile's y slot: the slide its end wants, see tile_corner */
    if (textured) psx_world_texel_settle(corrected, &v[2], &v[14]);
    if (corrected && fabsf(s_yaw_sin) > 0.0000001f && s_yaw_focal_x > 0) {
        float cx = g_wide_cur_base + s_yaw_center_x;
        float cy = s_off_y + s_yaw_center_y_relative;
        float ux = (x - cx) / s_yaw_focal_x;
        const int near_corner = textured && v[flags_at] > 3.5f && v[flags_at] < 4.5f;
        float den = s_yaw_cos - ux * s_yaw_sin;
        if (near_corner) den = psx_near_turn(den);
        if (fabsf(den) > 0.01f || near_corner) {
            x = cx + s_yaw_focal_x * (ux*s_yaw_cos+s_yaw_sin) / den;
            if (s_geometry_full_yaw) y = cy + (y-cy)/den;
            if (near_corner) v[22] *= den;  /* a near face's w turns with its place */
        }
    }
    if (textured && !corrected)
        v[22] = 0;
    if (placed) v[22] = want;
    if (!direct) {
        if (gate && g_ws_bd_stretch_on) {
            extern int g_ws_tex_edge_pct;
            int nw = g_wide_w - 2*g_wide_off;
            if (nw > 0) {
                float factor = g_ws_bd_stretch_pct > 0 ? g_ws_bd_stretch_pct/100.0f : (float)g_wide_w/nw;
                float cx = g_wide_cur_base + nw/2.0f;
                if (gate == 2) {
                    factor = g_ws_tex_edge_pct > 0 ? g_ws_tex_edge_pct/100.0f : factor;
                    float half = (g_wide_w/2.0f)/factor;
                    if (x < cx-half) x = cx-half+(x-(cx-half))*factor;
                    else if (x > cx+half) x = cx+half+(x-(cx+half))*factor;
                } else x = (x-cx)*factor+cx;
            }
        }
        x += wide_dx();
    }
    v[0] = v[pos_at] = x; v[1] = v[pos_at+1] = y;
}
static void temporal_copy_vertices(TemporalScene *s, const float *vertices, int begin, int end,
                                    int stride, int textured, int gate, int direct) {
    if (textured) memcpy(s->vertices+(s->nv+begin)*TEXV, vertices+begin*TEXV, (size_t)(end-begin)*TEXV*sizeof(float));
    for (int i=begin; i<end; ++i) {
        float *v = &s->vertices[(s->nv+i)*TEXV];
        if (!textured) {
            memset(v + stride, 0, (TEXV - stride)*sizeof(float));
            memcpy(v, vertices+i*stride, stride*sizeof(float));
        }
        if (textured && v[19] < -1.5f) {
            s->backdrop=1; s->backdrop_origin=s_tile.origin; s->backdrop_period=s_tile.period;
            s->backdrop_scale=s_tile.scale; s->backdrop_column=s_tile.column;
        }
        if (textured && (v[19] < -1.5f || !s->sky_known)) {  /* a tilted horizon moves a 4:3 frame's sky too */
            s->sky_known=1;
            s->sky=s_sky;
            s->sky_frame[0]=g_wide_cur_base+s_yaw_center_x+(direct ? 0 : wide_dx()); s->sky_frame[1]=s_off_y+s_yaw_center_y_relative;
            s->sky_frame[2]=s_yaw_focal_x; s->sky_frame[3]=s_yaw_center_y_relative-120.0f;
        }
        temporal_position(v, textured, gate, direct);
    }
}

/* Check the palette and packed page while they still describe this command's immutable snapshot. */
static int temporal_empty_rows(const float *v) {
    if (!s_depth_coverage_enabled || (atomic_load(&s_depth_coverage_pending)&COVERAGE_RAW_UPLOAD) ||
        v[12]!=1.0f || v[14]!=0 || v[15]!=0 || !(v[16]>=0 && v[16]<=255 && v[17]>=16 && v[17]<255) ||
        !(v[8]>=0 && v[8]<1024 && v[9]>=0 && v[9]<512 && v[10]>=0 && v[10]<1024 && v[11]>=0 && v[11]<512)) return 0;
    for (int slot=8;slot<=17;++slot)
        if (v[slot]!=floorf(v[slot])) return 0;
    return psx_coverage_blank_rows8(&s_depth_coverage,(int)v[8],(int)v[9],(int)v[10],(int)v[11],
                                    (int)v[16]+1,(int)v[17]+1);
}

static void temporal_draw(const float *vertices, const uint64_t *identities, const TemporalFogOrigin *fog_origins,
                          const uint64_t *world_anchors, int n,
                          int textured, GLenum mode, int semi, int mask, int filter,
                          const int *twin, int gate, int direct) {
    if (!temporal_recording()) return;
    TemporalScene *s = temporal_builder(g_wide_cur, s_area_y1, s_area_y2-s_area_y1+1);
    if (!s) {
        /* An unretained draw touching a captured band makes that band unsafe.
         * Do not publish an incomplete command list as a valid scene. */
        for (int i=0;i<TEMP_BUILD_SLOTS;++i) {
            TemporalScene *other=&s_temp_build[i];
            if (!s_temp_held[i] && other->active && other->capture_fbo==g_wide_cur &&
                other->clear_y<=s_area_y2 && s_area_y1<other->clear_y+other->clear_h)
                other->bad=5;
        }
        return;
    }
    if (!s->active || s->bad) return;
    /* Deferred destination-mask reconstruction is not replayed yet. Reject
     * the entire scene rather than inventing stencil state between batches. */
    if (s_mask_check) { s->bad=1; return; }
    if (s->nc == TEMP_MAX_COMMANDS || s->nv+n > TEMP_MAX_VERTS ||
        n > TEXBATCH_MAXV || (mode != GL_TRIANGLES && mode != GL_LINES)) { s->bad=2; return; }
    TemporalCommand *c = &s->commands[s->nc++];
    memset(c, 0, sizeof(*c));
    c->first=s->nv; c->count=n; c->first_tri=s->nt;
    c->textured=textured; c->mode=(int)mode; c->semi=semi;
    c->mask=mask; c->check=s_mask_check; c->filter=filter;
    c->filler=textured && s_draw_filler;
    c->world=textured && s_draw_world;
    c->held=textured && s_draw_held;
    c->supp=textured ? s_draw_supp : 0;
    if (c->world && !c->held && !mask && !(filter&31) && mode==GL_TRIANGLES && n>0) {
        const float depth=vertices[12];
        if (depth==0.f || depth==1.f || depth==2.f) c->plain_depth=1+(int)depth;
    }
    c->coverage_revision = textured && c->world ? s_draw_coverage_revision : 0;
    c->sy=direct ? 0 : s_area_y1; c->sh=direct ? VRAM_H : s_area_y2-s_area_y1+1;
    if (twin) memcpy(c->twin, twin, sizeof(c->twin));
    c->texture=textured ? temporal_texture(s) : -1;
    if (s->bad) return;
    const int stride = textured ? TEXV : GEOV;
    uint64_t command_hash=UINT64_C(14695981039346656037);  /* the command's part of each triangle's material, the same for all */
    command_hash=gpu_temporal_material_hash(command_hash,&textured,sizeof(textured));
    command_hash=gpu_temporal_material_hash(command_hash,&c->semi,sizeof(c->semi));
    command_hash=gpu_temporal_material_hash(command_hash,&c->mask,sizeof(c->mask));
    command_hash=gpu_temporal_material_hash(command_hash,&c->filter,sizeof(c->filter));
    command_hash=gpu_temporal_material_hash(command_hash,c->twin,sizeof(c->twin));
    if (mode != GL_TRIANGLES) temporal_copy_vertices(s,vertices,0,n,stride,textured,gate,direct);
    // Consume each strip while its projected vertices are still hot, including cuts and flat faces.
    if (mode == GL_TRIANGLES) for (int i=0; i<n; i+=3) {
        if (!(i % 48)) {
            const int end = i+48 < n ? i+48 : n;
            temporal_copy_vertices(s,vertices,i,end,stride,textured,gate,direct);
        }
        const float *first = &s->vertices[(s->nv+i)*TEXV];
        if (textured && (c->plain_depth || (c->held && !c->animated_depth))) {
            for (int corner=0;corner<3;++corner) {
                const float *vertex=first+corner*TEXV;
                const int animated=vertex[28]!=0.f || vertex[29]!=0.f;
                /* Blast interpolation is colour-only in PSX_BLAST_SAMPLE. Depth still reads the guest texel. */
                if (animated && !(vertex[28]<=-1048577.f)) c->animated_depth=1;
                if (!psx_plain_world_vertex(vertex)) c->plain_depth=0;
                else if (c->plain_depth && vertex[12]!=vertices[12]) c->plain_depth=TEMP_WORLD_MIXED;
            }
        }
        if (!textured && first[6] < -.5f) {
            s->psionic_flash[first[3] > 0.f] = first[6];
            s->blast_animation = 1;
        }
        if (textured && first[28] != 0.0f) {
            if (first[28] <= -1048577.0f) s->blast_animation = 1;
            else if (first[28] < 0.0f) s->archive_terminal = 1;
            else {
                const uint32_t tag = (uint32_t)first[28];
                if ((tag & 3u) == 1u) {
                    const uint32_t tick = ((tag >> 2) << 16) | (uint32_t)first[29];
                    gpu_scene_note_tick(&s->water_tick,tick);
                }
            }
        }
        GpuTemporalTriangle *t=&s->triangles[s->nt++];
        memset(t,0,sizeof(*t));
        uint64_t hash=command_hash;
        const int sprite = identities && identities[i]==TEMPORAL_SPRITE_IDENTITY &&
            identities[i+1]==TEMPORAL_SPRITE_IDENTITY && identities[i+2]==TEMPORAL_SPRITE_IDENTITY;
        const int posed = identities && (identities[i] >> 32) == (TEMPORAL_POSE_IDENTITY >> 32) &&
            identities[i+1] == identities[i] && identities[i+2] == identities[i];
        const int partial = identities && identities[i]==TEMPORAL_PARTIAL_IDENTITY &&
            identities[i+1]==TEMPORAL_PARTIAL_IDENTITY && identities[i+2]==TEMPORAL_PARTIAL_IDENTITY;
        const int cut = identities && identities[i]==TEMPORAL_CUT_IDENTITY &&
            identities[i+1]==TEMPORAL_CUT_IDENTITY && identities[i+2]==TEMPORAL_CUT_IDENTITY;
        t->world = !cut;
        t->sprite = posed ? (int)(uint32_t)identities[i] : sprite;
        if (textured && t->sprite) gpu_temporal_effect_cells(t,first,first[28]);
        if (posed) {
            const float rows = first[17] - first[15] + 1.f;
            if (textured && rows >= 1.f && rows <= 256.f) t->sprite_height = (uint16_t)rows;
            const int actor = t->sprite & ~GPU_TEMPORAL_SPRITE_KEEP_ART;
            hash = gpu_temporal_material_hash(hash, &actor, sizeof(actor));
        }
        t->modelled = !t->sprite && !partial && !cut && identities && identities[i] && identities[i+1] && identities[i+2] &&
            !((identities[i] | identities[i+1] | identities[i+2]) & PSX_NEAR_IDENTITY);
        for (int j=0; t->modelled && j<3; ++j)
            for (int axis=0; axis<3; ++axis)
                t->model[j][axis]=(int16_t)(identities[i+j]>>(16*axis));
        for (int j=0; j<3; ++j) {
            float *v=&s->vertices[(s->nv+i+j)*TEXV];
            t->x[j]=v[0]; t->y[j]=v[1]; t->q[j]=textured ? v[22] : 0;
            if (textured && v[19]>3.5f && v[19]<4.5f && identities && identities[i+j]>>63 && s->near_count<TEMP_NEAR_CORNERS) {
                s->near_corners[s->near_count].vertex=s->nv+i+j;
                for (int axis=0; axis<3; ++axis) s->near_corners[s->near_count].model[axis]=(int16_t)(identities[i+j]>>(16*axis));
                s->near_corners[s->near_count].place[0]=v[0]; s->near_corners[s->near_count].place[1]=v[1];
                s->near_corners[s->near_count++].place[2]=v[22];
            }
            t->depth[j]=v[textured ? 23 : 9]>0.0f ? v[textured ? 23 : 9] : 0.0f;  /* negative: the display mirror's own, see take_visual_triangle */
            if (v[textured ? 19 : 6] <= 0.5f && !t->sprite && !partial) t->world=0;
            if (!textured) hash=gpu_temporal_material_hash(hash,v+2,4*sizeof(float));
        }
        /* A near face is paired corner by corner, see temporal_near_find: a weight under zero keeps it out of the matching by look. */
        if (textured && s->vertices[(s->nv+i)*TEXV+19]>3.5f && s->vertices[(s->nv+i)*TEXV+19]<4.5f) t->q[0]=t->q[1]=t->q[2]=-1.0f;
        const TemporalFogOrigin *origin = fog_origins && t->world && t->modelled &&
            gpu_temporal_static_fog((uint32_t)first[13]) ? &fog_origins[i / 3] : NULL;
        if (textured && t->modelled && psx_world_flow_material_vertex(first)) {
            const float xy[] = {first[7],first[27],first[TEXV+7],first[TEXV+27],first[2*TEXV+7],first[2*TEXV+27]};
            t->material = gpu_temporal_flow_material(hash,first[11],xy);
        } else t->material=textured ? gpu_temporal_textured_material(
            hash,first,TEXV,origin && origin->valid ? &t->model_material : NULL) : hash;
        if (t->world && t->modelled && c->world && !c->filler && world_anchors)
            t->world_anchor=world_anchors[i / 3];
        s->world += t->world != 0;
        s->anchored += t->world_anchor != 0;
        if (t->model_material) {
            if (!s->static_fog_origin_state) {
                memcpy(s->static_fog_origin, origin->offset, sizeof s->static_fog_origin);
                s->static_fog_origin_state = 1;
            } else if (memcmp(s->static_fog_origin, origin->offset, sizeof s->static_fog_origin)) {
                s->static_fog_origin_state = 2;
            }
        }
    }
    if (c->held && s->scale>=4 && mode==GL_TRIANGLES && n>=3 && !c->twin[0] && !c->twin[1] && !(c->filter&31))
        c->empty_rows=temporal_empty_rows(s->vertices+(size_t)s->nv*TEXV);
    s->nv+=n;
}

/* Optional single moving-scene capture for checking actual game topology.
 * Absent from normal builds/play; no readback or file I/O unless requested. */
#ifndef PSX_NO_DEBUG_TOOLS
static void temporal_dump_mesh(void) {
    static int written, seen, limit=-1, stride=1, held;
    static char numbered[600];
    const char *path;
    FILE *file;
    int moved=0;
    if (limit<0) {
        const char *count=getenv("PSX_GL_TEMPORAL_MESH_DUMP_COUNT");
        const char *every=getenv("PSX_GL_TEMPORAL_MESH_DUMP_EVERY");
        limit=count && atoi(count)>0 ? atoi(count) : 1;
        stride=every && atoi(every)>0 ? atoi(every) : 1;
        every=getenv("PSX_GL_TEMPORAL_MESH_DUMP_WAIT");
        held=every && every[0]=='1';
    }
    if (written>=limit || s_temp_curr.world<50 || !s_temp_curr.moving) return;
    path=getenv("PSX_GL_TEMPORAL_MESH_DUMP");
    if (!path || !path[0]) return;
    /* PSX_GL_TEMPORAL_MESH_DUMP_WAIT=1 holds the dumps back until the file <path>.go appears. */
    if (held) {
        snprintf(numbered,sizeof(numbered),"%s.go",path);
        file=fopen(numbered,"rb");
        if (!file) return;
        fclose(file);
        held=0;
    }
    for (int i=0;i<s_temp_curr.nt && !moved;++i)
        for (int j=0;j<3;++j)
            if (fabsf(s_temp_curr.from[i].x[j]-s_temp_curr.triangles[i].x[j])>1 ||
                fabsf(s_temp_curr.from[i].y[j]-s_temp_curr.triangles[i].y[j])>1) moved=1;
    if (!moved || (seen++ % stride)) return;
    if (limit>1) {
        snprintf(numbered,sizeof(numbered),"%s.%02d.json",path,written);
        path=numbered;
    }
    ++written;
    file=fopen(path,"wb");
    if (!file) return;
    fprintf(file,"{\"matches\":[");
    for (int i=0;i<s_temp_curr.nt;++i) fprintf(file,"%s%d",i?",":"",s_temp_curr.matches[i]);
    fprintf(file,"]");
    for (int set=0;set<3;++set) {
        const GpuTemporalTriangle *tri=set==0?s_temp_prev.triangles:set==1?s_temp_curr.triangles:s_temp_curr.from;
        int n=set==0?s_temp_prev.nt:s_temp_curr.nt;
        fprintf(file,",\"%s\":[",set==0?"previous":set==1?"current":"from");
        for (int i=0;i<n;++i) {
            fprintf(file,"%s{\"world\":%d,\"material\":\"%016llx\",\"vertices\":[",i?",":"",
                    tri[i].world,(unsigned long long)tri[i].material);
            for (int j=0;j<3;++j)
                fprintf(file,"%s[%.9g,%.9g,%.9g,%.9g,%d,%d,%d,%d,%.9g]",j?",":"",
                        tri[i].x[j],tri[i].y[j],tri[i].depth[j],tri[i].q[j],tri[i].modelled,
                        tri[i].model[j][0],tri[i].model[j][1],tri[i].model[j][2],tri[i].w[j]);
            fprintf(file,"]}");
        }
        fprintf(file,"]");
    }
    fprintf(file,"}\n");
    fclose(file);
    fprintf(stdout,"psxrecomp: GL geometry moving mesh captured\n");
}
#endif

/* What a captured scene is matched against: the current scene as the capture found it. */
typedef struct {
    int ok, bounded_turn;
    GpuTemporalCachedIndex *match_index;
    const GpuTemporalTriangle *triangles;
    int nt, anchored;
    GpuTemporalCamera camera;
    int backdrop;
    float backdrop_origin, sky_shift;
    int sky_known;
    int64_t water_tick;
    int64_t blast_tick;
    NightView night_view;
    GteCameraPose draw_pose;
    float centre_x, centre_y, focal_x, focal_y;
    int full_yaw;
    int32_t static_fog_origin[3];
    int static_fog_origin_valid;
} TemporalAgainst;

/* The builder's scene for a display band moved to the band's rows, the cheap part of a capture. Game thread. */
static TemporalScene *temporal_prepare_scene(GLuint fbo, int y, int w, int h) {
    // Finish any unchecked snapshot copy before the builder can be handed to the match worker.
    coverage_verify_pending();
    if (atomic_load(&s_depth_coverage_pending) & COVERAGE_TEXTURE_COPY) return NULL;
    TemporalScene *s=temporal_builder(fbo,y,h);
    if (!temporal_recording() || !s || !s->active || s->bad ||
        s->clear_y > y || s->clear_y+s->clear_h < y+h ||
        s->width != w || s->scale != s_scale || !s->nc) return NULL;
    s->bounded_turn=0;
    s->origin_y=y; s->height=h; s->matched=s->moving=0; s->raster_stationary=0;
    s->source_matched=0;
    s->ddgi=s_ddgi_frame_now;
    s->draw_pose=s_temporal_present_pose;
    s->backdrop_back=0.0f; s->sky_back=0.0f;
    memset(&s->mesh_stats,0,sizeof(s->mesh_stats));
    if (y) for (int i=0; i<s->nc; ++i) {
        TemporalCommand *c=&s->commands[i];
        c->sy-=y;
        for (int j=0; j<c->count; ++j) {
            float *v=&s->vertices[(c->first+j)*TEXV];
            v[1]-=y; v[c->textured ? 21 : 8]-=y;
        }
    }
    for (int i=0; i<s->near_count; ++i) s->near_corners[i].place[1]-=y;
    s->sky_frame[1]-=y;  /* the horizon in the band's rows, as the vertices */
    if (y) for (int i=0; i<s->nt; ++i)
        for (int j=0; j<3; ++j) s->triangles[i].y[j]-=y;
    return s;
}

/* With the present mutex held, or on the game thread while no scene is in matching. */
static void temporal_against(const TemporalScene *s, int w, int h, TemporalAgainst *a) {
    a->ok=psx_temporal_scene_current(&s_temp_publication,s_interp_captures) &&
          s_temp_curr.active && s_temp_curr.width==w && s_temp_curr.height==h &&
          s_temp_curr.scale==s_scale && s_temp_curr.tint==s->tint &&
          s_temp_curr.focal_x==s->focal_x && s_temp_curr.focal_y==s->focal_y && s_temp_curr.camera_mode==s->camera_mode;
    a->bounded_turn=0;
    if (a->ok && s_temp_curr.night_view.draw_heading && s->night_view.draw_heading) {
        const double before=s_temp_curr.night_view.draw_heading-1+s_temp_curr.night_view.yaw_fraction;
        const double after=s->night_view.draw_heading-1+s->night_view.yaw_fraction;
        a->ok=gpu_temporal_yaw_interval_safe(before,after,w,s->focal_x);
        if (!a->ok && s->camera_mode==PSX_CAMERA_PANINI && s->anchored && s_temp_curr.anchored &&
            gpu_temporal_yaw_quarters_safe(before,after,w,s->focal_x))
            a->ok=a->bounded_turn=1;
    }
    a->match_index=&s_temp_curr.match_index;
    a->triangles=s_temp_curr.triangles; a->nt=s_temp_curr.nt;
    a->anchored=s_temp_curr.anchored;
    a->camera=s_temp_camera;
    a->backdrop=s_temp_curr.backdrop; a->backdrop_origin=s_temp_curr.backdrop_origin; a->sky_shift=s_temp_curr.sky_frame[3];
    a->sky_known=s_temp_curr.sky_known;
    a->water_tick=s_temp_curr.water_tick;
    a->blast_tick=s_temp_curr.blast_animation ? s_temp_curr.blast_tick : -1;
    a->night_view=s_temp_curr.night_view;
    a->draw_pose=s_temp_curr.draw_pose;
    a->centre_x=s_temp_curr.centre_x; a->centre_y=s_temp_curr.centre_y;
    a->focal_x=s_temp_curr.focal_x; a->focal_y=s_temp_curr.focal_y;
    a->full_yaw=s_temp_curr.full_yaw;
    a->static_fog_origin_valid = s_temp_curr.static_fog_origin_state == 1;
    memcpy(a->static_fog_origin, s_temp_curr.static_fog_origin, sizeof a->static_fog_origin);
}

static int temporal_static_fog_shift(const TemporalAgainst *previous, const TemporalScene *current, int shift[3]) {
    if (!previous->static_fog_origin_valid || current->static_fog_origin_state != 1) return 0;
    for (int axis = 0; axis < 3; ++axis) {
        const int64_t delta = (int64_t)current->static_fog_origin[axis] - previous->static_fog_origin[axis];
        if (delta < -65535 || delta > 65535) return 0;
        shift[axis] = (int)delta;
    }
    return 1;
}

/* 2 ms a frame at the original draw distance, 7 to 15 at 3x: unlocked, the presenter reads no array this writes. */
static void temporal_match_scene(TemporalScene *s, const TemporalAgainst *a) {
    for (int triangle=0;triangle<s->nt;++triangle)
        if (s->triangles[triangle].modelled && s->triangles[triangle].world)
            s->triangles[triangle].model_shape=gpu_temporal_twin_shape(&s->triangles[triangle]);
    s->bounded_turn=a->bounded_turn;
    s->matched_previous=a->ok;
    if (a->ok) {
        const int *source_pairs=NULL;
        if (a->anchored && s->anchored) {
            const unsigned buckets=gpu_temporal_match_buckets(a->nt,s->nt);
            const GpuTemporalIndex *previous_index=gpu_temporal_scene_index(a->match_index,a->triangles,a->nt,buckets);
            const GpuTemporalIndex *current_index=gpu_temporal_scene_index(&s->match_index,s->triangles,s->nt,buckets);
            int *confirmed=(int *)gpu_temporal_reserve(&s_temp_mesh_workspace.source_matches,(size_t)s->nt*sizeof(int));
            if (confirmed) {
                s->source_matched=gpu_temporal_world_pairs_indexed(a->triangles,a->nt,s->triangles,s->nt,confirmed,
                                                            &s_temp_mesh_workspace.world_pairs,previous_index,current_index);
                if (s->source_matched) {
                    memcpy(s->matches,confirmed,(size_t)s->nt*sizeof(int));
                    source_pairs=confirmed;
                }
            }
        }
        gpu_temporal_match_cached_from_source(a->triangles,a->nt,s->triangles,s->nt,s->matches,
                                  a->match_index,&s->match_index,&s_temp_mesh_workspace.reverse_index,s->source_matched>0);
        for (int i=0; i<s->nt; ++i)
            if (s->matches[i]>=0) ++s->matched;
        s->camera=a->camera;
        int fog_shift[3];
        const int have_fog_shift = temporal_static_fog_shift(a, s, fog_shift);
        const int stationary_camera = gte_pose_same_projection(&a->draw_pose, &s->draw_pose) &&
            a->night_view.yaw_sine == s->night_view.yaw_sine && a->night_view.yaw_cosine == s->night_view.yaw_cosine &&
            a->night_view.horizon == s->night_view.horizon && a->night_view.camera_mode == s->night_view.camera_mode;
        const GpuTemporalViewPose before_view={a->draw_pose,a->centre_x,a->centre_y,a->focal_x,a->focal_y,
                                               a->night_view.yaw_sine,a->night_view.yaw_cosine,a->full_yaw};
        const GpuTemporalViewPose now_view={s->draw_pose,s->centre_x,s->centre_y,s->focal_x,s->focal_y,
                                            s->night_view.yaw_sine,s->night_view.yaw_cosine,s->full_yaw};
        const GpuTemporalMeshIndices indices = {&a->match_index->index, &s->match_index.index};
        const int indexed = a->match_index->count == a->nt && s->match_index.count == s->nt &&
            indices.before->triangles == a->triangles && indices.now->triangles == s->triangles;
        s->moving=gpu_temporal_mesh_prepare_scene_with_pose(
            a->triangles,a->nt,s->triangles,s->nt,s->matches,s->from,
            &s->mesh_stats,s->start,s->gone_to,s->gone,
            &s->camera,&s_temp_mesh_workspace,have_fog_shift ? fog_shift : NULL,stationary_camera,
            1.0f / (256.0f * s->scale),&before_view,&now_view,source_pairs,indexed ? &indices : NULL);
        s->raster_stationary = stationary_camera && s->camera.stationary && !s->moving;
        if (!s->moving && s->world && s->matched &&
            (gpu_scene_animated(a->water_tick,s->water_tick,a->blast_tick,s->blast_animation ? s->blast_tick : -1) ||
             night_smoke_moving(&a->night_view, &s->night_view, s->width, s->height, s->focal_x, s->focal_y)))
            s->moving = 1;
        if (s->raster_stationary) s->moving = 1;  /* the presenter may use the retained native raster at the requested cadence */
        s->onward_ok=s->camera.inliers>=GPU_TEMPORAL_CAMERA_MIN_INLIERS && gpu_temporal_camera_invert(&s->camera,&s->onward);
        if (s->bounded_turn && (!s->onward_ok || !s->source_matched || s->camera.stationary)) {
            s->matched_previous=s->moving=s->raster_stationary=0;
            return;
        }
        if (s->backdrop && a->backdrop)
            s->backdrop_back=psx_ws_backdrop_back(a->backdrop_origin,s->backdrop_origin,s->backdrop_period,TEMP_BACKDROP_MOST);
        s->sky_back=a->sky_known && s->sky_known ? a->sky_shift-s->sky_frame[3] : 0.0f;  /* a scene with no panorama has no shift */
    } else {
        for (int i=0; i<s->nt; ++i) s->matches[i]=-1;
        memcpy(s->from,s->triangles,s->nt*sizeof(*s->from));
        /* Whole, not its inliers alone: which slot a scene gets, and the camera left there, depends on the matching thread. */
        memset(&s->camera,0,sizeof(s->camera));
        memset(&s->onward,0,sizeof(s->onward));
        s->onward_ok=0;
    }
}

static TemporalScene *s_temp_ready;
static void temporal_prepare(GLuint fbo, int y, int w, int h) {
    TemporalAgainst against;
    TemporalScene *s=temporal_prepare_scene(fbo,y,w,h);
    s_temp_ready=NULL;
    if (!s) return;
    temporal_against(s,w,h,&against);
    temporal_match_scene(s,&against);
    s_temp_ready=s;
}

/* Called with the present mutex locked, after the worker's last draw fence.
 * Rotate allocations rather than copying scene-sized buffers. */
static void temporal_publish(GLuint fbo, int y, int h) {
    TemporalScene *s=s_temp_ready;
    s_temp_ready=NULL;
    if (!s || !s->active) {
        s=temporal_builder(fbo,y,h);
        if (s_interp_diag && s_temp_fallbacks<12)
            fprintf(stdout,"psxrecomp: GL geometry fallback: builder=%d active=%d reason=%d commands=%d clear=%d+%d display=%d+%d\n",
                    s!=NULL,s?s->active:0,s?s->bad:0,s?s->nc:0,s?s->clear_y:0,s?s->clear_h:0,y,h);
        s_temp_prev.active=s_temp_curr.active=0;
        if (s) s->active=0;
        s_temp_last_matched=s_temp_last_world=s_temp_last_ready=0;
        ++s_temp_fallbacks;
        return;
    }
    if (s->matched_previous) {
        GpuTemporalTriangle *start=s_temp_curr.start, *gone_to=s_temp_curr.gone_to;
        int *gone=s_temp_curr.gone;
        s_temp_curr.start=s->start; s_temp_curr.gone_to=s->gone_to; s_temp_curr.gone=s->gone;
        s->start=start; s->gone_to=gone_to; s->gone=gone;
        s_temp_camera=s->camera;
    } else {
        s_temp_camera.inliers=0;
    }
    TemporalScene old=s_temp_prev;
    s_temp_prev=s_temp_curr; s_temp_curr=*s; *s=old; s->active=0;
    if (!s_temp_curr.matched_previous) s_temp_prev.ddgi.valid=0;
    s->capture_fbo=fbo; s->clear_y=s_temp_curr.clear_y;
    s_temp_last_matched=s_temp_curr.matched;
    s_temp_last_world=s_temp_curr.world;
    s_temp_last_ready=s_temp_curr.moving>0;
    s_temp_pose_exact += s_temp_curr.camera.pose_exact != 0;
    s_temp_pose_seed += s_temp_curr.camera.pose_seed != 0;
    s_temp_source_matches += s_temp_curr.source_matched;
    s_temp_source_anchors += s_temp_curr.anchored;
#ifndef PSX_NO_DEBUG_TOOLS
    temporal_dump_mesh();
#endif
    ++s_temp_published;
}

static void temporal_uniforms_init(GLuint p, TemporalUniforms *u) {
    u->common_valid=0;
#define TEMP_U(field,name) u->field=p_glGetUniformLocation(p,name)
    TEMP_U(shift,"u_shift"); TEMP_U(xhalf,"u_xhalf"); TEMP_U(visual,"u_visual");
    TEMP_U(options,"u_visual_options"); TEMP_U(twin,"u_twin"); TEMP_U(mask,"u_maskset");
    TEMP_U(filter,"u_filter"); TEMP_U(pass,"u_semipass"); TEMP_U(semi,"u_semimode");
    TEMP_U(opaque_depth,"u_opaque_depth");
    TEMP_U(fade,"u_fade"); TEMP_U(fade_at,"u_fade_at"); TEMP_U(fade_power,"u_fade_power"); TEMP_U(fade_blocks,"u_fade_blocks"); TEMP_U(fade_block_count,"u_fade_block_count"); TEMP_U(dissolve,"u_dissolve"); TEMP_U(clear,"u_clear");
    TEMP_U(ground_samples,"u_ground_samples"); TEMP_U(ground_share,"u_ground_share"); TEMP_U(ground_view,"u_ground_view"); TEMP_U(sample_at,"u_sample_at");
    TEMP_U(sky,"u_sky"); TEMP_U(sky_frame,"u_sky_frame"); TEMP_U(sky_cells,"u_sky_cells"); TEMP_U(sky_shape,"u_sky_shape");
    TEMP_U(sky_focal_scale,"u_sky_focal_scale");
    TEMP_U(sky_irregular,"u_sky_irregular"); TEMP_U(sky_grown,"u_sky_grown");
    u->sky_sent=-1;
    u->lens=view_lens_locations(p);
#undef TEMP_U
    p_glUseProgram(p);
    p_glUniform1i(p_glGetUniformLocation(p,"u_scene_depth"),HOLD_DEPTH_UNIT);
    p_glUniform1i(p_glGetUniformLocation(p,"u_scene_depth_ms"),HOLD_DEPTH_MS_UNIT);
    p_glUniform1f(p_glGetUniformLocation(p,"u_xscale"),1);
    p_glUniform4f(p_glGetUniformLocation(p,"u_camera"),0,1,0,0);
    p_glUniform1i(p_glGetUniformLocation(p,"u_vram"),0);
    p_glUniform1i(p_glGetUniformLocation(p,"u_sky_ext"),SKY_EXT_UNIT);
    p_glUniform1i(p_glGetUniformLocation(p,"u_archive_terminal"),ARCHIVE_TERMINAL_UNIT);
#ifdef PSX_HAS_GAME_HOST
    cloud_field_sampler(p);
#endif
    fortress_water_patch_uniforms(p);
}

/* The previous and current skies each keep one horizon for this presentation. */
static void temporal_sky_uniforms(TemporalUniforms *u,const TemporalScene *s) {
    if(!s->sky_known || u->sky_scene==s)return;
    sky_uniforms(u->sky,u->sky_frame,u->sky_cells,u->sky_shape,u->sky_irregular,u->sky_grown,u->sky_focal_scale,
                 &u->sky_sent,&s->sky,s->sky_frame[0],s->sky_frame[1],s->sky_frame[2],s->sky_frame[3]+s_temp_sky_moved,s->focal_scale);
    u->sky_scene=s;
}

static void temporal_common_uniforms(TemporalUniforms *u,const TemporalScene *s) {
    if(u->common_valid && u->common_width==s->width && u->common_scale==s->scale &&
       u->common_mode==s_temp_curr.camera_mode && u->common_horizon==s_temp_view_horizon &&
       u->common_focal_x==s_temp_curr.focal_x && u->common_focal_y==s_temp_curr.focal_y){
        if(s_interp_diag)++s_temp_common_uniform_reuses;
        return;
    }
    p_glUniform1f(u->shift,0.5f/s->scale-1.0f/64.0f);
    p_glUniform1f(u->xhalf,s->width/2.0f);p_glUniform1f(u->visual,1);
    view_lens_uniforms(&u->lens,s_temp_curr.camera_mode,(float)s->width,s->width*0.5f,0.0f,
                       s_temp_view_horizon,s_temp_curr.focal_x,s_temp_curr.focal_y,s->scale);
    u->common_valid=1;u->common_width=s->width;u->common_scale=s->scale;
    u->common_mode=s_temp_curr.camera_mode;u->common_horizon=s_temp_view_horizon;
    u->common_focal_x=s_temp_curr.focal_x;u->common_focal_y=s_temp_curr.focal_y;
}
/* The presenter's own copy of a vertex shader: one more attribute carries
 * the depth order. The canonical shaders stay exactly as they are. */
static char *temporal_ordered_shader(const char *source,int location) {
    static const char flat[]="0.0, 1.0); gl_Position *= view_weight; }\n",
                      ordered[]="camera_order(a_order,view_den), 1.0); gl_Position *= view_weight; }\n";
    const size_t length=strlen(source), tail=sizeof(flat)-1;
    const char *body=strchr(source,'\n');
    char *out;
    int written;
    if (!body || length<tail || strcmp(source+length-tail,flat)) return NULL;
    out=(char *)malloc(length+160);
    if (!out) return NULL;
    written=snprintf(out,length+160,"%.*slayout(location=%d) in float a_order;\n",
                     (int)(body+1-source),source,location);
    memcpy(out+written,body+1,(size_t)(source+length-tail-(body+1)));
    strcpy(out+written+(source+length-tail-(body+1)),ordered);
    return out;
}
enum { TEMP_MOTION_FLOATS = 8 };
static GLuint s_temp_scene_vbo, s_temp_motion_vbo, s_temp_scene_vaos[2][2];
static GLuint s_temp_camera_vao,s_temp_camera_vbo;
static GLuint s_temp_static_camera_vao,s_temp_static_camera_vbo;
static GLuint s_temp_under_camera_vao,s_temp_under_camera_vbo;
static CameraIndexBuffer s_temp_under_indices;
static CameraIndexDraw s_temp_under_camera_draws[TEMP_MAX_COMMANDS];
static uint8_t s_temp_under_camera_known[TEMP_MAX_COMMANDS];
static int s_temp_under_camera_active;
static uint64_t s_temp_under_index_bytes,s_temp_under_index_reuses;
static int s_temp_restore_tag_seen;
static uint64_t s_temp_restore_tags_skipped,s_temp_restore_depth_skipped;
static CameraIndexBuffer s_temp_static_indices;
static CameraIndexDraw s_temp_camera_draws[TEMP_MAX_COMMANDS];
static CameraIndexDraw s_temp_static_camera_draws[TEMP_MAX_COMMANDS];
static uint8_t s_temp_camera_known[TEMP_MAX_COMMANDS];
static uint8_t s_temp_static_camera_known[TEMP_MAX_COMMANDS];
static uint64_t s_temp_static_index_scene;
static int s_temp_static_index_valid;
static int s_temp_camera_active,s_temp_camera_failed;
static GpuTemporalBuffer s_temp_prepared;
static uint64_t s_temp_uploaded_scene;
static int s_temp_stream_failed, s_temp_stream_active, s_temp_stream_reused;
static GpuTemporalBuffer s_temp_motion;
static GpuTemporalBuffer s_temp_scene_packed;
static size_t s_temp_scene_offset[TEMP_MAX_COMMANDS];
static size_t s_temp_motion_offset[TEMP_MAX_COMMANDS];
static uint8_t s_temp_command_invariant[TEMP_MAX_COMMANDS];
static uint64_t s_temp_scene_upload_bytes, s_temp_motion_upload_bytes, s_temp_index_upload_bytes, s_temp_motion_skipped_bytes;
static uint64_t s_temp_scene_skipped_bytes;
static uint64_t s_temp_static_index_upload_bytes, s_temp_static_index_reuses;
static uint64_t s_temp_invariant_vertices;
static uint64_t s_temp_prepared_frames, s_temp_prepare_ticks, s_temp_index_ticks, s_temp_upload_ticks;

static void temporal_scene_layouts(void) {
    if (!p_glBindVertexBuffer || !p_glVertexAttribFormat || !p_glVertexAttribBinding) return;
    p_glGenBuffers(1, &s_temp_scene_vbo);
    p_glGenBuffers(1, &s_temp_motion_vbo);
    const GLint flat[] = {2, 4, 1, 2, 1};
    for (int split = 0; split < 2; ++split) {
        p_glGenVertexArrays(2, s_temp_scene_vaos[split]);
        for (int textured = 0; textured < 2; ++textured) {
            if (!s_temp_scene_vaos[split][textured]) { s_temp_stream_failed = 1; return; }
            p_glBindVertexArray(s_temp_scene_vaos[split][textured]);
            if (textured) p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER, s_world_depth_indices);
            GLuint input = 0, motion = 0;
            for (GLuint i = 0; i < (textured ? 16u : 5u); ++i) {
                const GLint size = textured ? tex_attribute_sizes[i] : flat[i];
                const int dynamic = split && (i == 0 || (textured ? i == 1 || (i >= 10 && i <= 12) : i >= 3));
                p_glVertexAttribFormat(i, size, GL_FLOAT, GL_FALSE, (dynamic ? motion : input) * sizeof(float));
                p_glVertexAttribBinding(i, dynamic ? 1 : 0);
                p_glEnableVertexAttribArray(i);
                input += size;
                if (dynamic) motion += size;
            }
        }
    }
    if (!wide_transfer_succeeded()) s_temp_stream_failed = 1;
}

static int temporal_scene_stream_begin(const TemporalScene *scene) {
    if (s_mesh_view || !s_temp_scene_vbo || !s_temp_motion_vbo || s_temp_stream_failed) return 0;
    const size_t bytes = (size_t)scene->nv * TEXV * sizeof(float);
    if (!gpu_temporal_reserve(&s_temp_prepared, bytes)) return 0;
    s_temp_stream_reused = s_temp_uploaded_scene == s_temp_published;
    return 1;
}

static int temporal_upload_scene_vertices(const TemporalScene *scene) {
    const float *prepared = (const float *)s_temp_prepared.data;
    if (!s_temp_stream_reused) {
        const size_t full=(size_t)scene->nv*TEXV;
        size_t retained=0;
        for(int i=0;i<scene->nc;++i) {
            const TemporalCommand *c=&scene->commands[i];
            /* Large supplemental batches split at submission and upload the resulting vertices there. */
            if(s_temp_camera_active && (s_temp_camera_known[i]==2 || (c->supp && c->count>=96)))
                s_temp_scene_offset[i]=SIZE_MAX;
            else { s_temp_scene_offset[i]=retained; retained+=(size_t)c->count*TEXV; }
        }
        const float *upload=prepared;
        if(retained<full && retained) {
            float *packed=(float *)gpu_temporal_reserve(&s_temp_scene_packed,retained*sizeof(float));
            if(packed) {
                for(int i=0;i<scene->nc;++i) {
                    const TemporalCommand *c=&scene->commands[i];
                    if(s_temp_scene_offset[i]!=SIZE_MAX)
                        memcpy(packed+s_temp_scene_offset[i],prepared+(size_t)c->first*TEXV,(size_t)c->count*TEXV*sizeof(float));
                }
                upload=packed;
            } else retained=full;
        }
        if(retained==full) for(int i=0;i<scene->nc;++i) s_temp_scene_offset[i]=(size_t)scene->commands[i].first*TEXV;
        if(retained) {
            p_glBindBuffer(PSXGL_ARRAY_BUFFER, s_temp_scene_vbo);
            p_glBufferData(PSXGL_ARRAY_BUFFER, (ptrdiff_t)(retained*sizeof(float)), upload, PSXGL_STREAM_DRAW);
        }
        if (s_interp_diag) {
            s_temp_scene_upload_bytes += retained*sizeof(float);
            s_temp_scene_skipped_bytes += (full-retained)*sizeof(float);
        }
    } else {
        const size_t bytes = (size_t)scene->nv * TEMP_MOTION_FLOATS * sizeof(float);
        float *motion = (float *)gpu_temporal_reserve(&s_temp_motion, bytes);
        if (!motion) return 0;
        size_t used = 0;
        for (int i = 0; i < scene->nc; ++i) {
            const TemporalCommand *command = &scene->commands[i];
            if (s_temp_scene_offset[i]==SIZE_MAX || s_temp_command_invariant[i] ||
                (s_temp_camera_active && s_temp_camera_known[i] == 2)) {
                s_temp_motion_offset[i] = SIZE_MAX;
                if (s_interp_diag) s_temp_motion_skipped_bytes += (uint64_t)command->count * (command->textured ? TEMP_MOTION_FLOATS : 5) * sizeof(float);
                continue;
            }
            s_temp_motion_offset[i] = used;
            for (int j = 0; j < command->count; ++j) {
                const float *vertex = prepared + (size_t)(command->first + j) * TEXV;
                const int xy = command->textured ? 4 : 2;
                const int place = command->textured ? 4 : 3;
                memcpy(motion + used, vertex, xy * sizeof(float));
                memcpy(motion + used + xy, vertex + (command->textured ? 20 : 7), place * sizeof(float));
                used += xy + place;
            }
        }
        if (used) {
            p_glBindBuffer(PSXGL_ARRAY_BUFFER, s_temp_motion_vbo);
            p_glBufferData(PSXGL_ARRAY_BUFFER, (ptrdiff_t)used * sizeof(float), motion, PSXGL_STREAM_DRAW);
            if (s_interp_diag) s_temp_motion_upload_bytes += used * sizeof(float);
        }
    }
    return 1;
}

static int temporal_index_eligible(const TemporalCommand *c,int first_world) {
    return c->textured && c->world && !c->supp && !c->held && c->mode==GL_TRIANGLES &&
           !(c->first_tri<first_world && first_world<c->first_tri+c->count/3);
}

static void temporal_static_index_prepare(const TemporalScene *scene,int first_world,const CameraBatchView *view) {
    s_temp_static_index_scene=s_temp_published;
    s_temp_static_index_valid=0;
    camera_index_reset(&s_temp_static_indices);
    memset(s_temp_static_camera_known,0,(size_t)scene->nc);
    int any=0;
    for(int i=0;i<scene->nc;++i){
        const TemporalCommand *c=&scene->commands[i];
        if(!s_temp_command_invariant[i] || !temporal_index_eligible(c,first_world))continue;
        const float *vertices=(const float *)s_temp_prepared.data+(size_t)c->first*TEXV;
        const int split=camera_index_append(&s_temp_static_indices,vertices,c->count,1,TEXV,view,
                                            s_world_depth_indices?2:0,TEXBATCH_MAXV,&s_temp_static_camera_draws[i]);
        if(split<0){camera_index_release(&s_temp_static_indices);return;}
        if(split && c->filler)camera_index_grown(&s_temp_static_indices,&s_temp_static_camera_draws[i],TEXV);
        if (split && s_temp_solid_prog && c->coverage_revision && !c->supp)
            camera_index_solid_depth(&s_temp_static_indices,&s_temp_static_camera_draws[i],TEXV,PSX_DEPTH_OPAQUE_MARK);
        s_temp_static_camera_known[i]=(uint8_t)(split+1);
        any=1;
    }
    if(!any)return;
    if(s_temp_static_indices.index_count){
        const size_t bytes=camera_index_pack(&s_temp_static_indices,TEXV);
        if(!bytes){camera_index_release(&s_temp_static_indices);return;}
        p_glBindVertexArray(s_temp_static_camera_vao);
        p_glBindBuffer(PSXGL_ARRAY_BUFFER,s_temp_static_camera_vbo);
        p_glBufferData(PSXGL_ARRAY_BUFFER,(ptrdiff_t)bytes,s_temp_static_indices.storage.vertices,PSXGL_STREAM_DRAW);
        if(!wide_transfer_succeeded()){camera_index_release(&s_temp_static_indices);return;}
        if(s_interp_diag){s_temp_index_upload_bytes+=bytes;s_temp_static_index_upload_bytes+=bytes;}
    }
    s_temp_static_index_valid=1;
}

/* Put changing full commands in one checked upload. Invariant commands share their pair's retained split mesh. */
static int temporal_build_indices(const TemporalScene *scene,int first_world,size_t *upload,const PsxLivePresentation *early) {
    if(!s_temp_camera_vao || s_temp_camera_failed || s_mesh_view || s_zbuffer_oracle)return 0;
    const CameraBatchView view=camera_batch_view(scene->camera_mode,(float)scene->width,scene->width*0.5f,0.0f,
        s_temp_view_horizon,scene->focal_x,scene->focal_y,0.0f,1.0f,1,1);
    if(view.lens.compression==0.0)return 0;
    const PsxLivePresentation *plan=early?early:&s_interp_schedule;
    const int multiple=s_temp_stream_reused || (plan->capture==s_interp_captures && plan->slots>=3);
    const int static_view=multiple && s_temp_static_camera_vao && s_temp_prev.active && s_temp_prev.centre_y==scene->centre_y;
    if(static_view && s_temp_static_index_scene!=s_temp_published) {
        if (early) return -1;
        temporal_static_index_prepare(scene,first_world,&view);
    }
    const int static_ready=static_view && s_temp_static_index_scene==s_temp_published && s_temp_static_index_valid;
    camera_index_reset(&s_camera_between_indices);
    memset(s_temp_camera_known,0,(size_t)scene->nc);
    int any=0;
    for(int i=0;i<scene->nc;++i){
        const TemporalCommand *c=&scene->commands[i];
        if(!temporal_index_eligible(c,first_world))continue;
        if(static_ready && s_temp_static_camera_known[i]) {
            s_temp_camera_known[i]=s_temp_static_camera_known[i];
            s_temp_camera_draws[i]=s_temp_static_camera_draws[i];
            if(s_interp_diag && s_temp_stream_reused) ++s_temp_static_index_reuses;
            any=1;
            continue;
        }
        const float *vertices=(const float *)s_temp_prepared.data+(size_t)c->first*TEXV;
        const int split=camera_index_append(&s_camera_between_indices,vertices,c->count,1,TEXV,&view,
                                            s_world_depth_indices?2:0,TEXBATCH_MAXV,&s_temp_camera_draws[i]);
        if(split<0){camera_index_release(&s_camera_between_indices);return 0;}
        if(split && c->filler)camera_index_grown(&s_camera_between_indices,&s_temp_camera_draws[i],TEXV);
        if (split && s_temp_solid_prog && c->coverage_revision && !c->supp)
            camera_index_solid_depth(&s_camera_between_indices,&s_temp_camera_draws[i],TEXV,PSX_DEPTH_OPAQUE_MARK);
        s_temp_camera_known[i]=(uint8_t)(split+1);
        any=1;
    }
    if(!any)return 0;
    if(!s_camera_between_indices.index_count)return 1;
    const size_t bytes=camera_index_pack(&s_camera_between_indices,TEXV);
    if(!bytes){camera_index_release(&s_camera_between_indices);return 0;}
    *upload=bytes;
    return 1;
}

/* One set of slices per presenter context, reclaimed only by its completed draw fence. */
enum { TEMP_INDEX_PHASES = 3 };
typedef struct {
    GLuint vao, vbo;
    void *mapping;
} TemporalIndexSlice;
typedef struct {
    TemporalIndexSlice slices[TEMP_INDEX_PHASES];
    size_t capacity;
    int used;
    GLuint draw_vao;
} TemporalIndexStream;
static TemporalIndexStream s_temp_current_stream, s_temp_departed_stream;

static void temporal_index_stream_release(TemporalIndexStream *stream,int context_current,int presenter_current) {
    for (int i=0;i<TEMP_INDEX_PHASES;++i) {
        TemporalIndexSlice *slice=&stream->slices[i];
        if (presenter_current && slice->vao) p_glDeleteVertexArrays(1,&slice->vao);
        if (context_current && slice->vbo) p_glDeleteBuffers(1,&slice->vbo);
    }
    memset(stream,0,sizeof *stream);
}

static void temporal_index_stream_open(TemporalIndexStream *stream,ptrdiff_t capacity) {
    if (s_wide_context_lost || !p_glDeleteVertexArrays || !SDL_GL_ExtensionSupported("GL_ARB_buffer_storage")) return;
    void (APIENTRY *storage)(GLenum,ptrdiff_t,const void *,GLbitfield)=(void *)SDL_GL_GetProcAddress("glBufferStorage");
    void *(APIENTRY *map)(GLenum,ptrdiff_t,ptrdiff_t,GLbitfield)=(void *)SDL_GL_GetProcAddress("glMapBufferRange");
    if (!storage || !map || !wide_transfer_ready()) return;
    const GLbitfield flags=0x0002 | 0x0040 | 0x0080; /* WRITE | PERSISTENT | COHERENT */
    for (int i=0;i<TEMP_INDEX_PHASES;++i) {
        TemporalIndexSlice *slice=&stream->slices[i];
        p_glGenBuffers(1,&slice->vbo);
        p_glGenVertexArrays(1,&slice->vao);
        if (!slice->vbo || !slice->vao || !wide_transfer_succeeded()) goto fail;
        p_glBindBuffer(PSXGL_ARRAY_BUFFER,slice->vbo);
        if (!wide_transfer_succeeded()) goto fail;
        storage(PSXGL_ARRAY_BUFFER,capacity,NULL,flags);
        if (!wide_transfer_succeeded()) goto fail;
        slice->mapping=map(PSXGL_ARRAY_BUFFER,0,capacity,flags);
        if (!wide_transfer_succeeded() || !slice->mapping) goto fail;
        bind_tex_vertices(slice->vao,slice->vbo);
        p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER,slice->vbo);
        if (!wide_transfer_succeeded()) goto fail;
    }
    stream->capacity=(size_t)capacity;
    return;
fail:
    temporal_index_stream_release(stream,1,1);
    (void)wide_transfer_ready();
}

static int temporal_index_stream_write(TemporalIndexStream *stream,GLuint fallback,const void *data,size_t bytes) {
    stream->draw_vao=fallback;
    if (!bytes || bytes>stream->capacity || stream->used>=TEMP_INDEX_PHASES || s_wide_context_lost) return 0;
    TemporalIndexSlice *slice=&stream->slices[stream->used++];
    memcpy(slice->mapping,data,bytes);
    stream->draw_vao=slice->vao;
    return 1;
}

static void temporal_index_upload(size_t bytes) {
    if (!temporal_index_stream_write(&s_temp_current_stream,s_temp_camera_vao,s_camera_between_indices.storage.vertices,bytes)) {
        p_glBindVertexArray(s_temp_camera_vao);
        p_glBindBuffer(PSXGL_ARRAY_BUFFER,s_temp_camera_vbo);
        p_glBufferData(PSXGL_ARRAY_BUFFER,(ptrdiff_t)bytes,s_camera_between_indices.storage.vertices,PSXGL_STREAM_DRAW);
    }
    if (s_interp_diag) s_temp_index_upload_bytes += bytes;
}

/* A failed group can leave more than one error flag, including context loss. */
static int temporal_upload_context_ready(void) {
    if (wide_transfer_ready()) return 1;
    s_temp_camera_active=0;
    s_temp_stream_active=0;
    s_temp_camera_failed=1;
    s_temp_stream_failed=1;
    camera_index_release(&s_camera_between_indices);
    return 0;
}

/* Nothing draws between the two uploads. Only a failed group needs individual checks. */
static void temporal_validate_scene_upload(const TemporalScene *scene,size_t index_bytes) {
    if (!index_bytes && !s_temp_stream_active) return;
    if (wide_transfer_succeeded()) return;
    if (!temporal_upload_context_ready()) return;
    s_temp_stream_active=0;
    if (!index_bytes) {
        s_temp_stream_failed=1;
        return;
    }
    temporal_index_upload(index_bytes);
    s_temp_camera_active=wide_transfer_succeeded();
    if (!s_temp_camera_active) {
        if (!temporal_upload_context_ready()) return;
        s_temp_camera_failed=1;
        camera_index_release(&s_camera_between_indices);
    }
    /* Repack the vertices because failed indices change which ranges need their own data. */
    s_temp_stream_active=temporal_upload_scene_vertices(scene);
    if (s_temp_stream_active && !wide_transfer_succeeded()) {
        s_temp_stream_active=0;
        s_temp_stream_failed=1;
        temporal_upload_context_ready();
    }
}

static int temporal_probe_reset(void) {
    const GLuint zero=0;
    p_glBindBuffer(TEMP_STORAGE_BUFFER,s_temp_probe.buffer);
    p_glBufferData(TEMP_STORAGE_BUFFER,sizeof(zero),&zero,PSXGL_STREAM_DRAW);
    s_temp_probe.bind_base(TEMP_STORAGE_BUFFER,0,s_temp_probe.buffer);
    return wide_transfer_succeeded();
}

/* Both passes use one linked program so the probe sees the exact tag positions. */
static GLuint temporal_probe_init(const char *vs,const char *fs) {
    const char *opt=getenv("PSX_GL_RESTORE_PROBE");
    if(!opt || strcmp(opt,"1")!=0)return 0;
    if(!s_camera_index_enabled || !SDL_GL_ExtensionSupported("GL_ARB_shader_storage_buffer_object") ||
       !p_glTextureBarrier || !wide_transfer_ready())return 0;
    s_temp_probe.bind_base=(void *)SDL_GL_GetProcAddress("glBindBufferBase");
    s_temp_probe.barrier=(void *)SDL_GL_GetProcAddress("glMemoryBarrier");
    if(!s_temp_probe.bind_base || !s_temp_probe.barrier)return 0;
#define TEMP_PROBE_STORAGE "uniform int u_restore_probe;\nlayout(std430) buffer RestoreVisibility { uint visible; };\n"
    char *guarded=shader_variant(vs,
        "#extension GL_ARB_shader_storage_buffer_object : require\n" TEMP_PROBE_STORAGE,
        "}\n","  gl_ClipDistance[0]=(u_restore_probe==1 && visible==0u) ? -1.0 : 1.0;\n}\n");
    char *fragment=shader_variant(fs,
        "#extension GL_ARB_shader_storage_buffer_object : require\n#define main restore_texture\n",
        "}\n","}\n#undef main\n" TEMP_PROBE_STORAGE
        "void main(){\n"
        "  if(u_restore_probe==2){\n"
        "    float depth=texelFetch(u_scene_depth,ivec2(gl_FragCoord.xy),0).r;\n"
        /* Admit depth ties with a margin of more than 16 D24 steps. */
        "    if(gl_FragCoord.z<=depth+0.000001) atomicOr(visible,1u);\n"
        "    discard;\n"
        "  }\n"
        "  restore_texture();\n}\n");
#undef TEMP_PROBE_STORAGE
    GLuint texture=0;
    if(guarded && fragment){
        p_glGenBuffers(1,&s_temp_probe.buffer);
        if(s_temp_probe.buffer && temporal_probe_reset()){
            GLuint vertex=compile_shader(PSXGL_VERTEX_SHADER,guarded,"restore probe");
            texture=link_fragment(vertex,fragment,1,"restore probe");
            if(vertex)p_glDeleteShader(vertex);
            if(texture)s_temp_probe.enabled=p_glGetUniformLocation(texture,"u_restore_probe");
        }
    }
    free(fragment);free(guarded);
    if(!texture || s_temp_probe.enabled<0){
        if(texture)p_glDeleteProgram(texture);
        if(s_temp_probe.buffer)p_glDeleteBuffers(1,&s_temp_probe.buffer);
        memset(&s_temp_probe,0,sizeof(s_temp_probe));
        return 0;
    }
    return texture;
}

/* A query from two phases ago usually has a result. Only this phase's query gates the draw. */
enum {
    TEMP_RESTORE_QUERIES = 2, TEMP_RESTORE_BYTES = 1024 * 1024,
    TEMP_FEEDBACK_BUFFER = 0x8C8E, TEMP_RASTERIZER_DISCARD = 0x8C89
};
typedef struct {
    GLuint program, output, source, positions, vao, queries[TEMP_RESTORE_QUERIES];
    GLint layout;
    unsigned next, filled;
    int enabled, filter;
    FeedbackVaryings capture;
    void (APIENTRY *begin)(GLenum);
    void (APIENTRY *end)(void);
    void (APIENTRY *bind)(GLenum, GLuint, GLuint);
    void (APIENTRY *barrier)(GLbitfield);
    void (APIENTRY *clear)(GLenum, GLenum, ptrdiff_t, ptrdiff_t, GLenum, GLenum, const void *);
} TemporalRestoreFaces;
static TemporalRestoreFaces s_restore_faces;

static void temporal_restore_faces_init(void) {
    TemporalRestoreFaces *faces = &s_restore_faces;
    const uint32_t word = 1;
    /* The presenter requests GL 3.3 even on drivers with buffer storage and early fragment tests. */
    if (!*(const uint8_t *)&word || !p_glGetQueryObjectiv ||
        !SDL_GL_ExtensionSupported("GL_ARB_shader_storage_buffer_object") ||
        !SDL_GL_ExtensionSupported("GL_ARB_shader_image_load_store") ||
        !SDL_GL_ExtensionSupported("GL_ARB_clear_buffer_object") ||
        !SDL_GL_ExtensionSupported("GL_ARB_shading_language_420pack") ||
        !wide_transfer_succeeded()) return;
    faces->bind = (void *)SDL_GL_GetProcAddress("glBindBufferBase");
    faces->barrier = (void *)SDL_GL_GetProcAddress("glMemoryBarrier");
    faces->clear = (void *)SDL_GL_GetProcAddress("glClearBufferSubData");
    faces->capture = (FeedbackVaryings)SDL_GL_GetProcAddress("glTransformFeedbackVaryings");
    faces->begin = (void *)SDL_GL_GetProcAddress("glBeginTransformFeedback");
    faces->end = (void *)SDL_GL_GetProcAddress("glEndTransformFeedback");
    if (!faces->bind || !faces->barrier || !faces->clear || !faces->capture || !faces->begin || !faces->end) return;

    /* The triplet stays at the same offset in its batch. Unseen faces degenerate to (0,0,0). */
    faces->program = build_program(
        "#version 330\nlayout(location=0) in vec4 clip;\nvoid main(){gl_Position=clip;}\n",
        "#version 330\n"
        "#extension GL_ARB_shader_storage_buffer_object : require\n"
        "#extension GL_ARB_shader_image_load_store : require\n"
        "#extension GL_ARB_shading_language_420pack : require\n"
        "layout(early_fragment_tests) in;\n"
        "layout(std430,binding=1) readonly buffer Original { uint input_indices[]; };\n"
        "layout(std430,binding=2) buffer Selected { uint indices[]; };\n"
        "uniform ivec4 u_indices;\n"
        "uint original(uint i){\n"
        "  uint base=uint(u_indices.x);\n"
        "  if(u_indices.y==4) return input_indices[base+i];\n"
        "  return (input_indices[base+(i>>1u)] >> ((i&1u)*16u))&65535u;\n"
        "}\n"
        "void main(){\n"
        "  uint face=uint(gl_PrimitiveID);\n"
        "  if(atomicOr(indices[uint(u_indices.z)+face],1u)==0u){\n"
        "    for(uint j=3u*face;j<3u*face+3u;++j) indices[j]=original(j);\n"
        "  }\n"
        "}\n");
    if (!faces->program) return;
    faces->layout = p_glGetUniformLocation(faces->program, "u_indices");
    p_glGenQueries(TEMP_RESTORE_QUERIES, faces->queries);
    p_glGenBuffers(1, &faces->output);
    p_glGenBuffers(1, &faces->positions);
    p_glGenVertexArrays(1, &faces->vao);
    if (!wide_transfer_succeeded() || faces->layout < 0 || !faces->output || !faces->positions || !faces->vao) return;
    for (int i = 0; i < TEMP_RESTORE_QUERIES; ++i)
        if (!faces->queries[i]) return;
    p_glBindBuffer(TEMP_STORAGE_BUFFER, faces->output);
    if (!wide_transfer_succeeded()) return;
    p_glBufferData(TEMP_STORAGE_BUFFER, TEMP_RESTORE_BYTES, NULL, PSXGL_STREAM_DRAW);
    p_glBindBuffer(TEMP_STORAGE_BUFFER, 0);
    p_glBindVertexArray(faces->vao);
    p_glBindBuffer(PSXGL_ARRAY_BUFFER, faces->positions);
    if (!wide_transfer_succeeded()) {
        p_glBindVertexArray(0);
        p_glBindBuffer(PSXGL_ARRAY_BUFFER, 0);
        return;
    }
    /* Each four-word selection entry corresponds to three four-component clip positions. */
    p_glBufferData(PSXGL_ARRAY_BUFFER, 3 * TEMP_RESTORE_BYTES, NULL, 0x88E2 /* GL_STREAM_COPY */);
    p_glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    p_glEnableVertexAttribArray(0);
    p_glBindVertexArray(0);
    p_glBindBuffer(PSXGL_ARRAY_BUFFER, 0);
    faces->enabled = wide_transfer_succeeded();
}

static GLuint temporal_restore_query(GLuint fallback) {
    TemporalRestoreFaces *faces = &s_restore_faces;
    faces->filter = 0;
    if (!faces->enabled || !s_temp_compact ||
        s_temp_under_indices.index_count > TEMP_RESTORE_BYTES / (4 * sizeof(GLuint)) * 3) return fallback;
    const GLuint query = faces->queries[faces->next];
    faces->next = (faces->next + 1) % TEMP_RESTORE_QUERIES;
    if (faces->filled < TEMP_RESTORE_QUERIES) {
        ++faces->filled;
    } else {
        GLint ready = 0, hit = 0;
        p_glGetQueryObjectiv(query, GL_QUERY_RESULT_AVAILABLE, &ready);
        if (ready) p_glGetQueryObjectiv(query, GL_QUERY_RESULT, &hit);
        if (!wide_transfer_succeeded()) {
            faces->enabled = 0;
            return fallback;
        }
        faces->filter = ready && hit;
    }
    return query;
}

/* Use the exact linked vertex shader of the upcoming draw. Marking gl_Position invariant changes its rounding. */
static void temporal_restore_positions(const TemporalScene *scene, const CameraIndexBuffer *indices, float pass) {
    TemporalRestoreFaces *faces = &s_restore_faces;
    const int count = (int)indices->index_count;
    p_glUseProgram(s_temp_tex_prog);
    p_glUniform4f(s_temp_uniforms[1].options, 0, 0, scene->tint, pass);
    p_glBindVertexArray(s_temp_departed_stream.draw_vao);
    glEnable(TEMP_RASTERIZER_DISCARD);
    faces->begin(GL_TRIANGLES);
    camera_draw_elements(indices, GL_TRIANGLES, 0, count);
    faces->end();
    glDisable(TEMP_RASTERIZER_DISCARD);
    p_glUniform4f(s_temp_uniforms[1].options, 0, 0, scene->tint, 0);
    p_glUseProgram(faces->program);
    p_glBindVertexArray(faces->vao);
    glDrawArrays(GL_TRIANGLES, 0, count);
}

static int temporal_restore_faces_begin(const TemporalScene *scene) {
    TemporalRestoreFaces *faces = &s_restore_faces;
    if (!faces->filter || s_wide_context_lost) return 0;
    const CameraIndexBuffer *indices = &s_temp_under_indices;
    const size_t count = indices->index_count;
    if (!count || count % 3 || indices->index_offset % 4 || (indices->index_size != 2 && indices->index_size != 4)) return 0;
    const TemporalIndexStream *stream = &s_temp_departed_stream;
    GLuint source = s_temp_under_camera_vbo;
    if (stream->used && stream->draw_vao == stream->slices[stream->used-1].vao) {
        source = stream->slices[stream->used-1].vbo;
        if (indices->index_offset + ((count * indices->index_size + 3) & ~(size_t)3) > stream->capacity) return 0;
    } else if (stream->draw_vao != s_temp_under_camera_vao) return 0;
    if (!source) return 0;

    faces->bind(TEMP_STORAGE_BUFFER, 1, source);
    faces->bind(TEMP_STORAGE_BUFFER, 2, faces->output);
    faces->bind(TEMP_FEEDBACK_BUFFER, 0, faces->positions);
    const GLuint zero = 0;
    if (wide_transfer_succeeded()) {
        faces->clear(TEMP_STORAGE_BUFFER, 0x8236 /* GL_R32UI */, 0, (ptrdiff_t)((count+count/3)*sizeof(GLuint)),
                     0x8D94 /* GL_RED_INTEGER */, GL_UNSIGNED_INT, &zero);
        p_glUseProgram(faces->program);
        p_glUniform4i(faces->layout, (int)(indices->index_offset / 4), (int)indices->index_size, (int)count, 0);
        /* A first tag needs window depth above 0.999995. Widen the test and cover both vertex clip rules. */
        glDepthRange(0.99996, 0.99996);
        glDepthFunc(GL_LEQUAL);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        if (wide_transfer_succeeded()) {
            temporal_restore_positions(scene, indices, -1.0f);
            faces->barrier(TEMP_STORAGE_BARRIER);
            temporal_restore_positions(scene, indices, DEPTH_RESTORE_PASS);
            faces->barrier(TEMP_STORAGE_BARRIER | TEMP_ELEMENT_BARRIER | TEMP_BUFFER_UPDATE_BARRIER);
            p_glBindVertexArray(stream->draw_vao);
            if (wide_transfer_succeeded()) {
                p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER, faces->output);
                if (wide_transfer_succeeded()) faces->source = source;
                else p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER, source);
            }
        }
        glDepthRange(0, 1);
        glDepthFunc(GL_ALWAYS);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        p_glUseProgram(s_temp_tex_prog);
    }
    faces->bind(TEMP_FEEDBACK_BUFFER, 0, 0);
    faces->bind(TEMP_STORAGE_BUFFER, 1, 0);
    faces->bind(TEMP_STORAGE_BUFFER, 2, 0);
    if (!faces->source) faces->enabled = 0;
    return faces->source != 0;
}

static void temporal_restore_draw(const CameraIndexDraw *draw, int first, int count) {
    if (s_restore_faces.source && draw && draw->buffer == &s_temp_under_indices) {
        const size_t offset = (draw->first_index + (size_t)first) * sizeof(GLuint);
        glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, (const void *)offset);
    } else camera_draw_arrays(draw, GL_TRIANGLES, first, count);
}

static void temporal_restore_faces_end(void) {
    if (!s_restore_faces.source) return;
    p_glBindVertexArray(s_temp_departed_stream.draw_vao);
    p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER, s_restore_faces.source);
    s_restore_faces.source = 0;
}

/* The untextured query must use the very same vertex executable as the depth tag. */
static GLuint temporal_visibility_init(const char *vs,const char *fs,int automatic) {
    const char *opt=getenv("PSX_GL_RESTORE_PROBE");
    if (automatic ? opt!=NULL : (!opt || strcmp(opt,"2")!=0)) return 0;
    if (!s_camera_index_enabled || !p_glGenQueries || !p_glDeleteQueries ||
        !p_glBeginQuery || !p_glEndQuery || !wide_transfer_ready()) return 0;
    void (APIENTRY *get_query)(GLenum,GLenum,GLint *)=(void *)SDL_GL_GetProcAddress("glGetQueryiv");
    s_temp_visibility.begin=(void *)SDL_GL_GetProcAddress("glBeginConditionalRender");
    s_temp_visibility.end=(void *)SDL_GL_GetProcAddress("glEndConditionalRender");
    if (!get_query || !s_temp_visibility.begin || !s_temp_visibility.end) return 0;
    GLint bits=0;
    get_query(TEMP_ANY_SAMPLES,TEMP_QUERY_BITS,&bits);
    if (!wide_transfer_succeeded() || bits<1) return 0;
    char *fragment=shader_variant(fs,"#define main full_color\n","}\n",
        "}\n#undef main\nuniform int u_restore_tiles;\nvoid main(){\n"
        "  if(u_semipass==5){\n"
        "#ifdef GL_ARB_sample_shading\n"
        "    gl_SampleMask[0]=-1;\n"
        "#endif\n"
        "    frag=vec4(0.0);blend_factor=vec4(0.0);return;\n"
        "  }\n"
        "  if(u_restore_tiles!=0 && texelFetch(u_scene_depth,ivec2(gl_FragCoord.xy)/4,0).r<0.5) discard;\n"
        "  full_color();\n}\n");
    if (!fragment) return 0;
    GLuint program=0;
    if (automatic) {
        temporal_restore_faces_init();
        if (s_restore_faces.enabled) {
            GLuint vertex=compile_shader(PSXGL_VERTEX_SHADER,vs,"temporal visibility");
            program=link_fragment_output(vertex,fragment,1,"temporal visibility",s_restore_faces.capture);
            if (vertex) p_glDeleteShader(vertex);
            GLint outputs=0;
            if (program) p_glGetProgramiv(program,0x8C83 /* GL_TRANSFORM_FEEDBACK_VARYINGS */,&outputs);
            s_restore_faces.enabled=wide_transfer_succeeded() && outputs==1;
        }
    }
    if (!program) program=build_program_ex(vs,fragment,1,"temporal visibility");
    free(fragment);
    if (!program) return 0;
    p_glGenQueries(1,&s_temp_visibility.id);
    /* Validate the complete query/conditional pair once, before accepting it for real draws. */
    if (s_temp_visibility.id) {
        p_glBeginQuery(TEMP_ANY_SAMPLES,s_temp_visibility.id);
        p_glEndQuery(TEMP_ANY_SAMPLES);
        s_temp_visibility.begin(s_temp_visibility.id,TEMP_QUERY_WAIT);
        s_temp_visibility.end();
    }
    if (!wide_transfer_succeeded() || !s_temp_visibility.id) {
        if (s_temp_visibility.id) p_glDeleteQueries(1,&s_temp_visibility.id);
        s_temp_visibility.id=0;
        p_glDeleteProgram(program);
        return 0;
    }
    s_temp_visibility.program=program;
    s_temp_visibility.automatic=automatic;
    if (automatic) {
        s_restore_tiles.enabled=p_glGetUniformLocation(program,"u_restore_tiles");
        /* A tag at NDC 0.99999 needs depth above 0.999995. Include ties and extra D24 steps. */
        if (s_restore_tiles.enabled>=0) s_restore_tiles.program=build_program(DDGI_VS,
            "#version 330\nuniform sampler2D scene;\nout vec4 mask;\n"
            "void main(){\n"
            "  ivec2 base=ivec2(gl_FragCoord.xy)*4;\n"
            "  float farthest=0.0;\n"
            "  for(int y=0;y<4;y++) for(int x=0;x<4;x++)\n"
            "    farthest=max(farthest,texelFetch(scene,base+ivec2(x,y),0).r);\n"
            "  mask=vec4(farthest>=0.99999 ? 1.0 : 0.0);\n}\n");
    }
    return program;
}

static void temporal_texture_uniforms(void) {
    memset(&s_temp_uniforms[1],0,sizeof s_temp_uniforms[1]);
    temporal_uniforms_init(s_temp_tex_prog,&s_temp_uniforms[1]);
#ifdef PSX_HAS_GAME_HOST
    s_cloud_tiles_between = cloud_uniform_locations(s_temp_tex_prog);
#endif
    s_temp_uPull=p_glGetUniformLocation(s_temp_tex_prog,"u_pull");
    s_temp_uHold=p_glGetUniformLocation(s_temp_tex_prog,"u_hold");
    s_temp_uWaterTick=p_glGetUniformLocation(s_temp_tex_prog,"u_factory_water_tick");
    s_temp_uBlastBefore=p_glGetUniformLocation(s_temp_tex_prog,"u_blast_before");
}

static void temporal_material_programs(const char *vs,const char *fs) {
    const char *enabled=getenv("PSX_GL_TEMPORAL_SPECIALIZE");
    if ((enabled && *enabled=='0') || s_temp_probe.buffer || s_temp_visibility.id) return;
    char *nearest=shader_variant(fs,"#define PSX_NEAREST_ONLY\n","","");
    if (!nearest) return;
    s_temp_nearest_prog=temporal_visibility_init(vs,nearest,1);
    if (!s_temp_nearest_prog)
        s_temp_nearest_prog=build_program_ex(vs,nearest,1,"nearest temporal texture");
    free(nearest);
    if (!s_temp_nearest_prog) return;
    s_temp_world_depth_prog=build_world_coverage_program(vs);
    if (s_temp_world_depth_prog) temporal_uniforms_init(s_temp_world_depth_prog,&s_temp_world_depth_uniforms);
    s_temp_sprite_prog=build_nearest_sprite_program(vs,fs);
    if (s_temp_sprite_prog) {
        temporal_uniforms_init(s_temp_sprite_prog,&s_temp_sprite_uniforms);
        s_temp_sprite_blast=p_glGetUniformLocation(s_temp_sprite_prog,"u_blast_before");
    }
    const int early=SDL_GL_ExtensionSupported("GL_ARB_shader_image_load_store");
    for (int depth=0;depth<TEMP_WORLD_MIXED;++depth) {
        char options[192];
        snprintf(options,sizeof options,"%s#define PSX_NEAREST_ONLY\n#define PSX_WORLD_TEX_DEPTH %d\n",
                 early?"#extension GL_ARB_shader_image_load_store : require\n#define PSX_WORLD_EARLY_TESTS\n":"",depth);
        char *plain=shader_variant(fs,options,"","");
        if (!plain) continue;
        TemporalWorldProgram *world=&s_temp_world[depth];
        world->program=build_program_ex(vs,plain,1,"temporal world colour");
        free(plain);
        if (!world->program) continue;
        temporal_uniforms_init(world->program,&world->uniforms);
        world->pull=p_glGetUniformLocation(world->program,"u_pull");
    }
}

static int temporal_nearest_scene(const TemporalScene *scene) {
    for (int i=0;i<scene->nc;++i)
        if (scene->commands[i].textured && (scene->commands[i].filter&31)) return 0;
    return 1;
}

static void temporal_select_texture(const TemporalScene *scene) {
    /* A setting may change between snapshots. Departed commands keep their original filter. */
    const int nearest=s_temp_nearest_prog && s_temp_samples<2 && !s_uv_view && !s_zbuffer_oracle && !s_mesh_view &&
        temporal_nearest_scene(scene) && (!s_temp_prev.active || temporal_nearest_scene(&s_temp_prev));
    const GLuint program=nearest?s_temp_nearest_prog:s_temp_general_prog;
    if (program!=s_temp_tex_prog) {
        s_temp_tex_prog=program;
        temporal_texture_uniforms();
    }
    for (int depth=0;depth<TEMP_WORLD_MIXED;++depth) s_temp_world[depth].uniforms.sky_scene=NULL;
}

static void temporal_underlay_start(void);

/* Some drivers specialize at first draw, even after a successful link. Use a private target
 * and the real vertex layout before publishing the new presenter context to the game. */
static void temporal_warm_programs(void) {
    if (!s_temp_marked || !s_temp_vbo || !s_temp_vao[0] || !s_temp_vao[1] || !wide_transfer_ready()) return;
    GLint viewport[4]={0},unit=PSXGL_TEXTURE0,texture=0;
    if (s_temp_nearest_prog) {
        TemporalUniforms nearest={0};
        temporal_uniforms_init(s_temp_nearest_prog,&nearest);
        p_glUseProgram(0);
    }
    glGetIntegerv(GL_VIEWPORT,viewport);
    glGetIntegerv(DDGI_GL_ACTIVE_TEXTURE,&unit);
    p_glActiveTexture(PSXGL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);
    GLuint fbo=0,color=make_tex(GL_RGBA8,4,4,GL_RGBA,GL_UNSIGNED_BYTE);
    GLuint depth=depth_stencil_texture(4,4);
    GLuint vram=make_tex(PSXGL_R16UI,4,4,PSXGL_RED_INTEGER,GL_UNSIGNED_SHORT);
    if (color && depth && vram && make_fbo_depth_texture(&fbo,color,depth) && wide_transfer_succeeded()) {
        float vertices[3*TEXV]={0};
        for (int i=0;i<3;++i) {
            float *corner=vertices+i*TEXV;
            corner[0]=corner[1]=corner[18]=1.f;
            corner[19]=2.f;
        }
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER,fbo);
        glViewport(0,0,4,4);
        p_glBindVertexArray(s_temp_vao[1]);
        p_glBindBuffer(PSXGL_ARRAY_BUFFER,s_temp_vbo);
        p_glBufferData(PSXGL_ARRAY_BUFFER,sizeof vertices,vertices,PSXGL_STREAM_DRAW);
        if (wide_transfer_succeeded()) {
            const GLuint programs[]={s_temp_restore_prog,s_temp_nearest_prog,s_temp_clear_prog,
                s_temp_world[0].program,s_temp_world[1].program,s_temp_world[2].program,s_temp_world[3].program,
                s_temp_sprite_prog,s_temp_geo_prog,s_temp_solid_prog,s_temp_world_depth_prog};
            glEnable(GL_DEPTH_TEST);
            glEnable(GL_STENCIL_TEST);
            glStencilMask(2);
            glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
            glDepthFunc(GL_ALWAYS);
            glStencilFunc(GL_EQUAL,2,2);
            for (size_t pass=0;pass<sizeof programs/sizeof programs[0];++pass) {
                if (pass==1) {
                    glDepthMask(GL_FALSE);
                    glStencilFunc(GL_ALWAYS,2,2);
                    glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);
                } else if (pass==2) {
                    glDisable(GL_STENCIL_TEST);
                    glDepthFunc(GL_LESS);
                    glDepthMask(GL_TRUE);
                } else if (pass==3) {
                    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
                    glDepthMask(GL_FALSE);
                    glDepthFunc(GL_LEQUAL);
                    dual_source_blend(0);
                }
                if (!programs[pass]) continue;
                if (programs[pass]==s_temp_solid_prog || programs[pass]==s_temp_world_depth_prog) {
                    p_glBindVertexArray(s_temp_vao[1]);
                    glDisable(GL_BLEND);
                    glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
                    glDepthMask(GL_TRUE);
                }
                if (programs[pass]==s_temp_geo_prog) p_glBindVertexArray(s_temp_vao[0]);
                p_glUseProgram(programs[pass]);
                p_glUniform1f(p_glGetUniformLocation(programs[pass],"u_xhalf"),160.f);
                glDrawArrays(GL_TRIANGLES,0,3);
            }
            glFlush();
            glDisable(GL_STENCIL_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND);
            glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
            glStencilMask(~0u); glStencilFunc(GL_ALWAYS,0,~0u); glStencilOp(GL_KEEP,GL_KEEP,GL_KEEP);
            glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);
            p_glBlendFuncSeparate(GL_ONE,GL_ZERO,GL_ONE,GL_ZERO);
            p_glUseProgram(0);
        }
        p_glBindVertexArray(0);
        p_glBindBuffer(PSXGL_ARRAY_BUFFER,0);
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER,0);
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);
    }
    glBindTexture(GL_TEXTURE_2D,(GLuint)texture);
    p_glActiveTexture((GLenum)unit);
    delete_scale_target(&fbo,&color,NULL);
    if (depth) glDeleteTextures(1,&depth);
    if (vram) glDeleteTextures(1,&vram);
    (void)wide_transfer_ready();
}

static int temporal_worker_init(void) {
    const char *compact=getenv("PSX_GL_TEMPORAL_COMPACT_FBO");
    s_temp_compact=!compact || compact[0]!='0';
    const char *verify=getenv("PSX_GL_TEMPORAL_VERIFY");
    char *geo_vs=temporal_ordered_shader(GEO_VS,4), *tex_vs=temporal_ordered_shader(TEX_VS,12);
    s_temp_verify_left=verify && verify[0]=='1' ? 3 : 0;
    s_temp_geo_prog=geo_vs ? build_program(geo_vs,GEO_FS) : 0;
    {   /* As the frame loop's programs: what a fragment is goes into the alpha for the shading to tell sprites and blends by. */
        char *marked_vs=tex_vs ? shader_variant(tex_vs,"flat out float v_bill; noperspective out float v_deep; uniform float u_pull; uniform float u_hold; flat out vec3 v_ground; noperspective out float v_texel;\n","camera_order(a_order,view_den), 1.0); gl_Position *= view_weight; }\n",
            "u_visual_options.w < -3.5 ? 0.99999925 : u_visual_options.w < -2.5 || u_visual_options.w >= 1.0 ? 0.99999 : ((u_visual_options.w > 0.0 || u_visual_options.w < -1.5) ? 0.9999995 "
            ": (u_pull > 0.0 && a_order > -0.99999 && a_order < 0.99999) ? "
            "max(1.0 - (1.0 - camera_order(a_order,view_den))*(1.0 + u_pull), -1.0) : camera_order(a_order,view_den)), 1.0);\n"
            "  float view_order=camera_order(a_order,view_den); gl_Position *= view_weight;\n"
            "  bool grown = a_visual_flags > 5.5;\n"
            "  if (u_visual_options.w == 0.0 ? grown : u_visual_options.w >= 1.0 ? (grown || !(a_visual_flags > 1.5 && a_order > -0.9999 && a_order < 0.9999))\n"
            "      : (u_visual_options.w > 0.0 && !grown)) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
            "  v_deep = (a_order > -0.9999 && a_order < 0.9999) ? 1.0 : -1000.0;\n"
            "  v_fade = (a_visual_flags > 1.5 && a_order > -0.9999 && a_order < 0.9999) ? vec2((1.0 - view_order)/32.0, a_visual_pos.x) : vec2(-1.0, 0.0);\n"
            "  if(u_view_lens.w>0.5 && v_fade.x>0.0 && q>0.0 && !close){float z=32.0/(1.0-a_order);v_source_range=vec2((source_x-u_view_source.x)*z/u_view_source.z,z);v_source_range_valid=1;}\n"
            "  if (close) { v_deep = 1.0; v_fade = vec2(-1.0, 0.0);\n"
            "    if (u_visual_options.w <= 0.0) {\n"
                                  "      if (u_visual_options.w > -1.5) gl_Position.z = 1.0 - 32.0*(1.0 + u_pull)/hw;\n"
                                  "      gl_Position *= hw;\n"
                                  "    } else gl_Position = vec4(2.0, 2.0, 2.0, 1.0); }\n"
            "  v_bill = a_visual_flags < -0.5 && a_visual_flags > -1.5 ? 0.75 : (a_visual_flags < 1.5 && a_order > -0.9999 && a_order < 0.9999) ? 2.0 : 1.0;\n"
            "  if (u_hold > 0.0) gl_Position.z = (a_order > -0.9999 && a_order < 0.9999)\n"
            "    ? max(1.0 - (1.0 - view_order)/(1.0 - u_hold), -1.0)*gl_Position.w : -gl_Position.w;\n"
            PSX_SHOCK_RECEIVER "  v_ground = a_ground; v_texel = (a_order > -0.9999 && a_order < 0.9999) ? (1.0 - view_order)/32.0 : 0.0; }\n") : NULL;
        char *marked_fs=marked_vs ? sprite_marking_shader(TEX_FS) : NULL;
        s_temp_tex_prog=marked_fs ? temporal_probe_init(marked_vs,marked_fs) : 0;
        if (!s_temp_tex_prog && marked_fs) s_temp_tex_prog=temporal_visibility_init(marked_vs,marked_fs,0);
        if(!s_temp_tex_prog)s_temp_tex_prog=tex_vs ? build_program_ex(marked_fs ? marked_vs : tex_vs,marked_fs ? marked_fs : TEX_FS,1,"temporal texture") : 0;
        s_temp_general_prog=s_temp_tex_prog;
        s_temp_marked=marked_fs!=NULL;
        s_temp_clear_prog=0;
        if (marked_vs && marked_fs) {
            if (s_temp_general_prog) temporal_material_programs(marked_vs,marked_fs);
            if (!s_temp_probe.buffer) {
                char *restore=shader_variant(TEX_FS,"#define PSX_RESTORE_WRITE 1\n","}\n",
                                             "  frag=vec4(0.0); blend_factor=vec4(0.0);\n}\n");
                s_temp_restore_prog=restore ? build_program_ex(marked_vs,restore,1,"restore write") : 0;
                free(restore);
                if (s_temp_restore_prog) temporal_uniforms_init(s_temp_restore_prog,&s_temp_restore_uniforms);
            }
            s_temp_clear_prog=build_depth_program(marked_vs,s_depth_coverage_enabled);
            if (s_temp_clear_prog) temporal_uniforms_init(s_temp_clear_prog,&s_temp_clear_uniforms);
            if (s_temp_clear_prog && s_temp_clear_uniforms.opaque_depth>=0 && s_depth_coverage_enabled && !s_temp_probe.buffer) {
                s_temp_solid_prog=build_solid_depth_program(marked_vs);
                if (s_temp_solid_prog) temporal_uniforms_init(s_temp_solid_prog,&s_temp_solid_uniforms);
            }
        }
        free(marked_vs); free(marked_fs);
    }
    free(geo_vs); free(tex_vs);
    s_temp_present_prog=build_program(PRESENT_VS,PRESENT_UI_FS);
    if (!s_temp_geo_prog || !s_temp_tex_prog || !s_temp_present_prog) return 0;
    p_glUseProgram(s_temp_present_prog);
    p_glUniform1i(p_glGetUniformLocation(s_temp_present_prog, "u_tex"), 0);
    s_temp_present_uv_rect = p_glGetUniformLocation(s_temp_present_prog, "u_uv_rect");
    temporal_uniforms_init(s_temp_geo_prog,&s_temp_uniforms[0]);
    temporal_texture_uniforms();
#ifdef PSX_HAS_GAME_HOST
    night_prepare_programs(&s_night_between,0);
#endif
    p_glGenBuffers(1,&s_temp_vbo);
    p_glGenVertexArrays(2,s_temp_vao);
    p_glGenBuffers(1,&s_temp_under_vbo);
    p_glGenVertexArrays(2,s_temp_under_vao);
    const int sizes[15]={2,2,4,2,2,1,1,4,1,1,2,1,1,3,1};
    const int offsets[15]={0,2,4,8,10,12,13,14,18,19,20,22,23,24,27};
    const int layouts=s_temp_under_vbo && s_temp_under_vao[0] && s_temp_under_vao[1] ? 4 : 2;
    for (int layout=0;layout<layouts;++layout) {
        const int t=layout&1;
        p_glBindVertexArray(layout>=2 ? s_temp_under_vao[t] : s_temp_vao[t]);
        p_glBindBuffer(PSXGL_ARRAY_BUFFER,layout>=2 ? s_temp_under_vbo : s_temp_vbo);
        if (layout==1 && s_world_depth_indices) p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER,s_world_depth_indices);
        for (int a=0;a<(t?15:5);++a) {
            const int gs[5]={2,4,1,2,1}, go[5]={0,2,6,7,9};
            p_glVertexAttribPointer(a,t?sizes[a]:gs[a],GL_FLOAT,GL_FALSE,
                TEXV*sizeof(float),(void *)(size_t)((t?offsets[a]:go[a])*sizeof(float)));
            p_glEnableVertexAttribArray(a);
        }
        if (t) {
            p_glVertexAttribPointer(15, 2, GL_FLOAT, GL_FALSE, TEXV * sizeof(float), (void *)(28 * sizeof(float)));
            p_glEnableVertexAttribArray(15);
        }
    }
    temporal_scene_layouts();
    s_temp_camera_vao=s_temp_camera_vbo=0;
    s_temp_static_camera_vao=s_temp_static_camera_vbo=0;
    s_temp_under_camera_vao=s_temp_under_camera_vbo=0;
    if(s_camera_index_enabled && wide_transfer_ready()){
        p_glGenVertexArrays(1,&s_temp_camera_vao);
        p_glGenBuffers(1,&s_temp_camera_vbo);
        if(s_temp_camera_vao && s_temp_camera_vbo){
            bind_tex_vertices(s_temp_camera_vao,s_temp_camera_vbo);
            p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER,s_temp_camera_vbo);
        }
        if(!wide_transfer_succeeded() || !s_temp_camera_vao || !s_temp_camera_vbo){
            if(s_temp_camera_vao)p_glDeleteVertexArrays(1,&s_temp_camera_vao);
            if(s_temp_camera_vbo)p_glDeleteBuffers(1,&s_temp_camera_vbo);
            s_temp_camera_vao=s_temp_camera_vbo=0;
        }
        if(s_temp_camera_vao){
            p_glGenVertexArrays(1,&s_temp_static_camera_vao);
            p_glGenBuffers(1,&s_temp_static_camera_vbo);
            if(s_temp_static_camera_vao && s_temp_static_camera_vbo){
                bind_tex_vertices(s_temp_static_camera_vao,s_temp_static_camera_vbo);
                p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER,s_temp_static_camera_vbo);
            }
            if(!wide_transfer_succeeded() || !s_temp_static_camera_vao || !s_temp_static_camera_vbo){
                if(s_temp_static_camera_vao)p_glDeleteVertexArrays(1,&s_temp_static_camera_vao);
                if(s_temp_static_camera_vbo)p_glDeleteBuffers(1,&s_temp_static_camera_vbo);
                s_temp_static_camera_vao=s_temp_static_camera_vbo=0;
            }
        }
    }
    if(s_temp_camera_vao && wide_transfer_ready()){
        p_glGenVertexArrays(1,&s_temp_under_camera_vao);
        p_glGenBuffers(1,&s_temp_under_camera_vbo);
        if(s_temp_under_camera_vao && s_temp_under_camera_vbo){
            bind_tex_vertices(s_temp_under_camera_vao,s_temp_under_camera_vbo);
            p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER,s_temp_under_camera_vbo);
        }
        if(!wide_transfer_succeeded() || !s_temp_under_camera_vao || !s_temp_under_camera_vbo){
            if(s_temp_under_camera_vao)p_glDeleteVertexArrays(1,&s_temp_under_camera_vao);
            if(s_temp_under_camera_vbo)p_glDeleteBuffers(1,&s_temp_under_camera_vbo);
            s_temp_under_camera_vao=s_temp_under_camera_vbo=0;
        }
    }
    if (s_temp_camera_vao) temporal_index_stream_open(&s_temp_current_stream,4*1024*1024);
    if (s_temp_under_camera_vao) temporal_index_stream_open(&s_temp_departed_stream,2*1024*1024);
    p_glBindVertexArray(0); p_glUseProgram(0);
    temporal_warm_programs();
    temporal_underlay_start();
    return 1;
}

static void temporal_multisample_release(TemporalMultisample *target) {
    if (target->fbo) p_glDeleteFramebuffers(1,&target->fbo);
    if (target->color) glDeleteTextures(1,&target->color);
    if (target->color_storage) p_glDeleteRenderbuffers(1,&target->color_storage);
    if (target->depth) glDeleteTextures(1,&target->depth);
    if (target->depth_storage) p_glDeleteRenderbuffers(1,&target->depth_storage);
    memset(target,0,sizeof(*target));
}
static int temporal_multisample_target(int width,int height,int scale,int samples) {
    if(!wide_transfer_ready())return 0;
    TemporalMultisample target={0};
    const int rows=s_temp_compact?s_temp_rows:height*scale;
    p_glGenFramebuffers(1,&target.fbo);
    if (!target.fbo) return 0;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,target.fbo);
    ms_color_attach(&target.color,&target.color_storage,samples,width*scale,rows);
    ms_depth_attach(&target.depth,&target.depth_storage,samples,width*scale,rows);
    const int complete=(target.depth || target.depth_storage) &&
        p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER)==PSXGL_FRAMEBUFFER_COMPLETE;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,0);
    const int clean=wide_transfer_succeeded();
    if (!complete || !clean) {
        temporal_multisample_release(&target);
        return 0;
    }
    temporal_multisample_release(&s_temp_ms);
    target.height=s_temp_compact?(rows-(rows<VRAM_H*scale?1:0))/scale:height;
    s_temp_ms=target;
    return 1;
}
static int temporal_ms_ready(int height) {
    return s_temp_ms.fbo && s_temp_ms.height>=height;
}
static int temporal_target(int width,int height,int scale,const PsxTemporalTargetLayout *layout) {
    const int samples=s_msaa;
    const int rows=layout->storage_rows;
    if (!s_temp_fbo || s_temp_width!=width || s_temp_scale!=scale || s_temp_samples!=samples || s_temp_rows!=rows) {
        s_temp_partial_base.valid=0;
        const uint64_t now=SDL_GetPerformanceCounter();
        const TemporalTargetRetry *retry=&s_temp_target_retry;
        if(retry->width==width && retry->rows==rows && retry->scale==scale && retry->samples==samples && now<retry->until)
            return 0;
        if(!wide_transfer_ready())return 0;
        p_glActiveTexture(PSXGL_TEXTURE0);
        GLuint new_fbo=0,new_color=make_tex(GL_RGBA8,layout->width_pixels,rows,GL_RGBA,GL_UNSIGNED_BYTE);
        GLuint new_depth=depth_stencil_texture(layout->width_pixels,rows);
        const int complete=new_color && new_depth && make_fbo_depth_texture(&new_fbo,new_color,new_depth) && new_fbo;
        const int clean=wide_transfer_succeeded();
        if(!complete || !clean){
            delete_scale_target(&new_fbo,&new_color,NULL);
            if(new_depth)glDeleteTextures(1,&new_depth);
            s_temp_target_retry=(TemporalTargetRetry){width,rows,scale,samples,now+SDL_GetPerformanceFrequency()};
            return 0;
        }
        temporal_multisample_release(&s_temp_ms);
        s_temp_failed_ms_rows=0;
        delete_scale_target(&s_temp_fbo,&s_temp_tex,NULL);
        if(s_temp_depth)glDeleteTextures(1,&s_temp_depth);
        s_temp_fbo=new_fbo;s_temp_tex=new_color;s_temp_depth=new_depth;
        s_temp_width=width;s_temp_scale=scale;s_temp_samples=samples;s_temp_rows=rows;
        delete_scale_target(&s_restore_tiles.fbo,&s_restore_tiles.texture,NULL);
        if (s_restore_tiles.program && samples<2 && scale>=4 && !(layout->width_pixels%4) && !(rows%4)) {
            s_restore_tiles.texture=make_tex(GL_RGBA8,layout->width_pixels/4,rows/4,GL_RGBA,GL_UNSIGNED_BYTE);
            const int ready=s_restore_tiles.texture && make_fbo(&s_restore_tiles.fbo,s_restore_tiles.texture,0);
            if (!wide_transfer_succeeded() || !ready || !s_restore_tiles.fbo)
                delete_scale_target(&s_restore_tiles.fbo,&s_restore_tiles.texture,NULL);
        }
        s_temp_target_retry=(TemporalTargetRetry){0};
    }
    const int ms_rows=s_temp_compact?s_temp_rows:height*scale;
    if (samples>=2 && !temporal_ms_ready(height) &&
        (!s_temp_failed_ms_rows || ms_rows<s_temp_failed_ms_rows) &&
        !temporal_multisample_target(width,height,scale,samples)) s_temp_failed_ms_rows=ms_rows;
    return 1;
}
static int temporal_resolve_msaa(int width,int height) {
    if (!wide_transfer_ready()) return 0;
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER,s_temp_ms.fbo);
    p_glBindFramebuffer(PSXGL_DRAW_FRAMEBUFFER,s_temp_fbo);
    glDisable(GL_SCISSOR_TEST);
    p_glBlitFramebuffer(0,0,width,height,0,0,width,height,GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT,GL_NEAREST);
    const int copied=wide_transfer_succeeded();
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_temp_fbo);
    return copied;
}
static int s_temp_filling;  /* a filler is being drawn: it obeys the mask and leaves it as it is */
/* As hold_reads_depth on the frame loop. The colour draw leaves the mask bits alone, which only a mask-checking command
 * of the same scene could tell. */
static int temporal_hold_reads(const TemporalScene *s) {
    if (!s_hold_reads || !p_glTextureBarrier ||
        !(temporal_ms_ready(s->height) ? s_sample_mask_ok && s_temp_ms.depth : s_temp_depth)) return 0;
    for (int i=0;i<s->nc;++i) if (s->commands[i].check) return 0;
    return 1;
}
static void temporal_hold_begin(const TemporalScene *s,const TemporalUniforms *u) {
    static int positions_of=0;
    static float positions[16];
    const int ms=temporal_ms_ready(s->height);
    if (ms && positions_of!=s_temp_samples) {
        for (int k=0;k<8;++k) {
            positions[2*k]=positions[2*k+1]=0.5f;
            if (k<s_temp_samples) p_glGetMultisamplefv(0x8E50 /* GL_SAMPLE_POSITION */,(GLuint)k,&positions[2*k]);
        }
        positions_of=s_temp_samples;
    }
    p_glTextureBarrier();
    p_glActiveTexture(PSXGL_TEXTURE0+(ms ? HOLD_DEPTH_MS_UNIT : HOLD_DEPTH_UNIT));
    glBindTexture(ms ? PSXGL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D,ms ? s_temp_ms.depth : s_temp_depth);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform1i(u->ground_samples,ms ? s_temp_samples : 1);
    p_glUniform1f(u->ground_share,s_sprite_hold_share);
    p_glUniform4f(u->ground_view,s_temp_view_horizon,(float)s->scale,s->focal_y,0.0f);
    if (ms) p_glUniform4fv(u->sample_at,4,positions);
    glDepthFunc(GL_ALWAYS); glDepthMask(GL_FALSE);
}
static void temporal_hold_end(const TemporalUniforms *u) {
    p_glUniform1i(u->ground_samples,0);
    p_glActiveTexture(PSXGL_TEXTURE0+HOLD_DEPTH_UNIT); glBindTexture(GL_TEXTURE_2D,0);
    p_glActiveTexture(PSXGL_TEXTURE0+HOLD_DEPTH_MS_UNIT); glBindTexture(PSXGL_TEXTURE_2D_MULTISAMPLE,0);
    p_glActiveTexture(PSXGL_TEXTURE0);
}
/* Four transient bits in D24S8. Bits 0, 1, 3 and 4 retain their existing meanings. */
enum { TEMP_SUPP_MASK=SUPPLEMENTAL_STENCIL|0xe0, TEMP_SUPP_LAST=15 };
static int s_temp_supp_serial;
static GLint s_temp_supp;
static int s_temp_won;   /* and a held-back command's colours within HELD_BACK_WON_STENCIL */
static int s_temp_write_psx_mask;

static void temporal_mask(int check,int value) {
    const GLint within=s_temp_supp|(s_temp_won ? HELD_BACK_WON_STENCIL : 0);
    const GLuint compare=within ? TEMP_SUPP_MASK|(s_temp_won ? HELD_BACK_WON_STENCIL : 0) : 0;
    if (s_temp_filling || !s_temp_write_psx_mask || (check && !value)) {
        if (!check && !within) { glDisable(GL_STENCIL_TEST); return; }
        glEnable(GL_STENCIL_TEST); glStencilMask(0); glStencilFunc(GL_EQUAL,within,(check?1:0)|compare); glStencilOp(GL_KEEP,GL_KEEP,GL_KEEP);
        return;
    }
    glEnable(GL_STENCIL_TEST); glStencilMask(1);
    glStencilFunc(check || within ? GL_EQUAL : GL_ALWAYS,check ? within : value|within,check ? 1|compare : within ? compare : 1);
    glStencilOp(GL_KEEP,GL_KEEP,check ? (value ? GL_INVERT : GL_KEEP) : GL_REPLACE);
}
/* Earlier tags can span different command scissors. Clear the entire active redraw before reuse. */
static void temporal_clear_supp_tags(void) {
    if(!s_temp_supp_serial)return;
    const TemporalScene *s=&s_temp_curr;
    glEnable(GL_SCISSOR_TEST);
    temporal_scissor(0,0,s->width*s->scale,s->height*s->scale);
    glStencilMask(TEMP_SUPP_MASK|HELD_BACK_WON_STENCIL);
    clear_transient_stencil();
    glStencilMask(1);
    s_temp_supp_serial=0;
}

static void temporal_supp_mark(const TemporalScene *s,const TemporalCommand *c,const TemporalUniforms *u,int first,int count,
                               GLenum depth_after,GLboolean write_after,const CameraIndexDraw *indexed) {
    const int serial=++s_temp_supp_serial;
    s_temp_supp=((serial>>1)<<5)|((serial&1)*SUPPLEMENTAL_STENCIL);
    glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE); glDisable(GL_BLEND);
    /* A new tag invalidates the previous winner at that sample. */
    glEnable(GL_STENCIL_TEST); glStencilMask(TEMP_SUPP_MASK|HELD_BACK_WON_STENCIL);
    glStencilFunc(GL_ALWAYS,s_temp_supp,TEMP_SUPP_MASK); glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);
    p_glUniform4f(u->options,0,0,s->tint,c->supp==2 ? PAST_SPAN_COPY_PASS : SUPPLEMENTAL_MARK_PASS);
    glDepthFunc(GL_LESS); glDepthMask(GL_FALSE);
    p_glUniform1i(u->pass,c->semi<0?3:4);
    camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
    if (c->supp==2) { p_glUniform4f(u->options,0,0,s->tint,PAST_SPAN_MARK_PASS); glDepthFunc(GL_GREATER); camera_draw_arrays(indexed,GL_TRIANGLES,first,count); }
    p_glUniform4f(u->options,0,0,s->tint,s_temp_underlaying ? -1.0f : 0.0f);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glStencilMask(1); glDepthFunc(depth_after); glDepthMask(write_after);
}
/* Draw part of one retained command with the scene's own state. */
static float s_temp_fade_nearer=1.0f;  /* a carried face drawn over the scene has its depth handed over that much nearer */
typedef struct {
    float fade[4],at[4],dissolve[4],clear[4];
    GLint blocks[2*FADE_BLOCKS];
    int block_count,power;
    uint64_t revision;
} TemporalGapFade;

/* Capture the colour's actual fade rows once; the early prepass samples that same state. */
static void temporal_gap_fade_capture(TemporalGapFade *state,int semi,int check,float nearer) {
    const uint64_t revision=atomic_load(&s_depth_coverage_fade_revision);
    state->fade[0]=s_fade_start;state->fade[1]=s_fade_step;
    state->fade[2]=s_smooth_fade?(float)s_fade_rows:0.0f;state->fade[3]=s_fade_side;
    const int count=s_fade_block_count;
    state->block_count=count>=0 && count<=FADE_BLOCKS?count:0;
    if(state->block_count)memcpy(state->blocks,s_fade_blocks,(size_t)state->block_count*2*sizeof(GLint));
    state->power=s_fade_power;
    state->revision=revision==atomic_load(&s_depth_coverage_fade_revision)?revision:0;
    const float centre=s_yaw_center_x;
    state->at[0]=(float)g_wide_cur_base+centre;state->at[1]=centre>0.0f?centre:160.0f;
    state->at[2]=nearer;state->at[3]=s_uv_view?1.0f:0.0f;
    const float edge=s_edge_depth;
    state->dissolve[0]=edge-EDGE_DISSOLVE_BAND;state->dissolve[1]=batch_dissolves(semi,check)?1.0f:0.0f;
    state->dissolve[2]=s_edge_sky?1.0f:0.0f;state->dissolve[3]=edge;
    state->clear[0]=s_clear_rgb[0];state->clear[1]=s_clear_rgb[1];state->clear[2]=s_clear_rgb[2];
    state->clear[3]=s_clear_known?1.0f:0.0f;
}

static void temporal_gap_fade_upload(TemporalUniforms *u,const TemporalGapFade *state) {
    p_glUniform4f(u->fade,state->fade[0],state->fade[1],state->fade[2],state->fade[3]);
    if(state->block_count)p_glUniform2iv(u->fade_blocks,state->block_count,state->blocks);
    p_glUniform1i(u->fade_block_count,state->block_count);
    p_glUniform1f(u->fade_power,(float)state->power);
    p_glUniform4f(u->fade_at,state->at[0],state->at[1],state->at[2],state->at[3]);
    p_glUniform4f(u->dissolve,state->dissolve[0],state->dissolve[1],state->dissolve[2],state->dissolve[3]);
    p_glUniform4f(u->clear,state->clear[0],state->clear[1],state->clear[2],state->clear[3]);
}

static int temporal_compact_depth(void) {
#ifdef PSX_HAS_GAME_HOST
    if (s_cloud_tiles_between.enabled) return 0;
#endif
    return s_temp_samples<2 && !s_temp_probe.buffer && !s_uv_view && !s_zbuffer_oracle && !s_mesh_view;
}

static void temporal_depth_uniforms(TemporalUniforms *u, const TemporalScene *s, const TemporalCommand *c,
                                    int allow_coverage, const TemporalGapFade *gap_fade) {
    const uint64_t fade_revision=gap_fade?gap_fade->revision:atomic_load(&s_depth_coverage_fade_revision);
    if(gap_fade)temporal_gap_fade_upload(u,gap_fade);
    else{
        smooth_fade_uniforms(u->fade,u->fade_at,u->fade_power,u->fade_blocks,u->fade_block_count,s_temp_fade_nearer);
        edge_dissolve_batch(u->dissolve,u->clear,c->semi,c->check);
        night_terrain_uniform(u->clear, &s_night_between);
    }
    temporal_common_uniforms(u,s);
    p_glUniform4i(u->twin,c->twin[0],c->twin[1],c->twin[2],c->twin[3]);
    p_glUniform1i(u->filter,c->filter); p_glUniform1i(u->semi,c->semi<0?0:c->semi);
    p_glUniform1i(u->pass,c->semi<0?3:4);
    temporal_sky_uniforms(u,s);
    p_glUniform4f(u->options,0,0,s->tint,0);
    u->coverage_active=allow_coverage && u->opaque_depth>=0 && c->coverage_revision &&
        c->coverage_revision==fade_revision && (gap_fade || fade_revision==atomic_load(&s_depth_coverage_fade_revision));
    p_glUniform1i(u->opaque_depth,u->coverage_active);
}

static TemporalUniforms *temporal_depth_locations(GLuint program) {
    return program==s_temp_world_depth_prog ? &s_temp_world_depth_uniforms : &s_temp_clear_uniforms;
}

static int temporal_solid_depth(const TemporalScene *s,const CameraIndexDraw *indexed,int count,GLuint depth_program) {
    if (!depth_program || !temporal_depth_locations(depth_program)->coverage_active || !s_temp_solid_prog ||
        !indexed || !indexed->solid_count || count!=indexed->count || s_temp_samples>=2) return 0;
    p_glUseProgram(s_temp_solid_prog);
    temporal_common_uniforms(&s_temp_solid_uniforms,s);
    p_glUniform4f(s_temp_solid_uniforms.options,0,0,s->tint,0);
    draw_partitioned_depth(indexed,depth_program);
    return 1;
}

static GLuint temporal_bind_depth_program(const TemporalScene *s, const TemporalCommand *c, int allow_coverage,
                                          const TemporalGapFade *gap_fade) {
    if (!s_temp_clear_prog) return 0;
    const GLuint program=s_temp_world_depth_prog && c->plain_depth && s_temp_tex_prog==s_temp_nearest_prog &&
        !s_temp_cloud_fog && !c->check && s_temp_samples<2 ? s_temp_world_depth_prog : s_temp_clear_prog;
    p_glUseProgram(program);
    temporal_depth_uniforms(temporal_depth_locations(program),s,c,allow_coverage,gap_fade);
    return program;
}

static GLenum temporal_prior_depth(int covered) {
    if (covered) return GL_LESS;
    return s_temp_early_depth ? GL_LEQUAL : GL_ALWAYS;
}

static void temporal_submit_faces(const TemporalScene *s,const TemporalCommand *c,int height,
                                  const float *vertices,int count,int first_vertex);
/* How the frame being shown was placed, for a screen recording's list. */
static GpuTemporalMeshStats s_temp_shown_stats;
static int s_temp_shown_faces;

/* The diagnostic mesh view: after a textured command's faces the edges of its triangles, white whatever the texture, inside
 * black where the context draws a line wider than the white one. */
static void temporal_submit(const TemporalScene *s,const TemporalCommand *c,int height,
                            const float *vertices,int count) {
    temporal_submit_faces(s,c,height,vertices,count,-1);
    if (!s_mesh_view || !c->textured || c->mode!=GL_TRIANGLES || s_temp_underlaying || s_temp_fill || count<=0) return;
    TemporalUniforms *u=&s_temp_uniforms[1];
    int sy=c->sy, sh=c->sh;
    float wide=0.75f*s->scale, narrow=0.375f*s->scale;
    if (sy<0) { sh+=sy;sy=0; }
    if (sy+sh>height) sh=height-sy;
    if (sh<=0) return;
    if (wide>s_line_width_max) wide=s_line_width_max;
    if (narrow>s_line_width_max) narrow=s_line_width_max;
    if (narrow<1.0f) narrow=1.0f;
    if (wide<narrow) wide=narrow;
    glEnable(GL_SCISSOR_TEST); temporal_scissor(0,sy*s->scale,s->width*s->scale,sh*s->scale);
    p_glUseProgram(s_temp_tex_prog);
    smooth_fade_uniforms(u->fade, u->fade_at, u->fade_power, u->fade_blocks, u->fade_block_count, s_temp_fade_nearer);
    edge_dissolve_batch(u->dissolve,u->clear,c->semi,c->check);
    night_terrain_uniform(u->clear, &s_night_between);
    p_glUniform1f(u->shift,0.5f/s->scale-1.0f/64.0f);
    p_glUniform1f(u->xhalf,s->width/2.0f); p_glUniform1f(u->visual,1);
    u->common_valid=0;
    p_glUniform4f(u->options,0,0,s->tint,-1.0f);
    p_glBindVertexArray(s_temp_vao[1]); p_glBindBuffer(PSXGL_ARRAY_BUFFER,s_temp_vbo);
    p_glBufferData(PSXGL_ARRAY_BUFFER,count*TEXV*sizeof(float),vertices,PSXGL_STREAM_DRAW);
    glBindTexture(GL_TEXTURE_2D,s->textures[c->texture]);
    p_glUniform4i(u->twin,c->twin[0],c->twin[1],c->twin[2],c->twin[3]);
    p_glUniform1i(u->mask,c->mask); p_glUniform1i(u->filter,c->filter);
    temporal_sky_uniforms(u,s);
    p_glUniform1i(u->semi,0); p_glUniform1i(u->pass,0);
    glDisable(GL_BLEND); glDisable(GL_STENCIL_TEST); glDepthFunc(GL_ALWAYS); glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE);
    glPolygonMode(GL_FRONT_AND_BACK,GL_LINE); glEnable(GL_COLOR_LOGIC_OP);
    glLogicOp(GL_CLEAR); glLineWidth(wide);
    glDrawArrays(GL_TRIANGLES,0,count);
    glLogicOp(GL_SET); glLineWidth(narrow);
    glDrawArrays(GL_TRIANGLES,0,count);
    glLogicOp(GL_COPY); glDisable(GL_COLOR_LOGIC_OP); glPolygonMode(GL_FRONT_AND_BACK,GL_FILL); glLineWidth(1.0f);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthMask(GL_TRUE);
    p_glUniform4f(u->options,0,0,s->tint,0.0f);
}

static int temporal_has_crack_edges(const float *vertices,int count,const CameraIndexDraw *indexed) {
    for (int i=0;i<count;++i) {
        const float *v=camera_draw_vertex(indexed,vertices,i,TEXV);
        if (v[19]>1.5f && v[19]<=5.5f && !(v[19]>3.5f && v[19]<4.5f) &&
            v[23]>-0.9999f && v[23]<0.9999f) return 1;
    }
    return 0;
}

static int temporal_has_sprite_fog(const float *vertices, int count,const CameraIndexDraw *indexed) {
    for (int i=0; i<count; i+=3)
        if (((int)(camera_draw_vertex(indexed,vertices,i,TEXV)[13]+0.5f) & (RAW_SUPPLEMENTAL | 2)) == 2) return 1;
    return 0;
}

/* Find a band containing only transparent texels. Keep both ends of the texture:
 * a sample just below v=0 wraps to 255 before the shader clamps it to the last row. */
static int temporal_sprite_band(const TemporalScene *s,const TemporalCommand *c,const float *vertices,int count,
                               const CameraIndexDraw *indexed,int *edge) {
    const float *first=s->vertices+(size_t)c->first*TEXV;
    float weight=0,min_v=255;
    const int perspective=camera_draw_vertex(indexed,vertices,0,TEXV)[22]>0;
    float left=4096.0f,right=-4096.0f,top=4096.0f,bottom=-4096.0f;
    for(int i=0;i<count;++i){
        const float *v=camera_draw_vertex(indexed,vertices,i,TEXV);
        if (v[19]!=1.0f || (perspective ? !(v[22]>0.0001f && v[22]<10000) : v[22]!=0.0f) || v[27]!=0 || v[28]!=0 || v[29]!=0 ||
            !(v[3]>=0 && v[3]<255 && fabsf(v[20])<4096 && fabsf(v[21])<4096) ||
            memcmp(v+8,first+8,10*sizeof(float))!=0) return 0;
        weight=fmaxf(weight,v[22]); min_v=fminf(min_v,v[3]);
        left=fminf(left,v[20]); right=fmaxf(right,v[20]);
        top=fminf(top,v[21]); bottom=fmaxf(bottom,v[21]);
    }
    if (bottom-top<16 || !(first[13]>=2 && first[13]<16384) || !((int)first[13]&2)) return 0;
    /* Support lines bound y on either side of 1 <= sum(q*v)/sum(q) <= empty_rows-1. */
    const float slope=(bottom-top)/((first[17]+1)*(perspective?weight:1.f));
    float lower=bottom,upper=top;
    for(int i=0;i<count;++i){
        const float *v=camera_draw_vertex(indexed,vertices,i,TEXV);
        const float step=slope*(perspective?v[22]:1.f);
        lower=fminf(lower,v[21]+step*(c->empty_rows-1-v[3]));
        upper=fmaxf(upper,v[21]+step*(1-v[3]));
    }
    if (lower<=top+1 || (min_v<1 && lower-upper<16)) return 0;
    const PsxCameraProjection lens=view_lens(s->camera_mode,(float)s->width,s_temp_view_horizon,s->focal_x,s->focal_y);
    PsxCameraRect rect={left,lower,right,bottom},border={left,top,right,upper};
    if (view_lens_active(lens) && (!(s->focal_x>=16 && s->focal_y>=16 && s->focal_x<=4096 && s->focal_y<=4096) ||
       !psx_camera_rect_bound(lens,s->width*0.5,s_temp_view_horizon,s->focal_x,s->focal_y,&border) ||
       !psx_camera_rect_bound(lens,s->width*0.5,s_temp_view_horizon,s->focal_x,s->focal_y,&rect))) return 0;
    const int start=min_v<1 ? (int)fmax(0,fmin(s->height,ceil(border.bottom)+2)) : 0;
    const int end=(int)fmax(0,fmin(s->height,floor(rect.top)-2));
    if (end-start<16) return 0;
    *edge=start;
    return end;
}

typedef struct { int y, edge, top, end, width; } TemporalSpriteClip;

static void temporal_draw_sprite(const CameraIndexDraw *indexed,int first,int count,TemporalSpriteClip clip) {
    if (clip.edge>clip.y) {
        temporal_scissor(0,clip.y,clip.width,clip.edge-clip.y);
        camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
        temporal_scissor(0,clip.top,clip.width,clip.end-clip.top);
    }
    camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
}

static void temporal_extend_supplemental_bounds(TemporalSupplementalBounds *bounds, const TemporalScene *s,
                                                const float *vertices, int count, int y, int height,const CameraIndexDraw *indexed) {
    const PsxCameraProjection lens=view_lens(s_temp_curr.camera_mode,(float)s->width,s_temp_view_horizon,
        s_temp_curr.focal_x,s_temp_curr.focal_y);
    if (bounds->set && bounds->left == 0 && bounds->right == s->width &&
        bounds->top <= y && bounds->bottom >= y + height) return;
    const int projected=view_lens_active(lens);
    float left = (float)s->width, right = 0.0f, top = (float)s->height, bottom = 0.0f;
    int full=0;
    for (int i = 0; i < count; ++i) {
        const float *corner = camera_draw_vertex(indexed,vertices,i,TEXV);
        const float flags = corner[19], point_x = corner[20], point_y = corner[21];
        if (!(flags > 1.5f && flags <= 3.5f) || (corner[27] != 0.0f && !psx_world_flow_material_vertex(corner)) ||
            !isfinite(point_x) || !isfinite(point_y) ||
            (projected && !(corner[22]==0.0f || (corner[22]>=1.0e-10f && corner[22]<=1.0e6f)))) {
            full=1;
            break;
        }
        if (point_x<left) left=point_x;
        if (point_x>right) right=point_x;
        if (point_y<top) top=point_y;
        if (point_y>bottom) bottom=point_y;
    }
    if (projected && !full) {
        /* Bound the post-split mesh in the same intermediate lens as the stencil writer. */
        PsxCameraRect rect={left,top,right,bottom};
        const float fx=s_temp_curr.focal_x,fy=s_temp_curr.focal_y;
        if (fx>=16.0f && fy>=16.0f && fx<=4096.0f && fy<=4096.0f &&
            left>=-4096.0f && right<=4096.0f && top>=-4096.0f && bottom<=4096.0f &&
            psx_camera_rect_bound(lens,s->width*0.5,s_temp_view_horizon,fx,fy,&rect)) {
            left=(float)rect.left; right=(float)rect.right;
            top=(float)rect.top; bottom=(float)rect.bottom;
        } else full=1;
    }
    if (full) {
        left=0.0f; right=(float)s->width;
        top=(float)y; bottom=(float)(y+height);
    }
    const int clipped_left = (int)fminf((float)s->width, fmaxf(0.0f, floorf(left) - 1.0f));
    const int clipped_right = (int)fmaxf(0.0f, fminf((float)s->width, ceilf(right) + 1.0f));
    const int clipped_top = (int)fmaxf((float)y, fminf((float)(y + height), floorf(top) - 1.0f));
    const int clipped_bottom = (int)fmaxf((float)y, fminf((float)(y + height), ceilf(bottom) + 1.0f));
    if (clipped_left < bounds->left) bounds->left = clipped_left;
    if (clipped_right > bounds->right) bounds->right = clipped_right;
    if (clipped_top < bounds->top) bounds->top = clipped_top;
    if (clipped_bottom > bounds->bottom) bounds->bottom = clipped_bottom;
    bounds->set = 1;
}

static void temporal_clear_supplemental_depth(const TemporalScene *s, const TemporalCommand *c, int count, int y, int height,
                                              const CameraIndexDraw *indexed,GLuint depth_program) {
    const TemporalSupplementalBounds *bounds = &s_temp_supplemental_bounds;
    const int top = y > bounds->top ? y : bounds->top;
    const int bottom = y + height < bounds->bottom ? y + height : bounds->bottom;
    if (bounds->left >= bounds->right || top >= bottom) {
        clear_supplemental_depth((GLenum)c->mode, 0, c->check,indexed);
        return;
    }
    const int narrow = bounds->left != 0 || bounds->right != s->width || top != y || bottom != y + height;
    if (narrow) temporal_scissor(bounds->left * s->scale, top * s->scale,
                          (bounds->right - bounds->left) * s->scale, (bottom - top) * s->scale);
    begin_supplemental_clear(c->check);
    if (!temporal_solid_depth(s,indexed,count,depth_program))
        camera_draw_arrays(indexed,(GLenum)c->mode,0,count);
    end_supplemental_clear();
    if (narrow) temporal_scissor(0, y * s->scale, s->width * s->scale, height * s->scale);
}

static void temporal_submit_faces(const TemporalScene *s,const TemporalCommand *c,int height,
                                  const float *vertices,int count,int first_vertex) {
    if (s_zbuffer_oracle && c->supp==1) return;  /* the z-buffer view shows the game's own faces alone */
    const float *source_vertices=vertices;
    const int source_count=count;
    const int t=c->textured;
    const CameraBatchView view=camera_batch_view(s_temp_curr.camera_mode,(float)s->width,s->width*0.5f,0.0f,
        s_temp_view_horizon,s_temp_curr.focal_x,s_temp_curr.focal_y,0.0f,1.0f,1,1);
    const CameraIndexDraw *indexed=NULL;
    int known=s_overlay_drawing;
    if(s_temp_camera_active && s==&s_temp_curr && !s_temp_underlaying && !s_temp_fill && first_vertex<0 &&
       count==c->count && vertices==(const float *)s_temp_prepared.data+(size_t)c->first*TEXV){
        const size_t slot=(size_t)(c-s->commands);
        known=s_temp_camera_known[slot];
        if(known==2)indexed=&s_temp_camera_draws[slot];
    }
    if(!known && s_temp_under_camera_active && s_temp_underlaying && s==&s_temp_prev && first_vertex>=0 && t){
        const size_t slot=(size_t)(c-s->commands);
        const TemporalVertexRange range=s_temp_under_ranges[slot];
        if(first_vertex==range.first && count==range.count && vertices==s_temp_under_vertices+(size_t)range.first*TEXV){
            known=s_temp_under_camera_known[slot];
            if(known==2)indexed=&s_temp_under_camera_draws[slot];
            if(known && s_temp_fill && s_interp_diag)++s_temp_under_index_reuses;
        }
    }
    const float *split=indexed?indexed->buffer->storage.vertices:
        !known && c->mode==GL_TRIANGLES?camera_split_batch(&s_camera_between_batch,vertices,&count,t,TEXV,&view):vertices;
    const int split_batch=indexed || split!=vertices;
    if(indexed)count=indexed->count;
    vertices=split;
    if(split_batch) first_vertex=-1;
    /* Edges and the colour pass can both reject occluded fragments before fetching the texture and palette. */
    TemporalWorldProgram *world=c->plain_depth && s_temp_tex_prog==s_temp_nearest_prog &&
        !s_temp_write_psx_mask && !s_temp_cloud_fog && !c->check && (c->semi<0 || c->semi==4) ? &s_temp_world[c->plain_depth-1] : NULL;
    const GLboolean write_after=!s_temp_underlaying || (s_temp_scene_depth && !s_world_depth);
    /* The prior scene's colour runs with read-only depth. Its restore draws still test texel coverage. */
    const int prior_world=s_temp_underlaying && !s_temp_fill && !write_after && !c->supp && world && world->program;
    TemporalUniforms *u=prior_world?&world->uniforms:&s_temp_uniforms[t];
    int sy=c->sy, sh=c->sh;
    if (sy<0) { sh+=sy;sy=0; }
    if (sy+sh>height) sh=height-sy;
    if (sh<=0 || count<=0) return;
    int can_tag=0;
    if (s_temp_fill) {
        if (!t || !s_temp_marked) return;
        for(int i=0;i<count && !can_tag;++i){
            const float *v=camera_draw_vertex(indexed,vertices,i,TEXV);
            can_tag=v[19]>1.5f && v[19]<=5.5f && v[23]>-0.9999f && v[23]<0.9999f;
        }
        if (!can_tag && !s_temp_restore_tag_seen) {
            if (s_interp_diag) { ++s_temp_restore_tags_skipped; ++s_temp_restore_depth_skipped; }
            return;
        }
    }
    /* With the shading or the sprite hold on, the scene's depth is that of its opaque fragments, as on the real frames. */
    const int fill=s_temp_marked && s_temp_scene_depth && !s_temp_underlaying && t && c->mode==GL_TRIANGLES && s_temp_part!=2;
    const int fillers=fill && c->filler;
    const int opaque_depth=(s_ssao || (s_sprite_hold && s_geometry_correction)) && s_temp_scene_depth && !(s_world_depth && s_temp_underlaying);
    const int by_depth=(s_world_depth || c->supp) && c->world && s_temp_marked && s_temp_scene_depth && !s_temp_underlaying &&
                       t && c->mode==GL_TRIANGLES && s_temp_part!=1;
    const int held=c->held && s_temp_marked && s_temp_scene_depth && !s_temp_underlaying && t &&
                   c->mode==GL_TRIANGLES && s_temp_part!=1;
    TemporalGapFade gap_fade;
    int depth_first=0;
    if(s_gap_depth_first && s_temp_clear_prog && !s_mesh_view && s->scale>=4 && s_temp_samples<2 && !s_uv_view && !s_zbuffer_oracle &&
       fill && by_depth && s_temp_part==0 && !c->supp && !s_temp_supp && !held && !s_temp_fill && !c->check && !c->mask &&
       (c->semi<0 || c->semi==4) && !(c->filter&31) && !c->twin[0] && !c->twin[1] &&
       !night_can_dissolve(&s_night_between) && s_temp_fade_nearer==1.0f && (s_crack_fill>0.0f || fillers)){
        temporal_gap_fade_capture(&gap_fade,c->semi,c->check,s_temp_fade_nearer);
        depth_first=gap_fade.revision!=0 && gap_fade.at[3]==0.0f &&
            camera_fill_depth_first(source_vertices,source_count,TEXV,1,gap_fade.dissolve[1]>0.5f?gap_fade.dissolve[0]:INFINITY,&view);
    }
    glEnable(GL_SCISSOR_TEST); temporal_scissor(0,sy*s->scale,s->width*s->scale,sh*s->scale);
    if (prior_world) {
        p_glUseProgram(world->program);
        p_glUniform1f(world->pull,0.0f);
    } else p_glUseProgram(t?s_temp_tex_prog:s_temp_geo_prog);
    if(depth_first)temporal_gap_fade_upload(u,&gap_fade);
    else if(t){
        smooth_fade_uniforms(u->fade, u->fade_at, u->fade_power, u->fade_blocks, u->fade_block_count, s_temp_fade_nearer);
        edge_dissolve_batch(u->dissolve,u->clear,c->semi,c->check);
        night_terrain_uniform(u->clear, &s_night_between);
    }
    temporal_common_uniforms(u,s);
    p_glUniform4f(u->options,0,0,s->tint,s_temp_underlaying ? -1.0f : 0.0f);
    const int first=first_vertex<0 ? 0 : first_vertex;
    if(indexed)p_glBindVertexArray(indexed->buffer==&s_temp_static_indices?s_temp_static_camera_vao:
        indexed->buffer==&s_temp_under_indices?s_temp_departed_stream.draw_vao:s_temp_current_stream.draw_vao);
    else if (!split_batch && s_temp_stream_active && !s_temp_underlaying && s == &s_temp_curr && first_vertex < 0 &&
             s_temp_scene_offset[c - s->commands]!=SIZE_MAX &&
             (!s_temp_stream_reused || s_temp_command_invariant[c - s->commands] || s_temp_motion_offset[c - s->commands] != SIZE_MAX)) {
        const ptrdiff_t at = (vertices - (const float *)s_temp_prepared.data) / TEXV;
        const int motion = s_temp_stream_reused && !s_temp_command_invariant[c - s->commands];
        p_glBindVertexArray(s_temp_scene_vaos[motion][t]);
        const size_t offset=s_temp_scene_offset[c - s->commands]+(size_t)(at-c->first)*TEXV;
        p_glBindVertexBuffer(0, s_temp_scene_vbo, (ptrdiff_t)(offset*sizeof(float)), TEXV * sizeof(float));
        if (motion) {
            const int stride = t ? TEMP_MOTION_FLOATS : 5;
            const size_t offset = s_temp_motion_offset[c - s->commands] + (size_t)(at - c->first) * stride;
            p_glBindVertexBuffer(1, s_temp_motion_vbo, (ptrdiff_t)offset * sizeof(float), stride * sizeof(float));
        }
    } else if (first_vertex<0) {
        p_glBindVertexArray(s_temp_vao[t]); p_glBindBuffer(PSXGL_ARRAY_BUFFER,s_temp_vbo);
        p_glBufferData(PSXGL_ARRAY_BUFFER,count*TEXV*sizeof(float),vertices,PSXGL_STREAM_DRAW);
    } else p_glBindVertexArray(s_temp_under_vao[t]);
    const int night=t && !s_uv_view && night_terrain_active(&s_night_between);
    if (s_temp_fill) {
        /* Under the depth test the departed faces drawn under the world wrote no depth. Where the scene left none either
         * they leave theirs now: a pass at the far sentinel depth tags those pixels in stencil bit 1, a second writes. The
         * tag stays to the frame's end: of two faces over one pixel the later drawn, whose colour shows, leaves its depth,
         * or none when it has none. */
        glBindTexture(GL_TEXTURE_2D,s->textures[c->texture]);
        p_glUniform4i(u->twin,c->twin[0],c->twin[1],c->twin[2],c->twin[3]);
        p_glUniform1i(u->mask,c->mask); p_glUniform1i(u->filter,c->filter);
        temporal_sky_uniforms(u,s);
        p_glUniform1i(u->semi,c->semi<0?0:c->semi); p_glUniform1i(u->pass,c->semi<0?3:4);
        glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE); glDisable(GL_BLEND);
        glEnable(GL_STENCIL_TEST); glStencilMask(2);
        p_glUniform4f(u->options,0,0,s->tint,DEPTH_RESTORE_PASS);
        glDepthFunc(GL_LESS); glDepthMask(GL_FALSE);
        glStencilFunc(GL_ALWAYS,2,2); glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);
        // DEPTH_RESTORE_PASS clips every vertex outside this predicate.
        if(can_tag){temporal_restore_draw(indexed,first,count);s_temp_restore_tag_seen=1;}
        else if(s_interp_diag)++s_temp_restore_tags_skipped;
        p_glUniform4f(u->options,0,0,s->tint,-1.0f);
        glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE);
        glStencilFunc(GL_EQUAL,2,2); glStencilOp(GL_KEEP,GL_KEEP,GL_KEEP);
        if (s_temp_restore_tag_seen) {
            const int fast=!s_restore_faces.source && !s_restore_tiles.active && s_temp_restore_prog && temporal_compact_depth();
            if (fast) {
                p_glUseProgram(s_temp_restore_prog);
                temporal_depth_uniforms(&s_temp_restore_uniforms,s,c,0,NULL);
                p_glUniform4f(s_temp_restore_uniforms.options,0,0,s->tint,-1.0f);
            }
            temporal_restore_draw(indexed,first,count);
            if (fast) p_glUseProgram(s_temp_tex_prog);
        } else if(s_interp_diag)++s_temp_restore_depth_skipped;
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glStencilMask(1);
        p_glUniform4f(u->options,0,0,s->tint,0);
        return;
    }
    if (!t) {
        if (s_temp_part==1) return;
        if (s_temp_scene_depth && !s_temp_underlaying && c->semi<0) {
            if (s_temp_supplemental_bounds.set) temporal_clear_supplemental_depth(s,c,count,sy,sh,indexed,0);
            glDepthMask(GL_TRUE);
        }
        if (c->semi>=0) apply_psx_blend(c->semi); else glDisable(GL_BLEND);
        temporal_mask(c->check,c->mask);
        glLineWidth((float)s->scale);
        if (opaque_depth && c->semi>=0) glDepthMask(GL_FALSE);
        camera_draw_arrays(indexed,(GLenum)c->mode,first,count);
        if (opaque_depth) glDepthMask(GL_TRUE);
        return;
    }
    glBindTexture(GL_TEXTURE_2D,s->textures[c->texture]);
    p_glUniform4i(u->twin,c->twin[0],c->twin[1],c->twin[2],c->twin[3]);
    p_glUniform1i(u->mask,c->mask); p_glUniform1i(u->filter,c->filter);
    temporal_sky_uniforms(u,s);
    p_glUniform1i(u->semi,c->semi<0?0:c->semi);
    const int supp=s_temp_marked && c->mode==GL_TRIANGLES && (s_temp_scene_depth || s_temp_underlaying) ? c->supp : 0;
    const GLenum depth_after=s_temp_underlaying ? temporal_prior_depth(!s_temp_scene_depth) : GL_ALWAYS;
    if (!supp && s_temp_scene_depth && !s_temp_underlaying && s_temp_part!=1) {
        p_glUniform1i(u->pass,c->semi<0?3:4);
        if (s_temp_supplemental_bounds.set) {
            const int partition=by_depth && indexed && indexed->solid_count && s_temp_solid_prog && s_temp_samples<2;
            const GLuint depth_program = temporal_bind_depth_program(s,c,partition,NULL);
            if (!depth_program) p_glUniform4f(u->options,0,0,s->tint,0);
            temporal_clear_supplemental_depth(s,c,count,sy,sh,indexed,partition ? depth_program : 0);
            if (depth_program) p_glUseProgram(s_temp_tex_prog);
        }
        glDepthMask(write_after);
    }
    if (supp) {
        /* LOD changes only RGB. xBR uses nearest coverage, but sky filtering also reads the mode. */
        const int nearest=(c->filter&15)==3 && s->sky_known && s->sky.rows==0;
        const int coverage_filter=nearest ? 0 : c->filter&~16;
        const GLuint depth=temporal_compact_depth() ? temporal_bind_depth_program(s,c,0,NULL) : 0;
        TemporalUniforms *mark=depth ? temporal_depth_locations(depth) : u;
        if (coverage_filter!=c->filter) p_glUniform1i(mark->filter,coverage_filter);
        temporal_supp_mark(s,c,mark,first,count,depth_after,write_after,indexed);
        if (depth) p_glUseProgram(s_temp_tex_prog);
        else if (coverage_filter!=c->filter) p_glUniform1i(u->filter,c->filter);
    }
    if(depth_first){
        glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);glDisable(GL_BLEND);glDisable(GL_STENCIL_TEST);
        glDepthFunc(GL_LEQUAL);glDepthMask(GL_TRUE);
        const GLuint depth_program=temporal_bind_depth_program(s,c,1,&gap_fade);
        if(!depth_program)p_glUniform1i(u->pass,c->semi<0?3:4);
        if (!temporal_solid_depth(s,indexed,count,depth_program))
            draw_world_depth(vertices,count,1,1,indexed);
        if(depth_program)p_glUseProgram(s_temp_tex_prog);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);glDepthMask(GL_FALSE);
    }
    if (fill && s_crack_fill>0.0f) {  /* the edges of the exact world polygons, see s_crack_fill */
        const int edge_program=world && world->program && by_depth;
        if (edge_program) {
            p_glUseProgram(world->program);
            u=&world->uniforms;
            temporal_depth_uniforms(u,s,c,0,depth_first?&gap_fade:NULL);
            p_glUniform1i(u->mask,c->mask);
            p_glUniform1f(world->pull,0.0f);
        }
        p_glUniform4f(u->options,0,0,s->tint,2.0f);
        glPolygonMode(GL_FRONT_AND_BACK,GL_LINE); glLineWidth(filler_line_width(s->scale));
        glDepthFunc(GL_LESS); glDepthMask(GL_FALSE); glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE);
        if (c->semi<0) opaque_blend(night); else glDisable(GL_BLEND);
        s_temp_filling=1; temporal_mask(c->check,c->mask); s_temp_filling=0;
        p_glUniform1i(u->pass,c->semi<0?0:4);
        if (temporal_has_crack_edges(vertices,count,indexed)) camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
        glPolygonMode(GL_FRONT_AND_BACK,GL_FILL); glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glStencilMask(1);
        p_glUniform4f(u->options,0,0,s->tint,0);
        if (edge_program) {
            p_glUseProgram(s_temp_tex_prog);
            u=&s_temp_uniforms[1];
        }
    }
    const CameraIndexDraw *whole=indexed;
    const int whole_count=count;
    CameraIndexDraw grown;
    for (int round=fillers;round>=(s_temp_part==1);--round) {  /* its grown copies first, then the batch over them */
    count=whole_count;
    indexed=round ? camera_grown_draw(whole,&grown,&count) : whole;
    const int opaque=opaque_depth && !round;
    if (round) {
        p_glUniform4f(u->options,0,0,s->tint,GROWN_COPY_PASS); glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE); s_temp_filling=1;
    } else if (fillers) {
        glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE); p_glUniform4f(u->options,0,0,s->tint,0);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glStencilMask(1); s_temp_filling=0;
    }
    if (!round && by_depth) {  /* as tex_batch_by_depth: the nearest opaque depth, then the colours within the margin of it */
        if(!depth_first){
            glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE); glDisable(GL_BLEND);
            if (s_temp_supp && c->supp) {  /* as tex_batch_by_depth's held-back batch */
                if (c->supp==1) temporal_extend_supplemental_bounds(&s_temp_supplemental_bounds,s,vertices,count,sy,sh,indexed);
                glEnable(GL_STENCIL_TEST); glStencilMask(HELD_BACK_WON_STENCIL|SUPPLEMENTAL_DEPTH_STENCIL);
                glStencilFunc(GL_EQUAL,s_temp_supp|HELD_BACK_WON_STENCIL|
                                      (c->supp==1?SUPPLEMENTAL_DEPTH_STENCIL:0),TEMP_SUPP_MASK);
                glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);
            } else if (s_temp_supp) { glEnable(GL_STENCIL_TEST); glStencilMask(0); glStencilFunc(GL_EQUAL,s_temp_supp,TEMP_SUPP_MASK); }
            else glDisable(GL_STENCIL_TEST);
            if (c->supp) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(1.0f,1.0f); s_temp_won=s_temp_supp; }
            glDepthFunc(c->supp?GL_LESS:GL_LEQUAL); glDepthMask(GL_TRUE);
            const GLuint depth_program = s_zbuffer_oracle ? 0 : temporal_bind_depth_program(s,c,!c->supp,NULL);
            if (!depth_program) p_glUniform1i(u->pass,c->semi<0?3:4);
            if (!temporal_solid_depth(s,indexed,count,depth_program))
                draw_world_depth(vertices,count,!c->supp,1,indexed);
            if (depth_program) p_glUseProgram(s_temp_tex_prog);
        }else glDepthFunc(GL_LEQUAL);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthMask(GL_FALSE);
        /* Early fragment tests are safe only when discarded texels cannot update depth or stencil. */
        const int use_world=world && world->program;
        if (use_world) {
            p_glUseProgram(world->program);
            u=&world->uniforms;
            temporal_depth_uniforms(u,s,c,0,depth_first?&gap_fade:NULL);
            p_glUniform1i(u->mask,c->mask);
            p_glUniform1f(world->pull,c->supp?0.0f:s_world_margin);
        } else p_glUniform1f(s_temp_uPull,c->supp?0.0f:s_world_margin);
        if (c->supp) glDepthFunc(GL_EQUAL);
        if (!c->check && c->semi==4) {
            dual_source_blend(0);
            temporal_mask(0,c->mask);
            p_glUniform1i(u->pass,0); camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
        } else if (c->semi<0) {
            opaque_blend(night); temporal_mask(c->check,c->mask);
            p_glUniform1i(u->pass,0); camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
        } else {
            split_texel_blend(c->semi,1,1,night); temporal_mask(c->check,c->mask);
            p_glUniform1i(u->pass,1); camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
            split_texel_blend(c->semi,2,1,night); temporal_mask(c->check,1);
            p_glUniform1i(u->pass,2); camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
        }
        if (use_world) {
            p_glUseProgram(s_temp_tex_prog);
            u=&s_temp_uniforms[1];
        } else p_glUniform1f(s_temp_uPull,0.0f);
        glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE);
        if (c->supp) glDisable(GL_POLYGON_OFFSET_FILL);
        s_temp_won=0;
        continue;
    }
    if (!round && held) {
        const int read=temporal_hold_reads(s);
        int sprite=read && s_temp_sprite_prog && s_temp_tex_prog==s_temp_nearest_prog && !c->animated_depth &&
            !c->supp && !c->check && !c->mask && !s_temp_cloud_fog && s_temp_samples<2 && !(c->filter&31);
        for (int i=0;sprite && i<source_count;++i)
            sprite=psx_nearest_sprite_vertex(source_vertices+(size_t)i*TEXV);
        if (sprite) {
            u=&s_temp_sprite_uniforms;
            p_glUseProgram(s_temp_sprite_prog);
            temporal_depth_uniforms(u,s,c,0,NULL);
            p_glUniform1i(u->mask,c->mask);
            p_glUniform1f(s_temp_sprite_blast,s_temp_blast_phase);
        }
        const GLuint write_mask=read ? 0 : 1;
        if (read) temporal_hold_begin(s,u);
        else { glDepthFunc(GL_LEQUAL); glDepthMask(GL_FALSE); p_glUniform1f(s_temp_uHold,s_sprite_hold_share); }
        int edge=0;
        const int top=c->empty_rows>=8 && s_temp_tex_prog==s_temp_nearest_prog && s_temp_samples<2 &&
            !c->supp && !c->mask && !s_mesh_view && !s_uv_view && !s_zbuffer_oracle ?
            temporal_sprite_band(s,c,vertices,count,indexed,&edge) : 0;
        const int scale=s->scale;
        const TemporalSpriteClip clip={sy*scale,(edge<sy+sh?edge:sy+sh)*scale,top*scale,(sy+sh)*scale,s->width*scale};
        if (top>sy && edge<=sy) temporal_scissor(0,clip.top,clip.width,clip.end-clip.top);
        if (!c->check && c->semi==4) {
            dual_source_blend(0);
            temporal_mask(0,c->mask); glStencilMask(write_mask);
            p_glUniform1i(u->pass,0); temporal_draw_sprite(indexed,first,count,clip);
        } else if (c->semi<0) {
            opaque_blend(night); temporal_mask(c->check,c->mask); glStencilMask(write_mask);
            p_glUniform1i(u->pass,0); temporal_draw_sprite(indexed,first,count,clip);
        } else {
            split_texel_blend(c->semi,1,1,night); temporal_mask(c->check,c->mask); glStencilMask(write_mask);
            p_glUniform1i(u->pass,1); temporal_draw_sprite(indexed,first,count,clip);
            split_texel_blend(c->semi,2,1,night); temporal_mask(c->check,1); glStencilMask(write_mask);
            p_glUniform1i(u->pass,2); temporal_draw_sprite(indexed,first,count,clip);
        }
        if (read) temporal_hold_end(u);
        glStencilMask(1);
        if (!sprite) p_glUniform1f(s_temp_uHold,0.0f);
        glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE); glDisable(GL_BLEND); glDisable(GL_STENCIL_TEST); glDepthMask(GL_TRUE);
        glDepthFunc(GL_LEQUAL);  /* a farther sprite leaves the nearer surface's depth */
        /* The colour pass has released its ground sampler. Only texel coverage and STP can affect this depth. */
        const int sprite_depth=!sprite && !c->animated_depth && !c->supp && !c->check && (c->semi==4 || c->semi==2) &&
            s_temp_tex_prog==s_temp_nearest_prog && temporal_compact_depth() &&
            temporal_bind_depth_program(s,c,0,NULL);
        if (!sprite_depth) p_glUniform1i(u->pass,c->semi<0?3:4);
        temporal_draw_sprite(indexed,first,count,clip);
        if (sprite_depth || sprite) {
            p_glUseProgram(s_temp_tex_prog);
            u=&s_temp_uniforms[1];
        }
        if (top>sy) temporal_scissor(0,sy*s->scale,s->width*s->scale,sh*s->scale);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthFunc(GL_ALWAYS);
        continue;
    }
    const int split_depth=(opaque && !c->check && c->semi==4) ||
                          (!round && night && s_smooth_fade && s_temp_marked && s_temp_scene_depth && !s_temp_underlaying &&
                           s_temp_part!=1 && c->mode==GL_TRIANGLES && temporal_has_sprite_fog(vertices,count,indexed));
    if (split_depth) {
        glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE); glDisable(GL_BLEND);
        temporal_mask(c->check,c->mask); glStencilMask(0); glDepthMask(GL_TRUE);
        p_glUniform1i(u->pass,c->semi<0?3:4); camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
        glDepthMask(GL_FALSE); glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    }
    if (!c->check && c->semi==4) {
        dual_source_blend(0);
        temporal_mask(0,c->mask);
        p_glUniform1i(u->pass,0); camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
    } else if (c->semi<0) {
        opaque_blend(night); temporal_mask(c->check,c->mask);
        p_glUniform1i(u->pass,0); camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
    } else {
        split_texel_blend(c->semi,1,1,night); temporal_mask(c->check,c->mask);
        p_glUniform1i(u->pass,1); camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
        split_texel_blend(c->semi,2,1,night); temporal_mask(c->check,1);
        if (opaque) glDepthMask(GL_FALSE);
        p_glUniform1i(u->pass,2); camera_draw_arrays(indexed,GL_TRIANGLES,first,count);
        if (opaque && !split_depth) glDepthMask(GL_TRUE);
    }
    if (prior_world) p_glUseProgram(s_temp_tex_prog);
    if (split_depth) glDepthMask(GL_TRUE);
    }
    indexed=whole;
    count=whole_count;
    if (s_temp_part==1 && fillers) {
        glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE); p_glUniform4f(u->options,0,0,s->tint,0);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glStencilMask(1); s_temp_filling=0;
    }
    if (supp) {
        s_temp_supp=0;
        if(s_temp_supp_serial==TEMP_SUPP_LAST)temporal_clear_supp_tags();
        glDisable(GL_BLEND);glStencilMask(1);
        glDepthFunc(depth_after);glDepthMask(write_after);
    }
}
/* The game draws back to front and keeps no depth, so nothing says where a
 * face it stopped submitting belongs among the current ones. Camera depth
 * does: every vertex carries it to the depth buffer, nearer is smaller.
 * It is the current frame's depth at every alpha. Along a view ray that still
 * orders static faces while the ray is within 90 degrees of the current axis,
 * and inside a face the value is interpolated, exact only at alpha 1. */
#define TEMP_ORDER_NEAR (-0.999999f)
#define TEMP_ORDER_FAR 0.999999f
/* Over the scene a departed face must be this much nearer than what it covers: the game paints a coarse wall quad
 * and then its finer pieces over it, and the coarse one, never seen, lies in the same plane (0 of 1306 points on top). */
#define TEMP_ORDER_CLEARANCE 1.03f
#define TEMP_ORDER_OVER_NEAREST 0.000001 /* window depth, twice TEMP_ORDER_NEAR's: a dropped face drawn over the scene never beats what has no depth */
static float temporal_order(float depth) {
    return depth>16.0f ? 1.0f-32.0f/depth : TEMP_ORDER_NEAR;
}
/* World faces of the previous frame that the game no longer submits, carried
 * to where the camera puts them now. Without them the edge the view turns away
 * from shows the clear colour between real frames. Three kinds, two passes:
 * an opaque face with model coordinates goes under the current world and
 * again over the scene wherever it is nearer by TEMP_ORDER_CLEARANCE than the
 * current face that covered it. An opaque face without them (a grown copy) or with a held corner goes under the world
 * only, unless it is a near face. A sprite goes over the scene only, and only when no current sprite
 * stands in its place. A translucent current face writes its depth too, so
 * behind one the second pass is lost and the far face shows. */
static int temporal_sprite_replaced(const TemporalScene *s,const GpuTemporalTriangle *to) {
    return gpu_temporal_sprite_replaced(s->triangles,s->nt,to);
}
static int temporal_underlay_reserve(const TemporalScene *s) {
    if (!s_world_depth || !s_temp_marked || !s_temp_under_vao[0] || !s_temp_under_vao[1] || !s_temp_under_vbo ||
        s->mesh_stats.departed_faces>GPU_TEMPORAL_MAX_TRIANGLES) return 0;
    const int capacity=s->mesh_stats.departed_faces*3;
    if (capacity>s_temp_under_capacity) {
        float *vertices=(float *)realloc(s_temp_under_vertices,(size_t)capacity*TEXV*sizeof(float));
        if (!vertices) return 0;
        s_temp_under_vertices=vertices;
        s_temp_under_capacity=capacity;
    }
    return capacity;
}

/* Both the underlay colour and its later depth restore use this exact split at the same alpha. */
static int temporal_underlay_index_prepare(const TemporalScene *p,const TemporalScene *s,size_t *upload) {
    if(!s_temp_under_camera_vao || s_mesh_view || s_zbuffer_oracle)return 0;
    const CameraBatchView view=camera_batch_view(s->camera_mode,(float)s->width,s->width*0.5f,0.0f,
        s_temp_view_horizon,s->focal_x,s->focal_y,0.0f,1.0f,1,1);
    if(view.lens.compression==0.0)return 0;
    camera_index_reset(&s_temp_under_indices);
    memset(s_temp_under_camera_known,0,(size_t)p->nc);
    int any=0;
    for(int i=0;i<p->nc;++i){
        const TemporalVertexRange range=s_temp_under_ranges[i];
        if(!range.count || !p->commands[i].textured)continue;
        const float *vertices=s_temp_under_vertices+(size_t)range.first*TEXV;
        const int split=camera_index_append(&s_temp_under_indices,vertices,range.count,1,TEXV,&view,0,TEXBATCH_MAXV,
                                            &s_temp_under_camera_draws[i]);
        if(split<0){camera_index_release(&s_temp_under_indices);return 0;}
        s_temp_under_camera_known[i]=(uint8_t)(split+1);
        any=1;
    }
    if(!any || !s_temp_under_indices.index_count)return any;
    const size_t bytes=camera_index_pack(&s_temp_under_indices,TEXV);
    if(!bytes){camera_index_release(&s_temp_under_indices);return 0;}
    /* SSBO reads use complete words. camera_index_pack reserves a word per index, including the last uint16_t. */
    *upload=(bytes+3) & ~(size_t)3;
    if (*upload>bytes) memset((uint8_t *)s_temp_under_indices.storage.vertices+bytes,0,*upload-bytes);
    return 1;
}

/* No tag can pass if even the untextured union fails the far-depth test. The probe widens
 * command scissors, keeps the damage clip and never changes colour, depth or stencil. */
static int temporal_restore_probe(const TemporalScene *p,int height) {
    GLuint query=s_temp_tex_prog==s_temp_visibility.program?s_temp_visibility.id:0;
    if ((!query && !s_temp_probe.buffer) || !s_temp_under_camera_active || !p->sky_known || s_temp_samples>=2 ||
        !s_temp_under_indices.index_count || s_temp_under_indices.index_count>INT_MAX) return 0;
    if (query) {
        if (s_wide_context_lost || (s_temp_visibility.automatic && (p->scale<4 || s_temp_damage_clip.set))) return 0;
        if (!s_temp_visibility.automatic && !wide_transfer_succeeded()) return 0;
        if (s_temp_visibility.automatic) query = temporal_restore_query(query);
    } else if (!temporal_probe_reset()) return 0;
    TemporalUniforms *u=&s_temp_uniforms[1];
    glEnable(GL_SCISSOR_TEST);temporal_scissor(0,0,p->width*p->scale,height*p->scale);
    glDisable(GL_STENCIL_TEST);glDisable(GL_BLEND);
    glDepthMask(GL_FALSE);glDepthFunc(GL_LESS);
    glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
    p_glUseProgram(s_temp_tex_prog);
    if (query) {
        p_glUniform1i(u->pass,5);
    } else {
        p_glTextureBarrier();
        p_glActiveTexture(PSXGL_TEXTURE0+HOLD_DEPTH_UNIT);
        glBindTexture(GL_TEXTURE_2D,s_temp_depth);
        p_glActiveTexture(PSXGL_TEXTURE0);
        p_glUniform1i(s_temp_probe.enabled,2);
    }
    temporal_common_uniforms(u,p);
    temporal_sky_uniforms(u,p);
    p_glUniform4f(u->options,0,0,p->tint,DEPTH_RESTORE_PASS);
    if (query) p_glBeginQuery(TEMP_ANY_SAMPLES,query);
    /* The underlay index buffer contains only forward textured triangle lists. */
    p_glBindVertexArray(s_temp_departed_stream.draw_vao);
    camera_draw_elements(&s_temp_under_indices,GL_TRIANGLES,0,(int)s_temp_under_indices.index_count);
    p_glBindVertexArray(s_temp_under_vao[1]);
    for(int i=0;i<p->nc;++i){
        const TemporalVertexRange range=s_temp_under_ranges[i];
        if(range.count && p->commands[i].textured && s_temp_under_camera_known[i]!=2)
            glDrawArrays(GL_TRIANGLES,range.first,range.count);
    }
    if (query) p_glEndQuery(TEMP_ANY_SAMPLES);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glDepthFunc(GL_ALWAYS);
    if (query) {
        p_glUniform1i(u->pass,0);
        p_glUniform4f(u->options,0,0,p->tint,0.0f);
        /* A rejected query can retain a previous miss. Never predicate a draw on that result. */
        if (!wide_transfer_succeeded()) return 0;
        s_temp_visibility.begin(query,TEMP_QUERY_WAIT);
        return wide_transfer_succeeded();
    }
    s_temp_probe.barrier(TEMP_STORAGE_BARRIER|TEMP_BUFFER_UPDATE_BARRIER);
    p_glActiveTexture(PSXGL_TEXTURE0+HOLD_DEPTH_UNIT);
    glBindTexture(GL_TEXTURE_2D,0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform1i(s_temp_probe.enabled,0);
    if(!wide_transfer_succeeded())return 0;
    glEnable(0x3000 /* GL_CLIP_DISTANCE0 */);
    p_glUniform1i(s_temp_probe.enabled,1);
    return 1;
}

static void temporal_restore_tiles_end(void) {
    p_glUseProgram(s_temp_tex_prog);
    p_glUniform1i(s_restore_tiles.enabled,0);
    p_glActiveTexture(PSXGL_TEXTURE0+HOLD_DEPTH_UNIT);
    glBindTexture(GL_TEXTURE_2D,0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    s_restore_tiles.active=0;
}

/* Snapshot the far tiles once. Later writes must not hide another face at an already tagged pixel. */
static void temporal_restore_tiles_begin(void) {
    if (!s_restore_tiles.fbo || !s_temp_depth || s_temp_samples>=2 || s_temp_damage_clip.set ||
        !s_temp_compact || s_temp_tex_prog!=s_temp_nearest_prog) return;
    const int width=s_temp_width*s_temp_scale;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_restore_tiles.fbo);
    glViewport(0,0,width/4,s_temp_rows/4);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUseProgram(s_restore_tiles.program);
    p_glBindVertexArray(s_interp_thread_vao);
    glBindTexture(GL_TEXTURE_2D,s_temp_depth);
    glDrawArrays(GL_TRIANGLES,0,3);
    glBindTexture(GL_TEXTURE_2D,0);
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_temp_fbo);
    glViewport(0,0,width,VRAM_H*s_temp_scale);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_SCISSOR_TEST);
    p_glUseProgram(s_temp_tex_prog);
    /* Held sprites release this sampler before the restore. */
    p_glActiveTexture(PSXGL_TEXTURE0+HOLD_DEPTH_UNIT);
    glBindTexture(GL_TEXTURE_2D,s_restore_tiles.texture);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform1i(s_restore_tiles.enabled,1);
    s_restore_tiles.active=wide_transfer_succeeded();
    if (!s_restore_tiles.active) temporal_restore_tiles_end();
}

static void temporal_draw_underlay_ranges(const TemporalScene *p,int height) {
    for (int i=0;i<p->nc;++i) {
        const TemporalCommand *c=&p->commands[i];
        const TemporalVertexRange range=s_temp_under_ranges[i];
        if (range.count && (!s_temp_fill || c->textured))
            temporal_submit_faces(p,c,height,s_temp_under_vertices+(size_t)range.first*TEXV,range.count,range.first);
    }
}

static int temporal_underlay_near(const TemporalScene *p,const TemporalScene *s,const TemporalCommand *c,
                                  int j,float alpha,int covered,float *draw) {
    if (!(c->semi<0 || (c->textured && c->semi==4)) || !s->onward_ok) return 0;
    const float *source=&p->vertices[(c->first+j)*TEXV];
    double nx[3],ny[3],weight[3];
    for(int k=0;k<3;++k) {
        const float *v=&source[k*TEXV];
        if(!gpu_temporal_camera_project_h(&s->onward,v[20],v[21],v[22],&nx[k],&ny[k],&weight[k]))return 0;
    }
    memcpy(draw,source,3*TEXV*sizeof(float));
    for(int k=0;k<3;++k) {
        float *v=&draw[k*TEXV],after[3];
        if(temporal_near_find(p,c->first+j+k,s,s->camera.shift,-1,nx[k],ny[k],weight[k],v[22],after))
            psx_near_towards(after,1.0f-alpha,&v[20]);
        else psx_near_between(nx[k],ny[k],weight[k],1.0f-alpha,&v[20]);
        if(covered)psx_near_farther(&v[20],TEMP_ORDER_CLEARANCE);
        v[0]=v[20];v[1]=v[21];
    }
    return !s->bounded_turn || gpu_temporal_near_phase_facing(source+20,draw+20,TEXV);
}

static GpuScenePhase temporal_scene_phase(const TemporalScene *before, const TemporalScene *now, float alpha) {
    return gpu_scene_phase(alpha,before->active ? (int64_t)before->scene_tick : -1,now->scene_tick,
        before->active ? before->water_tick : -1,now->water_tick,
        before->active && before->blast_animation ? before->blast_tick : -1,now->blast_animation ? now->blast_tick : -1);
}

/* The same departed triangles are visited below, over and sometimes again for depth. */
static int s_temp_departed[GPU_TEMPORAL_MAX_TRIANGLES];
static int s_temp_departed_end[TEMP_MAX_COMMANDS];
static uint64_t s_temp_departed_scene;

static void temporal_collect_departed(const TemporalScene *p) {
    int count=0;
    for (int i=0;i<p->nc;++i) {
        const TemporalCommand *c=&p->commands[i];
        if (c->mode==GL_TRIANGLES && !c->check) {
            for (int j=0;j<c->count;j+=3)
                if (p->gone[c->first_tri+j/3]) s_temp_departed[count++]=j;
        }
        s_temp_departed_end[i]=count;
    }
    s_temp_departed_scene=s_temp_published;
}

static int temporal_departed_command(const TemporalScene *p,const TemporalScene *s,int i,
                                      float alpha,int covered,float *batch) {
    const TemporalCommand *c=&p->commands[i];
    const int t=c->textured;
    /* A textured batch is keyed 4 when opaque and mode-0 faces share it. */
    const int opaque=c->semi<0 || (t && c->semi==4);
    int kept=0;
    if (!opaque && !covered) return 0;
    for (int at=i?s_temp_departed_end[i-1]:0;at<s_temp_departed_end[i];++at) {
        const int j=s_temp_departed[at];
        const int ti=c->first_tri+j/3;
        const float *source=&p->vertices[(c->first+j)*TEXV];
        float *draw=batch+(size_t)kept*TEXV;
        GpuTemporalTriangle out;
        const GpuTemporalTriangle *was=&p->triangles[ti];
        int show=p->gone[ti];
        if (t && source[19]>3.5f && source[19]<4.5f) {
            if(!temporal_underlay_near(p,s,c,j,alpha,covered,draw))continue;
            kept+=3;
            continue;
        }
        /* Over the scene the old picture of a replaced sprite would ring the new one. A sprite the
         * game dropped has no successor and is carried on. */
        if (was->sprite) show=covered && !temporal_sprite_replaced(s,&p->gone_to[ti]);
        else show=opaque && !(t && source[18]!=0.0f) && (!covered || (was->modelled && show==1));
        if (!show) continue;
        gpu_temporal_lerp(&p->start[ti],&p->gone_to[ti],alpha,&out);
        if (!gpu_temporal_phase_facing(was,&out,s->bounded_turn)) continue;
        memcpy(draw,source,3*TEXV*sizeof(float));
        for (int k=0;k<3;++k) {
            float *v=&draw[k*TEXV];
            v[0]=v[t?20:7]=out.x[k]; v[1]=v[t?21:8]=out.y[k];
            v[t?23:9]=temporal_order(gpu_temporal_lerp_depth(&p->gone_to[ti],&out,k)*(covered?TEMP_ORDER_CLEARANCE:1.0f));
        }
        kept+=3;
    }
    return kept;
}

/* All GL uploads stay on the presenter. The scene lock pins both snapshots through the join. */
typedef struct {
    int capacity, used, indexed, valid;
    size_t index_bytes;
    float alpha;
} TemporalUnderlayBatch;
static struct {
    SDL_Thread *thread;
    SDL_mutex *mutex;
    SDL_cond *changed;
    int stop;
    enum { TEMP_IDLE, TEMP_UNDERLAY, TEMP_OVERLAY } pending;
    TemporalUnderlayBatch batch;
} s_underlay_worker;

static void temporal_pack_underlay(TemporalUnderlayBatch *batch) {
    const TemporalScene *p=&s_temp_prev, *s=&s_temp_curr;
    if (s_temp_departed_scene!=s_temp_published) temporal_collect_departed(p);
    memset(s_temp_under_ranges,0,(size_t)p->nc*sizeof(s_temp_under_ranges[0]));
    for (int i=0;i<p->nc;++i) {
        const int first=i?s_temp_departed_end[i-1]:0;
        const int available=3*(s_temp_departed_end[i]-first);
        if (!available) continue;
        if (available>batch->capacity-batch->used) return;
        float *vertices=s_temp_under_vertices+(size_t)batch->used*TEXV;
        const int count=temporal_departed_command(p,s,i,batch->alpha,0,vertices);
        s_temp_under_ranges[i]=(TemporalVertexRange){batch->used,count};
        batch->used+=count;
    }
    batch->indexed=temporal_underlay_index_prepare(p,s,&batch->index_bytes);
    batch->valid=1;
}

/* A covered draw uses a different depth clearance. Prepare its final Panini vertices while the presenter submits the world. */
static void temporal_pack_overlay(float alpha) {
    const TemporalScene *p=&s_temp_prev,*s=&s_temp_curr;
    const CameraBatchView view=camera_batch_view(s->camera_mode,(float)s->width,s->width*0.5f,0.0f,
        s_temp_view_horizon,s->focal_x,s->focal_y,0.0f,1.0f,1,1);
    int used=0;
    for (int i=0;i<p->nc;++i) {
        const TemporalCommand *c=&p->commands[i];
        /* Stage one input at the far end. Never borrow from the prepared scene or the cached depth restore. */
        const int first=i?s_temp_departed_end[i-1]:0;
        const int available=3*(s_temp_departed_end[i]-first);
        const int offset=2*TEXBATCH_MAXV-available;
        if (used>offset) return;
        float *source=s_temp_scratch+(size_t)offset*TEXV;
        int count=temporal_departed_command(p,s,i,alpha,1,source);
        if (count) {
            float *target=s_temp_scratch+(size_t)used*TEXV;
            CameraBatchBuffer split={.vertices=target,.capacity=(size_t)(offset-used)*TEXV,.borrowed=1};
            const float *vertices=camera_split_batch(&split,source,&count,c->textured,TEXV,&view);
            if (split.warned) return;
            if (vertices==source) memmove(target,source,(size_t)count*TEXV*sizeof(float));
        }
        s_overlay_ranges[i]=(TemporalVertexRange){used,count};
        used+=count;
    }
    s_overlay_ready=1;
}

static int temporal_underlay_worker(void *opaque) {
    (void)opaque;
    SDL_LockMutex(s_underlay_worker.mutex);
    for (;;) {
        while (!s_underlay_worker.pending && !s_underlay_worker.stop)
            SDL_CondWait(s_underlay_worker.changed,s_underlay_worker.mutex);
        if (s_underlay_worker.stop) break;
        SDL_UnlockMutex(s_underlay_worker.mutex);
        if (s_underlay_worker.pending==TEMP_OVERLAY) temporal_pack_overlay(s_underlay_worker.batch.alpha);
        else temporal_pack_underlay(&s_underlay_worker.batch);
        SDL_LockMutex(s_underlay_worker.mutex);
        s_underlay_worker.pending=TEMP_IDLE;
        SDL_CondBroadcast(s_underlay_worker.changed);
    }
    SDL_UnlockMutex(s_underlay_worker.mutex);
    return 0;
}

static void temporal_underlay_stop(void) {
    if (s_underlay_worker.thread) {
        SDL_LockMutex(s_underlay_worker.mutex);
        s_underlay_worker.stop=1;
        SDL_CondBroadcast(s_underlay_worker.changed);
        SDL_UnlockMutex(s_underlay_worker.mutex);
        SDL_WaitThread(s_underlay_worker.thread,NULL);
    }
    if (s_underlay_worker.changed) SDL_DestroyCond(s_underlay_worker.changed);
    if (s_underlay_worker.mutex) SDL_DestroyMutex(s_underlay_worker.mutex);
    memset(&s_underlay_worker,0,sizeof s_underlay_worker);
}

static void temporal_underlay_start(void) {
    const char *enabled=getenv("PSX_GL_PARALLEL_UNDERLAY");
    if (s_underlay_worker.thread || (enabled && *enabled=='0')) return;
#ifdef PSX_SDL3
    if (SDL_GetNumLogicalCPUCores()<6) return;
#else
    if (SDL_GetCPUCount()<6) return;
#endif
    s_underlay_worker.mutex=SDL_CreateMutex();
    s_underlay_worker.changed=SDL_CreateCond();
    if (s_underlay_worker.mutex && s_underlay_worker.changed)
        s_underlay_worker.thread=SDL_CreateThread(temporal_underlay_worker,"psx-gl-underlay",NULL);
    if (!s_underlay_worker.thread) temporal_underlay_stop();
}

static int temporal_underlay_dispatch(float alpha) {
    const TemporalScene *s=&s_temp_curr,*p=&s_temp_prev;
    s_underlay_worker.batch.valid=0;
    if (!s_underlay_worker.thread || s->mesh_stats.departed_faces<128 || p->width!=s->width ||
        p->scale!=s->scale || !p->active || s_mesh_view || s_zbuffer_oracle) return 0;
    const int capacity=temporal_underlay_reserve(s);
    if (!capacity) return 0;
    SDL_LockMutex(s_underlay_worker.mutex);
    s_underlay_worker.batch=(TemporalUnderlayBatch){.capacity=capacity,.alpha=alpha};
    s_underlay_worker.pending=TEMP_UNDERLAY;
    SDL_CondBroadcast(s_underlay_worker.changed);
    SDL_UnlockMutex(s_underlay_worker.mutex);
    return 1;
}

static void temporal_underlay_join(void) {
    SDL_LockMutex(s_underlay_worker.mutex);
    while (s_underlay_worker.pending) SDL_CondWait(s_underlay_worker.changed,s_underlay_worker.mutex);
    SDL_UnlockMutex(s_underlay_worker.mutex);
}

static void temporal_underlay(float alpha,int covered) {
    const TemporalScene *p=&s_temp_prev, *s=&s_temp_curr;
    if (!s->mesh_stats.departed_faces || p->width!=s->width || p->scale!=s->scale) return;
    s_temp_fade_nearer=covered ? TEMP_ORDER_CLEARANCE : 1.0f;
    const int blast = p->blast_animation || s->blast_animation;
    const GpuScenePhase phase = temporal_scene_phase(p,s,alpha);
    if (blast) { p_glUseProgram(s_temp_tex_prog); p_glUniform1f(s_temp_uBlastBefore,phase.departing); }
    glDepthFunc(temporal_prior_depth(covered));
    glDepthMask(covered ? GL_FALSE : GL_TRUE);
    if (covered) glDepthRange(TEMP_ORDER_OVER_NEAREST,1.0);
    s_temp_scene_depth=!covered; s_temp_underlaying=1;
    const float moved=s_temp_sky_moved;
    s_temp_sky_moved=s->sky_frame[3]+moved-p->sky_frame[3];
    if (s_world_depth && !covered) glDepthMask(GL_FALSE);  /* last frame's faces must not stand in the way of this frame's */
    if (s_temp_fill && s_temp_under_cached) {
        const int probe=temporal_restore_probe(p,s->height);
        if (probe && s_temp_visibility.automatic && !temporal_restore_faces_begin(p)) temporal_restore_tiles_begin();
        temporal_draw_underlay_ranges(p,s->height);
        temporal_restore_faces_end();
        if (s_restore_tiles.active) temporal_restore_tiles_end();
        if (probe && s_temp_visibility.id) s_temp_visibility.end();
        else if(probe){
            p_glUseProgram(s_temp_tex_prog);
            glDisable(0x3000 /* GL_CLIP_DISTANCE0 */);
            p_glUniform1i(s_temp_probe.enabled,0);
        }
        goto finish;
    }
    if (covered && s_overlay_ready) {
        s_overlay_drawing=1;
        for (int i=0;i<p->nc;++i) {
            const TemporalVertexRange r=s_overlay_ranges[i];
            if (r.count) temporal_submit(p,&p->commands[i],s->height,s_temp_scratch+(size_t)r.first*TEXV,r.count);
        }
        s_overlay_drawing=0;
        goto finish;
    }
    if (s_temp_departed_scene!=s_temp_published) temporal_collect_departed(p);
    int capacity=!covered && !s_temp_fill ? temporal_underlay_reserve(s) : 0;
    TemporalUnderlayBatch *packed=&s_underlay_worker.batch;
    int used=0;
    size_t index_bytes=0;
    if (capacity && packed->valid && packed->alpha==alpha) {
        packed->valid=0;
        used=packed->used;
        index_bytes=packed->index_bytes;
        s_temp_under_camera_active=packed->indexed;
        goto upload;
    }
    if (capacity) memset(s_temp_under_ranges,0,(size_t)p->nc*sizeof(s_temp_under_ranges[0]));
draw_commands:
    for (int i=0;i<p->nc;++i) {
        const TemporalCommand *c=&p->commands[i];
        float *batch=capacity && c->count<=capacity-used ? s_temp_under_vertices+(size_t)used*TEXV : s_temp_under;
        const int kept=temporal_departed_command(p,s,i,alpha,covered,batch);
        if (!kept) continue;
        if (capacity) {
            if (kept>capacity-used) {
                capacity=0;
                goto draw_commands;
            }
            s_temp_under_ranges[i]=(TemporalVertexRange){used,kept};
            if(batch==s_temp_under)memcpy(s_temp_under_vertices+(size_t)used*TEXV,batch,(size_t)kept*TEXV*sizeof(float));
            used+=kept;
        } else temporal_submit(p,c,s->height,s_temp_under,kept);
    }
    if (capacity) {
        s_temp_under_camera_active=temporal_underlay_index_prepare(p,s,&index_bytes);
upload:
        if (index_bytes && !temporal_index_stream_write(&s_temp_departed_stream,s_temp_under_camera_vao,
                                                        s_temp_under_indices.storage.vertices,index_bytes)) {
            p_glBindVertexArray(s_temp_under_camera_vao);
            p_glBindBuffer(PSXGL_ARRAY_BUFFER,s_temp_under_camera_vbo);
            p_glBufferData(PSXGL_ARRAY_BUFFER,(ptrdiff_t)index_bytes,s_temp_under_indices.storage.vertices,PSXGL_STREAM_DRAW);
        }
        /* Indexed ranges already live in the camera VBO. Keep original offsets for all remaining draws. */
        if(s_temp_under_camera_active) {
            used=0;
            for(int i=p->nc-1;i>=0;--i) {
                const TemporalVertexRange range=s_temp_under_ranges[i];
                if(range.count && s_temp_under_camera_known[i]!=2) {
                    used=range.first+range.count;
                    break;
                }
            }
        }
        if (used) {
            p_glBindBuffer(PSXGL_ARRAY_BUFFER,s_temp_under_vbo);
            p_glBufferData(PSXGL_ARRAY_BUFFER,(ptrdiff_t)used*TEXV*sizeof(float),s_temp_under_vertices,PSXGL_STREAM_DRAW);
        }
        if ((index_bytes || used) && !wide_transfer_succeeded()) {
            temporal_upload_context_ready();
            if (index_bytes) camera_index_release(&s_temp_under_indices);
            capacity=0;
            s_temp_under_camera_active=0;
            goto draw_commands;
        }
        if (s_interp_diag) s_temp_under_index_bytes+=index_bytes;
        s_temp_under_cached=1;
        temporal_draw_underlay_ranges(p,s->height);
    }
finish:
    if (blast) { p_glUseProgram(s_temp_tex_prog); p_glUniform1f(s_temp_uBlastBefore,phase.current); }
    s_temp_sky_moved=moved;
    glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE); glDepthRange(0.0,1.0);
    s_temp_scene_depth=1; s_temp_underlaying=0;
    s_temp_fade_nearer=1.0f;
}
static void temporal_prepare_command(const TemporalScene *s, const TemporalCommand *c, float alpha, int first_world,
                                     int last_world, float *scratch, int reused) {
    const int t = c->textured;
    const float *source = s->vertices + (size_t)c->first * TEXV;
    if (!reused) {
        memcpy(scratch, source, (size_t)c->count * TEXV * sizeof(float));
    } else {
        for (int j = 0; j < c->count; ++j) {
            float *v = scratch + j * TEXV;
            const float *original = source + j * TEXV;
            memcpy(v, original, (t ? 4u : 2u) * sizeof(float));
            memcpy(v + (t ? 20 : 7), original + (t ? 20 : 7), (t ? 4u : 3u) * sizeof(float));
        }
    }
    /* The panorama on its way from where it stood a frame earlier. A free edge moves, so does an end carried outward with
     * the opening the world turns with. An end carried inward slides its texture by the frame's want and that way. */
    if (t && c->mode==GL_TRIANGLES && s->backdrop) for (int j=0;j+2<c->count;j+=3) {
        const float moved=(1.0f-alpha)*s->backdrop_back;
        float *v=&scratch[j*TEXV], low=v[2], high=v[2];
        if (!(v[19]<-1.5f)) continue;
        for (int k=1;k<3;++k) { if (v[k*TEXV+2]<low) low=v[k*TEXV+2]; if (v[k*TEXV+2]>high) high=v[k*TEXV+2]; }
        for (int k=0;k<3;++k) {
            float *corner=v+k*TEXV;
            if (corner[19]>-2.5f) { corner[0]=corner[20]=corner[0]+moved; continue; }
            const int end=corner[19]<-3.5f;
            const int any=sky_finds(&s->sky,corner[8],corner[9],corner[14],corner[15],corner[12],
                                   s->sky_frame[3]+s_temp_sky_moved,corner[27],s->focal_scale);
            const float room=any ? 1.0e6f : psx_ws_screen_tile_room(corner[2],s->backdrop_column,end);
            float carried=0.0f;
            if (end ? moved>0.0f : moved<0.0f) {
                /* Past the texels its column has beyond the end the tile's texture would stretch. */
                const float spare=(room-(end ? corner[22] : -corner[22]))*s->backdrop_scale;
                const float extra=(TEMP_BACKDROP_END_CARRY-1.0f)*fabsf(moved);
                carried=moved+(moved>0.0f ? 1.0f : -1.0f)*(spare>0.0f ? fminf(extra,spare) : 0.0f);
            }
            corner[0]=corner[20]=corner[0]+carried;
            corner[2]+=psx_ws_screen_tile_slide(0.0f,moved-carried-corner[22]*s->backdrop_scale,s->backdrop_scale,end,
                                                room,any ? 1.0e6f : high-low>1.0f ? high-low-1.0f : 0.0f);
            corner[22]=0.0f;
        }
    }
    if (c->mode==GL_TRIANGLES) for (int j=0;j<c->count;j+=3) {
        int ti=c->first_tri+j/3;
        const GpuTemporalTriangle *now=&s->triangles[ti];
        if (!t && source[j*TEXV+6]<-.5f) {
            const float current=source[j*TEXV+6];
            const float previous=s_temp_prev.psionic_flash[source[j*TEXV+3]>0.f];
            const int paired=s_temp_prev.active && previous<-.5f && gpu_scene_elapsed(s_temp_prev.scene_tick,s->scene_tick)>0;
            const float tint=paired?previous+alpha*(current-previous):current;
            for (int k=0;k<3;++k) scratch[(j+k)*TEXV+6]=tint;
        }
        for (int k=0;k<3;++k)
            scratch[(j+k)*TEXV+(t?23:9)]=
                now->world && now->depth[k]>0.0f ? temporal_order(now->depth[k])
                : ti<first_world ? TEMP_ORDER_FAR : TEMP_ORDER_NEAR;
        /* Under the depth test what has no depth is far, as on the real frames, unless nothing of the world follows it. */
        if (s_world_depth && (now->world || ti<last_world))
            for (int k=0;k<3;++k)
                if (!(now->world && now->depth[k]>0.0f)) scratch[(j+k)*TEXV+(t?23:9)]=TEMP_ORDER_FAR;
        if (!now->world) continue;
        if (t && scratch[j*TEXV+19]>3.5f && scratch[j*TEXV+19]<4.5f) {
            /* A near face's corner comes from where the frame before had the same point of the level, or by the camera: all three or none. */
            double nx[3], ny[3], weight[3];
            int carried=s->camera.inliers>=GPU_TEMPORAL_CAMERA_MIN_INLIERS;
            for (int k=0;k<3 && carried;++k) {
                const float *v=&scratch[(j+k)*TEXV];
                carried=gpu_temporal_camera_project_h(&s->camera,v[20],v[21],v[22],&nx[k],&ny[k],&weight[k]);
            }
            for (int k=0;k<3 && carried;++k) {
                float *v=&scratch[(j+k)*TEXV], before[3];
                double shared_x, shared_y, shared_weight;
                if (gpu_temporal_near_share(&s->from[ti],k,&shared_x,&shared_y,&shared_weight))
                    psx_near_between(shared_x,shared_y,shared_weight,alpha,&v[20]);
                else if (temporal_near_find(s,c->first+j+k,&s_temp_prev,s->camera.shift,1,nx[k],ny[k],weight[k],v[22],before))
                    psx_near_towards(before,alpha,&v[20]);
                else psx_near_between(nx[k],ny[k],weight[k],alpha,&v[20]);
                v[0]=v[20]; v[1]=v[21];
            }
            if (s->bounded_turn && (!carried ||
                !gpu_temporal_near_phase_facing(source+j*TEXV+20,scratch+j*TEXV+20,TEXV))) {
                for (int k=0;k<3;++k) {
                    float *v=&scratch[(j+k)*TEXV];
                    psx_near_hide(v+20);
                    v[0]=v[1]=0.0f;
                }
            }
            continue;
        }
        GpuTemporalTriangle out;
        gpu_temporal_lerp(&s->from[ti],now,alpha,&out);
        const int facing=gpu_temporal_phase_facing(now,&out,s->bounded_turn);
        if (!facing && s->bounded_turn) {
            for (int k=0;k<3;++k) {
                float *v=&scratch[(j+k)*TEXV];
                v[0]=v[t?20:7]=now->x[0];
                v[1]=v[t?21:8]=now->y[0];
                if (t) v[22]=now->q[0];
            }
            continue;
        }
        for (int k=0;k<3;++k) {
            float *v=&scratch[(j+k)*TEXV];
            v[0]=v[t?20:7]=out.x[facing?k:0]; v[1]=v[t?21:8]=out.y[facing?k:0];
            if (t) v[22]=out.q[k];
            if (now->depth[k]>0.0f) v[t?23:9]=temporal_order(gpu_temporal_lerp_depth(now,&out,k));
        }
    } else for (int j=0;j<c->count;++j)
        scratch[j*TEXV+9]=c->first_tri<=first_world || (s_world_depth && c->first_tri<=last_world)
            ? TEMP_ORDER_FAR : TEMP_ORDER_NEAR;
}

/* This command's prepared vertex data is independent of alpha. Near faces and panorama edges keep their own path. */
static int temporal_command_invariant(const TemporalScene *s, const TemporalCommand *c) {
    if (!c->textured && (s->psionic_flash[0] || s->psionic_flash[1])) return 0;
    if (c->textured) for (int j=0;j<c->count;++j) {
        const float flags=s->vertices[(size_t)(c->first+j)*TEXV+19];
        if (flags < -1.5f || (flags > 3.5f && flags < 4.5f)) return 0;
    }
    if (c->mode != GL_TRIANGLES) return 1;
    for (int j=0;j<c->count;j+=3) {
        const int ti=c->first_tri+j/3;
        const GpuTemporalTriangle *now=&s->triangles[ti], *before=&s->from[ti];
        if (!now->world) continue;
        for (int k=0;k<3;++k)
            if (before->w[k]!=0.0f || now->w[k]!=0.0f || before->x[k]!=now->x[k] ||
                before->y[k]!=now->y[k] || before->q[k]!=now->q[k]) return 0;
    }
    return 1;
}

static GLuint s_reuse_fbo;
static TemporalDamage s_reuse_damage;
static uint64_t s_reuse_tested,s_reuse_damage_ok;
static uint64_t s_reuse_near_rejected,s_reuse_departed_rejected,s_reuse_large_rejected;

/* Bound a moving primitive over its entire interval, with the positive-denominator projection's conservative envelope. */
static int temporal_damage_face(const TemporalScene *s, const GpuTemporalTriangle *before,
                                const GpuTemporalTriangle *now, int corrected, TemporalDamage *damage) {
    double left=INFINITY, top=INFINITY, right=-INFINITY, bottom=-INFINITY;
    for (int end=0;end<2;++end) {
        const GpuTemporalTriangle *face=end ? now : before;
        for (int k=0;k<3;++k) {
            const double weight=face->w[k]!=0.0f ? face->w[k] : 1.0;
            if (!(weight>0.25)) return 0;
            const double x=face->x[k]/weight, y=face->y[k]/weight;
            if (!isfinite(x) || !isfinite(y)) return 0;
            left=fmin(left,x);right=fmax(right,x);top=fmin(top,y);bottom=fmax(bottom,y);
        }
    }
    const PsxCameraProjection lens=view_lens(s->camera_mode,(float)s->width,s->centre_y,s->focal_x,s->focal_y);
    if (corrected && view_lens_active(lens)) {
        PsxCameraRect rect={left,top,right,bottom};
        if(!psx_camera_rect_bound(lens,s->width*0.5,s->centre_y,s->focal_x,s->focal_y,&rect))return 0;
        left=rect.left;top=rect.top;right=rect.right;bottom=rect.bottom;
    }
    const int width=s->width*s->scale,height=s->height*s->scale;
    /* Include the widest grown rim and the rasterizer's sample alignment. */
    const int l=(int)fmax(0.0,fmin(width,floor((left-4)*s->scale)));
    const int r=(int)fmax(0.0,fmin(width,ceil((right+4)*s->scale)));
    const int t=(int)fmax(0.0,fmin(height,floor((top-4)*s->scale)));
    const int b=(int)fmax(0.0,fmin(height,ceil((bottom+4)*s->scale)));
    if (l>=r || t>=b) return 1;
    if (!damage->set) *damage=(TemporalDamage){l,t,r,b,1};
    else {
        if(l<damage->left)damage->left=l;if(r>damage->right)damage->right=r;
        if(t<damage->top)damage->top=t;if(b>damage->bottom)damage->bottom=b;
    }
    return 1;
}

static int temporal_prepared_motion(const float *a,const float *b,int textured,float floor) {
    for(int k=0;k<3;++k)for(int field=0;field<TEXV;++field) {
        const int position=field<2 || field==(textured?20:7) || field==(textured?21:8);
        const float first=a[k*TEXV+field],last=b[k*TEXV+field];
        if(position ? !(fabsf(first-last)<=floor) : first!=last)return 1;
    }
    return 0;
}

static int temporal_damage_scene(const TemporalScene *s, TemporalDamage *damage) {
    const TemporalScene *p=&s_temp_prev;
    memset(damage,0,sizeof *damage);
    if (!s->camera.stationary || !p->active || !gte_pose_same_projection(&p->draw_pose,&s->draw_pose) ||
        p->night_view.yaw_sine!=s->night_view.yaw_sine || p->night_view.yaw_cosine!=s->night_view.yaw_cosine ||
        p->centre_y!=s->centre_y || s->sky_back!=0.0f || s->backdrop_back!=0.0f ||
        s_msaa>=2 || s_mesh_view || s_uv_view || s_zbuffer_oracle ||
        s->archive_terminal || p->archive_terminal || s->water_tick!=-1 || p->water_tick!=-1 ||
        s->blast_animation || p->blast_animation || s->night_view.smoke_tick>=0 || p->night_view.smoke_tick>=0)
        return 0;
    if (s->night_view.view>=0 || s->night_view.atmosphere>0) {
#ifdef PSX_HAS_GAME_HOST
        if (!(s->night_view.camera[3]==PSX_ROOFTOPS_SKY && s->night_view.atmosphere==3)) return 0;
#else
        return 0;
#endif
    }
    const float floor=1.0f/(256.0f*s->scale);
    int first_world=0,last_world=-1;
    while(first_world<s->nt && !s->triangles[first_world].world)++first_world;
    for(int i=s->nc-1;i>=0 && last_world<0;--i)
        if(s->commands[i].mode==GL_TRIANGLES)
            last_world=gpu_temporal_last_ordinary_world(s->triangles,s->commands[i].first_tri,
                                                        s->commands[i].count/3,s->commands[i].supp);
    for (int i=0;i<s->nc;++i) {
        const TemporalCommand *c=&s->commands[i];
        if (c->mode!=GL_TRIANGLES) continue;
        int near_checked=0;
        for (int j=0;j<c->count;j+=3) {
            const int ti=c->first_tri+j/3;
            const GpuTemporalTriangle *now=&s->triangles[ti], *before=&s->from[ti];
            if (!now->world) continue;
            const float flags=s->vertices[(c->first+j)*TEXV+(c->textured?19:6)];
            if(flags>3.5f && flags<4.5f) {
                if(!near_checked) {
                    temporal_prepare_command(s,c,0.0f,first_world,last_world,s_temp_scratch,0);
                    temporal_prepare_command(s,c,1.0f,first_world,last_world,s_temp_under,0);
                    near_checked=1;
                }
                if(temporal_prepared_motion(s_temp_scratch+j*TEXV,s_temp_under+j*TEXV,c->textured,floor)) {
                    ++s_reuse_near_rejected;return 0;
                }
                continue;
            }
            int changed=0;
            for(int k=0;k<3;++k)
                changed|=before->w[k]!=0.0f || before->q[k]!=now->q[k] ||
                    !(fabsf(before->x[k]-now->x[k])<=floor) || !(fabsf(before->y[k]-now->y[k])<=floor);
            if (changed && !temporal_damage_face(s,before,now,flags>0.5f,damage)) return 0;
        }
    }
    if(s->raster_stationary && !damage->set) {
        if(s->mesh_stats.departed_faces) for(int i=0;i<p->nc;++i) {
            const TemporalCommand *c=&p->commands[i];
            if(c->mode!=GL_TRIANGLES || !c->textured || c->check)continue;
            for(int j=0;j<c->count;j+=3) {
                if(!p->gone[c->first_tri+j/3])continue;
                const float flags=p->vertices[(c->first+j)*TEXV+19];
                if(!(flags>3.5f && flags<4.5f))continue;
                float a[3*TEXV],b[3*TEXV];
                const int first=temporal_underlay_near(p,s,c,j,0.0f,0,a);
                const int last=temporal_underlay_near(p,s,c,j,1.0f,0,b);
                if(first!=last || (first && temporal_prepared_motion(a,b,1,floor)))return 0;
            }
        }
        /* A held world face is not movement by itself; an unpaired moving actor still needs its path. */
        if(s->mesh_stats.departed_faces) for(int i=0;i<p->nt;++i) {
            if(!p->gone[i] || !p->triangles[i].sprite || temporal_sprite_replaced(s,&p->gone_to[i]))continue;
            for(int k=0;k<3;++k) {
                const GpuTemporalTriangle *a=&p->start[i],*b=&p->gone_to[i];
                const float aw=a->w[k]!=0.0f?a->w[k]:1.0f,bw=b->w[k]!=0.0f?b->w[k]:1.0f;
                if(!(aw>0.25f && bw>0.25f) ||
                   !(fabsf(a->x[k]/aw-b->x[k]/bw)<=floor) || !(fabsf(a->y[k]/aw-b->y[k]/bw)<=floor))return 0;
            }
        }
        return 1;
    }
    if (s->mesh_stats.departed_faces) {
        for(int i=0;i<p->nc;++i) {
            const TemporalCommand *c=&p->commands[i];
            if(c->mode!=GL_TRIANGLES)continue;
            for(int j=0;j<c->count;j+=3) {
                const int ti=c->first_tri+j/3;
                if(!p->gone[ti])continue;
                const GpuTemporalTriangle *was=&p->triangles[ti];
                const float *source=&p->vertices[(c->first+j)*TEXV];
                const float flags=p->vertices[(c->first+j)*TEXV+(c->textured?19:6)];
                if(c->check)continue;
                if(flags>3.5f && flags<4.5f) {
                    if(c->semi<0 || (c->textured && c->semi==4)) {++s_reuse_departed_rejected;return 0;}
                    continue;
                }
                if(was->sprite && temporal_sprite_replaced(s,&p->gone_to[ti]))continue;
                if(!was->sprite && !(c->semi<0 || (c->textured && c->semi==4)))continue;
                if(!was->sprite && c->textured && source[18]!=0.0f)continue;
                if(!temporal_damage_face(s,&p->start[ti],&p->gone_to[ti],flags>0.5f,damage)) {
                    ++s_reuse_departed_rejected;return 0;
                }
            }
        }
    }
    if(damage->set && (int64_t)(damage->right-damage->left)*(damage->bottom-damage->top)*5 >=
        (int64_t)s->width*s->height*s->scale*s->scale*3) { ++s_reuse_large_rejected;return 0; }
    return 1;
}

static void temporal_reuse_detach(void) {
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER,s_reuse_fbo);
    p_glFramebufferTexture2D(PSXGL_READ_FRAMEBUFFER,PSXGL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,0,0);
    p_glFramebufferTexture2D(PSXGL_READ_FRAMEBUFFER,PSXGL_DEPTH_STENCIL_ATTACHMENT,GL_TEXTURE_2D,0,0);
}

static int temporal_reuse_read(const InterpPicture *picture) {
    if (!picture->has_depth || !picture->depth || !picture->color || !wide_transfer_ready()) return 0;
    if (!s_reuse_fbo) p_glGenFramebuffers(1,&s_reuse_fbo);
    if (!s_reuse_fbo) return 0;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_reuse_fbo);
    p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER,PSXGL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,picture->color,0);
    p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER,PSXGL_DEPTH_STENCIL_ATTACHMENT,GL_TEXTURE_2D,picture->depth,0);
    glDrawBuffer(PSXGL_COLOR_ATTACHMENT0);glReadBuffer(PSXGL_COLOR_ATTACHMENT0);
    const int ready=p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER)==PSXGL_FRAMEBUFFER_COMPLETE && wide_transfer_succeeded();
    if(!ready)temporal_reuse_detach();
    return ready;
}

static int temporal_reuse_plan(const TemporalScene *s,const InterpPicture *picture) {
    if(!s_geometry_correction || s_msaa>=2 || s_mesh_view || s_uv_view || s_zbuffer_oracle) return 0;
    if (s_reuse_capture!=s_temp_published) {
        s_reuse_capture=s_temp_published;s_reuse_plan=0;
        if(s->camera.stationary)++s_reuse_tested;
        if (!picture->has_depth || picture->w!=s->width*s->scale || picture->h!=s->height*s->scale ||
            !temporal_damage_scene(s,&s_reuse_damage)) return 0;
        ++s_reuse_damage_ok;
        /* Ambient sky animation advances on the native raster when nothing visible moves. */
        s_reuse_plan=(s->raster_stationary && !s_reuse_damage.set) ||
            (s->night_view.view<0 && s->night_view.atmosphere<=0);
    }
    return s_reuse_plan;
}

static int temporal_copy_retained(const InterpPicture *picture) {
    if (!temporal_reuse_read(picture)) return 0;
    glDisable(GL_SCISSOR_TEST);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER,s_reuse_fbo);
    p_glBindFramebuffer(PSXGL_DRAW_FRAMEBUFFER,s_temp_fbo);
    p_glBlitFramebuffer(0,0,picture->w,picture->h,0,0,picture->w,picture->h,
                        GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT,GL_NEAREST);
    temporal_reuse_detach();
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_temp_fbo);
    return wide_transfer_succeeded();
}

static int temporal_incomplete(int expired) {
    s_temp_damage_clip.set=0;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,0);
    p_glBindVertexArray(0); p_glUseProgram(0);
    glDisable(GL_STENCIL_TEST); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
    return expired ? -1 : 0;
}

static int temporal_present_retained(const InterpPicture *picture,float alpha,int lx,int ly,int lw,int lh,uint64_t expires) {
    s_temp_shown_stats=s_temp_curr.mesh_stats;s_temp_shown_faces=s_temp_curr.nt;
    const float ix=0.5f*s_interp_scale/picture->w,iy=0.5f*s_interp_scale/picture->h;
    if (temporal_expired(expires)) return temporal_incomplete(1);
    ddgi_present_between(&s_temp_prev.ddgi,&s_temp_curr.ddgi,alpha);
    if (temporal_expired(expires)) return temporal_incomplete(1);
    gz_begin_at(1,GZ_SHADE);
    const int shaded=ssao_draw(&s_ssao_thread,s_interp_thread_vao,0,picture->depth,picture->color,picture->glow,
                               picture->w,picture->h,ix,iy,1-ix,1-iy,s_interp_scale,picture->linear,
                               lx,ly,lw,lh,picture->horizon,picture->focal_x,picture->focal_y,picture->camera_mode,
                               picture->teleport_warp || s_interp_picture[s_interp_prev].teleport_warp,s_interp_captures,expires);
    gz_end_at(1);
    if (shaded<0) return temporal_incomplete(1);
    if (!shaded) {
        if (temporal_expired(expires)) return temporal_incomplete(1);
        glDisable(GL_SCISSOR_TEST);glDisable(GL_STENCIL_TEST);glDisable(GL_BLEND);glDisable(GL_DEPTH_TEST);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        const int grown=aa_begin(1,picture->h,1,lx,ly,lw,lh);
        p_glActiveTexture(PSXGL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,picture->color);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,picture->linear?GL_LINEAR:GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,picture->linear?GL_LINEAR:GL_NEAREST);
        p_glUseProgram(s_temp_present_prog);p_glUniform4f(s_temp_present_uv_rect,ix,iy,1-ix,1-iy);
        p_glBindVertexArray(s_interp_thread_vao);glDrawArrays(GL_TRIANGLES,0,3);
        p_glBindVertexArray(0);p_glUseProgram(0);
        aa_end(1,s_interp_thread_vao,grown,1,lx,ly,lw,lh);
    }
    ++s_temp_static_reuses;
    return 1;
}

static void temporal_reuse_release_context(void) {
    if(s_reuse_fbo)p_glDeleteFramebuffers(1,&s_reuse_fbo);
    s_reuse_fbo=0;s_reuse_capture=UINT64_MAX;s_reuse_plan=0;s_temp_partial_base.valid=0;
    s_temp_damage_clip.set=0;
}

/* Stack lifetime ties the CPU batch to one presentation attempt under the scene lock. */
struct TemporalBatch {
    uint64_t prepare_ticks,index_ticks,upload_ticks;
    size_t bytes;
    float alpha;
    int first_world,last_world,prepared,indexed;
};

static void temporal_batch_view(const TemporalScene *s,float alpha,TemporalBatch *batch) {
    int first_world,last_world;
    s_temp_sky_moved=(1.0f-alpha)*s->sky_back;
    s_temp_view_horizon=gpu_scene_horizon(s_temp_prev.active && s_temp_prev.camera_mode==s->camera_mode,
                                          s_temp_prev.centre_y,s->centre_y,alpha);
    for (first_world=0;first_world<s->nt && !s->triangles[first_world].world;++first_world) {}
    last_world=-1;
    for (int i=s->nc-1;i>=0 && last_world<0;--i) {
        const TemporalCommand *c=&s->commands[i];
        if (c->mode==GL_TRIANGLES)
            last_world=gpu_temporal_last_ordinary_world(s->triangles,c->first_tri,c->count/3,c->supp);
    }
    batch->first_world=first_world;
    batch->last_world=last_world;
}

static void temporal_prepare_batch(const TemporalScene *s,float alpha,int first_world,int last_world,
                                   TemporalBatch *batch,const PsxLivePresentation *early) {
    const int prepared = temporal_scene_stream_begin(s);
    if (prepared) {
        uint64_t measured=s_interp_diag ? SDL_GetPerformanceCounter() : 0;
        for (int i = 0; i < s->nc; ++i) {
            const TemporalCommand *c = &s->commands[i];
            float *vertices = (float *)s_temp_prepared.data + (size_t)c->first * TEXV;
            if (!s_temp_stream_reused) s_temp_command_invariant[i]=(uint8_t)temporal_command_invariant(s,c);
            else if (s_temp_command_invariant[i]) {
                if (s_interp_diag) s_temp_invariant_vertices+=c->count;
                continue;
            }
            temporal_prepare_command(s, c, alpha, first_world, last_world, vertices, s_temp_stream_reused);
        }
        if (measured) {
            const uint64_t now=SDL_GetPerformanceCounter(); batch->prepare_ticks=now-measured; measured=now;
        }
        batch->indexed=temporal_build_indices(s,first_world,&batch->bytes,early);
        if (measured) batch->index_ticks=SDL_GetPerformanceCounter()-measured;
    }
    batch->prepared=prepared;
    batch->alpha=alpha;
}

/* A sky dissolve still reads the background even when the material writes opaque depth. */
static int temporal_seed_depth(const TemporalScene *s,int first_world,int last_mask_test,uint64_t expires) {
    if (!s_temp_camera_active || !s_temp_marked || !s_temp_solid_prog || !s_world_depth ||
        !(s_ssao || (s_sprite_hold && s_geometry_correction)) ||
        s_temp_samples>=2 || s_temp_damage_clip.set || last_mask_test>=0 ||
        s_temp_tex_prog!=s_temp_nearest_prog || (s_edge_sky && edge_dissolving())) return 0;
    const uint64_t revision=atomic_load(&s_depth_coverage_fade_revision);
    if (!revision) return 0;
    int drawn=0;
    for (int i=s->nc-1;i>=0;--i) {
        const TemporalCommand *c=&s->commands[i];
        if (s_temp_camera_known[i]!=2 || !temporal_index_eligible(c,first_world) ||
            c->first_tri<=first_world || c->mask || (c->semi>=0 && c->semi!=4) ||
            c->coverage_revision!=revision) continue;
        const CameraIndexDraw *draw=&s_temp_camera_draws[i];
        const int top=c->sy>0 ? c->sy : 0;
        const int bottom=c->sy+c->sh<s->height ? c->sy+c->sh : s->height;
        if (!draw->solid_count || bottom<=top) continue;
        if (temporal_expired(expires)) break;
        if (!drawn) {
            glDisable(GL_STENCIL_TEST);
            glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
            glDepthFunc(GL_LEQUAL);
            p_glUseProgram(s_temp_solid_prog);
            temporal_common_uniforms(&s_temp_solid_uniforms,s);
            p_glUniform4f(s_temp_solid_uniforms.options,0,0,s->tint,0);
            drawn=1;
        }
        temporal_scissor(0,top*s->scale,s->width*s->scale,(bottom-top)*s->scale);
        p_glBindVertexArray(draw->buffer==&s_temp_static_indices ? s_temp_static_camera_vao : s_temp_current_stream.draw_vao);
        camera_draw_elements(draw->buffer,GL_TRIANGLES,draw->depth_index,draw->solid_count);
    }
    if (drawn) {
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        glDepthFunc(GL_ALWAYS);
        temporal_scissor(0,0,s->width*s->scale,s->height*s->scale);
    }
    return drawn;
}

/* A canceled draw still owns its sampled pictures until the presenter fences it. */
static int temporal_present(float alpha,int lx,int ly,int lw,int lh,uint64_t expires,TemporalBatch *batch) {
    TemporalScene *s=&s_temp_curr;
    int underlaid=0;
    s_temp_damage_clip.set=0;
    PsxTemporalTargetLayout layout;
    if (s->bounded_turn && alpha!=1.0f && !(alpha>=0.25f && alpha<=0.75f)) return 0;
    if (!s->active || !s->moving ||
        !psx_temporal_target_layout(s->width,s->height,s->scale,VRAM_H,s_temp_compact,&layout) ||
        !temporal_target(s->width,s->height,s->scale,&layout)) return 0;
    if (batch->alpha!=alpha) *batch=(TemporalBatch){0};
    if (!batch->prepared) temporal_batch_view(s,alpha,batch);
    const int first_world=batch->first_world,last_world=batch->last_world;
    temporal_select_texture(s);
    s_temp_restore_uniforms.sky_scene=NULL;
    s_temp_uniforms[1].sky_scene=s_temp_clear_uniforms.sky_scene=NULL;
    s_temp_world_depth_uniforms.sky_scene=s_temp_sprite_uniforms.sky_scene=NULL;
    if (s_interp_picture[s_interp_cur].ready && !s_interp_picture[s_interp_cur].copy_observed)
        gz_wait(1,s_interp_picture[s_interp_cur].ready);
    const InterpPicture *retained=&s_interp_picture[s_interp_cur];
    const int reuse=alpha<1.0f && temporal_reuse_plan(s,retained);
    if (reuse && !s_reuse_damage.set) return temporal_present_retained(retained,alpha,lx,ly,lw,lh,expires);
    const int use_msaa=temporal_ms_ready(s->height);
    const TemporalDamage damage=s_reuse_damage;
    const uint64_t partial_error_revision=reuse?atomic_load(&s_wide_error_revision):0;
    const int reuse_base=reuse && damage.set && !use_msaa && s_temp_partial_base.valid &&
        s_temp_partial_base.capture==s_interp_captures && s_temp_partial_base.scene==s_temp_published &&
        s_temp_partial_base.error_revision==partial_error_revision &&
        s_temp_partial_base.fbo==s_temp_fbo && s_temp_partial_base.color==retained->color && s_temp_partial_base.depth==retained->depth &&
        s_temp_partial_base.damage.left==damage.left && s_temp_partial_base.damage.right==damage.right &&
        s_temp_partial_base.damage.top==damage.top && s_temp_partial_base.damage.bottom==damage.bottom;
    /* Every partial draw clears and redraws the same conservative rectangle; its exterior is still the retained picture. */
    s_temp_partial_base.valid=0;
    int partial_draw=0;
    const int shading=use_msaa && s_ssaa;
    if (s_temp_shading!=shading) sample_shading(s_temp_shading=shading);
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,use_msaa ? s_temp_ms.fbo : s_temp_fbo);
    // The world vertex shaders still project into the logical VRAM viewport.
    glViewport(0,0,s->width*s->scale,VRAM_H*s->scale);
    const int packing_underlay=temporal_underlay_dispatch(alpha);
    gz_begin(GZ_BETWEEN_CLEAR);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE); glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glStencilMask(0xFF); glClearStencil(s->clear[3]>0.5f ? 1:0);
    glClearColor(s->clear[0],s->clear[1],s->clear[2],s->clear[3]);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE); glClearDepth(1.0);
    glEnable(PSXGL_DEPTH_CLAMP);
    if(!reuse_base)glClear(GL_COLOR_BUFFER_BIT|GL_STENCIL_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    if (reuse) {
        if (reuse_base || temporal_copy_retained(retained)) {
            partial_draw=1;
            if(s_interp_diag){
                if(reuse_base){++s_temp_partial_copies_avoided;s_temp_partial_bytes_avoided+=(uint64_t)retained->w*retained->h*8u;}
                else ++s_temp_partial_full_copies;
            }
            s_temp_damage_clip=s_reuse_damage;
            glEnable(GL_SCISSOR_TEST);
            temporal_scissor(0,0,s->width*s->scale,s->height*s->scale);
            glClear(GL_COLOR_BUFFER_BIT|GL_STENCIL_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
            ++s_temp_partial_reuses;
            if (s_interp_diag && s_temp_partial_reuses<=12)
                fprintf(stdout,"psxrecomp: GL damage redraw capture=%llu alpha=%.3f rect=%d,%d,%d,%d\n",
                    (unsigned long long)s_temp_published,alpha,s_temp_damage_clip.left,s_temp_damage_clip.top,
                    s_temp_damage_clip.right,s_temp_damage_clip.bottom);
        } else {
            s_reuse_plan=0;
            p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_temp_fbo);
            glDisable(GL_SCISSOR_TEST);
            glClear(GL_COLOR_BUFFER_BIT|GL_STENCIL_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        }
    }
    s_temp_camera_active=0;
    if (!batch->prepared) temporal_prepare_batch(s,alpha,first_world,last_world,batch,NULL);
    const int prepared=batch->prepared;
    if (prepared) {
        uint64_t measured=s_interp_diag ? SDL_GetPerformanceCounter() : 0;
        if (batch->indexed<0) batch->indexed=temporal_build_indices(s,first_world,&batch->bytes,NULL);
        s_temp_camera_active=batch->indexed;
        const size_t index_bytes=s_temp_camera_active ? batch->bytes : 0;
        if (index_bytes) temporal_index_upload(index_bytes);
        if (measured) {
            const uint64_t now=SDL_GetPerformanceCounter();
            batch->index_ticks+=now-measured;
            measured=now;
        }
        s_temp_stream_active = temporal_upload_scene_vertices(s);
        temporal_validate_scene_upload(s,index_bytes);
        if (measured) batch->upload_ticks=SDL_GetPerformanceCounter()-measured;
    }
    int last_mask_test=s->nc-1;
    while (last_mask_test>=0 && !s->commands[last_mask_test].check) --last_mask_test;
    glEnable(GL_SCISSOR_TEST);
    temporal_scissor(0,0,s->width*s->scale,s->height*s->scale);
    s_temp_early_depth=!reuse && !use_msaa && temporal_seed_depth(s,first_world,last_mask_test,expires);
    if (temporal_expired(expires)) {
        if (packing_underlay) temporal_underlay_join();
        s_temp_stream_active=s_temp_camera_active=s_temp_early_depth=0;
        glDisable(GL_DEPTH_TEST);
        gz_end(GZ_BETWEEN_CLEAR);
        return temporal_incomplete(1);
    }
#ifdef PSX_HAS_GAME_HOST
    // The full temporal pass sets its own state for each geometry draw after the sky.
    const int preserve_sky_state = reuse || use_msaa;
    if (!preserve_sky_state) glDisable(GL_STENCIL_TEST);
    const int atmospheric_fog = night_draw(&s_night_between, s->night_view, s_temp_prev.active ? s_temp_prev.night_view : s->night_view, alpha,
               s->width, 0, s->scale, s->focal_x, s->focal_y, s->night_raw >= 0 ? s->textures[s->night_raw] : 0,
               0, preserve_sky_state ? 0 : s->height*s->scale, preserve_sky_state ? NIGHT_PRESERVE_STATE :
               s_temp_early_depth ? NIGHT_TEMPORAL_DEPTH : NIGHT_TEMPORAL_STATE);
    cloud_scene_uniforms(s_temp_tex_prog,&s_cloud_tiles_between,&s_cloud_between,&s->night_view,
                s_temp_prev.active ? &s_temp_prev.night_view : &s->night_view,alpha,s->width,0,s->scale,s->focal_x,s->focal_y,
                atmospheric_fog,preserve_sky_state);
    s_temp_cloud_fog=atmospheric_fog && s_cloud_tiles_between.enabled;
    cloud_fog_uniform(s_temp_tex_prog,&s_cloud_tiles_between,s_temp_cloud_fog,preserve_sky_state);
#endif
    glDisable(GL_SCISSOR_TEST);
    s_temp_supplemental_bounds = (TemporalSupplementalBounds){s->width,s->height,0,0,0};
    s_temp_supp_serial=0;
    s_temp_under_cached=0;s_temp_under_camera_active=0;
    gz_end(GZ_BETWEEN_CLEAR);
    gz_begin(GZ_BETWEEN_DRAW);
    s_temp_scene_depth=1;
    s_temp_shown_stats=s->mesh_stats; s_temp_shown_faces=s->nt;
    p_glActiveTexture(PSXGL_TEXTURE0);
    if (s->archive_terminal || s_temp_prev.archive_terminal) archive_terminal_bind();
    fortress_water_patch_bind();
    const GpuScenePhase phase = temporal_scene_phase(&s_temp_prev,s,alpha);
    s_temp_blast_phase=phase.current;
    p_glUseProgram(s_temp_tex_prog);
    p_glUniform1f(s_temp_uWaterTick,phase.water_valid ? 1.f + phase.water : 0.f);
    if (s->blast_animation || s_temp_prev.blast_animation)
        p_glUniform1f(s_temp_uBlastBefore,phase.current);
    if (packing_underlay) temporal_underlay_join();
    int preparing_overlay=0;
    s_overlay_ready=0;
    for (int i=0;i<s->nc;++i) {
        if (temporal_expired(expires)) break;
        TemporalCommand *c=&s->commands[i];
        s_temp_write_psx_mask=i<=last_mask_test;
        float *scratch = prepared ? (float *)s_temp_prepared.data + (size_t)c->first * TEXV : s_temp_scratch;
        if (!prepared) temporal_prepare_command(s, c, alpha, first_world, last_world, scratch, 0);
        /* Whatever precedes the first world face is the backdrop. */
        if (!underlaid && c->mode==GL_TRIANGLES && c->first_tri<=first_world &&
            first_world<c->first_tri+c->count/3) {
            const int split = 3 * (first_world - c->first_tri);
            /* The fillers of the whole command go under its backdrop part too, as under the frame loop's whole batch. */
            s_temp_part=1; temporal_submit(s,c,s->height,scratch,c->count); s_temp_part=2;
            temporal_submit(s,c,s->height,scratch,split);
            if (!temporal_expired(expires)) {
                temporal_underlay(alpha,0);
                underlaid=1;
                if (prepared && packing_underlay && s_temp_under_cached && s->mesh_stats.departed_faces>=256) {
                    SDL_LockMutex(s_underlay_worker.mutex);
                    s_underlay_worker.pending=TEMP_OVERLAY;
                    SDL_CondBroadcast(s_underlay_worker.changed);
                    SDL_UnlockMutex(s_underlay_worker.mutex);
                    preparing_overlay=1;
                }
            }
            if (!temporal_expired(expires)) temporal_submit(s,c,s->height,scratch+split*TEXV,c->count-split);
            s_temp_part=0;
            continue;
        }
        temporal_submit(s,c,s->height,scratch,c->count);
    }
    if (s_temp_stream_active) s_temp_uploaded_scene = s_temp_published;
    s_temp_stream_active = 0;
    s_temp_camera_active=0;
    /* Departed commands with mask tests are skipped by temporal_underlay. */
    s_temp_write_psx_mask=0;
    if (underlaid && s_world_depth && !temporal_expired(expires)) {
        s_temp_fill=1; s_temp_restore_tag_seen=0; temporal_underlay(alpha,0); s_temp_fill=0;
    }
    /* Join even on expiry. The worker borrows the scene pair and the departed scratch until here. */
    if (preparing_overlay) temporal_underlay_join();
    if (underlaid && !temporal_expired(expires)) temporal_underlay(alpha,1);
    temporal_clear_supp_tags();
    gz_end(GZ_BETWEEN_DRAW);
    gz_begin(GZ_BETWEEN_RESOLVE);
    s_temp_scene_depth=0;
    glDisable(GL_DEPTH_TEST);
    const int resolved=!temporal_expired(expires) && (!use_msaa || temporal_resolve_msaa(layout.width_pixels,s_temp_compact?layout.storage_rows:layout.visible_rows));
    gz_end(GZ_BETWEEN_RESOLVE);
    if (temporal_expired(expires)) return temporal_incomplete(1);
    if (!resolved) return temporal_incomplete(0);
    gz_begin(GZ_BETWEEN_RIMS);
    const int clip[4]={s_temp_damage_clip.left,s_temp_damage_clip.top,
                      s_temp_damage_clip.right-s_temp_damage_clip.left,s_temp_damage_clip.bottom-s_temp_damage_clip.top};
    if (s_temp_marked)
        grown_rims_erase(&s_rims_thread,s_interp_thread_vao,s_temp_fbo,s_temp_depth,layout.width_pixels,layout.storage_rows,0,
                         layout.visible_rows,s->scale,s->clear,s_temp_damage_clip.set?clip:NULL);
    gz_end(GZ_BETWEEN_RIMS);
    if(partial_draw && wide_transfer_succeeded() && atomic_load(&s_wide_error_revision)==partial_error_revision) {
        s_temp_partial_base.capture=s_interp_captures;
        s_temp_partial_base.scene=s_temp_published;
        s_temp_partial_base.error_revision=partial_error_revision;
        s_temp_partial_base.fbo=s_temp_fbo;
        s_temp_partial_base.color=retained->color;
        s_temp_partial_base.depth=retained->depth;
        s_temp_partial_base.damage=damage;
        s_temp_partial_base.valid=1;
    }
    s_temp_damage_clip.set=0;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_temp_fbo);
#ifndef PSX_NO_DEBUG_TOOLS
    temporal_dump_frame(0,0,s->width*s->scale,s->height*s->scale,alpha,s->mesh_stats.departed_faces);
    if (temporal_edge_diag())
        fprintf(stdout,"psxrecomp: edge interp %llu %.3f %d %d %d %d %d\n",
                (unsigned long long)s_temp_published,alpha,
                temporal_edge_gap(s->scale,0,s->height*s->scale,s->clear),
                temporal_edge_gap((s->width-2)*s->scale,0,s->height*s->scale,s->clear),
                s->mesh_stats.departed_faces,s->mesh_stats.camera_inliers,s->height*s->scale);
#endif
    glDisable(GL_STENCIL_TEST); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
    if (temporal_expired(expires)) return temporal_incomplete(1);
    ddgi_present_between(&s_temp_prev.ddgi,&s->ddgi,alpha);
    if (temporal_expired(expires)) return temporal_incomplete(1);
    gz_begin_at(1,GZ_SHADE);
    const DdgiGlow glow=use_msaa ? ddgi_multisample_glow(s_temp_ms.color,s_temp_samples) : (DdgiGlow){0, DDGI_GLOW_PACKED};
    const int shaded=ssao_draw(&s_ssao_thread,s_interp_thread_vao,s_temp_fbo,s_temp_depth,s_temp_tex,glow,layout.width_pixels,layout.storage_rows,
                               0.5f/s->width,layout.v0,1-0.5f/s->width,layout.v1,
                               s->scale,s_interp_linear,lx,ly,lw,lh,
                               s_temp_view_horizon - 120.0f,
                               s->focal_x, s->focal_y, s->camera_mode,
                               retained->teleport_warp || s_interp_picture[s_interp_prev].teleport_warp,0,expires);
    gz_end_at(1);
    if (shaded<0) return temporal_incomplete(1);
    if (shaded) {
        ++s_temp_replays;
        return 1;
    }
    if (temporal_expired(expires)) return temporal_incomplete(1);
    const int grown=aa_begin(1,s->height*s->scale,1,lx,ly,lw,lh);
    glBindTexture(GL_TEXTURE_2D,s_temp_tex);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,s_interp_linear?GL_LINEAR:GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,s_interp_linear?GL_LINEAR:GL_NEAREST);
    p_glUseProgram(s_temp_present_prog);
    p_glUniform4f(s_temp_present_uv_rect,
                  0.5f/s->width,layout.v0,
                  1-0.5f/s->width,layout.v1);
    p_glBindVertexArray(s_interp_thread_vao); glDrawArrays(GL_TRIANGLES,0,3);
    p_glBindVertexArray(0); p_glUseProgram(0);
    aa_end(1,s_interp_thread_vao,grown,1,lx,ly,lw,lh);
    ++s_temp_replays;
    return 1;
}
/* Optional bounded GPU parity check. Compare the rerasterized alpha=1
 * endpoint against the real source, before display filtering. Readbacks are
 * deliberately absent from normal play. */
static void temporal_verify_endpoint(int lx,int ly,int lw,int lh) {
    if (!s_temp_verify_left || !s_temp_curr.active || !s_temp_curr.moving) return;
    --s_temp_verify_left;
    if (!temporal_present(1,lx,ly,lw,lh,0,&(TemporalBatch){0})) return;
    size_t pixels=(size_t)s_interp_w*s_interp_h;
    unsigned char *actual=(unsigned char *)malloc(pixels*8);
    if (!actual) return;
    unsigned char *expected=actual+pixels*4;
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER,s_temp_fbo);
    glReadPixels(0,0,s_interp_w,s_interp_h,GL_RGBA,GL_UNSIGNED_BYTE,actual);
    glBindTexture(GL_TEXTURE_2D,s_interp_picture[s_interp_cur].color);
    glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,expected);
    size_t different=0; int max_delta=0;
    for (size_t i=0;i<pixels;++i) {
        int changed=0;
        for (int c=0;c<3;++c) {
            int d=abs((int)actual[4*i+c]-(int)expected[4*i+c]);
            if (d>max_delta) max_delta=d;
            if (d>1) changed=1;
        }
        different+=changed;
    }
    fprintf(stdout,"psxrecomp: GL geometry endpoint check: %llu/%llu RGB pixels differ >1, max delta %d, GL error 0x%x\n",
            (unsigned long long)different,(unsigned long long)pixels,max_delta,(unsigned)wide_get_error());
    fflush(stdout);
    free(actual);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER,0);
}
static void temporal_release(int context_current) {
    temporal_underlay_stop();
    temporal_index_stream_release(&s_temp_current_stream,context_current,0);
    temporal_index_stream_release(&s_temp_departed_stream,context_current,0);
    /* Queries are local to the already destroyed presenter context. */
    memset(&s_temp_visibility,0,sizeof(s_temp_visibility));
    if (context_current && s_restore_faces.program) p_glDeleteProgram(s_restore_faces.program);
    if (context_current && s_restore_faces.output) p_glDeleteBuffers(1,&s_restore_faces.output);
    if (context_current && s_restore_faces.positions) p_glDeleteBuffers(1,&s_restore_faces.positions);
    memset(&s_restore_faces,0,sizeof(s_restore_faces));
    if (context_current && s_restore_tiles.program) p_glDeleteProgram(s_restore_tiles.program);
    if (context_current && s_restore_tiles.texture) glDeleteTextures(1,&s_restore_tiles.texture);
    memset(&s_restore_tiles,0,sizeof(s_restore_tiles));
    if (context_current && s_temp_nearest_prog) p_glDeleteProgram(s_temp_nearest_prog);
    if (context_current && s_temp_world_depth_prog) p_glDeleteProgram(s_temp_world_depth_prog);
    if (context_current && s_temp_sprite_prog) p_glDeleteProgram(s_temp_sprite_prog);
    s_temp_world_depth_prog=s_temp_sprite_prog=0;
    if (context_current && s_temp_solid_prog) p_glDeleteProgram(s_temp_solid_prog);
    s_temp_solid_prog=0;
    for (int depth=0;depth<TEMP_WORLD_MIXED;++depth)
        if (context_current && s_temp_world[depth].program) p_glDeleteProgram(s_temp_world[depth].program);
    memset(s_temp_world,0,sizeof s_temp_world);
    s_temp_tex_prog=s_temp_general_prog;
    s_temp_nearest_prog=0;
    s_temp_cloud_fog=0;
    if(context_current && s_temp_restore_prog)p_glDeleteProgram(s_temp_restore_prog);
    s_temp_restore_prog=0;
    if(context_current && s_temp_probe.buffer)p_glDeleteBuffers(1,&s_temp_probe.buffer);
    memset(&s_temp_probe,0,sizeof(s_temp_probe));
    camera_batch_release(&s_camera_between_batch);
    camera_index_release(&s_camera_between_indices);
    camera_index_release(&s_temp_static_indices);
    camera_index_release(&s_temp_under_indices);
    if(context_current && s_temp_under_camera_vbo)p_glDeleteBuffers(1,&s_temp_under_camera_vbo);
    s_temp_under_camera_vao=s_temp_under_camera_vbo=0;s_temp_under_camera_active=0;
    if(context_current && s_temp_camera_vbo)p_glDeleteBuffers(1,&s_temp_camera_vbo);
    s_temp_camera_vbo=s_temp_camera_vao=0;
    if(context_current && s_temp_static_camera_vbo)p_glDeleteBuffers(1,&s_temp_static_camera_vbo);
    s_temp_static_camera_vbo=s_temp_static_camera_vao=0;
    s_temp_static_index_scene=0;s_temp_static_index_valid=0;
    s_temp_camera_active=s_temp_camera_failed=0;
    /* Main context, only after the worker has stopped. Shared programs/buffers
     * disappear with the share group; free CPU allocations and texture pools. */
    for (int i=0;i<TEMP_BUILD_SLOTS+2;++i) {
        TemporalScene *s=i<TEMP_BUILD_SLOTS ? &s_temp_build[i] : i==TEMP_BUILD_SLOTS ? &s_temp_prev : &s_temp_curr;
        free(s->match_index.storage.data);
        free(s->vertices); free(s->triangles); free(s->from); free(s->commands); free(s->matches);
        free(s->start); free(s->gone_to); free(s->gone);
        if (context_current) glDeleteTextures(TEMP_MAX_TEXTURES,s->textures);
        memset(s,0,sizeof(*s));
    }
    if (context_current && s_temp_scene_vbo) p_glDeleteBuffers(1, &s_temp_scene_vbo);
    if (context_current && s_temp_motion_vbo) p_glDeleteBuffers(1, &s_temp_motion_vbo);
    s_temp_scene_vbo = s_temp_motion_vbo = 0;
    free(s_temp_motion.data);
    memset(&s_temp_motion, 0, sizeof s_temp_motion);
    free(s_temp_scene_packed.data);
    memset(&s_temp_scene_packed, 0, sizeof s_temp_scene_packed);
    free(s_temp_prepared.data);
    memset(&s_temp_prepared, 0, sizeof s_temp_prepared);
    s_temp_stream_failed = s_temp_stream_active = 0;
    s_temp_uploaded_scene = 0;
    gpu_temporal_mesh_workspace_release(&s_temp_mesh_workspace);
    s_temp_ready=NULL;
    if (context_current && s_temp_under_vbo) p_glDeleteBuffers(1,&s_temp_under_vbo);
    s_temp_under_vbo=s_temp_under_vao[0]=s_temp_under_vao[1]=0;
    free(s_temp_under_vertices);
    s_temp_under_vertices=NULL;
    s_temp_under_capacity=s_temp_under_cached=0;
    s_temp_fbo=s_temp_tex=s_temp_depth=0; s_temp_width=s_temp_scale=s_temp_rows=0;
    s_temp_target_retry=(TemporalTargetRetry){0};
    memset(&s_temp_ms,0,sizeof(s_temp_ms));
    s_temp_samples=s_temp_failed_ms_rows=s_temp_shading=0;
}
