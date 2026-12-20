#include "game/ui/menu/menu.h"
#include "game/ui/menu/pc_page.h"
#include "imgui_internal.h"
#include <memory>

namespace disruptor::menu {
namespace pc {
static std::string disc_label(const std::string &path) {
    if (path.empty()) return "ENGLISH";
    const auto name = upper(utf8(fs::u8path(path).stem()));
    const auto first = name.starts_with("DISRUPTOR ") ? name.find_first_not_of(' ', 9) : name.find_first_not_of(' ');
    if (first == std::string::npos) return "DISC";
    return name.substr(first, name.find_last_not_of(' ') - first + 1);
}

constexpr ImU32 white = IM_COL32(232, 237, 236, 255), yellow = IM_COL32(255, 244, 20, 255);
constexpr ImU32 muted = IM_COL32(154, 167, 174, 255), red = IM_COL32(255, 91, 70, 255), inactive = IM_COL32(116, 126, 133, 255);
constexpr ImU32 rule = IM_COL32(64, 74, 79, 255), hover = IM_COL32(46, 54, 60, 255), selected = IM_COL32(65, 59, 25, 255);
constexpr ImU32 dark = IM_COL32(10, 14, 20, 255), face = IM_COL32(30, 36, 43, 240), press = IM_COL32(99, 84, 31, 255);

// The two game contexts can use different small-font palettes. Keep registered textures alive until backend shutdown.
struct Atlas {
    state_screen::Font font;
    std::array<Box, 64> ink{};
    ImTextureData texture;
    int title_width = 0;
    std::string title;
    explicit Atlas(const state_screen::Font &source, std::string_view word) : font(source), title(word) {
        const auto raster = pause_title::compose(title);
        title_width = raster.wide;
        texture.Create(ImTextureFormat_RGBA32, std::max(256, title_width), 48);
        std::memset(texture.Pixels, 0, texture.GetSizeInBytes());
        auto pixel = [&](int x, int y, ImU32 colour) { std::memcpy(texture.Pixels + 4 * (y * texture.Width + x), &colour, 4); };
        for (int glyph = 0; glyph < 64; ++glyph) {
            int left = 8, top = 8, right = 0, bottom = 0;
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    const auto nibble = font.glyphs[glyph * 64 + y * 8 + x];
                    const unsigned entry = font.palette[nibble];
                    if (!nibble || !(entry & 32767)) continue;
                    left = std::min(left, x);
                    right = std::max(right, x + 1);
                    top = std::min(top, y);
                    bottom = std::max(bottom, y + 1);
                    const auto tone = [](unsigned value) { return int((value & 31) * 255 / 31); };
                    pixel((glyph % 16) * 12 + x + 1, (glyph / 16) * 8 + y,
                          IM_COL32(tone(entry), tone(entry >> 5), tone(entry >> 10), 255));
                }
            if (right > left) ink[glyph] = {left, top, right - left, bottom - top};
        }
        // A colon is missing from the in-game small font.
        for (int y : {1, 2, 4, 5})
            for (int x : {1, 2})
                pixel(198 + x, y, IM_COL32_WHITE);
        for (int y = 0; y < pause_title::kHeight; ++y)
            for (int x = 0; x < title_width; ++x) {
                const int level = pause_title::kRed[raster.rows[y][x]];
                if (level) pixel(x, y + 33, IM_COL32(level, 0, 0, 255));
            }
        ImGui::RegisterUserTexture(&texture);
    }
    void image(ImDrawList *draw, int x, int y, int u, int v, int w, int h, int scale, ImU32 tint) {
        const float tw = float(texture.Width), th = float(texture.Height);
        draw->AddImage(texture.GetTexRef(), {float(x), float(y)}, {float(x + w * scale), float(y + h * scale)}, {u / tw, v / th},
                       {(u + w) / tw, (v + h) / th}, tint);
    }
};
std::vector<std::unique_ptr<Atlas>> atlases;
Atlas *atlas = nullptr;
void font_for_page() {
    if (!page.font_dirty && atlas) return;
    page.font_dirty = false;
    const auto title = local("OPTIONS");
    for (auto &item : atlases)
        if (item->font.glyphs == page.font.glyphs && item->font.palette == page.font.palette && item->title == title) {
            atlas = item.get();
            return;
        }
    atlas = atlases.emplace_back(std::make_unique<Atlas>(page.font, title)).get();
}
void rect(ImDrawList *draw, Box box, ImU32 colour) {
    if (box.w > 0 && box.h > 0)
        draw->AddRectFilled({float(box.x), float(box.y)}, {float(box.x + box.w), float(box.y + box.h)}, colour);
}
void frame(ImDrawList *draw, Box box, int edge) {
    rect(draw, box, IM_COL32(12, 16, 22, 224));
    for (auto shade : {IM_COL32(123, 130, 130, 255), IM_COL32(34, 40, 44, 255), IM_COL32(74, 82, 85, 255)}) {
        rect(draw, {box.x, box.y, box.w, edge}, shade);
        rect(draw, {box.x, box.y + box.h - edge, box.w, edge}, shade);
        rect(draw, {box.x, box.y, edge, box.h}, shade);
        rect(draw, {box.x + box.w - edge, box.y, edge, box.h}, shade);
        box = {box.x + edge, box.y + edge, box.w - edge * 2, box.h - edge * 2};
    }
}
int shape(char ch) {
    if (ch == '%') return 0;
    if (ch == '.') return 1;
    if (ch == '&') return 2;
    return page.font.glyph(ch);
}
int advance(char ch) {
    if (ch == ':') return 5;
    const int glyph = shape(ch);
    return glyph < 0 ? page.font.space : std::max(1, int(page.font.widths[glyph]));
}
int measure(std::string_view text) {
    int width = 0;
    for (char ch : text)
        width += advance(ch);
    return width;
}
void line(ImDrawList *draw, Box box, std::string_view text, int scale, ImU32 colour, int alignment) {
    if (text.empty() || box.w <= 0 || box.h <= 0) return;
    text = local(text);
    const int width = measure(text);
    scale = std::max(1, std::min({scale, box.h / 8, box.w / std::max(1, width)}));
    int x = box.x + std::max(0, box.w - width * scale) * alignment / 2;
    const int y = box.y + (box.h - 8 * scale) / 2;
    draw->PushTexture(atlas->texture.GetTexRef());
    for (char ch : text) {
        const int glyph = shape(ch);
        const int step = advance(ch);
        if (x + step * scale > box.x + box.w) break;
        if (ch == ':')
            atlas->image(draw, x, y, 198, 0, 5, 8, scale, colour);
        else if (glyph >= 0)
            atlas->image(draw, x, y, (glyph % 16) * 12 + 1, (glyph / 16) * 8, 8, 8, scale, colour);
        x += step * scale;
    }
    draw->PopTexture();
}
bool over(Box box, HitKind kind = HitKind::row) {
    if (page.modal() && kind != HitKind::choice && kind != HitKind::pick && !(page.picker >= 0 && kind == HitKind::command))
        return false;
    if (page.testing && kind != HitKind::command) return false;
    return page.device == Device::mouse && page.cursor_visible && box.contains(page.x, page.y);
}
bool hit(Box box, HitKind kind, int index, Action action = Action::enter) {
    page.hits.push_back({box, kind, index, action});
    return over(box, kind);
}
bool pressed(Box box) {
    return box.contains(page.press_x, page.press_y) && Tick::now() < page.pressed_until;
}
struct Layout {
    int scale, edge, step, margin, head, foot, tab, start, split, end, first, bottom;
    Box panel, preview{};
    Layout(int width, int height) {
        const int compact = std::min({width * 94 / 100, height * 13 / 10, 1344 + std::max(0, height - 1080) * 2 / 3});
        const bool wide_layout = width >= 720 && height >= 480;
        const int wide = wide_layout ? std::min({width * 91 / 100, height * 17 / 10, 1720 + std::max(0, height - 1080)}) : compact;
        scale = std::max(1, std::min(compact / 445, height / 340));
        edge = std::max(1, height / 630);
        margin = std::max(8, wide / 65);
        step = std::max(16, std::min(height / 26, std::max(scale * 8 + 9, 36 * height / 1080)));
        head = std::max(26, height / 17);
        foot = step * 3 / 2 + edge * 4;
        tab = tabs_for(page.category).empty() ? 0 : step + 4 * edge;
        // Keep the frame fixed when a page trades its help column for two binding slots.
        const int body = step * std::clamp((height * 83 / 100 - head - foot) / step, count + 3, 16);
        page.visible = std::min(int(page.rows.size()), (body - tab) / step);
        auto &pos = page.pos();
        pos.first = std::clamp(pos.first, 0, std::max(0, int(page.rows.size()) - page.visible));
        if (page.device != Device::mouse && (width != page.width || height != page.height))
            pos.first = std::clamp(pos.first, pos.cursor - page.visible + 1, pos.cursor);
        const int tall = head + body + foot;
        panel = {(width - wide) / 2, (height - tall) / 2, wide, tall};
        start = panel.x + margin;
        end = panel.x + wide - margin;
        const int nav = measure(local("KEYBINDINGS")) * scale + margin * 2 + edge * 4;
        split = panel.x + std::clamp(nav, wide / 5, wide * 31 / 100);
        first = panel.y + head;
        bottom = first + body;
        if (wide_layout && page.category != int(settings::Page::bindings)) {
            const int right = wide * 30 / 100;
            preview = {end - right, first, right, body};
            end = preview.x - margin;
        }
        page.list = {split + margin, first + tab, end - split - margin, step * page.visible};
    }
};
struct Shortcut {
    std::string text;
    std::string_view icon;
    int width() const { return measure(text) + (icon.empty() ? 0 : 16); }
};

Shortcut shortcut(std::string_view key, std::string_view button, std::string_view label) {
    Shortcut hint;
    if (page.device == Device::pad) {
        button = page.bindings.navigation.source(button);
        if (const auto *source = settings::pad_source(button); source && button.size() == 1)
            hint.icon = settings::printed(*source, page.family);
        else
            hint.text = upper(pad_label(button, page.family));
    } else if (page.device == Device::keyboard)
        hint.text = key;
    if (!hint.text.empty()) hint.text += "  ";
    hint.text += local(label);
    return hint;
}

void face_icon(ImDrawList *draw, Box box, std::string_view name, int scale) {
    const ImVec2 centre(box.x + box.w * .5f, box.y + box.h * .5f);
    const float radius = std::min(6.f * scale, (box.h - 1) * .5f);
    if (radius < 2) return;
    constexpr ImU32 green = IM_COL32(127, 218, 112, 255), blue = IM_COL32(108, 183, 255, 255);
    constexpr ImU32 coral = IM_COL32(255, 109, 101, 255), gold = IM_COL32(255, 206, 75, 255);
    if (name.size() == 1) {
        const auto colour = name == "A" ? green : name == "B" ? coral : name == "X" ? blue : gold;
        draw->AddCircleFilled(centre, radius, colour);
        const int glyph = shape(name.front());
        if (glyph < 0) return;
        // The small font includes asymmetric padding and space for the next letter.
        const auto bounds = atlas->ink[glyph];
        if (bounds.w)
            atlas->image(draw, box.x + (box.w - bounds.w * scale) / 2, box.y + (box.h - bounds.h * scale) / 2,
                         (glyph % 16) * 12 + 1 + bounds.x, (glyph / 16) * 8 + bounds.y, bounds.w, bounds.h, scale, dark);
        return;
    }
    const float x = centre.x, y = centre.y, d = radius * .57f, stroke = std::max(1.5f, radius * .21f);
    draw->AddCircleFilled(centre, radius, dark);
    if (name == "Cross") {
        draw->AddLine({x - d, y - d}, {x + d, y + d}, blue, stroke);
        draw->AddLine({x - d, y + d}, {x + d, y - d}, blue, stroke);
    } else if (name == "Circle")
        draw->AddCircle(centre, radius * .65f, coral, 0, stroke);
    else if (name == "Triangle")
        draw->AddTriangle({x, y - radius * .48f}, {x - d, y + d}, {x + d, y + d}, green, stroke);
    else
        draw->AddRect({x - d, y - d}, {x + d, y + d}, IM_COL32(255, 148, 207, 255), 0.f, stroke);
}

void draw_shortcut(ImDrawList *draw, Box box, const Shortcut &hint, int scale, ImU32 colour) {
    scale = std::max(1, std::min(scale, box.w / std::max(1, hint.width())));
    box.x += std::max(0, box.w - scale * hint.width()) / 2;
    if (!hint.icon.empty()) {
        face_icon(draw, {box.x, box.y, 12 * scale, box.h}, hint.icon, scale);
        box.x += 16 * scale;
        box.w -= 16 * scale;
        const int first = hint.text.empty() ? -1 : shape(hint.text.front());
        if (first >= 0) {
            const auto ink = atlas->ink[first];
            box.y += (box.h - ink.h * scale) / 2 - ink.y * scale - (box.h - 8 * scale) / 2;
        }
    }
    line(draw, box, hint.text, scale, colour);
}
bool command_button(ImDrawList *draw, Box area, const Shortcut &hint, Action action, const Layout &l, int scale, int index = -1) {
    const bool hot = hit(area, HitKind::command, index, action);
    rect(draw, area, hot ? pressed(area) ? press : hover : face);
    rect(draw, {area.x, area.y, area.w, l.edge}, hot ? yellow : rule);
    rect(draw, {area.x, area.y + area.h - l.edge, area.w, l.edge}, dark);
    draw_shortcut(draw, area, hint, scale, hot ? yellow : white);
    return hot;
}

void chrome(ImDrawList *draw, const Layout &l) {
    const auto [x, y, w, h] = l.panel;
    const int size = std::max(1, std::min((l.head - l.edge * 8) / pause_title::kHeight, w / std::max(1, atlas->title_width)));
    const int banner = atlas->title_width * size;
    const int tx = x + (w - banner) / 2;
    const int centre = y + l.head / 2 + 2 * l.edge;
    for (int dir : {-1, 1}) {
        const int span = std::min(w / 5, (w - banner) / 2 - l.margin * 2);
        const int left = dir < 0 ? tx - l.margin - span : tx + banner + l.margin;
        rect(draw, {left, centre, span, l.edge}, rule);
        rect(draw, {left, centre + l.edge * 3, span, l.edge}, IM_COL32(42, 49, 53, 255));
    }
    atlas->image(draw, tx, centre - pause_title::kHeight * size / 2, 0, 33, atlas->title_width, pause_title::kHeight, size,
                 IM_COL32_WHITE);
    const int size_x = l.head * 3 / 4;
    Box cross{l.panel.x + l.panel.w - l.margin - size_x, y + (l.head - size_x) / 2 + l.edge, size_x, size_x};
    const bool hot_x = !page.modal() && hit(cross, HitKind::command, -1, Action::back);
    const auto xfill = hot_x ? IM_COL32(147, 41, 33, 255) : face;
    rect(draw, cross, hot_x ? red : rule);
    rect(draw, {cross.x + l.edge, cross.y + l.edge, cross.w - 2 * l.edge, cross.h - 2 * l.edge}, xfill);
    const int cell = std::max(1, size_x / 13);
    for (int i = -3; i <= 3; ++i)
        for (int dir : {-1, 1})
            rect(draw, {cross.x + (cross.w - cell) / 2 + i * cell, cross.y + (cross.h - cell) / 2 + dir * i * cell, cell, cell},
                 hot_x ? white : IM_COL32(200, 211, 217, 255));
    rect(draw, {l.start, l.first - l.edge, l.panel.w - 2 * l.margin, l.edge}, rule);
    rect(draw, {l.split, l.first, l.edge, l.bottom - l.first}, rule);
    for (int i = 0; i < count; ++i) {
        Box box{l.start, l.first + i * l.step, l.split - l.start - l.edge, l.step};
        const bool current = i == page.category;
        const bool hot = hit(box, HitKind::category, i);
        if (current || hot) rect(draw, box, hot ? hover : face);
        if (current) rect(draw, {box.x, box.y, l.edge * 3, box.h}, red);
        box.x += l.margin / 2;
        box.w -= l.margin;
        line(draw, box, sections[i], l.scale, hot ? yellow : current ? white : muted);
    }
    const bool browsing = !page.modal() && !page.testing && !page.entering && page.mode_choice < 0;
    if (browsing && allow_reset()) {
        const int y = l.first + count * l.step + l.step / 2;
        const int width = l.split - l.start - l.margin / 2;
        rect(draw, {l.start, y, width, l.edge}, rule);
        const auto hint = shortcut("R", "y", tabs_for(page.category).empty() ? "RESET PAGE" : "RESET TAB");
        command_button(draw, {l.start, y + l.step / 3, width, l.step}, hint, Action::reset, l, l.scale);
    }
    auto tabs = tabs_for(page.category);
    if (tabs.empty()) return;
    int tabs_end = l.end;
    if (page.category == int(settings::Page::bindings)) {
        const auto hint = shortcut("P", "leftstick", "PROFILES");
        const int width = std::min((l.end - page.list.x) / 4, std::max(l.step * 6, hint.width() * l.scale + l.margin));
        const Box button{l.end - width, l.first, width, l.tab - 3 * l.edge};
        tabs_end = button.x - l.margin;
        if (browsing && g_preferences.loaded)
            command_button(draw, button, hint, Action::profiles, l, l.scale);
        else
            draw_shortcut(draw, button, hint, l.scale, inactive);
    }
    const int room = tabs_end - page.list.x;
    int sum = 0;
    for (auto tab : tabs)
        sum += measure(local(tab));
    const int extra = std::max(0, room - sum * l.scale) / int(tabs.size());
    int at = page.list.x;
    for (int i = 0; i < int(tabs.size()); ++i) {
        const int size_i = measure(local(tabs[i]));
        const int width = i + 1 == int(tabs.size()) ? tabs_end - at : extra > 0 ? size_i * l.scale + extra : room * size_i / sum;
        Box box{at, l.first, width, l.tab - 3 * l.edge};
        const bool hot = hit(box, HitKind::tab, i);
        if (hot || i == page.tab()) rect(draw, box, hot ? hover : face);
        if (i == page.tab()) rect(draw, {at, box.y + box.h - l.edge * 2, width, l.edge * 2}, red);
        line(draw, {at + 2, box.y, width - 4, box.h}, tabs[i], l.scale, hot ? yellow : i == page.tab() ? white : muted, 1);
        at += width;
    }
}
void row_at(ImDrawList *draw, const Layout &l, int index, Box box) {
    const auto &row = page.rows[index];
    const int gap = l.margin / 2;
    if (row.heading) {
        const int room = (measure(local(row.label)) + 3) * l.scale;
        line(draw, box, row.label, l.scale, red);
        rect(draw, {box.x + room, box.y + box.h / 2, box.w - room, l.edge}, rule);
        return;
    }
    const bool active = page.pos().cursor == index;
    const bool mouse = over(box);
    const bool enabled = editable(row);
    const ImU32 ink = !enabled ? inactive : active ? yellow : white;
    rect(draw, {box.x, box.y, box.w, box.h - l.edge},
         !page.modal() && pressed(box) && enabled ? press
         : active                                 ? selected
         : mouse                                  ? hover
                                                  : IM_COL32(24, 30, 39, 180));
    if (active) rect(draw, {box.x, box.y, l.edge * 2, box.h - l.edge}, enabled ? yellow : inactive);
    int end = box.x + box.w;
    const int mid = box.x + box.w * 56 / 100;
    const int side = box.h;
    if (row.achievement >= 0) {
        const auto &entry = page.entries[row.achievement];
        const unsigned icon = achievement_picture(entry.unlocked ? entry.badge : entry.locked_badge);
        if (icon)
            draw->AddImage(menu_texture(icon), {float(box.x), float(box.y + l.edge)},
                           {float(box.x + side - l.edge), float(box.y + side - l.edge)});
        line(draw, {box.x + side, box.y, box.w * 65 / 100, side}, row.label, l.scale, ink);
        const auto progress = entry.unlocked           ? std::to_string(entry.points) + " PTS"
                              : entry.measured.empty() ? "LOCKED"
                                                       : upper(entry.measured);
        line(draw, {end - box.w / 4, box.y, box.w / 4 - gap, side}, progress, l.scale, ink, 2);
    } else {
        const bool toggle = row.option && row.option->kind == Kind::toggle;
        const int room =
            toggle ? box.w - 2 * side - 3 * gap - std::max(measure(local("OFF")), measure(local("ON"))) * l.scale : box.w * 52 / 100;
        Box name{box.x + gap, box.y, room, box.h};
        if (toggle && std::string_view(row.option->key) == "disruptor.selection_wheels") {
            constexpr std::string_view status = "UNFINISHED";
            const int scale = std::max(1, l.scale - 1);
            const int width = measure(local(status)) * scale + 6 * l.scale;
            const int height = std::min(side - 2 * l.edge, 8 * scale + 4 * l.scale);
            const int label = measure(local(row.label));
            if (label > 0 && room >= label + gap + width) {
                name.w = label * std::min(l.scale, (room - gap - width) / label);
                const int x = name.x + name.w + gap;
                const int y = box.y + (side - height) / 2;
                rect(draw, {x, y, width, height}, IM_COL32(192, 139, 54, 255));
                rect(draw, {x + l.edge, y + l.edge, width - 2 * l.edge, height - 2 * l.edge}, IM_COL32(45, 33, 16, 255));
                line(draw, {x, y, width, height}, status, scale, IM_COL32(252, 193, 78, 255), 1);
            }
        }
        line(draw, name, row.label, l.scale, ink);
        if (pending_restart(row))
            rect(draw, {toggle ? box.x + gap + room : mid - gap, box.y + side / 2 - 2 * l.edge, l.edge * 4, l.edge * 4}, red);
    }
    if (row.binding == Binding::action || row.binding == Binding::pick || row.binding == Binding::pad) {
        const int columns = row.binding == Binding::pad ? 1 : 2;
        const int w = box.w * 46 / 100 / columns;
        for (int col = 0; col < columns; ++col) {
            Box spot{end - w * (columns - col), box.y + l.edge, w - l.edge * 2, side - l.edge * 3};
            const bool hot = hit(spot, HitKind::row, index, col ? Action::alternate : Action::enter);
            const bool chosen = active && (columns == 1 || col == page.column);
            rect(draw, spot, chosen ? press : hot ? hover : dark);
            line(draw, spot, upper(page.bindings.label(row.binding, row.index, col, page.family)), l.scale,
                 !enabled        ? inactive
                 : chosen || hot ? yellow
                                 : white,
                 1);
        }
    } else if (row.option && row.option->kind == Kind::slider) {
        const Option &option = *row.option;
        const bool fps = option.unit == settings::Unit::frames;
        const int label_width = fps ? measure(" FPS") + 3 * 8 : 52;
        const int number = std::min(end - mid - l.margin, std::max(3 * side, label_width * l.scale + (fps ? 2 * gap : 0)));
        const int track = std::max(1, end - number - mid);
        const int low = settings::to_position(option, option.lowest, option.highest);
        const int high = settings::to_position(option, option.highest, option.highest);
        const int at = settings::to_position(option, value(option), option.highest);
        const int filled = track * std::max(0, at - low) / std::max(1, high - low);
        const int centre = box.y + side / 2;
        const int handle = std::max(3, 2 * l.scale);
        const bool hot = hit({mid, box.y, track + 1, side}, HitKind::track, index);
        rect(draw, {mid, centre - l.edge, track, 2 * l.edge}, rule);
        rect(draw, {mid, centre - l.edge, filled, 2 * l.edge}, ink);
        rect(draw, {mid + filled - handle, box.y + side / 5, handle * 2, side * 3 / 5},
             (hot && enabled) || page.drag == index ? yellow : ink);
        Box number_box{end - number + gap, box.y, number - gap, side - l.edge};
        const bool editing = active && page.entering;
        if (hit(number_box, HitKind::number, index) || editing) rect(draw, number_box, editing ? dark : hover);
        number_box.w -= gap;
        const int digits = fps ? std::max(1, std::min(l.scale, number_box.w / label_width)) : l.scale;
        line(draw, number_box, editing ? (page.number.empty() ? "0" : page.number) : printed(option, value(option)), digits, ink, 2);
        if (editing) rect(draw, {end - gap / 2, box.y + side / 6, l.edge, 2 * side / 3}, yellow);
    } else if (row.option && row.option->kind == Kind::toggle) {
        const bool on = value(*row.option) != 0;
        const int h = side * 3 / 5, w = h * 2, y = box.y + (side - h) / 2;
        const int x = end - gap - w;
        rect(draw, {x, y, w, h}, !enabled ? rule : on ? active ? yellow : white : muted);
        rect(draw, {x + l.edge, y + l.edge, w - 2 * l.edge, h - 2 * l.edge}, on ? selected : dark);
        rect(draw, {x + (on ? h : 0) + 2 * l.edge, y + 2 * l.edge, h - 4 * l.edge, h - 4 * l.edge},
             on        ? ink
             : enabled ? muted
                       : inactive);
        line(draw, {mid, box.y, x - gap - mid, side}, on ? "ON" : "OFF", l.scale, ink, 2);
    } else if (row.option || row.language) {
        std::string name = row.language ? disc_label(g_language_disc)
                                        : printed(*row.option, value(*row.option));
        line(draw, {mid + side, box.y, end - mid - side * 2 - (has_picker(row) ? side / 2 : 0), side}, name, l.scale, ink, 1);
        if (has_picker(row)) {
            const float tip = float(end - side * 5 / 4), cy = float(box.y + side / 2);
            draw->AddTriangleFilled({tip - 3 * l.edge, cy - 2 * l.edge}, {tip + 3 * l.edge, cy - 2 * l.edge}, {tip, cy + 2 * l.edge},
                                    ink);
        }
        for (int dir : {-1, 1}) {
            const int x = dir < 0 ? mid + side / 2 : end - side / 2;
            const bool hot = hit({x - side / 2, box.y, side, side}, HitKind::row, index, dir < 0 ? Action::left : Action::right);
            draw->AddTriangleFilled({float(x + dir * side / 8), float(box.y + side / 2)},
                                    {float(x - dir * side / 8), float(box.y + side / 3)},
                                    {float(x - dir * side / 8), float(box.y + side * 2 / 3)}, hot && enabled ? yellow : ink);
        }
    }
    hit(box, HitKind::row, index);
}
void navigation_hints(ImDrawList *draw, Box area, const Layout &l, const Row &row) {
    const bool pad = page.device == Device::pad;
    const bool mouse = page.device == Device::mouse;
    const bool tabs = !tabs_for(page.category).empty();
    struct CueLabel {
        std::string key;
        std::string_view label;
        bool icon;
        int width;
    };
    std::array<CueLabel, 5> hints;
    int count = 0, units = 0;
    auto cue = [&](std::string key, std::string_view label, bool icon = false) {
        if (icon) {
            const auto mapped = page.bindings.navigation.source(key);
            icon = mapped.size() == 1;
            key = icon ? std::string(mapped) : upper(pad_label(mapped, page.family));
        }
        const auto text = local(label);
        const int width = (icon ? 12 : measure(key) + 6) + 4 + measure(text);
        hints[count++] = {std::move(key), text, icon, width};
        units += width;
    };
    auto pair = [&](const char *left, const char *right) {
        return upper(pad_label(page.bindings.navigation.source(left), page.family)) + " " +
               upper(pad_label(page.bindings.navigation.source(right), page.family));
    };
    if (mouse) {
        cue(std::string(local("RMB")), "BACK");
        if (page.visible < int(page.rows.size())) cue(std::string(local("WHEEL")), "SCROLL");
    } else {
        cue(pad ? pair("lefttrigger", "righttrigger") : "TAB", "SECTIONS");
        if (tabs) cue(pad ? pair("leftshoulder", "rightshoulder") : "PGUP PGDN", "TABS");
        if (row.option && row.option->kind == Kind::slider) {
            if (!pad && editable(row)) cue("ENTER", "EDIT");
        } else if (editable(row) && row.achievement < 0)
            cue(pad ? "a" : "ENTER", "SELECT", pad);
        if (controller_tab() && page.pad_connected) cue(pad ? upper(pad_label(page.bindings.navigation.source("leftstick"), page.family)) : "T", "TEST");
        cue(pad ? "b" : "ESC", "CLOSE", pad);
    }
    const bool mouse_test = mouse && controller_tab() && page.pad_connected;
    if (mouse_test) {
        const int width = std::min(l.step * 6, area.w / 2);
        command_button(draw, {area.x + area.w - width, area.y, width, area.h}, shortcut("T", "leftstick", "TEST"), Action::test_sticks,
                       l, l.scale);
        area.w -= width + l.margin;
    }
    // Drop navigation hints before sacrificing Close or the stick test on narrow windows.
    int first = 0;
    while (first + 1 < count && units + 5 * (count - first - 1) > area.w)
        units -= hints[first++].width;
    const int scale = std::clamp(area.w / (units + 5 * (count - first - 1)), 1, l.scale);
    const int gap = std::min(15 * scale, std::max(0, area.w - units * scale) / std::max(1, count - first - 1));
    int x = area.x;
    const int end = area.x + area.w;
    for (int i = first; i < count; ++i) {
        const auto &hint = hints[i];
        if (x + hint.width * scale > end) break;
        const int width = (hint.icon ? 12 : measure(hint.key) + 6) * scale;
        const Box key{x, area.y, width, area.h};
        if (hint.icon)
            face_icon(draw, key, pad_label(hint.key, page.family), scale);
        else {
            rect(draw, key, rule);
            rect(draw, {x + l.edge, area.y + l.edge, width - 2 * l.edge, area.h - 2 * l.edge}, face);
            line(draw, key, hint.key, scale, white, 1);
        }
        x += width + 4 * scale;
        const int label_width = measure(hint.label) * scale;
        line(draw, {x, area.y, label_width, area.h}, hint.label, scale, muted);
        x += label_width;
        if (i + 1 < count) x += gap;
    }
    if (!mouse || mouse_test || x + gap >= end) return;
    x += gap;
    if (row.option && row.option->kind == Kind::slider && editable(row)) {
        line(draw, {x, area.y, end - x, area.h}, "CLICK THE NUMBER TO EDIT", l.scale, muted);
    } else if (row.binding == Binding::action || row.binding == Binding::pad || row.binding == Binding::pick) {
        line(draw, {x, area.y, end - x, area.h}, "CLICK A SLOT TO REBIND", l.scale, muted);
    }
}

void footer(ImDrawList *draw, const Layout &l) {
    const int index = page.pos().cursor;
    const Row &row = page.rows[index];
    const int selected = page.picker >= 0 ? page.picker : row.option ? value(*row.option) : 0;
    if (l.preview.w) {
        rect(draw, {l.preview.x - l.margin / 2, l.first, l.edge, l.bottom - l.first}, rule);
        preview_panel(draw, l.preview, l.scale, l.step, row, selected);
    } else if (page.testing && row.option) {
        const Box area{l.start, l.first, l.end - l.start, l.bottom - l.first};
        rect(draw, area, dark);
        sticks_panel(draw, area, l.scale, row, selected);
    }
    const int width = l.panel.w - 2 * l.margin;
    rect(draw, {l.start, l.bottom, width, l.edge}, rule);
    if (page.modal() && page.picker < 0) return;
    const int y = l.bottom + (l.foot - l.step) / 2;
    const bool editing = page.entering || page.mode_choice >= 0 || page.picker >= 0 || page.testing;
    Box area{l.start, y, width, l.step};
    if (row.option || row.language) {
        const bool available = !editing && editable(row) && (row.option ? selected != row.option->initial : !g_language_disc.empty());
        const auto initial = row.language ? "ENGLISH" : printed(*row.option, row.option->initial);
        const auto label = available ? shortcut("BKSP", "x", "DEFAULT") : Shortcut{std::string(local("DEFAULT")), {}};
        const int slot = l.preview.w ? l.preview.w : available ? width / 3 : 0;
        if (slot) {
            const int left = l.start + width - slot;
            area.w -= slot + l.margin;
            const int label_width = std::min(slot * 3 / 5, label.width() * l.scale + 2 * l.margin / 3);
            const Box button{left + label_width, y + l.edge, slot - label_width, l.step - 2 * l.edge};
            draw_shortcut(draw, {left, y, label_width, l.step}, label, l.scale, muted);
            if (available)
                command_button(draw, button, {std::string(local(initial)), {}}, Action::default_value, l, l.scale, index);
            else
                line(draw, button, initial, l.scale, muted, 2);
        }
    }
    std::string help = reason(row);
    if (help.empty() && row.restart) help = pending_restart(row) ? "RESTART TO APPLY" : "APPLIES AFTER RESTART";
    if (help.empty() && page.device == Device::pad && row.option && row.option->kind == Kind::slider)
        help = "LEFT AND RIGHT TO ADJUST";
    if (help.empty() && !l.preview.w && row.binding == Binding::none) help = row.help;
    if (!page.message.empty()) help = page.message;
    if (editing) {
        if (page.mode_choice >= 0)
            help = "CONFIRM TO CHANGE MODE";
        else if (page.picker >= 0)
            help = "PREVIEW ONLY UNTIL SELECTED";
        else if (page.testing)
            help = "STICK TEST";
        else
            help = "ENTER TO APPLY";
    }
    const auto tint = page.message.empty() ? muted : yellow;
    if (!help.empty() && l.preview.w) {
        line(draw, {l.preview.x, l.bottom - l.step, l.preview.w, l.step}, help, l.scale, tint);
    } else if (!help.empty() && !page.testing) {
        const int room = l.bottom - l.first - (count + 2) * l.step;
        if (room >= l.step) {
            const Box text{l.start, l.bottom - room + l.step / 2, l.split - l.start - l.margin / 2, room - l.step / 2};
            paragraph(draw, text, l.scale, help, tint);
        }
    }
    if (!editing) {
        navigation_hints(draw, area, l, row);
        return;
    }
    const int reserved = page.testing && !l.preview.w ? std::min(area.w / 3, measure(local(help)) * l.scale + l.margin) : 0;
    const int action_width = std::min(l.step * 6, (area.w - l.margin - reserved) / 2);
    command_button(draw, {area.x, y, action_width, l.step},
                   page.testing ? shortcut("T", "leftstick", "DONE") : shortcut("ENTER", "a", "APPLY"),
                   page.testing ? Action::test_sticks : Action::enter, l, l.scale);
    command_button(draw, {area.x + action_width + l.margin, y, action_width, l.step}, shortcut("ESC", "b", "CANCEL"), Action::back, l,
                   l.scale);
    if (reserved) {
        const int used = 2 * (action_width + l.margin);
        line(draw, {area.x + used, y, area.w - used, l.step}, help, l.scale, tint);
    }
}
void picker(ImDrawList *draw, const Layout &l) {
    std::erase_if(page.hits, [](const Hit &item) { return item.kind != HitKind::command; });
    const auto &row = page.rows[page.pos().cursor];
    const auto &option = *row.option;
    const int choices = option.highest + 1;
    const int step = std::min(l.step, std::max(1, (page.height - 4 * l.margin) / (choices + 1)));
    const int width = std::min(page.list.w, std::max(180 * l.scale, page.list.w * 2 / 3));
    const int height = (choices + 1) * step + 6 * l.edge;
    const int x = page.list.x + (page.list.w - width) / 2;
    const int y = std::clamp(l.panel.y + (l.panel.h - height) / 2, 0, std::max(0, page.height - height));
    rect(draw, {l.split, l.first, l.end - l.split, l.bottom - l.first}, IM_COL32(0, 0, 0, 150));
    rect(draw, {x, y, width, height}, dark);
    frame(draw, {x, y, width, height}, l.edge);
    const int top = y + 3 * l.edge;
    line(draw, {x, top, width, step}, row.label, l.scale, red, 1);
    const int current = value(option);
    for (int i = 0; i < choices; ++i) {
        Box area{x + 4 * l.edge, top + (i + 1) * step, width - 8 * l.edge, step};
        hit(area, HitKind::pick, i);
        const bool active = i == page.picker;
        rect(draw, area, active ? selected : face);
        if (i == current) rect(draw, {area.x + l.margin / 2, area.y + step / 3, step / 3, step / 3}, white);
        line(draw, {area.x + step, area.y, area.w - step - l.margin, area.h}, printed(option, i), l.scale, active ? yellow : white);
    }
}
const char *profile_label(int cell) {
    constexpr const char *names[] = {"SAVE PROFILE 1", "LOAD PROFILE 1", "SAVE PROFILE 2", "LOAD PROFILE 2"};
    return names[cell];
}

void profiles(ImDrawList *draw, const Layout &l) {
    const int width = std::min(l.panel.w - 2 * l.margin, std::max(320 * l.scale, l.panel.w / 2));
    const int height = 7 * l.step;
    Box box{l.panel.x + (l.panel.w - width) / 2, l.panel.y + (l.panel.h - height) / 2, width, height};
    rect(draw, box, dark);
    frame(draw, box, l.edge);
    box.x += l.margin;
    box.w -= l.margin * 2;
    line(draw, {box.x, box.y + l.step / 2, box.w, l.step}, "PROFILES", l.scale, red, 1);
    line(draw, {box.x, box.y + l.step * 3 / 2, box.w, l.step}, "KEYBOARD & MOUSE PLUS QUICK SELECT", l.scale, muted, 1);
    const int gap = l.edge * 4;
    const int half = (box.w - gap) / 2;
    for (int i = 0; i < 4; ++i) {
        const Box button{box.x + (i % 2) * (half + gap), box.y + 3 * l.step + (i / 2) * (l.step + gap), half, l.step};
        const bool enabled = page.profile_available(i);
        const bool hot = enabled && hit(button, HitKind::choice, i);
        const bool active = page.device == Device::mouse ? hot : page.profile_cell == i;
        rect(draw, button, active ? selected : face);
        if (hot) rect(draw, {button.x, button.y, button.w, l.edge}, yellow);
        if (active)
            draw_shortcut(draw, button, shortcut("ENTER", "a", profile_label(i)), l.scale, yellow);
        else
            line(draw, button, profile_label(i), l.scale, enabled ? white : inactive, 1);
    }
    const Box close{box.x, box.y + height - l.step * 3 / 2, box.w, l.step};
    const bool hot = hit(close, HitKind::choice, 4);
    rect(draw, close, hot ? hover : face);
    draw_shortcut(draw, close, shortcut("ESC", "b", "CLOSE"), l.scale, hot ? yellow : white);
}

void modal(ImDrawList *draw, const Layout &l) {
    page.hits.clear();
    rect(draw, l.panel, IM_COL32(0, 0, 0, 160));
    if (page.dialog == Dialog::profiles) {
        profiles(draw, l);
        return;
    }
    const auto &row = page.rows[page.pos().cursor];
    const int w = l.panel.w * 2 / 3, h = 5 * l.step;
    Box box{l.panel.x + (l.panel.w - w) / 2, l.panel.y + (l.panel.h - h) / 2, w, h};
    rect(draw, box, dark);
    frame(draw, box, l.edge);
    std::string title =
        page.dialog == Dialog::reset ? (tabs_for(page.category).empty() ? "RESET THIS PAGE" : "RESET THIS TAB") : row.label;
    std::string subtitle;
    const char *accept = "CONFIRM";
    if (page.dialog == Dialog::reset) {
        const auto tabs = tabs_for(page.category);
        subtitle = tabs.empty() ? sections[page.category] : tabs[page.tab()];
        accept = "RESET";
    } else if (page.preview) {
        title = "KEEP DISPLAY MODE";
        subtitle = printed(*page.preview, page.trial) + "    " +
                   std::to_string((page.deadline - std::min(page.deadline, event_clock()) + 999999999ULL) / 1000000000ULL) + " S";
        accept = "KEEP";
    } else if (page.capturing) {
        title = row.binding == Binding::pad ? "PRESS A BUTTON" : "PRESS A KEY";
        subtitle = row.label;
    } else if (page.dialog == Dialog::conflict) {
        const auto name = row.binding == Binding::pad ? pad_label(page.proposed, page.family) : page.proposed;
        title = upper(name) + "  " + std::string(local("IN USE"));
        subtitle = std::string(local(upper(page.conflict))) + "  " + std::string(local("TO")) + "  " + std::string(local(row.label));
        accept = "REASSIGN";
    } else if (page.dialog == Dialog::profile) {
        title = profile_label(page.profile_cell);
        subtitle = page.profile_action() == Binding::save ? "SAVE KEYS AND SHORTCUTS" : "REPLACE KEYS AND SHORTCUTS";
    } else if (page.dialog == Dialog::logout)
        subtitle = row.help;
    box.x += l.margin;
    box.w -= 2 * l.margin;
    line(draw, {box.x, box.y + l.step / 2, box.w, l.step}, title, l.scale, white, 1);
    line(draw, {box.x, box.y + l.step * 3 / 2, box.w, l.step}, subtitle, l.scale, muted, 1);
    if (page.capturing) {
        line(draw, {box.x, box.y + l.step * 3, box.w, l.step}, "ESC OR DPAD LEFT TO CANCEL", l.scale, yellow, 1);
        return;
    }
    const auto button_at = [&](int i) {
        return Box{box.x + i * box.w / 2 + l.edge * 2, box.y + l.step * 3, box.w / 2 - 4 * l.edge, l.step};
    };
    const bool over_buttons = over(button_at(0), HitKind::choice) || over(button_at(1), HitKind::choice);
    for (int i : {0, 1}) {
        const Box button = button_at(i);
        const bool hot = hit(button, HitKind::choice, i);
        const bool active = over_buttons ? hot : page.affirmative == (i == 0);
        rect(draw, button, active ? selected : face);
        if (hot) rect(draw, {button.x, button.y, button.w, l.edge}, yellow);
        const auto label = i ? "CANCEL" : accept;
        if (active)
            draw_shortcut(draw, button, shortcut("ENTER", "a", label), l.scale, yellow);
        else
            line(draw, button, label, l.scale, white, 1);
    }
}
}  // namespace pc
using namespace pc;
void pc_release_atlas() {
    for (auto &item : atlases)
        ImGui::UnregisterUserTexture(&item->texture);
    atlases.clear();
    atlas = nullptr;
}
void pc_draw(int width, int height) {
    update();
    if (page.rows.empty() || !page.font.ready() || width < 64 || height < 64) {
        page.hits.clear();
        return;
    }
    if (g_menu.backend == PSX_HOST_UI_BACKEND_OPENGL && g_menu.options_hint &&
        (page.width != width || page.height != height || page.hits.empty())) {
        static uint64_t next_layout;
        page.layout = ++next_layout;
        page.hover_row = -1;
    }
    page.hits.clear();
    font_for_page();
    Layout layout(width, height);
    if (page.cursor_visible && (page.width != width || page.height != height)) {
        double x = 0, y = 0;
        int w = 0, h = 0;
        if (disruptor_mouse_menu_pointer(&x, &y, &w, &h)) {
            page.x = int(x * width / w);
            page.y = int(y * height / h);
        } else {
            page.x = std::clamp(page.x, 0, width - 1);
            page.y = std::clamp(page.y, 0, height - 1);
        }
    }
    page.width = width;
    page.height = height;
    auto *draw = ImGui::GetBackgroundDrawList();
    const auto &io = ImGui::GetPlatformIO();
    if (io.DrawCallback_SetSamplerNearest && io.DrawCallback_SetSamplerLinear)
        draw->AddCallback(io.DrawCallback_SetSamplerNearest, nullptr);
    rect(draw, {0, 0, width, height}, IM_COL32(0, 0, 0, 60));
    frame(draw, layout.panel, layout.edge);
    chrome(draw, layout);
    const auto list = page.list;
    for (int i = 0; i < page.visible; ++i)
        row_at(draw, layout, page.pos().first + i, {list.x, list.y + i * layout.step, list.w, layout.step});
    if (page.visible < int(page.rows.size())) {
        const int span = list.h;
        const int size = std::max(layout.step / 2, span * page.visible / int(page.rows.size()));
        const int top = list.y + (span - size) * page.pos().first / (int(page.rows.size()) - page.visible);
        page.scrollbar = {layout.end + 2 * layout.edge, top, layout.edge * 2, size};
        Box bar{layout.end, list.y, layout.margin, span};
        rect(draw, page.scrollbar, hit(bar, HitKind::scroll, -1) ? yellow : muted);
    }
    footer(draw, layout);
    if (page.picker >= 0)
        picker(draw, layout);
    else if (page.modal())
        modal(draw, layout);
    if (io.DrawCallback_SetSamplerNearest && io.DrawCallback_SetSamplerLinear)
        draw->AddCallback(io.DrawCallback_SetSamplerLinear, nullptr);
    if (page.device == Device::mouse && page.cursor_visible) draw_arrow_at(float(page.x), float(page.y), width, height);
}
}  // namespace disruptor::menu
