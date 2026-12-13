/* Disruptor's widened visibility, a wide picture or a longer draw distance, can exceed its two 0x11000-byte primitive
 * arenas. The second arena is immediately followed by texture descriptors;
 * spilling packets into those descriptors corrupts subsequent frames.
 * Relocate only the audited renderer's arena roots, using the framework's
 * opt-in memory that survives the GPU's 24-bit linked-list tags.
 *
 * The same renderer draws the map, without a world, and has to draw it from
 * the retail arena: from the moved one the map's text comes out as noise. So
 * the map keeps the retail arena whatever the margin says. And the renderer
 * culls and fills its arena before it projects anything, so the widescreen
 * layer is told here what the frame is going to be. */
#ifdef PSX_HAVE_VULKAN
#include "gpu_vk_renderer.h"
#endif
#include "game/render/far_rendering.h"

#include "cpu_state.h"
#include "game/frame/stock_frames.h"
#include "gpu.h"
#include "gte_precision.h"
#include "lockstep.h"
#include "mod_plugins.h"
#include "mod_memory.h"
#include "psx_netplay.h"

#include <array>
#include <cstdint>
#include <cstdlib>

extern "C" void gl_renderer_set_ssao_fade(float from, float to);
extern "C" void gl_renderer_set_palette_fade(int rows, float start, float step, float side);
extern "C" void gl_renderer_set_palette_fade_power(int power);
extern "C" void gl_renderer_set_palette_blocks(const int *blocks, int count);
extern "C" void gl_renderer_set_edge_sky(int sky);
extern "C" void gl_renderer_set_edge_depth(float depth);
extern "C" int disruptor_backdrop_tiles_sky_behind(uint32_t vblanks);

namespace {
constexpr uint32_t kRendererEntry = 0x80040E68u;
constexpr uint32_t kVBlanks = 0x8005B920u;  /* libetc's VBlank count */
constexpr uint32_t kScreen = 0x8007145Cu;  /* gp + 0x310, the renderer skips the world at 0x800410E0 when it is 1 */
constexpr uint8_t kMapScreen = 1u;
constexpr float kDepthUnit = 4.0f;  /* camera depth the renderer gets for one unit of the game's range */
constexpr uint32_t kCullReach = 160u;  /* the mesh renderer drops a polygon with a vertex deeper than far + 160 */
constexpr uint32_t kContexts[2] = {0x80074458u, 0x80074E50u};
constexpr uint32_t kOriginalRoots[2] = {0x800776BCu, 0x800776C0u};
constexpr uint32_t kArenaOffset = 0x70u;
constexpr uint32_t kRetailBytes = 0x11000u;
constexpr uint32_t kArenaBytes = PSX_MOD_GPU_DMA_APERTURE_SIZE / 2u;
/* Opposite halves of the provenance table's blocks: 512 KiB each without a collision, Triton's pipes took 139 a frame. */
constexpr uint32_t kProvenanceBlock = GTE_PRECISION_STORE_WORDS * 4u;
constexpr uint32_t kArenaOffsets[2] = {0u, kArenaBytes + kProvenanceBlock / 2u};
constexpr uint32_t kFormerSecondOffsets[2] = {kArenaBytes, kArenaBytes + 0x20000u};  /* where older states keep it */
constexpr uint32_t kVisibleListBytes = 256u * 8u;
constexpr uint32_t kVisibleListOffset = kArenaOffsets[1] - kVisibleListBytes;
static_assert(kVisibleListOffset >= kArenaBytes, "the visible list occupies the gap between packet arenas");
static_assert(PSX_MOD_GPU_DMA_APERTURE_BASE % kProvenanceBlock == 0u && kArenaBytes % kProvenanceBlock == 0u &&
              kArenaOffsets[1] + kProvenanceBlock / 2u <= 2u * kArenaBytes, "the arenas' provenance halves");
constexpr uint32_t kDescriptors = 0x8007162Cu;      /* gp+0x4E0, set at 0x80015B4C: 8 bytes a texture, the palette in the first's top half */
constexpr uint32_t kDescriptorCount = 0x800717B4u;  /* gp+0x668, set at 0x80015B58 */
constexpr uint32_t kMostDescriptors = 1024u;        /* the mesh renderer's index (0x80046D14) reaches no further */
constexpr int kFadeBlocks = 64;
struct DrawHeading {
    int top = -1;
    int yaw = 0;
    int32_t eye[3]{};
    uint32_t tick = 0;
    uint64_t generation = 0;
    uint32_t pose = 0;
};
DrawHeading g_draw_headings[2];
struct DrawPose {
    int top = -1;
    uint32_t sequence = 0, tick = 0;
    uint64_t generation = 0;
};
DrawPose g_draw_poses[2];
uint64_t g_draw_generation = 0;
uint32_t g_arena_base = 0;
bool g_relocated = false;  /* the frame entered last draws into the moved arena */

unsigned context_index(uint32_t context) {
    for (unsigned index = 0; index < 2u; ++index)
        if (context == kContexts[index]) return index;
    return 2u;
}

/* The first rows of the level's palettes: the renderer adds the fade level to them (0x80046D44), the smooth fade starts
 * there. Two blocks of one column closer than twelve rows, or more blocks than the renderer holds, leave the game's rows. */
void publish_fade_blocks() {
    int blocks[2 * kFadeBlocks];
    std::array<uint64_t, 512> seen{};
    int found = 0;
    const uint32_t table = psx_mod_read_word(kDescriptors), count = psx_mod_read_word(kDescriptorCount);
    if (count <= kMostDescriptors && table >= 0x80000000u && table <= 0x80200000u - count * 8u) {
        for (uint32_t index = 0; index < count; ++index) {
            const uint32_t clut = psx_mod_read_word(table + index * 8u) >> 16;
            const int x = static_cast<int>(clut & 63u) * 16, row = static_cast<int>((clut >> 6) & 511u);
            const uint64_t column = uint64_t{1} << (clut & 63u);
            if (seen[row] & column) continue;
            seen[row] |= column;
            if (found == kFadeBlocks) {
                found = 0;
                break;
            }
            blocks[2 * found] = x;
            blocks[2 * found + 1] = row;
            ++found;
        }
    }
    int kept = 0;
    for (int one = 0; one < found; ++one) {
        bool apart = true;
        for (int other = 0; other < found && apart; ++other)
            apart = other == one || blocks[2 * other] != blocks[2 * one] ||
                    std::abs(blocks[2 * other + 1] - blocks[2 * one + 1]) >= 12;
        if (apart) {
            blocks[2 * kept] = blocks[2 * one];
            blocks[2 * kept + 1] = blocks[2 * one + 1];
            ++kept;
        }
    }
    gl_renderer_set_palette_blocks(blocks, kept);
}
} // namespace

/* At the renderer's entry, and from far_rendering.cpp after the screen effects, which change the fade start. */
extern "C" void disruptor_render_arena_publish_fades(void) {
    uint32_t far_distance = 0u;
    int32_t fade_start = 0;
    disruptor_far_rendering_drawn_distances(&far_distance, &fade_start);
    gl_renderer_set_ssao_fade(kDepthUnit * static_cast<float>(fade_start), kDepthUnit * static_cast<float>(far_distance));
    int32_t ramp_start = 0, ramp_length = 0;
    int ramp_power = 1;
    disruptor_far_rendering_fog_ramp(&ramp_start, &ramp_length, &ramp_power);
    gl_renderer_set_palette_fade(12, 8.0f * static_cast<float>(ramp_start), 8.0f * static_cast<float>(ramp_length) / 12.0f, 0.375f);
#ifdef PSX_HAVE_VULKAN
    vk_renderer_set_fog_range(static_cast<float>(std::max(0, static_cast<int>(ramp_start))),
                              static_cast<float>(std::min(static_cast<int>(far_distance), static_cast<int>(ramp_start + ramp_length))));
#endif
    gl_renderer_set_palette_fade_power(ramp_power);
    publish_fade_blocks();
    gl_renderer_set_edge_depth(8.0f * static_cast<float>(far_distance + kCullReach));
    gl_renderer_set_edge_sky(disruptor_backdrop_tiles_sky_behind(psx_mod_read_word(kVBlanks)));
}

/* Read by far_rendering.cpp: it opens the rooms' spans only into the moved arena. */
extern "C" void disruptor_reset_draw_headings() {
#ifdef PSX_HAVE_VULKAN
    vk_renderer_begin_view_faces(-1,0);
#endif
    for (auto &page : g_draw_headings) page = {};
    for (auto &page : g_draw_poses) page = {};
}

extern "C" int disruptor_draw_camera(int top, int fallback, int32_t *eye, int64_t *tick) {
    for (const auto &page : g_draw_headings) {
        if (page.top != top) continue;
        if (eye) for (int axis = 0; axis < 3; ++axis) eye[axis] = page.eye[axis];
        if (tick) *tick = page.tick;
        return page.yaw;
    }
    return fallback;
}

extern "C" void disruptor_note_draw_pose(int top, uint32_t sequence) {
    if (top < 0) return;
    DrawPose current{top, sequence, psx_mod_read_word(disruptor::stock_frames::kTicks), 0};
    for(auto &heading : g_draw_headings)
        if(heading.top==top && heading.tick==current.tick && !heading.pose && heading.generation) {
            current.generation=heading.generation;
            heading.pose=sequence;
            break;
        }
    for (auto &page : g_draw_poses)
        if (page.top == top || page.top < 0) { page = current; return; }
    for (auto &page : g_draw_poses) page = {};
    g_draw_poses[0] = current;
}

extern "C" int psx_game_draw_camera_pose(int top, GteCameraPose *pose) {
    for (const auto &heading : g_draw_headings) {
        if (heading.top != top || top < 0) continue;
        for (const auto &page : g_draw_poses)
            if (page.top == top && page.tick == heading.tick && page.sequence && page.sequence==heading.pose &&
                page.generation && page.generation==heading.generation)
                return gte_pose_get(page.sequence, pose);
    }
    return 0;
}

extern "C" int disruptor_render_arena_relocated(void) { return g_relocated ? 1 : 0; }

extern "C" uint32_t disruptor_render_arena_visible_list(void) {
    if (!g_relocated || g_arena_base != PSX_MOD_GPU_DMA_GUEST_BASE || psx_mod_gpu_dma_memory_bytes() != 2u * kArenaBytes)
        return 0u;
    const uint32_t second = psx_mod_read_word(kContexts[1] + kArenaOffset);
    if (second != psx_mod_read_word(kOriginalRoots[1]) && second != g_arena_base + kArenaOffsets[1]) return 0u;
    return g_arena_base + kVisibleListOffset;
}

extern "C" int disruptor_draw_band_top(uint32_t context) {
    const unsigned index = context_index(context);
    return index < 2u ? static_cast<int>(psx_mod_read_word(kContexts[index]) >> 16) : -1;
}

namespace {

void renderer_entry(CPUState *cpu, uint32_t address) {
    if (!cpu || address != kRendererEntry) return;
    g_relocated = false;
    if (!psx_mod_game_started()) return;
    const bool map = psx_mod_read_byte(kScreen) == kMapScreen;
    gpu_ws_tell_frame_kind(map);  /* before the margin below is read */
    disruptor_render_arena_publish_fades();
    const unsigned index = context_index(cpu->gpr[4]);
    if (index == 2u) {
        disruptor_reset_draw_headings();
        return;
    }
#ifdef PSX_HAVE_VULKAN
    vk_renderer_begin_view_faces(static_cast<int>(psx_mod_read_word(kContexts[index])>>16),!map && !psx_netplay_active());
#endif
    // The GPU receives this page after the next mouse tick has already written a new player heading.
    g_draw_headings[index] = {static_cast<int>(psx_mod_read_word(kContexts[index]) >> 16),
                              psx_mod_read_byte(0x80077624u),
                              {static_cast<int32_t>(psx_mod_read_word(0x800775BCu)),
                               static_cast<int32_t>(psx_mod_read_word(0x800775D0u)),
                               static_cast<int32_t>(psx_mod_read_word(0x800775C0u))},
                              psx_mod_read_word(disruptor::stock_frames::kTicks)};
    auto &heading=g_draw_headings[index];
    heading.generation=++g_draw_generation;
    for(auto &page:g_draw_poses)
        if(page.top==heading.top && page.tick==heading.tick && !page.generation &&
           page.sequence && page.sequence==gte_pose_current_sequence()) {
            page.generation=heading.generation;
            heading.pose=page.sequence;
            break;
        }

    const uint32_t original = psx_mod_read_word(kOriginalRoots[index]);
    if (original < 0x80000000u || original > 0x80200000u - kRetailBytes ||
        (original & 3u) != 0u) return;
    const uint32_t root_address = kContexts[index] + kArenaOffset;
    const uint32_t current = psx_mod_read_word(root_address);
    /* Allocation state is part of the machine snapshot; this host cache is
     * re-derived when a state is loaded into another process or timeline. */
    const uint32_t allocated = psx_mod_gpu_dma_memory_bytes();
    if (allocated != 2u * kArenaBytes) g_arena_base = 0u;
    const uint32_t saved_root = PSX_MOD_GPU_DMA_GUEST_BASE + kArenaOffsets[index];
    const bool saved_former = index == 1u && (current == PSX_MOD_GPU_DMA_GUEST_BASE + kFormerSecondOffsets[0] ||
                                              current == PSX_MOD_GPU_DMA_GUEST_BASE + kFormerSecondOffsets[1]);
    if (!g_arena_base && allocated == 2u * kArenaBytes && (current == saved_root || saved_former))
        g_arena_base = PSX_MOD_GPU_DMA_GUEST_BASE;
    const uint32_t relocated = g_arena_base ?
        g_arena_base + kArenaOffsets[index] : 0u;
    const bool earlier = g_arena_base && index == 1u &&
                         (current == g_arena_base + kFormerSecondOffsets[0] || current == g_arena_base + kFormerSecondOffsets[1]);
    if (current != original && current != relocated && !earlier) return;

    if (g_ls_mode || g_ls_replay_active || psx_netplay_active() || map ||
        (psx_mod_widescreen_x_margin() == 0 && !disruptor_far_rendering_edge_margin() &&
         disruptor_far_rendering_get_preset() == DISRUPTOR_FAR_RENDERING_RETAIL && !disruptor_far_rendering_portal_reach())) {
        if ((current == relocated || earlier) && relocated)
            psx_mod_write_word(root_address, original);
        return;
    }
    if (!g_arena_base) {
        g_arena_base = psx_mod_alloc_gpu_dma_memory(2u * kArenaBytes, 16u);
        if (!g_arena_base) return;
    }
    const uint32_t destination = g_arena_base + kArenaOffsets[index];
    g_relocated = true;
    if (current == destination) return;

    /* Preserve any retail packet templates on activation or a level reset.
     * Each back buffer owns a separate arena; ordering tables stay in RAM. */
    for (uint32_t offset = 0; offset < kRetailBytes; offset += 4u)
        psx_mod_write_word(destination + offset,
                           psx_mod_read_word(original + offset));
    psx_mod_write_word(root_address, destination);
}

/* Before the guest runs: an arena taken in a level changed the memory layout, and the framework refused its states. */
void reserve_arena() {
    if (!psx_mod_gpu_dma_memory_bytes()) g_arena_base = psx_mod_alloc_gpu_dma_memory(2u * kArenaBytes, 16u);
}

PSX_MOD_CONSTRUCTOR(register_disruptor_render_arena) {
    psx_mod_register_activation_plugin("disruptor.render_arena", reserve_arena);
    psx_mod_register_function_entry_plugin(
        "disruptor.render_arena", kRendererEntry, renderer_entry);
}
} // namespace
