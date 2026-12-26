#include "gpu_uv.h"
#include "gpu_world_texel.h"
#include "gpu_depth_coverage.h"

#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace {

void expect(bool condition, const char *message) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::exit(1);
}

struct Face {
    int xs[3], ys[3], us[3], vs[3];
};

struct Drawn {
    int us[3], vs[3], ruled[4], plain[4];
    float bounds[4];
};

// What the renderer does with a polygon's triangle: the framework's rule by whole pixels, then the marks.
Drawn drawn(const Face &face) {
    static const int nowhere[3] = {0, 0, 0};
    Drawn out{};
    for (int i = 0; i < 3; ++i) {
        out.us[i] = face.us[i];
        out.vs[i] = face.vs[i];
    }
    psx_uv_tri_limits(face.xs, face.ys, out.us, out.vs, out.ruled);
    psx_uv_tri_mirror_offset(face.xs, face.ys, out.us, out.vs);
    psx_uv_tri_limits(nowhere, nowhere, face.us, face.vs, out.plain);
    psx_world_texel_mark(out.ruled, out.plain, out.bounds);
    return out;
}

struct Corner {
    float uv[2], bounds[4];
};

Corner settled(const Drawn &triangle, int corner, int take) {
    Corner out{{static_cast<float>(triangle.us[corner]), static_cast<float>(triangle.vs[corner])},
               {triangle.bounds[0], triangle.bounds[1], triangle.bounds[2], triangle.bounds[3]}};
    psx_world_texel_settle(take, out.uv, out.bounds);
    return out;
}

bool mirror_shows_the_games_own(const Face &face, const Drawn &triangle) {
    for (int i = 0; i < 3; ++i) {
        const Corner corner = settled(triangle, i, 1);
        if (corner.uv[0] != static_cast<float>(face.us[i]) || corner.uv[1] != static_cast<float>(face.vs[i])) return false;
        for (int bound = 0; bound < 4; ++bound)
            if (corner.bounds[bound] != static_cast<float>(triangle.plain[bound])) return false;
    }
    return true;
}

bool canonical_keeps_the_rule(const Drawn &triangle) {
    for (int i = 0; i < 3; ++i) {
        const Corner corner = settled(triangle, i, 0);
        if (corner.uv[0] != static_cast<float>(triangle.us[i]) || corner.uv[1] != static_cast<float>(triangle.vs[i])) return false;
        for (int bound = 0; bound < 4; ++bound) {
            if (corner.bounds[bound] != static_cast<float>(triangle.ruled[bound])) return false;
            if (static_cast<int>(triangle.bounds[bound] + 0.5f) != triangle.ruled[bound]) return false;  // the shader's rounding
        }
    }
    return true;
}

// One block's face in a recording of 2026-10-13 at six headings a turn step apart: its two triangles as the game drew them.
constexpr Face kUpperHalf[6] = {
    {{245, 212, 212}, {145, 189, 145}, {64, 95, 95}, {63, 32, 63}}, {{250, 216, 216}, {145, 190, 145}, {64, 95, 95}, {63, 32, 63}},
    {{255, 220, 220}, {146, 191, 145}, {64, 95, 95}, {63, 32, 63}}, {{260, 224, 224}, {146, 192, 146}, {64, 95, 95}, {63, 32, 63}},
    {{266, 228, 228}, {147, 193, 146}, {64, 95, 95}, {63, 32, 63}}, {{271, 232, 232}, {148, 194, 146}, {64, 95, 95}, {63, 32, 63}},
};
constexpr Face kLowerHalf[6] = {
    {{245, 212, 245}, {190, 189, 145}, {64, 95, 64}, {32, 32, 63}}, {{250, 216, 250}, {191, 190, 145}, {64, 95, 64}, {32, 32, 63}},
    {{255, 220, 255}, {192, 191, 146}, {64, 95, 64}, {32, 32, 63}}, {{260, 224, 260}, {194, 192, 146}, {64, 95, 64}, {32, 32, 63}},
    {{266, 228, 266}, {196, 193, 147}, {64, 95, 64}, {32, 32, 63}}, {{271, 232, 271}, {197, 194, 148}, {64, 95, 64}, {32, 32, 63}},
};

void the_rule_flips_a_turning_face_and_the_mirror_does_not() {
    const bool top_corners_share_a_row[6] = {true, true, false, true, false, false};
    for (int heading = 0; heading < 6; ++heading) {
        const Drawn upper = drawn(kUpperHalf[heading]), lower = drawn(kLowerHalf[heading]);
        expect((upper.vs[0] == 64) == top_corners_share_a_row[heading] && upper.vs[0] - 63 == upper.ruled[1] - 32,
               "the rule moves the upper half a texel down its texture, and its lower bound, only while its two top corners share a pixel row");
        expect(upper.us[0] == 65 && lower.us[0] == 65, "and both halves a texel along it at every heading, their upright edge being upright in whole pixels");
        expect(lower.vs[0] == 32 && lower.ruled[1] == 32, "the lower half, whose bottom corners never share a row here, is not moved down");
        expect(mirror_shows_the_games_own(kUpperHalf[heading], upper) && mirror_shows_the_games_own(kLowerHalf[heading], lower),
               "the mirror shows the game's own texture corners and the plain bounds for both halves at every heading");
        expect(canonical_keeps_the_rule(upper) && canonical_keeps_the_rule(lower), "the canonical picture reads what the rule gave");
    }
}

void every_way_the_rule_runs_is_taken_back() {
    int mirrored_u = 0, mirrored_v = 0, forward_u = 0, forward_v = 0, untouched = 0;
    for (const int right : {40, -20}) {
        for (const int low : {50, -30}) {
            for (const bool u_falls : {false, true}) {
                for (const bool v_falls : {false, true}) {
                    for (int shear = 0; shear < 4; ++shear) {
                        for (const bool wound_back : {false, true}) {
                            const int u0 = u_falls ? 95 : 64, u1 = u_falls ? 64 : 95, v0 = v_falls ? 31 : 0, v1 = v_falls ? 0 : 31;
                            Face face = {{10, right, 10 + (shear & 2 ? 1 : 0)}, {7, 7 + (shear & 1), low}, {u0, u1, u0}, {v0, v0, v1}};
                            if (wound_back) {
                                const Face kept = face;
                                for (int i = 0; i < 3; ++i) {
                                    face.xs[i] = kept.xs[2 - i];
                                    face.ys[i] = kept.ys[2 - i];
                                    face.us[i] = kept.us[2 - i];
                                    face.vs[i] = kept.vs[2 - i];
                                }
                            }
                            const Drawn triangle = drawn(face);
                            mirrored_u += triangle.us[0] != face.us[0];
                            mirrored_v += triangle.vs[0] != face.vs[0];
                            forward_u += triangle.ruled[2] != triangle.plain[2];
                            forward_v += triangle.ruled[3] != triangle.plain[3];
                            untouched += triangle.us[0] == face.us[0] && triangle.vs[0] == face.vs[0] &&
                                         triangle.ruled[2] == triangle.plain[2] && triangle.ruled[3] == triangle.plain[3];
                            expect(mirror_shows_the_games_own(face, triangle), "whichever way the rule ran, the mirror shows the game's own corners");
                            expect(canonical_keeps_the_rule(triangle), "and the canonical picture keeps the rule");
                        }
                    }
                }
            }
        }
    }
    expect(mirrored_u > 0 && mirrored_v > 0 && forward_u > 0 && forward_v > 0 && untouched > 0,
           "the cases cover a texture moved along each axis, a bound lowered on each, and a face the rule leaves alone");
}

void a_face_across_a_page_border_is_left_as_the_rule_made_it() {
    const Face face = {{10, 40, 10}, {7, 7, 50}, {280, 240, 280}, {0, 0, 31}};
    const Drawn triangle = drawn(face);
    expect(triangle.us[0] == 281 && triangle.ruled[0] == 0 && triangle.ruled[2] == 255, "the rule moves it and opens the whole page");
    const Corner corner = settled(triangle, 0, 1);
    expect(corner.uv[0] == 281.0f && corner.bounds[0] == 0.0f && corner.bounds[2] == 255.0f, "nothing is marked there, so nothing is taken back");
}

void the_last_texel_of_a_page_carries_its_mark() {
    const Face face = {{10, 40, 10}, {7, 7, 50}, {200, 255, 200}, {255, 255, 200}};
    const Drawn triangle = drawn(face);
    expect(triangle.ruled[2] == 254 && triangle.bounds[2] == 254.25f, "an upper bound lowered from 255 is marked");
    expect(mirror_shows_the_games_own(face, triangle) && canonical_keeps_the_rule(triangle), "and read back by both pictures");
}

}  // namespace

static void test_sprite_blank_rows() {
    static PsxDepthCoverage coverage{};
    static uint16_t raw[PSX_COVERAGE_WORDS_W * PSX_COVERAGE_WORDS_H]{};
    const int stride=PSX_COVERAGE_WORDS_W;
    const auto rows=[&] { return psx_coverage_blank_rows8(&coverage,960,0,512,136,117,133); };
    raw[107*stride+1018]=0x0001;
    psx_depth_coverage_upload(&coverage,raw,stride,960,0,59,133);
    expect(rows()==0,"an unknown palette keeps the whole sprite");
    psx_depth_coverage_upload(&coverage,raw,stride,512,136,1,1);
    expect(rows()==107,"the last packed word of an odd row can stop the empty prefix");
    psx_depth_coverage_invalidate(&coverage,960,48,1,1);
    expect(rows()==48,"a GPU write ends the proof at the first unknown row");
    raw[136*stride+512]=0x8000;
    psx_depth_coverage_upload(&coverage,raw,stride,512,136,1,1);
    expect(rows()==0,"a nonzero palette entry zero makes zero indices visible");
}

static void test_depth_coverage_proof() {
    static PsxDepthCoverage coverage{};
    static uint16_t raw[PSX_COVERAGE_WORDS_W * PSX_COVERAGE_WORDS_H]{};
    psx_depth_coverage_reset(&coverage);
    const int stride=PSX_COVERAGE_WORDS_W;
    for(int y=64;y<80;++y)for(int x=64;x<80;++x)raw[y*stride+x]=0x0707u;
    raw[200*stride+512+7]=0x1234u;
    raw[201*stride+512+7]=0x4567u;
    psx_depth_coverage_upload(&coverage,raw,stride,512,200,256,2);
    psx_depth_coverage_upload(&coverage,raw,stride,64,64,8,16);
    PsxCoverageKey key{64,64,512,200,0,0,15,15,1,2,1};
    expect(!psx_depth_coverage_test(&coverage,&key),"unknown texture tile cannot prove coverage");
    psx_depth_coverage_upload(&coverage,raw,stride,72,64,8,16);
    expect(psx_depth_coverage_test(&coverage,&key),"all sampled indices resolve to opaque words in both rows");
    raw[201*stride+512+7]=0;
    psx_depth_coverage_upload(&coverage,raw,stride,519,201,1,1);
    expect(!psx_depth_coverage_test(&coverage,&key),"one transparent fade row invalidates the cached proof");
    raw[201*stride+512+7]=0x8000u;
    psx_depth_coverage_upload(&coverage,raw,stride,519,201,1,1);
    expect(!psx_depth_coverage_test(&coverage,&key),"an STP texel is not covered by the opaque part of a blended command");
    key.non_stp=0;
    expect(psx_depth_coverage_test(&coverage,&key),"STP is covered by an entirely opaque command");
    psx_depth_coverage_invalidate(&coverage,64,64,1,1);
    expect(!psx_depth_coverage_test(&coverage,&key),"a GPU-written texture tile loses its proof");
    psx_depth_coverage_upload(&coverage,raw,stride,64,64,16,16);
    expect(psx_depth_coverage_test(&coverage,&key),"a later complete raw upload restores proof");
    psx_depth_coverage_invalidate(&coverage,0,0,32,32);
    expect(psx_depth_coverage_test(&coverage,&key),"unrelated framebuffer writes do not invalidate a material");
    for(int y=200;y<202;++y)for(int x=512;x<768;++x)raw[y*stride+x]=0x3210u;
    psx_depth_coverage_upload(&coverage,raw,stride,512,200,256,2);
    psx_depth_coverage_invalidate(&coverage,64,64,16,16);
    key.non_stp=1;
    expect(psx_depth_coverage_test(&coverage,&key),"a completely opaque palette proves even unknown packed indices");

    psx_depth_coverage_reset(&coverage);
    for(int y=64;y<80;++y)for(int x=64;x<80;++x)raw[y*stride+x]=0x7777u;
    raw[210*stride+512+7]=0x0101u;
    psx_depth_coverage_upload(&coverage,raw,stride,64,64,16,16);
    psx_depth_coverage_upload(&coverage,raw,stride,512,210,16,1);
    PsxCoverageKey packed4{64,64,512,210,0,0,63,15,0,1,1};
    expect(psx_depth_coverage_test(&coverage,&packed4),"a complete 4-bit index mask proves its actual palette entries");
    PsxCoverageKey direct{64,64,0,0,0,0,15,15,2,1,1};
    expect(psx_depth_coverage_test(&coverage,&direct),"direct-color opaque tile is covered without a CLUT");
    raw[64*stride+64]=0;
    psx_depth_coverage_upload(&coverage,raw,stride,64,64,1,1);
    expect(!psx_depth_coverage_test(&coverage,&direct),"a direct-color transparent word invalidates the proof");
}

static void check_coverage_bounds() {
    for (int tag = 0; tag < 16; ++tag) {
        for (int value : {0, 1, 127, 254, 255}) {
            for (int take : {0, 1}) {
                float uv[2] = {8.f, 9.f}, bounds[4];
                for (int i = 0; i < 4; ++i) bounds[i] = value + ((tag >> i) & 1) * 0.25f;
                psx_world_texel_settle(take, uv, bounds);
                for (int i = 0; i < 4; ++i) {
                    const int delta = take && ((tag >> i) & 1) ? (i < 2 ? -1 : 1) : 0;
                    expect(bounds[i] == value + delta, "settle each marked texel independently");
                    if (i < 2) expect(uv[i] == 8 + i + delta, "shift only the marked lower coordinate");
                }
            }
        }
    }
    float uv[2] = {1.f, 2.f}, bounds[4] = {-1.f, 0.25f, 256.f, 255.f};
    psx_world_texel_settle(1, uv, bounds);
    expect(bounds[0] == -1.f && bounds[1] == -1.f && bounds[2] == 256.f && uv[1] == 1.f, "retain out-of-page bounds");
}

static void test_nearest_materials() {
    float vertex[30]{};
    for (float depth : {0.f, 1.f, 2.f}) {
        vertex[12] = depth;
        expect(psx_plain_world_vertex(vertex), "ordinary texture depths can share a world program");
    }
    for (int attribute : {13, 27, 28, 29}) {
        vertex[attribute] = 1.f;
        expect(!psx_plain_world_vertex(vertex), "special sampling needs the original world program");
        vertex[attribute] = 0.f;
    }
    vertex[12] = 3.f;
    expect(!psx_plain_world_vertex(vertex), "unknown depths retain the general program");
    vertex[12] = vertex[19] = 1.f;
    for (float raw : {0.f, 1.f, 2.f, 10610.f, 16383.f}) {
        vertex[13] = raw;
        expect(psx_nearest_sprite_vertex(vertex), "simple and palette-faded billboards");
    }
    for (float raw : {-1.f, 2.5f, 4.f, 16386.f, 2097154.f}) {
        vertex[13] = raw;
        expect(!psx_nearest_sprite_vertex(vertex), "reject invalid flags, glyphs and local fog");
    }
    vertex[13] = 2.f;
    vertex[29] = 42.f;
    for (float tag : {0.f, 4.f, 8.f, 12.f, -1048576.f}) {
        vertex[28] = tag;
        expect(!psx_nearest_sprite_vertex(vertex), "non-blast materials keep their own samplers");
    }
    vertex[28] = -1048577.f;
    expect(psx_nearest_sprite_vertex(vertex), "blast frames use the dedicated animation path");
    vertex[27] = 1.f;
    expect(!psx_nearest_sprite_vertex(vertex), "a sky column cannot become a billboard");
    vertex[27] = 0.f;
    vertex[19] = 3.f;
    expect(!psx_nearest_sprite_vertex(vertex), "a world corner may require distance fog");
}

int main() {
    test_nearest_materials();
    check_coverage_bounds();
    test_depth_coverage_proof();
    test_sprite_blank_rows();
    const int left = psx_fortress_pool_shift(8, 31, 0, -5120, 0);
    const int right = psx_fortress_pool_shift(4, 0, 0, -5120, 0);
    expect(left == 3 && right == 0, "adjacent water repeats align the same shared world corner");
    expect(psx_fortress_pool_shift(8 + 18, 31, 0, -5120, 0) == left,
           "world alignment is independent of the source phase");
    expect(psx_fortress_pool_shift(4, 0, 0, -5000, 0) == -1,
           "vertices that do not lie on the water grid are rejected");

    const auto lava_cell = [](int column, int row, int offset) {
        const uint16_t page = static_cast<uint16_t>(128 + column / 4 + (row >= 8 ? 16 : 0));
        return psx_dream_lava_atlas_index(page, (column % 4) * 32 + offset, (row % 8) * 32 + offset);
    };
    for (int index = 0; index < 92; ++index) {
        const int address = index + 2, column = 45 - address / 10, row = 15 - address % 10;
        expect(lava_cell(column, row, 0) == index && lava_cell(column, row, 31) == index,
               "every Dream animation cell retains its tile and phase across the full tile");
    }
    expect(lava_cell(45, 14, 0) == -1 && lava_cell(36, 11, 0) == -1 && lava_cell(43, 5, 0) == -1,
           "Dream excludes the neighbouring atlas cells and the non-lava descriptor after its 92 frames");
    uint32_t descriptors[8]{};
    for (int phase = 0; phase < 23; ++phase) {
        for (int tile = 0; tile < 4; ++tile) {
            const int address = tile * 23 + phase + 2, column = 45 - address / 10, row = 15 - address % 10;
            const uint32_t page = 128u + column / 4 + (row >= 8 ? 16u : 0u);
            const uint32_t uv = (column % 4) * 32 + (row % 8) * 32 * 256;
            descriptors[tile * 2] = ((228u * 64u + 20u) << 16) | uv;
            descriptors[tile * 2 + 1] = (page << 16) | (uv + 31u);
        }
        expect(psx_dream_lava_layout(descriptors), "all 23 coherent descriptor groups identify Dream's lava");
    }
    descriptors[0] ^= 64u << 16;
    expect(!psx_dream_lava_layout(descriptors), "an unexpected palette keeps the original material");
    descriptors[0] ^= 64u << 16;
    descriptors[2] += 32u << 8;
    descriptors[3] += 32u << 8;
    expect(!psx_dream_lava_layout(descriptors), "an incoherent animation phase cannot enable the material");

    for (int phase = 0; phase < 23; ++phase) {
        for (int tile = 0; tile < 4; ++tile) {
            int address = 17 + 23 * tile + phase;
            if (address >= 106) address += 4;
            const int column = 45 - address / 10, row = 15 - address % 10;
            const uint32_t page = 128u + column / 4 + (row >= 8 ? 16u : 0u);
            const uint32_t uv = (column % 4) * 32 + (row % 8) * 32 * 256;
            expect(psx_mars_river_atlas_index(static_cast<uint16_t>(page), uv & 255u, uv >> 8) == 23 * tile + phase,
                   "every Mars atlas cell identifies its exact tile and phase");
            descriptors[tile * 2] = ((264u * 64u + 20u) << 16) | uv;
            descriptors[tile * 2 + 1] = (page << 16) | (uv + 31u);
        }
        expect(psx_mars_river_layout(descriptors) && !psx_dream_lava_layout(descriptors),
               "all 23 coherent Mars descriptor groups are distinct from Dream");
    }
    for (int address = 106; address < 110; ++address) {
        const int column = 45 - address / 10, row = 15 - address % 10;
        const uint16_t page = static_cast<uint16_t>(128 + column / 4 + (row >= 8 ? 16 : 0));
        expect(psx_mars_river_atlas_index(page, (column % 4) * 32, (row % 8) * 32) == -1,
               "the four reserved atlas cells are not part of the river");
    }
    descriptors[0] ^= 64u << 16;
    expect(!psx_mars_river_layout(descriptors), "the exact Mars palette is required");
    descriptors[0] ^= 64u << 16;
    descriptors[2] += 32u << 8;
    descriptors[3] += 32u << 8;
    expect(!psx_mars_river_layout(descriptors), "an unexpected Mars animation phase leaves the original material");

    constexpr int io_cells[] = {
        26,27,28,29,36,37,38,39,43,44,45,46,47,48,49,53,54,55,56,57,58,59,63,
        64,65,66,67,68,69,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88};
    uint32_t io_descriptors[18]{};
    for (int phase = 0; phase < 5; ++phase) {
        for (int tile = 0; tile < 9; ++tile) {
            const int address = io_cells[5 * tile + phase], column = 63 - address / 10, row = 15 - address % 10;
            const uint32_t page = 128u + column / 4 + (row >= 8 ? 16u : 0u);
            const uint32_t uv = (column % 4) * 32 + (row % 8) * 32 * 256;
            expect(psx_io_lava_atlas_index(static_cast<uint16_t>(page), uv & 255u, uv >> 8) == 5 * tile + phase &&
                       psx_io_lava_atlas_index(static_cast<uint16_t>(page), (uv & 255u) + 31, (uv >> 8) + 31) == 5 * tile + phase,
                   "each real Io cell identifies its exact tile and animation phase");
            io_descriptors[tile * 2] = ((204u * 64u + 20u) << 16) | uv;
            io_descriptors[tile * 2 + 1] = (page << 16) | (uv + 31u);
        }
        expect(psx_io_lava_layout(io_descriptors), "all five coherent nine-tile groups identify Io's lava");
    }
    for (int address : {25,30,35,40,42,50,52,60,62,70,72,89}) {
        const int column = 63 - address / 10, row = 15 - address % 10;
        const uint16_t page = static_cast<uint16_t>(128 + column / 4 + (row >= 8 ? 16 : 0));
        expect(psx_io_lava_atlas_index(page, (column % 4) * 32, (row % 8) * 32) == -1,
               "other atlas images between Io's phases are not lava");
    }
    io_descriptors[0] ^= 64u << 16;
    expect(!psx_io_lava_layout(io_descriptors), "Io requires its original fade palette");
    io_descriptors[0] ^= 64u << 16;
    io_descriptors[2] -= 32u << 8;
    io_descriptors[3] -= 32u << 8;
    expect(!psx_io_lava_layout(io_descriptors), "a mixed or invalid phase retains the original lava");

    const auto identity = [](int16_t x, int16_t y, int16_t z) {
        return UINT64_C(0x8000000000000000) | static_cast<uint16_t>(x) |
               (static_cast<uint64_t>(static_cast<uint16_t>(y)) << 16) |
               (static_cast<uint64_t>(static_cast<uint16_t>(z)) << 32);
    };
    const int32_t first_origin[3] = {-40000, -16000, 70000};
    const int32_t moved_origin[3] = {-39936, -15968, 69920};
    float first_point[2]{}, moved_point[2]{};
    expect(psx_dream_lava_point(identity(512, 128, 1024), first_origin, first_point) &&
               psx_dream_lava_point(identity(448, 96, 1104), moved_origin, moved_point) &&
               first_point[0] == moved_point[0] && first_point[1] == moved_point[1],
           "a shared vertex keeps its material coordinates when the camera origin changes");
    const int32_t zero_origin[3]{};
    expect(psx_dream_lava_point(identity(512, 64, 1024), zero_origin, first_point) &&
               first_point[0] == 34.0f && first_point[1] == 68.0f &&
               !psx_dream_lava_point(0u, zero_origin, moved_point),
           "the oblique projection keeps elevation continuous and requires a proven world identity");
    expect(psx_mars_river_point(identity(512, 128, 1024), first_origin, first_point) &&
               psx_mars_river_point(identity(448, 96, 1104), moved_origin, moved_point) &&
               first_point[0] == moved_point[0] && first_point[1] == moved_point[1],
           "Mars flow remains fixed to the same world location as the camera moves");
    expect(psx_mars_river_point(identity(512, 64, 1024), zero_origin, first_point) &&
               psx_mars_river_point(identity(512, 512, 1024), zero_origin, moved_point) &&
               first_point[0] == 32.0f && first_point[1] == 64.0f &&
               first_point[0] == moved_point[0] && first_point[1] == moved_point[1] &&
               !psx_mars_river_point(0u, zero_origin, moved_point),
           "the horizontal river uses one texel per sixteen world units independently of elevation");
    expect(psx_io_lava_point(identity(512, 128, 1024), first_origin, first_point) &&
               psx_io_lava_point(identity(448, 96, 1104), moved_origin, moved_point) &&
               first_point[0] == moved_point[0] && first_point[1] == moved_point[1],
           "Io's material remains fixed to the same world coordinates as the camera moves");
    const uint64_t io_tile[] = {identity(0, 288, 0), identity(512, 288, 0), identity(0, 288, 512)};
    const uint64_t io_rotated[] = {identity(0, 288, 0), identity(496, 288, 128), identity(624, 288, -368)};
    const uint64_t io_wrapped[] = {identity(-12974, 288, -2120), identity(2914, 288, -1992),
                                   identity(-12846, 288, -1624)};
    const uint64_t io_subdivided[] = {identity(-4966, 288, -1808), identity(2970, 288, -1744),
                                      identity(-4910, 288, -1560)};
    const uint64_t io_unknown[] = {io_wrapped[0], io_wrapped[1], 0};
    expect(!psx_io_lava_stretched(io_tile) && !psx_io_lava_stretched(io_rotated),
           "normal and rotated 512-unit Io tiles keep their original visible geometry");
    expect(psx_io_lava_stretched(io_wrapped) && psx_io_lava_stretched(io_subdivided) &&
           !psx_io_lava_stretched(io_unknown),
           "proven full and subdivided wrapped Io tiles are rejected without guessing unknown identities");
    const int spike_x[]={93,102,1023},spike_y[]={332,332,434};
    const float distant_partial[]={3606.0f,3410.0f,0.0f},close_partial[]={700.0f,510.0f,0.0f};
    expect(psx_io_lava_partial_spike(spike_x,spike_y,distant_partial,0,240,160,360,96,128) &&
           !psx_io_lava_partial_spike(spike_x,spike_y,close_partial,0,240,160,360,96,128),
           "the recorded far saturated spike is removed without discarding a close incomplete tile");
    const int ordinary_x[]={93,102,120},ordinary_y[]={332,332,347};
    expect(!psx_io_lava_partial_spike(ordinary_x,ordinary_y,distant_partial,0,240,160,360,96,128),
           "an ordinary unsaturated partial polygon is left alone");
    expect(!psx_io_lava_partial_spike(spike_x,spike_y,distant_partial,0,240,160,360,1000,1000),
           "an unproven saturated spike with a very wide focal bound keeps the original projection");
    const int32_t io_origin[3] = {-66590, -18320, 111374};
    expect(psx_io_lava_point(identity(17438, 1552, 2290), io_origin, first_point) &&
               first_point[0] == -3040.0f && first_point[1] == -7040.0f &&
               !psx_io_lava_point(0u, io_origin, moved_point),
           "the recorded lava corner maps to original tile seven rather than an arbitrary world phase");

    the_rule_flips_a_turning_face_and_the_mirror_does_not();
    every_way_the_rule_runs_is_taken_back();
    a_face_across_a_page_border_is_left_as_the_rule_made_it();
    the_last_texel_of_a_page_carries_its_mark();
    std::puts("GPU world texel: PASS");
    return 0;
}
