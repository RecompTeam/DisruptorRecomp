#include "gpu_ddgi_work.h"

#include <array>
#include <iostream>
#include <limits>

int main() {
    std::array<uint32_t, DDGI_WORK_CAPACITY * 2> work{};
    constexpr int cells[][3] = {{0, 0, 0}, {50, 50, 50}, {2, 0, 0}, {1, 0, 0}, {40, 0, 0}, {0, 0, 0}};
    float lights[12] = {0, 0, 0, 600};
    int failures = 0;
    auto expect = [&](bool valid, const char *message) {
        if (!valid) { ++failures; std::cerr << message << '\n'; }
    };
    DdgiMoverCoverage coverage{};
    const float rows[3][4] = {{1,0,0,0}, {0,1,0,0}, {0,0,1,0}};
    GpuDdgiTriangle door{};
    for (auto &point : door.world) point[0] = point[1] = 0.5f;
    psx_ddgi_cover_mover(&coverage, 5, rows, &door);
    const int boundary = 5 * 128 + 31 * 2;
    expect(coverage.active && coverage.bits[boundary] == 0x80000000u && coverage.bits[boundary + 1] == 1u &&
           coverage.bits[boundary + 2] == 0x80000000u && coverage.bits[boundary + 3] == 1u,
           "a door on a cell edge affects both filter footprints in its sky projection");
    for (auto &point : door.world) point[0] = point[1] = 1.0f;
    psx_ddgi_cover_mover(&coverage, 5, rows, &door);
    expect(coverage.bits[boundary] && coverage.bits[767] == 0x80000000u && !coverage.bits[768] && !coverage.bits[0],
           "opening the door invalidates both its old and current positions within the selected map");
    expect(psx_ddgi_probe_work(work.data(), cells, 6, 0, 400, lights, 1) == 2, "only nearby even probes");
    expect(work[0] == 1 && work[2] == 2 && !work[4] && work[DDGI_WORK_CAPACITY + 1] == 2,
           "row lookups are inverse and do not include distant probes");
    expect(psx_ddgi_probe_work(work.data(), cells, 6, 1, 400, lights, 1) == 2 && !work[0] && work[3] == 1 && work[5] == 2,
           "the other half is mapped independently");
    expect(psx_ddgi_probe_work(work.data(), cells, 6, 0, 400, nullptr, 0) == 0 && !work[2], "no lamps, no rays");
    const int edge[3]{4, 0, 0};
    lights[3] = 800;
    expect(psx_ddgi_probe_near(edge, 400, lights, 1), "the floating-point boundary remains conservative");
    lights[0] = std::numeric_limits<float>::quiet_NaN();
    expect(psx_ddgi_probe_near(cells[4], 400, lights, 1), "uncertain bounds fall back to the shader");

    GpuDdgiScene before{}, after{};
    before.pose = 3; after.before = 3; after.pose = 4; before.epoch = after.epoch = 1;
    before.casters = after.casters = 40;
    for (int index = 0; index < after.casters; ++index) {
        after.caster[index].previous = index;
        after.caster[index].centre[0] = 22000.0f;
        before.caster[index].centre[0] = 22000.0f;
    }
    before.caster[37].centre[0] = -5000.0f;
    after.caster[37].centre[0] = 5000.0f;
    DdgiCasterGrid grid{};
    const float eye[3]{};
    psx_ddgi_caster_grid(&grid, &after, &before, eye);
    expect(grid.active != 0, "crowded scenes use local caster lists");
    const int middle = (-grid.origin[0] + DDGI_CASTER_GRID_X * (-grid.origin[1] - DDGI_CASTER_GRID_Y * grid.origin[2])) * 2;
    expect((grid.cells[middle + 1] & (1u << 5)) != 0, "a caster crossing the cell is kept over the full native pair");
    expect(grid.cells[middle] == 0u, "distant casters are absent");
    for (int axis = 0; axis < 3; ++axis) {
        before.caster[0].centre[axis] = after.caster[0].centre[axis] = -3000.0f;
        before.caster[1].centre[axis] = after.caster[1].centre[axis] = axis == 0 ? -4000.0f : 0.0f;
    }
    psx_ddgi_caster_grid(&grid, &after, &before, eye);
    expect(!(grid.cells[middle] & 1u), "the corner of the old box lies beyond the spherical shader reach");
    expect(grid.cells[middle] & 2u, "rounding near the 4000-unit boundary retains the caster");
    expect(grid.cells[middle + 1] & (1u << 5), "a swept caster may be close only midway between endpoints");
    after.casters = 1;
    psx_ddgi_caster_grid(&grid, &after, &before, eye);
    expect(grid.active == 0, "small scenes avoid the grid overhead");
    GpuDdgiCaster old_mask{}, new_mask{};
    old_mask.anchor[0] = new_mask.anchor[0] = 10.0f;
    old_mask.picture[0] = 2.0f; new_mask.picture[0] = 10.0f;
    psx_ddgi_picture_between(&new_mask, &old_mask, 0.5f);
    expect(new_mask.picture[0] == 10.0f, "switching mask boxes on a stationary card cannot move the new silhouette");
    old_mask.anchor[0] = 6.0f;
    psx_ddgi_picture_between(&new_mask, &old_mask, 0.5f);
    expect(new_mask.picture[0] == 8.0f && new_mask.anchor[0] == 8.0f, "the selected silhouette follows the interpolated card anchor");
    float age[2]{};
    expect(psx_ddgi_probe_half_elapsed(age, 0, 0.125f) == 0.125f, "the first half uses its elapsed time");
    expect(psx_ddgi_probe_half_elapsed(age, 1, 0.25f) == 0.375f, "the other half includes both unequal intervals");
    expect(psx_ddgi_probe_half_elapsed(age, 0, 0.125f) == 0.375f, "the next update uses the actual elapsed time since its last trace");
    return failures != 0;
}
