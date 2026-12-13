#include "cpu_state.h"
#include "game/frame/stock_frames.h"
#include "game/render/archive_terminal.h"
#include "game/render/ddgi_level.h"
#include "game/render/impact_indicator.h"
#include "game/render/lighting_objects.h"
#include "game/render/shock_animation.h"
#include "gpu_ddgi.h"
#include "gpu.h"
#include "gpu_render.h"
#include "gpu_world_texel.h"
#include "gte_precision.h"
#include "mod_plugins.h"
#include "psx_video_timing.h"

#include <cstdint>
#include <cstdio>
#include <iterator>

namespace {

constexpr uint32_t kDrawWorld = 0x80040E68u;
constexpr uint32_t kVSync = 0x8004B3D4u;
constexpr uint32_t kFrameWait = 0x80043E84u; /* where the frame loop's wait after its last draw returns to */
constexpr uint32_t kCameraX = 0x800775CCu;     /* a vertex the GTE gets is world x plus this */
constexpr uint32_t kCameraHeight = 0x800775D0u; /* in eighths of the vertices' unit */
constexpr uint32_t kCameraZ = 0x800775C8u;     /* a vertex the GTE gets is world z less this */
constexpr uint32_t kMission = 0x80071354u;     /* gp+0x208 */
constexpr uint32_t kLoadedMission = 0x80071518u;
constexpr uint32_t kTextureTable = 0x8007162Cu;
constexpr uint32_t kTextureCount = 0x800717B4u;

/* Panorama u is minus the heading in turns, and heading zero faces +x. */
constexpr GpuDdgiSkyLight kGauntletSun{301.0f, 30.0f, {1.0f, 0.94f, 0.83f}, 0.81f, 0.55f, 1.5f, 0.46f, 1};
constexpr GpuDdgiSkyLight kFactorySun{49.0f, 49.0f, {1.0f, 0.82f, 0.51f}, 0.58f, 0.44f, 2.6f, 0.44f, 1};
constexpr GpuDdgiSkyLight kRooftopsSun{132.0f, 26.0f, {1.0f, 0.88f, 0.71f}, 0.93f, 0.62f, 1.5f, 0.43f, 1};
constexpr GpuDdgiSkyLight kJupiterSun{26.2376f, 45.6823f, {1.0f, 0.53f, 0.35f}, 1.05f, 0.58f, 2.1f, 0.82f, 1};
constexpr GpuDdgiSkyLight kTritonMoon{328.0f, 18.0f, {0.45f, 0.73f, 1.0f}, 0.54f, 0.23f, 1.15f, 0.58f, 1};
constexpr GpuDdgiSkyLight kMissionSixSun{48.63f, 32.26f, {1.0f, 0.69f, 0.43f}, 0.78f, 0.48f, 2.0f, 0.53f, 1};
constexpr GpuDdgiSkyLight kPrisonMoon{132.0f, 41.0f, {0.54f, 0.61f, 0.92f}, 0.46f, 0.24f, 1.6f, 0.32f, 1};
/* Diffuse profiles use only sky visibility. Their horizon colour tints the distance. */
constexpr GpuDdgiSkyLight kAntarcticaSky{0, 0, {0.70f, 0.83f, 1.0f}, 0, 0, 1, 0.52f, 0};
constexpr GpuDdgiSkyLight kIoSky{0, 0, {0.94f, 0.50f, 0.12f}, 0, 0, 1, 0.35f, 0};
constexpr GpuDdgiSkyLight kOrbitSky{0, 0, {0.18f, 0.45f, 0.91f}, 0, 0, 1, 0.56f, 0};
constexpr GpuDdgiSkyLight kDreamSky{0, 0, {0.91f, 0.07f, 0.035f}, 0, 0, 1, 0.68f, 0};
constexpr GpuDdgiSkyLight kFortressSky{0, 0, {0.42f, 0.37f, 0.63f}, 0, 0, 1, 0.58f, 0};

const GpuDdgiSkyLight *sky_light(int mission) {
    switch (mission) {
        case 1: return &kGauntletSun;
        case 2: return &kFactorySun;
        case 3: return &kRooftopsSun;
        case 4: return &kJupiterSun;
        case 5: return &kTritonMoon;
        case 6: return &kMissionSixSun;
        case 8: return &kAntarcticaSky;
        case 9: return &kIoSky;
        case 11: return &kOrbitSky;
        case 12: return &kDreamSky;
        case 14: return &kPrisonMoon;
        case 15: return &kFortressSky;
        default: return nullptr;
    }
}

void camera_offset(int32_t offset[3]) {
    /* The game's words wrap as 32-bit integers: negate and scale them the same way, without signed overflow. */
    offset[0] = static_cast<int32_t>(0u - psx_mod_read_word(kCameraX));
    offset[1] = static_cast<int32_t>(0u - 8u * psx_mod_read_word(kCameraHeight));
    offset[2] = static_cast<int32_t>(psx_mod_read_word(kCameraZ));
}

extern "C" int disruptor_draw_band_top(uint32_t context);
extern "C" void disruptor_note_draw_pose(int top, uint32_t sequence);

bool flow_layout(uint32_t first, int mission) {
    const uint32_t table = psx_mod_read_word(kTextureTable), count = psx_mod_read_word(kTextureCount);
    const uint32_t tiles = mission == 9 ? 9u : 4u;
    const uint32_t end = first + tiles;
    if (count < end || count > 1024u || (table & 3u) || table < 0x80000000u || table > 0x80200000u - end * 8u)
        return false;
    uint32_t words[18];
    for (uint32_t index = 0; index < 2u * tiles; ++index)
        words[index] = psx_mod_read_word(table + first * 8u + index * 4u);
    return (mission == 9 ? psx_io_lava_layout(words) : psx_flow_layout(words, mission)) != 0;
}

void world_draw(CPUState *cpu, uint32_t) {
    gpu_temporal_sprites_begin_frame();
    gte_pose_begin();
    const int band = cpu ? disruptor_draw_band_top(cpu->gpr[4]) : -1;
    disruptor_note_draw_pose(band, gte_pose_current_sequence());
    if (disruptor::impact_indicator::enabled())
        disruptor::impact_indicator::begin_pose(gte_pose_current_sequence(), band);
    const uint8_t mission = psx_mod_read_byte(kMission);
    const uint8_t loaded_mission = psx_mod_read_byte(kLoadedMission);
    const bool loaded = mission == loaded_mission;
    const bool gauntlet = mission == 1u && loaded;
    int32_t eye[3]{};
    if (gauntlet) camera_offset(eye);
    disruptor::archive_terminal::update(gauntlet, eye);
    const bool factory = mission == 2u && loaded;
    const bool dream = mission == 11u && loaded_mission == 12u && flow_layout(104u, 12);
    const bool mars = mission == 6u && loaded && flow_layout(150u, 6);
    const bool io = mission == 8u && loaded_mission == 9u && flow_layout(0u, 9);
    const int material_mission = dream ? 12 : io ? 9 : (factory || mars || mission == 13u ? mission : 0);
    const auto tick = psx_mod_read_word(disruptor::stock_frames::kTicks);
    const auto strip = disruptor::shock_animation::strip(disruptor::Guest{});
    const auto pulses = psx_mod_read_word(0x80077640u) & 0xffffu;
    gl_renderer_set_level_materials(material_mission, tick, strip, pulses);
    gl_renderer_set_ddgi_mission(loaded_mission);
    if (gl_renderer_ddgi_shadows() || gl_renderer_ddgi_lamps()) {
        disruptor::lighting_objects::capture(gte_pose_current_sequence(), loaded_mission, gl_renderer_ddgi_shadows(),
                                            gl_renderer_ddgi_lamps());
        gpu_ddgi_note_world(gte_pose_current_sequence(), tick, psx_video_timing_is_pal() ? 50 : 60, strip);
    }
    disruptor::ddgi_level::begin_moving_frame(gte_pose_current_sequence());
    /* Training and Jupiter keep their daylight terms in the fit so the indoor lamps retain their baked shares. */
    const GpuDdgiSkyLight *profile = sky_light(loaded_mission);
    const bool authored = profile && profile->light_scale > 0.0f;
    /* Reactor, Antarctica, Io, Orbiting Habitat, Dream and Fortress. */
    const bool sun_blocked = (loaded_mission >= 7u && loaded_mission <= 9u) || loaded_mission == 11u ||
                             loaded_mission == 12u || loaded_mission == 15u;
    const bool retain_daylight = profile == &kGauntletSun || profile == &kJupiterSun;
    const int asked = !gl_renderer_ddgi_sun() || (authored && !retain_daylight) || sun_blocked
                          ? -1 : loaded_mission == 1u ? 1 : 0;
    gl_renderer_ddgi_sun_ask(asked, 35.0f, 50.0f);
    disruptor::ddgi_level::publish_if_changed();
}

void frame_waits(CPUState *cpu, uint32_t) {
    if (cpu && cpu->gpr[31] == kFrameWait) {
        disruptor::ddgi_level::publish_moving_frame(gte_pose_current_sequence());
        gpu_ddgi_draw_probes();
    }
}

PSX_MOD_CONSTRUCTOR(register_disruptor_ddgi_view) {
    gte_set_pose_offset_reader(camera_offset);
    if (!psx_mod_register_function_entry_plugin("disruptor.ddgi.world", kDrawWorld, world_draw) ||
        !psx_mod_register_function_entry_plugin("disruptor.ddgi.vsync", kVSync, frame_waits))
        std::fprintf(stderr, "disruptor: failed to register the probe lighting hooks\n");
}

} // namespace

extern "C" int psx_game_ddgi_sky_light(int mission, GpuDdgiSkyLight *light) {
    const GpuDdgiSkyLight *profile = sky_light(mission);
    if (!profile) return 0;
    *light = *profile;
    return 1;
}
