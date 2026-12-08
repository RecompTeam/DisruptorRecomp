#include "game/render/impact_indicator.h"

#include "game/input/mouse_aim.h"
#include "game/input/vertical_camera.h"
#include "game/render/impact_geometry.h"
#include "game_host.h"
#include "gte_pose.h"
#include "gpu.h"
#include "mod_plugins.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>

extern "C" { int psx_game_impact_active = 0; }

namespace disruptor::impact_indicator {
namespace {

using namespace impact_geometry;

constexpr uint32_t kPlayer = 0x80071714u, kSelected = 0x80077627u, kHeld = 0x80071484u;
constexpr uint32_t kPosition = 0x800775BCu, kHeading = 0x80077624u;
constexpr uint32_t kDirectionX = 0x80057998u, kDirectionZ = 0x80057798u;
constexpr uint32_t kPrimaryAmmo = 0x80056A54u, kSecondaryAmmo = 0x80056A60u, kAmmoCost = 0x80056A6Cu;
constexpr uint32_t kAmmo = 0x80056A90u, kAmmoPools = 8u, kRecordBytes = 56u;
constexpr uint32_t kPoseAge = 3u;

struct Frame {
    uint32_t sequence = 0;
    uint64_t draw_order = 0;
    Ray ray;
    GteCameraPose camera{};
    bool seen = false, hit = false;
    int top = -1, bottom = -1;
    int32_t lift_height = 0;
    double nearest = 0.0, yaw = 0.0;
    int projection = PSX_CAMERA_LEGACY;
    double half_width = 160.0;
};

struct DrawBand {
    uint32_t sequence = 0;
    uint64_t order = 0;
    int top = -1;
    bool provisional = false;
};

struct DrawList {
    std::array<DrawBand, 8> bands;
    bool active = false;
};

bool g_enabled = false;
std::array<Frame, 8> g_frames;
uint32_t g_latest = 0;
uint64_t g_draw_order = 0;
DrawList g_list;

DrawBand* band_binding(int top, bool create) {
    if (!g_list.active) {
        DrawBand& band = g_list.bands.front();
        if (band.top == top) return &band;
        // A switch between direct draw bands ends the preceding association.
        band = {};
        if (!create) return nullptr;
        band.top = top;
        return &band;
    }
    DrawBand* vacant = nullptr;
    for (DrawBand& band : g_list.bands) {
        if (band.top == top) return &band;
        if (!vacant && band.top < 0) vacant = &band;
    }
    if (!create || !vacant) return nullptr;
    vacant->top = top;
    return vacant;
}

bool in_ram(uint32_t pointer, uint32_t last) { return pointer >= 0x80000000u && pointer <= 0x801FFFFFu - last; }
int32_t word(uint32_t address) { return static_cast<int32_t>(psx_mod_read_word(address)); }
int16_t half(uint32_t address) { return static_cast<int16_t>(psx_mod_read_half(address)); }

// 0x80032774 chooses the secondary pool when it covers the shot cost, before 0x80032E30 selects the firing record.
std::optional<uint32_t> next_firing_slot(uint8_t held) {
    const uint32_t primary = psx_mod_read_byte(kPrimaryAmmo + held);
    const uint32_t secondary = psx_mod_read_byte(kSecondaryAmmo + held);
    if (primary >= kAmmoPools || secondary >= kAmmoPools) return {};
    if (primary == secondary) return 0u;
    const int cost = psx_mod_read_byte(kAmmoCost + held);
    return word(kAmmo + 4u * secondary) >= cost ? 1u : 0u;
}

std::optional<Ray> weapon_ray() {
    if (!disruptor_mouse_crosshair() || !disruptor_mouse_aim_enabled() || !disruptor_mouse_vertical_look_enabled() ||
        disruptor_mouse_auto_aim() || !disruptor_vertical_camera_input_allowed()) return {};
    const uint8_t held = psx_mod_read_byte(kHeld);
    if (held == 0 || held >= 10 || held != psx_mod_read_byte(kSelected)) return {};
    const uint32_t player = psx_mod_read_word(kPlayer);
    if (!in_ram(player, 0x87u) || psx_mod_read_byte(player + 0x7Fu) || psx_mod_read_byte(player + 0x85u) != held) return {};
    const auto slot = next_firing_slot(held);
    if (!slot) return {};
    const uint32_t records = psx_mod_read_word(player + 12u);
    if (!in_ram(records, *slot * kRecordBytes + 34u)) return {};
    const uint32_t record = records + *slot * kRecordBytes;
    const int kind = psx_mod_read_byte(record + 32u), speed = psx_mod_read_byte(record + 34u);
    int forward = word(record + 8u);
    const int height = word(record + 16u);
    if (kind > 8 || kind == 4 || kind == 5 || speed <= 0 || speed > 127 || forward < -256 || forward > 256 ||
        height < -256 || height > 256) return {};
    if (held == 9u && ((3u * psx_mod_read_byte(player + 0x87u) + psx_mod_read_byte(player + 0x7Du)) & 1u)) forward += 16;
    const uint8_t heading = psx_mod_read_byte(kHeading);
    const int direction_x = half(kDirectionX + 2u * heading), direction_z = half(kDirectionZ + 2u * heading);
    if (std::abs(direction_x) > 256 || std::abs(direction_z) > 256 || (!direction_x && !direction_z)) return {};
    const int32_t player_x = word(kPosition), player_z = word(kPosition + 4u), player_y = word(kPosition + 8u);
    if (std::abs(static_cast<int64_t>(player_x)) > 1000000 || std::abs(static_cast<int64_t>(player_z)) > 1000000 ||
        std::abs(static_cast<int64_t>(player_y)) > 1000000) return {};
    const double x = player_x + ((direction_x * forward) >> 8), z = player_z + ((direction_z * forward) >> 8);
    const double y = player_y + height - 12;
    const int base_speed = kind <= 1 || kind == 6 ? 32 : speed;
    int64_t vx = base_speed * direction_x, vz = base_speed * direction_z;
    if (kind >= 7) {
        vx += word(kPosition + 24u) >> 4;
        vz += word(kPosition + 28u) >> 4;
    }
    if (vx < -32768 || vx > 32767 || vz < -32768 || vz > 32767) return {};
    const double slope = disruptor_vertical_camera_requested_slope();
    const int64_t limit = 160 * speed;
    const int64_t vy = std::clamp(static_cast<int64_t>(std::llround(std::hypot(static_cast<double>(vx), static_cast<double>(vz)) *
                                                                   slope)), -limit, limit);
    const Vector step{static_cast<double>(-(vz >> 6)), static_cast<double>(-(vy >> 6)), static_cast<double>(vx >> 6)};
    if (step[0] == 0.0 && step[2] == 0.0) return {};
    const unsigned timer = psx_mod_read_byte(record + 33u);
    return Ray{{-8.0 * z, -8.0 * y, 8.0 * x}, step, static_cast<double>(timer ? timer : 256u)};
}

} // namespace

bool enabled() { return g_enabled; }

void reset() {
    psx_game_impact_active = 0;
    g_latest = 0;
    g_draw_order = 0;
    g_frames = {};
    g_list = {};
}

void set_enabled(bool value) {
    if (g_enabled == value) return;
    g_enabled = value;
    reset();
}

void begin_pose(uint32_t sequence, int top) {
    if (!g_enabled) return;
    if (!g_list.active) g_list = {};
    g_latest = sequence;
    Frame& frame = g_frames[sequence & 7u];
    frame = {};
    frame.sequence = sequence;
    frame.projection = gpu_geometry_correction_enabled() ? disruptor_camera_projection_get() : PSX_CAMERA_LEGACY;
    frame.half_width = std::max(320, ws_nw_present_width()) * 0.5;
    if (top >= 0 && top <= 512 - 240) { frame.top = top; frame.bottom = top + 239; }
    const auto ray = sequence && frame.top >= 0 ? weapon_ray() : std::nullopt;
    if (ray) { frame.ray = *ray; frame.nearest = ray->reach; }
    // An earlier draw band can still be receiving its packets after a new pose begins.
    psx_game_impact_active = std::any_of(g_frames.begin(), g_frames.end(), [](const Frame& candidate) {
        return candidate.sequence && g_latest - candidate.sequence <= kPoseAge && candidate.ray.reach > 0.0;
    });
}

void lift_camera_shift(uint32_t sequence, int32_t height_delta) {
    if (!g_enabled || !sequence) return;
    Frame& frame = g_frames[sequence & 7u];
    if (frame.sequence != sequence || frame.seen || frame.ray.reach <= 0.0) return;
    // The lift's drawn camera and the predicted shot must share the same half step.
    frame.ray.origin[1] -= 8.0 * (static_cast<double>(height_delta) - frame.lift_height);
    frame.lift_height = height_delta;
}

crosshair::Impact shown(int display_y) {
    if (!g_enabled || !psx_game_impact_active || !disruptor_mouse_crosshair_shown()) return {};
    if (display_y < 0 || display_y >= 512) return {};
    const Frame* best = nullptr;
    for (const Frame& frame : g_frames) {
        if (!frame.draw_order || !frame.sequence || display_y < frame.top || display_y > frame.bottom)
            continue;
        if (!best || frame.draw_order > best->draw_order) best = &frame;
    }
    if (!best || g_latest - best->sequence > kPoseAge || !best->seen || !best->hit) return {};
    const auto offset = project(point(best->ray, best->nearest), best->camera, best->yaw, best->projection, best->half_width);
    if (!offset) return {};
    return {static_cast<float>(offset->x), static_cast<float>(offset->y), true};
}

} // namespace disruptor::impact_indicator

extern "C" void psx_game_impact_begin_list(void) {
    using namespace disruptor::impact_indicator;
    g_list = {};
    g_list.active = true;
}

extern "C" void psx_game_impact_end_list(void) {
    using namespace disruptor::impact_indicator;
    g_list = {};
}

extern "C" void psx_game_impact_begin_band(int top) {
    using namespace disruptor::impact_indicator;
    if (!psx_game_impact_active) return;
    if (band_binding(top, false) || top < 0 || top > 512 - 240) return;
    Frame* best = nullptr;
    bool known = false;
    for (Frame& frame : g_frames) {
        if (!frame.sequence || g_latest - frame.sequence > kPoseAge || top != frame.top) continue;
        known = true;
        if (frame.draw_order) continue;
        if (!best || g_latest - frame.sequence > g_latest - best->sequence) best = &frame;
    }
    if (known) {
        DrawBand* band = band_binding(top, true);
        if (!band || !best) return;
        band->sequence = best->sequence;
        band->order = ++g_draw_order;
        band->provisional = true;
        best->draw_order = band->order;
    }
}

extern "C" void psx_game_impact_triangle(uint32_t sequence, uint64_t first, uint64_t second, uint64_t third,
                                         int top, int bottom, double yaw) {
    using namespace disruptor::impact_indicator;
    using namespace disruptor::impact_geometry;
    if (!psx_game_impact_active || !sequence || !(first >> 63) || !(second >> 63) || !(third >> 63)) return;
    Frame& frame = g_frames[sequence & 7u];
    if (frame.sequence != sequence || g_latest - sequence > kPoseAge || frame.top < 0 ||
        top < frame.top || top > frame.bottom || bottom < top) return;
    DrawBand* band = band_binding(frame.top, true);
    if (!band) return;
    // A source identity is authoritative if the list's initial band-only association was wrong.
    if (band->sequence != sequence) {
        if (band->provisional) {
            Frame& guessed = g_frames[band->sequence & 7u];
            if (guessed.sequence == band->sequence && guessed.draw_order == band->order) guessed.draw_order = 0;
        }
        band->sequence = sequence;
        band->order = ++g_draw_order;
    }
    band->provisional = false;
    frame.draw_order = band->order;
    if (frame.ray.reach <= 0.0) return;
    if (!frame.seen) {
        if (!gte_pose_get(sequence, &frame.camera)) return;
        frame.seen = true;
        frame.yaw = yaw;
    }
    const auto time = intersect(frame.ray, world_vertex(first, frame.camera), world_vertex(second, frame.camera),
                                world_vertex(third, frame.camera), frame.nearest);
    if (time) { frame.nearest = *time; frame.hit = true; }
}
