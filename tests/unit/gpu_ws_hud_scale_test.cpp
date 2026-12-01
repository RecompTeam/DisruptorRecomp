#include "gpu_ws_hud_scale.h"
#include "gpu_ws_screen_tile.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>

namespace {

constexpr std::int32_t kWidth = 320;
constexpr std::int32_t kHeight = 240;

struct Rect {
    std::int32_t x, y, w, h;
};

struct Aspect {
    std::int32_t numerator, denominator;
};

/* 16:10, 16:9, 21:9 and 32:9 as gpu_ws_configure reduces them. */
constexpr std::array<Aspect, 4> kAspects{{{5, 6}, {3, 4}, {4, 7}, {3, 8}}};

/* The gameplay HUD of the first mission: health box with its caps and digits, ammunition box and digits. */
constexpr std::array<Rect, 10> kWidgets{{
    {12, 197, 56, 24}, {42, 200, 10, 15}, {31, 200, 10, 15}, {184, 24, 14, 20}, {120, 24, 14, 20},
    {134, 23, 50, 22}, {171, 27, 8, 12},  {160, 27, 10, 15}, {149, 27, 10, 15}, {138, 27, 10, 15},
}};
constexpr Rect kWeapon{128, 168, 60, 72};

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (condition) return;
    ++g_failures;
    if (g_failures <= 20) std::cerr << "FAIL: " << message << '\n';
}

bool scale(Rect &rect, const Aspect &aspect, int percent) {
    return psx_ws_hud_scale_rect(&rect.x, &rect.y, &rect.w, &rect.h, kWidth, kHeight, aspect.numerator,
                                 aspect.denominator, percent) != 0;
}

bool same(const Rect &a, const Rect &b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

void test_authored_size_and_bad_input_change_nothing() {
    for (const Aspect &aspect : kAspects)
        for (int percent : {100, 101, 49, 0, -30}) {
            Rect rect = kWidgets[0];
            expect(!scale(rect, aspect, percent) && same(rect, kWidgets[0]),
                   "the authored size and a size out of range leave a widget to the stock squash");
        }
    for (const Rect &bad : {Rect{12, 197, 0, 24}, Rect{12, 197, 56, 0}, Rect{12, 197, -4, 24}}) {
        Rect rect = bad;
        expect(!scale(rect, kAspects[1], 70) && same(rect, bad), "an empty widget is not scaled");
    }
    Rect rect = kWidgets[0];
    expect(!psx_ws_hud_scale_rect(&rect.x, &rect.y, &rect.w, &rect.h, kWidth, kHeight, 3, 0, 70) &&
               !psx_ws_hud_scale_rect(&rect.x, &rect.y, &rect.w, &rect.h, 0, kHeight, 3, 4, 70) &&
               same(rect, kWidgets[0]),
           "a broken squash factor or screen size changes nothing");
    expect(psx_ws_hud_scale_clamp(10) == 50 && psx_ws_hud_scale_clamp(75) == 75 && psx_ws_hud_scale_clamp(400) == 100,
           "a requested size is clamped to 50..100");
}

void test_weapon_column_is_left_alone() {
    for (const Aspect &aspect : kAspects)
        for (int percent = 50; percent < 100; percent += 7) {
            Rect weapon = kWeapon;
            expect(!scale(weapon, aspect, percent) && same(weapon, kWeapon), "the weapon keeps its size");
            for (std::int32_t y : {80, 100, 140, 200})
                for (std::int32_t x : {110, 150, 190}) {
                    Rect effect{x, y, 16, 16};
                    const Rect before = effect;
                    expect(!scale(effect, aspect, percent) && same(effect, before),
                           "whatever is drawn in the middle column below the top third keeps its size");
                }
        }
}

void test_widgets_shrink_toward_their_own_edge() {
    for (const Aspect &aspect : kAspects)
        for (int percent = 50; percent < 100; percent += 5) {
            Rect ammo = kWidgets[0];
            expect(scale(ammo, aspect, percent), "the ammunition box is scaled");
            expect(ammo.x >= 0 && ammo.x <= kWidgets[0].x && ammo.y >= kWidgets[0].y &&
                       ammo.y + ammo.h <= kHeight && ammo.w < kWidgets[0].w && ammo.h < kWidgets[0].h,
                   "a bottom-left widget moves toward the bottom-left corner and stays on screen");
            Rect health = kWidgets[5];
            expect(scale(health, aspect, percent), "the health box is scaled");
            expect(health.y <= kWidgets[5].y && health.y >= 0 && health.h < kWidgets[5].h &&
                       2 * health.x + health.w >= kWidth - 4 && 2 * health.x + health.w <= kWidth + 4,
                   "a top-centre widget moves up and stays centred");
            Rect corner{300, 4, 16, 16};
            expect(scale(corner, aspect, percent) && corner.x + corner.w <= kWidth && corner.x >= 300 &&
                       corner.y <= 4 && corner.y >= 0,
                   "a top-right widget moves toward the top-right corner");
            Rect side{4, 112, 16, 16};
            expect(scale(side, aspect, percent) && side.x <= 4 && side.x >= 0 &&
                       2 * side.y + side.h >= kHeight - 2 && 2 * side.y + side.h <= kHeight + 2,
                   "a widget at mid height keeps its height on screen");
        }
}

void test_neighbours_keep_touching() {
    for (const Aspect &aspect : kAspects)
        for (int percent = 50; percent < 100; ++percent) {
            /* Left cap, box and right cap of the health display share two vertical edges. */
            Rect left = kWidgets[4], box{134, 24, 50, 20}, right = kWidgets[3];
            scale(left, aspect, percent);
            scale(box, aspect, percent);
            scale(right, aspect, percent);
            expect(left.x + left.w == box.x && box.x + box.w == right.x && left.y == box.y && left.h == box.h,
                   "widgets that shared an edge share it at every size");
            Rect upper{20, 190, 30, 10}, lower{20, 200, 30, 10};
            scale(upper, aspect, percent);
            scale(lower, aspect, percent);
            expect(upper.y + upper.h == lower.y && upper.x == lower.x && upper.w == lower.w,
                   "widgets stacked on one another stay stacked");
            /* Not a promise: the same edge under two pivots, and an edge behind a one pixel minimum. */
            Rect in_left{90, 10, 20, 10}, in_middle{110, 10, 20, 10};
            scale(in_left, aspect, percent);
            scale(in_middle, aspect, percent);
            expect(in_left.x + in_left.w < in_middle.x,
                   "widgets that centre in different thirds are pulled apart: one pivot is the limit of the rule");
            Rect speck{3, 3, 1, 1}, beside{4, 3, 1, 1};
            scale(speck, aspect, percent);
            scale(beside, aspect, percent);
            expect(speck.w == 1 && beside.w == 1 && speck.x + speck.w >= beside.x,
                   "one pixel widgets keep their pixel and may overlap, they never leave a hole");
            Rect thin{6, 6, 1, 1};
            expect(scale(thin, aspect, percent) && thin.w == 1 && thin.h == 1, "nothing shrinks away to no pixels");
        }
}

void test_exact_values() {
    Rect ammo = kWidgets[0];
    scale(ammo, kAspects[1], 50);
    expect(same(ammo, Rect{5, 218, 21, 12}), "16:9 at 50%: the ammunition box is 3/8 as wide and half as tall");
    Rect health = kWidgets[5];
    scale(health, kAspects[1], 80);
    expect(same(health, Rect{144, 18, 30, 18}), "16:9 at 80%: the health box keeps its centre column");
    Rect straddling{100, 4, 20, 10};
    scale(straddling, kAspects[1], 50);
    expect(straddling.x == 137, "a widget belongs to the third its centre is in, not its left edge");
    Rect low{4, 76, 10, 10};
    scale(low, kAspects[1], 50);
    expect(low.y == 98, "a widget belongs to the third its centre is in, not its top edge");
    expect(psx_ws_hud_scale_edge(10, 0, 1, 2) == 5 && psx_ws_hud_scale_edge(11, 0, 1, 2) == 6 &&
               psx_ws_hud_scale_edge(-11, 0, 1, 2) == -6 && psx_ws_hud_scale_edge(150, 160, 3, 4) == 152,
           "an edge rounds to nearest on both sides of its pivot");
}

/* The pause menu's question: YES is a strip of 128 columns from 136, NO one from 169, each with its word at the left. */
void test_a_line_of_text_is_placed_by_where_its_words_can_be() {
    constexpr std::int32_t kStrip = 128;
    expect(psx_ws_hud_thirds_centre(136, 128, kStrip, kWidth) == 400, "a strip whose middle is in the middle third is taken as it is");
    expect(psx_ws_hud_thirds_centre(169, 128, kStrip, kWidth) == kWidth,
           "a strip that begins in the middle third is in it, though half its width reaches the right third");
    expect(psx_ws_hud_thirds_centre(150, 128, kStrip, kWidth) == kWidth && psx_ws_hud_thirds_centre(149, 128, kStrip, kWidth) == 426,
           "from the first column whose half strip crosses into the right third on");
    expect(psx_ws_hud_thirds_centre(213, 128, kStrip, kWidth) == kWidth && psx_ws_hud_thirds_centre(214, 128, kStrip, kWidth) == 556,
           "up to the last column of the middle third: a strip that begins in the right third is in the right third");
    expect(psx_ws_hud_thirds_centre(20, 128, kStrip, kWidth) == 168 && psx_ws_hud_thirds_centre(100, 128, kStrip, kWidth) == 328,
           "a strip on the left is taken as it is, in the left third or in the middle");
    expect(psx_ws_hud_thirds_centre(169, 127, kStrip, kWidth) == 465 && psx_ws_hud_thirds_centre(169, 129, kStrip, kWidth) == 467,
           "a rectangle of another width is no strip");
    expect(psx_ws_hud_thirds_centre(169, 128, 0, kWidth) == 466 && psx_ws_hud_thirds_centre(169, 128, -128, kWidth) == 466 &&
               psx_ws_hud_thirds_centre(169, 0, 0, kWidth) == 338,
           "a game that has told no strip width has no strips");
    expect(psx_ws_hud_thirds_centre(300, 128, kStrip, 512) == 512 && psx_ws_hud_thirds_centre(342, 128, kStrip, 512) == 812,
           "the thirds are those of the screen's own width");
    expect(psx_ws_hud_thirds_centre(200, 128, kStrip, 300) == 300 && psx_ws_hud_thirds_centre(201, 128, kStrip, 300) == 530,
           "a strip that begins on the very line between two thirds is of the middle one");

    for (const Aspect &aspect : kAspects)
        for (int percent : {50, 70, 99}) {
            Rect taken = {169, 126, 128, 11}, plain = taken;
            expect(scale(plain, aspect, percent) && plain.x > 169 && plain.w < 128,
                   "by its own middle the NO strip is a widget of the right edge: moved there and shrunk");
            expect(!psx_ws_hud_scale_rect_strip(&taken.x, &taken.y, &taken.w, &taken.h, kWidth, kHeight, aspect.numerator,
                                                aspect.denominator, percent, kStrip) &&
                       same(taken, Rect{169, 126, 128, 11}),
                   "by where its word can be it is of the middle column, which is left to the stock squash");
            Rect top = {169, 20, 128, 11};
            expect(psx_ws_hud_scale_rect_strip(&top.x, &top.y, &top.w, &top.h, kWidth, kHeight, aspect.numerator, aspect.denominator,
                                               percent, kStrip) &&
                       top.x == psx_ws_hud_scale_edge(169, kWidth / 2, static_cast<std::int64_t>(aspect.numerator) * percent,
                                                      static_cast<std::int64_t>(aspect.denominator) * 100) &&
                       top.y == psx_ws_hud_scale_edge(20, 0, percent, 100),
                   "in the top third it shrinks toward the middle of the top edge");
            for (const Rect &widget : kWidgets) {
                Rect one = widget, other = widget;
                const bool first = scale(one, aspect, percent);
                const bool second = psx_ws_hud_scale_rect_strip(&other.x, &other.y, &other.w, &other.h, kWidth, kHeight, aspect.numerator,
                                                                aspect.denominator, percent, kStrip) != 0;
                expect(first == second && same(one, other), "the HUD's own widgets, none of them a strip wide, are scaled as without the rule");
            }
        }
    Rect corner = {169, 126, 128, 11};
    expect(psx_ws_hud_scale_rect_strip(&corner.x, &corner.y, &corner.w, &corner.h, kWidth, kHeight, 3, 4, 50, 0) && corner.x == 263 &&
               corner.w == 48 && corner.y == 123 && corner.h == 6,
           "without a strip width NO at 16:9 and half size is exactly where the player saw it: columns 263 to 310");
    Rect far = {INT32_MAX, 126, 128, 11};
    expect(!psx_ws_hud_scale_rect(&far.x, &far.y, &far.w, &far.h, kWidth, kHeight, 3, 4, 100) &&
               !psx_ws_hud_scale_rect_strip(&far.x, &far.y, &far.w, &far.h, 0, kHeight, 3, 4, 50, kStrip) && far.x == INT32_MAX,
           "a call that is refused works nothing out of the rectangle first");
}

/* The baton of Disruptor: at rest against the right edge, then the four pictures of its swing. */
constexpr std::array<Rect, 5> kBaton{{{216, 79, 104, 161}, {119, 206, 52, 34}, {119, 145, 64, 95}, {143, 92, 94, 148}, {176, 49, 128, 191}}};

void test_a_held_sprite_is_placed_between_pixels() {
    PsxWsHeldPlace place{};
    expect(psx_ws_hud_held_place(83, 122, 160, 4, 4, &place) == 1 && place.left == 83 && place.width == 122 &&
               place.sides[0] == 0.0f && place.sides[1] == 0.0f,
           "a sprite that is not squashed moves");
    /* The user's gun at 16:9: the body, and the barrels' front laid over its window from texel 60. */
    expect(psx_ws_hud_held_place(83, 122, 160, 3, 4, &place) == 1 && place.left == 102 && place.width == 92 &&
               place.sides[0] == 0.25f && place.sides[1] == -0.25f,
           "the gun's body is not drawn at 102.25 to 193.75");
    const double window = place.left + place.sides[0] + 60 * 0.75;
    expect(psx_ws_hud_held_place(143, 36, 160, 3, 4, &place) == 1 && place.left == 147 && place.width == 27 &&
               place.sides[0] == 0.25f && place.sides[1] == 0.25f && place.left + place.sides[0] == window,
           "the barrels' front does not stand where the body's window is");
    for (const std::int32_t pivot : {0, 160, 213, 320})
        for (std::int32_t x = -40; x <= 360; ++x)
            for (std::int32_t w = 1; w <= 130; ++w) {
                const bool placed = psx_ws_hud_held_place(x, w, pivot, 3, 4, &place) == 1;
                const std::int32_t left = psx_ws_squash_about(x, pivot, 3, 4), right = psx_ws_squash_about(x + w, pivot, 3, 4);
                expect(placed == (right > left), "a sprite with width left is not placed, or one without is");
                if (!placed) {
                    expect(place.width == 1 && place.sides[0] == 0.0f && place.sides[1] == 0.0f, "a sprite squashed to nothing keeps a fraction");
                    continue;
                }
                expect(place.left == left && place.left + place.width == right, "an edge is not the squashed end, rounded");
                for (int end = 0; end < 2; ++end) {
                    const double exact = pivot + (static_cast<double>(end ? x + w : x) - pivot) * 3.0 / 4.0;
                    const double drawn = (end ? place.left + place.width : place.left) + place.sides[end];
                    expect(place.sides[end] >= -0.5f && place.sides[end] <= 0.5f && std::abs(drawn - exact) < 1e-4,
                           "an end is not drawn at its unrounded place, or by more than half a pixel off its edge");
                }
                PsxWsHeldPlace next{};
                if (psx_ws_hud_held_place(x + w, 17, pivot, 3, 4, &next) == 1)
                    expect(next.left == place.left + place.width && next.sides[0] == place.sides[1],
                           "two sprites side by side part or overlap");
            }
    expect(psx_ws_hud_held_place(83, 0, 160, 3, 4, &place) == 0 && place.left == 83 && place.width == 0,
           "a sprite without width is placed");
    expect(psx_ws_hud_held_place(83, 122, 160, 3, 0, &place) == 0 && place.left == 83 && place.width == 122 && place.sides[0] == 0.0f,
           "a squash without a denominator is used");

    expect(psx_ws_hud_held_place(215, 104, 317, 1441, 1920, &place) == 1, "the resting baton can sway a column left");
    const auto left = place.left;
    const auto left_side = place.sides[0];
    psx_ws_hud_held_clip_right(&place, 215, 104, kWidth);
    expect(place.left == left && place.sides[0] == left_side && place.left + place.width == kWidth && place.sides[1] == 0.0f,
           "the baton keeps its left sway while the cropped right side covers the viewport edge");

    expect(psx_ws_hud_held_place(191, 128, 316, 1441, 1920, &place) == 1 && place.left + place.width == 318,
           "the wider gun can leave two projected columns uncovered");
    const auto gun_left = place.left;
    const auto gun_left_side = place.sides[0];
    psx_ws_hud_held_clip_right(&place, 191, 128, kWidth);
    expect(place.left == gun_left && place.sides[0] == gun_left_side && place.left + place.width == kWidth &&
               place.sides[1] == 0.0f,
           "the wider gun keeps its sway and covers the right edge too");

    expect(psx_ws_hud_held_place(191, 128, 160, 1441, 1920, &place) == 1, "the middle pivot pulls the weapon away");
    const auto detached = place;
    psx_ws_hud_held_clip_right(&place, 191, 128, kWidth);
    expect(place.width == detached.width && place.sides[1] == detached.sides[1],
           "a sprite placed away from the edge keeps its original size");
}

void test_a_held_weapon_slides_to_the_edge_it_touches() {
    for (const Rect &gun : {Rect{83, 183, 122, 57}, Rect{103, 179, 106, 61}, Rect{109, 173, 82, 67}, kWeapon})
        expect(psx_ws_hud_held_pivot(gun.x, gun.w, kWidth) == kWidth / 2, "a gun in the middle of the screen is squashed about the centre");
    expect(psx_ws_hud_held_pivot(kBaton[0].x, kBaton[0].w, kWidth) == kWidth, "the baton at rest touches the right edge and is squashed about it");
    for (std::int32_t sway = 1; sway <= 40; ++sway)
        expect(psx_ws_hud_held_pivot(kBaton[0].x + sway, kBaton[0].w, kWidth) == kWidth, "and when it sways past the edge");
    expect(psx_ws_hud_held_pivot(kBaton[1].x, kBaton[1].w, kWidth) == 160 && psx_ws_hud_held_pivot(kBaton[2].x, kBaton[2].w, kWidth) == 160 &&
               psx_ws_hud_held_pivot(kBaton[3].x, kBaton[3].w, kWidth) == 160,
           "the first three pictures of the swing are in the middle third");
    expect(psx_ws_hud_held_pivot(kBaton[4].x, kBaton[4].w, kWidth) == 260, "the fourth is five eighths of the way to touching: 260");
    for (const Aspect &aspect : kAspects) {
        for (const std::int32_t w : {36, 52, 104, 128, 133, 134, 200, 220, 240}) {
            std::int32_t last_left = -100000, last_pivot = 0;
            for (std::int32_t x = -w; x <= kWidth; ++x) {
                const std::int32_t pivot = psx_ws_hud_held_pivot(x, w, kWidth);
                const std::int32_t left = pivot + (x - pivot) * aspect.numerator / aspect.denominator;
                expect(pivot >= 0 && pivot <= kWidth && pivot >= last_pivot, "the column stays on the screen and never goes back as the sprite goes right");
                expect(left >= last_left, "the sprite never goes back as it goes right");
                expect(last_left == -100000 || left - last_left <= 4, "and never jumps, whatever its width up to three quarters of the screen");
                expect(psx_ws_hud_held_pivot(kWidth - x - w, w, kWidth) == kWidth - pivot, "the left side is the right side's mirror");
                if (x + w >= kWidth) expect(pivot == kWidth, "a sprite the right edge crops is squashed about that edge");
                last_left = left;
                last_pivot = pivot;
            }
        }
    }
    expect(psx_ws_hud_held_pivot(100, 220, kWidth) == kWidth && psx_ws_hud_held_pivot(50, 220, kWidth) == 160 &&
               psx_ws_hud_held_pivot(60, 220, kWidth) == 192 && psx_ws_hud_held_pivot(40, 220, kWidth) == 128,
           "a sprite too wide for an outer third slides all the way from the centre to the edge it comes to touch");
    expect(psx_ws_hud_held_pivot(93, 133, kWidth) == 160 && psx_ws_hud_held_pivot(93, 134, kWidth) == 160 &&
               psx_ws_hud_held_pivot(120, 133, kWidth) == 160 && psx_ws_hud_held_pivot(120, 134, kWidth) > 160,
           "five twelfths of the screen is where the slide's start moves from the third to the centre");
    expect(psx_ws_hud_held_pivot(0, kWidth, kWidth) == 160 && psx_ws_hud_held_pivot(30, kWidth + 40, kWidth) == 160,
           "a sprite as wide as the screen has no edge to come to");
    expect(psx_ws_hud_held_pivot(200, 0, kWidth) == 160 && psx_ws_hud_held_pivot(200, -4, kWidth) == 160 && psx_ws_hud_held_pivot(200, 50, 0) == 0,
           "an empty sprite or screen gives the centre");
}

void test_shrunk_text_keeps_its_strokes() {
    const uint32_t grey = 0x808080u;
    expect(psx_ws_hud_glyph_code(100, grey) == 0 && psx_ws_hud_glyph_code(120, grey) == 0 && psx_ws_hud_glyph_code(49, grey) == 0,
           "the authored size and a size out of range draw text as the game does");
    expect(psx_ws_hud_glyph_code(50, grey) == (16 | 32 << 8), "at half size each side of a stroke grows a quarter texel, the rim is half a texel");
    expect(psx_ws_hud_glyph_code(75, grey) == (5 | 10 << 8), "at three quarters a twelfth and a sixth");
    expect(psx_ws_hud_glyph_code(50, 0x0000FFu) == (16 | 32 << 8), "a red line keeps its rim");
    expect(psx_ws_hud_glyph_code(50, 0u) == 16 && psx_ws_hud_glyph_code(50, 0x3F3F3Fu) == 16,
           "dark text, a list's item name, grows its strokes without a rim");
    int grow = 255, rim = 255;
    for (int percent = PSX_WS_HUD_SCALE_MIN; percent <= PSX_WS_HUD_SCALE_MAX; ++percent) {
        const int code = psx_ws_hud_glyph_code(percent, grey);
        expect((code & 255) <= grow && (code >> 8) <= rim && (code >> 8) <= 255 && (code >> 8) >= (code & 255),
               "a larger HUD never draws text bolder, and both reaches fit a byte");
        grow = code & 255;
        rim = code >> 8;
    }
}

}  // namespace

int main() {
    test_a_line_of_text_is_placed_by_where_its_words_can_be();
    test_authored_size_and_bad_input_change_nothing();
    test_weapon_column_is_left_alone();
    test_widgets_shrink_toward_their_own_edge();
    test_neighbours_keep_touching();
    test_exact_values();
    test_a_held_weapon_slides_to_the_edge_it_touches();
    test_a_held_sprite_is_placed_between_pixels();
    test_shrunk_text_keeps_its_strokes();
    if (g_failures) return 1;
    std::cout << "GPU widescreen HUD scale tests passed\n";
    return 0;
}
