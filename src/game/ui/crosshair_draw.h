#pragma once

#include "game/ui/crosshair_style.h"

#include "imgui.h"

#include <algorithm>
#include <utility>

namespace disruptor::crosshair {

/* The crosshair at `middle` over a picture `height` pixels tall, as the game draws it; `fade` dims it for a greyed setting. */
inline void draw(ImDrawList* list, ImVec2 middle, int height, const Style& asked, float fade = 1.0f) {
    const Style style = clamped(asked);
    const float dot = radius(height, style.size);
    const auto pen = [fade](Rgba colour) { return IM_COL32(colour.r, colour.g, colour.b, static_cast<int>(colour.a * fade)); };
    const ImU32 inner = pen(fill(style)), outer = pen(rim(style));
    switch (static_cast<Shape>(style.shape)) {
    case Shape::plus: {
        const float gap = dot, arm = dot * 3.0f, thick = std::max(1.5f, dot * 0.6f);
        for (const auto& [colour, width] : {std::pair{outer, thick + 2.0f}, std::pair{inner, thick}}) {
            list->AddLine(ImVec2(middle.x - gap - arm, middle.y), ImVec2(middle.x - gap, middle.y), colour, width);
            list->AddLine(ImVec2(middle.x + gap, middle.y), ImVec2(middle.x + gap + arm, middle.y), colour, width);
            list->AddLine(ImVec2(middle.x, middle.y - gap - arm), ImVec2(middle.x, middle.y - gap), colour, width);
            list->AddLine(ImVec2(middle.x, middle.y + gap), ImVec2(middle.x, middle.y + gap + arm), colour, width);
        }
        break;
    }
    case Shape::ring: {
        const float ring = dot * 2.5f, thick = std::max(1.5f, dot * 0.5f);
        list->AddCircle(middle, ring, outer, 0, thick + 2.0f);
        list->AddCircle(middle, ring, inner, 0, thick);
        break;
    }
    case Shape::dot:
        list->AddCircleFilled(middle, dot + 1.0f, outer);
        list->AddCircleFilled(middle, dot, inner);
        break;
    }
}

inline void draw_impact_ring(ImDrawList* list, ImVec2 at, float dot, const ImpactStyle& marker, float fade = 1.0f) {
    const float ring = std::max(2.0f, dot * 1.15f), thickness = std::max(1.0f, dot * 0.45f);
    const auto colour = fill(marker);
    const int alpha = static_cast<int>(colour.a * fade);
    list->AddCircle(at, ring, IM_COL32(0, 0, 0, alpha * 2 / 3), 0, thickness + 1.0f);
    list->AddCircle(at, ring, IM_COL32(colour.r, colour.g, colour.b, alpha), 0, thickness);
}

inline void draw_impact(ImDrawList* list, ImVec2 middle, int width, int height,
                        const Style& asked, const ImpactStyle& marker, const Impact& impact) {
    if (!impact.visible) return;
    const Style style = clamped(asked);
    const float dot = radius(height, style.size), marker_dot = radius(height, marker.size);
    const float ring = std::max(2.0f, marker_dot * 1.15f);
    const float extent = style.shape == static_cast<int>(Shape::plus) ? 4.0f * dot :
                         style.shape == static_cast<int>(Shape::ring) ? 2.5f * dot : dot;
    const ImVec2 offset(impact.x * height, impact.y * height);
    if (std::hypot(offset.x, offset.y) <= extent + ring + 1.0f) return;
    const ImVec2 at(middle.x + offset.x, middle.y + offset.y);
    if (at.x - ring < 0.0f || at.x + ring >= width || at.y - ring < 0.0f || at.y + ring >= height) return;
    draw_impact_ring(list, at, marker_dot, marker);
}

}  // namespace disruptor::crosshair
