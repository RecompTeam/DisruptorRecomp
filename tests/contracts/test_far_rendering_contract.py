#!/usr/bin/env python3
"""Source/codegen contract for Disruptor's experimental far rendering."""

import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        print(f"far rendering contract: FAIL: {message}", file=sys.stderr)
        raise SystemExit(1)


source = read("src/game/render/far_rendering.cpp")
header = read("src/game/render/far_rendering.h")
codegen = read("psxrecomp/recompiler/src/code_generator.cpp")
main = read("psxrecomp/runtime/src/main.cpp")
audit = read("tools/audit_codegen.py")
cmake = read("CMakeLists.txt")
configs = read("game.toml") + read("game-widescreen.toml")

require(
    "src/game/render/far_rendering.cpp" in cmake
    and "tests/unit/disruptor_far_rendering_test.cpp" in cmake
    and "    disruptor_unit_test(disruptor_far_rendering " in cmake,
    "runtime source and focused behavior test must remain enabled",
)
require(
    configs.count('callback = "disruptor_far_rendering_instruction_hook"\n') == 2,
    "both game configurations must list the far hooks for code that runs from RAM",
)

# The far renderer shares the generated renderer-entry fan-out: a second config entry would duplicate the guest callback.
require(
    configs.count(
        'mod_function_entry_funcs = ["0x80011888", "0x80011944", "0x80013544", "0x8001A46C", "0x8001A794", "0x8001C044", "0x8001C484", "0x8001D3D8", "0x80020DD8", "0x80032514", "0x80039450", "0x8003B78C", "0x8003FE6C", "0x80040E68", "0x800427D0", "0x800429DC", "0x80042BB8", "0x80044A10", "0x80044BDC", "0x80046134", "0x8004B3D4", "0x8004D348", "0x8004D410", "0x8004D684"]'
    )
    == 2,
    "both configs must retain exactly one audited renderer-entry seam",
)
require(
    "disruptor.far_rendering.renderer" in source
    and "psx_mod_register_function_entry_plugin" in source
    and "0x80040E68u" in source,
    "far rendering must register independently at the reviewed renderer",
)

distance_sites = {
    0x8003A914: 0x8F8C04A0,
    0x8003B8C8: 0x8F8304A0,
    0x8003BCE0: 0x8F8204A0,
    0x8003C168: 0x8F8304A0,
    0x8003CD64: 0x8F8304A0,
    0x8003B2CC: 0x8F820494,
    0x8003BA30: 0x8F820494,
    0x8003BE40: 0x8F820494,
    0x8003C628: 0x8F820494,
    0x8003C878: 0x8F820494,
    0x8003D28C: 0x8F820494,
    0x8003FB0C: 0x8F840494,
    0x80043184: 0x8F820494,  # billboard post-pass CLUT-row selection
}
diagnostic_sites = {
    0x80040FD4: 0x24429D18,
    0x8003A498: 0x00230821,
    0x8003A7A4: 0x00230821,
    0x8003A858: 0x00230821,
    0x8003A6C8: 0x24639D18,
    0x8003A7BC: 0x24639D18,
    0x8003A870: 0x24639D18,
    0x80041100: 0x26319D18,
    0x800240CC: 0x24A59D18,
    0x8002DAE8: 0x25299D18,
    0x8003A0F8: 0x93B300C0,  # recursion-depth load
    0x8003A390: 0xA082001F,  # completed unique-room mark
    0x8003A92C: 0x00005812,  # first portal-distance candidate
    0x8003A964: 0x00681021,  # second portal-distance candidate
    0x8003AA74: 0x00AC1021,  # third portal-distance candidate
    0x8003B8D8: 0x0072182A,  # object distance decision, pass one
    0x8003BCEC: 0x0053102A,  # object distance decision, pass two
    0x8003C178: 0x0077182A,  # object distance decision, pass three
    0x8003CD70: 0x0077182A,  # object distance decision, pass four
    0x800410E0: 0x93830310,  # visible-room count boundary
    0x800410F8: 0x8F820680,  # visible-list end boundary
    0x800411D8: 0x8F8301D4,  # final packet boundary
}
expected_sites = {
    **distance_sites,
    **diagnostic_sites,
    0x80046370: 0x21EEFD00,  # the bounded light-table lookup before its guard
    0x80046C18: 0x3021003F,  # the mesh renderer's shared-sides drop test
    0x800462B0: 0x8FDE0000,  # vertex wave mode load
    0x80046B80: 0x8FFF0000,  # face wave mode load
    0x800479FC: 0x8D6B0000,  # split wave mode load
    0x8004791C: 0xACAD0004,  # the near split's middle point
    0x80047A50: 0x3108003F,  # the near split's four shared-sides tests
    0x80047B10: 0x3108003F,
    0x80047BD0: 0x3108003F,
    0x80047C94: 0x3108003F,
    0x80047AD0: 0xAF290030,  # the near split's quarters' texture words
    0x80047B90: 0xAF290030,
    0x80047D18: 0xAF290030,
    0x8004279C: 0x8FBF016C,
}
excluded_sites = {
    0x8004030C,  # feeds a later store back to the fade global
    0x80040464,  # feeds a later store back to the fade global
    0x800247C4,
    0x80027104,
    0x80035538,
}
codegen_table = codegen[
    codegen.index("kDisruptorFarRenderingSites") : codegen.index("struct DisruptorBillboardAspectSite")
]
found_sites = {
    int(pc, 16): int(word, 16) for pc, word in re.findall(r"\{0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u\}", codegen_table)
}
require(found_sites == expected_sites, "code generation must retain exactly the reviewed far/diagnostic opcodes")
require(not (set(found_sites) & excluded_sites), "guest-state writers and unrelated loads must never be substituted")
require(
    "cpu->gpr[mode_register] == disruptor::blast_wave::kMode && gpu_geometry_correction_enabled()" in source
    and "cpu->gpr[mode_register] = disruptor::blast_wave::mesh_mode(cpu->gpr[mode_register], true);" in source
    and "!psx_netplay_active() && !comparator_active())" in source,
    "the wave correction only changes the three renderer-local mode loads in enhanced gameplay",
)
source_table_start = source.index("constexpr auto kDistanceLoadSites")
source_table = source[source_table_start : source.index("struct SessionDiagnostics", source_table_start)]
require(
    re.search(r"kDistanceLoadSites\s*=\s*std::array<DistanceLoadSite,\s*13>", source) is not None,
    "the host substitution table must contain exactly 13 reviewed loads",
)
for pc, instruction in distance_sites.items():
    require(
        f"0x{pc:08X}u" in source_table and f"0x{instruction:08X}u" in source_table,
        f"host substitution table is missing 0x{pc:08X}",
    )
require(
    "Disruptor far-rendering site" in codegen and "disruptor_far_rendering_instruction_hook(cpu" in codegen,
    "compiled code must fail closed and emit the dedicated AFTER hook",
)
require(
    '"\\n{}disruptor_far_rendering_instruction_hook(cpu, "' in codegen and "config_.indent, addr, instr" in codegen,
    "compiled AFTER hooks must begin a separately indented statement line",
)

listed_start = configs.index('callback = "disruptor_far_rendering_instruction_hook"\n')
listed_table = configs[listed_start : configs.index("[[recompiler.instruction_hook]]", listed_start)]
for pc, instruction in expected_sites.items():
    require(
        f'["0x{pc:08X}", "0x{instruction:08X}"],' in listed_table,
        f"code that runs from RAM is not hooked at reviewed site 0x{pc:08X}",
    )
require('"0x{:08X}u, 0x{:08X}u, 1);"' in codegen, "all reviewed diagnostic sites must remain AFTER-instruction")
audit_table_start = audit.index("FAR_RENDERING_SITES")
audit_table = audit[audit_table_start : audit.index("# Tests 4-6", audit_table_start)]
for pc in excluded_sites:
    token = f"0x{pc:08X}"
    require(
        token not in codegen_table
        and token not in listed_table
        and token not in audit_table
        and token not in source_table,
        f"excluded far-rendering site leaked into hook tables: {token}",
    )
require(
    "FAR_RENDERING_SITES" in audit and "disruptor_far_rendering_instruction_hook" in audit,
    "generated shards must audit the exact far-rendering hook count",
)
require(
    "far_rendering_raw_matches" in audit
    and "far_rendering_directive_lines" in audit
    and "far-rendering hooks must be separate generated statements" in audit
    and "far-rendering hook shares a preprocessor-directive line" in audit,
    "the generated audit must reject swallowed or coalesced hook calls",
)


for token in (
    "DISRUPTOR_FAR_RENDERING_DEPTH_FADE_RETAIL",
    "DISRUPTOR_FAR_RENDERING_DEPTH_FADE_DISABLED",
    "disruptor_far_rendering_set_depth_fade_mode",
    "disruptor_far_rendering_get_depth_fade_mode",
    "far_load_substitutions",
    "fade_load_substitutions",
):
    require(token in header and token in source, f"depth-fade diagnostic ABI is missing {token}")
require(
    "DISRUPTOR_FAR_RENDERING_DIAGNOSTICS_ABI_VERSION = 4" in header,
    "held sector requests and the portal copy's misses require diagnostics ABI version 4",
)
require(
    "        if (entry.hold) {\n            cpu->gpr[19] = disruptor::sector_reach::kDepthCap;\n" in source
    and "if (!g_written.active) return;\n        const disruptor::sector_reach::Entry entry" in source,
    "only a walk at a written distance is turned back, by the walk's own depth cap",
)
for token in (
    "traversal_recursion_entries",
    "traversal_cap_hits",
    "portal_final_decision_flips",
    "object_decision_flips",
    "visibility_samples",
    "packet_stage_samples",
    "packet_entry_to_traversal_end_last",
    "packet_post_visible_loop_last",
    "sector_requests_held",
    "portal_model_mismatches",
):
    require(token in header and token in source, f"portal diagnostics ABI is missing {token}")
require(
    "disruptor_far_rendering_abandon_metrics" in header and "disruptor_far_rendering_abandon_metrics" in source,
    "the module must expose savestate-abandon cleanup",
)
require(
    "#ifdef PSX_HAS_GAME_HOST\n    psx_game_state_loaded();\n#endif\n" in main
    and "    disruptor_far_rendering_abandon_metrics();\n}\n" in read("src/game/host.cpp"),
    "successful savestate loads must abandon host measurement spans",
)

for token in (
    "disruptor_far_rendering_renderer_entry",
    "disruptor_far_rendering_instruction_hook",
):
    require(token in header and token in source, f"far-rendering seam is missing declared implementation: {token}")
require(
    "DISRUPTOR_FAR_RENDERING_BEFORE_INSTRUCTION" in header
    and "DISRUPTOR_FAR_RENDERING_AFTER_INSTRUCTION" in header
    and "DISRUPTOR_FAR_RENDERING_AFTER_INSTRUCTION" in source,
    "the hook ABI must declare phases and restore only after the opcode",
)

options = read("src/game/settings/options.cpp")
settings_h = read("src/game/settings/game_user_settings.h")
preferences = read("src/game/ui/menu/preferences.cpp")
enhancements = read("src/game/ui/menu/tab_enhancements.cpp")
launcher = read("src/launcher/launcher_settings.cpp") + read("src/game/settings/pages.h")
arena = read("src/game/render/render_arena.cpp")


def body(text: str, name: str) -> str:
    start = text.index(name + "(")
    start = text.index("{\n", start)
    end = text.index("\n}\n", start)
    return text[start:end]


require(
    'choice("disruptor.draw_distance", "View Distance", 0,' in options
    and 'constexpr const char* draw_distances[] = {"Original", "1.25x", "1.5x", "2x"};' in options
    and "inline constexpr int kDisruptorDrawDistances[] = {100, 125, 150, 200};" in settings_h
    and "kQuarters[DISRUPTOR_FAR_RENDERING_PRESET_COUNT] = {4u, 5u, 6u, 8u};" in source
    and "DISRUPTOR_FAR_RENDERING_RETAIL = 0," in header
    and "DISRUPTOR_FAR_RENDERING_EXTENDED = 1, /* 1.25x */" in header
    and "DISRUPTOR_FAR_RENDERING_FAR = 2,      /* 1.50x */" in header
    and "DISRUPTOR_FAR_RENDERING_DOUBLE = 3,   /* 2x */\n    DISRUPTOR_FAR_RENDERING_PRESET_COUNT = 4," in header,
    "the saved draw distance lists the presets in their own order, so a choice is a preset",
)
require(
    '    (void)disruptor_far_rendering_set_preset(stored(settings, *find_option("disruptor.draw_distance")));\n'
    in body(preferences, "void apply_saved_preferences")
    and '    if (changed("disruptor.draw_distance"))\n'
    '        (void)disruptor_far_rendering_set_preset(stored(pending, *find_option("disruptor.draw_distance")));\n'
    in body(preferences, "void apply_pending_preferences"),
    "a session starts at the saved draw distance and takes a staged one, after its reset to the original",
)
require(
    '    if (option_list("disruptor.draw_distance", &distance) &&\n'
    "        disruptor_far_rendering_set_preset(distance) == DISRUPTOR_FAR_RENDERING_OK)\n"
    "        mark_draw_distance(distance);\n"
    in enhancements
    and "disruptor_far_rendering_netplay_blocked()" in enhancements
    and '    {"disruptor.draw_distance", Page::graphics},\n' in launcher
    and "Page::experimental}" not in launcher.split("disruptor.draw_distance")[1].split("\n")[0]
    and "draw_distances, saved<&Settings::has_draw_distance>, draw_distance, set_draw_distance, {}, distances_offered),"
    in options
    and "constexpr int distances_offered = 2;" in options,
    "the menu saves only a draw distance the game took, both front ends list it under Picture in Enhancements, "
    "and only the original distance and 1.25x are offered for now",
)
require(
    "        (psx_mod_widescreen_x_margin() == 0 && !disruptor_far_rendering_edge_margin() &&\n"
    "         disruptor_far_rendering_get_preset() == DISRUPTOR_FAR_RENDERING_RETAIL && !disruptor_far_rendering_portal_reach())) {\n"
    in arena
    and "    disruptor_far_rendering_drawn_distances(&far_distance, &fade_start);\n" in arena
    and "kFadeStart" not in arena
    and "kFarDistance" not in arena,
    "a longer draw distance moves the primitive arena at 4:3 too, and the fades follow the distances drawn",
)
drawn = body(source, 'extern "C" void disruptor_far_rendering_drawn_distances')
require(
    "    *far_distance = psx_mod_read_word(kFarDistance);\n" in drawn
    and "    if (g_written.active && *far_distance == g_written.effective_far) *far_distance = g_written.visual_far;\n"
    in drawn
    and "    *fade_start = static_cast<int32_t>(psx_mod_read_word(kFadeStart));" in drawn
    and "g_preset" not in drawn,
    "the drawn distances are the two globals as they stand, the preset's only inside a written frame",
)
ready = body(read("src/game/ui/menu/menu.cpp"), "void on_runtime_ready")
require(
    0 <= ready.find("disruptor_far_rendering_reset_session();") < ready.find("load_preferences_for_session();"),
    "a session resets the draw distance before it applies the saved one",
)

writes = re.findall(r"psx_mod_write_word\(([^,]+),", source)
require(
    sorted(writes)
    == ["address"] * 6 + ["kFadeStart"] * 2 + ["kFarDistance"] * 4 + ["kVisibleEnd"] * 4 + ["kVisibleSpanBase + offset"]
    and body(source, "void restore_distances").count("psx_mod_read_word(") == 2
    and body(source, "void close_spans").count("psx_mod_write_word(") == 2
    and body(source, "void show_objects").count("psx_mod_write_word(") == 1
    and body(source, "void open_spans").count("psx_mod_write_word(") == 2
    and body(source, "void keep_game_rooms").count("psx_mod_write_word(") == 2
    and "std::min(end - base, kRetailVisibleRooms * kVisibleSpanStride)"
    in body(source, "void restore_relocated_visible_list")
    and "offset < bytes" in body(source, "void restore_relocated_visible_list"),
    "far rendering writes only the two distance globals, the visible list and the object lists of rooms only the wider "
    "walk reached or a portal beside the camera added, and reads each before giving it back (the behaviour is the unit "
    "test's)",
)
require(
    re.findall(r"psx_mod_write_(?:byte|half)\(", source) == ["psx_mod_write_byte("] * 5
    and "const uint32_t address = disruptor::portal_reach::kListedAt + room.room;"
    in body(source, "void restore_room_entry")
    and "if (psx_mod_read_byte(address) == 0xFFu) psx_mod_write_byte(address, room.entry);"
    in body(source, "void restore_room_entry")
    and body(source, "void face_portal").count("psx_mod_write_byte(") == 1
    and body(source, "void close_spans").count("psx_mod_write_byte(") == 1
    and "restore_room_entry(g_unlisted_mesh_rooms[--g_unlisted_mesh_count]);" in body(source, "void close_spans")
    and body(source, "void open_spans").count("psx_mod_write_byte(") == 2
    and "psx_mod_write_byte(listed_at, 0xFFu);" in body(source, "void open_spans"),
    "the only byte far rendering writes is a room's place in the visible list, and it gives that back",
)
host = read("src/game/host.cpp")
require(
    "    disruptor_far_rendering_state_saving();" in body(host, "void psx_game_state_saving")
    and "disruptor_far_rendering_abandon_metrics();" in body(host, "void psx_game_state_loaded")
    and "    restore_distances();" in body(source, 'extern "C" void disruptor_far_rendering_state_saving')
    and "    close_spans();" in body(source, 'extern "C" void disruptor_far_rendering_state_saving')
    and "    show_objects();" in body(source, 'extern "C" void disruptor_far_rendering_state_saving')
    and "    g_written = WrittenDistances{};\n"
    in body(source, 'extern "C" void disruptor_far_rendering_abandon_metrics'),
    "a savestate never holds the written distances, and a loaded one is left as it holds them",
)
entry = source[source.index("static void begin_renderer_frame(CPUState *cpu) {") :]
entry = entry[: entry.index("\n}\n")]
require(
    "    begin_renderer_frame(cpu);\n    if (!comparator_active()) disruptor_render_arena_publish_fades();"
    in body(source, 'extern "C" void disruptor_far_rendering_renderer_entry'),
    "the renderer's fades are published after the entry decided what the frame draws with",
)
require(
    entry.rstrip().endswith("set_frame_fog(source_fade, effective_far, effective_fade);")
    and "    write_distances(source_far, source_fade, effective_far, effective_fade);\n    g_frame.extended = g_written.active;\n"
    in entry
    and "    restore_distances();\n" in body(source, "void finish_active_frame")
    and "    restore_distances();\n" in body(source, "void abandon_active_frame"),
    "the distances are written last at a validated entry and given back at the epilogue and at an abandon",
)
saving = read("psxrecomp/runtime/src/savestate.c")
require(
    "    if (s_save_pending >= 0) {\n        if (psx_frontend_savestate_deferred()) return;\n        int slot = s_save_pending;\n"
    in saving
    and 'extern "C" int psx_frontend_savestate_deferred(void) {\n#ifdef PSX_HAS_GAME_HOST\n    return psx_game_state_save_deferred();\n'
    in main
    and "int psx_game_state_save_deferred(void);\n" in read("psxrecomp/runtime/include/game_host.h")
    and "int psx_game_state_save_deferred(void) {\n    return disruptor_far_rendering_save_deferred() || "
    "disruptor_language_movie_sound_save_deferred() ||\n           disruptor_stock_frames_save_deferred() || "
    "disruptor_list_message_save_deferred();\n}\n"
    in host,
    "a save state asked for inside a frame drawn at the preset's distances waits for a later block leader",
)
require(
    "    disruptor_render_arena_publish_fades();\n" in body(arena, "void renderer_entry")
    and "    if (pc == kBeforeVisibleLoop && instruction == kBeforeVisibleLoopOpcode && !comparator_active())\n"
    "        disruptor_render_arena_publish_fades();\n"
    in source,
    "the renderer's fades are set at its entry and again after the screen effects",
)
renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
gpu = read("psxrecomp/runtime/src/gpu.c")
fog_origin = body(
    gpu[gpu.rindex("static void gpu_static_fog_packet_origin") :], "static void gpu_static_fog_packet_origin"
)
render_thread = read("psxrecomp/runtime/src/gpu_gl_render_thread.c.inc")
temporal = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")
require(
    "!(identity >> 63)) {\n            gl_renderer_set_static_fog_origin(NULL);\n            return;" in fog_origin
    and "const int32_t record[4] = {origin != NULL," in renderer
    and "case RTH_STATIC_FOG_ORIGIN: gl_renderer_set_static_fog_origin(v[0] ? v + 1 : NULL); break;" in render_thread
    and "s_static_fog_origin.valid = origin != NULL;" in renderer
    and "flush_tex_batch" not in body(renderer, "void gl_renderer_set_static_fog_origin")
    and "if (static_fog) s_tb_fog_origins[s_tb_n / 3] = fog_origin;" in renderer
    and "s_tb_fog_origins[n / 3] = s_tp_fog_origins[at / 3];" in renderer
    and "gpu_temporal_static_fog((uint32_t)first[13]) ? &fog_origins[i / 3] : NULL;" in temporal
    and "origin && origin->valid ? &t->model_material : NULL" in temporal,
    "a polygon with missing projection provenance clears the fog origin before direct or deferred capture",
)
require(
    "int gpu_current_packet_fade(void) {\n#ifdef PSX_HAS_GAME_HOST\n    if (gp0_cmd_source_addr == 0xFFFFFFFFu) return -1;\n"
    "    const uint32_t key = psx_mod_gpu_dma_resolve_address(gp0_cmd_source_addr - 4u);\n"
    "    const int words = gp0_words_needed < 16 ? gp0_words_needed : 16;\n"
    "    const int fade = key ? psx_game_packet_fade(key, gp0_cmd_buf, words) : -1;\n"
    in gpu
    and "static uint32_t gp0_cmd_buf[16];" in gpu
    and "if (fade >= PSX_PACKET_FOG_DETAIL_BASE && gl_renderer_tracks_static_fog())" in gpu
    and "    return disruptor_far_rendering_command_fraction(resolved_packet, words, count);\n" in host
    and "return packet_fraction(resolved_packet, [words, count] { return psx_gpu_command_signature(words, count); });"
    in source
    and source.index("if (found == g_packet_fractions.end()) return -1;")
    < source.index("const uint32_t signature = command_signature();")
    and "packet_raw = 2 | (packet_fade << 2) | (s_took_supplemental ? RAW_SUPPLEMENTAL : 0);\n" in renderer
    and "vp[13] = (float)((rawtex ? 1 : 0) | packet_raw | sky_raw);" in renderer
    and '"  float sprite_fog = (v_raw & 2) != 0 ? float((v_raw >> 2) & 4095)/256.0 : -1.0;\\n"' in renderer
    and '"  } else if (sprite_fog >= 0.0) level = sprite_fog < float(rows - 1) ? fract(sprite_fog) : 0.0;\\n"'
    in renderer
    and '"  if ((v_raw & 1) == 0) rgb = clamp(rgb * v_col.rgb * 2.0, 0.0, 1.0);\\n"' in renderer
    and "v_raw == 0" not in renderer,
    "a sprite carries its fog level from its packet to the renderer, and blends toward the next palette row before the last",
)
require(
    "void gl_renderer_set_palette_fade_power(int power)" in renderer
    and "    gl_renderer_set_palette_fade_power(ramp_power);\n" in arena,
    "the renderer's fade grows with the power the far rendering hands over",
)

margin = body(source, "bool edge_margin_active")
require(
    "constexpr uint32_t kEdgeMargin = 512u;" in source
    and "gl_renderer_smooth_fade() != 0 && g_depth_fade_mode == DISRUPTOR_FAR_RENDERING_DEPTH_FADE_RETAIL &&" in margin
    and "!comparator_active() && !psx_netplay_active();" in margin
    and "? std::min(effective_far + kEdgeMargin, kMaximumSafeEffectiveFar) : effective_far;"
    in body(source, "void write_distances")
    and "        const bool object = site.pc != kPortalFarLoad;\n        if (object) cpu->gpr[loaded] = g_written.visual_far;\n"
    in source
    and "constexpr uint32_t kPortalFarLoad = 0x8003A914u;" in source
    and "g_depth_fade_mode == DISRUPTOR_FAR_RENDERING_DEPTH_FADE_DISABLED || edge_margin_active())) {" in source,
    "under the smooth fade the meshes and rooms are kept a margin past the far plane seen, objects stop at it, never in a "
    "network game or the comparator",
)
reach_header = read("src/game/render/portal_reach.h")
gpu = read("psxrecomp/runtime/src/gpu.c")
sector_entry = body(source, 'extern "C" void disruptor_far_rendering_sector_entry')
require(
    "constexpr uint32_t kDrawSector = 0x80046134u;" in source
    and '"disruptor.far_rendering.sector_edges", kDrawSector,\n            disruptor_far_rendering_sector_entry)'
    in source
    and "if (gpu_geometry_correction_enabled()) {" in sector_entry
    and "cpu->read_word(span + 12u), right = cpu->read_word(span + 16u);" in sector_entry
    and "inline constexpr int32_t kTurnGuard = 8;" in reach_header
    and "cpu->write_word(span + 12u, disruptor::portal_reach::turn_guarded_left(left))" in sector_entry
    and "cpu->write_word(span + 16u, disruptor::portal_reach::turn_guarded_right(right))" in sector_entry
    and "0x80046134" in configs[configs.index("mod_function_entry_funcs") :].split("\n", 1)[0],
    "the mesh renderer keeps the frame's edge guard",
)
require(
    sector_entry.index("disruptor::misplaced_riser::fixed_parts(guest, cpu->gpr[4]);")
    < sector_entry.index("    if (gpu_geometry_correction_enabled()) {\n")
    and '#include "game/render/misplaced_riser.h"' in source
    and "disruptor_unit_test(disruptor_misplaced_riser tests/unit/disruptor_misplaced_riser_test.cpp INCLUDES src)"
    in read("CMakeLists.txt"),
    "the staircase's misplaced riser is moved at every room's mesh, whatever the picture settings, before the span guard "
    "that only geometry correction asks for",
)
require(
    "#define WS_TURN_GUARD_PIXELS 8\n" in gpu
    and "    if (!ws_is_fb_base(draw_area_left)) return 0;\n"
    "    if (ws_native_wide_active()) return (int32_t)ws_nw_offset();\n"
    "    return ws_geometry_correction ? WS_TURN_GUARD_PIXELS : 0;\n"
    in gpu,
    "with geometry correction a primitive just past the frame's edge reaches the renderer, which can turn it into view",
)
image_path = ROOT / "input" / "SLUS_002.24.code"
if image_path.exists():
    image = image_path.read_bytes()
    retail = {
        0x8004617C: 0x8CA8000C,  # lw t0,12(a1): the span's left
        0x80046180: 0x8CA90010,  # lw t1,16(a1): its right
        0x80046268: 0x8CF6004C,  # lw s6,76(a3)
        0x8004626C: 0x8CF70050,  # lw s7,80(a3)
        0x80046370: 0x21EEFD00,  # subtract the original light-table byte limit
        0x80046390: 0x01767822,  # sub t7,t3,s6: signed against the left
        0x8004639C: 0x01777822,  # sub t7,t3,s7: signed against the right
        0x80046C1C: 0x1C20FFDE,  # a polygon whose outcodes share a side is dropped
        0x8003A434: 0xAFA0002C,  # the walk's own call passes 0 ..
        0x8003A430: 0x34020140,  # .. and 320
        0x80041178: 0x96220002,  # the visible loop's left is unsigned: no negative span from the list
    }
    for address, instruction in retail.items():
        found = struct.unpack_from("<I", image, 0x800 + address - 0x80011200)[0]
        require(found == instruction, f"retail mesh renderer word changed at 0x{address:08X}")

upload = gpu[gpu.index("static void gp0_commit_cpu_to_vram(void) {") :]
upload = upload[: upload.index("\n}\n")]
require(
    "psx_texture_row_fix(vram, (int)vram_write_x, (int)vram_write_y, (int)vram_write_w, (int)vram_write_h)" in upload
    and "            psx_texture_row_fix(vbuf, 0, 0, VRAM_W, VRAM_H);\n            gr_vram_transfer_in(0, 0, VRAM_W, VRAM_H, vbuf);"
    in read("psxrecomp/runtime/src/boot_state.c")
    and "        psx_texture_row_fix(fixed, 0, 0, VRAM_W, VRAM_H);\n        gr_vram_transfer_in(0, 0, VRAM_W, VRAM_H, fixed);"
    in read("psxrecomp/runtime/src/boot_state.c")
    and "disruptor_unit_test(disruptor_gpu_texture_row tests/unit/gpu_texture_row_test.cpp RUNTIME_HEADERS)"
    in read("CMakeLists.txt"),
    "the wall texture's light first row is replaced at every upload to video memory and every loaded save state",
)

require(
    "    return (present && !hands_empty) || disruptor::weapon_switching(hands_empty) || disruptor::unarmed();\n"
    in source,
    "far rendering stays on while the player owns no weapon",
)

print("far rendering source/codegen contract: PASS")
