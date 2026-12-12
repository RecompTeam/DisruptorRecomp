#include "gpu_ddgi_partition.h"
#include "gpu_ddgi_fit.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>

namespace {

GpuDdgiTriangle face(float place, uint16_t clut) {
    GpuDdgiTriangle triangle{};
    triangle.world[0][0] = place;
    triangle.world[1][0] = place + 16.0f;
    triangle.world[2][0] = place;
    triangle.world[2][1] = 16.0f;
    triangle.uv[1][0] = triangle.uv[2][1] = 31;
    triangle.texpage = 9u;
    triangle.clut = clut;
    triangle.flags = 1u;
    return triangle;
}

} // namespace

int main() {
    int failures = 0;
    const auto expect = [&](bool good, const char *description) {
        if (!good) { ++failures; std::cerr << description << '\n'; }
    };
    DdgiStaticRoster roster{};
    if (!psx_ddgi_static_roster_begin(&roster, 5)) return 1;
    auto static_face = face(128.0f, 4u);
    auto moving = face(256.0f, 8u);
    moving.flags |= GPU_DDGI_TRI_MOVING;
    psx_ddgi_static_roster_add(&roster, 0, &static_face);
    psx_ddgi_static_roster_add(&roster, 1, &moving);
    auto drawn = face(512.0f, 1u);
    psx_ddgi_static_roster_add(&roster, 2, &drawn);
    auto duplicate = drawn;
    duplicate.clut = 2u;
    duplicate.uv[1][0] = 63u;
    std::swap(duplicate.world[0], duplicate.world[1]);
    std::swap(duplicate.uv[0], duplicate.uv[1]);
    psx_ddgi_static_roster_add(&roster, 3, &duplicate);
    auto different = face(1024.0f, 7u);
    psx_ddgi_static_roster_add(&roster, 4, &different);

    auto rotated = static_face;
    for (int corner = 0; corner < 3; ++corner) {
        std::memcpy(rotated.world[corner], static_face.world[(corner + 1) % 3], sizeof rotated.world[corner]);
        std::memcpy(rotated.uv[corner], static_face.uv[(corner + 1) % 3], sizeof rotated.uv[corner]);
    }
    expect(psx_ddgi_static_roster_find(&roster, &rotated) < 0, "a different first vertex can change rounded ray depth");
    auto retained = static_face;
    retained.clut = 51u;
    expect(psx_ddgi_static_roster_find(&roster, &retained) == 0, "exact geometry can use the current frame CLUT");
    expect(psx_ddgi_static_roster_find(&roster, &moving) < 0, "moving parts never belong to the immutable tree");
    expect(psx_ddgi_static_roster_find(&roster, &duplicate) < 0, "ambiguous static copies never replace a frame polygon");
    const float origin[3] = {516.0f, 4.0f, 30.0f}, direction[3] = {0.0f, 0.0f, -1.0f};
    expect(psx_ddgi_ray_triangle(origin, direction, &drawn, 1.0f, 31.0f) &&
           psx_ddgi_ray_triangle(origin, direction, &duplicate, 1.0f, 31.0f),
           "both materials hit the exact same ray at the same distance");
    GpuDdgiTriangle actual{};
    int ambiguous_match;
    int mapped;
    uint16_t ambiguous_rank;
    DdgiStaticOverride ambiguous_overrides[5]{};
    drawn.clut = 46u;
    expect(psx_ddgi_partition_frame(&roster, &drawn, 1, &actual, &ambiguous_match, &ambiguous_rank, ambiguous_overrides, &mapped) == 1 &&
           actual.clut == 46u && actual.uv[1][0] == 31u && ambiguous_match < 0 && !ambiguous_overrides[2].clut,
           "the depicted material stays in the frame and wins the coincident static layer before or after partition");
    auto reversed = static_face;
    std::swap(reversed.world[0], reversed.world[1]);
    std::swap(reversed.uv[0], reversed.uv[1]);
    expect(psx_ddgi_static_roster_find(&roster, &reversed) < 0, "a different winding is not equivalent to the same face");

    std::array<GpuDdgiTriangle, 4> scene{retained, moving, different, different}, dynamic{};
    scene[3].clut = 11u;
    int matches[4]{};
    uint16_t ranks[4]{};
    DdgiStaticOverride overrides[5]{};
    expect(psx_ddgi_partition_frame(&roster, scene.data(), 4, dynamic.data(), matches, ranks, overrides, &mapped) == 3,
           "only the unique matching frame face is replaced");
    expect(overrides[0].clut == 52.0f && overrides[0].rank == 1.0f && overrides[4].clut < 0.0f && mapped == 3,
           "conflicting palettes must not reactivate the stale static texels");
    expect(psx_ddgi_partition_frame(&roster, scene.data(), 4, nullptr, matches, nullptr, overrides, &mapped) == 3 &&
           overrides[0].clut == 52.0f && overrides[4].clut < 0.0f,
           "keeping the full frame tree does not change level-palette substitution");

    auto plain = face(127.0f, 0u);
    plain.flags = 0;
    const float layered_ray[3] = {131.0f, 4.0f, 30.0f};
    for (const bool textured_last : {true, false}) {
        const std::array<GpuDdgiTriangle, 2> layers = textured_last ? std::array{plain, retained} : std::array{retained, plain};
        const int count = psx_ddgi_partition_frame(&roster, layers.data(), 2, dynamic.data(), matches, ranks, overrides, &mapped);
        expect(count == 1 && overrides[0].clut == 52.0f, "one equally deep layer moved into the level tree");
        struct Hit { float depth; int rank; uint16_t clut; uint8_t flags; };
        const auto consider = [&](Hit &hit, const GpuDdgiTriangle &candidate, int rank, uint16_t clut) {
            expect(psx_ddgi_ray_triangle(layered_ray, direction, &candidate, 1.0f, 31.0f), "both layers hit the same ray");
            const float distance = (candidate.world[0][2] - layered_ray[2]) / direction[2];
            if (PSX_DDGI_NEARER(distance, rank, hit.depth, hit.rank)) hit = {distance, rank, clut, candidate.flags};
        };
        Hit full{31.0f, -1, 0u, 0u}, split{31.0f, -1, 0u, 0u};
        consider(full, layers[1], psx_ddgi_frame_rank(&layers[1], 1), layers[1].clut);
        consider(full, layers[0], psx_ddgi_frame_rank(&layers[0], 0), layers[0].clut);
        consider(split, dynamic[0], ranks[0], dynamic[0].clut);
        consider(split, static_face, static_cast<int>(overrides[0].rank), static_cast<uint16_t>(overrides[0].clut - 1.0f));
        expect(full.rank == split.rank && split.rank == 2 && full.clut == split.clut && full.flags == split.flags &&
               split.clut == (textured_last ? 51u : 0u), "tree partition cannot change the visible winner or its CLUT at equal depth");
    }
    psx_ddgi_static_roster_free(&roster);
    return failures != 0;
}
