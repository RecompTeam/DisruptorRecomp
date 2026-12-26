#include "gpu_ddgi_lamp_grid.h"
#include "gpu_ddgi_emitters.h"

#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

bool reflected_light() {
    std::array<GpuDdgiTriangle, 4> walls{};
    std::array<DdgiBuildFace, 4> faces{};
    DdgiNode node{};
    float emission[4][3]{};
    constexpr float points[4][3] = {{-256, 0, 256}, {-256, 0, -256}, {-768, 0, 256}, {-768, 0, -256}};
    constexpr int corners[2][3] = {{0, 1, 2}, {2, 1, 3}};
    for (int i = 0; i < 4; ++i) {
        auto &face = walls[i];
        face.flags = 1;
        if (i < 2) {
            face.clut = 0x4214;
            face.texpage = 0x9a;
            face.uv[0][0] = 96;
            face.uv[0][1] = 192;
        }
        for (int j = 0; j < 3; ++j) {
            std::memcpy(face.world[j], points[corners[i % 2][i < 2 ? j : 2 - j]], sizeof points[0]);
            if (i >= 2) face.world[j][1] = -800;
        }
        psx_ddgi_face_of(&faces[i], &face, i);
    }
    psx_ddgi_leaf(&node, faces.data(), 0, 4);
    std::array<float, 4096> grid{};
    auto pack = [&](int capacity) {
        return psx_ddgi_pack_emitters(grid.data(), capacity, walls.data(), emission, 4, 6, &node, faces.data());
    };
    const int full = pack(1024);
    if (!full || grid[3] != 2 || grid[15] != DDGI_RIVER || grid[27] != DDGI_BOUNCE ||
        grid[21] != -796.0f || grid[25] != 1.0f || grid[31] != 0.0f ||
        !(grid[29] > grid[28] && grid[29] < grid[17])) return false;
    if (!pack(full - 1) || grid[3] != 1 || grid[15] != DDGI_RIVER) return false;
    walls[2].flags |= GPU_DDGI_TRI_MOVING;
    walls[3].flags |= GPU_DDGI_TRI_MOVING;
    return pack(1024) && grid[3] == 1;
}

bool luminous_surfaces() {
    GpuDdgiTriangle pair[2]{};
    constexpr float points[4][3] = {{-256, 0, 256}, {-256, 0, -256}, {-768, 0, 256}, {-768, 0, -256}};
    constexpr int corners[2][3] = {{0, 1, 2}, {2, 1, 3}};
    for (int half = 0; half < 2; ++half) {
        auto &face = pair[half];
        face.flags = 1;
        face.clut = 0x4214;
        face.texpage = 0x9a;
        face.uv[0][0] = 96;
        face.uv[0][1] = 192;
        for (int i = 0; i < 3; ++i) std::memcpy(face.world[i], points[corners[half][i]], sizeof points[0]);
    }
    constexpr float dark[2][3]{};
    std::array<float, 4096> grid{};
    const auto pack = [&](int mission, int capacity) {
        return psx_ddgi_pack_emitters(grid.data(), capacity, pair, dark, 2, mission, nullptr, nullptr);
    };
    const int used = pack(6, 1024);
    if (used <= 5 || grid[3] != 1 || grid[15] != DDGI_RIVER || grid[13] != -1 || grid[17] <= grid[16]) return false;
    const int head = static_cast<int>(grid[7]);
    const int width = static_cast<int>(grid[4]), height = static_cast<int>(grid[5]);
    for (int z = -768; z <= 768; z += 128) {
        for (int x = -1280; x <= 256; x += 128) {
            const int column = static_cast<int>(std::floor(x / 1024.0f) - grid[0]);
            const int layer = static_cast<int>(std::floor(z / 1024.0f) - grid[2]);
            const int cell = head + column + width * (static_cast<int>(-grid[1]) - 1 + height * layer);
            const int start = static_cast<int>(grid.at(cell)), end = static_cast<int>(grid.at(cell + 1));
            const int radius2 = (x + 512) * (x + 512) + z * z;
            if (radius2 < 960 * 960 && (end != start + 1 || end > used * 4 || grid.at(start) != 0)) return false;
            if (grid.at(cell + width) != grid.at(cell + width + 1)) return false;
        }
    }
    grid[used * 4 - 4] = -1;
    if (pack(6, used - 1) || grid[used * 4 - 4] != -1 || pack(6, used) != used || pack(9, 1024)) return false;
    pair[1].flags |= GPU_DDGI_TRI_MOVING;
    if (pack(6, 1024)) return false;
    pair[1].flags = 1;
    constexpr float bright[2][3] = {{0.2f, 0.1f, 0.1f}, {0.25f, 0.2f, 0.1f}};
    if (psx_ddgi_emitter(grid.data(), pair, bright, 1)) return false;
    for (auto &face : pair) std::memset(face.colour, 190, sizeof face.colour);
    if (!psx_ddgi_emitter(grid.data(), pair, bright, 1) || grid[7] != DDGI_PANEL) return false;
    pair[0].clut = pair[1].clut = 0x3f14;
    constexpr float cold[2][3] = {{0.10f, 0.15f, 0.32f}, {0.10f, 0.15f, 0.32f}};
    if (!psx_ddgi_emitter(grid.data(), pair, cold, 7) || grid[3] != 1400.0f || grid[10] < 4.0f * grid[8]) return false;
    if (!psx_ddgi_emitter(grid.data(), pair, cold, 8) || grid[3] != 1180.0f || grid[10] > 4.0f * grid[8]) return false;
    constexpr int crowded = 2 * (DDGI_EMITTER_LIMIT + 1);
    std::array<GpuDdgiTriangle, crowded> faces{};
    float emission[crowded][3]{};
    for (int i = 0; i < crowded; ++i) {
        faces[i] = pair[i % 2];
        std::memcpy(emission[i], bright[i % 2], sizeof bright[0]);
    }
    if (!psx_ddgi_pack_emitters(grid.data(), 1024, faces.data(), emission, crowded - 2, 1, nullptr, nullptr) ||
        psx_ddgi_pack_emitters(grid.data(), 1024, faces.data(), emission, crowded, 1, nullptr, nullptr)) return false;
    pair[0].clut = 0x3314;
    pair[0].texpage = 0x8e;
    pair[0].uv[0][0] = 32;
    pair[0].uv[0][1] = 224;
    if (psx_ddgi_emitter_kind(pair, 9) != DDGI_LAVA || psx_ddgi_emitter_kind(pair, 12) != DDGI_PANEL) return false;
    pair[0].clut = 0x3914;
    pair[0].texpage = 0x9a;
    pair[0].uv[0][0] = 64;
    pair[0].uv[0][1] = 96;
    return psx_ddgi_emitter_kind(pair, 12) == DDGI_LAVA;
}

bool exit_pad() {
    std::array<GpuDdgiTriangle, DDGI_PAD_TRIANGLES> faces{};
    float emission[DDGI_PAD_TRIANGLES][3]{};
    for (int i = 0; i < 12; ++i) {
        const double angle = i * 3.141592653589793 / 6.0;
        const double next = (i+1) * 3.141592653589793 / 6.0;
        for (int ring = 0; ring < 2; ++ring) {
            const int first = 2 * (i + 12 * ring);
            const float radii[4] = {ring ? 512.f : 420.f, ring ? 512.f : 0.f, 420.f, 420.f};
            const double angles[4] = {angle,next,angle,next};
            const int indices[2][3] = {{0,1,2},{2,1,3}};
            for (int half = 0; half < 2; ++half) {
                auto& face = faces[first+half];
                face.flags = 1;
                emission[first+half][2] = .25f;
                for (int corner = 0; corner < 3; ++corner) {
                    const int index = indices[half][corner];
                    face.world[corner][0] = -8500.f + radii[index]*std::cos(angles[index]);
                    face.world[corner][1] = -3776.f;
                    face.world[corner][2] = 42784.f + radii[index]*std::sin(angles[index]);
                }
            }
        }
    }
    float light[12]{};
    const auto detect = [&](int count){ return psx_ddgi_portal(light,faces.data(),emission,count); };
    if (detect(46) || !detect(48) || light[7] != DDGI_PORTAL || light[0] != -8500.f ||
        light[1] != -3776.f || light[2] != 42784.f || light[8] != 0.f || light[10] != 1.f) return false;
    faces[2].world[0][1] += 128.f;
    if (detect(48)) return false;
    faces[2].world[0][1] -= 128.f;
    if (!detect(48)) return false;
    faces[24].world[0][0] += 1.f;
    if (detect(48)) return false;
    faces[24].world[0][0] -= 1.f;
    if (!detect(48)) return false;
    faces[2] = faces[0];
    faces[3] = faces[1];
    return !detect(48);
}

bool grid_matches(const std::vector<float> &packed, const DdgiFit &fit, const std::array<float, 3> &point) {
    std::array<bool, DDGI_FIT_LAMPS> present{};
    const int lamps = static_cast<int>(packed[1]);
    const int cell_width = static_cast<int>(packed[0]);
    if (!cell_width) return false;
    std::array<int, 3> cell{};
    bool inside = true;
    for (int axis = 0; axis < 3; ++axis) {
        cell[axis] = static_cast<int>(std::floor(point[axis] / static_cast<float>(cell_width)) - packed[4 + axis]);
        inside &= cell[axis] >= 0 && cell[axis] < static_cast<int>(packed[8 + axis]);
    }
    if (inside) {
        const int row = DDGI_LAMP_GRID_META + lamps * DDGI_LAMP_GRID_STRIDE + cell[0] +
                        static_cast<int>(packed[8]) * (cell[1] + static_cast<int>(packed[9]) * cell[2]);
        const int offset = 4 * static_cast<int>(packed[11]) + 2 * static_cast<int>(packed[4 * row]);
        const int length = static_cast<int>(packed[4 * row + 1]);
        float previous = INFINITY;
        for (int index = 0; index < length; ++index) {
            const int lamp = static_cast<int>(packed[offset + index * 2]);
            const float upper = packed[offset + index * 2 + 1];
            if (lamp < 0 || lamp >= lamps || upper > previous || present[lamp]) return false;
            present[lamp] = true;
            previous = upper;
            float distance2 = 0.0f;
            for (int axis = 0; axis < 3; ++axis) {
                const float delta = point[axis] - fit.lamp[lamp].position[axis];
                distance2 += delta * delta;
            }
            const float size = fit.lamp[lamp].size;
            if (upper < fit.lamp[lamp].power / (distance2 + size * size)) return false;
        }
    }
    for (int lamp = 0; lamp < lamps; ++lamp) {
        float distance2 = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
            const float delta = point[axis] - fit.lamp[lamp].position[axis];
            distance2 += delta * delta;
        }
        if (distance2 < DDGI_FIT_REACH * DDGI_FIT_REACH && !present[lamp]) return false;
    }
    return true;
}

} // namespace

int main() {
    if (!luminous_surfaces() || !exit_pad() || !reflected_light()) {
        std::cerr << "invalid emitter selection, grid range or exit pad light\n";
        return 1;
    }
    DdgiFit fit{};
    std::vector<float> packed(32768 * 4);
    if (psx_ddgi_pack_lamp_grid(packed.data(), 32768, &fit) != DDGI_LAMP_GRID_META ||
        psx_ddgi_pack_lamp_grid(packed.data(), 16, &fit) != 0 ||
        psx_ddgi_append_lamp_weights(packed.data(), DDGI_LAMP_GRID_META, 32768) != DDGI_LAMP_GRID_META) return 1;
    for (int hz : {50, 60}) {
        for (uint32_t end : {0u, static_cast<uint32_t>(16 * hz)}) {
            const float previous = psx_ddgi_emitter_phase(end - 1u, hz, 0.0f);
            const float interpolated = psx_ddgi_emitter_phase(end, hz, 1.0f);
            if (std::abs(std::sin(previous) - std::sin(interpolated)) > 1e-6f ||
                std::abs(std::cos(previous) - std::cos(interpolated)) > 1e-6f) return 1;
        }
    }
    fit.lamps = 5;
    for (int lamp = 0; lamp < fit.lamps; ++lamp) {
        fit.lamp[lamp].position[0] = 2700.0f * static_cast<float>(lamp) - 8000.0f;
        fit.lamp[lamp].position[1] = -1427.0f * static_cast<float>(lamp);
        fit.lamp[lamp].position[2] = 2104.0f * static_cast<float>(lamp + 1);
        fit.lamp[lamp].power = lamp == 4 ? 0.0f : 400000.0f * static_cast<float>(lamp + 1);
        fit.lamp[lamp].size = 400.0f;
    }
    const int used = psx_ddgi_pack_lamp_grid(packed.data(), 32768, &fit);
    if (used <= 15 || packed[1] != 4.0f) return 1;
    for (int x = -23000; x <= 18000; x += 527)
        for (int y = -18000; y <= 13000; y += 1327)
            if (!grid_matches(packed, fit, {static_cast<float>(x), static_cast<float>(y), 4100.0f})) {
                std::cerr << "a local list lost a reachable lamp or understated its maximum contribution\n";
                return 1;
            }
    for (const float x : {-4096.125f, -4096.0f, -0.125f, 0.0f, 4095.875f, 4096.0f})
        if (!grid_matches(packed, fit, {x, -4096.0f, 8192.0f})) return 1;

    const int lists = static_cast<int>(packed[11]), entries = static_cast<int>(packed[3]);
    const int start = used + 2, end = start + 2 * entries;
    if (entries <= 0 || end >= 32768 || lists + (entries + 1) / 2 != used) return 1;
    packed[4 * used] = 17.0f;
    packed[4 * start - 1] = 23.0f;
    packed[4 * end] = 29.0f;
    const auto original = packed;
    if (psx_ddgi_append_lamp_weights(packed.data(), start, end - 1) != start || packed != original) return 1;
    if (psx_ddgi_append_lamp_weights(packed.data(), start, end) != end || packed[7] != static_cast<float>(start) ||
        psx_ddgi_append_lamp_weights(packed.data(), end, 32768) != end || packed[4 * end] != 29.0f) return 1;
    for (int i = 0; i < start * 4; ++i)
        if (i != 7 && packed[i] != original[i]) return 1;
    for (int i = 0; i < entries; ++i) {
        const int lamp = static_cast<int>(original[4 * lists + 2 * i]);
        const int base = DDGI_LAMP_GRID_META + lamp * DDGI_LAMP_GRID_STRIDE;
        if (std::memcmp(packed.data() + 4 * (start + 2 * i), original.data() + 4 * base, 8 * sizeof(float))) return 1;
    }

    fit.lamp[0].position[0] = -3.0e9f;
    fit.lamp[1].position[0] = 3.0e9f;
    const int fallback = psx_ddgi_pack_lamp_grid(packed.data(), 1024, &fit);
    if (fallback != 15 || packed[0] != 0.0f || packed[1] != 4.0f || packed[7] != 0.0f ||
        psx_ddgi_append_lamp_weights(packed.data(), fallback, 32768) != fallback) return 1;
    return 0;
}
