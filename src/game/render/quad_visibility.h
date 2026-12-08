#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace disruptor::quad_visibility {

inline constexpr uint32_t kReverseWinding = 0x200u;
inline constexpr uint32_t kSecondTriangle = 0x100u;
inline constexpr uint32_t kBothTriangles = 0x400u;
inline constexpr uint32_t kTwoSided = 0x800u;

inline int64_t signed_area(const std::array<uint32_t, 4> &screen, int first, int second, int third) {
    const auto x = [&screen](int corner) { return static_cast<int16_t>(screen[corner]); };
    const auto y = [&screen](int corner) { return static_cast<int16_t>(screen[corner] >> 16); };
    return int64_t{x(first) - x(second)} * (y(third) - y(second)) -
           int64_t{x(third) - x(second)} * (y(first) - y(second));
}

inline bool retail_rejects(const std::array<uint32_t, 4> &screen, uint32_t flags) {
    if (flags & kTwoSided) return false;
    const int direction = flags & kReverseWinding ? -1 : 1;
    const int64_t first = direction * signed_area(screen, 0, 1, 2);
    const int64_t second = direction * signed_area(screen, 0, 2, 3);
    return flags & kBothTriangles ? first < 0 && second < 0 : flags & kSecondTriangle ? second < 0 : first < 0;
}

enum class EmittedWinding { front, uncertain, back };

// Flooring each coordinate perturbs twice the signed area by at most the two axis spans plus one.
inline int64_t quantization_bound(const std::array<uint32_t, 4> &screen, int first, int second, int third) {
    const int x0 = static_cast<int16_t>(screen[first]), x1 = static_cast<int16_t>(screen[second]),
              x2 = static_cast<int16_t>(screen[third]);
    const int y0 = static_cast<int16_t>(screen[first] >> 16), y1 = static_cast<int16_t>(screen[second] >> 16),
              y2 = static_cast<int16_t>(screen[third] >> 16);
    return std::max({x0, x1, x2}) - std::min({x0, x1, x2}) +
           std::max({y0, y1, y2}) - std::min({y0, y1, y2}) + 1;
}

// Guest culling uses diagonal 0,2, while the emitted triangles share diagonal 1,3.
inline EmittedWinding emitted_winding(const std::array<uint32_t, 4> &screen, uint32_t flags) {
    const int direction = flags & kReverseWinding ? -1 : 1;
    const int64_t first = direction * signed_area(screen, 0, 1, 3);
    const int64_t second = direction * signed_area(screen, 3, 1, 2);
    if (first > 0 || second > 0) return EmittedWinding::front;
    if (first + quantization_bound(screen, 0, 1, 3) > 0 || second + quantization_bound(screen, 3, 1, 2) > 0)
        return EmittedWinding::uncertain;
    return EmittedWinding::back;
}

inline uint32_t culling_flags(const std::array<uint32_t, 4> &screen, uint32_t flags) {
    if (retail_rejects(screen, flags) && emitted_winding(screen, flags) == EmittedWinding::front) return flags ^ kReverseWinding;
    return flags;
}

struct ProjectedCorner { double x, y, depth; };

// Homogeneous winding survives clipping at the camera plane, unlike saturated SXY coordinates.
inline bool front_triangle(ProjectedCorner first, ProjectedCorner second, ProjectedCorner third, int direction) {
    if (first.depth <= 0.0 && second.depth <= 0.0 && third.depth <= 0.0) return false;
    const double positive_x = third.y * second.depth, negative_x = second.y * third.depth;
    const double positive_y = second.x * third.depth, negative_y = third.x * second.depth;
    const double positive_z = third.x * second.y, negative_z = second.x * third.y;
    const double area = direction * (first.x * (positive_x - negative_x) + first.y * (positive_y - negative_y) +
                                     first.depth * (positive_z - negative_z));
    const double magnitude = std::abs(first.x) * (std::abs(positive_x) + std::abs(negative_x)) +
                             std::abs(first.y) * (std::abs(positive_y) + std::abs(negative_y)) +
                             std::abs(first.depth) * (std::abs(positive_z) + std::abs(negative_z));
    return std::isfinite(area) && area > 1e-12 * magnitude;
}

inline bool projected_front(const std::array<ProjectedCorner, 4> &corners, uint32_t flags) {
    const int direction = flags & kReverseWinding ? -1 : 1;
    return front_triangle(corners[0], corners[1], corners[3], direction) ||
           front_triangle(corners[3], corners[1], corners[2], direction);
}

}
