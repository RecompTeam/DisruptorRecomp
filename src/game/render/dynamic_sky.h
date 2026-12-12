#pragma once

#include <stdint.h>

enum {
    SKY_ATMOSPHERE_CLOUDS, SKY_ATMOSPHERE_MARTIAN_DUST, SKY_ATMOSPHERE_ROOFTOPS_FRONT,
    SKY_ATMOSPHERE_JUPITER_STREAMS, SKY_ATMOSPHERE_TRITON_NITROGEN, SKY_ATMOSPHERE_ANTARCTIC_WIND,
    SKY_ATMOSPHERE_ORBIT_EARTH, SKY_ATMOSPHERE_DREAM_STORM, SKY_ATMOSPHERE_MOONLIT_MOUNTAINS,
    SKY_ATMOSPHERE_FORTRESS_STORM
};

typedef struct {
    int level, tiled, celestial, silhouette;
    float horizon[3], zenith[3], dark[3], lit[3];
    float lower_cover, upper_cover, lower_scale, upper_scale;
    float blend_from, blend_to;
    float haze_low, haze_high, haze_rows;
    int medium;
} SkyAtmosphereProfile;

// The IDs are the loaded levels, not the campaign order.
static inline const SkyAtmosphereProfile *sky_atmosphere_profile(int level) {
    static const SkyAtmosphereProfile profiles[] = {
        {1, 1, 1, 0, {.70f,.69f,.64f}, {.31f,.44f,.67f}, {.44f,.47f,.53f}, {.95f,.94f,.86f},
         .57f,.56f,.14f,.12f, 30.f,78.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_CLOUDS},
        {2, 0, 1, 0, {22.f/31.f,19.f/31.f,6.f/31.f}, {.36f,.32f,.10f}, {.13f,.16f,.045f}, {.95f,.78f,.30f},
         .62f,.62f,.13f,.105f, 0.f,0.f, .18f,.50f,4.f, SKY_ATMOSPHERE_CLOUDS},
        {3, 0, 1, 0, {15.f/31.f,15.f/31.f,18.f/31.f}, {.28f,.41f,.58f}, {.31f,.36f,.45f}, {.84f,.88f,.94f},
         .49f,.46f,.18f,.12f, 0.f,0.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_ROOFTOPS_FRONT},
        {4, 1, 1, 0, {23.f/31.f,18.f/31.f,21.f/31.f}, {.28f,.115f,.32f}, {.19f,.06f,.235f}, {.88f,.59f,.74f},
         .55f,.48f,.20f,.17f, 0.f,0.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_JUPITER_STREAMS},
        {5, 0, 2, 0, {4.f/31.f,5.f/31.f,6.f/31.f}, {.025f,.045f,.090f}, {.055f,.085f,.14f}, {.32f,.42f,.56f},
         .40f,.46f,.18f,.16f, 0.f,0.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_TRITON_NITROGEN},
        {6, 1, 1, 0, {24.f/31.f,9.f/31.f,5.f/31.f}, {.33f,.135f,.09f}, {.29f,.105f,.065f}, {.84f,.44f,.25f},
         .58f,.33f,.22f,.17f, 8.f,52.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_MARTIAN_DUST},
        {8, 1, 0, 0, {.61f,.66f,.83f}, {.22f,.36f,.70f}, {.51f,.60f,.78f}, {.98f,.98f,1.f},
         .47f,.50f,.17f,.13f, 20.f,57.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_ANTARCTIC_WIND},
        {9, 1, 0, 0, {.66f,.27f,.12f}, {.22f,.08f,.075f}, {.16f,.055f,.045f}, {.86f,.36f,.15f},
         .60f,.57f,.13f,.12f, 12.f,48.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_CLOUDS},
        {11, 1, 0, 0, {.003f,.004f,.009f}, {.003f,.004f,.009f}, {0.f,0.f,0.f}, {0.f,0.f,0.f},
         0.f,0.f,0.f,0.f, 0.f,0.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_ORBIT_EARTH},
        {12, 1, 0, 0, {.58f,.068f,.016f}, {.012f,.002f,.007f}, {.20f,.008f,.021f}, {.91f,.20f,.035f},
         0.f,0.f,0.f,0.f, 0.f,0.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_DREAM_STORM},
        {14, 1, 2, 2, {.165f,.11f,.25f}, {.020f,.027f,.079f}, {.035f,.027f,.069f}, {.41f,.45f,.64f},
         .48f,.46f,.16f,.12f, -8.f,0.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_MOONLIT_MOUNTAINS},
        {15, 1, 0, 1, {.43f,.40f,.56f}, {.105f,.145f,.245f}, {.033f,.080f,.071f}, {.48f,.66f,.55f},
         .58f,.44f,.15f,.12f, -8.f,8.f, 0.f,0.f,0.f, SKY_ATMOSPHERE_FORTRESS_STORM},
    };
    for (unsigned index = 0; index < sizeof profiles / sizeof profiles[0]; ++index)
        if (profiles[index].level == level) return &profiles[index];
    return 0;
}

enum { SKY_ATMOSPHERE_CYCLE = 65536, SKY_ORBIT_CYCLE = 2097152, SKY_DREAM_CYCLE = 4096,
       SKY_ATMOSPHERE_MAX_STEP = 120 };

static inline int sky_atmosphere_elapsed(uint32_t prior, uint32_t current) {
    const uint32_t elapsed = current - prior;
    return elapsed <= SKY_ATMOSPHERE_MAX_STEP ? (int)elapsed : -1;
}

typedef struct {
    int view, variant, camera_mode, atmosphere;
    uint32_t tick;
} SkyAtmosphereKey;

static inline int sky_atmosphere_interpolates(SkyAtmosphereKey current, SkyAtmosphereKey prior) {
    if (current.camera_mode != prior.camera_mode) return 0;
    if (current.view >= 0 && (prior.view < 0 || current.variant != prior.variant)) return 0;
    if (current.atmosphere > 0 &&
        (current.atmosphere != prior.atmosphere || sky_atmosphere_elapsed(prior.tick, current.tick) < 0)) return 0;
    return 1;
}

static inline float sky_phase_for_cycle(uint32_t prior, uint32_t current, float alpha, uint32_t cycle) {
    const int elapsed = sky_atmosphere_elapsed(prior, current);
    const uint32_t start = elapsed < 0 ? current : prior;
    return ((float)(start & (cycle-1u)) + (elapsed < 0 ? 0.f : alpha*(float)elapsed)) / (float)cycle;
}

static inline float sky_atmosphere_phase(uint32_t prior, uint32_t current, float alpha) {
    return sky_phase_for_cycle(prior, current, alpha, SKY_ATMOSPHERE_CYCLE);
}

/* Bounds of the enclosed floor with the three observation windows, in the game's camera coordinates. */
static inline int jupiter_window_deck(const int32_t eye[3]) {
    return eye[0] >= 2480 && eye[0] <= 3840 && eye[1] >= 2624 && eye[1] < 2880 &&
           eye[2] >= 1660 && eye[2] <= 3570;
}

static inline float sky_orbit_phase(uint32_t prior, uint32_t current, float alpha) {
    return sky_phase_for_cycle(prior, current, alpha, SKY_ORBIT_CYCLE);
}

static inline float sky_dream_phase(uint32_t prior, uint32_t current, float alpha) {
    return sky_phase_for_cycle(prior, current, alpha, SKY_DREAM_CYCLE);
}
