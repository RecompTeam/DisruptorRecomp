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
inline constexpr int kImpactFaintest = 10;
static_assert(kShapeCount <= 4 && kColourCount <= 8 && kLargest - kSmallest <= 255 && kOpaque - kImpactFaintest <= 127);

struct Rgba {
    std::uint8_t r, g, b, a;
};

struct Style {
    int shape = 0;
    int size = 100;
    int colour = 0;
    int opacity = 90;
};

struct ImpactStyle {
    int size = 70;
    int colour = 0;
    int opacity = 54;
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

[[nodiscard]] inline ImpactStyle clamped(ImpactStyle style) {
    if (style.colour < 0 || style.colour >= kColourCount) style.colour = 0;
    style.size = std::clamp(style.size, kSmallest, kLargest);
    style.opacity = std::clamp(style.opacity, kImpactFaintest, kOpaque);
    return style;
}

/* Both styles occupy the low 40 bits; the existing impact position occupies bits 40..62. */
[[nodiscard]] inline std::uint64_t packed(const Style& asked, const Impact& impact = {}, const ImpactStyle& asked_marker = {}) {
    const Style style = clamped(asked);
    const ImpactStyle marker = clamped(asked_marker);
    return std::uint64_t{1} << 63 | static_cast<std::uint64_t>(style.shape) |
           static_cast<std::uint64_t>(style.size - kSmallest) << 2 | static_cast<std::uint64_t>(style.colour) << 10 |
           static_cast<std::uint64_t>(style.opacity - kFaintest) << 13 |
           static_cast<std::uint64_t>(marker.size - kSmallest) << 20 | static_cast<std::uint64_t>(marker.colour) << 28 |
           static_cast<std::uint64_t>(marker.opacity - kImpactFaintest) << 31 | packed_impact(impact);
}

[[nodiscard]] inline Style unpacked(std::uint64_t word) {
    return clamped(Style{static_cast<int>(word & 3u), kSmallest + static_cast<int>((word >> 2) & 255u),
                         static_cast<int>((word >> 10) & 7u), kFaintest + static_cast<int>((word >> 13) & 127u)});
}

[[nodiscard]] inline ImpactStyle unpacked_impact_style(std::uint64_t word) {
    return clamped(ImpactStyle{kSmallest + static_cast<int>((word >> 20) & 255u),
                               static_cast<int>((word >> 28) & 7u),
                               kImpactFaintest + static_cast<int>((word >> 31) & 127u)});
}

[[nodiscard]] inline std::uint64_t with_impact(std::uint64_t snapshot, const Impact& impact) {
    constexpr std::uint64_t keep = (std::uint64_t{1} << 63) | ((std::uint64_t{1} << 40) - 1);
    return snapshot ? (snapshot & keep) | packed_impact(impact) : 0;
}

/* The dot's radius in pixels: 3 at 1080 rows, never under 1.5. */
[[nodiscard]] inline float radius(int height, int size_percent) {
    const float plain = std::max(2.0f, std::round(static_cast<float>(height) / 360.0f));
    return std::max(1.5f, plain * static_cast<float>(std::clamp(size_percent, kSmallest, kLargest)) / 100.0f);
}

[[nodiscard]] inline Rgba colour_with_opacity(int index, int opacity) {
    Rgba colour = kColours[static_cast<std::size_t>(index)];
    colour.a = static_cast<std::uint8_t>(std::lround(255.0 * opacity / 100.0));
    return colour;
}

[[nodiscard]] inline Rgba fill(const Style& style) {
    const Style kept = clamped(style);
    return colour_with_opacity(kept.colour, kept.opacity);
}

[[nodiscard]] inline Rgba fill(const ImpactStyle& style) {
    const ImpactStyle kept = clamped(style);
    return colour_with_opacity(kept.colour, kept.opacity);
}

/* The dark rim under the fill, a little fainter than it. */
[[nodiscard]] inline Rgba rim(const Style& style) {
    return Rgba{0, 0, 0, static_cast<std::uint8_t>(fill(style).a * 2 / 3)};
}

}  // namespace disruptor::crosshair
