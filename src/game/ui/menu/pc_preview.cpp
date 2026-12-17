#include "game/ui/menu/menu.h"
#include "game/ui/menu/pc_page.h"
#include "gpu_ws_hud_scale.h"

namespace disruptor::menu {
namespace pc {
namespace {
constexpr ImU32 white = IM_COL32(232, 237, 236, 255), amber = IM_COL32(252, 193, 78, 255);
constexpr ImU32 muted = IM_COL32(155, 171, 182, 255), border = IM_COL32(69, 83, 98, 255);
constexpr ImU32 active = IM_COL32(137, 224, 153, 255), dark = IM_COL32(10, 14, 20, 255);

struct Advice {
    std::string_view key, description, tip{};
};
constexpr Advice descriptions[] = {
    {"fullscreen", "PLAY IN A WINDOW OR USE THE WHOLE SCREEN"},
    {"resolution", "CHANGES WINDOW SIZE OR FULLSCREEN RESOLUTION"},
    {"aspect_ratio", "WIDER RATIOS SHOW MORE AT THE SIDES"},
    {"frame_unlock", "UPDATES GAMEPLAY UP TO 60 TIMES A SECOND"},
    {"frame_interpolation", "ADDS VISUAL FRAMES BETWEEN GAME UPDATES"},
    {"frame_interpolation_fps", "SETS THE DISPLAY TARGET WITHOUT SPEEDING UP PLAY"},
    {"vsync", "SYNCS THE FRAME WITH YOUR SCREEN TO AVOID TEARING"},
    {"supersampling", "RENDERS MORE PIXELS BEFORE SCALING TO THE WINDOW", "START AT 4X\nTRY 8X IF FPS IS STABLE"},
    {"dynamic_resolution", "LOWERS THE INTERNAL SCALE WHEN THE GPU IS BUSY", "ONLY FOR INTEGRATED OR LOW END GPUS"},
    {"field_of_view", "HORIZONTAL VIEW AT 4 BY 3", "103 FOR THE WIDEST VIEW"},
    {"camera_sway", "HOW MUCH THE VIEW MOVES WHEN WALKING"},
    {"hud_scale", "CHANGES HEALTH AND AMMO SIZE IN WIDESCREEN", "50% IN WIDESCREEN"},
    {"texture_filtering", "CHOOSE SHARP OR SMOOTH TEXTURES", "NEAREST FOR SHARP PIXELS\nXBR FOR SMOOTHER EDGES\nOTHER FILTERS CAN LOOK BLOCKY"},
    {"multisampling", "SMOOTHS JAGGED EDGES AND COSTS GPU TIME", "OFF OR 2X MSAA\n4X AND 8X COST MUCH MORE"},
    {"draw_distance", "DRAWS DISTANT WALLS AND OBJECTS EARLIER", "1.25X FOR A LONGER VIEW"},
    {"enhanced_skyboxes", "SWITCHES BETWEEN DISC ART AND ENHANCED SKIES"},
    {"facing_sprites", "TURNS SPRITES TOWARD THE CAMERA AT THE EDGES"},
    {"ambient_occlusion", "DARKENS CORNERS AND CONTACT POINTS"},
    {"occlusion_reach", "SETS HOW FAR CORNER SHADING EXTENDS"},
    {"occlusion_strength", "SETS HOW DARK CORNER SHADING LOOKS"},
    {"dynamic_shadows", "LAMPS AND SUNLIGHT CAST SHADOWS"},
    {"shot_lights", "SHOTS AND BLASTS LIGHT NEARBY SURFACES"},
    {"renderer", "CHANGES THE GRAPHICS BACKEND ON RESTART"},
    {"master_volume", "ADJUSTS ALL GAME AUDIO"},
    {"music_volume", "ADJUSTS THE SOUNDTRACK"},
    {"sound_volume", "ADJUSTS SHOTS AND OTHER SOUND EFFECTS"},
    {"bass_cut", "REDUCED SOFTENS LOW FREQUENCIES"},
    {"mute_in_background", "MUTES AUDIO WHEN SWITCHING WINDOWS"},
    {"muted", "SILENCES AUDIO WITHOUT CHANGING VOLUME"},
    {"modern_controls", "MODERN USES WASD AND MOUSE BUTTONS"},
    {"stick_layout", "CHOOSE WHICH STICK TURNS THE VIEW"},
    {"look_speed", "CHANGES HOW QUICKLY THE CAMERA TURNS"},
    {"look_deadzone", "IGNORES SMALL MOVEMENTS OF THE LOOK STICK"},
    {"deadzone", "IGNORES SMALL MOVEMENTS OF THE MOVEMENT STICK"},
    {"invert_look", "PUSH FORWARD TO LOOK DOWN"},
    {"analog_movement", "TILT THE STICK GENTLY TO WALK"},
    {"vibration", "FEEL SHOTS AND IMPACTS ON A CONTROLLER"},
    {"horizontal_sensitivity", "CHANGES HOW FAST THE MOUSE TURNS THE VIEW"},
    {"vertical_sensitivity", "CHANGES HOW FAST YOU LOOK UP AND DOWN"},
    {"invert_horizontal", "REVERSES LEFT AND RIGHT"},
    {"invert_vertical", "REVERSES UP AND DOWN"},
    {"crosshair_shape", "CHOOSE THE SHAPE OF THE CENTRE MARK"},
    {"crosshair_size", "ADJUST THE SIZE OF THE CENTRE MARK"},
    {"crosshair_colour", "CHOOSE THE COLOUR OF THE CENTRE MARK"},
    {"crosshair_opacity", "ADJUST HOW VISIBLE THE CENTRE MARK IS"},
    {"impact_size", "ADJUST THE SIZE OF THE IMPACT RING"},
    {"impact_colour", "CHOOSE THE COLOUR OF THE IMPACT RING"},
    {"impact_opacity", "ADJUST HOW VISIBLE THE IMPACT RING IS"},
    {"achievements", "TRACK YOUR RETROACHIEVEMENTS PROGRESS"},
    {"achievements_encore", "EARN UNLOCKED ACHIEVEMENTS AGAIN"},
    {"achievements_unofficial", "INCLUDE UNOFFICIAL ACHIEVEMENTS"},
    {"achievements_sound", "PLAY A SOUND WHEN YOU UNLOCK AN ACHIEVEMENT"},
    {"achievements_popups", "SHOW A MESSAGE WHEN YOU UNLOCK AN ACHIEVEMENT"},
    {"achievements_popup_time", "HOW LONG NOTIFICATIONS STAY ON SCREEN"},
    {"achievements_corner", "CHOOSE WHERE NOTIFICATIONS APPEAR"},
    {"achievements_progress", "SHOW PROGRESS TOWARDS AN ACHIEVEMENT"},
};

Advice advice_for(const Row &row, std::string_view key, int selected) {
    Advice info{key, row.help, {}};
    for (const auto &item : descriptions)
        if (item.key == key) {
            info = item;
            break;
        }
    if (key == "texture_filtering") {
        constexpr std::string_view filters[] = {
            "KEEPS EACH TEXEL SHARP\nDISTANT EDGES MAY SHIMMER", "BLENDS ADJACENT PIXELS FOR A SOFTER IMAGE UP CLOSE",
            "BLENDS LEVELS OF DETAIL TO REDUCE DISTANT SHIMMER", "KEEPS SLOPING FLOORS SHARP\nHIGHER LEVELS COST MORE",
            "SMOOTHS DIAGONALS WHILE KEEPING PIXEL ART SHARP"};
        info.description = filters[selected == 7 ? 4 : std::min(selected, 3)];
    } else if (key == "multisampling" && selected > 0)
        info.description = selected <= 3 ? "MSAA SMOOTHS POLYGON EDGES" : "SSAA ALSO SMOOTHS TEXTURES AND CUTOUTS";
    else if (key == "fullscreen") {
        constexpr std::string_view modes[] = {"USE A RESIZABLE WINDOW", "BORDERLESS USES YOUR DESKTOP SIZE",
                                              "USE A DEDICATED DISPLAY MODE"};
        info.description = modes[selected];
    } else if (key == "vsync") {
        constexpr std::string_view modes[] = {"SYNC ONLY WHEN THE GPU KEEPS UP", "SHOW EACH FRAME AS SOON AS IT IS READY",
                                              "SYNCS THE FRAME WITH YOUR SCREEN TO AVOID TEARING"};
        info.description = modes[selected];
    } else if (key == "bass_cut") {
        constexpr std::string_view modes[] = {"KEEPS THE MOST BASS", "REDUCED SOFTENS LOW FREQUENCIES",
                                              "FILTERS DEEP BASS FOR SMALL SPEAKERS"};
        info.description = modes[selected];
    } else if (key == "hide_mouse_cursor" && !selected)
        info.description = "HIDES THE CURSOR WHEN USING A CONTROLLER";
    else if (key == "modern_controls" && !selected)
        info.description = "CLASSIC USES THE ORIGINAL KEY LAYOUT";
    else if (key == "stick_layout") {
        constexpr std::string_view layouts[] = {"LEFT STICK MOVES AND TURNS", "LEFT STICK MOVES\nRIGHT STICK LOOKS",
                                                "RIGHT STICK MOVES\nLEFT STICK LOOKS"};
        info.description = layouts[selected];
    }
    return info;
}

int shown(const Row &row, int selected, const char *key) {
    const Option *option = find_option(key);
    return row.option == option ? selected : value(*option);
}

void outline(ImDrawList *draw, Box box, ImU32 colour, int thickness = 1) {
    draw->AddRect({float(box.x), float(box.y)}, {float(box.x + box.w), float(box.y + box.h)}, colour, 0.f, float(thickness));
}

void viewport(ImDrawList *draw, Box box, int scale, const Row &row, int selected, bool hud) {
    const int aspect = shown(row, selected, "video.aspect_ratio");
    constexpr float ratios[] = {4.f / 3, 16.f / 9, 21.f / 9, 32.f / 9};
    const float ratio = aspect == 4 ? float(page.width) / page.height : ratios[aspect];
    int h = std::max(1, int(std::min(float(box.h - 4 * scale), float(box.w - 4 * scale) / std::clamp(ratio, .1f, 32.f / 9))));
    const int w = std::max(1, int(h * std::clamp(ratio, .1f, 32.f / 9)));
    const int left = box.x + (box.w - w) / 2, top = box.y + (box.h - h) / 2;
    Box screen{left, top, w, h};
    rect(draw, screen, IM_COL32(22, 31, 42, 255));
    outline(draw, screen, muted, scale);
    if (!hud) {
        const int standard = std::min(w, 4 * h / 3);
        if (standard < w) {
            const int side = (w - standard) / 2;
            for (int x : {left + 1, left + w - side})
                rect(draw, {x, top + 1, side - 1, h - 2}, IM_COL32(55, 78, 87, 255));
            line(draw, screen, printed(*find_option("video.aspect_ratio"), 0), scale, white, 1);
        } else
            line(draw, screen, printed(*row.option, selected), scale, white, 1);
        return;
    }
    auto widget = [&](int32_t x, int32_t y, int32_t width, int32_t height, ImU32 ink) {
        if (aspect != 0) psx_ws_hud_scale_rect(&x, &y, &width, &height, w, h, 1, 1, selected);
        Box mark{left + x, top + y, width, height};
        rect(draw, mark, ink);
        rect(draw, {mark.x + scale, mark.y + scale, std::max(1, mark.w - 2 * scale), std::max(1, mark.h - 2 * scale)}, dark);
        rect(draw,
             {mark.x + 2 * scale, mark.y + 2 * scale, std::max(1, (mark.w - 4 * scale) * 3 / 4), std::max(1, mark.h - 4 * scale)},
             ink);
    };
    widget(w * 42 / 100, h / 11, w * 16 / 100, h / 9, active);
    widget(w / 16, h * 4 / 5, w / 7, h / 8, white);
    widget(w * 13 / 16, h * 4 / 5, w / 9, h / 8, IM_COL32(126, 199, 254, 255));
    rect(draw, {left + w / 2 - scale, top + h / 2 - scale, scale * 2, scale * 2}, white);
}

void aim(ImDrawList *draw, Box box, const Row &row, int selected) {
    const auto get = [&](const char *key) { return shown(row, selected, key); };
    const crosshair::Style sight{get("disruptor.crosshair_shape"), get("disruptor.crosshair_size"), get("disruptor.crosshair_colour"),
                                 get("disruptor.crosshair_opacity")};
    const crosshair::ImpactStyle ring{get("disruptor.impact_size"), get("disruptor.impact_colour"), get("disruptor.impact_opacity")};
    ImVec2 min(float(box.x), float(box.y)), max(float(box.x + box.w), float(box.y + box.h));
    draw->AddRectFilledMultiColor(min, max, IM_COL32(38, 47, 51, 255), IM_COL32(38, 47, 51, 255), IM_COL32(121, 132, 137, 255),
                                  IM_COL32(121, 132, 137, 255));
    const ImVec2 middle(box.x + box.w * .5f, box.y + box.h * .42f);
    if (get("disruptor.crosshair") && get("disruptor.vertical_look") && get("disruptor.mouse_aim")) {
        crosshair::draw(draw, middle, page.height, sight);
        if (get("disruptor.impact_indicator")) {
            const crosshair::Impact impact{0.f, box.h * .32f / page.height, true};
            crosshair::draw_impact(draw, middle, page.width, page.height, sight, ring, impact);
        }
    } else
        line(draw, box, "OFF", std::max(1, box.h / 64), white, 1);
    outline(draw, box, border);
}

// Relative work for this feature, not utilization. Reference scene: Rooftops at 1080p on OpenGL.
enum class Cost { hidden = -2, variable, off, lowest, low, moderate, high, very_high };

struct Costs {
    Cost gpu = Cost::hidden;
    Cost cpu = Cost::hidden;
};

Costs rendering_cost(const Row &row, std::string_view key, int selected) {
    if (key == "frame_interpolation" || key == "frame_interpolation_fps") {
        if (!shown(row, selected, "video.frame_interpolation")) return {Cost::off, Cost::off};
        const int fps = shown(row, selected, "video.frame_interpolation_fps");
        if (!fps) return {Cost::variable, Cost::variable};
        // Each extra presentation matches geometry on the CPU and draws the scene again on the GPU.
        if (fps <= 60) return {Cost::low, Cost::low};
        if (fps <= 120) return {Cost::moderate, Cost::moderate};
        if (fps <= 165) return {Cost::high, Cost::moderate};
        if (fps <= 240) return {Cost::very_high, Cost::high};
        return {Cost::very_high, Cost::very_high};
    }
    if (key == "supersampling") {
        // The scale starts at index zero for 1x. The pixel count grows with the square of the scale.
        if (selected == 0) return {Cost::lowest};
        if (selected == 1) return {Cost::low};
        if (selected <= 3) return {Cost::moderate};
        return {selected <= 5 ? Cost::high : Cost::very_high};
    }
    if (key == "multisampling") {
        // Off, then 2x/4x/8x MSAA and 2x/4x/8x SSAA.
        constexpr Cost samples[] = {Cost::off, Cost::low, Cost::moderate, Cost::high, Cost::moderate, Cost::high, Cost::very_high};
        return {samples[selected]};
    }
    // Nearest 0.37 ms, bilinear 0.62, trilinear 0.81, anisotropic 0.84-0.93, xBR 0.76 in the 4x draw pass.
    if (key == "texture_filtering") return {selected == 0 ? Cost::lowest : selected == 1 ? Cost::moderate : Cost::high};
    if (key == "ambient_occlusion") return {selected ? Cost::low : Cost::off};
    if (key == "dynamic_shadows") return {selected ? Cost::moderate : Cost::off};
    return {};
}

}  // namespace

int paragraph(ImDrawList *draw, Box area, int scale, std::string_view text, ImU32 colour) {
    text = local(text);
    if (text.empty() || area.h < 8) return 0;
    for (int size = scale; size >= 1; --size) {
        auto remaining = text;
        std::array<std::string_view, 12> lines{};
        std::array<bool, 12> hard_break{};
        int count = 0;
        while (!remaining.empty() && count < int(lines.size()) && (count + 1) * 10 * size <= area.h) {
            int pixels = 0;
            size_t end = 0;
            for (char ch : remaining) {
                if (ch == '\n') break;
                pixels += measure(std::string_view(&ch, 1)) * size;
                if (pixels > area.w) break;
                ++end;
            }
            if (!end) break;
            hard_break[count] = end < remaining.size() && remaining[end] == '\n';
            if (end < remaining.size() && !hard_break[count]) {
                const auto space = remaining.rfind(' ', end);
                if (space != std::string_view::npos && space) end = space;
            }
            lines[count++] = remaining.substr(0, end);
            remaining.remove_prefix(end + (hard_break[count - 1] ? 1 : 0));
            while (!remaining.empty() && remaining.front() == ' ')
                remaining.remove_prefix(1);
        }
        if (!remaining.empty() && size > 1) continue;
        // Rebalance adjacent lines without adding a row or splitting a word.
        for (int i = count - 1; i > 0; --i) {
            if (hard_break[i - 1]) continue;
            auto &left = lines[i - 1];
            auto &right = lines[i];
            while (true) {
                const auto split = left.rfind(' ');
                if (split == std::string_view::npos || split == 0) break;
                const auto shorter = left.substr(0, split);
                const std::string_view longer(left.data() + split + 1, right.data() + right.size());
                if (measure(longer) * size > area.w || measure(longer) >= measure(left)) break;
                left = shorter;
                right = longer;
            }
        }
        for (int i = 0; i < count; ++i)
            line(draw, {area.x, area.y + i * 10 * size, area.w, 10 * size}, lines[i], size, colour);
        return count * 10 * size;
    }
    return 0;
}
void sticks_panel(ImDrawList *draw, Box box, int scale, const Row &row, int selected) {
    const auto layout = static_cast<sticks::Layout>(shown(row, selected, "disruptor.stick_layout"));
    const int r = std::min(box.h / 2 - 7 * scale, box.w / 5);
    if (r <= 0) return;
    for (int stick = 0; stick < 2; ++stick) {
        const bool look = layout == sticks::Layout::southpaw ? stick == 0 : stick == 1;
        const bool unused = layout == sticks::Layout::classic && stick == 1;
        const int percent = shown(row, selected, look ? "disruptor.look_deadzone" : "controller.deadzone");
        const float zone = (look ? percent / 100.f : psx_input_deadzone() / 32767.f);
        const int centre_x = box.x + box.w * (1 + 2 * stick) / 4, centre_y = box.y + r + scale;
        const ImVec2 centre{float(centre_x), float(centre_y)};
        const int horizontal = page.axes[stick * 2], vertical = page.axes[stick * 2 + 1];
        const float dx = std::clamp(horizontal / 32767.f, -1.f, 1.f), dy = std::clamp(vertical / 32767.f, -1.f, 1.f);
        const bool radial = look || shown(row, selected, "disruptor.analog_movement");
        const bool classic = layout == sticks::Layout::classic;
        const bool in_zone = (radial && !classic ? std::hypot(dx, dy) : std::max(std::abs(dx), std::abs(dy))) <= zone;
        const float distance = std::max(1.f, std::hypot(dx, dy));
        ImVec2 dot(centre.x + dx * r / distance, centre.y + dy * r / distance);
        if (!unused) {
            const int radius = int(std::lround(zone * r));
            if (radius > 0) {
                if (radial && !classic)
                    draw->AddCircleFilled(centre, float(radius), IM_COL32(105, 79, 35, 255));
                else
                    rect(draw, {centre_x - radius, centre_y - radius, 2 * radius, 2 * radius}, IM_COL32(105, 79, 35, 255));
            }
        }
        draw->AddCircle(centre, float(r), unused ? border : muted, 0, float(std::max(1, scale - 1)));
        rect(draw, {centre_x - r, centre_y, r * 2, 1}, border);
        rect(draw, {centre_x, centre_y - r, 1, 2 * r}, border);
        if (page.pad_connected) draw->AddCircleFilled(dot, float(2 * scale + 1), unused ? muted : in_zone ? white : active);
        const std::string label =
            std::string(local(stick ? "RIGHT" : "LEFT")) + "  " + (unused ? std::string(local("OFF")) : std::to_string(percent) + "%");
        line(draw, {centre_x - box.w / 4, box.y + 2 * r + 2 * scale, box.w / 2, box.h - 2 * r - 2 * scale}, label, scale, white, 1);
    }
}
void preview_panel(ImDrawList *draw, Box box, int scale, int step, const Row &row, int selected) {
    if (!row.option) {
        line(draw, {box.x, box.y, box.w, step}, row.label, scale, white);
        paragraph(draw, {box.x, box.y + step, box.w, box.h - step}, scale, row.help, muted);
        return;
    }
    const auto &option = *row.option;
    const auto full = std::string_view(option.key);
    const auto key = full.substr(full.find('.') + 1);
    const auto info = advice_for(row, key, selected);
    const bool aspect = key == "aspect_ratio", hud = key == "hud_scale";
    const bool aiming = key.starts_with("crosshair") || key.starts_with("impact_");
    const bool controller = controller_tab();
    const int pad = std::max(2, step / 6), right = box.x + box.w;
    const int bottom = box.y + box.h - step;
    int y = box.y + pad;
    auto caption = [&](std::string_view text, ImU32 colour) {
        line(draw, {box.x, y, box.w, step}, text, scale, colour);
        y += step;
    };
    auto pair = [&](int at, std::string_view name, std::string_view what, ImU32 tint) {
        const int half = box.w * 43 / 100;
        line(draw, {box.x, at, half, step}, name, scale, muted);
        line(draw, {box.x + half + pad, at, box.w - half - pad, step}, what, scale, tint, 2);
    };
    caption(row.label, white);
    const bool pending = page.picker >= 0 || (page.mode_choice >= 0 && key == "fullscreen") || page.preview == &option;
    pair(y, pending ? "PENDING" : "CURRENT", printed(option, selected), pending ? amber : white);
    y += step + pad;
    rect(draw, {box.x, y, box.w, 1}, border);
    y += pad * 2;
    if (aiming || controller || aspect || hud) {
        const int h = std::min(step * 5, box.w / 2);
        Box area{box.x, y, box.w, h};
        rect(draw, area, dark);
        draw->PushClipRect({float(box.x), float(y)}, {float(right), float(y + h)}, true);
        if (aiming)
            aim(draw, area, row, selected);
        else if (controller)
            sticks_panel(draw, area, scale, row, selected);
        else
            viewport(draw, area, scale, row, selected, hud);
        draw->PopClipRect();
        y += h + pad;
    }
    if (controller)
        caption(page.pad_connected ? page.testing ? "MOVE BOTH STICKS" : "INNER AREA IS THE DEADZONE" : "NO CONTROLLER CONNECTED",
                muted);
    const auto costs = rendering_cost(row, key, selected);
    const int meters = int(costs.cpu != Cost::hidden) + int(costs.gpu != Cost::hidden);
    const int reserve = (!info.tip.empty() ? step * 3 : 0) + meters * 2 * step;
    const int available = bottom - y - reserve - pad * 3;
    y += paragraph(draw, {box.x, y, box.w, available}, scale, info.description, white) + pad * 2;
    auto meter = [&](std::string_view label, Cost level) {
        if (level == Cost::hidden) return;
        constexpr const char *names[] = {"OFF", "LOWEST", "LOW", "MODERATE", "HIGH", "VERY HIGH"};
        if (level == Cost::variable) {
            pair(y, label, "VARIES", muted);
            y += step;
            return;
        }
        pair(y, label, names[int(level)], white);
        y += step + pad;
        const int stride = box.w / 5;
        for (int i = 0; i < 5; ++i)
            rect(draw, {box.x + stride * i, y, stride - scale * 2, scale * 3}, i < int(level) ? muted : border);
        y += step - pad;
    };
    meter("GPU COST", costs.gpu);
    meter("CPU COST", costs.cpu);
    if (!info.tip.empty()) {
        caption("RECOMMENDED", amber);
        paragraph(draw, {box.x, y, box.w, bottom - y}, scale, info.tip, amber);
    }
}
}  // namespace pc
}  // namespace disruptor::menu
