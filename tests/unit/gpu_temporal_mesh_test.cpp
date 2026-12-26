#include "gpu_temporal_mesh.h"
#include "gpu_near_face.h"
#include "gte_pose.h"

#include <algorithm>
#include <array>
#include <barrier>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <cstring>
#include <limits>
#include <new>
#include <random>
#include <thread>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, const char *message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}

void camera_turn_stays_inside_stable_projection() {
    expect(gpu_temporal_yaw_interval_safe(250.0, 2.0, 320.0, 96.0),
           "a short turn across yaw wrap still gets in-between frames");
    expect(gpu_temporal_yaw_interval_safe(100.0, 100.0, 640.0, 96.0),
           "a stationary wide camera keeps the interpolation path");
    expect(gpu_temporal_yaw_interval_safe(0.0, 20.0, 320.0, 160.0) &&
           !gpu_temporal_yaw_interval_safe(0.0, 20.0, 320.0, 96.0),
           "a wider source frustum needs a more conservative turn limit");
    expect(!gpu_temporal_yaw_interval_safe(173.0, 203.0, 320.0, 96.0) &&
           !gpu_temporal_yaw_interval_safe(100.0, 38.0, 320.0, 96.0) &&
           !gpu_temporal_yaw_interval_safe(38.0, 102.0, 320.0, 96.0),
           "fast turns from the Io capture cannot safely reconstruct the intermediate view");
    expect(gpu_temporal_yaw_quarters_safe(250.0, 19.52, 320.0, 96.066) &&
           gpu_temporal_yaw_quarters_safe(19.52, 250.0, 320.0, 96.066),
           "the edge stays in front at both quarter phases across wrap");
    expect(!gpu_temporal_yaw_quarters_safe(173.0, 203.0, 320.0, 96.0) &&
           !gpu_temporal_yaw_quarters_safe(0.0, 64.0, 320.0, 96.0) &&
           !gpu_temporal_yaw_quarters_safe(0.0, 20.0, 320.0, 0.0) &&
           !gpu_temporal_yaw_quarters_safe(NAN, 20.0, 320.0, 96.0),
           "reject the Io turn and missing camera parameters even on quarter phases");
    GpuTemporalTriangle face{}, phase{};
    phase.x[1] = face.x[1] = 8.0f;
    phase.y[2] = face.y[2] = 8.0f;
    phase.w[1] = -0.2f;
    expect(!gpu_temporal_phase_facing(&face, &phase, 1), "reject a corner behind the phase camera");
    phase.w[1] = 0.25f;
    expect(gpu_temporal_phase_facing(&face, &phase, 1), "keep the same face when the corner advances");
    phase.y[2] = -8.0f;
    expect(!gpu_temporal_phase_facing(&face, &phase, 1), "reject a reversed face after projection");
    phase.y[2] = face.y[2];
    phase.q[1] = std::numeric_limits<float>::quiet_NaN();
    expect(!gpu_temporal_phase_facing(&face, &phase, 1), "reject a nonfinite texture coordinate");
    phase.q[1] = 0.0f;
    phase.x[0] = std::numeric_limits<float>::infinity();
    expect(!gpu_temporal_phase_facing(&face, &phase, 1), "reject a nonfinite corner before packing");

    const float near_face[] = {0, 0, 24, 8, 0, 24, 0, 8, 24};
    float projected[9];
    std::memcpy(projected, near_face, sizeof projected);
    psx_near_between(0, -16, 1, 0.5, projected + 6);
    expect(!gpu_temporal_near_phase_facing(near_face, projected, 3), "a near face turns away at half phase");
    std::memcpy(projected, near_face, sizeof projected);
    psx_near_between(0, -16, 1, 0.75, projected + 6);
    expect(gpu_temporal_near_phase_facing(near_face, projected, 3), "the near face returns before its endpoint");
    projected[7] = -8;
    projected[8] = -24;
    expect(gpu_temporal_near_phase_facing(near_face, projected, 3), "keep a clipped face with unchanged homogeneous winding");
    projected[8] = 0;
    expect(!gpu_temporal_near_phase_facing(near_face, projected, 3), "a zero homogeneous depth has no orientation");
    projected[8] = std::numeric_limits<float>::quiet_NaN();
    expect(!gpu_temporal_near_phase_facing(near_face, projected, 3), "reject a nonfinite near depth");
}

GpuTemporalTriangle first_triangle(float offset = 0.0f) {
    GpuTemporalTriangle t{};
    t.material = 1;
    t.world = 1;
    t.x[0] = offset; t.x[1] = offset + 8; t.x[2] = offset;
    t.y[0] = 0; t.y[1] = 0; t.y[2] = 8;
    t.depth[0] = 100; t.depth[1] = 200; t.depth[2] = 150;
    t.q[0] = 1; t.q[1] = 0.5f; t.q[2] = 100.0f / 150.0f;
    return t;
}

void supplemental_faces_do_not_advance_the_overlay_boundary() {
    std::array<GpuTemporalTriangle, 6> faces{};
    faces[0] = first_triangle();
    faces[1].world = 1;  // A signed ordinary near face need not have positive corner depths.
    faces[4].world = faces[5].world = 1;
    expect(gpu_temporal_last_ordinary_world(faces.data(), 4, 2, 1) == -1 &&
               gpu_temporal_last_ordinary_world(faces.data(), 4, 2, 2) == -1,
           "late supplemental world faces cannot move the HUD depth boundary");
    expect(gpu_temporal_last_ordinary_world(faces.data(), 2, 2, 0) == -1 &&
               gpu_temporal_last_ordinary_world(faces.data(), 0, 2, 0) == 1,
           "the preceding ordinary world command retains even a signed near face as its boundary");
    expect(gpu_temporal_last_ordinary_world(faces.data(), 4, 2, 0) == 5,
           "a genuinely later ordinary world face still changes the ordering boundary");
}

GpuTemporalTriangle second_triangle() {
    auto t = first_triangle();
    t.material = 2;
    t.x[0] = 0; t.x[1] = 8; t.x[2] = 8;
    t.y[0] = 8; t.y[1] = 0; t.y[2] = 8;
    t.depth[0] = 150; t.depth[1] = 200; t.depth[2] = 300;
    t.q[0] = 1; t.q[1] = 0.75f; t.q[2] = 0.5f;
    return t;
}

GpuTemporalTriangle translated(GpuTemporalTriangle t, float dx, float dy = 0) {
    for (int vertex = 0; vertex < 3; ++vertex) { t.x[vertex] += dx; t.y[vertex] += dy; }
    return t;
}

bool same_positions(const GpuTemporalTriangle &a, const GpuTemporalTriangle &b) {
    for (int vertex = 0; vertex < 3; ++vertex)
        if (a.x[vertex] != b.x[vertex] || a.y[vertex] != b.y[vertex]) return false;
    return true;
}

void expect_shared_edge(const std::array<GpuTemporalTriangle, 2> &from,
                        const std::array<GpuTemporalTriangle, 2> &current) {
    for (float alpha : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
        std::array<GpuTemporalTriangle, 2> out{};
        for (int face = 0; face < 2; ++face)
            gpu_temporal_lerp(&from[face], &current[face], alpha, &out[face]);
        expect(out[0].x[1] == out[1].x[1] && out[0].y[1] == out[1].y[1] &&
                   out[0].x[2] == out[1].x[0] && out[0].y[2] == out[1].y[0],
               "all intermediate shared-edge endpoints coincide");
        if (alpha == 1.0f)
            expect(same_positions(out[0], current[0]) && same_positions(out[1], current[1]),
                   "alpha-one geometry remains exactly current");
    }
}

void half_matched_quad() {
    const std::array<GpuTemporalTriangle, 2> current{first_triangle(), second_triangle()};
    auto previous = translated(current[0], -4);
    for (float &q : previous.q) q *= 0.9f;
    const std::array<int, 2> matches{0, -1};
    std::array<GpuTemporalTriangle, 2> from{};
    GpuTemporalMeshStats stats{};
    expect(gpu_temporal_mesh_prepare(&previous, 1, current.data(), 2, matches.data(),
                                      from.data(), &stats) == 2,
           "matched and unmatched neighboring faces retain motion");
    expect_shared_edge(from, current);
    expect(from[1].x[2] == current[1].x[2], "unseeded outer corner stays current");
    expect(from[0].q[1] == previous.q[1] && from[1].q[1] == current[1].q[1] &&
               from[0].q[1] != from[1].q[1],
           "differently normalized polygon q is never averaged across a shared vertex");
    expect(stats.seeded_vertices == 3 && stats.shared_vertices == 2 &&
               stats.propagated_vertices == 2 && stats.conflicting_vertices == 0,
           "statistics distinguish seeded groups and propagated unmatched corners");

    auto unknown = current;
    for (auto &triangle : unknown) std::fill(std::begin(triangle.depth), std::end(triangle.depth), 0.0f);
    auto unknown_previous = translated(unknown[0], -4);
    expect(gpu_temporal_mesh_prepare(&unknown_previous, 1, unknown.data(), 2, matches.data(),
                                      from.data(), &stats) == 2,
           "unknown depth uses a complete unique reversed shared edge");
    expect_shared_edge(from, unknown);
}

void depth_and_topology_guards() {
    auto a = first_triangle();
    auto previous = translated(a, -4);
    std::array<GpuTemporalTriangle, 2> current{a, a}, from{};
    current[1].material = 2;
    for (float &depth : current[1].depth) depth *= 2;
    const std::array<int, 2> matches{0, -1};
    gpu_temporal_mesh_prepare(&previous, 1, current.data(), 2, matches.data(), from.data(), nullptr);
    expect(!same_positions(from[0], current[0]) && same_positions(from[1], current[1]),
           "overlapping independent depth planes never share motion");

    current[1] = current[0];
    current[1].material = 2;
    std::fill(std::begin(current[0].depth), std::end(current[0].depth), 0.0f);
    std::fill(std::begin(current[1].depth), std::end(current[1].depth), 0.0f);
    previous = translated(current[0], -4);
    gpu_temporal_mesh_prepare(&previous, 1, current.data(), 2, matches.data(), from.data(), nullptr);
    expect(same_positions(from[1], current[1]),
           "unknown depth does not weld overlapping faces with the same winding");

    current[1] = translated(current[0], 0, -8);
    /* A single coincident projected vertex is not an unknown-depth weld. */
    gpu_temporal_mesh_prepare(&previous, 1, current.data(), 2, matches.data(), from.data(), nullptr);
    expect(same_positions(from[1], current[1]), "isolated XY equality cannot create adjacency");
}

void conflicts_and_order() {
    const std::array<GpuTemporalTriangle, 2> current{first_triangle(), second_triangle()};
    const std::array<GpuTemporalTriangle, 2> previous{
        translated(current[0], -4), translated(current[1], 4)};
    const std::array<int, 2> matches{0, 1};
    std::array<GpuTemporalTriangle, 2> from{};
    GpuTemporalMeshStats stats{};
    gpu_temporal_mesh_prepare(previous.data(), 2, current.data(), 2, matches.data(), from.data(), &stats);
    expect_shared_edge(from, current);
    expect(from[0].x[1] == current[0].x[1] && from[0].x[2] == current[0].x[2],
           "conflicting histories hold the same shared corners on both faces");
    expect(from[0].x[0] != current[0].x[0] && from[1].x[2] != current[1].x[2],
           "a conflict preserves independent neighboring motion");
    expect(stats.conflicting_vertices == 2, "conflicts count vertex groups");
    const std::array<GpuTemporalTriangle, 2> reordered_current{current[1], current[0]};
    const std::array<GpuTemporalTriangle, 2> reordered_previous{previous[1], previous[0]};
    std::array<GpuTemporalTriangle, 2> reordered_from{};
    gpu_temporal_mesh_prepare(reordered_previous.data(), 2, reordered_current.data(), 2,
                              matches.data(), reordered_from.data(), nullptr);
    expect(same_positions(from[0], reordered_from[1]) && same_positions(from[1], reordered_from[0]),
           "triangle submission order does not decide shared vertex history");
}

void invalid_and_hud() {
    const auto current = first_triangle();
    const auto previous = translated(current, -4);
    const int match = 0;
    GpuTemporalTriangle from{};
    for (float depth : {-1.0f, 65535.0f, std::numeric_limits<float>::infinity(),
                         std::numeric_limits<float>::quiet_NaN()}) {
        std::array<GpuTemporalTriangle, 2> overlap{current, current}, history{};
        for (auto &triangle : overlap)
            std::fill(std::begin(triangle.depth), std::end(triangle.depth), depth);
        overlap[1].material = 2;
        const std::array<int, 2> matches{0, -1};
        gpu_temporal_mesh_prepare(&previous, 1, overlap.data(), 2, matches.data(), history.data(), nullptr);
        expect(!same_positions(history[0], overlap[0]) && same_positions(history[1], overlap[1]),
               "invalid or saturated depth cannot create a known-depth point weld");
    }
    auto invalid = current;
    invalid.y[2] = 0;
    expect(gpu_temporal_mesh_prepare(&previous, 1, &invalid, 1, &match, &from, nullptr) == 0 &&
               same_positions(from, invalid), "degenerate geometry stays current");
    auto hud = current;
    hud.world = 0;
    expect(gpu_temporal_mesh_prepare(&previous, 1, &hud, 1, &match, &from, nullptr) == 0 &&
               same_positions(from, hud), "HUD geometry is unchanged");
    expect(gpu_temporal_mesh_prepare(nullptr, 0, &current, 1, &match, &from, nullptr) == 0 &&
               same_positions(from, current), "missing history initializes a safe current fallback");
}

void held_world_anchors() {
    const auto a = first_triangle();
    const auto previous = translated(a, -4);
    const std::array<int, 2> matches{0, -1};
    for (int kind = 0; kind < 3; ++kind) {
        std::array<GpuTemporalTriangle, 2> current{a, second_triangle()}, from{};
        if (kind < 2) {
            current[1].x[2] = 4;
            current[1].y[2] = kind == 0 ? 4.03f : 4;
        } else current[1].q[0] = 0;
        gpu_temporal_mesh_prepare(&previous, 1, current.data(), 2, matches.data(), from.data(), nullptr);
        expect(same_positions(from[1], current[1]),
               "tiny, degenerate and mixed-q world faces remain fixed anchors");
        expect(from[0].x[1] == current[0].x[1] && from[0].x[2] == current[0].x[2] &&
                   from[0].x[0] != current[0].x[0],
               "ineligible world faces hold shared groups while preserving other corner motion");
        expect_shared_edge(from, current);
    }
}

void safety_propagation() {
    const std::array<GpuTemporalTriangle, 3> current{
        first_triangle(), second_triangle(), first_triangle(100)};
    const std::array<GpuTemporalTriangle, 2> previous{
        translated(current[0], 20), translated(current[2], -4)};
    const std::array<int, 3> matches{0, -1, 1};
    std::array<GpuTemporalTriangle, 3> from{};
    GpuTemporalMeshStats stats{};
    expect(gpu_temporal_mesh_prepare(previous.data(), 2, current.data(), 3, matches.data(),
                                      from.data(), &stats) == 1,
           "unsafe local reconciliation preserves unrelated scene interpolation");
    expect(same_positions(from[0], current[0]) && same_positions(from[1], current[1]) &&
               !same_positions(from[2], current[2]),
           "winding safety pins and rechecks only incident vertex groups");
    expect(stats.held_vertices >= 3, "winding safeguards report held groups");
    auto reversed_current = current;
    std::reverse(reversed_current.begin(), reversed_current.end());
    const std::array<int, 3> reversed_matches{1, -1, 0};
    std::array<GpuTemporalTriangle, 3> reversed_from{};
    gpu_temporal_mesh_prepare(previous.data(), 2, reversed_current.data(), 3,
                              reversed_matches.data(), reversed_from.data(), nullptr);
    expect(same_positions(from[0], reversed_from[2]) && same_positions(from[1], reversed_from[1]) &&
               same_positions(from[2], reversed_from[0]),
           "cascading winding safeguards are independent of submission order");
}

void connected_and_scale() {
    std::array<GpuTemporalTriangle, 3> current{first_triangle(), second_triangle(), second_triangle()};
    current[2].x[0] = 0; current[2].y[0] = 8;
    current[2].x[1] = 8; current[2].y[1] = 8;
    current[2].x[2] = 0; current[2].y[2] = 16;
    current[2].depth[0] = 150; current[2].depth[1] = 300; current[2].depth[2] = 300;
    current[2].material = 3;
    const auto previous = translated(current[0], -2);
    const std::array<int, 3> matches{0, -1, -1};
    std::array<GpuTemporalTriangle, 3> from{};
    gpu_temporal_mesh_prepare(&previous, 1, current.data(), 3, matches.data(), from.data(), nullptr);
    expect(from[0].x[2] == from[1].x[0] && from[1].x[0] == from[2].x[0] && from[2].x[0] == -2,
           "one shared vertex history reaches every incident triangle");

    constexpr int count = GPU_TEMPORAL_MAX_TRIANGLES;
    std::vector<GpuTemporalTriangle> many_current, many_previous, many_from(count);
    std::vector<int> many_matches;
    for (int face = 0; face < count; ++face) {
        many_current.push_back(first_triangle(static_cast<float>(face) * 40));
        many_previous.push_back(translated(many_current.back(), -2));
        many_matches.push_back(face);
    }
    expect(gpu_temporal_mesh_prepare(many_previous.data(), count, many_current.data(), count,
                                      many_matches.data(), many_from.data(), nullptr) == count,
           "maximum scene capacity preserves independent smooth geometry");
}

void unknown_depth_bridge() {
    std::array<GpuTemporalTriangle, 3> current{first_triangle(), first_triangle(), second_triangle()};
    std::fill(std::begin(current[0].depth), std::end(current[0].depth), 0.0f);
    current[1].material = 2;
    current[1].x[0] = 8; current[1].y[0] = 0;
    current[1].x[1] = 0; current[1].y[1] = 0;
    current[1].x[2] = 8; current[1].y[2] = -8;
    std::fill(std::begin(current[1].depth), std::end(current[1].depth), 100.0f);
    current[2].material = 3;
    std::fill(std::begin(current[2].depth), std::end(current[2].depth), 200.0f);
    const auto previous = translated(current[1], -2);
    const std::array<int, 3> matches{-1, 0, -1};
    std::array<GpuTemporalTriangle, 3> from{};
    GpuTemporalMeshStats stats{};
    gpu_temporal_mesh_prepare(&previous, 1, current.data(), 3, matches.data(), from.data(), &stats);
    expect(same_positions(from[2], current[2]),
           "unknown-depth triangle cannot transfer history between different known-depth planes");
    expect(from[1].x[2] != current[1].x[2],
           "ambiguous depth bridge does not stop independent motion on the known face");
    expect(stats.conflicting_vertices > 0, "transitive depth ambiguity is reported");

    const std::array<GpuTemporalTriangle, 2> both_previous{
        translated(current[1], -2), translated(current[2], 2)};
    const std::array<int, 3> both_matches{-1, 0, 1};
    gpu_temporal_mesh_prepare(both_previous.data(), 2, current.data(), 3, both_matches.data(),
                              from.data(), &stats);
    expect(from[0].x[1] == from[2].x[1] && from[0].y[1] == from[2].y[1] &&
               from[0].x[2] == from[2].x[0] && from[0].y[2] == from[2].y[0],
           "rejected whole-edge weld pins both endpoints on both incident faces");
    expect(from[2].x[2] != current[2].x[2],
           "whole-edge rejection still preserves the adjacent independent corner's motion");
}

void t_junctions() {
    std::array<GpuTemporalTriangle, 3> current{};
    for (int face = 0; face < 3; ++face) {
        current[face].world = 1;
        current[face].material = static_cast<std::uint64_t>(face + 1);
        std::fill(std::begin(current[face].q), std::end(current[face].q), 1.0f);
    }
    current[0].x[0] = 0; current[0].y[0] = 0; current[0].depth[0] = 100;
    current[0].x[1] = 8; current[0].y[1] = 0; current[0].depth[1] = 300;
    current[0].x[2] = 0; current[0].y[2] = -8; current[0].depth[2] = 200;
    current[1].x[0] = 0; current[1].y[0] = 0; current[1].depth[0] = 100;
    current[1].x[1] = 4; current[1].y[1] = 4; current[1].depth[1] = 200;
    current[1].x[2] = 4; current[1].y[2] = 0; current[1].depth[2] = 150;
    current[2].x[0] = 4; current[2].y[0] = 0; current[2].depth[0] = 150;
    current[2].x[1] = 4; current[2].y[1] = 4; current[2].depth[1] = 200;
    current[2].x[2] = 8; current[2].y[2] = 0; current[2].depth[2] = 300;
    const auto previous = translated(current[0], 0, -2);
    const std::array<int, 3> matches{0, -1, -1};
    std::array<GpuTemporalTriangle, 3> from{};
    GpuTemporalMeshStats stats{};
    gpu_temporal_mesh_prepare(&previous, 1, current.data(), 3, matches.data(), from.data(), &stats);
    expect(stats.anchored_junctions == 1, "A-M/M-B plus A-B identifies a depth-confirmed T junction");
    expect(from[0].y[0] == 0 && from[0].y[1] == 0 && from[1].y[2] == 0 &&
               from[0].y[2] == -10,
           "T-junction anchors only its endpoints and midpoint, preserving other motion");
    for (float alpha : {0.25f, 0.5f, 0.75f}) {
        GpuTemporalTriangle long_edge{}, short_edge{};
        gpu_temporal_lerp(&from[0], &current[0], alpha, &long_edge);
        gpu_temporal_lerp(&from[1], &current[1], alpha, &short_edge);
        expect(short_edge.y[2] == long_edge.y[0] && long_edge.y[0] == long_edge.y[1],
               "intermediate T-junction midpoint stays on the long edge");
    }
    current[1].depth[2] = current[2].depth[0] = 400;
    gpu_temporal_mesh_prepare(&previous, 1, current.data(), 3, matches.data(), from.data(), &stats);
    expect(stats.anchored_junctions == 0 && from[0].y[0] == -2,
           "projected collinearity alone cannot anchor an unrelated depth plane");
}

struct Point {
    double x, y, z;
};

/* The previous camera as seen from the current one: a turn about the vertical
 * axis and a position in whole level units, as the game moves. */
struct View {
    double yaw;
    std::array<int, 3> step;
};
constexpr View kStep{0.03, {-6, 0, 12}};
constexpr std::array kStepFromPrevious{-kStep.step[0], -kStep.step[1], -kStep.step[2]};
constexpr View kFlick{0.40, {0, 0, 0}};
constexpr View kStride{0.20, {-40, 0, 80}};
constexpr double kGameFocal = 120.0;  /* 160 squashed to 16:9: the screen edge is 53 degrees off axis */
constexpr double kNearPlane = 50.0;

Point seen_before(const Point &p, const View &view, const std::array<int, 3> &moved) {
    const double c = std::cos(view.yaw), s = std::sin(view.yaw);
    const double x = p.x - view.step[0] - moved[0], y = p.y - view.step[1] - moved[1];
    const double z = p.z - view.step[2] - moved[2];
    return {c * x + s * z, y, -s * x + c * z};
}

GpuTemporalTriangle projected(const std::array<Point, 3> &corners, const std::array<Point, 3> &level,
                              const std::array<int, 3> &offset, std::uint64_t material,
                              double focal = 256.0) {
    GpuTemporalTriangle t{};
    t.material = material;
    t.world = 1;
    t.modelled = 1;
    for (int vertex = 0; vertex < 3; ++vertex) {
        t.x[vertex] = static_cast<float>(160.0 + focal * corners[vertex].x / corners[vertex].z);
        t.y[vertex] = static_cast<float>(120.0 + focal * corners[vertex].y / corners[vertex].z);
        t.depth[vertex] = static_cast<float>(corners[vertex].z);
        t.model[vertex][0] = static_cast<std::int16_t>(level[vertex].x - offset[0]);
        t.model[vertex][1] = static_cast<std::int16_t>(level[vertex].y - offset[1]);
        t.model[vertex][2] = static_cast<std::int16_t>(level[vertex].z - offset[2]);
    }
    return t;
}

struct Scene {
    View view;
    std::vector<GpuTemporalTriangle> previous, current;
    std::vector<int> matches;                  /* what a window matcher would have said */
    std::vector<std::array<Point, 3>> before;  /* where every current corner really was */

    double focal = 256.0;

    explicit Scene(const View &camera, double lens = 256.0) : view(camera), focal(lens) {}

    void add_face(const std::array<Point, 3> &face, std::uint64_t material,
                  const std::array<int, 3> &moved = {0, 0, 0}) {
        const std::array<Point, 3> past{seen_before(face[0], view, moved), seen_before(face[1], view, moved),
                                        seen_before(face[2], view, moved)};
        current.push_back(projected(face, face, {0, 0, 0}, material, focal));
        before.push_back(past);
        matches.push_back(-1);
        if (past[0].z < kNearPlane || past[1].z < kNearPlane || past[2].z < kNearPlane) return;
        matches.back() = static_cast<int>(previous.size());
        previous.push_back(projected(past, face, {view.step[0] + moved[0], view.step[1] + moved[1],
                                                  view.step[2] + moved[2]}, material, focal));
    }

    void add_quad(Point a, Point b, Point c, Point d, std::uint64_t material,
                  const std::array<int, 3> &moved = {0, 0, 0}) {
        add_face({a, b, c}, material, moved);
        add_face({a, c, d}, material, moved);
    }

    int faces() const { return static_cast<int>(current.size()); }

    int prepare(std::vector<GpuTemporalTriangle> &from, GpuTemporalMeshStats &stats,
                const int *fog_shift = nullptr) const {
        from.assign(current.size(), GpuTemporalTriangle{});
        return gpu_temporal_mesh_prepare_scene(previous.data(), static_cast<int>(previous.size()), current.data(),
                                               faces(), matches.data(), from.data(), &stats, nullptr, nullptr,
                                               nullptr, nullptr, nullptr, fog_shift);
    }

    /* Largest distance between where a corner is sent and where it was, over corners that were in view. */
    double worst_error(int first, int last, const std::vector<GpuTemporalTriangle> &from) const {
        double worst = 0.0;
        for (int face = first; face < last; ++face)
            for (int vertex = 0; vertex < 3; ++vertex) {
                const Point &was = before[face][vertex];
                if (!std::isfinite(from[face].x[vertex]) || !std::isfinite(from[face].y[vertex]) || !std::isfinite(from[face].w[vertex]))
                    return std::numeric_limits<double>::infinity();
                const double weight = from[face].w[vertex] != 0.0f ? from[face].w[vertex] : 1.0;
                if (was.z < kNearPlane) continue;
                const double error = std::hypot(from[face].x[vertex] / weight - (160.0 + focal * was.x / was.z),
                                                from[face].y[vertex] / weight - (120.0 + focal * was.y / was.z));
                if (!std::isfinite(error)) return std::numeric_limits<double>::infinity();
                worst = std::max(worst, error);
            }
        return worst;
    }
};

constexpr int kFloorFaces = 32;
constexpr int kWallFaces = 64;

void add_floor(Scene &scene) {
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) {
        const double x = -400.0 + 200.0 * i, z = 400.0 + 300.0 * j;
        scene.add_quad({x, 120, z}, {x + 200, 120, z}, {x + 200, 120, z + 300}, {x, 120, z + 300}, 10 + i * 4 + j);
    }
}

Scene room(const View &view, double focal = 256.0) {
    Scene scene(view, focal);
    add_floor(scene);
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) {
        const double y = -300.0 + 100.0 * i, z = 400.0 + 300.0 * j;
        scene.add_quad({420, y, z}, {420, y + 100, z}, {420, y + 100, z + 300}, {420, y, z + 300}, 100 + i * 4 + j);
    }
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) {
        const double y = -300.0 + 100.0 * i, x = -400.0 + 200.0 * j;
        scene.add_quad({x, y, 1700}, {x + 200, y, 1700}, {x + 200, y + 100, 1700}, {x, y + 100, 1700}, 200 + i * 4 + j);
    }
    return scene;
}

void stationary_camera_keeps_exact_pixels() {
    GteCameraPose first_pose{},second_pose{};
    first_pose.sequence=1;second_pose.sequence=2;
    expect(gte_pose_same_projection(&first_pose,&second_pose),"draw sequence is not part of the actual pose");
    ++second_pose.translation[1];
    expect(!gte_pose_same_projection(&first_pose,&second_pose),"different translation cannot be reused");
    second_pose=first_pose;second_pose.sequence=0;
    expect(!gte_pose_same_projection(&first_pose,&second_pose),"an absent pose cannot authorize a cached raster");
    const Scene still = room(View{0.0, {0, 0, 0}});
    std::vector<GpuTemporalTriangle> from(still.current.size());
    GpuTemporalMeshStats stats{};
    GpuTemporalCamera camera{};
    const int motion = gpu_temporal_mesh_prepare_scene(still.previous.data(), still.faces(), still.current.data(), still.faces(),
                                    still.matches.data(), from.data(), &stats, nullptr, nullptr, nullptr,
                                    &camera, nullptr, nullptr);
    expect(camera.stationary && camera.scale == 1.0, "unchanged exact model anchors prove the stationary camera");
    expect(motion == 0, "a unit homogeneous weight is not a reason to redraw the stationary world");
    for (int face = 0; face < still.faces(); ++face) {
        GpuTemporalTriangle first{}, last{};
        gpu_temporal_lerp(&from[face], &still.current[face], 0.25f, &first);
        gpu_temporal_lerp(&from[face], &still.current[face], 0.75f, &last);
        for (int vertex = 0; vertex < 3; ++vertex)
            expect(first.x[vertex] == last.x[vertex] && first.y[vertex] == last.y[vertex] &&
                       first.x[vertex] == still.current[face].x[vertex] && first.y[vertex] == still.current[face].y[vertex] &&
                       gpu_temporal_lerp_depth(&still.current[face], &first, vertex) == still.current[face].depth[vertex],
                   "stationary world corners stay at the same position and depth at every phase");
    }

    Scene moving = room(View{0.000001, {0, 0, 0}});
    from.resize(moving.current.size());
    const int turn_motion = gpu_temporal_mesh_prepare_scene_with_pose(
        moving.previous.data(), moving.faces(), moving.current.data(), moving.faces(),
        moving.matches.data(), from.data(), &stats, nullptr, nullptr, nullptr, &camera, nullptr, nullptr, 0, 1.0f, nullptr, nullptr, nullptr, nullptr);
    expect(!camera.stationary && camera.inliers > 0 && turn_motion>0,
           "a real subpixel turn is not rounded without an authoritative stationary pose");

    Scene plane(View{0.0, {0, 0, 0}});
    add_floor(plane);
    from.resize(plane.current.size());
    camera = {};
    gpu_temporal_mesh_prepare_scene(plane.previous.data(), plane.faces(), plane.current.data(), plane.faces(),
                                    plane.matches.data(), from.data(), &stats, nullptr, nullptr, nullptr,
                                    &camera, nullptr, nullptr);
    expect(!camera.stationary, "one plane does not establish the stationary projective model");

    Scene actor = room(View{0.0, {0, 0, 0}});
    actor.add_quad({-100, -50, 800}, {0, -50, 800}, {0, 50, 800}, {-100, 50, 800}, 900, {5, 0, 0});
    actor.add_quad({0, -50, 800}, {100, -50, 800}, {100, 50, 800}, {0, 50, 800}, 901, {5, 0, 0});
    from.resize(actor.current.size());
    camera = {};
    const int actor_motion = gpu_temporal_mesh_prepare_scene_with_pose(
        actor.previous.data(), static_cast<int>(actor.previous.size()), actor.current.data(), actor.faces(),
        actor.matches.data(), from.data(), &stats, nullptr, nullptr, nullptr, &camera, nullptr, nullptr, 1, 1.0f/2048.0f, nullptr, nullptr, nullptr, nullptr);
    expect(camera.stationary && actor_motion > 0, "a fixed camera does not suppress real moving geometry");
}

GpuTemporalViewPose exact_view(double yaw, uint32_t sequence) {
    GpuTemporalViewPose view{};
    view.pose.sequence = sequence;
    view.pose.rotation[0] = view.pose.rotation[4] = view.pose.rotation[8] = 4096;
    view.pose.centre_x16 = 160 * 65536;
    view.pose.centre_y16 = 120 * 65536;
    view.pose.focal = 256;
    view.pose.squash_num = view.pose.squash_den = 1;
    view.centre_x = 160; view.centre_y = 120;
    view.focal_x = view.focal_y = 256;
    view.sine = std::sin(yaw); view.cosine = std::cos(yaw);
    view.full_yaw = 1;
    return view;
}

void measured_camera_pose_can_replace_the_fit() {
    Scene scene = room(kStep);
    GpuTemporalViewPose before = exact_view(kStep.yaw, 1), now = exact_view(0.0, 2);
    GpuTemporalCamera camera{};
    GpuTemporalMeshStats stats{};
    std::vector<GpuTemporalTriangle> from(scene.current.size());
    const int shift[3] = {kStepFromPrevious[0], kStepFromPrevious[1], kStepFromPrevious[2]};
    expect(gpu_temporal_camera_from_views(&before, &now, shift, &camera), "two actual view poses give the relative projective camera");
    double numerator_x, numerator_y, weight;
    const Point sample{80, -30, 900};
    const Point expected = seen_before(sample, kStep, {0,0,0});
    expect(gpu_temporal_camera_project_h(&camera, static_cast<float>(160+256*sample.x/sample.z),
                                         static_cast<float>(120+256*sample.y/sample.z), static_cast<float>(sample.z),
                                         &numerator_x, &numerator_y, &weight) &&
           std::abs(numerator_x/weight-(160+256*expected.x/expected.z)) < 0.001 &&
           std::abs(numerator_y/weight-(120+256*expected.y/expected.z)) < 0.001 &&
           std::abs(weight*sample.z-expected.z) < 0.001,
           "the analytic camera preserves both projected endpoints and physical depth");
    camera = {};
    gpu_temporal_mesh_prepare_scene_with_pose(scene.previous.data(),static_cast<int>(scene.previous.size()),
        scene.current.data(),scene.faces(),scene.matches.data(),from.data(),&stats,nullptr,nullptr,nullptr,&camera,
        nullptr,nullptr,0,0.0f,&before,&now,nullptr, nullptr);
    expect(camera.pose_exact && stats.camera_pose == 2 && scene.worst_error(0,scene.faces(),from) < 0.01,
           "validated source-pose geometry uses the analytic camera rather than the search");
    before.centre_y += 20;
    camera = {};
    gpu_temporal_mesh_prepare_scene_with_pose(scene.previous.data(),static_cast<int>(scene.previous.size()),
        scene.current.data(),scene.faces(),scene.matches.data(),from.data(),&stats,nullptr,nullptr,nullptr,&camera,
        nullptr,nullptr,0,0.0f,&before,&now,nullptr, nullptr);
    expect(!camera.pose_exact && !camera.pose_seed && camera.inliers > 0,
           "an incompatible retained pose falls back to the ordinary camera fit");
}

void model_shape_locates_a_face_without_screen_matches() {
    constexpr int count = 24;
    const int shift[3] = {51, -7, 113};
    GpuTemporalTriangle old[count]{}, now[count]{};
    int matches[count], pairs[count], trusted[count], estimated[3]{};
    for (int face = 0; face < count; ++face) {
        now[face].world = now[face].modelled = 1;
        now[face].material = 42;
        now[face].model[0][0] = static_cast<int16_t>(face * 12);
        now[face].model[0][2] = static_cast<int16_t>(800 + face * 5);
        memcpy(now[face].model[1], now[face].model[0], sizeof now[face].model[0]);
        memcpy(now[face].model[2], now[face].model[0], sizeof now[face].model[0]);
        now[face].model[1][0] += static_cast<int16_t>(40 + face);
        now[face].model[2][1] += static_cast<int16_t>(30 + face);
        old[face] = now[face];
        for (int vertex = 0; vertex < 3; ++vertex)
            for (int axis = 0; axis < 3; ++axis)
                old[face].model[vertex][axis] += static_cast<int16_t>(shift[axis]);
        matches[face] = -1;
    }
    const int twins = gpu_temporal_mesh_pairs(old, count, now, count, matches, pairs, trusted, estimated, nullptr);
    bool exact = twins == count && !memcmp(estimated, shift, sizeof shift);
    for (int face = 0; face < count; ++face)
        exact = exact && pairs[face] == face && trusted[face] == 1;
    GpuTemporalBuffer scratch{};
    int confirmed[count];
    for (int i = 0; i < count; ++i) confirmed[i] = i < count / 2 ? i : -1;
    int seeded[3]{};
    const int total = gpu_temporal_mesh_pairs_with_storage(old, count, now, count, matches, pairs, trusted,
                                                          seeded, nullptr, &scratch, confirmed);
    expect(total == count && !memcmp(seeded, shift, sizeof shift) && pairs[count - 1] == count - 1,
           "half the faces fix the shift, but the winning pass must still claim and count every other twin");
    free(scratch.data);
    expect(exact, "unique ordered model shapes establish an exact translation even with identical materials and no screen matches");
}

void absolute_source_corners_are_unique_before_screen_search() {
    const auto identity = [](int x, int y, int z) {
        return UINT64_C(0x8000000000000000) | static_cast<uint16_t>(x) |
            (static_cast<uint64_t>(static_cast<uint16_t>(y)) << 16) |
            (static_cast<uint64_t>(static_cast<uint16_t>(z)) << 32);
    };
    GteCameraPose before_pose{}, now_pose{};
    before_pose.sequence = 1; now_pose.sequence = 2;
    before_pose.offset[0] = 1000; now_pose.offset[0] = 1100;
    const auto anchor = gte_pose_world_anchor(identity(250, -10, 500), &before_pose);
    expect(anchor && anchor == gte_pose_world_anchor(identity(150, -10, 500), &now_pose),
           "the same actual world corner survives a change of local input origin");
    now_pose.offset[0] = 2000000;
    expect(!gte_pose_world_anchor(identity(150, -10, 500), &now_pose), "an out-of-range source origin never wraps into a key");
    Scene scene = room(kStep);
    for (int face = 0; face < scene.faces(); ++face) {
        auto &old = scene.previous[face]; auto &cur = scene.current[face];
        old.world_anchor = cur.world_anchor = UINT64_C(0x8000000000000000) + static_cast<uint64_t>(face);
    }
    std::vector<int> pairs(scene.current.size(), -1);
    GpuTemporalBuffer storage{};
    const int found = gpu_temporal_world_pairs(scene.previous.data(), static_cast<int>(scene.previous.size()),
                                               scene.current.data(), scene.faces(), pairs.data(), &storage);
    expect(found == scene.faces(), "actual source keys match all distinct modelled faces before screen proximity");
    const auto duplicate = scene.current[0];
    scene.current.push_back(duplicate);
    pairs.resize(scene.current.size());
    gpu_temporal_world_pairs(scene.previous.data(), static_cast<int>(scene.previous.size()),
                              scene.current.data(), static_cast<int>(scene.current.size()), pairs.data(), &storage);
    expect(pairs[0] < 0 && pairs.back() < 0, "a repeated current source key cancels both claims");
    scene.current.pop_back();
    scene.current[0].model[1][0] += 1;
    gpu_temporal_world_pairs(scene.previous.data(), static_cast<int>(scene.previous.size()),
                              scene.current.data(), scene.faces(), pairs.data(), &storage);
    expect(pairs[0] < 0, "the same origin with different ordered model edges is not the same source face");
    free(storage.data);
}

void exact_world_pair_survives_a_different_local_origin() {
    Scene scene = room(kStep);
    const int exact = scene.faces();
    scene.add_face({{{-100, -25, 700}, {-60, -25, 700}, {-100, 15, 700}}}, 9000);
    const int exact_previous = scene.matches[exact];
    scene.add_face({{{40, -25, 700}, {80, -25, 700}, {40, 15, 700}}}, 9000);
    const int lookalike = scene.matches.back();
    scene.current.pop_back(); scene.before.pop_back(); scene.matches.pop_back();
    auto &now = scene.current[exact];
    auto &before = scene.previous[exact_previous];
    now.world_anchor = before.world_anchor = UINT64_C(0x8000000000000001);
    scene.previous[lookalike].world_anchor = UINT64_C(0x8000000000000002);
    for (int vertex = 0; vertex < 3; ++vertex) {
        now.model[vertex][0] = static_cast<int16_t>(scene.previous[lookalike].model[vertex][0] - kStepFromPrevious[0]);
        before.q[vertex] = 0.75f;
        scene.previous[lookalike].q[vertex] = 0.25f;
    }
    const int incoming = scene.faces();
    scene.add_face({{{170, -25, 700}, {210, -25, 700}, {170, 15, 700}}}, 9000);
    scene.previous.pop_back();
    scene.matches[incoming] = -1;
    scene.current[incoming].world_anchor = UINT64_C(0x8000000000000003);
    for (int vertex = 0; vertex < 3; ++vertex)
        for (int axis = 0; axis < 3; ++axis)
            scene.current[incoming].model[vertex][axis] = static_cast<int16_t>(
                scene.previous[exact_previous].model[vertex][axis] - kStepFromPrevious[axis]);
    std::vector<int> source(scene.faces(), -1);
    GpuTemporalBuffer storage{};
    expect(gpu_temporal_world_pairs(scene.previous.data(), static_cast<int>(scene.previous.size()),
               scene.current.data(), scene.faces(), source.data(), &storage) == 1 && source[exact] == exact_previous &&
               source[incoming] < 0, "the distinct world anchors identify the actual old face");
    std::vector<int> pairs(scene.faces()), trusted(scene.faces());
    int shift[3]{};
    gpu_temporal_mesh_pairs_with_storage(scene.previous.data(), static_cast<int>(scene.previous.size()),
        scene.current.data(), scene.faces(), scene.matches.data(), pairs.data(), trusted.data(), shift, nullptr,
        &storage, source.data());
    expect(pairs[exact] == exact_previous && trusted[exact] == 1 && pairs[incoming] != exact_previous,
           "an incoming lookalike cannot claim an already reserved exact previous face");
    free(storage.data);
    std::vector<GpuTemporalTriangle> from(scene.current.size());
    GpuTemporalMeshStats stats{};
    GpuTemporalCamera camera{};
    gpu_temporal_mesh_prepare_scene_with_pose(scene.previous.data(), static_cast<int>(scene.previous.size()),
        scene.current.data(), scene.faces(), scene.matches.data(), from.data(), &stats, nullptr, nullptr, nullptr,
        &camera, nullptr, nullptr, 0, 0.0f, nullptr, nullptr, source.data(), nullptr);
    expect(stats.camera_inliers >= GPU_TEMPORAL_CAMERA_MIN_INLIERS && from[exact].q[0] == 0.75f &&
               scene.worst_error(exact, exact + 1, from) < 0.02 && from[incoming].q[0] != 0.75f,
           "the complete matcher preserves the exact world face and its own prior attributes");
    GpuTemporalCachedIndex prev_cache{}, curr_cache{};
    const int previous_count = static_cast<int>(scene.previous.size());
    const unsigned buckets = gpu_temporal_match_buckets(previous_count, scene.faces());
    const GpuTemporalMeshIndices indices = {
        gpu_temporal_scene_index(&prev_cache, scene.previous.data(), previous_count, buckets),
        gpu_temporal_scene_index(&curr_cache, scene.current.data(), scene.faces(), buckets)};
    std::vector<GpuTemporalTriangle> indexed(from.size());
    GpuTemporalCamera indexed_camera{};
    gpu_temporal_mesh_prepare_scene_with_pose(scene.previous.data(), previous_count, scene.current.data(), scene.faces(),
        scene.matches.data(), indexed.data(), &stats, nullptr, nullptr, nullptr, &indexed_camera, nullptr, nullptr,
        0, 0.0f, nullptr, nullptr, source.data(), &indices);
    bool identical = true;
    for (size_t face = 0; face < from.size(); ++face) {
        const auto &a = from[face], &b = indexed[face];
        for (int vertex = 0; vertex < 3; ++vertex)
            identical &= a.x[vertex] == b.x[vertex] && a.y[vertex] == b.y[vertex] && a.w[vertex] == b.w[vertex] &&
                         a.depth[vertex] == b.depth[vertex] && a.q[vertex] == b.q[vertex];
    }
    expect(camera.inliers == indexed_camera.inliers && identical,
           "reusing the scene indices preserves every projected face and the same camera consensus");
    free(prev_cache.storage.data);
    free(curr_cache.storage.data);
}

void twins_move_the_static_world() {
    Scene scene = room(kStep);
    std::fill(scene.matches.begin(), scene.matches.end(), -1);
    std::vector<GpuTemporalTriangle> from;
    GpuTemporalMeshStats stats{};
    expect(scene.prepare(from, stats) == scene.faces(), "every static face moves without one windowed match");
    expect(stats.twin_faces == scene.faces(), "every face finds its twin by the camera's step");
    expect(scene.worst_error(0, scene.faces(), from) < 0.02,
           "the camera puts every corner where the previous frame had it");
    expect(stats.camera_inliers >= GPU_TEMPORAL_CAMERA_MIN_INLIERS && stats.reprojected_vertices > 0 &&
               stats.held_vertices == 0 && stats.anchored_junctions == 0,
           "a fitted camera leaves nothing pinned");

    Scene blind = room(kStep);
    for (auto *list : {&blind.previous, &blind.current})
        for (GpuTemporalTriangle &face : *list) face.modelled = 0;
    for (int face = 7; face < blind.faces(); ++face) blind.matches[face] = -1;
    blind.prepare(from, stats);
    expect(stats.twin_faces == 0 && stats.camera_inliers == 0 && stats.reprojected_vertices == 0,
           "without model coordinates too few matches must not fit a camera");

    Scene flat(kStep);
    add_floor(flat);
    flat.prepare(from, stats);
    expect(flat.faces() == kFloorFaces && stats.camera_inliers == 0 && stats.reprojected_vertices == 0,
           "one visible plane cannot determine a camera");
}

void twins_keep_fading_world_faces() {
    const auto fade = [](Scene &scene) {
        std::fill(scene.matches.begin(), scene.matches.end(), -1);
        for (auto &face : scene.previous) face.model_material = face.material;
        for (auto &face : scene.current) {
            face.model_material = face.material;
            face.material ^= UINT64_C(1) << 40;
        }
    };
    Scene scene = room(kStep);
    fade(scene);
    std::vector<GpuTemporalTriangle> from;
    GpuTemporalMeshStats stats{};
    expect(scene.prepare(from, stats, kStepFromPrevious.data()) == scene.faces() &&
               scene.worst_error(0, scene.faces(), from) < 0.02,
           "the actual camera shift identifies the same model faces through changes in fog");
    expect(scene.prepare(from, stats) == 0, "a scene without the recorded camera shift cannot use fog pairs");

    Scene cached = scene;
    for (auto &face : cached.previous) face.model_shape = gpu_temporal_twin_shape(&face);
    for (auto &face : cached.current) face.model_shape = gpu_temporal_twin_shape(&face);
    expect(cached.prepare(from, stats, kStepFromPrevious.data()) == cached.faces() &&
               cached.worst_error(0, cached.faces(), from) < 0.02,
           "cached keys include the fog palette and cannot replace the model key");

    Scene copied = scene;
    for (auto &face : copied.current) for (auto &corner : face.model) corner[0] += 64;
    expect(copied.prepare(from, stats, kStepFromPrevious.data()) == 0 && stats.twin_faces == 0,
           "a translated copy of the same mesh cannot vote for a different camera shift");

    Scene flat(kStep);
    add_floor(flat);
    fade(flat);
    expect(flat.prepare(from, stats, kStepFromPrevious.data()) == 0 && stats.camera_inliers == 0 &&
               stats.twin_faces >= GPU_TEMPORAL_TWIN_MINIMUM &&
               std::equal(from.begin(), from.end(), flat.current.begin(), same_positions),
           "model twins in a single plane are held when their camera projection cannot be verified");

    for (auto &corner : scene.current[0].model) corner[0] += 64;
    std::vector<int> pairs(scene.faces()), trusted(scene.faces());
    std::array<int, 3> shift{};
    const int twins = gpu_temporal_mesh_pairs(scene.previous.data(), static_cast<int>(scene.previous.size()),
                                             scene.current.data(), scene.faces(), scene.matches.data(),
                                             pairs.data(), trusted.data(), shift.data(), kStepFromPrevious.data());
    expect(twins == scene.faces() - 1 && pairs[0] == -1,
           "a new nearby face cannot borrow the old face's motion while the scene's fog changes");
}

void full_twins_keep_priority_over_fog() {
    Scene scene(kStep);
    for (int tile = 0; tile < 8; ++tile) {
        const double x = -250 + tile * 64, z = 900 + tile * 21;
        scene.add_quad({x, 40, z}, {x + 60, 40, z}, {x + 60, 100, z}, {x, 100, z}, 400 + tile);
    }
    const int static_faces = scene.faces();
    for (int tile = 0; tile < 12; ++tile) {
        const double x = -300 + tile * 50, z = 800 + tile * 31;
        scene.add_quad({x, -80, z}, {x + 45, -80, z}, {x + 45, -20, z}, {x, -20, z}, 600 + tile, {16, 0, 0});
    }
    for (int index = static_faces; index < scene.faces(); ++index) {
        scene.previous[index].model_material = scene.previous[index].material;
        scene.current[index].model_material = scene.current[index].material;
        if (index >= static_faces + 8) {
            scene.current[index].material ^= UINT64_C(1) << 40;
            scene.matches[index] = -1;
        }
    }
    std::vector<int> pairs(scene.faces()), trusted(scene.faces());
    std::array<int, 3> shift{};
    gpu_temporal_mesh_pairs(scene.previous.data(), static_cast<int>(scene.previous.size()),
                            scene.current.data(), scene.faces(), scene.matches.data(),
                            pairs.data(), trusted.data(), shift.data(), kStepFromPrevious.data());
    bool static_kept = true;
    for (int index = 0; index < static_faces; ++index) static_kept &= pairs[index] == index && trusted[index] == 1;
    for (int axis = 0; axis < 3; ++axis)
        static_kept &= shift[axis] == scene.previous[0].model[0][axis] - scene.current[0].model[0][axis];
    expect(static_kept, "the moving object's extra fog pairs cannot choose the static world shift");

    Scene duplicate = room(kStep);
    duplicate.previous[0].model_material = duplicate.previous[0].material;
    duplicate.current[0].model_material = duplicate.current[0].material;
    auto extra = duplicate.current[0];
    extra.material ^= UINT64_C(1) << 40;
    duplicate.current.push_back(extra);
    duplicate.matches.push_back(-1);
    pairs.assign(duplicate.faces(), -1);
    trusted.assign(duplicate.faces(), 0);
    shift = {};
    gpu_temporal_mesh_pairs(duplicate.previous.data(), static_cast<int>(duplicate.previous.size()),
                            duplicate.current.data(), duplicate.faces(), duplicate.matches.data(),
                            pairs.data(), trusted.data(), shift.data(), kStepFromPrevious.data());
    expect(pairs[0] == 0 && trusted[0] == 1 && pairs.back() < 0,
           "a new faded duplicate cannot steal a unique full-key pair");
}

void look_alikes_and_moving_objects() {
    Scene scene = room(kStep);
    const int object = scene.faces();
    scene.add_quad({-100, -50, 800}, {0, -50, 800}, {0, 50, 800}, {-100, 50, 800}, 900, {5, 0, 0});
    scene.add_quad({0, -50, 800}, {100, -50, 800}, {100, 50, 800}, {0, 50, 800}, 901, {5, 0, 0});
    /* Two neighbouring far-wall faces share a texture, and the matcher took one for the other. */
    const int right = kWallFaces + 2, wrong = kWallFaces;
    scene.current[right].material = scene.previous[right].material = scene.current[wrong].material;
    scene.matches[right] = wrong;
    std::vector<GpuTemporalTriangle> from;
    GpuTemporalMeshStats stats{};
    scene.prepare(from, stats);
    expect(scene.worst_error(object, scene.faces(), from) < 0.02,
           "an object that moved against the camera keeps its own motion");
    expect(stats.seeded_vertices == 6 && stats.twin_faces == object,
           "the object is the only voted geometry and the world is all twins");
    expect(scene.worst_error(0, object, from) < 0.02,
           "a face matched to a look-alike follows the camera instead");

    Scene far(kStep);
    far.add_quad({-100, -50, 800}, {0, -50, 800}, {0, 50, 800}, {-100, 50, 800}, 900, {512, 0, 0});
    far.add_quad({0, -50, 800}, {100, -50, 800}, {100, 50, 800}, {0, 50, 800}, 901, {512, 0, 0});
    const int tiles = far.faces();
    Scene around = room(kStep);
    far.previous.insert(far.previous.end(), around.previous.begin(), around.previous.end());
    far.current.insert(far.current.end(), around.current.begin(), around.current.end());
    far.before.insert(far.before.end(), around.before.begin(), around.before.end());
    for (int match : around.matches) far.matches.push_back(match + tiles);
    far.prepare(from, stats);
    expect(stats.seeded_vertices == 0, "a tile's width away is another tile, not a moving object");

    /* A door's leaf: its corner that meets the frame's goes where the camera sends the frame's. */
    Scene door = room(kStep);
    const int frame = door.faces();
    door.add_quad({-300, -50, 800}, {-100, -50, 800}, {-100, 50, 800}, {-300, 50, 800}, 903);
    const int leaf = door.faces();
    door.add_quad({-100, -50, 800}, {0, -50, 800}, {0, 50, 800}, {-100, 50, 800}, 900, {5, 0, 0});
    door.add_quad({0, -50, 800}, {100, -50, 800}, {100, 50, 800}, {0, 50, 800}, 901, {5, 0, 0});
    door.prepare(from, stats);
    expect(stats.seeded_vertices == 6 && from[leaf].x[0] == from[frame].x[1] && from[leaf].y[0] == from[frame].y[1] &&
               std::abs(from[leaf].x[0] / (from[leaf].w[0] != 0.0f ? from[leaf].w[0] : 1.0f) -
                        (160.0 + 256.0 * door.before[frame][1].x / door.before[frame][1].z)) < 0.02,
           "a moving object's corner that meets the world's is not welded to it");

    /* A lift's floor keeps its place while the world goes by, in and past an object's reach, with and without the matcher's pairs. */
    for (const bool matched : {true, false})
        for (const int rise : {8, 16, 24, 64, -8, -64}) {
            Scene lift = room(View{0.0, {0, rise, 0}});
            /* A wall of the shaft whose lower corners meet the floor's in this frame. */
            lift.add_quad({-100, 100, 500}, {-100, -100, 500}, {-100, -100, 300}, {-100, 100, 300}, 902);
            const int floor = lift.faces();
            lift.add_quad({-100, 100, 300}, {0, 100, 300}, {0, 100, 500}, {-100, 100, 500}, 900, {0, -rise, 0});
            lift.add_quad({0, 100, 300}, {100, 100, 300}, {100, 100, 500}, {0, 100, 500}, 901, {0, -rise, 0});
            if (!matched) std::fill(lift.matches.begin() + floor, lift.matches.end(), -1);
            lift.prepare(from, stats);
            expect(lift.worst_error(floor, lift.faces(), from) < 0.02, "a floor that rides with the camera goes by with the world");
            expect(stats.seeded_vertices == 6 && stats.twin_faces == floor && lift.worst_error(0, floor, from) < 0.02,
                   "the floor is the only voted geometry and the world keeps the camera's step");
        }

    for (const View view : {View{0.0, {-26, 56, 4}}, View{0.0, {26, 56, 4}}, View{0.0, {0, 72, 0}}}) {
        Scene lift = room(view);
        const int floor = lift.faces();
        lift.add_quad({-100, 100, 300}, {0, 100, 300}, {0, 100, 500}, {-100, 100, 500}, 900, {0, -64, 0});
        lift.add_quad({0, 100, 300}, {100, 100, 300}, {100, 100, 500}, {0, 100, 500}, 901, {0, -64, 0});
        lift.prepare(from, stats);
        expect(stats.seeded_vertices == 6 && lift.worst_error(floor, lift.faces(), from) < 0.02,
               "walking and bobbing on a lift keep the previous floor instead of a camera-projected copy");
    }

    Scene rail = room(View{0.0, {26, 56, 4}});
    const int rail_first = rail.faces();
    const Point shared{-100, 100, 300}, other{0, 100, 300};
    rail.add_quad(shared, other, {0, 100, 500}, {-100, 100, 500}, 900, {0, -64, 0});
    rail.add_quad(other, {100, 100, 300}, {100, 100, 500}, {0, 100, 500}, 901, {0, -64, 0});
    const int collapsed = rail.faces();
    rail.add_face({shared, other, shared}, 902, {0, -64, 0});
    rail.prepare(from, stats);
    expect(rail.worst_error(rail_first, collapsed, from) < 0.02 && gpu_temporal_area(&from[collapsed]) == 0.0,
           "a collapsed edge of a matched lift moves with the railing and stays collapsed");
    rail.previous[rail.matches[rail_first + 1]].y[0] += 0.5f;
    rail.prepare(from, stats);
    expect(from[rail_first].y[0] == rail.current[rail_first].y[0] && from[rail_first].w[0] == 0.0f,
           "a conflicting lift corner holds its position instead of taking the shaft's motion");

    Scene grazing = room(View{0.0, {26, 56, 4}});
    const int rail_top = grazing.faces();
    grazing.add_quad({-100, 4, 300}, {0, 4, 300}, {0, 4, 500}, {-100, 4, 500}, 900, {0, -64, 0});
    grazing.add_quad({0, 4, 300}, {100, 4, 300}, {100, 4, 500}, {0, 4, 500}, 901, {0, -64, 0});
    grazing.prepare(from, stats);
    expect(std::abs(gpu_temporal_area(&grazing.previous[grazing.matches[rail_top]])) >
               2.0 * std::abs(gpu_temporal_area(&grazing.current[rail_top])) &&
           grazing.worst_error(rail_top, grazing.faces(), from) < 0.02,
           "an exact lift match survives a perspective change in the projected area of its top face");

    Scene partial = room(View{0.0, {26, 56, 4}});
    const int partial_top = partial.faces();
    const Point top_corner{-100, 4, 300};
    partial.add_face({top_corner, {0, 4, 300}, {0, 4, 500}}, 900, {0, -64, 0});
    partial.add_quad(top_corner, {-100, 80, 300}, {-180, 80, 300}, {-180, 4, 300}, 901, {0, -64, 0});
    partial.add_quad({100, 4, 300}, {150, 4, 300}, {150, 4, 500}, {100, 4, 500}, 902, {0, -64, 0});
    const auto &current_top = partial.current[partial_top];
    auto &previous_top = partial.previous[partial.matches[partial_top]];
    constexpr float diagonal = static_cast<float>(0.8 * GPU_TEMPORAL_MESH_VOTE_EPSILON);
    previous_top.x[0] = current_top.x[0] + diagonal;
    previous_top.y[0] = current_top.y[0] + diagonal;
    partial.prepare(from, stats);
    expect(from[partial_top].x[1] == current_top.x[1] && from[partial_top].y[1] == current_top.y[1] &&
           from[partial_top].w[1] == 0.0f,
           "a held lift corner outside the vote radius cannot exempt a partial pose from the area-ratio guard");

    for (const bool decoy_first : {false, true}) {
        Scene moving = room(View{0.0, {26, 56, -4}});
        const int object = moving.faces();
        moving.add_quad({-100, -50, 800}, {0, -50, 800}, {0, 50, 800}, {-100, 50, 800}, 900, {0, -16, 0});
        moving.add_quad({0, -50, 800}, {100, -50, 800}, {100, 50, 800}, {0, 50, 800}, 901, {0, -16, 0});
        const auto expected = moving.matches;
        for (int face = object; face < moving.faces(); ++face) {
            auto decoy = moving.previous[static_cast<std::size_t>(expected[face])];
            for (int corner = 0; corner < 3; ++corner) {
                decoy.model[corner][1] += 48;
                decoy.y[corner] += static_cast<float>(moving.focal * 48 / decoy.depth[corner]);
            }
            if ((face - object < 2) == decoy_first) moving.matches[face] = static_cast<int>(moving.previous.size());
            moving.previous.push_back(decoy);
        }
        std::vector<int> pairs(moving.current.size()), trusted(moving.current.size());
        std::array<int, 3> shift{};
        gpu_temporal_mesh_pairs(moving.previous.data(), static_cast<int>(moving.previous.size()), moving.current.data(),
                                moving.faces(), moving.matches.data(), pairs.data(), trusted.data(), shift.data(), nullptr);
        for (int face = object; face < moving.faces(); ++face)
            expect(pairs[face] == expected[face] && trusted[face] == 2,
                   "an in-range object match takes priority over a lift candidate in either proposal order");
    }

    /* Tiles a tile away along the one axis the camera moves on are not riders. */
    for (const int axis : {0, 1}) {
        std::array<int, 3> along{0, 0, 0}, away{0, 0, 0};
        along[axis] = 64;
        away[axis] = 512;
        Scene shaft = room(View{0.0, along});
        shaft.add_quad({-100, -50, 800}, {0, -50, 800}, {0, 50, 800}, {-100, 50, 800}, 900, away);
        shaft.add_quad({0, -50, 800}, {100, -50, 800}, {100, 50, 800}, {0, 50, 800}, 901, away);
        shaft.prepare(from, stats);
        expect(stats.seeded_vertices == 0, "a tile away along the camera's own axis is taken for a rider");
    }

    /* The world goes by a tile's height a frame, and the lowest tile's own past was out of view. */
    const View climb{0.0, {0, 100, 0}};
    Scene stack = room(climb);
    const int first_tile = stack.faces();
    for (int row = 0; row < 5; ++row) {
        const double y = -300.0 + 100.0 * row;
        stack.add_quad({-420, y, 400}, {-420, y + 100, 400}, {-420, y + 100, 700}, {-420, y, 700}, 900);
    }
    stack.previous.erase(stack.previous.begin() + first_tile, stack.previous.begin() + first_tile + 2);
    std::fill(stack.matches.begin(), stack.matches.end(), -1);
    stack.prepare(from, stats);
    expect(stats.seeded_vertices == 0 && stats.twin_faces == stack.faces() - 2,
           "a tile that came into view where its neighbour stood is taken for a rider");
}

void near_faces_carry_shared_corners() {
    {
        std::array<GpuTemporalTriangle, 2> current{first_triangle(), second_triangle()}, from{};
        const auto previous = translated(current[0], -4.0f);
        const std::array<int, 2> matches{0, -1};
        std::fill(std::begin(current[1].q), std::end(current[1].q), -1.0f);
        gpu_temporal_mesh_prepare(&previous, 1, current.data(), 2, matches.data(), from.data(), nullptr);
        expect(from[1].near_shared == 0 && from[0].x[1] == current[0].x[1] &&
            from[0].x[2] == current[0].x[2], "without a fitted camera the signed-w face and its shared corners stay held");
    }
    Scene scene = room(kStep);
    const int ordinary = scene.faces();
    const Point a{-90, -60, 740}, b{90, -60, 740}, c{90, 20, 700}, d{-90, 20, 700};
    scene.add_face({a, b, c}, 901);
    scene.add_face({a, c, d}, 902);
    const int near = scene.faces();
    scene.add_face({c, b, Point{160, 10, 64}}, 903);
    scene.current[near].modelled = 0;
    std::fill(std::begin(scene.current[near].q), std::end(scene.current[near].q), -1.0f);
    const int old_near = scene.matches[near];
    if (old_near >= 0) {
        scene.previous[old_near].modelled = 0;
        std::fill(std::begin(scene.previous[old_near].q), std::end(scene.previous[old_near].q), -1.0f);
    }
    const int old_first = scene.matches[ordinary], old_second = scene.matches[ordinary + 1];
    std::fill(scene.matches.begin(), scene.matches.end(), -1);
    for (int dynamic = 0; dynamic < 2; ++dynamic) {
        if (dynamic) {
            scene.previous[old_first].x[2] += 6.0f;
            scene.previous[old_second].x[1] += 6.0f;
        }
        std::vector<GpuTemporalTriangle> from;
        GpuTemporalMeshStats stats{};
        scene.prepare(from, stats);
        expect(stats.camera_inliers >= GPU_TEMPORAL_CAMERA_MIN_INLIERS, "the rest of the room proves camera motion");
        expect(from[ordinary].w[2] == from[ordinary + 1].w[1] &&
            from[ordinary].x[2] == from[ordinary + 1].x[1] &&
            from[ordinary].y[2] == from[ordinary + 1].y[1], "both ordinary faces have one shared corner path");
        double nx = 0, ny = 0, weight = 0;
        expect(gpu_temporal_near_share(&from[near], 0, &nx, &ny, &weight) &&
            !gpu_temporal_near_share(&from[near], 2, &nx, &ny, &weight),
            "only corners shared with ordinary geometry borrow the mesh path");
        const float previous_x = from[ordinary].w[2] == 0.0f ? from[ordinary].x[2] : from[ordinary].x[2] / from[ordinary].w[2];
        expect(std::abs(previous_x - scene.previous[old_first].x[2]) < 0.05,
            "a consistent dynamic vote is preserved as well as the fitted camera motion");
        for (float alpha : {0.25f, 0.5f, 0.75f}) {
            GpuTemporalTriangle out{};
            gpu_temporal_lerp(&from[ordinary], &scene.current[ordinary], alpha, &out);
            float place[3] = {scene.current[near].x[0], scene.current[near].y[0], scene.current[near].depth[0]};
            psx_near_between(nx, ny, weight, alpha, place);
            expect(std::abs(place[0] - out.x[2]) < 0.0001f && std::abs(place[1] - out.y[2]) < 0.0001f &&
                std::abs(place[2] - gpu_temporal_lerp_depth(&scene.current[ordinary], &out, 2)) < 0.0001f,
                "signed-w and ordinary interpolation agree at their shared point");
        }
    }
}

void fast_turn_keeps_lines_straight() {
    Scene scene = room(kFlick);
    /* A long floor edge with a corner of the next face in its middle, and a face that was behind the viewer. */
    const int junction = scene.faces();
    scene.add_face({Point{-300, 120, 500}, Point{300, 120, 500}, Point{0, 120, 900}}, 950);
    scene.add_face({Point{0, 120, 500}, Point{-150, 120, 300}, Point{150, 120, 300}}, 951);
    const int behind = scene.faces();
    scene.add_face({Point{2000, -100, 400}, Point{2200, -100, 400}, Point{2000, 100, 400}}, 952);
    std::fill(scene.matches.begin(), scene.matches.end(), -1);
    std::vector<GpuTemporalTriangle> from;
    GpuTemporalMeshStats stats{};
    scene.prepare(from, stats);
    expect(stats.camera_inliers >= GPU_TEMPORAL_CAMERA_MIN_INLIERS && stats.held_vertices == 0,
           "a 23 degree turn in one frame still finds the camera and pins nothing");
    expect(scene.worst_error(0, scene.faces(), from) < 0.05,
           "corners that were in view start where they were, however far that is");
    for (float alpha : {0.25f, 0.5f, 0.75f}) {
        GpuTemporalTriangle edge{}, corner{};
        gpu_temporal_lerp(&from[junction], &scene.current[junction], alpha, &edge);
        gpu_temporal_lerp(&from[junction + 1], &scene.current[junction + 1], alpha, &corner);
        const double dx = edge.x[1] - edge.x[0], dy = edge.y[1] - edge.y[0];
        const double off = ((corner.x[0] - edge.x[0]) * dy - (corner.y[0] - edge.y[0]) * dx) / std::hypot(dx, dy);
        expect(std::fabs(off) < 0.01, "a corner on a long edge stays on it at every step of a fast turn");
    }
    GpuTemporalTriangle early{}, late{};
    gpu_temporal_lerp(&from[behind], &scene.current[behind], 0.1f, &early);
    gpu_temporal_lerp(&from[behind], &scene.current[behind], 0.97f, &late);
    expect(!gpu_temporal_mesh_facing(&scene.current[behind], &early) &&
               gpu_temporal_mesh_facing(&scene.current[behind], &late),
           "a face that was behind the viewer is drawn only once it has come round");
}

/* The game stops submitting the second half of a quad: the half it kept must not come apart from it. */
struct Departure {
    Scene scene;
    std::vector<GpuTemporalTriangle> from, start, to;
    std::vector<int> departed;
    GpuTemporalMeshStats stats{};
    GpuTemporalCamera camera{};
    std::array<Point, 3> gone{};
    int kept = 0, left = 0;

    /* `depth` replaces the depths the dropped face had in the previous frame, where it is not negative. */
    explicit Departure(const View &view, double focal = 256.0, std::array<float, 3> depth = {-1.0f, -1.0f, -1.0f},
                       GpuTemporalMeshWorkspace *workspace = nullptr)
        : scene(room(view, focal)) {
        kept = scene.faces();
        gone = {Point{-100, -50, 800}, Point{100, 50, 800}, Point{-100, 50, 800}};
        scene.add_face({Point{-100, -50, 800}, Point{100, -50, 800}, Point{100, 50, 800}}, 900);
        scene.add_face(gone, 901);
        left = static_cast<int>(scene.previous.size()) - 1;
        for (int vertex = 0; vertex < 3; ++vertex)
            if (depth[vertex] >= 0.0f) scene.previous[left].depth[vertex] = depth[vertex];
        scene.current.pop_back();
        scene.matches.pop_back();
        scene.before.pop_back();
        std::fill(scene.matches.begin(), scene.matches.end(), -1);
        const int before = static_cast<int>(scene.previous.size());
        from.assign(scene.current.size(), GpuTemporalTriangle{});
        start.assign(before, GpuTemporalTriangle{});
        to.assign(before, GpuTemporalTriangle{});
        departed.assign(before, 0);
        gpu_temporal_mesh_prepare_scene(scene.previous.data(), before, scene.current.data(), scene.faces(),
                                        scene.matches.data(), from.data(), &stats, start.data(), to.data(),
                                        departed.data(), &camera, workspace, nullptr);
    }
};

void a_smaller_scene_only_clears_active_node_fields() {
    GpuTemporalMeshWorkspace workspace{};
    GpuTemporalMeshNodes nodes{};
    constexpr int max_corners = GPU_TEMPORAL_MAX_TRIANGLES * 3;
    expect(!gpu_temporal_mesh_reserve_nodes(&workspace.nodes, &nodes, max_corners + 1),
           "a mesh beyond the corner limit must be rejected");
    if (!gpu_temporal_mesh_reserve_nodes(&workspace.nodes, &nodes, max_corners)) {
        expect(false, "the largest supported mesh must fit");
        return;
    }
    constexpr size_t bytes_per_corner = 107;
    expect(workspace.nodes.capacity == max_corners * bytes_per_corner &&
               nodes.near_anchor + max_corners == reinterpret_cast<uint8_t*>(nodes.dx) + nodes.clear_bytes,
           "the cleared range must end at the last corner flag");
    std::memset(workspace.nodes.data, 0xa5, workspace.nodes.capacity);
    const auto current = first_triangle();
    const int unmatched = -1;
    GpuTemporalTriangle from{};
    gpu_temporal_mesh_prepare_scene(&current, 1, &current, 1, &unmatched, &from, nullptr,
                                    nullptr, nullptr, nullptr, nullptr, &workspace, nullptr);
    const auto *data = static_cast<const uint8_t*>(workspace.nodes.data);
    const auto untouched = [](uint8_t byte) { return byte == 0xa5; };
    expect(std::all_of(data, data + 3 * 7 * sizeof(double), untouched) &&
               std::all_of(data + 3 * bytes_per_corner, data + workspace.nodes.capacity, untouched) &&
               data[3 * bytes_per_corner - 1] == 0 && same_positions(current, from),
           "an unmatched triangle leaves vote bounds, projection and spare capacity untouched");
    gpu_temporal_mesh_workspace_release(&workspace);
}

void scratch_reuse_keeps_each_scenes_geometry() {
    GpuTemporalMeshWorkspace workspace{};
    const Departure first(kStride, 256.0, {-1.0f, -1.0f, -1.0f}, &workspace);
    const size_t camera_capacity = workspace.camera_samples.capacity;
    if (workspace.nodes.data) std::memset(workspace.nodes.data, 0xa5, workspace.nodes.capacity);
    const Departure reused(kStep, 256.0, {-1.0f, -1.0f, -1.0f}, &workspace), fresh(kStep);
    const auto same = [](const std::vector<GpuTemporalTriangle>& left, const std::vector<GpuTemporalTriangle>& right) {
        if (left.size() != right.size()) return false;
        for (size_t index = 0; index < left.size(); ++index) {
            for (int vertex = 0; vertex < 3; ++vertex) {
                const auto& a = left[index]; const auto& b = right[index];
                if (a.x[vertex] != b.x[vertex] || a.y[vertex] != b.y[vertex] || a.w[vertex] != b.w[vertex] ||
                    a.q[vertex] != b.q[vertex] || a.depth[vertex] != b.depth[vertex]) return false;
            }
        }
        return true;
    };
    expect(camera_capacity > 0 && workspace.camera_samples.capacity >= camera_capacity &&
               reused.departed == fresh.departed && same(reused.from, fresh.from) && same(reused.start, fresh.start) &&
               same(reused.to, fresh.to),
           "a reused camera, index and corner workspace rebuilds the new scene rather than keeping stale geometry");
    gpu_temporal_mesh_workspace_release(&workspace);
    expect(!workspace.nodes.data && !workspace.camera_samples.data && !workspace.face_tables[0].data && !workspace.corner_table.data,
           "a released workspace drops its scratch pointers");
}

void parallel_departures_match_serial_projection() {
    Scene scene = room(kStride);
    for (int i = 0; i < 2200; ++i) {
        const double x = i % 55 * 10 - 270, y = i / 55 * 8 - 160, z = 600 + (i % 7) * 80;
        scene.add_face({Point{x,y,z}, Point{x+8,y,z}, Point{x,y+6,z}}, 10000 + i);
    }
    const int previous = static_cast<int>(scene.previous.size());
    scene.current.resize(scene.current.size() - 128);
    scene.matches.resize(scene.current.size());
    static std::thread worker;
    static std::barrier readers(2);
    static int pairings, rematches;
    pairings = rematches = 0;
    GpuTemporalMeshWorkspace workspace{};
    workspace.dispatch_camera = [](GpuTemporalCameraJob *job) {
        expect(!worker.joinable(), "one bounded worker never receives overlapping jobs");
        if (job->pairing) ++pairings;
        worker = std::thread([job] {
            if (job->rematches) readers.arrive_and_wait();
            gpu_temporal_camera_job_run(job);
        });
        if (job->rematches) {
            ++rematches;
            expect(job->rematch_index->faces == job->curr, "the lookup index is built before both readers start");
            readers.arrive_and_wait();
            for (int i = 0; i < job->prev_n; ++i)
                gpu_temporal_camera_rematch_in(job->rematch_index, job->curr, job->curr_n, job->forward, &job->prev[i]);
        }
    };
    workspace.join_camera = [] {
        expect(worker.joinable(), "only submitted work is joined");
        if (worker.joinable()) worker.join();
    };
    std::vector<GpuTemporalTriangle> from(scene.faces()), start(previous), end(previous);
    std::vector<int> gone(previous);
    auto prepare = [&](GpuTemporalMeshWorkspace *scratch, GpuTemporalCamera &camera) {
        GpuTemporalMeshStats stats{};
        gpu_temporal_mesh_prepare_scene(scene.previous.data(),previous,scene.current.data(),scene.faces(),
            scene.matches.data(),from.data(),&stats,start.data(),end.data(),gone.data(),&camera,scratch,nullptr);
        return stats;
    };
    GpuTemporalCamera original{}, threaded{};
    const auto serial = prepare(nullptr, original);
    const auto expected = gone;
    expect(std::any_of(expected.begin(), expected.end(), [](int value) { return value > 0; }),
           "the reference includes at least one departed face");
    std::fill(gone.begin(), gone.end(), -1);
    const auto source = start, destination = end, current = from;
    std::fill(from.begin(), from.end(), GpuTemporalTriangle{});
    std::fill(start.begin(), start.end(), GpuTemporalTriangle{});
    std::fill(end.begin(), end.end(), GpuTemporalTriangle{});
    const auto parallel = prepare(&workspace, threaded);
    expect(pairings == 1 && rematches == 1 && !worker.joinable() && serial.departed_faces > 0 && gone == expected &&
               !std::memcmp(&serial, &parallel, sizeof serial), "parallel jobs preserve all face decisions and statistics");
    expect(!std::memcmp(original.m, threaded.m, sizeof original.m) && original.scale == threaded.scale &&
               !std::memcmp(original.shift, threaded.shift, sizeof original.shift) &&
               original.samples == threaded.samples && original.inliers == threaded.inliers &&
               original.stationary == threaded.stationary && original.pose_exact == threaded.pose_exact &&
               original.pose_seed == threaded.pose_seed, "both paths fit exactly the same camera");
    auto equal = [](const GpuTemporalTriangle &a, const GpuTemporalTriangle &b) {
        return !std::memcmp(a.x, b.x, sizeof a.x) && !std::memcmp(a.y, b.y, sizeof a.y) &&
               !std::memcmp(a.w, b.w, sizeof a.w) && !std::memcmp(a.q, b.q, sizeof a.q) &&
               !std::memcmp(a.depth, b.depth, sizeof a.depth) && !std::memcmp(a.model, b.model, sizeof a.model) &&
               a.material == b.material && a.world == b.world && a.sprite_height == b.sprite_height &&
               a.modelled == b.modelled && a.sprite == b.sprite && a.near_shared == b.near_shared &&
               a.model_material == b.model_material && a.world_anchor == b.world_anchor && a.model_shape == b.model_shape &&
               a.effect_cell == b.effect_cell && a.effect_next == b.effect_next;
    };
    expect(std::equal(from.begin(), from.end(), current.begin(), equal) &&
               std::equal(start.begin(), start.end(), source.begin(), equal) &&
               std::equal(end.begin(), end.end(), destination.begin(), equal),
           "all projected vertices, including both depths of departed triangles, match the serial result");
    gpu_temporal_mesh_workspace_release(&workspace);
}

void departed_faces_meet_their_neighbours() {
    Departure d(kStride);
    expect(d.stats.departed_faces == 1 && d.departed[d.left] == 1 && d.stats.welded_corners == 2,
           "the face the game dropped is the only departed one, welded by its two shared corners");
    /* Corner 0 of the dropped half is corner 0 of the kept half, and its corner 1 is the kept corner 2. */
    const int shared[2][2] = {{0, 0}, {1, 2}};
    for (float alpha : {0.0f, 0.3f, 0.7f}) {
        GpuTemporalTriangle kept{}, left{};
        gpu_temporal_lerp(&d.from[d.kept], &d.scene.current[d.kept], alpha, &kept);
        gpu_temporal_lerp(&d.start[d.left], &d.to[d.left], alpha, &left);
        for (const auto &pair : shared)
            expect(left.x[pair[0]] == kept.x[pair[1]] && left.y[pair[0]] == kept.y[pair[1]],
                   "a shared corner is in one place for both faces at every step");
        if (alpha == 0.0f)
            expect(d.from[d.kept].w[0] != 0.0f && d.from[d.kept].w[0] != 1.0f &&
                       std::fabs(kept.x[0] - d.from[d.kept].x[0] / d.from[d.kept].w[0]) < 0.001,
                   "the first step divides a weighted corner by its weight like every other");
    }
    const Point &own = d.gone[2];
    const double weight = d.to[d.left].w[2];
    expect(d.start[d.left].w[2] == 0.0f && d.start[d.left].x[2] == d.scene.previous[d.left].x[2] && weight > 0.0,
           "a corner no current face has starts where it was");
    expect(std::hypot(d.to[d.left].x[2] / weight - (160.0 + 256.0 * own.x / own.z),
                      d.to[d.left].y[2] / weight - (120.0 + 256.0 * own.y / own.z)) < 0.05,
           "and ends where the current camera sees it");
    for (float last : {1.0f, 2.5f, std::numeric_limits<float>::quiet_NaN()}) {
        GpuTemporalTriangle end{};
        gpu_temporal_lerp(&d.start[d.left], &d.to[d.left], last, &end);
        expect(std::hypot(end.x[2] - (160.0 + 256.0 * own.x / own.z), end.y[2] - (120.0 + 256.0 * own.y / own.z)) < 0.05 &&
                   end.x[0] == d.scene.current[d.kept].x[0],
               "at and past the last step a weighted end is a screen position, not a numerator");
    }
    GpuTemporalTriangle alone{};
    gpu_temporal_lerp(nullptr, &d.to[d.left], 0.5f, &alone);
    expect(std::fabs(alone.x[2] - d.to[d.left].x[2] / weight) < 0.001,
           "a face without a start is drawn at its weighted end");
    expect(std::fabs(d.to[d.left].depth[2] - own.z) < own.z * 0.005 &&
               std::fabs(d.to[d.left].depth[0] - d.gone[0].z) < 0.001,
           "a departed corner carries its depth in the current view");

    GpuTemporalCamera forward{};
    expect(gpu_temporal_camera_invert(&d.camera, &forward) == 1, "a fitted camera has an inverse");
    double worst = 0.0;
    for (const GpuTemporalTriangle &face : d.scene.current)
        for (int vertex = 0; vertex < 3; ++vertex) {
            double px = 0.0, py = 0.0, x = 0.0, y = 0.0, back = 0.0, there = 0.0;
            gpu_temporal_camera_project_h(&d.camera, face.x[vertex], face.y[vertex], face.depth[vertex],
                                          &px, &py, &there);
            gpu_temporal_camera_project_h(&forward, static_cast<float>(px / there), static_cast<float>(py / there),
                                          static_cast<float>(face.depth[vertex] * there), &x, &y, &back);
            worst = std::max({worst, std::hypot(x / back - face.x[vertex], y / back - face.y[vertex]),
                              std::fabs(there * back - 1.0) * 100.0});
        }
    expect(worst < 0.01, "there and back returns every corner, and the two depth ratios are reciprocal");

    GpuTemporalCamera flat = d.camera;
    flat.scale = 0.0;
    expect(gpu_temporal_camera_invert(&flat, &forward) == 0, "a camera without a depth scale has no inverse");

    Departure blind(kStride);
    std::vector<GpuTemporalTriangle> from(blind.scene.current.size());
    GpuTemporalMeshStats stats{};
    gpu_temporal_mesh_prepare_scene(blind.scene.previous.data(), static_cast<int>(blind.scene.previous.size()),
                                    blind.scene.current.data(), blind.scene.faces(), blind.scene.matches.data(),
                                    from.data(), &stats, nullptr, blind.to.data(), blind.departed.data(),
                                    nullptr, nullptr, nullptr);
    expect(stats.departed_faces == 0, "departed faces need both ends of their path");
}

/* The game pins a corner behind the viewer far off the screen and gives it no depth. */
void departed_face_keeps_a_corner_without_depth() {
    Departure d(kStride, 256.0, {-1.0f, -1.0f, 0.0f});
    const GpuTemporalTriangle &was = d.scene.previous[d.left];
    expect(d.stats.departed_faces == 1 && d.departed[d.left] == 2 && d.stats.welded_corners == 2,
           "a dropped face with one corner without depth is still carried, and marked");
    expect(d.start[d.left].x[2] == was.x[2] && d.start[d.left].y[2] == was.y[2] && d.start[d.left].w[2] == 0.0f &&
               d.to[d.left].x[2] == was.x[2] && d.to[d.left].y[2] == was.y[2] && d.to[d.left].w[2] == 0.0f &&
               d.to[d.left].depth[2] == 0.0f,
           "the corner without depth stays where it was drawn, at both ends");
    for (float alpha : {0.0f, 0.3f, 0.7f}) {
        GpuTemporalTriangle kept{}, left{};
        gpu_temporal_lerp(&d.from[d.kept], &d.scene.current[d.kept], alpha, &kept);
        gpu_temporal_lerp(&d.start[d.left], &d.to[d.left], alpha, &left);
        expect(left.x[0] == kept.x[0] && left.y[0] == kept.y[0] && left.x[1] == kept.x[2] && left.y[1] == kept.y[2] &&
                   left.x[2] == was.x[2] && left.y[2] == was.y[2],
               "its other corners still meet the neighbour at every step, and the held one does not move");
    }

    Departure shared(kStride, 256.0, {0.0f, -1.0f, -1.0f});
    expect(shared.departed[shared.left] == 2 && shared.to[shared.left].x[0] == shared.scene.previous[shared.left].x[0] &&
               shared.to[shared.left].w[0] == 0.0f && shared.to[shared.left].w[2] > 0.0f,
           "a corner without depth is held even where a current face has that corner, and the rest is carried");

    Departure flat(kStride, 256.0, {0.0f, 0.0f, 0.0f});
    expect(flat.stats.departed_faces == 0 && flat.departed[flat.left] == 0,
           "a face with no depth at all has nothing to be carried by");
    Departure distant(kStride, 256.0, {-1.0f, -1.0f, 65535.0f});
    expect(distant.stats.departed_faces == 0 && distant.departed[distant.left] == 0,
           "a saturated far depth is not a missing one: that corner turns with the view and cannot be held");
    Departure whole(kStride);
    expect(whole.departed[whole.left] == 1, "a face with all its depths keeps the plain mark");
}

void whip_turn_past_the_screen_edge() {
    /* 43 degrees in one frame with the game's lens: from the screen corner the old model's denominator was negative. */
    for (double yaw : {0.75, -0.75}) {
        Departure d(View{yaw, {0, 0, 0}}, kGameFocal);
        expect(d.stats.camera_inliers >= GPU_TEMPORAL_CAMERA_MIN_INLIERS && d.stats.held_vertices == 0,
               "a 43 degree turn in one frame still finds the camera");
        expect(d.scene.worst_error(0, d.scene.faces(), d.from) < 0.05,
               "and starts every corner that was in view where it was");
        expect(d.stats.departed_faces == 1 && d.to[d.left].w[2] > 0.0f, "and still places the face the game dropped");
    }
}

/* The two halves of a billboard around a point of the current view, and where they were. */
struct Billboard {
    std::array<GpuTemporalTriangle, 2> now, before;
};

Billboard billboard(const View &view, const Point &centre, const std::array<int, 3> &moved,
                    std::array<float, 2> size_now, std::array<float, 2> size_before,
                    std::uint64_t material_now, std::uint64_t material_before) {
    const auto halves = [](double x, double y, std::array<float, 2> size, float depth, std::uint64_t material) {
        const float left = static_cast<float>(x) - size[0] / 2, top = static_cast<float>(y) - size[1] / 2;
        std::array<GpuTemporalTriangle, 2> pair{};
        const float xs[2][3] = {{left, left + size[0], left}, {left + size[0], left, left + size[0]}};
        const float ys[2][3] = {{top, top, top + size[1]}, {top, top + size[1], top + size[1]}};
        for (int half = 0; half < 2; ++half) {
            pair[half].material = material + static_cast<std::uint64_t>(half);
            pair[half].world = pair[half].sprite = 1;
            for (int vertex = 0; vertex < 3; ++vertex) {
                pair[half].x[vertex] = xs[half][vertex];
                pair[half].y[vertex] = ys[half][vertex];
                pair[half].depth[vertex] = depth;
            }
        }
        return pair;
    };
    const Point was = seen_before(centre, view, moved);
    return {halves(160.0 + 256.0 * centre.x / centre.z, 120.0 + 256.0 * centre.y / centre.z, size_now,
                   static_cast<float>(centre.z), material_now),
            halves(160.0 + 256.0 * was.x / was.z, 120.0 + 256.0 * was.y / was.z, size_before,
                   static_cast<float>(was.z), material_before)};
}

int add_billboard(Scene &scene, const Billboard &sprite, bool with_past = true, bool matched = false) {
    const int first = scene.faces();
    for (int half = 0; half < 2; ++half) {
        scene.current.push_back(sprite.now[half]);
        scene.before.push_back({});
        scene.matches.push_back(matched ? static_cast<int>(scene.previous.size()) : -1);
        if (with_past) scene.previous.push_back(sprite.before[half]);
    }
    return first;
}

bool starts_at(const GpuTemporalTriangle &from, const GpuTemporalTriangle &place) {
    /* Half a pixel tells a corner of the previous self from where the camera alone would put it. */
    for (int vertex = 0; vertex < 3; ++vertex) {
        if (!std::isfinite(from.x[vertex]) || !std::isfinite(from.y[vertex]) || !std::isfinite(from.w[vertex]) ||
            !std::isfinite(place.x[vertex]) || !std::isfinite(place.y[vertex])) return false;
        const float weight = from.w[vertex] != 0.0f ? from.w[vertex] : 1.0f;
        const float x = from.x[vertex] / weight, y = from.y[vertex] / weight;
        if (std::fabs(x - place.x[vertex]) > 0.5f || std::fabs(y - place.y[vertex]) > 0.5f) return false;
    }
    return true;
}

void helpers_refuse_numbers_that_are_not_numbers() {
    Scene scene = room(kStep);
    std::vector<GpuTemporalTriangle> from;
    GpuTemporalMeshStats stats{};
    scene.prepare(from, stats);
    expect(scene.worst_error(0, scene.faces(), from) < 0.02, "the helpers pass a sound result");
    const float infinity = std::numeric_limits<float>::infinity();
    for (const float bad : {std::numeric_limits<float>::quiet_NaN(), infinity, -infinity}) for (int field = 0; field < 3; ++field) {
        std::vector<GpuTemporalTriangle> broken = from;
        GpuTemporalTriangle place = from[0];
        for (int vertex = 0; vertex < 3; ++vertex) place.x[vertex] /= place.w[vertex] != 0.0f ? place.w[vertex] : 1.0f;
        for (int vertex = 0; vertex < 3; ++vertex) place.y[vertex] /= place.w[vertex] != 0.0f ? place.w[vertex] : 1.0f;
        expect(starts_at(from[0], place), "a face starts where it starts");
        (field == 0 ? broken[0].x[1] : field == 1 ? broken[0].y[1] : broken[0].w[1]) = bad;
        expect(!starts_at(broken[0], place) && !(scene.worst_error(0, scene.faces(), broken) < 0.02),
               "a coordinate or a weight that is not a finite number fails both helpers");
        GpuTemporalTriangle nowhere = place;
        nowhere.x[1] = nowhere.y[1] = 0.0f;
        expect(!starts_at(broken[0], nowhere), "and does not pass as the origin once divided");
    }
}

void billboards_keep_their_motion_through_a_new_picture() {
    const Point centre{-60, 20, 900};
    std::vector<GpuTemporalTriangle> from;
    GpuTemporalMeshStats stats{};

    /* The next animation frame: another texture, another size, five level units to the side. */
    Scene scene = room(kStep);
    const Billboard animated = billboard(kStep, centre, {5, 0, 0}, {24, 28}, {20, 30}, 700, 800);
    const int sprite = add_billboard(scene, animated);
    scene.prepare(from, stats);
    expect(starts_at(from[sprite], animated.before[0]) && starts_at(from[sprite + 1], animated.before[1]),
           "a billboard with a new picture starts on the corners of its previous self, half by half");

    Scene firing_scene = room(kStep);
    Billboard firing = billboard(kStep, centre, {5, 0, 0}, {40, 115}, {69, 117}, 700, 800);
    for (auto &face : firing.now) face.sprite = GPU_TEMPORAL_SPRITE_ACTOR_BASE | GPU_TEMPORAL_SPRITE_KEEP_ART;
    for (auto &face : firing.before) face.sprite = GPU_TEMPORAL_SPRITE_ACTOR_BASE;
    firing.now[0].x[0] += 1.0f;
    firing.now[1].x[2] += 1.0f;
    const int shooting = add_billboard(firing_scene, firing);
    const Billboard neighbour_at_shooting = billboard(kStep, centre, {0, 0, 0}, {40, 115}, {69, 117}, 700, 800);
    for (auto face : neighbour_at_shooting.before) {
        face.sprite = GPU_TEMPORAL_SPRITE_ACTOR_BASE + 1;
        firing_scene.previous.push_back(face);
    }
    firing_scene.prepare(from, stats);
    GpuTemporalSpriteBox start{}, art{}, old{};
    expect(gpu_temporal_sprite_box(from.data(), firing_scene.faces(), shooting, &start) &&
           gpu_temporal_sprite_box(firing.now.data(), 2, 0, &art) &&
           gpu_temporal_sprite_box(firing.before.data(), 2, 0, &old),
           "both halves of the pose still share the same diagonal");
    const double scale = firing.now[0].depth[0] / firing.before[0].depth[0];
    expect(std::abs((start.right - start.left) - scale * (art.right - art.left)) < 0.01 &&
           std::abs((start.bottom - start.top) - scale * (art.bottom - art.top)) < 0.01 &&
           std::abs(start.left + start.right - old.left - old.right) < 0.01,
           "a firing pose moves from the old centre at its own width and height");

    std::array<int, 2> matched{0, -1}, reverse{0, -1}, trusted{};
    GpuTemporalCamera stationary_camera{};
    stationary_camera.m[0] = 320.0;
    stationary_camera.m[2] = 160.0;
    stationary_camera.m[5] = 240.0;
    stationary_camera.m[6] = 120.0;
    auto untouched = firing.now;
    gpu_temporal_mesh_pair_sprites(firing.before.data(), 2, firing.now.data(), 2, &stationary_camera,
                                   matched.data(), trusted.data(), reverse.data(), untouched.data());
    expect(matched == std::array<int, 2>{0, 1} && reverse == matched &&
           trusted == std::array<int, 2>{GPU_TEMPORAL_POSE_MOTION, GPU_TEMPORAL_POSE_MOTION},
           "the same candidate pairs both halves when both are valid");
    auto leaning = firing.before;
    for (auto &half : leaning) {
        half.sprite |= GPU_TEMPORAL_SPRITE_KEEP_ART;
        half.material ^= 1u;
    }
    for (int upper = 0; upper < 2; ++upper) {
        leaning[0].y[upper] -= 4.f;
        leaning[0].x[upper] += 3.f;
    }
    leaning[1].y[0] = leaning[0].y[1];
    leaning[1].x[0] = leaning[0].x[1];
    auto anchored = leaning;
    std::array<int, 2> lean_pairs{-1, -1}, lean_reverse{-1, -1}, lean_trust{};
    gpu_temporal_mesh_pair_sprites(firing.before.data(), 2, leaning.data(), 2, &stationary_camera,
                                   lean_pairs.data(), lean_trust.data(), lean_reverse.data(), anchored.data());
    expect(lean_trust[0] == GPU_TEMPORAL_POSE_MOTION && lean_trust[1] == GPU_TEMPORAL_POSE_MOTION &&
           starts_at(anchored[0], leaning[0]) && starts_at(anchored[1], leaning[1]),
           "moving the upper edge across an art change leaves both feet fixed");
    // The robot loses the padding around its explosion when only the wreck remains.
    auto explosion = firing.before, wreck = firing.before;
    for (int half = 0; half < 2; ++half) {
        explosion[half].sprite |= GPU_TEMPORAL_SPRITE_KEEP_ART;
        explosion[half].sprite_height = 167;
        wreck[half].sprite |= GPU_TEMPORAL_SPRITE_KEEP_ART;
        wreck[half].sprite_height = 79;
        wreck[half].material ^= 1u;
        for (auto &row : wreck[half].y)
            row = static_cast<float>(old.top + (old.bottom - old.top) * 0.25 + (row - old.top) * 0.5 + 2.0);
    }
    lean_pairs = lean_reverse = {-1, -1};
    lean_trust = {};
    anchored = wreck;
    gpu_temporal_mesh_pair_sprites(explosion.data(), 2, wreck.data(), 2, &stationary_camera,
                                   lean_pairs.data(), lean_trust.data(), lean_reverse.data(), anchored.data());
    expect(lean_trust[0] == GPU_TEMPORAL_POSE_MOTION && lean_trust[1] == GPU_TEMPORAL_POSE_MOTION &&
           gpu_temporal_sprite_box(anchored.data(), 2, 0, &start) &&
           std::abs(start.top + start.bottom - old.top - old.bottom) < 0.01 &&
           std::abs(start.bottom - start.top - (old.bottom - old.top) * 0.5) < 0.01,
           "the smaller wreck follows the previous centre without dropping to the explosion's bottom edge");
    matched = reverse = {0, -1};
    trusted = {};
    auto rejected = firing.now;
    rejected[1].q[0] = -1.0f;
    untouched = rejected;
    gpu_temporal_mesh_pair_sprites(firing.before.data(), 2, rejected.data(), 2, &stationary_camera,
                                   matched.data(), trusted.data(), reverse.data(), untouched.data());
    expect(matched == std::array<int, 2>{0, -1} && reverse == matched && trusted == std::array<int, 2>{},
           "rejecting one half leaves existing correspondences alone");

    Scene reused = room(kStep);
    Billboard replacement = billboard(kStep, centre, {0, 0, 0}, {24, 28}, {24, 28}, 700, 700);
    for (auto &face : replacement.before) {
        face.sprite = GPU_TEMPORAL_SPRITE_ACTOR_BASE + 10;
        for (float &weight : face.q) weight = 0.75f;
    }
    for (auto &face : replacement.now) {
        face.sprite = (GPU_TEMPORAL_SPRITE_ACTOR_BASE + 11) | GPU_TEMPORAL_SPRITE_KEEP_ART;
        for (float &weight : face.q) weight = 0.5f;
    }
    const int replaced = add_billboard(reused, replacement);
    std::array<int, 2> collision{};
    gpu_temporal_match(replacement.before.data(), 2, replacement.now.data(), 2, collision.data());
    expect(collision == std::array<int, 2>{-1, -1}, "a colliding picture hash cannot join different actor lifetimes");
    reused.matches[replaced] = reused.matches[replaced+1] = -1;
    reused.prepare(from, stats);
    expect(from[replaced].q[0] == 0.5f && from[replaced+1].q[0] == 0.5f,
           "the complete matcher cannot borrow the replaced actor's attributes");

    /* Two unclaimed billboards within reach: the nearer one is the previous self. */
    Scene crowd = room(kStep);
    const int own = add_billboard(crowd, animated);
    Billboard neighbour = animated;
    for (auto &half : neighbour.before) {
        for (int vertex = 0; vertex < 3; ++vertex) half.x[vertex] += 14.0f;
        crowd.previous.push_back(half);
    }
    crowd.prepare(from, stats);
    expect(starts_at(from[own], animated.before[0]) && starts_at(from[own + 1], animated.before[1]),
           "of two billboards in reach the nearer is the previous self");

    /* A narrow billboard between two wide ones: its halves lie nearer to different rectangles. */
    Scene between = room(kStep);
    const Billboard narrow = billboard(kStep, centre, {0, 0, 0}, {12, 30}, {24, 30}, 700, 800);
    std::array<Billboard, 2> wide{narrow, narrow};
    for (int side = 0; side < 2; ++side)
        for (auto &half : wide[side].before)
            for (int vertex = 0; vertex < 3; ++vertex) half.x[vertex] += side ? 2.0f : -2.0f;
    const int thin = between.faces();
    for (int half = 0; half < 2; ++half) {
        between.current.push_back(narrow.now[half]);
        between.before.push_back({});
        between.matches.push_back(-1);
    }
    for (const Billboard &other : wide)
        for (const auto &half : other.before) between.previous.push_back(half);
    between.prepare(from, stats);
    expect((starts_at(from[thin], wide[0].before[0]) && starts_at(from[thin + 1], wide[0].before[1])) ||
               (starts_at(from[thin], wide[1].before[0]) && starts_at(from[thin + 1], wide[1].before[1])),
           "both halves of a billboard start on one and the same previous rectangle");

    /* Two look-alikes side by side, and the picture matcher gave each the other's past. */
    Scene twins_apart = room(kStep);
    const Billboard left = billboard(kStep, {-60, 20, 900}, {5, 0, 0}, {20, 30}, {20, 30}, 800, 800);
    const Billboard right = billboard(kStep, {10, 20, 900}, {-5, 0, 0}, {20, 30}, {20, 30}, 800, 800);
    const int first = add_billboard(twins_apart, left, true, true);
    const int other = add_billboard(twins_apart, right, true, true);
    for (int half = 0; half < 2; ++half) std::swap(twins_apart.matches[first + half], twins_apart.matches[other + half]);
    twins_apart.prepare(from, stats);
    expect(starts_at(from[first], left.before[0]) && starts_at(from[first + 1], left.before[1]) &&
               starts_at(from[other], right.before[0]) && starts_at(from[other + 1], right.before[1]),
           "look-alike billboards keep their own past, whatever the picture matcher picked");

    /* Two bodies side by side whose pictures step a palette row in one frame, each to the row the other had, under a part-step
     * turn: every rectangle's right side stands lower, by a few thousandths of a pixel or by more than the body is tall,
     * and lies deeper, and the picture matcher gave the left its neighbour's past. */
    for (const float skew : {0.0f, 0.004f, -0.004f, 0.4f, 40.0f}) for (const float deeper : {1.0f, 1.003f, 0.997f, 1.05f}) {
        Scene bodies = room(kStep);
        Billboard near_body = billboard(kStep, {-60, 20, 900}, {0, 0, 0}, {8, 29}, {8, 29}, 800, 700);
        Billboard far_body = billboard(kStep, {19, 18, 980}, {0, 0, 0}, {7, 27}, {7, 27}, 900, 800);
        for (Billboard *body : {&near_body, &far_body})
            for (auto *halves : {&body->now, &body->before})
                for (auto &half : *halves) {
                    const float middle = (std::min({half.x[0], half.x[1], half.x[2]}) + std::max({half.x[0], half.x[1], half.x[2]})) / 2;
                    for (int vertex = 0; vertex < 3; ++vertex)
                        if (half.x[vertex] > middle) half.y[vertex] += skew, half.depth[vertex] *= deeper;
                }
        const int near_first = add_billboard(bodies, near_body);
        const int far_first = add_billboard(bodies, far_body);
        const int far_past = static_cast<int>(bodies.previous.size()) - 2;
        for (int half = 0; half < 2; ++half) bodies.matches[near_first + half] = far_past + half;
        bodies.prepare(from, stats);
        expect(starts_at(from[near_first], near_body.before[0]) && starts_at(from[near_first + 1], near_body.before[1]) &&
                   starts_at(from[far_first], far_body.before[0]) && starts_at(from[far_first + 1], far_body.before[1]),
               "a body whose rectangle a part-step turn left off square keeps its own past, not its look-alike's");
    }
    {
        /* The renderer's two halves, the right side lower by `skew`: {left top, right top, left bottom} and {right top, left bottom, right bottom}. */
        const auto rectangle = [](float skew, float height) {
            std::array<GpuTemporalTriangle, 2> halves{};
            const float xs[2][3] = {{10, 18, 10}, {18, 10, 18}};
            const float ys[2][3] = {{200, 200 + skew, 200 + height}, {200 + skew, 200 + height, 200 + height + skew}};
            for (int half = 0; half < 2; ++half) {
                halves[half].sprite = halves[half].world = 1;
                for (int vertex = 0; vertex < 3; ++vertex) {
                    halves[half].x[vertex] = xs[half][vertex];
                    halves[half].y[vertex] = ys[half][vertex];
                    halves[half].depth[vertex] = 900.0f;
                }
            }
            return halves;
        };
        GpuTemporalSpriteBox box{};
        /* The last two: a flat rectangle whose right side a turn put lower, or higher, than the rectangle is tall. */
        const float shapes[][2] = {{0.0f, 29.0f}, {0.004f, 29.0f}, {-0.004f, 29.0f}, {0.2f, 0.1f}, {-0.2f, 0.1f}};
        for (const auto &shape : shapes) {
            const auto halves = rectangle(shape[0], shape[1]);
            expect(gpu_temporal_sprite_box(halves.data(), 2, 0, &box) && box.left == 10 && box.right == 18 && box.top == 200 &&
                       box.bottom == halves[0].y[2],
                   "a rectangle whose right side a turn moved along its column is a billboard, with its left side's rows");
        }
        /* Each line breaks one thing: {half, corner, 0 for x and 1 for y, value}, twice where the halves share the corner. */
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const struct { int half, corner, axis; float value; int half2, corner2; } broken[] = {
            {0, 2, 0, 10.5f, 1, 1}, {1, 2, 0, 18.5f, -1, 0}, {1, 2, 0, 17.5f, -1, 0},
            {0, 2, 1, 200.0f, 1, 1}, {0, 2, 1, 190.0f, 1, 1}, {1, 2, 1, 200.004f, -1, 0}, {1, 2, 1, 190.0f, -1, 0},
            {1, 0, 0, 18.5f, -1, 0}, {1, 0, 1, 200.5f, -1, 0}, {1, 1, 0, 10.5f, -1, 0}, {1, 1, 1, 229.5f, -1, 0},
            {0, 0, 0, nan, -1, 0}, {0, 0, 1, nan, -1, 0}, {0, 1, 0, nan, 1, 0}, {0, 1, 1, nan, 1, 0},
            {0, 2, 0, nan, 1, 1}, {0, 2, 1, nan, 1, 1}, {1, 2, 0, nan, -1, 0}, {1, 2, 1, nan, -1, 0},
        };
        for (const auto &change : broken) {
            auto halves = rectangle(0.004f, 29.0f);
            (change.axis ? halves[change.half].y : halves[change.half].x)[change.corner] = change.value;
            if (change.half2 >= 0) (change.axis ? halves[change.half2].y : halves[change.half2].x)[change.corner2] = change.value;
            expect(!gpu_temporal_sprite_box(halves.data(), 2, 0, &box),
                   "a side off its column, without a height or upside down, or halves that do not share their corners: no billboard");
        }
        for (const float right : {10.0f, 2.0f}) {
            auto halves = rectangle(0.004f, 29.0f);
            halves[0].x[1] = halves[1].x[0] = halves[1].x[2] = right;
            expect(!gpu_temporal_sprite_box(halves.data(), 2, 0, &box), "a rectangle without a width, or with its right side on the left, is no billboard");
        }
        auto pair = rectangle(0.004f, 29.0f);
        const auto sides = [&pair](float left, float right) {
            const float depths[2][3] = {{left, right, left}, {right, left, right}};
            for (int half = 0; half < 2; ++half)
                for (int vertex = 0; vertex < 3; ++vertex) pair[half].depth[vertex] = depths[half][vertex];
        };
        for (const float right : {900.0f, 902.7f, 897.3f, 990.0f}) {
            sides(900.0f, right);
            expect(gpu_temporal_sprite_box(pair.data(), 2, 0, &box), "a billboard has one depth down each side, whatever a turn made of the two");
            for (int half = 0; half < 2; ++half)
                for (int vertex = 0; vertex < 3; ++vertex) {
                    sides(900.0f, right);
                    pair[half].depth[vertex] += 0.25f;
                    expect(!gpu_temporal_sprite_box(pair.data(), 2, 0, &box), "and none of its corners stands at a depth of its own");
                }
        }
        for (const float none : {0.0f, -900.0f, 65535.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
            sides(none, 900.0f);
            expect(!gpu_temporal_sprite_box(pair.data(), 2, 0, &box), "a rectangle without a depth on its left is no billboard");
            sides(900.0f, none);
            expect(!gpu_temporal_sprite_box(pair.data(), 2, 0, &box), "and neither is one without a depth on its right");
        }
    }

    /* Two level units a frame is about half a pixel here, less than the camera's tolerance. */
    Scene slow = room(kStep);
    const Billboard drifting = billboard(kStep, centre, {2, 0, 0}, {20, 30}, {20, 30}, 800, 800);
    const int drift = add_billboard(slow, drifting);
    slow.prepare(from, stats);
    bool exact = true;
    for (int half = 0; half < 2; ++half)
        for (int vertex = 0; vertex < 3; ++vertex)
            exact &= from[drift + half].w[vertex] == 0.0f &&
                     std::fabs(from[drift + half].x[vertex] - drifting.before[half].x[vertex]) < 0.01f &&
                     std::fabs(from[drift + half].y[vertex] - drifting.before[half].y[vertex]) < 0.01f;
    expect(exact,
           "a slow billboard starts exactly where it was, not where the camera alone would put it");

    /* Two billboards want one past: the nearer one gets it and the other follows the camera. */
    Scene rivals = room(kStep);
    const Billboard heir = billboard(kStep, centre, {5, 0, 0}, {20, 30}, {20, 30}, 800, 800);
    const Billboard latecomer = billboard(kStep, {-52, 20, 900}, {0, 0, 0}, {20, 30}, {20, 30}, 700, 700);
    const int late = add_billboard(rivals, latecomer, false);
    const int near = add_billboard(rivals, heir);
    rivals.prepare(from, stats);
    expect(starts_at(from[near], heir.before[0]) && starts_at(from[late], latecomer.before[0]) &&
               !starts_at(from[late], heir.before[0]),
           "one past goes to the nearer billboard, the other follows the camera");

    /* Farther from where the camera puts it than its own size, or at another depth: someone else. */
    for (int variant = 0; variant < 2; ++variant) {
        Scene other = room(kStep);
        /* 20 px is past this billboard's size of 14 and inside the 32 px every motion is held to. */
        Billboard stranger = billboard(kStep, centre, {0, 0, 0}, {12, 14}, {10, 15}, 700, 800);
        const Billboard still = billboard(kStep, centre, {0, 0, 0}, {12, 14}, {12, 14}, 700, 700);
        for (auto &half : stranger.before)
            for (int vertex = 0; vertex < 3; ++vertex) {
                if (variant == 0) half.x[vertex] += 20.0f;
                else half.depth[vertex] *= 1.4f;
            }
        const int index = add_billboard(other, stranger);
        other.prepare(from, stats);
        expect(starts_at(from[index], still.before[0]),
               variant == 0 ? "a billboard farther off than this one's size is another actor"
                            : "and so is one at another depth");
    }

    /* A previous rectangle whose upper half lists its corners from another one, a wall where the billboard was,
     * a wall where it is, and a rectangle whose halves have two depths. Small, so that no corner moves 32 px. */
    const Billboard small = billboard(kStep, centre, {5, 0, 0}, {12, 14}, {10, 15}, 700, 800);
    const Billboard still = billboard(kStep, centre, {0, 0, 0}, {12, 14}, {12, 14}, 700, 700);
    for (int variant = 0; variant < 7; ++variant) {
        Scene odd = room(kStep);
        Billboard changed = small;
        if (variant == 0) {
            for (int vertex = 0; vertex < 3; ++vertex) {
                changed.before[0].x[vertex] = small.before[0].x[(vertex + 1) % 3];
                changed.before[0].y[vertex] = small.before[0].y[(vertex + 1) % 3];
            }
        }
        if (variant == 1) changed.before[0].sprite = 0;
        if (variant == 2) changed.before[1].sprite = 0;
        if (variant == 3) changed.now[0].sprite = 0;
        if (variant == 4) changed.now[1].sprite = 0;
        if (variant == 5)
            for (int vertex = 0; vertex < 3; ++vertex) changed.before[1].depth[vertex] += 8.0f;
        if (variant == 6) {
            /* The lower right triangle once more in the upper half's place, from its third corner. */
            const GpuTemporalTriangle &lower = small.before[1];
            const int order[3] = {2, 0, 1};
            for (int vertex = 0; vertex < 3; ++vertex) {
                changed.before[0].x[vertex] = lower.x[order[vertex]];
                changed.before[0].y[vertex] = lower.y[order[vertex]];
            }
        }
        /* A real billboard elsewhere, so that both frames have one. */
        add_billboard(odd, billboard(kStep, {300, 20, 900}, {0, 0, 0}, {12, 14}, {12, 14}, 600, 600));
        const int index = add_billboard(odd, changed);
        odd.prepare(from, stats);
        expect(starts_at(from[index], still.before[0]) && starts_at(from[index + 1], still.before[1]),
               variant == 0 || variant == 6 ? "a rectangle is paired only with one whose halves list their corners alike"
               : variant < 3 ? "a billboard does not start on a wall"
               : variant < 5 ? "a wall does not start on a billboard"
                             : "two halves at two depths are not one billboard");
    }
}

void facing_and_camera_bounds() {
    const auto current = first_triangle();
    auto flipped = current;
    std::swap(flipped.x[1], flipped.x[2]);
    std::swap(flipped.y[1], flipped.y[2]);
    expect(gpu_temporal_mesh_facing(&current, &current) && !gpu_temporal_mesh_facing(&current, &flipped),
           "an interpolated face of the opposite winding is not drawn");
    auto ghost = current;
    ghost.w[0] = static_cast<float>(GPU_TEMPORAL_MIN_WEIGHT) * 0.5f;
    expect(!gpu_temporal_mesh_facing(&current, &ghost), "a corner not yet in front of the viewer hides its face");
    auto behind = current, crossing = current;
    behind.w[0] = -1.0f;
    gpu_temporal_lerp(&behind, &current, 0.5f, &crossing);
    expect(crossing.w[0] < 0.0f && !gpu_temporal_mesh_facing(&current, &crossing),
           "a corner in the viewer's own plane hides its face, its weight of nothing is not a missing weight");
    auto broken = current;
    broken.x[1] = std::numeric_limits<float>::infinity();
    expect(gpu_temporal_mesh_camera_safe(&current, &flipped) && !gpu_temporal_mesh_camera_safe(&current, &broken),
           "only a non-finite corner makes camera motion unsafe");
}

/* The index answers what the scan of every face answers: the lowest face that coincides, also at cell edges and with faces it leaves out. */
void the_face_index_answers_as_the_scan() {
    std::mt19937 random(48);
    std::uniform_real_distribution<float> spot(-40.0f, 360.0f), jitter(-1.0f, 1.0f);
    std::uniform_int_distribution<int> material(1, 6), chance(0, 99);
    std::vector<GpuTemporalTriangle> faces;
    for (int face = 0; face < 4000; ++face) {
        GpuTemporalTriangle t = first_triangle();
        const float x = chance(random) < 20 ? 4.0f * std::round(spot(random) / 4.0f) : spot(random);
        const float y = chance(random) < 20 ? 4.0f * std::round(spot(random) / 4.0f) : spot(random);
        t.material = static_cast<uint64_t>(material(random));
        t.world = chance(random) < 90;
        t.x[0] = x; t.x[1] = x + 8; t.x[2] = x;
        t.y[0] = y; t.y[1] = y; t.y[2] = y + 8;
        if (face % 500 == 7) t.x[0] = std::numeric_limits<float>::quiet_NaN();
        if (face % 500 == 9) t.x[0] = 1.0e12f;
        faces.push_back(t);
        if (chance(random) < 10) faces.push_back(t);
    }
    GpuTemporalCamera camera{};
    camera.m[0] = 320.0; camera.m[2] = 160.0; camera.m[5] = 240.0; camera.m[6] = 120.0;
    camera.scale = 1.0;
    GpuTemporalFaceIndex index;
    std::memset(&index, 0, sizeof(index));
    const int count = static_cast<int>(faces.size());
    int found = 0, same = 0, asked = 0;
    for (int query = 0; query < 3000; ++query) {
        GpuTemporalTriangle t = faces[static_cast<size_t>(chance(random)) * faces.size() / 100];
        if (chance(random) < 50) t.material = static_cast<uint64_t>(material(random));
        const float dx = jitter(random) * (chance(random) < 50 ? 0.7f : 2.0f), dy = jitter(random) * 0.7f;
        for (int vertex = 0; vertex < 3; ++vertex) { t.x[vertex] += dx; t.y[vertex] += dy; }
        camera.m[2] = 160.0 + (query % 7) * 0.375;
        if (query % 997 == 5) camera.m[2] = 2.0e9;
        const int scanned = gpu_temporal_camera_rematch(&camera, faces.data(), count, &t);
        const int indexed = gpu_temporal_camera_rematch_in(&index, faces.data(), count, &camera, &t);
        ++asked;
        same += scanned == indexed;
        found += scanned >= 0;
    }
    expect(same == asked && found > 300 && found < asked, "the index finds the face the scan finds, or none where it finds none");

    std::vector<GpuTemporalTriangle> edge_faces(2, first_triangle());
    for (int vertex = 0; vertex < 3; ++vertex) edge_faces[0].x[vertex] = 1.0e12f;
    edge_faces[1].x[1] = std::numeric_limits<float>::quiet_NaN();
    camera.m[2] = 160.0;
    GpuTemporalFaceIndex edges;
    std::memset(&edges, 0, sizeof(edges));
    GpuTemporalTriangle far_query = edge_faces[0], near_query = first_triangle();
    expect(gpu_temporal_camera_rematch_in(&edges, edge_faces.data(), 2, &camera, &far_query) == 0,
           "a face too far out for the index is still found where the camera puts it");
    expect(gpu_temporal_camera_rematch(&camera, edge_faces.data(), 2, &near_query) == -1 &&
               gpu_temporal_camera_rematch_in(&edges, edge_faces.data(), 2, &camera, &near_query) == -1,
           "a face with a corner that is not a number coincides with nothing");
    gpu_temporal_face_index_free(&edges);
    gpu_temporal_face_index_free(&index);
    expect(index.head == nullptr && index.faces == nullptr, "a freed index holds nothing");
}

/* Corners and edges are grouped by sorting integer keys: the keys must order and equal as the floats, and ties keep their entry order. */
void the_sort_answers_as_a_stable_comparison() {
    const float tiny = std::numeric_limits<float>::denorm_min(), endless = std::numeric_limits<float>::infinity();
    const std::array<float, 13> values = {-endless, -1.0e12f, -2.5f, -1.0f, -tiny, -0.0f, 0.0f,
                                          tiny,     0.5f,     1.0f,  2.5f,  65534.996f, endless};
    bool keyed = true;
    for (const float a : values)
        for (const float b : values) {
            const uint32_t ka = gpu_temporal_mesh_float_key(a), kb = gpu_temporal_mesh_float_key(b);
            keyed = keyed && (ka < kb) == (a < b) && (ka == kb) == (a == b);
        }
    expect(keyed, "a float's key is below, above or equal to another's exactly as the floats are, minus zero being zero");
    expect(gpu_temporal_mesh_pair_key(1.0f, -3.0f) < gpu_temporal_mesh_pair_key(1.0f, 2.0f) &&
               gpu_temporal_mesh_pair_key(-1.0f, 9.0f) < gpu_temporal_mesh_pair_key(1.0f, -9.0f) &&
               gpu_temporal_mesh_pair_key(-0.0f, 4.0f) == gpu_temporal_mesh_pair_key(0.0f, 4.0f),
           "a pair's key is decided by its first number, then by its second");

    std::mt19937_64 random(7);
    const std::array<int, 8> widths = {0, 3, 11, 12, 23, 34, 47, 64};
    bool sorted = true;
    for (int trial = 0; trial < 96; ++trial) {
        const int room = trial < 3 ? trial + 1 : 1 + static_cast<int>(random() % 3000);
        const int major_width = widths[static_cast<size_t>(trial) % widths.size()];
        const int minor_width = widths[static_cast<size_t>(trial / 8) % widths.size()];
        const int lift = trial % 3 == 2 && major_width < 40 ? 20 : 0;
        std::vector<uint64_t> major(static_cast<size_t>(room)), minor(static_cast<size_t>(room));
        for (int item = 0; item < room; ++item) {
            major[static_cast<size_t>(item)] = (major_width == 64 ? random() : random() & ((1ull << major_width) - 1)) << lift;
            minor[static_cast<size_t>(item)] = minor_width == 64 ? random() : random() & ((1ull << minor_width) - 1);
        }
        std::vector<int> order;
        for (int item = 0; item < room; ++item)
            if (trial < 3 || random() % 4) order.push_back(item);
        std::shuffle(order.begin(), order.end(), random);
        std::vector<int> expected = order, spare(order.size() + 1, -7);
        std::stable_sort(expected.begin(), expected.end(), [&](int left, int right) {
            const size_t a = static_cast<size_t>(left), b = static_cast<size_t>(right);
            return major[a] != major[b] ? major[a] < major[b] : minor[a] < minor[b];
        });
        gpu_temporal_mesh_sort(major.data(), minor.data(), order.data(), spare.data(), static_cast<int>(order.size()));
        sorted = sorted && order == expected && spare.back() == -7;
    }
    expect(sorted, "the sort orders by the first key, then the second, then the place on entry, whatever the keys' widths");
}

struct WeldNodes : GpuTemporalMeshNodes {
    GpuTemporalBuffer buffer{};

    explicit WeldNodes(int count) {
        if (!gpu_temporal_mesh_reserve_nodes(&buffer, this, count)) throw std::bad_alloc();
        std::memset(dx, 0, clear_bytes);
        for (int corner = 0; corner < count; ++corner) {
            parent[corner] = corner;
            size[corner] = 1;
        }
    }
    WeldNodes(const WeldNodes&) = delete;
    WeldNodes& operator=(const WeldNodes&) = delete;
    ~WeldNodes() { std::free(buffer.data); }
};

void point_groups_match_the_sorted_weld() {
    std::mt19937 random(21);
    GpuTemporalBuffer storage{};
    bool equivalent = true;
    int fast_trials = 0;
    for (int trial = 0; trial < 48; ++trial) {
        const int triangles = 1 + static_cast<int>(random() % 700);
        const int corners = 3 * triangles;
        std::vector<uint64_t> position(corners), depth(corners);
        std::vector<int> trusted(triangles), order, spare(corners);
        WeldNodes expected(corners), actual(corners), partial(corners);
        for (int triangle = 0; triangle < triangles; ++triangle) trusted[triangle] = random() % 4;
        for (int corner = 0; corner < corners; ++corner) {
            const float x = static_cast<float>(random() % 16);
            const float y = static_cast<float>(random() % 12);
            const float z = static_cast<float>(1 + random() % 3);
            position[corner] = gpu_temporal_mesh_pair_key(x, y);
            depth[corner] = gpu_temporal_mesh_float_key(z);
            expected.depth[corner] = actual.depth[corner] = partial.depth[corner] = z;
            if (random() % 5) order.push_back(corner);
        }
        std::shuffle(order.begin(), order.end(), random);
        auto expected_order = order, partial_order = order;
        const int count = static_cast<int>(order.size());
        gpu_temporal_mesh_weld_sorted_points(&expected, position.data(), depth.data(), expected_order.data(),
                                             spare.data(), trusted.data(), count);
        if (gpu_temporal_mesh_weld_points(&actual, position.data(), depth.data(), order.data(), trusted.data(),
                                          count, &storage))
            ++fast_trials;
        else
            gpu_temporal_mesh_weld_sorted_points(&actual, position.data(), depth.data(), order.data(), spare.data(),
                                                 trusted.data(), count);
        (void)gpu_temporal_mesh_weld_points(&partial, position.data(), depth.data(), partial_order.data(),
                                           trusted.data(), count / 2, &storage);
        gpu_temporal_mesh_weld_sorted_points(&partial, position.data(), depth.data(), partial_order.data(),
                                             spare.data(), trusted.data(), count);
        for (int corner = 0; corner < corners; ++corner) {
            const int expected_root = gpu_temporal_mesh_root(&expected, corner);
            const int actual_root = gpu_temporal_mesh_root(&actual, corner);
            const int partial_root = gpu_temporal_mesh_root(&partial, corner);
            equivalent = equivalent && expected_root == actual_root && expected_root == partial_root &&
                expected.size[expected_root] == actual.size[actual_root] &&
                expected.size[expected_root] == partial.size[partial_root];
        }
    }
    free(storage.data);
    expect(equivalent && fast_trials > 0,
           "exact point groups and a partially completed fast path preserve sorted roots and rider groups");
}

void largest_mesh_keeps_the_last_corner_and_full_group_size() {
    constexpr int count = GPU_TEMPORAL_MAX_TRIANGLES * 3;
    WeldNodes nodes(count);
    std::vector<uint64_t> position(count, 1), depth(count, UINT32_MAX);
    std::vector<int> order(count), trusted(GPU_TEMPORAL_MAX_TRIANGLES);
    for (int corner = 0; corner < count; ++corner) {
        order[corner] = count - 1 - corner;
    }
    GpuTemporalBuffer storage{};
    expect(gpu_temporal_mesh_weld_points(&nodes, position.data(), depth.data(), order.data(), trusted.data(),
                                         count, &storage) && nodes.size[gpu_temporal_mesh_root(&nodes, 0)] == count,
           "the highest one-based corner index and a full group both fit");
    for (int corner = 0; corner < 2; ++corner) {
        nodes.parent[corner] = order[corner] = corner;
        nodes.size[corner] = 1;
    }
    depth[0] = 42;
    depth[1] = (UINT64_C(1) << 32) | 42;
    int spare[2];
    expect(!gpu_temporal_mesh_weld_points(&nodes, position.data(), depth.data(), order.data(), trusted.data(),
                                          2, &storage),
           "a wider depth key must fall back to sorting without truncation");
    gpu_temporal_mesh_weld_sorted_points(&nodes, position.data(), depth.data(), order.data(), spare, trusted.data(), 2);
    expect(nodes.parent[0] != nodes.parent[1], "wide keys with identical low bits stay distinct");
    free(storage.data);
}

void point_probe_exhaustion_keeps_partial_welds() {
    constexpr int count = GPU_TEMPORAL_MAX_PROBES + 4;
    unsigned capacity = 1;
    while (capacity < static_cast<unsigned>(count) * 2u) capacity <<= 1;
    const unsigned mask = capacity - 1u;
    std::vector<uint64_t> position(count), depth(count, gpu_temporal_mesh_float_key(42.0f));
    int filled = 0;
    for (uint64_t candidate = 0; filled < count && candidate < (1u << 24); ++candidate) {
        if ((gpu_temporal_face_bucket(candidate, static_cast<int64_t>(depth[0]), 0) & mask) != 0) continue;
        position[filled++] = candidate;
        if (filled == 1) position[filled++] = candidate;
    }
    expect(filled == count, "the collision fixture must fill its entire table input");
    if (filled != count) return;
    std::vector<int> trusted((count + 2) / 3), order(count), spare(count);
    WeldNodes nodes(count), expected(count);
    for (int corner = 0; corner < count; ++corner) {
        order[corner] = corner;
        nodes.depth[corner] = expected.depth[corner] = 42.0f;
    }
    auto reference_order = order;
    GpuTemporalBuffer storage{};
    expect(!gpu_temporal_mesh_weld_points(&nodes, position.data(), depth.data(), order.data(), trusted.data(),
                                         count, &storage),
           "the colliding keys must exhaust the actual production probe limit");
    expect(gpu_temporal_mesh_root(&nodes, 0) == gpu_temporal_mesh_root(&nodes, 1),
           "a real point union must precede probe exhaustion");
    gpu_temporal_mesh_weld_sorted_points(&nodes, position.data(), depth.data(), order.data(), spare.data(),
                                         trusted.data(), count);
    gpu_temporal_mesh_weld_sorted_points(&expected, position.data(), depth.data(), reference_order.data(), spare.data(),
                                         trusted.data(), count);
    bool same = true;
    for (int corner = 0; corner < count; ++corner) {
        const int actual_root = gpu_temporal_mesh_root(&nodes, corner);
        const int expected_root = gpu_temporal_mesh_root(&expected, corner);
        same = same && actual_root == expected_root && nodes.size[actual_root] == expected.size[expected_root];
    }
    free(storage.data);
    expect(same, "the sorted fallback after actual probe exhaustion preserves every point group");
}

} // namespace

int main() {
    measured_camera_pose_can_replace_the_fit();
    model_shape_locates_a_face_without_screen_matches();
    absolute_source_corners_are_unique_before_screen_search();
    exact_world_pair_survives_a_different_local_origin();
    stationary_camera_keeps_exact_pixels();
    camera_turn_stays_inside_stable_projection();
    supplemental_faces_do_not_advance_the_overlay_boundary();
    the_sort_answers_as_a_stable_comparison();
    point_groups_match_the_sorted_weld();
    largest_mesh_keeps_the_last_corner_and_full_group_size();
    point_probe_exhaustion_keeps_partial_welds();
    the_face_index_answers_as_the_scan();
    twins_move_the_static_world();
    twins_keep_fading_world_faces();
    full_twins_keep_priority_over_fog();
    look_alikes_and_moving_objects();
    near_faces_carry_shared_corners();
    fast_turn_keeps_lines_straight();
    departed_faces_meet_their_neighbours();
    parallel_departures_match_serial_projection();
    a_smaller_scene_only_clears_active_node_fields();
    scratch_reuse_keeps_each_scenes_geometry();
    departed_face_keeps_a_corner_without_depth();
    whip_turn_past_the_screen_edge();
    facing_and_camera_bounds();
    helpers_refuse_numbers_that_are_not_numbers();
    billboards_keep_their_motion_through_a_new_picture();
    half_matched_quad();
    depth_and_topology_guards();
    conflicts_and_order();
    invalid_and_hud();
    held_world_anchors();
    safety_propagation();
    connected_and_scale();
    unknown_depth_bridge();
    t_junctions();
    if (failures) return 1;
    std::cout << "GPU temporal mesh continuity tests passed\n";
    return 0;
}
