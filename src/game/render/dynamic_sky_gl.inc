#include "game/render/dynamic_sky.h"

#if __has_include(<webp/decode.h>)
#include <webp/decode.h>
#else
#include <src/webp/decode.h>
#endif

extern const unsigned char disruptor_sky_cloud_field[];
extern const size_t disruptor_sky_cloud_field_size;
extern const unsigned char disruptor_sky_orbit_earth[];
extern const size_t disruptor_sky_orbit_earth_size;

// The existing backdrop, material and DDGI samplers occupy units 0 through 17.
#define CLOUD_FIELD_UNIT 18

typedef struct {
    _Atomic GLuint name;
    GLsync ready;
} SharedSkyTexture;

static GLuint sky_texture_name(const SharedSkyTexture *texture) {
    return atomic_load_explicit(&texture->name, memory_order_acquire);
}

/* Only the source context publishes an immutable texture to its sharing context. */
static void sky_texture_publish(SharedSkyTexture *texture, GLuint name) {
#ifndef PSX_DISABLE_FRAME_INTERPOLATION
    if (!name || !p_glFenceSync || !p_glWaitSync ||
        !(SDL_AtomicGet(&s_interp_mode_bits) & GL_TEMPORAL_CAPTURE) || sky_texture_name(texture)) return;
    GLsync ready = p_glFenceSync(PSXGL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!ready) return;
    glFlush();
    texture->ready = ready;
    atomic_store_explicit(&texture->name, name, memory_order_release);
#else
    (void)texture;
    (void)name;
#endif
}

static GLuint sky_texture_acquire(const SharedSkyTexture *texture) {
    const GLuint name = sky_texture_name(texture);
    if (name) p_glWaitSync(texture->ready, 0, PSXGL_TIMEOUT_IGNORED);
    return name;
}

static void sky_texture_forget(SharedSkyTexture *texture) {
    atomic_store_explicit(&texture->name, 0, memory_order_relaxed);
    texture->ready = NULL;
}

typedef struct {
    GLuint texture;
    int attempted, orbit;
    unsigned char veil[SKY_VEIL_SIDE * SKY_VEIL_SIDE];
} CloudField;

typedef struct {
    GLint field, frame, focal, lens, motion, palette, horizon, zenith, dark, lit, light, haze, deck, fog;
    int enabled, fog_enabled;
} CloudUniforms;

static CloudField s_cloud_game, s_cloud_between;
static CloudUniforms s_cloud_tiles_game, s_cloud_tiles_between;
static SharedSkyTexture s_cloud_shared;

static NightView s_cloud_bands[WIDE_MAX_SURF][2];
static int s_cloud_fog_bands[WIDE_MAX_SURF][2];
static uint64_t s_cloud_band_revision, s_cloud_bound_revision;
static GLuint s_cloud_bound_fbo;
static int s_cloud_bound_row, s_cloud_bound_offset, s_cloud_has_bands;

static int wide_surface_of(GLuint fbo);

static CloudUniforms cloud_uniform_locations(GLuint program) {
    return (CloudUniforms){
        p_glGetUniformLocation(program, "u_cloud_field"),
        p_glGetUniformLocation(program, "u_cloud_frame"),
        p_glGetUniformLocation(program, "u_cloud_focal"),
        p_glGetUniformLocation(program, "u_cloud_lens"),
        p_glGetUniformLocation(program, "u_cloud_motion"),
        p_glGetUniformLocation(program, "u_cloud_palette"),
        p_glGetUniformLocation(program, "u_cloud_horizon"),
        p_glGetUniformLocation(program, "u_cloud_zenith"),
        p_glGetUniformLocation(program, "u_cloud_dark"),
        p_glGetUniformLocation(program, "u_cloud_lit"),
        p_glGetUniformLocation(program, "u_cloud_light"),
        p_glGetUniformLocation(program, "u_cloud_haze"),
        p_glGetUniformLocation(program, "u_deck_eye"),
        p_glGetUniformLocation(program, "u_sky_fog"), 0, 0
    };
}

static void cloud_field_sampler(GLuint program) {
    p_glUniform1i(p_glGetUniformLocation(program, "u_cloud_field"), CLOUD_FIELD_UNIT);
}

static void cloud_field_prepare(CloudField *field) {
    if (field->attempted) return;
    field->attempted = 1;
    if (!wide_transfer_ready()) return;
    const unsigned char *art = field->orbit ? disruptor_sky_orbit_earth : disruptor_sky_cloud_field;
    const size_t bytes = field->orbit ? disruptor_sky_orbit_earth_size : disruptor_sky_cloud_field_size;
    int width, height;
    if (!WebPGetInfo(art, bytes, &width, &height) ||
        width != (field->orbit ? 4096 : 1024) || height != (field->orbit ? 2048 : 1024)) return;
    unsigned char *pixels = WebPDecodeRGBA(art, bytes, &width, &height);
    if (!pixels) return;
    GLint alignment, row_length, unpack, prior;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prior);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glGetIntegerv(PSXGL_UNPACK_ROW_LENGTH, &row_length);
    glGetIntegerv(0x88EF, &unpack);
    p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(PSXGL_UNPACK_ROW_LENGTH, 0);
    glGenTextures(1, &field->texture);
    if (field->texture) {
        glBindTexture(GL_TEXTURE_2D, field->texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, field->orbit ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        for (int level = 0; ; ++level) {
            glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            if (!field->orbit && width == SKY_VEIL_SIDE && height == SKY_VEIL_SIDE)
                for (int i = 0; i < width * height; ++i) field->veil[i] = pixels[4*i+3];
            if (width == 1 && height == 1) break;
            const int half_width = width > 1 ? width/2 : 1, half_height = height > 1 ? height/2 : 1;
            const int right = width > 1 ? 4 : 0, below = height > 1 ? 4*width : 0;
            for (int row = 0; row < half_height; ++row)
                for (int column = 0; column < half_width; ++column) {
                    const int src = 4*(2*row*width+2*column), dst = 4*(row*half_width+column);
                    for (int channel = 0; channel < 4; ++channel)
                        pixels[dst+channel] = (unsigned char)((pixels[src+channel]+pixels[src+right+channel]+
                            pixels[src+below+channel]+pixels[src+below+right+channel]+2)/4);
                }
            width = half_width; height = half_height;
        }
        if (!wide_transfer_succeeded()) {
            glDeleteTextures(1, &field->texture);
            field->texture = 0;
        }
    }
    p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, (GLuint)unpack);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    glPixelStorei(PSXGL_UNPACK_ROW_LENGTH, row_length);
    glBindTexture(GL_TEXTURE_2D, (GLuint)prior);
    WebPFree(pixels);
}

static int cloud_field_bind(CloudField *field, int orbit) {
    const int native = field == &s_cloud_game;
    if (field->attempted && field->orbit == orbit) {
        if (native && !orbit) sky_texture_publish(&s_cloud_shared, field->texture);
        return field->texture != 0;
    }
    GLint active;
    glGetIntegerv(0x84E0, &active);
    p_glActiveTexture(PSXGL_TEXTURE0+CLOUD_FIELD_UNIT);
    const GLuint regular = sky_texture_name(&s_cloud_shared);
    if (field->texture) {
        if (field->texture == regular) {
            GLint bound;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
            if ((GLuint)bound == regular) glBindTexture(GL_TEXTURE_2D, 0);
        } else glDeleteTextures(1, &field->texture);
    }
    int allowed = 1;
#if defined(DISRUPTOR_DEV_TOOLS)
    const char *legacy = getenv("DISRUPTOR_STATIC_SKY");
    allowed = !legacy || legacy[0] != '1';
#endif
    field->texture = 0;
    if (allowed && !orbit) field->texture = native ? regular : sky_texture_acquire(&s_cloud_shared);
    field->attempted = !allowed || field->texture != 0;
    field->orbit = orbit;
    if (!field->attempted) {
        cloud_field_prepare(field);
        if (native && !orbit) sky_texture_publish(&s_cloud_shared, field->texture);
    }
    if (field->texture) glBindTexture(GL_TEXTURE_2D, field->texture);
    p_glActiveTexture((GLenum)active);
    return field->texture != 0;
}

static float cloud_surface_light(int level, const float sun[3], uint32_t tick, float fill[4]) {
    const SkyAtmosphereProfile *profile = sky_atmosphere_profile(level);
    const SkySurface *layer = sky_surface(level);
    if (!profile || !layer) return 1.f;
    memcpy(fill, layer->fill, sizeof layer->fill);
    if (!psx_game_enhanced_skyboxes() || !s_cloud_game.texture || s_cloud_game.orbit)
        return 1.f - .5f * layer->absorption;
    if (profile->medium == SKY_ATMOSPHERE_DREAM_STORM) {
        const float pulse = sinf(6.2831853f * 3.f * sky_dream_phase(tick, tick, 1.f));
        fill[2] += .10f * pulse;
        return .88f + .12f * pulse;
    }
    const float zenith[3] = {0,-1,0};
    return sky_transmission(layer, s_cloud_game.veil, profile->celestial ? sun : zenith, profile->upper_scale, tick);
}

static void cloud_disable(CloudUniforms *uniforms) {
    if (uniforms->enabled) p_glUniform4f(uniforms->motion, 0.f, 0.f, 0.f, 0.f);
    if (uniforms->enabled) p_glUniform4f(uniforms->deck, 0.f, 0.f, 0.f, 0.f);
    uniforms->enabled = 0;
}

static SkyAtmosphereKey cloud_view_key(const NightView *view) {
    return (SkyAtmosphereKey){view->view,view->camera[3],view->camera_mode,view->atmosphere,view->atmosphere_tick};
}

static const NightView *cloud_prior_view(const NightView *current, const NightView *prior) {
    return sky_atmosphere_interpolates(cloud_view_key(current),cloud_view_key(prior)) ? prior : current;
}

static void cloud_uniforms(CloudUniforms *uniforms, CloudField *field,
                           const NightView *current, const NightView *prior, float alpha,
                           int width, int top, int scale, float focal_x, float focal_y, int allowed) {
    if (uniforms->motion < 0) return;
    const SkyAtmosphereProfile *profile = allowed ? sky_atmosphere_profile(current->atmosphere) : NULL;
    const int orbit = profile && profile->medium == SKY_ATMOSPHERE_ORBIT_EARTH;
    const int deck = current->atmosphere == 4 && jupiter_window_deck(current->camera);
    const int sky = profile && cloud_field_bind(field,orbit);
    if (!sky && !deck) {
        cloud_disable(uniforms);
        return;
    }
    prior = cloud_prior_view(current,prior);
    float turn = (float)(current->atmosphere_yaw-prior->atmosphere_yaw) + current->yaw_fraction-prior->yaw_fraction;
    if (turn >= 128.f) turn -= 256.f;
    if (turn < -128.f) turn += 256.f;
    const float heading = ((float)prior->atmosphere_yaw+prior->yaw_fraction+alpha*turn)*(6.28318530718f/256.f);
    const float horizon = prior->horizon+alpha*(current->horizon-prior->horizon);
    const PsxCameraProjection lens = view_lens(current->camera_mode,(float)width,horizon,focal_x,focal_y);
    const float part = fminf(fmaxf(alpha,0.f),1.f);
    p_glUniform1i(uniforms->field, CLOUD_FIELD_UNIT);
    p_glUniform4f(uniforms->frame, .5f*width, (float)top, horizon, (float)scale);
    p_glUniform4f(uniforms->focal, (float)lens.focal_x, (float)lens.focal_y, cosf(heading), sinf(heading));
    p_glUniform4f(uniforms->lens, (float)lens.sine,(float)lens.cosine,(float)lens.compression,
                  current->camera_mode != PSX_CAMERA_LEGACY ? 1.f : 0.f);
    float eye[3] = {0};
    if (deck) {
        const int blend = jupiter_window_deck(prior->camera);
        for (int axis=0;axis<3;++axis) {
            eye[axis]=(float)current->camera[axis];
            if (blend) eye[axis]+=(1.f-part)*((float)prior->camera[axis]-eye[axis]);
        }
    }
    p_glUniform4f(uniforms->deck,eye[0],eye[1],eye[2],(float)deck);
    if (!sky) {
        p_glUniform4f(uniforms->motion,0.f,0.f,0.f,0.f);
        uniforms->enabled=1;
        return;
    }
    const float phase = orbit ? sky_orbit_phase(prior->atmosphere_tick,current->atmosphere_tick,part)
        : profile->medium == SKY_ATMOSPHERE_DREAM_STORM ? sky_dream_phase(prior->atmosphere_tick,current->atmosphere_tick,part)
        : sky_atmosphere_phase(prior->atmosphere_tick,current->atmosphere_tick,part);
    p_glUniform4f(uniforms->motion, phase,(float)profile->level,profile->lower_scale,profile->upper_scale);
    p_glUniform4f(uniforms->palette, (float)current->atmosphere_clut_x,(float)current->atmosphere_clut_y,
                  profile->blend_from,profile->blend_to);
    p_glUniform4f(uniforms->horizon,profile->horizon[0],profile->horizon[1],profile->horizon[2],profile->lower_cover);
    p_glUniform4f(uniforms->zenith,profile->zenith[0],profile->zenith[1],profile->zenith[2],profile->upper_cover);
    p_glUniform4f(uniforms->dark,profile->dark[0],profile->dark[1],profile->dark[2],(float)profile->celestial);
    p_glUniform4f(uniforms->lit,profile->lit[0],profile->lit[1],profile->lit[2],(float)profile->silhouette);
    p_glUniform4f(uniforms->light,current->atmosphere_light[0],-current->atmosphere_light[1],
                  current->atmosphere_light[2],profile->celestial ? current->atmosphere_light[3] : 0.f);
    p_glUniform4f(uniforms->haze,profile->haze_low,profile->haze_high,profile->haze_rows,(float)profile->medium);
    uniforms->enabled = 1;
}

static void cloud_scene_uniforms(GLuint program, CloudUniforms *uniforms, CloudField *field,
                        const NightView *current, const NightView *prior, float alpha,
                        int width, int top, int scale, float focal_x, float focal_y, int fog, int preserve_program) {
    const SkyAtmosphereProfile *profile = sky_atmosphere_profile(current->atmosphere);
    const int allowed = profile && (fog || (profile->tiled && current->atmosphere_clut_x >= 0 && current->atmosphere_clut_y >= 0));
    if (uniforms->motion < 0 || (!allowed && !uniforms->enabled && current->atmosphere!=4)) return;
    GLint active = 0;
    if (preserve_program) glGetIntegerv(0x8B8D, &active);
    p_glUseProgram(program);
    cloud_uniforms(uniforms,field,current,prior,alpha,width,top,scale,focal_x,focal_y,allowed);
    p_glUseProgram((GLuint)active);
}

static void cloud_bands_changed(void) {
    ++s_cloud_band_revision;
}

static void cloud_fog_uniform(GLuint program, CloudUniforms *uniforms, int active, int preserve_program) {
    if (uniforms->fog < 0 || uniforms->fog_enabled == active) return;
    GLint previous = 0;
    if (preserve_program) glGetIntegerv(0x8B8D, &previous);
    p_glUseProgram(program);
    p_glUniform1i(uniforms->fog, active);
    p_glUseProgram((GLuint)previous);
    uniforms->fog_enabled = active;
}

static void cloud_store_band(int surface, int top, NightView view, int fog) {
    s_cloud_bands[surface][top >= PSX_CAMERA_FRAME_ROWS] = view;
    s_cloud_fog_bands[surface][top >= PSX_CAMERA_FRAME_ROWS] = fog;
    const SkyAtmosphereProfile *profile = sky_atmosphere_profile(view.atmosphere);
    if (fog || (profile && profile->tiled)) s_cloud_has_bands = 1;
    cloud_bands_changed();
}

static void cloud_native_for_draw(void) {
    if (!s_cloud_has_bands ||
        (s_cloud_bound_fbo == g_wide_cur && s_cloud_bound_row == s_area_y1 && s_cloud_bound_offset == s_off_y &&
         s_cloud_bound_revision == s_cloud_band_revision)) return;
    const int surface = wide_surface_of(g_wide_cur);
    const ViewBandPose *pose = surface >= 0 ? psx_camera_present_find(s_wide_view[surface],s_area_y1) : NULL;
    int fog = 0;
    if (pose && pose->projection_top >= 0 && pose->projection_top == s_off_y) {
        const int band = pose->top >= PSX_CAMERA_FRAME_ROWS;
        const NightView *view = &s_cloud_bands[surface][band];
        fog = s_cloud_fog_bands[surface][band];
        // The special backdrop was drawn at the band's first row, not its possibly shifted projection origin.
        cloud_scene_uniforms(s_tex_prog,&s_cloud_tiles_game,&s_cloud_game,view,view,1.f,
                    g_wide_w,fog ? pose->top : pose->projection_top,s_scale,pose->fx,pose->fy,fog,1);
    } else if (s_cloud_tiles_game.enabled) {
        const NightView missing = {0};
        cloud_scene_uniforms(s_tex_prog,&s_cloud_tiles_game,&s_cloud_game,&missing,&missing,1.f,
                    g_wide_w,0,s_scale,160.f,160.f,0,1);
    }
    cloud_fog_uniform(s_tex_prog,&s_cloud_tiles_game,fog && s_cloud_tiles_game.enabled,1);
    s_cloud_bound_fbo = g_wide_cur;
    s_cloud_bound_row = s_area_y1;
    s_cloud_bound_offset = s_off_y;
    s_cloud_bound_revision = s_cloud_band_revision;
}

static void cloud_reset(void) {
    sky_texture_forget(&s_cloud_shared);
    memset(&s_cloud_game, 0, sizeof s_cloud_game);
    memset(&s_cloud_between, 0, sizeof s_cloud_between);
    memset(&s_cloud_tiles_game, 0, sizeof s_cloud_tiles_game);
    memset(&s_cloud_tiles_between, 0, sizeof s_cloud_tiles_between);
    memset(s_cloud_bands, 0, sizeof s_cloud_bands);
    memset(s_cloud_fog_bands, 0, sizeof s_cloud_fog_bands);
    s_cloud_has_bands = 0;
    s_cloud_bound_fbo = 0;
    cloud_bands_changed();
}
