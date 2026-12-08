#include "game/render/impact_geometry.h"
#include "game/render/impact_indicator.h"
#include "game_host.h"
#include "gpu.h"
#include "mod_plugins.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>

namespace {
std::array<uint8_t, 2 * 1024 * 1024> ram{};
GteCameraPose camera{};
GpuDisplayInfo display{};
int reads = 0, failures = 0;
bool auto_aim = false;
double slope = 0.0;

void expect(bool condition, const char* message) {
    if (!condition) { ++failures; std::cerr << message << '\n'; }
}

void put(uint32_t address, uint32_t value, int bytes = 4) {
    for (int byte = 0; byte < bytes; ++byte) ram[(address & 0x1FFFFFu) + byte] = static_cast<uint8_t>(value >> (8 * byte));
}

uint32_t read(uint32_t address, int bytes) {
    ++reads;
    uint32_t value = 0;
    for (int byte = 0; byte < bytes; ++byte) value |= static_cast<uint32_t>(ram[(address & 0x1FFFFFu) + byte]) << (8 * byte);
    return value;
}

uint64_t identity(int x, int y, int z) {
    return (uint64_t{1} << 63) | static_cast<uint16_t>(x) | (static_cast<uint64_t>(static_cast<uint16_t>(y)) << 16) |
           (static_cast<uint64_t>(static_cast<uint16_t>(z)) << 32);
}

void wall(uint32_t sequence, int depth, int top = 0, int left = -1024) {
    psx_game_impact_triangle(sequence, identity(left, -1024, depth), identity(left + 2048, -1024, depth),
                             identity(left + 1024, 1024, depth), top, top + 239, 0.0);
}

void seed() {
    ram.fill(0);
    put(0x80077627u, 1, 1);
    put(0x80071484u, 1, 1);
    put(0x80071714u, 0x80010000u);
    put(0x8001000Cu, 0x80011000u);
    put(0x80010085u, 1, 1);
    put(0x80056A55u, 1, 1);
    put(0x80056A61u, 0, 1);
    put(0x80056A6Du, 1, 1);
    put(0x80056A94u, 26);
    put(0x80011008u, 32);
    put(0x80011021u, 48, 1);
    put(0x80011022u, 32, 1);
    put(0x80057998u, 256, 2);
    put(0x800775BCu, 100);
    put(0x800775C0u, 200);
    put(0x800775C4u, 300);
    camera = {};
    camera.rotation[0] = camera.rotation[4] = camera.rotation[8] = 4096;
    camera.offset[0] = -1600; camera.offset[1] = -2560; camera.offset[2] = 800;
    camera.centre_x16 = 160 << 16; camera.centre_y16 = 120 << 16;
    camera.focal = 160;
    camera.squash_num = camera.squash_den = 1;
    display = {};
    display.width = 320; display.height = 240;
    auto_aim = false;
    slope = 0.0;
}
} // namespace

extern "C" uint32_t psx_mod_read_word(uint32_t address) { return read(address, 4); }
extern "C" uint16_t psx_mod_read_half(uint32_t address) { return static_cast<uint16_t>(read(address, 2)); }
extern "C" uint8_t psx_mod_read_byte(uint32_t address) { return static_cast<uint8_t>(read(address, 1)); }
extern "C" int disruptor_mouse_crosshair(void) { return 1; }
extern "C" int disruptor_mouse_crosshair_shown(void) { return 1; }
extern "C" int disruptor_mouse_aim_enabled(void) { return 1; }
extern "C" int disruptor_mouse_vertical_look_enabled(void) { return 1; }
extern "C" int disruptor_mouse_auto_aim(void) { return auto_aim; }
extern "C" int disruptor_vertical_camera_input_allowed(void) { return 1; }
extern "C" double disruptor_vertical_camera_requested_slope(void) { return slope; }
extern "C" int disruptor_camera_projection_get(void) { return PSX_CAMERA_LEGACY; }
extern "C" int ws_nw_present_width(void) { return 320; }
extern "C" int gpu_geometry_correction_enabled(void) { return 1; }
extern "C" void gpu_get_display_info(GpuDisplayInfo* info) { *info = display; }
extern "C" int gte_pose_get(uint32_t sequence, GteCameraPose* pose) {
    if (sequence != camera.sequence) return 0;
    *pose = camera;
    return 1;
}

int main() {
    using namespace disruptor::impact_indicator;
    using namespace disruptor::crosshair;
    seed();
    reads = 0;
    begin_pose(1, 0);
    wall(1, 2048);
    expect(!enabled() && !psx_game_impact_active && !shown(static_cast<int>(display.display_y)).visible && !reads, "disabled indicator reads no guest data");
    set_enabled(true);
    camera.sequence = 1;
    begin_pose(1, 0);
    begin_pose(2, -1);
    expect(psx_game_impact_active, "the unrecognised next pose cannot stop the earlier draw band from receiving polygons");
    wall(1, 4096);
    wall(1, 2048);
    const auto near = shown(static_cast<int>(display.display_y));
    expect(near.visible && std::abs(near.x) < 0.0001 && std::abs(near.y - 1.0 / 12.0) < 0.0001,
           "a newly equipped primary-only shot predicts the nearest wall before any shot has set the last ammunition index");
    camera.sequence = 3;
    begin_pose(3, 0);
    wall(3, 4096);
    const auto far = shown(static_cast<int>(display.display_y));
    expect(far.visible && std::abs(far.y - near.y / 2.0) < 0.0001, "more distant impacts approach the centre");
    camera.sequence = 4;
    begin_pose(4, 240);
    expect(shown(static_cast<int>(display.display_y)).visible, "an unprocessed other draw band does not erase the displayed frame's marker");
    display.display_y = 240;
    expect(!shown(static_cast<int>(display.display_y)).visible, "a displayed new draw band without eligible triangles has no stale hit");
    display.display_y = 0;
    camera.sequence = 5;
    camera.focal = 128;
    begin_pose(5, 0);
    expect(shown(static_cast<int>(display.display_y)).visible, "a future pose does not replace the page already drawn by the GPU");
    psx_game_impact_begin_band(0);
    expect(!shown(static_cast<int>(display.display_y)).visible, "a new GPU draw with no eligible geometry cannot reuse old hits");
    wall(5, 2048);
    expect(shown(static_cast<int>(display.display_y)).visible && std::abs(shown(static_cast<int>(display.display_y)).y - near.y * 0.8) < 0.0001, "the marker uses the frame's actual FoV");
    camera.sequence = 6;
    begin_pose(6, 0);
    wall(6, 2048, 0, 1000);
    expect(!shown(static_cast<int>(display.display_y)).visible, "a frame with no intersection does not reuse an old hit");
    auto_aim = true;
    begin_pose(7, 0);
    psx_game_impact_begin_band(0);
    expect(!shown(static_cast<int>(display.display_y)).visible, "native auto-aim does not predict a free shot in its frame");
    auto_aim = false;
    put(0x80071484u, 2, 1);
    begin_pose(8, 0);
    psx_game_impact_begin_band(0);
    expect(!shown(static_cast<int>(display.display_y)).visible, "an unready weapon hides the estimate in its frame");
    put(0x80071484u, 1, 1);
    put(0x80010086u, 1, 1);
    put(0x80056A90u, 1);
    put(0x80011038u + 8u, 32);
    put(0x80011038u + 16u, 16);
    put(0x80011038u + 33u, 48, 1);
    put(0x80011038u + 34u, 32, 1);
    camera.sequence = 9;
    camera.focal = 160;
    begin_pose(9, 0);
    wall(9, 2048);
    expect(shown(static_cast<int>(display.display_y)).visible && std::abs(shown(static_cast<int>(display.display_y)).y - near.y / 2.0) < 0.0001,
           "available secondary ammunition selects the native second record even after a primary shot");
    put(0x80056A90u, 0);
    put(0x80010086u, 0, 1);
    slope = 0.25;
    camera.sequence = 10;
    camera.centre_y16 = 160 << 16;
    begin_pose(10, 0);
    wall(10, 2048);
    expect(shown(static_cast<int>(display.display_y)).visible && std::abs(shown(static_cast<int>(display.display_y)).y - 25.0 / 240.0) < 0.0001,
           "the requested native shot slope and the same shifted projection horizon agree");
    const Style style{2, 70, 3, 90};
    const auto plain = packed(style), with = packed(style, near);
    const auto recovered = unpacked_impact(with);
    expect(plain != with && !unpacked_impact(plain).visible && recovered.visible &&
           std::abs(recovered.y - near.y) < 1.0 / kImpactUnits && unpacked(with).size == style.size &&
           unpacked(with).shape == style.shape && unpacked(with).colour == style.colour && unpacked(with).opacity == style.opacity,
           "impact changes the crosshair layer key but preserves its existing style bits");
    expect(packed(style, far) != with, "moving impact invalidates the reused UI layer");
    const auto letterboxed = in_drawable(near, 960, 540, 720);
    expect(letterboxed.visible && std::abs(letterboxed.y - near.y * 0.75) < 0.0001 && packed(style, letterboxed) != with,
           "letterbox changes the marker's drawable position and the cached layer key");
    const auto wide = in_drawable({1.7f, 0.0f, true}, 3200, 900, 900);
    expect(wide.visible && unpacked_impact(packed(style, wide)).visible &&
               std::abs(unpacked_impact(packed(style, wide)).x - wide.x) < 1.0f / kImpactUnits,
           "the horizontal marker covers the actual ultrawide picture");
    expect(!in_drawable({0.0f, 0.6f, true}, 960, 540, 720).visible,
           "a point outside the picture cannot be scaled into its black bars");
    auto_aim = true;
    for (uint32_t sequence = 11; sequence <= 14; ++sequence) begin_pose(sequence, 0);
    expect(!psx_game_impact_active && !shown(static_cast<int>(display.display_y)).visible, "after all usable draw bands expire there is no extra geometry work");

    seed();
    reset();
    // A Phase Repeater needs three units of its selected ammunition pool.
    put(0x80077627u, 4, 1);
    put(0x80071484u, 4, 1);
    put(0x80010085u, 4, 1);
    put(0x80056A58u, 2, 1);
    put(0x80056A64u, 3, 1);
    put(0x80056A70u, 3, 1);
    put(0x80056A98u, 20);
    put(0x80056A9Cu, 2);
    put(0x80011038u + 8u, 32);
    put(0x80011038u + 16u, 16);
    put(0x80011038u + 34u, 32, 1);
    camera.sequence = 1;
    begin_pose(1, 0);
    wall(1, 2048);
    expect(shown(0).visible && std::abs(shown(0).y - near.y) < 0.0001,
           "below the native shot cost the next shot uses the primary record");
    put(0x80056A9Cu, 3);
    camera.sequence = 2;
    begin_pose(2, 0);
    wall(2, 2048);
    expect(shown(0).visible && std::abs(shown(0).y - near.y / 2.0) < 0.0001,
           "exactly enough secondary ammunition selects the secondary record before firing");
    put(0x80056A9Cu, 0);
    put(0x80010086u, 3, 1);
    camera.sequence = 3;
    begin_pose(3, 0);
    wall(3, 2048);
    expect(shown(0).visible && std::abs(shown(0).y - near.y) < 0.0001,
           "depleting the secondary pool returns to primary without waiting for another shot");
    put(0x80056A64u, 2, 1);
    camera.sequence = 4;
    begin_pose(4, 0);
    wall(4, 2048);
    expect(shown(0).visible && std::abs(shown(0).y - near.y) < 0.0001,
           "identical primary and secondary indices select record zero");
    put(0x80056A64u, 255, 1);
    camera.sequence = 5;
    begin_pose(5, 0);
    psx_game_impact_begin_band(0);
    expect(!shown(0).visible, "an out-of-range ammunition pool cannot select a firing record");

    seed();
    reset();
    camera.sequence = 1;
    begin_pose(1, 0);
    begin_pose(2, 0);
    psx_game_impact_begin_list();
    psx_game_impact_begin_band(0);
    psx_game_impact_begin_band(0);
    wall(1, 2048);
    psx_game_impact_end_list();
    expect(shown(0).visible, "a list for a queued pose cannot mark the later pose of the same band as drawn");
    psx_game_impact_begin_list();
    psx_game_impact_begin_band(0);
    psx_game_impact_end_list();
    expect(!shown(0).visible, "the next actual list overwriting that band invalidates the prior hit");

    reset();
    camera.sequence = 1;
    begin_pose(1, 0);
    begin_pose(2, 0);
    psx_game_impact_begin_list();
    psx_game_impact_begin_band(0);
    camera.sequence = 2;
    wall(2, 2048);
    psx_game_impact_end_list();
    expect(shown(0).visible, "the exact triangle's provenance corrects the provisional band association");
    psx_game_impact_begin_list();
    psx_game_impact_begin_band(0);
    psx_game_impact_end_list();
    expect(!shown(0).visible, "a later draw supersedes a hit even if that later list belongs to an earlier pose");
    begin_pose(5, 240);
    expect(!shown(0).visible, "expiration of the last actual draw cannot bring back an older image's hit");

    reset();
    camera.sequence = 1;
    begin_pose(1, 0);
    begin_pose(2, 0);
    begin_pose(3, 240);
    psx_game_impact_begin_list();
    psx_game_impact_begin_band(0);
    wall(1, 2048);
    psx_game_impact_begin_band(240);
    psx_game_impact_begin_band(0);
    psx_game_impact_end_list();
    expect(shown(0).visible && !shown(240).visible, "a list keeps its original association when returning to another band");
    psx_game_impact_begin_list();
    psx_game_impact_begin_band(0);
    psx_game_impact_end_list();
    expect(!shown(0).visible, "only the next list consumes the next pose for that band");

    reset();
    camera.sequence = 1;
    begin_pose(1, 0);
    begin_pose(2, 0);
    begin_pose(3, 240);
    psx_game_impact_begin_band(0);
    wall(1, 2048);
    expect(shown(0).visible, "direct drawing can display the first pose");
    psx_game_impact_begin_band(240);
    psx_game_impact_begin_band(0);
    expect(!shown(0).visible, "a return to a band outside a linked list begins an independent draw");

    for (int other_top = -1; other_top < 512; ++other_top) {
        if (other_top == 0) continue;
        reset();
        camera.sequence = 1;
        begin_pose(1, 0);
        begin_pose(2, 0);
        psx_game_impact_begin_band(0);
        wall(1, 2048);
        expect(shown(0).visible, "direct drawing initially displays the selected pose");
        psx_game_impact_begin_band(other_top);
        psx_game_impact_begin_band(0);
        expect(!shown(0).visible, "switching to any other direct band ends the preceding association, even outside the frame");
    }

    reset();
    seed();
    camera.sequence = 1;
    begin_pose(1, 0);
    wall(1, 2048);
    const auto stationary = shown(0);
    camera.sequence = 2;
    camera.offset[1] -= 32;
    begin_pose(2, 0);
    lift_camera_shift(42, 100);
    lift_camera_shift(2, 4);
    lift_camera_shift(2, 4);
    wall(2, 2048);
    const auto lifted = shown(0);
    expect(stationary.visible && lifted.visible && std::abs(stationary.x - lifted.x) < .0001 &&
           std::abs(stationary.y - lifted.y) < .0001,
           "a lift's presentation half step moves the predicted shot with the camera exactly once");
    camera.sequence = 3;
    camera.offset[1] += 32;
    begin_pose(3, 0);
    wall(3, 2048);
    expect(shown(0).visible && std::abs(shown(0).y - stationary.y) < .0001,
           "the unshifted next pose never inherits a lift's previous correction");

    set_enabled(false);
    reads = 0;
    begin_pose(15, 0);
    wall(15, 2048);
    expect(!shown(static_cast<int>(display.display_y)).visible && !reads, "turning off the option clears its data and returns to the idle path");
    return failures ? 1 : 0;
}
