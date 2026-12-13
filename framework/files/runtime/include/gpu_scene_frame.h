#ifndef PSX_GPU_SCENE_FRAME_H
#define PSX_GPU_SCENE_FRAME_H

#include "gpu_view_projection.h"

/* A scene uses native rows relative to the centre of its own depth band. */
static inline PsxCameraPresentBand gpu_scene_camera(int top, int height, int mode, float centre_y,
        float fx, float fy, int projection_top, uint64_t clock, int warp) {
    PsxCameraPresentBand camera = {1,top,height,mode,centre_y-120.f,fx,fy,projection_top,clock,warp};
    return camera;
}

static inline PsxCameraProjection gpu_scene_lens(int mode, float width, float shift, float fx, float fy) {
    const double pitch = mode == PSX_CAMERA_LEGACY ? 0.0 : atan((double)shift / fy);
    return psx_camera_projection(pitch,fx,fy,width*.5,psx_camera_compression(mode,width*.5,fx));
}

typedef struct GpuSceneLighting {
    float projection[4];  /* focal lengths and the centre of the depth band in render pixels */
    float view[4];
    float ao[4];
    PsxCameraProjection lens;
    float centre_y;
    int teleport_warp;
} GpuSceneLighting;

static inline GpuSceneLighting gpu_scene_lighting(PsxCameraProjection lens, float centre_x, float centre_y,
        int scale, float shift, float radius, float strength, int warp) {
    const int projected = lens.sine != 0.0 || lens.compression != 0.0;
    const GpuSceneLighting light = {
        {(float)lens.focal_x*scale,(float)lens.focal_y*scale,centre_x,centre_y+(projected ? 0.f : shift*scale)},
        {(float)lens.sine,(float)lens.cosine,(float)lens.compression,(float)projected},
        {radius,strength,24.f*scale,(float)scale},lens,centre_y,warp
    };
    return light;
}

static inline float gpu_scene_horizon(int paired, float before, float current, float alpha) {
    return paired ? before + alpha*(current-before) : current;
}

static inline int gpu_scene_elapsed(int64_t before, int64_t after) {
    if (before < 0 || after < 0) return -1;
    const uint32_t elapsed = (uint32_t)(after - before);
    return elapsed <= 8u ? (int)elapsed : -1;
}

static inline int temporal_blast_elapsed(int64_t before, int64_t after) {
    if (before < 0 || after < 0) return 0;
    const uint32_t elapsed = (uint32_t)(after - before);
    return elapsed <= 2u ? (int)elapsed : 0;
}

static inline int gpu_scene_animated(int64_t old_water, int64_t water, int64_t old_effect, int64_t effect) {
    return gpu_scene_elapsed(old_water,water) > 0 || temporal_blast_elapsed(old_effect,effect) > 0;
}

static inline void gpu_scene_note_tick(int64_t *clock, uint32_t tick) {
    if (*clock == -1) *clock = tick;
    else if (*clock != tick) *clock = -2;  /* mixed phases cannot share one interpolation interval */
}

typedef struct GpuScenePhase {
    float water, current, departing;
    int water_valid, flash_pair;
} GpuScenePhase;

static inline GpuScenePhase gpu_scene_phase(float alpha, int64_t previous_tick, int64_t tick,
        int64_t previous_water, int64_t water, int64_t previous_effect, int64_t effect) {
    const int elapsed = gpu_scene_elapsed(previous_water,water);
    GpuScenePhase phase = {0};
    if (elapsed >= 0) {
        const float initial = (float)((uint32_t)previous_water & 65535u);
        phase.water = fmodf(initial + (float)elapsed * fminf(fmaxf(alpha,0.f),1.f),65536.f);
        phase.water_valid = 1;
    }
    phase.flash_pair = gpu_scene_elapsed(previous_tick,tick) > 0;
    phase.current = (1.f-alpha)*(float)temporal_blast_elapsed(previous_effect,effect);
    phase.departing = -alpha*(float)temporal_blast_elapsed(previous_tick,tick);
    return phase;
}

typedef struct GpuSceneMaterial {
    float tag, phase, detail;  /* negative tags identify animated art, negative detail packs its sizes */
    float flow[3][2];
    int family, world_flow;
    uint32_t tick;
} GpuSceneMaterial;

static inline int gpu_scene_animated_art(float tag) { return tag <= -1048577.f; }

static inline void gpu_scene_finish_uv(GpuSceneMaterial *material, int du, int dv) {
    if (material->tag == -33554432.f) material->phase += (float)(du + 2*dv);
}

uint32_t gpu_scene_tick(void);
uint64_t gpu_scene_flow_clock(void);
float gpu_scene_flash(int semi, const int x[3], const int y[3], const uint16_t colours[3]);
void gpu_scene_material(GpuSceneMaterial *out, uint16_t page, uint16_t x, uint16_t y,
    const int us[3], const int vs[3], const int xs[3], const int ys[3], const int *limits,
    int semi, int raw, int sprite, int precise, const uint64_t ids[3], const PsxCameraPresentBand *camera);

#endif
