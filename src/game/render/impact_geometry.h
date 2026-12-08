#pragma once

#include "gte_pose.h"
#include "gpu_view_projection.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace disruptor::impact_geometry {

using Vector = std::array<double, 3>;

inline Vector minus(const Vector& left, const Vector& right) {
    return {left[0] - right[0], left[1] - right[1], left[2] - right[2]};
}

inline Vector cross(const Vector& left, const Vector& right) {
    return {left[1] * right[2] - left[2] * right[1], left[2] * right[0] - left[0] * right[2],
            left[0] * right[1] - left[1] * right[0]};
}

inline double dot(const Vector& left, const Vector& right) {
    return left[0] * right[0] + left[1] * right[1] + left[2] * right[2];
}

struct Ray {
    Vector origin{}, step{};
    double reach = 0.0;
};

inline Vector point(const Ray& ray, double time) {
    return {ray.origin[0] + time * ray.step[0], ray.origin[1] + time * ray.step[1], ray.origin[2] + time * ray.step[2]};
}

// The ray parameter is one native projectile substep, not a unit-length distance.
inline std::optional<double> intersect(const Ray& ray, const Vector& a, const Vector& b, const Vector& c, double nearest) {
    if (nearest <= 0.0) return {};
    const Vector end = point(ray, nearest);
    for (int axis = 0; axis < 3; ++axis) {
        if (std::max({a[axis], b[axis], c[axis]}) < std::min(ray.origin[axis], end[axis]) ||
            std::min({a[axis], b[axis], c[axis]}) > std::max(ray.origin[axis], end[axis])) return {};
    }
    const Vector edge = minus(b, a), other = minus(c, a), normal = cross(ray.step, other);
    const double determinant = dot(edge, normal);
    if (std::abs(determinant) < 1e-9) return {};
    const Vector from = minus(ray.origin, a), across = cross(from, edge);
    const double first = dot(from, normal) / determinant;
    const double second = dot(ray.step, across) / determinant;
    if (first < 0.0 || second < 0.0 || first + second > 1.0) return {};
    const double time = dot(other, across) / determinant;
    return time > 0.0 && time <= nearest ? std::optional<double>{time} : std::nullopt;
}

inline Vector world_vertex(uint64_t identity, const GteCameraPose& pose) {
    return {static_cast<double>(static_cast<int16_t>(identity & 0xFFFFu)) + pose.offset[0],
            static_cast<double>(static_cast<int16_t>((identity >> 16) & 0xFFFFu)) + pose.offset[1],
            static_cast<double>(static_cast<int16_t>((identity >> 32) & 0xFFFFu)) + pose.offset[2]};
}

struct Offset { double x, y; };

inline std::optional<Offset> project(const Vector& world, const GteCameraPose& pose, double yaw_units,
                                     int mode = PSX_CAMERA_LEGACY, double half_width = 160.0) {
    if (!pose.focal || !std::isfinite(yaw_units)) return {};
    const Vector relative{world[0] - pose.offset[0], world[1] - pose.offset[1], world[2] - pose.offset[2]};
    Vector camera{};
    for (int row = 0; row < 3; ++row)
        camera[row] = pose.translation[row] + (pose.rotation[row * 3] * relative[0] + pose.rotation[row * 3 + 1] * relative[1] +
                                               pose.rotation[row * 3 + 2] * relative[2]) / 4096.0;
    const double radians = yaw_units * (6.28318530717958647692 / 256.0);
    const double cosine = std::cos(radians), sine = std::sin(radians);
    const double x = camera[0] * cosine + camera[2] * sine, z = camera[2] * cosine - camera[0] * sine;
    if (z <= 1.0) return {};
    const double centre_y = pose.centre_y16 / 65536.0;
    if (mode != PSX_CAMERA_LEGACY) {
        const double pitch = std::atan((centre_y - 120.0) / pose.focal);
        const double physical_half_width=pose.squash_num>0 && pose.squash_den>0
            ? half_width*pose.squash_den/pose.squash_num : half_width;
        const auto lens = psx_camera_projection(pitch, pose.focal, pose.focal, physical_half_width,
                                                psx_camera_compression(mode, physical_half_width, pose.focal));
        const auto projected = psx_camera_project(lens, {x, camera[1], z});
        if (projected.depth <= 1.0 || !std::isfinite(projected.x + projected.y + projected.depth)) return {};
        return Offset{projected.x / projected.depth / 240.0, projected.y / projected.depth / 240.0};
    }
    const Offset offset{pose.focal * x / z / 240.0, (centre_y - 120.0 + pose.focal * camera[1] / z) / 240.0};
    if (!std::isfinite(offset.x) || !std::isfinite(offset.y)) return {};
    return offset;
}

} // namespace disruptor::impact_geometry
