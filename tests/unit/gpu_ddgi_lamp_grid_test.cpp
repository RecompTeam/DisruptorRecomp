#include "gpu_ddgi_lamp_grid.h"

#include <array>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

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
    DdgiFit fit{};
    fit.lamps = 5;
    for (int lamp = 0; lamp < fit.lamps; ++lamp) {
        fit.lamp[lamp].position[0] = 2700.0f * static_cast<float>(lamp) - 8000.0f;
        fit.lamp[lamp].position[1] = -1427.0f * static_cast<float>(lamp);
        fit.lamp[lamp].position[2] = 2104.0f * static_cast<float>(lamp + 1);
        fit.lamp[lamp].power = lamp == 4 ? 0.0f : 400000.0f * static_cast<float>(lamp + 1);
        fit.lamp[lamp].size = 400.0f;
    }
    std::vector<float> packed(32768 * 4);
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

    fit.lamp[0].position[0] = -3.0e9f;
    fit.lamp[1].position[0] = 3.0e9f;
    const int fallback = psx_ddgi_pack_lamp_grid(packed.data(), 1024, &fit);
    if (fallback != 15 || packed[0] != 0.0f || packed[1] != 4.0f) return 1;
    return 0;
}
