#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace disruptor::crosshair {

enum class Shape : int { dot = 0, plus = 1, ring = 2 };

inline constexpr int kShapeCount = 3;
inline constexpr int kColourCount = 5;
inline constexpr int kSmallest = 50, kLargest = 300;  /* size in percent of the plain dot */
inline constexpr int kFaintest = 20, kOpaque = 100;    /* opacity in percent */

struct Rgba {
    std::uint8_t r, g, b, a;
};

struct Style {
    int shape = 0;
    int size = 100;
    int colour = 0;
    int opacity = 90;
};

struct Impact {
    float x = 0.0f, y = 0.0f; // offset in units of a height
    bool visible = false;
};

// The cached layer is in drawable pixels; a letterboxed picture's offset needs its own vertical extent.
[[nodiscard]] inline Impact in_drawable(Impact impact, int picture_width, int picture_height, int drawable_height) {
    if (!impact.visible || picture_width <= 0 || picture_height <= 0 || drawable_height <= 0 || picture_height > drawable_height) return {};
    const float half_width = static_cast<float>(picture_width) / (2.0f * picture_height);
    if (!std::isfinite(impact.x) || !std::isfinite(impact.y) || std::abs(impact.x) >= half_width || std::abs(impact.y) >= 0.5f) return {};
    const float scale = static_cast<float>(picture_height) / drawable_height;
    impact.x *= scale;
    impact.y *= scale;
    return impact;
}

inline constexpr float kImpactUnits = 1024.0f;

[[nodiscard]] inline std::uint64_t packed_impact(const Impact& impact) {
    if (!impact.visible || !std::isfinite(impact.x) || !std::isfinite(impact.y) ||
        std::abs(impact.x) >= 2.0f || std::abs(impact.y) >= 0.5f) return 0;
    const auto encode = [](float value, int bias) {
        return static_cast<std::uint64_t>(std::clamp(static_cast<int>(std::lround(value * kImpactUnits)) + bias, 0, 2 * bias - 1));
    };
    return (std::uint64_t{1} << 62) | (encode(impact.x, 2048) << 40) | (encode(impact.y, 512) << 52);
}

[[nodiscard]] inline Impact unpacked_impact(std::uint64_t word) {
    if (!(word & (std::uint64_t{1} << 62))) return {};
    return {(static_cast<int>((word >> 40) & 4095u) - 2048) / kImpactUnits,
            (static_cast<int>((word >> 52) & 1023u) - 512) / kImpactUnits, true};
}

/* White, green, red, yellow, cyan: the launcher's list, in its order. */
inline constexpr std::array<Rgba, kColourCount> kColours{{
    {255, 255, 255, 255}, {80, 255, 80, 255}, {255, 70, 60, 255}, {255, 230, 60, 255}, {70, 230, 255, 255}}};

/* A value outside its range takes the default, as a hand-edited file may hold one. */
[[nodiscard]] inline Style clamped(Style style) {
    if (style.shape < 0 || style.shape >= kShapeCount) style.shape = 0;
    if (style.colour < 0 || style.colour >= kColourCount) style.colour = 0;
    style.size = std::clamp(style.size, kSmallest, kLargest);
    style.opacity = std::clamp(style.opacity, kFaintest, kOpaque);
    return style;
}

/* A style in one word another thread can take whole; 0 is no crosshair. */
[[nodiscard]] inline std::uint64_t packed(const Style& asked, const Impact& impact = {}) {
    const Style style = clamped(asked);
    return std::uint64_t{1} << 63 | static_cast<std::uint64_t>(style.shape) | static_cast<std::uint64_t>(style.size) << 8 |
           static_cast<std::uint64_t>(style.colour) << 24 | static_cast<std::uint64_t>(style.opacity) << 32 | packed_impact(impact);
}

[[nodiscard]] inline Style unpacked(std::uint64_t word) {
    return clamped(Style{static_cast<int>(word & 0xFFu), static_cast<int>((word >> 8) & 0xFFFFu),
                         static_cast<int>((word >> 24) & 0xFFu), static_cast<int>((word >> 32) & 0xFFu)});
}

/* The dot's radius in pixels: 3 at 1080 rows, never under 1.5. */
[[nodiscard]] inline float radius(int height, int size_percent) {
    const float plain = std::max(2.0f, std::round(static_cast<float>(height) / 360.0f));
    return std::max(1.5f, plain * static_cast<float>(std::clamp(size_percent, kSmallest, kLargest)) / 100.0f);
}

[[nodiscard]] inline Rgba fill(const Style& style) {
    const Style kept = clamped(style);
    Rgba colour = kColours[static_cast<std::size_t>(kept.colour)];
    colour.a = static_cast<std::uint8_t>(std::lround(255.0 * kept.opacity / 100.0));
    return colour;
}

/* The dark rim under the fill, a little fainter than it. */
[[nodiscard]] inline Rgba rim(const Style& style) {
    return Rgba{0, 0, 0, static_cast<std::uint8_t>(fill(style).a * 2 / 3)};
}

}  // namespace disruptor::crosshair
