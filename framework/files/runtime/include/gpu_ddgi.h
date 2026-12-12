/* Probe lighting prototype: the world triangles of one world draw, kept on the CPU with the camera they were drawn from. */
#ifndef PSXRECOMP_GPU_DDGI_H
#define PSXRECOMP_GPU_DDGI_H

#include <stdint.h>

#include "gte_precision.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GpuDdgiTriangle {
    float world[3][3];
    int16_t screen[3][2]; /* the game's screen place, before the draw offset */
    uint8_t uv[3][2];
    uint8_t colour[3][3];
    uint16_t clut, texpage;
    uint8_t flags; /* 1 textured, 2 semi-transparent, 4 raw texture, 8 moving level part */
} GpuDdgiTriangle;

#define GPU_DDGI_TRI_MOVING 8u
#define GPU_DDGI_FRAME_TRIS 13000
#define GPU_DDGI_LEVEL_TRIS 98304

#define GPU_DDGI_MASK_ROWS 32
#define GPU_DDGI_NATIVE_MASK_WORDS (256 * 256 / 32)
#define GPU_DDGI_SCENE_MASK_WORDS 32768

typedef struct GpuDdgiNativeMask {
    int width, height;
    float bounds[4], coverage;
    uint32_t bits[GPU_DDGI_NATIVE_MASK_WORDS];
} GpuDdgiNativeMask;

typedef enum GpuDdgiContact {
    GPU_DDGI_CONTACT_ROUND,
    GPU_DDGI_CONTACT_BODY,
    GPU_DDGI_CONTACT_FLYER,
    GPU_DDGI_CONTACT_WEAPON,
} GpuDdgiContact;

/* A world sprite as an upright card: it spans centre +- across +- down in world units, down toward its picture's bottom. */
typedef struct GpuDdgiCard {
    float centre[3], across[3], down[3];
    float depth;
    int16_t uv[4]; /* u at the left edge, v at the top, u at the right edge, v at the bottom */
    uint8_t colour[3];
    uint16_t clut, texpage;
    uint8_t flags; /* 1 semi-transparent, 2 raw texture, 4 the game's blob shadow, 8 a base actor (enemy or body), 16 effect, 32 offscreen, 64 volume only */
    float light;   /* the game's gain for a shot's light, 1 for what its picture gives */
    float muzzle[3], muzzle_power;
    uint64_t identity;
    float contact_axis[2];
    GpuDdgiContact contact;
    float cover, blended, texels[3];   /* as drawn: the share not clear, the share of those with the mask bit, their colour */
    float bounds[4];                   /* its texels as drawn, in fractions of the card: left, top, right, bottom; with a mask
                                          those that block light, else those not clear */
    float box[4];                      /* the box of its texels that block light, in fractions of the card: left, top, right, bottom */
    uint32_t mask[GPU_DDGI_MASK_ROWS]; /* those texels as drawn over the box, 32 a row, bit 0 at the left; none for 4 or 16 */
    GpuDdgiNativeMask native_mask;
} GpuDdgiCard;

#define GPU_DDGI_CASTERS 64
#define GPU_DDGI_STATIC_LAMPS 24
#define GPU_DDGI_DYNAMIC_LAMPS 8
#define GPU_DDGI_LAMPS (GPU_DDGI_STATIC_LAMPS + GPU_DDGI_DYNAMIC_LAMPS)
#define GPU_DDGI_MUZZLE_LAMPS 2
#define GPU_DDGI_RENDER_LAMPS (GPU_DDGI_LAMPS + GPU_DDGI_MUZZLE_LAMPS)
#define GPU_DDGI_FAST_LAMPS 26

typedef struct GpuDdgiReceiver {
    float centre[3], to_u[3], to_v[3], depth;
    int mask_offset, mask_width, mask_height;
} GpuDdgiReceiver;

/* What casts a shadow: an upright ellipsoid fitted to a sprite's opaque texels for the shade under it, the picture itself
 * for the shadow it throws. previous: its place in the frame before, or -1. */
typedef struct GpuDdgiCaster {
    GpuDdgiReceiver receiver;
    int offscreen; /* 0 drawn, 1 cached or resident mask, 2 volume only */
    float centre[3], across, tall;
    float anchor[3];
    float depth;
    float picture[3], half_width, half_height, side[2]; /* the card's box: centre, half sizes, the card's left to right */
    float contact_axis[2];
    GpuDdgiContact contact;
    uint32_t mask[GPU_DDGI_MASK_ROWS];                  /* the card's mask */
    int mask_offset, mask_width, mask_height;
    uint64_t identity;
    int previous;
} GpuDdgiCaster;

/* A light: a cluster of the level's emitting faces (dynamic 0), or a shot, an impact or a blast (dynamic 1). */
typedef struct GpuDdgiLamp {
    float position[3], size; /* size: the emitter's radius; reach for a dynamic one */
    float colour[3], power;  /* colour linear and normalised, power what it gives at 1 unit */
    float normal[3], weight; /* weight fades a light in and out of the chosen set */
    uint32_t key;
    uint64_t identity;
    int dynamic, previous;
} GpuDdgiLamp;

typedef struct GpuDdgiScene {
    uint32_t pose, before; /* before: the pose of the scene the previous indices point into */
    uint32_t epoch, tick;
    int tick_hz;
    int replaces_blobs, contact_shadows, native_masks;
    int casters, lamps;
    GpuDdgiCaster caster[GPU_DDGI_CASTERS];
    GpuDdgiLamp lamp[GPU_DDGI_RENDER_LAMPS];
    int muzzles;
    GpuDdgiLamp muzzle[GPU_DDGI_MUZZLE_LAMPS];
    int mask_words;
    uint32_t mask_data[GPU_DDGI_SCENE_MASK_WORDS];
} GpuDdgiScene;

typedef struct GpuDdgiStats {
    uint32_t pose;
    int triangles, corners, within_pixel;
    double worst;
    uint32_t stale, frames;
} GpuDdgiStats;

void gpu_ddgi_set_view(int enabled);
int gpu_ddgi_view(void);
void gpu_ddgi_set_capture(int enabled);
void gpu_ddgi_set_hud_widget_page(int page_x, int page_y);
/* Snapshot on the game thread before the view rejects sprites. Coordinates are already in the level BVH's space. */
typedef struct GpuDdgiObject {
    uint64_t identity;
    float centre[3], half_width, half_height, axis[2], gain, muzzle_power;
    uint32_t animation;
    uint16_t texpage, clut;
    uint8_t u, v, width, height;
    GpuDdgiContact contact;
} GpuDdgiObject;
#define GPU_DDGI_OBJECTS 512
void gpu_ddgi_note_objects(uint32_t pose, const GpuDdgiObject *objects, int count);
void gpu_ddgi_note_world(uint32_t pose, uint32_t tick, int tick_hz, uint32_t strip);
void gpu_ddgi_note_moving_faces(uint32_t pose, const GpuDdgiTriangle *triangles, int count, uint64_t level_revision);
int gpu_ddgi_moving_faces(uint32_t pose, const GpuDdgiTriangle **triangles, int *count, uint64_t *level_revision);
uint64_t gpu_ddgi_level_source_revision(void);
void gpu_ddgi_identity_sprite(uint32_t primitive_addr, uint64_t identity);
/* The muzzle in the sprite's unmirrored picture, with u and v between 0 and 1. */
void gpu_ddgi_muzzle_sprite(uint32_t primitive_addr, float u, float v, float power);
void gpu_ddgi_contact_sprite(uint32_t primitive_addr, GpuDdgiContact contact, const float axis[2]);
/* The last finished world draw: its triangles and camera. 0 when there is none. */
int gpu_ddgi_frame(const GpuDdgiTriangle **triangles, int *count, GteCameraPose *camera);
/* The world draw the last triangles went to, finished or not. */
int gpu_ddgi_latest(const GpuDdgiTriangle **triangles, int *count, GteCameraPose *camera);
/* The kept world draw whose draw area holds display row y, the newer when both do, else the latest. */
int gpu_ddgi_shown(int y, const GpuDdgiTriangle **triangles, int *count, GteCameraPose *camera);
/* The yaw in radians the presentation turned that pose's world by about the eye, a part of a game step. 0 when not kept. */
float gpu_ddgi_turn(uint32_t pose);
/* The shadow casters and lights of the world draw of that pose. 0 when it is no longer kept. */
int gpu_ddgi_scene(uint32_t pose, GpuDdgiScene *scene);
/* The game's own blob shadows are left out while dynamic shadows are on and this is set (the default). */
void gpu_ddgi_set_hide_blobs(int enabled);
int gpu_ddgi_hide_blobs(void);
void gpu_ddgi_set_shadowing(int enabled);
void gpu_ddgi_set_shadow_ready(uint32_t epoch);
/* A new level: the emitting faces kept across frames and the scene the next one pairs its casters and lights with go. */
void gpu_ddgi_forget_level(void);
/* The world sprites drawn under one camera pose. 0 when that pose's draw is no longer kept. */
int gpu_ddgi_cards(uint32_t pose, const GpuDdgiCard **cards, int *count);
void gpu_ddgi_stats(GpuDdgiStats *stats);
/* Draws the probe grid around the camera into the frame the last triangles went to. */
void gpu_ddgi_draw_probes(void);

/* The OpenGL renderer's probe lighting: the added lights' light bounced off the surfaces round them. */
void gl_renderer_set_ddgi(int enabled);
/* Whether the first update takes the PSX_DDGI_* variables, on until a game that does not offer the lighting says. */
void gl_renderer_set_ddgi_environment(int taken);
int gl_renderer_ddgi(void);
void gl_renderer_set_ddgi_strength(float strength);
float gl_renderer_ddgi_strength(void);
void gl_renderer_set_ddgi_view(int enabled);
int gl_renderer_ddgi_view(void);
/* Shadows of enemies, bodies and pickups from the level's lights fitted to its baked light, and a contact shadow under them. */
void gl_renderer_set_ddgi_shadows(int enabled);
int gl_renderer_ddgi_shadows(void);
void gl_renderer_set_ddgi_shadow_strength(float strength);
float gl_renderer_ddgi_shadow_strength(void);
/* The share of the level's even light a shadow keeps against the lamps, 0..1: lower, darker. */
void gl_renderer_set_ddgi_shadow_fill(float share);
float gl_renderer_ddgi_shadow_fill(void);
void gl_renderer_set_ddgi_contact(float strength);
float gl_renderer_ddgi_contact(void);
/* Light from shots, impacts and blasts, with shadows. */
void gl_renderer_set_ddgi_lamps(int enabled);
int gl_renderer_ddgi_lamps(void);
void gl_renderer_set_ddgi_lamp_strength(float strength);
float gl_renderer_ddgi_lamp_strength(void);
/* Light scattered in the air: the sun's through openings, the glow of lamps and shots; amounts as times their base. */
void gl_renderer_set_ddgi_air(int enabled);
int gl_renderer_ddgi_air(void);
/* Sunlit air out in the open as haze too; off, the sun shows only in air under cover. */
void gl_renderer_set_ddgi_air_open(int enabled);
int gl_renderer_ddgi_air_open(void);
void gl_renderer_set_ddgi_air_haze(float amount);
float gl_renderer_ddgi_air_haze(void);
void gl_renderer_set_ddgi_air_sun(float amount);
float gl_renderer_ddgi_air_sun(void);
void gl_renderer_set_ddgi_air_lamps(float amount);
float gl_renderer_ddgi_air_lamps(void);
void gl_renderer_set_ddgi_air_shots(float amount);
float gl_renderer_ddgi_air_shots(void);
/* The shadows grey and the added light alone. */
void gl_renderer_set_ddgi_lamp_view(int enabled);
int gl_renderer_ddgi_lamp_view(void);
typedef struct GpuDdgiSkyLight {
    float azimuth, elevation;
    float colour[3];
    float light_scale, shade_scale, spread, fill_scale;
    int fixed_direction;
} GpuDdgiSkyLight;

/* From the game's panorama, in degrees around +z and above the horizon. */
int psx_game_ddgi_sky_light(int mission, GpuDdgiSkyLight *light);

/* Shadows from the sun on missions with open sky. */
void gl_renderer_set_ddgi_sun(int enabled);
int gl_renderer_ddgi_sun(void);
/* Every face of the level lit as the game lights it near, from the game whenever it changed: the fit, the probes' rays. */
int gpu_ddgi_set_level(const GpuDdgiTriangle *tris, int count); /* 0 when it could not be taken */
/* Same faces in the same order and position as the caller's last accepted publication. */
int gpu_ddgi_set_level_materials(const GpuDdgiTriangle *tris, int count);
void gpu_ddgi_level_emission(const GpuDdgiTriangle *tris, int count, float (*emission)[3]); /* linear, from VRAM */
/* The mission being played, from the game each world draw: a new one forgets the level's faces. */
void gl_renderer_set_ddgi_mission(int mission);
int gl_renderer_ddgi_sun_here(void);
int gl_renderer_ddgi_sky_light_fixed(void);
/* Game thread, each world draw before the level's hand-over. asked 1: a sun on this level even where its light shows none, along
 * the direction found if the light hints at one, else from azimuth (degrees round from +z) and elevation (degrees up); 0: the
 * sun its light shows, if any; -1: no sun, the lamps take all of the level's light. */
void gl_renderer_ddgi_sun_ask(int asked, float azimuth, float elevation);
/* The player's turn (0..360) and raise (-45..45) of the sun the level's fit found, in degrees; then its weight and the share of the
 * baked light it explained alone. Every mission alike: the mission given is not used. */
/* Returns the displayed mission, or zero if its directional light is unavailable. */
int gl_renderer_ddgi_sun_get(float sun[4]);
void gl_renderer_ddgi_sun_set(const float sun[4]);
/* A null value restores the mission's authored or legacy direction. */
void gl_renderer_ddgi_sun_set_mission(int mission, const float sun[4]);

#ifdef __cplusplus
}
#endif

#endif
