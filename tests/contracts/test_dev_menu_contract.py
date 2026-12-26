#!/usr/bin/env python3
"""Source-only contract for the host-side Disruptor developer menu."""

from __future__ import annotations

import re
from pathlib import Path

from menu_sources import menu_sources, menu_text

ROOT = Path(__file__).resolve().parents[2]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def function_body(source: str, name: str) -> str:
    match = re.search(rf"\b{name}\s*\([^;{{]*\)\s*\{{", source)
    if match is None:
        raise AssertionError(f"missing function {name}")
    start = match.end()
    depth = 1
    index = start
    while index < len(source) and depth:
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
        index += 1
    require(depth == 0, f"unterminated function {name}")
    return source[start : index - 1]


def host_ui_gl_restore_helper(source: str) -> tuple[str, str, str, str]:
    definitions = re.finditer(
        r"\b(?:static\s+)?void\s+(\w+)\s*\(\s*int\s+(\w+)\s*,\s*"
        r"int\s+(\w+)\s*\)\s*\{",
        source,
    )
    candidates: list[tuple[str, str, str, str]] = []
    for definition in definitions:
        name, width, height = definition.groups()
        body = function_body(source, name)
        if "psx_host_ui_render_gl" in body:
            candidates.append((name, width, height, body))
    require(len(candidates) == 1, "host UI GL rendering must be centralised in one state-restoring helper")
    return candidates[0]


cmake = read("CMakeLists.txt")
manifest = read("framework/FILES.txt")
host_ui = read("psxrecomp/runtime/include/host_ui.h") + read("psxrecomp/runtime/include/host_ui_flags.h")
main_cpp = read("psxrecomp/runtime/src/main.cpp")
gl = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
gpu = read("psxrecomp/runtime/src/gpu.c")
gte = read("psxrecomp/runtime/src/gte.cpp")
menu = menu_text(ROOT)
options = read("src/game/settings/options.cpp")
STAGED = (
    "void mark(const char *key, int value) {\n"
    "    const Option *option = find_option(key);\n"
    "    option->set(g_preferences.pending, value);\n"
    "    g_preferences.changed.insert(option);\n"
    "}\n"
)
MERGED = (
    "    for (const Option *option : g_preferences.changed)\n        option->set(settings, option->get(pending));\n"
)
mouse = read("src/game/input/mouse_aim.cpp")
cheats = read("src/game/session/cheats.cpp")
cheats_h = read("src/game/session/cheats.h")
far_rendering_h = read("src/game/render/far_rendering.h")
config_h = read("psxrecomp/recompiler/src/config_loader.h") + read("src/game/settings/game_user_settings.h")
config_cpp = read("psxrecomp/recompiler/src/config_loader.cpp") + read("src/game/settings/saved.cpp")
run_ps1 = read("run.ps1")
run_sh = read("run.sh")
game_toml = read("game.toml")
game_wide_toml = read("game-widescreen.toml")

require(
    "option(DISRUPTOR_DEV_MENU" in cmake
    and "if(DISRUPTOR_DEV_MENU)\n    target_compile_definitions(psx-runtime PRIVATE PSX_FRAME_INTERPOLATION_GEOMETRY_DEFAULT=1)\n"
    in cmake
    and read("psxrecomp/runtime/src/main.cpp").count("#if defined(PSX_FRAME_INTERPOLATION_GEOMETRY_DEFAULT)\n") == 2
    and "DISRUPTOR_DEV_MENU" not in read("psxrecomp/runtime/src/main.cpp"),
    "developer menu must remain independently build-selectable, and with it in-between frames start in the geometry mode",
)
require(
    "v1.93.0.tar.gz" in cmake and "f7bf6bc76e5d79d40d751096663e6c5d18daf08129dd52e7f7b09e4251c8eeee" in cmake.lower(),
    "Dear ImGui source must remain versioned and integrity-pinned",
)
menu_files = menu_sources(ROOT)
require(
    [name.rsplit("/", 1)[1] for name in menu_files]
    == [
        "menu.h",
        "preferences.cpp",
        "rows.cpp",
        "tab_controls.cpp",
        "tab_display.cpp",
        "tab_enhancements.cpp",
        "tab_audio.cpp",
        "tab_experimental.cpp",
        "tab_debug.cpp",
        "tab_cheats.cpp",
        "tab_achievements.cpp",
        "achievements_overlay.cpp",
        "password_hint.cpp",
        "state_browser.cpp",
        "tab_system.cpp",
        "tab_language.cpp",
        "pc_bindings.cpp",
        "pc_settings.cpp",
        "pc_rows.cpp",
        "pc_draw.cpp",
        "pc_preview.cpp",
        "menu.cpp",
    ]
    and sorted(menu_files)
    == sorted(
        found.relative_to(ROOT).as_posix()
        for found in (ROOT / "src/game/ui/menu").iterdir()
        if found.name not in {"pc_bindings.h", "pc_words.h", "pc_page.h"}
    )
    and "target_link_libraries(psx-runtime PRIVATE disruptor-imgui)" in cmake,
    "every file of the menu's folder must be built, and linked only into the game runtime",
)
for name in menu_files[1:]:
    source = read(name)
    require(
        source.startswith('#include "game/ui/menu/menu.h"\n')
        and "namespace disruptor::menu {\n" in source
        and source.endswith("}  // namespace disruptor::menu\n")
        and source.count("namespace disruptor::menu {") == 1
        and "#include" not in source.split("namespace disruptor::menu {", 1)[1]
        and (
            name.endswith(
                ("/menu.cpp", "/pc_settings.cpp", "/pc_bindings.cpp", "/pc_rows.cpp", "/pc_draw.cpp", "/pc_preview.cpp")
            )
            or source.count("#include") == 1
        ),
        f"{name} must hold its definitions in the menu's namespace, behind the menu's one header",
    )
for tab in ("controls", "enhancements", "audio", "experimental", "debug", "cheats", "system", "language"):
    source = read(f"src/game/ui/menu/tab_{tab}.cpp")
    require(
        f"\nvoid draw_{tab}_tab() {{\n" in source
        and source.count("_tab() {") == 1
        and f"void draw_{tab}_tab();\n" in read("src/game/ui/menu/menu.h")
        and f"draw_{tab}_tab();" in function_body(read("src/game/ui/menu/menu.cpp"), "draw_menu"),
        f"the {tab} tab is drawn by its own file, and the menu draws it",
    )
require(
    "PreferenceState g_preferences;\n" in read("src/game/ui/menu/preferences.cpp")
    and "DevMenuState g_menu;\n" in read("src/game/ui/menu/menu.cpp")
    and "MenuRegistration g_registration;\n" in read("src/game/ui/menu/menu.cpp")
    and "bool option_toggle(const char *key, bool *value) {\n" in read("src/game/ui/menu/rows.cpp"),
    "the staged settings, the menu's own state and its registration, and the rows each have one file",
)
require(
    "src/game/session/cheats.cpp" in cmake and "tests/unit/disruptor_cheats_test.cpp" in cmake,
    "version-pinned cheats and their behavioral test must be built",
)
require(
    "+runtime/include/host_ui.h" in manifest and "+runtime/include/host_ui_flags.h" in manifest,
    "new host UI ABI headers must remain reviewed in the overlay manifest",
)

for token in (
    "PSX_HOST_UI_ABI_VERSION",
    "PSX_HOST_UI_CAPTURE_KEYBOARD",
    "PSX_HOST_UI_CAPTURE_MOUSE",
    "PSX_HOST_UI_CAPTURE_GAMEPAD",
    "PSX_HOST_UI_SUSPEND_INTERPOLATION",
    "PSX_HOST_UI_VISIBLE",
    "psx_host_video_set_vsync",
    "psx_host_video_set_interpolation",
    "psx_host_video_get_display_aspect",
    "psx_host_video_set_display_aspect",
    "psx_host_video_get_adaptive_view",
    "psx_host_video_set_adaptive_view",
    "psx_host_video_get_internal_scale",
    "psx_host_video_set_internal_scale",
    "psx_host_video_get_fullscreen_mode",
    "psx_host_video_set_fullscreen_mode",
    "psx_host_audio_get_master_volume",
    "psx_host_audio_set_master_volume",
    "psx_host_audio_get_muted",
    "psx_host_audio_set_muted",
    "psx_host_user_settings_path",
):
    require(token in host_ui, f"host UI ABI is missing {token}")

event_body = function_body(main_cpp, "drain_host_events")
require(
    "psx_host_input_sink_dispatch(&ev)" in event_body
    and "    return psx_host_ui_handle_event(static_cast<const SDL_Event *>(event));" in main_cpp,
    "SDL events must reach the menu, through the framework's input sink, before runtime hotkeys",
)
require(
    event_body.index("psx_host_input_sink_dispatch(&ev)") < event_body.index("key >= SDLK_F1"),
    "menu event consumption must precede save-state hotkeys",
)
require(
    event_body.index("psx_host_input_sink_dispatch(&ev)") < event_body.index("psx_game_mouse_wheel(amount)")
    and "ev.wheel.windowID == SDL_GetWindowID(sdl_window)" in event_body
    and "if (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) amount = -amount;" in event_body
    and "float amount = ev.wheel.preciseY;" in event_body
    and event_body.index("note_game_wheel_event(ev);") < event_body.index("psx_host_input_sink_dispatch(&ev)")
    and "psx_game_mouse_wheel_modifiers(ev.key.mod);" in function_body(main_cpp, "note_game_wheel_event")
    and len(
        re.findall(r"while \((?:!g_headless && )?SDL_PollEvent\(&ev\)\) \{\n\s*note_game_wheel_event\(ev\);", main_cpp)
    )
    == main_cpp.count("SDL_PollEvent(&ev)")
    and "if (savestate_input_guard_active()) continue;" in event_body
    and "psx_game_mouse_wheel_cancel();" in event_body
    and "psx_game_mouse_wheel_cancel();" in function_body(main_cpp, "note_game_wheel_event")
    and "psx_game_mouse_wheel_modifiers(0);" in function_body(main_cpp, "note_game_wheel_event")
    and "psx_game_mouse_wheel_cancel();" in function_body(main_cpp, "savestate_input_guard_arm")
    and "psx_game_mouse_wheel_modifiers(" not in function_body(main_cpp, "savestate_input_guard_arm"),
    "the wheel takes only the focused game's vertical scroll after UI refusal, with Shift choosing psionics",
)
require(
    main_cpp.index("        psx_host_set_ui_capture(psx_host_ui_game_input_captured());\n")
    < main_cpp.index("                sample_pad_into_sio(override);\n")
    and main_cpp.count("if (psx_host_ui_capture_active())") >= 2,
    "polled keyboard/gamepad input must be neutralised while the menu is open",
)
require(
    "host_ui_runtime_shutdown();" in function_body(main_cpp, "shutdown_runtime"),
    "menu GL resources must be destroyed before renderer/window teardown",
)

host_ui_helper, drawable_width, drawable_height, host_ui_helper_body = host_ui_gl_restore_helper(gl)
callback_pos = host_ui_helper_body.index("psx_host_ui_render_gl")
default_fbo = re.search(
    r"p_glBindFramebuffer\s*\(\s*PSXGL_(?:DRAW_)?FRAMEBUFFER\s*,\s*0\s*\)",
    host_ui_helper_body[callback_pos:],
)
drawable_viewport = re.search(
    rf"glViewport\s*\(\s*0\s*,\s*0\s*,\s*"
    rf"{re.escape(drawable_width)}\s*,\s*{re.escape(drawable_height)}\s*\)",
    host_ui_helper_body[callback_pos:],
)
require(
    default_fbo is not None and drawable_viewport is not None and default_fbo.start() < drawable_viewport.start(),
    "host UI helper must restore default FBO then the current drawable viewport",
)

for present_name in (
    "gl_renderer_present",
    "gl_renderer_present_blank",
    "gl_renderer_present_vram",
    "gl_renderer_present_wide_fbo",
):
    body = function_body(gl, present_name)
    helper_call = f"{host_ui_helper}("
    require(
        helper_call in body
        and "psx_host_ui_render_gl" not in body
        and "gl_window_swap(&s_game_clock, &finished)" in body,
        f"{present_name} must use the state-restoring host UI helper",
    )
    require(
        body.index(helper_call) < body.index("gl_window_swap(&s_game_clock, &finished)"),
        f"{present_name} renders the menu after SwapWindow",
    )

require(
    "s_interp_content_suspended" in gl and "s_interp_host_ui_suspended" in gl,
    "FMV and menu interpolation suspension reasons must remain independent",
)
require(
    "        gl_renderer_set_host_ui_suspended(psx_host_ui_stops_interpolation(ui_flags) ||\n"
    "                                          (psx_host_ui_in_layer(ui_flags) && gl_renderer_host_ui_layer_failed()));\n"
    in main_cpp,
    "visible host UI stops the interpolation unless it goes into a layer that could be made",
)
layer_update = function_body(gl[gl.index("static void interp_layer_update(") :], "interp_layer_update")
require(
    "const uint32_t ui_flags = ctx_ui_flags();" in layer_update
    and "psx_host_ui_in_layer(ui_flags)" in layer_update
    and "psx_host_ui_render_gl" not in layer_update
    and layer_update.index("gz_wait(0, s_interp_draw_fence")
    < layer_update.index(f"{host_ui_helper}(ww, wh);")
    < layer_update.index("s_layer_fence[i] = p_glFenceSync(")
    < layer_update.index("s_layer_shown = i;"),
    "UI that only shows is drawn into the layer by the same helper, after the presenter's last draw, then shown",
)
after_helper = layer_update[layer_update.index(f"{host_ui_helper}(ww, wh);") :]
require(
    after_helper.index("p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);")
    < after_helper.index("glViewport(0, 0, ww, wh);")
    < after_helper.index("s_layer_fence[i] = p_glFenceSync("),
    "the layer's drawing leaves the window bound even when the helper drew nothing",
)
require(
    re.findall(r"s_layer_next\b[^;]*;", gl) == ["s_layer_next = 0;", "s_layer_next;", "s_layer_next = 1 - i;"]
    and re.search(r"_Atomic int\s+s_layer_failed;", gl)
    and layer_update.index("const int i = s_layer_next;")
    < layer_update.index("s_layer_shown = i;")
    < layer_update.index("s_layer_next = 1 - i;")
    and set(re.findall(r"s_layer_shown = ([^,;]+)[,;]", gl)) == {"-1", "i"}
    and re.findall(r"s_layer_shown = ([^,;]+)[,;]", gl).count("i") == 1
    and "    if (drawn && !s_layer_prog) s_layer_failed = 1;\n" in layer_update
    and "if (!make_fbo(&s_layer_fbo[i], s_layer_tex[i], 0)) {\n                s_layer_failed = 1;\n" in layer_update
    and "s_layer_failed = 0;" in function_body(gl, "gl_renderer_shutdown"),
    "the layer drawn is never the one shown: the two take turns, a shown one is only ever the one just drawn or none",
)
render_thread = (ROOT / "psxrecomp/runtime/src/gpu_gl_render_thread.c.inc").read_text(encoding="utf-8")
prepare_ui = function_body(render_thread, "rth_prepare_ui")
record_call = function_body(render_thread, "rth_rec_call")
execute_call = function_body(render_thread, "gl_rth_exec")
draw_pause = function_body(menu, "psx_game_draw_pause_layer")
require(
    record_call.index("atomic_fetch_add(&s_rth_ui_pending, 1)")
    < record_call.index("if (rth_put(")
    < record_call.index("atomic_fetch_sub(&s_rth_ui_pending, 1)")
    and execute_call.index("gl_renderer_present_blank();")
    < execute_call.index("atomic_fetch_sub(&s_rth_ui_pending, 1)")
    and prepare_ui.index("if (atomic_load(&s_rth_ui_pending))")
    < prepare_ui.index("rth_group_close();")
    < prepare_ui.index("rt_drain();")
    < prepare_ui.index("psx_game_prepare_pause_layer(")
    and "psx_game_draw_pause_layer(drawable_w, drawable_h);" in host_ui_helper_body
    and draw_pause.index("data->FramebufferScale = ImVec2(width / data->DisplaySize.x, height / data->DisplaySize.y);")
    < draw_pause.index("ImGui_ImplOpenGL3_RenderDrawData(data);")
    < draw_pause.index("data->FramebufferScale = scale;"),
    "a queued pause present owns the draw lists through retirement and scales them to the actual drawable",
)
require(
    "psx_host_ui_allows_scene_thread(psx_host_ui_gl_flags())" in function_body(render_thread, "gl_rth_eligible")
    and "static uint32_t ctx_ui_flags(void) { return rth_replaying() ? s_rthx_ui : psx_host_ui_gl_flags(); }"
    in render_thread
    and "s_rthx_ui = (uint32_t)v[10];" in render_thread
    and "s_rthx_ui = (uint32_t)v[12];" in render_thread
    and "case RTH_PRESENT_BLANK: s_rthx_ui = (uint32_t)v[0];" in render_thread
    and "psx_host_ui_gl_visible" not in gl
    and "psx_host_ui_capture_flags" not in gl
    and "        if (crosshair && !achievements && !pointing && !disruptor_capsule_notice()) return crosshair_apart();\n"
    in menu
    and "    take_crosshair();\n    return kLayer | PSX_HOST_UI_APART;\n" in menu
    and "disruptor::crosshair::packed(g_crosshair_style, {}, g_impact_style)" in function_body(menu, "take_crosshair")
    and "auto impact = impact_indicator::shown(display_y);" in function_body(menu, "present_crosshair")
    and "disruptor::crosshair::with_impact(base, impact)" in function_body(menu, "present_crosshair")
    and "disruptor::crosshair::in_drawable(impact, picture_width, picture_height, drawable_height)"
    in function_body(menu, "psx_game_crosshair_scale_snapshot")
    and "scale_present_crosshair(lw, lh, wh);" in function_body(gl, "gl_renderer_present_vram")
    and "scale_present_crosshair(lw, lh, wh);" in function_body(gl, "gl_renderer_present_wide_fbo")
    and "capture_crosshair_for_present(disp_y, ui)" in function_body(gl, "gl_renderer_present_vram")
    and "capture_crosshair_for_present(disp_y, ui)" in function_body(gl, "gl_renderer_present_wide_or_vram")
    and "s_rthx_crosshair = (uint64_t)(uint32_t)v[13] | (uint64_t)(uint32_t)v[14] << 32;" in render_thread
    and "s_rthx_crosshair = (uint64_t)(uint32_t)v[11] | (uint64_t)(uint32_t)v[12] << 32;" in render_thread
    and "psx_game_crosshair_use_snapshot(s_present_crosshair, s_present_crosshair_captured);"
    in function_body(gl, "render_host_ui_for_swap")
    and "psx_game_crosshair_use_snapshot(0, 0);" in function_body(gl, "render_host_ui_for_swap")
    and "    if (psx_host_ui_render_apart()) {\n        if (g_menu.imgui_ready) render_crosshair_apart(width, height);\n"
    "        return;\n    }\n"
    in function_body(menu, "render_menu")
    and "disruptor_mouse_crosshair_shown" not in function_body(menu, "render_crosshair_apart")
    and "impact_indicator::shown(" not in function_body(menu, "render_crosshair_apart")
    and menu.count('gl_renderer_render_thread_sync("menu")') == 2
    and gl.count("const uint32_t ui = rth_prepare_ui();") == 3
    and gl.count("!ctx_ui_flags() && !s_ui_drawn) {\n") == 2
    and gl.count("    s_ui_drawn = ctx_ui_flags() != 0;\n") == 2,
    "a layer of the crosshair alone leaves the frame to the render thread, which draws it from what the game's thread "
    "took; the GL side reads the host UI only through the flags recorded with the present; ImGui is taken back first",
)
for present_name in ("gl_renderer_present_vram", "gl_renderer_present_wide_fbo"):
    require(
        "    if (interp_pair) {\n        interp_layer_update(ww, wh);\n" in function_body(gl, present_name),
        f"{present_name} keeps the layer when the presenter shows its pictures",
    )
    require(
        "s_present_crosshair_captured = 1;" in function_body(gl, present_name),
        f"{present_name} binds the UI to its captured crosshair",
    )
for present_name in ("gl_renderer_present", "gl_renderer_present_blank"):
    require(
        "s_present_crosshair_captured = 0;" in function_body(gl, present_name),
        f"{present_name} keeps the original static crosshair when there is no captured display band",
    )
require(
    "psx_game_impact_begin_list();" in function_body(gpu, "gpu_ws_begin_linked_list")
    and "psx_game_impact_end_list();" in function_body(gpu, "gpu_ws_end_linked_list")
    and "impact_note_draw_band((int)dst_y);" in function_body(gpu, "gp0_exec_fill_rect")
    and "impact_note_draw_band((int)draw_area_top);" in function_body(gpu, "gp0_execute_command")
    and "impact_note_draw_band(" not in function_body(gpu, "gp0_exec_draw_area_br"),
    "impact frames follow real draw commands within a GPU list, not changes to its draw area alone",
)
require(
    "!ws_frame_kinds.in_list || s_impact_noted_band != band" in function_body(gpu, "impact_note_draw_band"),
    "band deduplication in the GPU is scoped to a list, not independent direct draws",
)
presenter = function_body(gl, "interp_present")
submission = function_body(gl, "interp_submit_picture")
require(
    presenter.index("interp_draw_quad(")
    < presenter.index("interp_submit_picture(image, shown, ww, wh);")
    < presenter.index("shown_capture(1, shown);")
    < presenter.index("gl_window_swap_timed_checked(&s_present_clock, &swapped,")
    and submission.index("if (shown >= 0.0f)")
    < submission.index("interp_layer_draw(ww, wh);")
    < submission.index("interp_picture_sampled(image);")
    < submission.index("if (shown < 1.0f) interp_picture_sampled(s_interp_prev);")
    < submission.index("s_interp_draw_fence = p_glFenceSync("),
    "the presenter lays the layer over its picture before the fence the main thread waits on, the read-back and the swap",
)
layer = function_body(gl, "interp_layer_draw")
layer_update = function_body(gl[gl.index("static void interp_layer_update(") :], "interp_layer_update")
require(
    "s_layer_crosshair && s_layer_drawn_w == ww && s_layer_drawn_h == wh" in layer
    and "s_layer_scissor[2] > 0 && s_layer_scissor[3] > 0" in layer
    and re.search(
        r"if \(clip\)\s*\{\s*glEnable\(GL_SCISSOR_TEST\);\s*glScissor\([^)]+\);\s*\}\s*"
        r"glDrawArrays\([^)]+\);\s*if \(clip\) glDisable\(GL_SCISSOR_TEST\);",
        layer,
    )
    is not None
    and "psx_game_take_drawn_crosshair(s_layer_scissor)" in layer_update,
    "only a crosshair at its original drawable size can restrict the blend, and the scissor must not leak",
)
require(
    0
    <= layer.find("p_glBlendEquationSeparate(PSXGL_FUNC_ADD, PSXGL_FUNC_ADD);")
    < layer.find("glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);")
    < layer.find("glDrawArrays("),
    "the layer sets its own blend equation: the scene under it may end on the game's subtractive blend",
)
require(
    "s_layer_shown = -1;" in function_body(gl, "interp_reset_history_unlocked"),
    "a history reset drops the layer with the pictures",
)

interpolation_setter = function_body(main_cpp, "psx_host_video_set_interpolation")
require(
    interpolation_setter.count("gl_renderer_interpolation_diag") >= 2
    and "actual != enabled" in interpolation_setter
    and "return 0" in interpolation_setter,
    "live interpolation must report renderer setup failure",
)

aspect_setter = function_body(main_cpp, "psx_host_video_set_display_aspect")
aspect_taken = function_body(main_cpp, "take_pending_display_aspect")
require(
    "(numerator == 4 && denominator == 3) || (numerator == 16 && denominator == 9) ||" in aspect_setter
    and "(numerator == 21 && denominator == 9) || (numerator == 32 && denominator == 9);" in aspect_setter
    and "g_pending_display_aspect.store(" in aspect_setter
    and "g_video_aspect_num" not in aspect_setter
    and "gl_renderer_set_display_aspect(num, den);" in aspect_taken
    and "refresh_widescreen_projection();" in aspect_taken
    and "    take_pending_display_aspect();\n    update_adaptive_widescreen();\n" in main_cpp,
    "the menu's aspect is taken at the next frame and sets the renderer's aspect too: the projection refresh alone left "
    "the picture letterboxed at the old aspect",
)
adaptive_setter = function_body(main_cpp, "psx_host_video_set_adaptive_view")
require(
    "if (enabled != 0 && enabled != 1) return 0;" in adaptive_setter
    and "kPendingAdaptiveOn" in adaptive_setter
    and "g_ws_adaptive_max_num = 32;" in aspect_taken,
    "Match window takes every window ratio up to the audited 32:9",
)
require(
    "g_ws_adaptive_max_num = ws_adaptive_view_supported" in main_cpp
    and "? 32 : (ws_ultrawide_offered ? 21 : 16)" in main_cpp
    and "            ws_offered = gc.ws_offered;\n" in main_cpp
    and "            frame_interpolation_offered = gc.runtime.video_offer_frame_interpolation;\n" in main_cpp,
    "the game's widescreen and in-between frames are offered by game.toml, so a saved aspect and interpolation survive a restart",
)
scale_setter = function_body(main_cpp, "psx_host_video_set_internal_scale")
require(
    "if (scale < 1 || scale > PSX_IR_MAX_SCALE) return 0;" in scale_setter
    and "video_resolution_apply_live(PSX_IR_SCALE(scale), 0, -1)" in scale_setter,
    "the live internal scale goes through the framework's live resolution path, in range",
)

sw_header = read("psxrecomp/runtime/include/gpu_sw_renderer.h")
require(
    "#define SW_MAX_INTERNAL_SCALE 8" in sw_header and "#define GL_MAX_INTERNAL_SCALE SW_MAX_INTERNAL_SCALE" in gl,
    "renderers must share the 8x internal scale limit",
)
require(
    "if (n >= 1 && n <= 8) { s.supersampling = (int)n; s.has_supersampling = true; }" in config_cpp,
    "config and persisted internal scale must support 1x-8x",
)

fullscreen_setter = function_body(main_cpp, "psx_host_video_set_fullscreen_mode")
require(
    "if (mode < 0 || mode > 2) return 0;" in fullscreen_setter
    and "psx_window_fullscreen_set(sdl_window, &s_window_fullscreen, mode)" in fullscreen_setter
    and "g_fullscreen = mode;" in fullscreen_setter,
    "the live fullscreen setter takes the three modes, goes through the framework's window transition and keeps the choice",
)
require(
    "const int target = s_window_fullscreen.mode ? 0 :" in main_cpp,
    "the fullscreen hotkey must remain a transient toggle",
)

resize_scale = function_body(gl, "resize_gpu_raster")
for token in (
    "flush_flat_batch",
    "flush_tex_batch",
    "flush_cpu_upload",
    "new_hr_tex",
    "new_scratch_tex",
    "new_wide_tex",
    "rescale_into",
    "rebuild_replacement_stencil",
    "raster_shift",
    "gl_renderer_invalidate_present",
    "delete_scale_target",
):
    require(token in resize_scale, f"transactional GL internal-scale rebuild is missing {token}")
require(
    "gl_renderer_set_display_aspect(num, den);" in main_cpp and main_cpp.count("refresh_widescreen_projection();") >= 2,
    "aspect requests apply at a VBlank, through the framework's projection refresh",
)
for config_name, config in (
    ("game.toml", game_toml),
    ("game-widescreen.toml", game_wide_toml),
):
    require("offer_ultrawide = true" in config, f"{config_name} would clamp a saved 21:9 aspect on restart")
    require("adaptive_view = true" in config, f"{config_name} would clamp saved Match window mode off")
    require(
        'unsquash_funcs = ["0x8003A0F0"]' in config, f"{config_name} is missing the finite-skyline diagnostic candidate"
    )

require("static int s_ws_backdrop_repair_enabled = 0;" in gte, "the unvalidated finite-skyline probe must default off")

for token in (
    "SDL_SCANCODE_GRAVE",
    "SDL_SCANCODE_ESCAPE",
    'BeginTabItem("Controls")',
    'BeginTabItem("Graphics")',
    'BeginTabItem("Cheats")',
    'BeginTabItem("Audio")',
    'BeginTabItem("System")',
    "gpu_geometry_correction_set",
    "gpu_texture_correction_set",
    "psx_host_video_set_vsync",
    "psx_host_video_set_display_aspect",
    "disruptor_adaptive_resolution_set_scale",
    "psx_host_video_set_fullscreen_mode",
):
    require(token in menu, f"developer menu is missing {token}")

require(
    "#if DISRUPTOR_DEV_TOOLS\n    if (g_menu.imgui_ready && scancode_event(event, SDL_SCANCODE_GRAVE))" in menu
    and "const bool toggle = g_menu.imgui_ready && scancode_event(event, SDL_SCANCODE_GRAVE)" not in menu
    and "#if DISRUPTOR_DEV_TOOLS\n    renderer_new_frame();\n    imgui_sdl_new_frame();" in menu
    and 'BeginTabItem("Experimental")' not in menu
    and "draw_enhancements_tab();\n                draw_experimental_tab();" in menu
    and "#if DISRUPTOR_DEV_TOOLS\nconstexpr bool kDeveloperBuild = true;\n#else\nconstexpr bool kDeveloperBuild = false;\n"
    in menu
    and "return stored(settings, *find_option(key)); };\n    gl_renderer_set_ddgi_environment(kDeveloperBuild);\n"
    in menu
    and 'gl_renderer_set_ddgi_air(kDeveloperBuild && disruptor::settings::kAirLightControlsVisible && value("disruptor.air_light"));'
    in function_body(menu, "apply_lighting")
    and "inline constexpr bool kAirLightControlsVisible = false;" in read("src/game/settings/options.h")
    and "    if constexpr (kDeveloperBuild && disruptor::settings::kAirLightControlsVisible) {\n"
    '        gl_renderer_set_ddgi_air_open(value("disruptor.air_open"));\n'
    '        gl_renderer_set_ddgi_air_haze(value("disruptor.air_haze") / 100.0f);\n'
    '        gl_renderer_set_ddgi_air_sun(value("disruptor.air_sun") / 100.0f);\n'
    '        gl_renderer_set_ddgi_air_lamps(value("disruptor.air_lamps") / 100.0f);\n'
    '        gl_renderer_set_ddgi_air_shots(value("disruptor.air_shots") / 100.0f);\n'
    "    }\n"
    in function_body(menu, "apply_lighting")
    and "    if constexpr (settings::kAirLightControlsVisible) {\n        bool air = gl_renderer_ddgi_air() != 0;"
    in menu
    and '    mark("disruptor.shot_lights", gl_renderer_ddgi_lamps() != 0);\n#if DISRUPTOR_DEV_TOOLS\n' in menu
    and '        mark("disruptor.air_shots", percent(gl_renderer_ddgi_air_shots()));\n    }\n#endif\n' in menu
    and "        apply_diagnostic_view(kDeveloperBuild && settings.has_diagnostic_view &&\n" in menu
    and '#if DISRUPTOR_DEV_TOOLS\n    ImGui::Separator();\n    if (ImGui::Button("Record the screen")' in menu
    and "    ImGui::Separator();\n    draw_mission_select();\n#endif\n" in menu
    and "    if (!asked && s_ddgi_environment) {\n" in read("psxrecomp/runtime/src/gpu_gl_ddgi.c.inc")
    and "    rows();\n    if (bindings" in read("src/launcher/view.cpp")
    and '"DISRUPTOR_DEV_TOOLS": "OFF",' in read("tools/package_release.py"),
    "players can use graphics settings while Cheats, recording tools, diagnostic views and lighting overrides stay developer-only",
)

for forbidden in (
    'BeginTabItem("Diagnostics")',
    "draw_diagnostics_tab",
    "gpu_geometry_correction_stats_detailed",
    "gpu_ws_get_debug",
    "draw_billboard_aspect_diagnostic_controls",
    "draw_finite_backdrop_controls",
    "draw_far_rendering_controls",
    "gte_ws_get_sz_stats",
    "disruptor_far_rendering_get_diagnostics",
    "disruptor_far_rendering_set_depth_fade_mode",
    "PREF_PRECISE_CAMERA",
    "mark_precise_camera",
    '"Sub-byte camera presentation"',
    '"Camera presentation"',
    '"Developer build"',
    '"Widescreen sprite diagnosis"',
    '"Finite skyline diagnosis"',
    '"Experimental: Draw distance"',
):
    require(forbidden not in menu, f"public settings must omit removed debug items: {forbidden}")
require('ImGui::Begin("Disruptor Settings"' in menu, "the developer window must use the settings title")
for function_name in ("on_runtime_ready", "on_runtime_shutdown"):
    session_body = function_body(menu, function_name)
    require(
        "disruptor_high_precision_camera_set_enabled(0)" in session_body
        and "gte_ws_set_backdrop_repair_enabled(0)" in session_body,
        f"{function_name} must reset removed camera and skyline experiments",
    )

for forbidden in (
    "psx_write_byte",
    "psx_write_word",
    "psx_mod_set_native_vblank_rate",
    "PSX_FORCE_INTERP",
):
    require(forbidden not in menu, f"normal developer menu must not expose unsafe guest control {forbidden}")

flags_body = function_body(menu, "current_flags")
require(
    flags_body.index("if (disruptor_selection_wheel_open())")
    < flags_body.index("const bool replay = !g_menu.open && capsule::replay_options();")
    < flags_body.index("if (replay) return PSX_HOST_UI_VISIBLE | menu_layer;")
    and "PSX_HOST_UI_BACKEND_OPENGL ? PSX_HOST_UI_LAYER : 0u" in flags_body
    and "PSX_HOST_UI_CAPTURE_GAMEPAD |\n           PSX_HOST_UI_VISIBLE | menu_layer;" in flags_body,
    "both settings menus must keep the OpenGL presenter and viewport active",
)
for flag in (
    "PSX_HOST_UI_CAPTURE_KEYBOARD",
    "PSX_HOST_UI_CAPTURE_MOUSE",
    "PSX_HOST_UI_CAPTURE_GAMEPAD",
    "PSX_HOST_UI_VISIBLE",
):
    require(flag in flags_body, f"visible menu must request {flag}")

require(
    "pc_open(hint_parent);" in menu
    and "pc_draw(width, height);" in menu
    and "Options are not ready yet" not in menu
    and 'ImGui::Button("Open settings")' not in menu
    and menu.index("return pc_event(*event)") < menu.index("if (state_browser_event(event,")
    and "page.release_type" in menu
    and "page.capturing" in menu
    and "SDL_EVENT_GAMEPAD_BUTTON_UP" in menu
    and "SDL_EVENT_KEY_UP" in menu,
    "Options owns the input until the newly bound button has been released",
)
require(
    "psx_host_ui_game_input_captured()" in function_body(mouse, "mouse_aim_frame"),
    "mouse mod must cooperate with host menu input capture",
)
require(
    "draw_pause_row_behind_menu(width, height);" in function_body(menu, "render_menu")
    and "draw_pause_row(width, height, ImGui::GetBackgroundDrawList());" in read("src/game/ui/menu/state_browser.cpp"),
    "the host SAVE STATES line is drawn behind the modern settings, not lost or placed over the settings window",
)
state_browser = read("src/game/ui/menu/state_browser.cpp")
state_screen = read("src/game/session/state_screen.cpp")
browser_event = function_body(state_browser, "state_browser_event")
require(
    "if (state_browser_event(event, !g_menu.open)) return 1;" in function_body(menu, "on_sdl_event")
    and "if (allow_actions) poll(ui);" in browser_event
    and "psx_input_deadzone()) && allow_actions" in browser_event
    and "ui.triggers.remove(event->gdevice.which);" in browser_event
    and "ui.triggers.clear();" in browser_event,
    "settings suppress browser actions without losing held-trigger releases, disconnects or focus loss",
)
require(
    "g_hiding.load() || (paused && pause_panel_hidden())" in function_body(state_screen, "pause_draw_entry")
    and "g_pause_browser.acquire()" in function_body(state_screen, "ask_open")
    and "screen::release_pause_panel(ui.pause_generation);" in function_body(state_browser, "close")
    and "screen::release_pause_panel();" in function_body(state_browser, "poll")
    and "screen::release_pause_panel();" in function_body(state_screen, "disruptor_state_screen_loaded")
    and "if (screen::pause_panel_hidden()) return;" in function_body(state_browser, "draw_pause_row"),
    "the browser hides the entire native pause panel and its host row independently of thumbnail capture, and releases it on exit",
)
require(
    "if (!g_menu.imgui_ready && screen::pause_panel_hidden()) screen::release_pause_panel();"
    in function_body(state_browser, "poll")
    and "if (screen::pause_panel_hidden()) screen::release_pause_panel();"
    in function_body(read("src/game/session/menu_mouse.cpp"), "pause_states")
    and "g_asked && g_asked->place == browser::Place::pause" in function_body(state_screen, "release_pause_panel")
    and "g_ready && g_ready->place == browser::Place::pause" in function_body(state_screen, "release_pause_panel")
    and "g_pause_browser.owns(g_snap.generation)" in function_body(state_screen, "finish")
    and "snap.kind == Snap::Kind::scene && !screen::g_pause_browser.owns(snap.generation)"
    in function_body(state_screen, "disruptor_state_screen_frame")
    and "!screen::context_alive(ui.model.place)) {\n        close(ui);" in function_body(state_browser, "poll"),
    "losing UI or pause context cancels queued and in-flight openings and uses the held-key closing path",
)
require(
    "ui.pause_generation = generation;" in function_body(state_browser, "open")
    and "open(ui, request->place, request->generation)" in function_body(state_browser, "poll")
    and "ui.pause_generation != screen::pause_browser_generation()" in function_body(state_browser, "poll")
    and "if (!g_pause_browser.release(generation)) return;" in function_body(state_screen, "release_pause_panel"),
    "a stale browser or capture cannot close a newer pause request",
)
require(
    "draw_panel(draw, shape.panel, edge);" in function_body(state_browser, "draw_pause")
    and "draw_pause_cards(draw, ui, font, shape, edge, language);" in function_body(state_browser, "draw_pause")
    and "IM_COL32(0, 0, 0, 244)" not in function_body(state_browser, "draw_pause")
    and "browser::layout(width, height, display_aspect(), ui.model.loads_refused)"
    in function_body(state_browser, "click")
    and "browser::layout(width, height, display_aspect(), ui.model.loads_refused)"
    in function_body(state_browser, "draw_pause"),
    "the compact pause panel and its pointer use the same layout, including the hardcore notice",
)
require(
    "draw_pause_title(draw, font, title, shape, header_rule, edge);" in function_body(state_browser, "draw_pause")
    and "pause_title::compose(text)" in function_body(state_browser, "draw_pause_title")
    and "pause_title::kRed[shade]" in function_body(state_browser, "draw_pause_title")
    and "pause_title::kHeight * texel > bottom - top" in function_body(state_browser, "draw_pause_title"),
    "the pause browser uses a large cached raster title with the original red palette, confined to the header",
)
question = function_body(state_browser, "draw_question")
require(
    question.index("ui.yes =") < question.index("ui.model.hover_answer(") < question.index("draw_text(draw, font, yes,")
    and "ui.pointed && *ui.pointed != *pointer" in question
    and "ui.yes.contains(px, py), ui.no.contains(px, py)" in question
    and "ui.pointed = *pointer;" in question,
    "the confirmation updates its selected answer from current mouse hitboxes before drawing and does not override stationary keyboard input",
)

for token in (
    "disruptor_cheats_set_god_mode",
    "disruptor_cheats_grant_all_weapons",
    "Grant all weapons + psionics",
    "marked as cheated",
):
    require(token in menu or token in cheats_h, f"Cheats tab is missing {token}")
require(
    "psx_mod_register_function_entry_plugin" in cheats and "0x80020DD8u" in cheats and "cpu->gpr[4] = 0u" in cheats,
    "God mode must neutralise the audited central damage invocation",
)
require(
    "psx_netplay_active()" in cheats and "psx_mod_game_started()" in cheats,
    "cheats must fail closed outside gameplay and during netplay",
)
require("SDL_" not in cheats and "sio_" not in cheats, "cheat semantics must not synthesize host or guest input")
for forbidden in ("has_god_mode", "has_all_weapons", "PREF_GOD", "PREF_CHEAT"):
    require(
        forbidden not in config_h and forbidden not in config_cpp and forbidden not in menu,
        f"cheat setting must remain session-only: {forbidden}",
    )
require(
    "disruptor_cheats_reset_session();" in function_body(menu, "on_runtime_ready")
    and "disruptor_cheats_reset_session();" in function_body(menu, "on_runtime_shutdown"),
    "cheat toggles must reset at both session boundaries",
)

for token in (
    "DISRUPTOR_FAR_RENDERING_RETAIL",
    "DISRUPTOR_FAR_RENDERING_EXTENDED",
    "DISRUPTOR_FAR_RENDERING_FAR",
    "DISRUPTOR_FAR_RENDERING_DEPTH_FADE_RETAIL",
    "DISRUPTOR_FAR_RENDERING_DEPTH_FADE_DISABLED",
    "DisruptorFarRenderingDiagnostics",
    "disruptor_far_rendering_set_preset",
    "disruptor_far_rendering_set_depth_fade_mode",
    "disruptor_far_rendering_get_depth_fade_mode",
    "disruptor_far_rendering_get_diagnostics",
    "disruptor_far_rendering_reset_session",
):
    require(token in far_rendering_h, f"far-rendering session ABI is missing {token}")

require(
    "disruptor_far_rendering_reset_session();" in function_body(menu, "on_runtime_ready")
    and "disruptor_far_rendering_reset_session();" in function_body(menu, "on_runtime_shutdown"),
    "far-rendering presets must reset at both session boundaries",
)
for forbidden in ("has_depth_fade", "depth_fade_mode"):
    require(
        forbidden not in config_h and forbidden not in config_cpp,
        f"the depth fade switch must remain outside persistence: {forbidden}",
    )
require(
    "mark_depth_fade" not in menu and "PREF_DEPTH_FADE" not in menu,
    "the depth fade switch must not enter the menu preference layer",
)

for token in (
    "has_frame_interpolation_blend",
    "has_mouse_aim",
    "has_modern_controls",
    "has_horizontal_sensitivity",
    "has_invert_horizontal",
    "has_vertical_look",
    "has_vertical_sensitivity",
    "has_invert_vertical",
    "has_high_precision_camera",
    "has_geometry_correction",
    "has_perspective_textures",
    "has_master_volume",
    "has_audio_muted",
):
    require(token in config_h and token in config_cpp, f"settings.toml schema is missing {token}")

save_body = function_body(config_cpp, "save_user_settings")
require(
    "temporary" in save_body
    and "atomic_replace_user_settings" in save_body
    and "std::ofstream f(temporary" in save_body,
    "settings must be serialized to a sibling temporary file",
)
require(
    "MoveFileExW" in config_cpp and "MOVEFILE_REPLACE_EXISTING" in config_cpp and "std::rename" in config_cpp,
    "settings publication must atomically replace on Windows and POSIX",
)

require(
    "load_preferences_for_session();" in function_body(menu, "on_runtime_ready"),
    "preferences must load independently of opening the ImGui menu",
)
require(
    'follow_scheme(disruptor_modern_controls_enabled() != 0, !env_override_present("PSX_DISRUPTOR_MODERN_CONTROLS"));'
    in function_body(menu, "apply_saved_preferences")
    and "    follow_scheme(enabled, true);\n    disruptor_modern_controls_set_enabled(enabled ? 1 : 0);\n"
    in function_body(menu, "set_modern_controls_live")
    and "apply_modern_keybinds" not in menu
    and "base_keybinds" not in menu,
    "the keys follow the scheme by keybinds.ini's one layout, saved unless the environment chose the scheme",
)
for token in (
    'option_toggle("disruptor.vertical_look", &vertical_look)',
    'option_slider("disruptor.vertical_sensitivity", &vertical_sensitivity)',
    'option_toggle("disruptor.invert_vertical", &invert_y)',
    "Recenter vertical view",
    "disruptor_mouse_set_vertical_look_enabled",
    "disruptor_mouse_set_vertical_sensitivity",
    "disruptor_mouse_set_invert_vertical",
):
    require(token in menu, f"vertical-look menu is missing {token}")
for token in (
    "PSX_DISRUPTOR_VERTICAL_LOOK",
    "PSX_DISRUPTOR_MOUSE_SENSITIVITY_Y",
    "PSX_DISRUPTOR_MOUSE_INVERT_Y",
):
    require(token in menu or token in mouse, f"vertical settings precedence is missing {token}")
require(
    "take_relative_motion" in mouse
    and mouse.count("take_relative_motion()") == 3
    and "        motion.x += g_mouse.late_x;\n" in mouse
    and "    g_mouse.late_x += motion.x;\n" in mouse,
    "mouse X/Y come from one relative sample at the VBlank and one at the renderer's entry, whose turn waits for the next VBlank",
)
require(
    "kMaximumPitchUnits = 22.0" in mouse
    and "disruptor_vertical_camera_set_requested_pitch" in mouse
    and "disruptor_vertical_camera_recenter" in mouse
    and "disruptor_vertical_camera_input_allowed()" in mouse,
    "vertical input must use the bounded camera/weapon-aim sink",
)
shutdown_body = function_body(menu, "on_runtime_shutdown")
require(
    "flush_preferences();" in shutdown_body
    and shutdown_body.index("flush_preferences();") < shutdown_body.index("ImGui_ImplOpenGL3_Shutdown"),
    "dirty preferences must flush before UI/renderer teardown",
)
require("io.IniFilename = nullptr" in menu, "unreviewed ImGui layout state must remain outside persistence")
require(
    "PSX_DISABLE_FRAME_INTERPOLATION=1" in cmake, "a Disruptor build must be able to compile frame interpolation out"
)
for forbidden in (
    "psx_host_video_set_interpolation",
    "psx_host_video_get_interpolation",
    "gl_renderer_interpolation_diag",
    "draw_geometry_interpolation_stats",
    "mark_interpolation_",
    "PREF_INTERP_",
    "PSX_HOST_UI_SUSPEND_INTERPOLATION",
    '"Frame interpolation"',
    '"Interpolation mode"',
    '"Presentation target"',
):
    require(forbidden not in menu, f"disabled interpolation must not enter the menu: {forbidden}")
require(
    "#ifdef PSX_DISABLE_FRAME_INTERPOLATION" in interpolation_setter
    and "return enabled ? 0 : 1;" in interpolation_setter,
    "the live API must reject interpolation activation in disabled builds",
)
require(
    "/* Retain the framework ABI while the experimental presenter is compiled out." in gl
    and 'fprintf(stdout, "psxrecomp: GL frame interpolation disabled (build; host %.1f Hz)\\n",' in gl,
    "mods must not enable compiled-out interpolation: the renderer's compiled-out setter only reports it off",
)
require(
    '#ifndef PSX_DISABLE_FRAME_INTERPOLATION\n#include "gpu_gl_temporal.c.inc"' in gl
    and "#define interp_capture(...) 0" in gl
    and "#define temporal_draw(...) ((void)0)" in gl
    and "#define temporal_begin(...) ((void)0)" in gl,
    "disabled builds must omit temporal recording and the presenter worker",
)

aspect_controls = function_body(menu, "draw_aspect_controls")
for token in (
    'Checkbox("Widescreen"',
    'option_list("video.aspect_ratio", &selected, 1)',
    "psx_host_video_get_display_aspect",
    "psx_host_video_set_display_aspect",
    "psx_host_video_get_adaptive_view",
    "psx_host_video_set_adaptive_view",
    "mark_aspect",
    'draw_status_badge("LIVE"',
):
    require(token in aspect_controls, f"live aspect controls are missing {token}")

scale_controls = function_body(menu, "draw_internal_resolution_controls")
for token in (
    'SeparatorText("Rendering resolution")',
    'option_list("video.supersampling", &selected)',
    "kScaleCount = 8",
    "disruptor_adaptive_resolution_set_scale",
    "mark_supersampling",
    'draw_status_badge("LIVE"',
):
    require(token in scale_controls, f"live internal-resolution controls are missing {token}")
display_controls = function_body(menu, "draw_display_tab")
window_controls = function_body(menu, "draw_fullscreen_controls")
require(
    window_controls.index('option_list("video.fullscreen"')
    < window_controls.index('option_list("video.vsync"')
    < window_controls.index('option_list("disruptor.resolution"')
    and display_controls.index('option_slider("disruptor.hud_scale"')
    < display_controls.index('option_toggle("disruptor.dynamic_resolution"')
    < display_controls.index("psx_host_video_get_internal_scale"),
    "the display page groups syncing with the window and ends with the live HUD scale and dynamic resolution",
)
require(
    'void mark_supersampling(int value) { mark("video.supersampling", value - 1); }\n' in menu
    and MERGED in function_body(menu, "merge_dirty_preferences")
    and "void set_scale(Settings& settings, int index) { settings.has_supersampling = true; "
    "settings.supersampling = index + 1; }\n"
    in options
    and "saved<&Settings::has_supersampling>, scale, set_scale)" in options,
    "internal scale must be merged into the user settings",
)
require(
    'changed("video.supersampling")' in function_body(menu, "apply_pending_preferences")
    and "disruptor_adaptive_resolution_set_scale" in function_body(menu, "apply_pending_preferences"),
    "a pending internal scale must survive a soft runtime session",
)
require(
    'BulletText("Supersampling/internal framebuffer allocation")' not in menu,
    "live internal scale must not remain listed as restart-only",
)

fullscreen_controls = function_body(menu, "draw_fullscreen_controls")
for token in (
    'SeparatorText("Window presentation")',
    'option_list("video.fullscreen", &mode)',
    "psx_host_video_get_fullscreen_mode",
    "psx_host_video_set_fullscreen_mode",
    "mark_fullscreen",
    'draw_status_badge("LIVE"',
    "runtime rejected the requested display mode",
    "Alt+Enter remains",
    "does not overwrite the ",
    "saved mode",
):
    require(token in fullscreen_controls, f"live fullscreen controls are missing {token}")
require(
    'void mark_fullscreen(int value) { mark("video.fullscreen", value); }\n' in menu
    and MERGED in function_body(menu, "merge_dirty_preferences")
    and "write<&Settings::has_fullscreen, &Settings::fullscreen>)" in options,
    "explicit fullscreen selections must be merged into user settings",
)
require(
    'changed("video.fullscreen")' in function_body(menu, "apply_pending_preferences")
    and "psx_host_video_set_fullscreen_mode" in function_body(menu, "apply_pending_preferences"),
    "a pending fullscreen selection must survive a soft runtime session",
)
require(
    "settings.has_fullscreen" in function_body(menu, "apply_saved_preferences")
    and "psx_host_video_set_fullscreen_mode" in function_body(menu, "apply_saved_preferences"),
    "saved fullscreen mode must be restored for a soft runtime session",
)
require(
    "mark_fullscreen" not in function_body(menu, "on_sdl_event"),
    "menu event handling must not persist transient fullscreen hotkeys",
)

audio_controls = function_body(menu, "draw_audio_tab")
for token in (
    'SeparatorText("Audio output")',
    'option_slider("audio.master_volume", &volume)',
    'option_list("disruptor.bass_cut", &bass)',
    "disruptor_bass_cut_set(bass);",
    "mark_bass_cut(bass);",
    'option_toggle("disruptor.mute_in_background", &in_background)',
    'option_toggle("audio.muted", &muted)',
    "psx_host_audio_get_master_volume",
    "psx_host_audio_set_master_volume",
    "psx_host_audio_get_mute_in_background",
    "psx_host_audio_set_mute_in_background",
    "psx_host_audio_get_muted",
    "psx_host_audio_set_muted",
    "mark_master_volume",
    "mark_mute_in_background",
    "mark_audio_muted",
    'draw_status_badge("LIVE"',
    "game audio state and saves are unchanged",
):
    require(token in audio_controls, f"live host-audio controls are missing {token}")
require(
    "psx_host_audio" not in function_body(menu, "draw_system_tab"),
    "the sound is on its own Audio tab, as on the launcher's Audio page",
)
merge_preferences = function_body(menu, "merge_dirty_preferences")
require(
    'void mark_master_volume(int value) { mark("audio.master_volume", value); }\n' in menu
    and 'void mark_audio_muted(bool value) { mark("audio.muted", value); }\n' in menu
    and 'void mark_mute_in_background(bool value) { mark("disruptor.mute_in_background", value); }\n' in menu
    and MERGED in merge_preferences
    and "write<&Settings::has_master_volume, &Settings::master_volume>)" in options
    and '    toggle<&Settings::has_audio_muted, &Settings::audio_muted>("audio.muted",' in options,
    "host-audio selections must be merged into user settings",
)
pending_preferences = function_body(menu, "apply_pending_preferences")
require(
    'changed("audio.master_volume")' in pending_preferences
    and "psx_host_audio_set_master_volume" in pending_preferences
    and 'changed("audio.muted")' in pending_preferences
    and "psx_host_audio_set_muted" in pending_preferences
    and 'changed("disruptor.mute_in_background")' in pending_preferences
    and "psx_host_audio_set_mute_in_background" in pending_preferences,
    "pending host-audio settings must survive a soft runtime session",
)
saved_preferences = function_body(menu, "apply_saved_preferences")
require(
    "settings.has_master_volume" in saved_preferences
    and "psx_host_audio_set_master_volume" in saved_preferences
    and "settings.has_audio_muted" in saved_preferences
    and "psx_host_audio_set_muted" in saved_preferences
    and "settings.has_mute_in_background" in saved_preferences
    and "psx_host_audio_set_mute_in_background" in saved_preferences,
    "saved host-audio settings must restore for a soft runtime session",
)

volume_setter = function_body(main_cpp, "psx_host_audio_set_master_volume")
require(
    "host_volume_set(percent);" in volume_setter
    and "s_volume = clamp_pct(percent);" in read("psxrecomp/runtime/src/host_osd.c"),
    "master-volume API must validate and publish 0..100 percent",
)
require(
    "s_audio_muted = muted != 0;" in function_body(main_cpp, "psx_host_audio_set_muted"),
    "mute API must publish a boolean latch",
)
background_setter = function_body(main_cpp, "psx_host_audio_set_mute_in_background")
focus = function_body(main_cpp, "audio_track_window_focus")
require(
    "if (enabled != 0 && enabled != 1) return 0;" in background_setter
    and "g_audio_mute_in_background.store" in background_setter
    and "SDL_WINDOW_INPUT_FOCUS" in focus
    and "g_audio_window_in_background.store" in focus
    and main_cpp.index("        psx_game_after_input();\n") < main_cpp.index("        audio_track_window_focus();\n")
    and "(void)psx_host_audio_set_mute_in_background(settings.has_mute_in_background && settings.mute_in_background);"
    in function_body(read("src/game/host.cpp"), "psx_game_settings_loaded"),
    "mute in the background is its own latch beside the player's mute, the window's focus is read once a frame, "
    "and the saved choice applies at start in a build without the menu too",
)
require(
    "    const int vol = audio_silenced() ? 0 : host_volume_get();\n" in main_cpp
    and "    const float vol = audio_silenced() ? 0.0f : (float)host_volume_get() / 100.0f;\n" in main_cpp
    and "g_audio_window_in_background.load" in function_body(main_cpp, "audio_silenced"),
    "both host outputs take the player's volume, silenced by the mute and by the background mute",
)
require(
    main_cpp.index("if (us.has_master_volume) host_volume_set(us.master_volume);")
    < main_cpp.index("psx_sdl_audio_open(")
    and main_cpp.index("if (us.has_audio_muted) s_audio_muted") < main_cpp.index("psx_sdl_audio_open("),
    "persisted host-audio controls must load before the audio device opens",
)
host = read("src/game/host.cpp")
require(
    main_cpp.count("psx_game_audio_output(") == 2
    and (audio_pump := function_body(main_cpp, "sdl_audio_pump")).index(
        "    frames = host_frames;\n#ifdef PSX_HAS_GAME_HOST\n    psx_game_audio_output(sdl_audio_buf, frames, 44100);\n"
    )
    < audio_pump.index("if (sdl_audio_fadein_left > 0)")
    < audio_pump.index("const int vol = audio_silenced() ? 0 : host_volume_get();")
    < audio_pump.index("rab_push(&s_drc, sdl_audio_buf, frames);")
    and (audio_update := function_body(main_cpp, "sdl_audio_update")).index(
        "tail = (int)spu_output_pop(sdl_audio_buf, (uint32_t)tail);"
    )
    < audio_update.index("psx_game_audio_output(sdl_audio_buf, tail, 44100);")
    < audio_update.index("sdl_audio_gain_ramp(sdl_audio_buf, tail, g0, 0.0f);")
    and "disruptor::audio::shape_output(stereo, frames, rate);" in function_body(host, "psx_game_audio_output")
    and "disruptor_bass_cut_set(settings.has_bass_cut ? settings.bass_cut : PSXRecompV4::kDisruptorBassCutDefault);"
    in function_body(host, "psx_game_settings_loaded"),
    "the bass cut shapes the SPU's output where it is rendered, before every fade, gain and the bridge, so a mute "
    "or a fade to silence ends in silence, and the saved cut applies at start in a build without the menu too",
)
require(
    "bridge_joined = s_drc.primed != 0;" in audio_update
    and "sdl_audio_fadein_left = bridge_joined ? 0 : sdl_audio_fade_samples;" in audio_update,
    "after a sink the producer ramp is skipped only when the bridge joined playable PCM, a depleted ring keeps it",
)

for function_name in ("on_runtime_ready", "on_runtime_shutdown"):
    session_body = function_body(menu, function_name)
    require(
        "disruptor_billboard_aspect_all_site_mask" in session_body
        and "disruptor_billboard_aspect_set_site_mask" in session_body,
        f"{function_name} must restore every billboard repair path",
    )
require(
    'g_preferences.changed.insert(find_option("video.aspect_ratio"));' in function_body(menu, "mark_aspect")
    and MERGED in function_body(menu, "merge_dirty_preferences")
    and "    settings.has_aspect_ratio = settings.has_adaptive_view = true;\n"
    "    settings.adaptive_view = index == window_aspect;\n"
    in options
    and "aspect_saved, aspect, set_aspect)" in options,
    "fixed and adaptive aspect choices must persist atomically",
)
require(
    'changed("video.aspect_ratio")' in function_body(menu, "apply_pending_preferences")
    and "psx_host_video_set_display_aspect" in function_body(menu, "apply_pending_preferences")
    and "psx_host_video_set_adaptive_view" in function_body(menu, "apply_pending_preferences"),
    "a pending aspect choice must survive a soft runtime session",
)
require(
    "        if (us.has_frame_interpolation)\n            g_frame_interpolation = us.frame_interpolation ? 1 : 0;\n"
    in main_cpp
    and "            !gpu_geometry_correction_enabled())\n            g_frame_interpolation = 0;\n" in main_cpp,
    "a saved in-between frames switch must be restored, and geometry in-between frames never without exact geometry",
)

saved = function_body(menu, "apply_saved_preferences")
require(
    '    if ((!replay || settings.has_geometry_correction) &&\n        !env_override_present("PSX_GEOMETRY_CORRECTION"))\n'
    in saved
    and '    if ((!replay || settings.has_perspective_textures) &&\n        !env_override_present("PSX_TEXTURE_CORRECTION")) {\n'
    in saved
    and "    pgxp_cfg.video_geometry = g_video_geometry_correction || gpu_geometry_correction_enabled();\n" in main_cpp
    and 'std::getenv("PSX_TEXTURE_CORRECTION")' in main_cpp,
    "saved enhancements must load before explicit environment overrides",
)
require(
    "UserSettings seed =" in main_cpp
    and "load_user_settings(" in main_cpp[main_cpp.index("UserSettings seed =") : main_cpp.index("seed.renderer =")],
    "a generic launcher save must merge rather than drop game-owned fields",
)

require(
    "PSX_DISRUPTOR_MODERN_CONTROLS = if" not in run_ps1
    and "PSX_TEXTURE_CORRECTION = if" not in run_ps1
    and "$env:PSX_DISRUPTOR_MOUSE_AIM = '0'" not in run_ps1,
    "PowerShell must not synthesize disabling overrides for absent switches",
)
require(
    "[switch]$VerticalLook" in run_ps1
    and "PSX_DISRUPTOR_VERTICAL_LOOK" in run_ps1
    and "--vertical-look" in run_sh
    and "PSX_DISRUPTOR_VERTICAL_LOOK=1" in run_sh,
    "launchers must expose an explicit vertical-look opt-in",
)
require(
    "PSX_DISRUPTOR_VERTICAL_LOOK = if" not in run_ps1 and "export PSX_DISRUPTOR_VERTICAL_LOOK=0" not in run_sh,
    "launchers must not synthesize a disabling vertical override",
)
require(
    "export PSX_DISRUPTOR_MODERN_CONTROLS=$MODERN_CONTROLS" not in run_sh
    and "export PSX_DISRUPTOR_MOUSE_AIM=0" not in run_sh,
    "POSIX launcher must not synthesize disabling overrides",
)
require(
    "--perspective-textures" in run_sh and "PERSPECTIVE_TEXTURES=1; GEOMETRY_CORRECTION=1" in run_sh,
    "POSIX perspective-texture launch must explicitly imply geometry",
)
require(
    "PSX_VIDEO_ASPECT'] = '16:9'" in run_ps1 and "export PSX_VIDEO_ASPECT=16:9" in run_sh,
    "explicit widescreen launch switches must override a saved aspect",
)

shared_keys = set(re.findall(r'\b(?:toggle|choice|slider)(?:<[^>]*>)?\(\s*"([\w.]+)"', options))
staged_keys = set(re.findall(r'\bmark\("([\w.]+)"', menu)) | set(
    re.findall(r'g_preferences\.changed\.insert\(\s*find_option\("([\w.]+)"\)\)', menu)
)
applied_keys = set(re.findall(r'\bchanged\("([\w.]+)"\)', function_body(menu, "apply_pending_preferences")))
legacy_light_offsets = {"disruptor.sun_turn", "disruptor.sun_raise"}
launcher_only = {"disruptor.hd_movies", "video.renderer"}
restart_only = {"disruptor.enhanced_skyboxes"}
automatic_render_controls = {
    "disruptor.render_thread",
    "disruptor.geometry_correction",
    "disruptor.perspective_textures",
    "disruptor.gap_filling",
    "disruptor.depth_sorted_world",
    "disruptor.high_precision_camera",
    "disruptor.smooth_fade",
    "disruptor.camera_projection",
}
fixed_light_amounts = {
    "disruptor.probe_strength",
    "disruptor.shadow_strength",
    "disruptor.shadow_fill",
    "disruptor.shadow_underneath",
    "disruptor.shot_light_strength",
}
require(
    len(shared_keys) == 96
    and staged_keys
    == shared_keys
    - legacy_light_offsets
    - fixed_light_amounts
    - automatic_render_controls
    - launcher_only
    - {"disruptor.sun_lighting"}
    and applied_keys
    == shared_keys
    - legacy_light_offsets
    - fixed_light_amounts
    - automatic_render_controls
    - launcher_only
    - restart_only
    and all(f'option_slider("{key}"' not in function_body(menu, "draw_lighting") for key in fixed_light_amounts)
    and set(re.findall(r'\bfind_option\("([\w.]+)"', menu)) <= shared_keys,
    "the menu stages editable options and keeps the fixed lighting amounts out of its controls",
)
require(
    "gpu_geometry_correction_set(!replay || settings.geometry_correction)" in menu
    and "(!replay || settings.perspective_textures) && gpu_geometry_correction_enabled()" in menu
    and "gl_renderer_set_gap_fill(!replay || settings.gap_filling)" in menu
    and "gl_renderer_set_world_depth(!replay || settings.depth_sorted_world)" in menu
    and "apply_smooth_turn(true)" in menu
    and "disruptor_camera_projection_set(settings::camera_projection_for(settings, settings::camera_replay_override()));"
    in menu
    and "disruptor_mouse_aim_set_enabled(mouse_aim ? 1 : 0)" in menu,
    "geometry improvements and smooth turning apply at normal startup with mouse input still under its own switch",
)
require(
    "#if DISRUPTOR_DEV_TOOLS\n    float place[4];\n    const int mission = gl_renderer_ddgi_sun_get(place);\n"
    in function_body(menu, "draw_lighting")
    and "gl_renderer_ddgi_sun_set_mission(mission, sun_now);" in function_body(menu, "draw_lighting")
    and "mark_sun(mission, amounts);" in function_body(menu, "draw_lighting")
    and "g_preferences.pending.sky_light_offsets[mission] = {amounts[0], amounts[1]};"
    in function_body(menu, "mark_sun")
    and "settings.sky_light_offsets[mission] = offset;" in function_body(menu, "merge_dirty_preferences"),
    "the developer light controls stage and save their changes under the displayed mission",
)
require(
    'void mark_vsync(int value) { mark("video.vsync", value + 1); }\n' in menu
    and "    g_preferences.pending.horizontal_sensitivity = value;\n"
    "    g_preferences.changed.insert(\n"
    '        find_option("disruptor.horizontal_sensitivity"));\n'
    in function_body(menu, "mark_sensitivity")
    and "    g_preferences.pending.vertical_sensitivity = value;\n"
    "    g_preferences.changed.insert(\n"
    '        find_option("disruptor.vertical_sensitivity"));\n'
    in function_body(menu, "mark_vertical_sensitivity")
    and "(void)disruptor_mouse_set_horizontal_sensitivity(\n            pending.horizontal_sensitivity);"
    in function_body(menu, "apply_pending_preferences")
    and "int vsync(const Settings& settings) { return std::clamp(settings.vsync + 1, 0, 2); }\n" in options
    and "    return static_cast<int>(std::lround(settings.*Value * 1000.0));\n" in options
    and "    settings.*Value = value / 1000.0;\n" in options,
    "a value the menu holds in its own unit must be staged in the shared table's, and a sensitivity kept whole "
    "for the running game and rounded only where it is written",
)
require(
    STAGED in menu
    and "    return g_preferences.changed.contains(find_option(key));\n" in menu
    and "    std::set<const Option *> changed;\n" in menu
    and "        return !changed.empty() || !pending.sky_light_offsets.empty() ||\n"
    "               language_disc_changed || diagnostic_view_changed || menu_size_changed;\n"
    in menu
    and "        changed.clear();\n        pending.sky_light_offsets.clear();\n"
    "        language_disc_changed = diagnostic_view_changed = menu_size_changed = false;\n"
    in menu
    and "if (g_preferences.menu_size_changed) settings.settings_menu_size = pending.settings_menu_size;"
    in function_body(menu, "merge_dirty_preferences")
    and "    if (!g_preferences.dirty()) return true;\n" in function_body(menu, "flush_preferences")
    and "    g_preferences.clean();\n    g_preferences.save_failed = false;\n"
    in function_body(menu, "flush_preferences")
    and "PreferenceDirty" not in menu
    and "PREF_" not in menu
    and "    list(APPEND DISRUPTOR_EXTRA_SOURCES\n"
    '        "${CMAKE_CURRENT_SOURCE_DIR}/src/game/settings/options.cpp"\n'
    '        "${CMAKE_CURRENT_SOURCE_DIR}/src/game/ui/menu/preferences.cpp"\n'
    in cmake,
    "a save merges the shared options and the in-game window size into the current file, then clears each dirty flag",
)

HELPERS = (
    "bool option_toggle(const char *key, bool *value) {\n"
    "    const Option &option = *find_option(key);\n"
    "    const bool held = option.highest == 0;\n"
    "    if (held) ImGui::BeginDisabled();\n"
    "    const bool moved = ImGui::Checkbox(option.label, value);\n"
    "    if (held) ImGui::EndDisabled();\n"
    "    disruptor::ui::hint(option.hint);\n"
    '    if (option.notice) ImGui::TextColored(ImVec4(0.878f, 0.643f, 0.227f, 1.0f), "%s", option.notice);\n'
    "    return moved && !held;\n"
    "}\n"
    "\n"
    "bool option_slider(const char *key, int *value) {\n"
    "    const Option &option = *find_option(key);\n"
    '    const char *format = option.unit == Unit::percent ? "%d%%" : option.unit == Unit::degrees ? "%d\\xc2\\xb0" : "%d";\n'
    "    const bool moved =\n"
    "        ImGui::SliderInt(option.label, value, option.lowest, option.highest,\n"
    "                         format, ImGuiSliderFlags_AlwaysClamp);\n"
    "    disruptor::ui::hint(option.hint);\n"
    "    return moved;\n"
    "}\n"
    "\n"
    "bool option_slider(const char *key, float *value) {\n"
    "    const Option &option = *find_option(key);\n"
    "    // Shown as a multiple of what a new installation has, as the launcher shows it.\n"
    "    const float unit = static_cast<float>(option.initial) / 1000.0f;\n"
    "    float times = *value / unit;\n"
    "    const bool moved = ImGui::SliderFloat(\n"
    "        option.label, &times, option.lowest / 1000.0f / unit,\n"
    '        option.highest / 1000.0f / unit, times < 1.0f ? "%.2fx" : "%.1fx",\n'
    "        ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_NoRoundToFormat);\n"
    "    if (moved) *value = times * unit;\n"
    "    disruptor::ui::hint(option.hint);\n"
    "    return moved;\n"
    "}\n"
    "\n"
    "bool option_list(const char *key, int *index, size_t skipped) {\n"
    "    const Option &option = *find_option(key);\n"
    "    const auto offered = option.choices.first(std::min(option.choices.size(), static_cast<size_t>(option.highest + 1)));\n"
    "    const auto shown = offered.subspan(std::min(skipped, offered.size()));\n"
    "    const bool moved = ImGui::Combo(option.label, index, shown.data(),\n"
    "                                    static_cast<int>(shown.size()));\n"
    "    disruptor::ui::hint(option.hint);\n"
    '    if (option.notice) ImGui::TextColored(ImVec4(0.878f, 0.643f, 0.227f, 1.0f), "%s", option.notice);\n'
    "    return moved;\n"
    "}\n"
)
shared_labels = re.findall(r'\b(?:toggle(?:<[^>]*>)?|choice|slider)\(\s*"[\w.]+",\s*"([^"]+)"', options)
shared_choices = re.findall(
    r'"([^"]+)"', "".join(re.findall(r"constexpr const char\* \w+\[\] = \{([^}]*)\};", options))
)
drawn_keys = set(re.findall(r'\boption_(?:toggle|slider|list)\("([\w.]+)"', menu)) | set(
    re.findall(r'find_option\("([\w.]+)"\)->label', menu)
)
present = read("src/game/frame/present_rate.cpp")
automatic_lighting = {"disruptor.probe_lighting", "disruptor.sun_lighting"}
require(
    HELPERS in menu
    and "bool option_list(const char *key, int *index, size_t skipped = 0);\n" in menu
    and len(shared_labels) == len(shared_keys)
    and drawn_keys == shared_keys - fixed_light_amounts - automatic_lighting - automatic_render_controls - launcher_only
    and not [text for text in [*shared_labels, *shared_choices] if f'"{text}"' in menu + present]
    and "    static constexpr int kScaleCount = 8;\n" in menu
    and '"1x (native)", "2x", "3x", "4x", "5x", "6x", "7x", "8x"' in options
    and '{"4:3", "16:9", "21:9", "32:9", "Match window (up to 32:9)"}' in options
    and '{"Windowed", "Borderless fullscreen", "Exclusive fullscreen"}' in options
    and '{"Adaptive", "Immediate (Off)", "Synchronised (On)"}' in options
    and '"Sensitivity", 80,\n           "", 5, 2000, Unit::thousandths,' in options
    and '"Vertical Sensitivity", 80,\n           "", 5, 2000, Unit::thousandths,' in options
    and '"Master Volume", 100,\n           "", 0, 100, Unit::percent,' in options,
    "the menu must draw each editable option using the table's label, bounds and choices",
)

RULE = (
    "bool applies(const Option& option, const std::function<bool(const Option&)>& on) {\n"
    "    if (option.kind == Kind::toggle && option.highest == 0) return false;\n"
    "    return std::all_of(option.needs.begin(), option.needs.end(), [&](const char* key) {\n"
    "        const Option* needed = find_option(key);\n"
    "        return needed && on(*needed) && applies(*needed, on);\n"
    "    });\n"
    "}\n"
)
LIVE = (
    "bool prerequisite_on(const Option &option) {\n"
    "    const std::string_view key(option.key);\n"
    '    if (key == "disruptor.geometry_correction")\n'
    "        return gpu_geometry_correction_enabled() != 0;\n"
    '    if (key == "disruptor.mouse_aim") return disruptor_mouse_aim_enabled() != 0;\n'
    '    if (key == "disruptor.ambient_occlusion") return gl_renderer_ssao() != 0;\n'
    '    if (key == "disruptor.probe_lighting") return gl_renderer_ddgi() != 0;\n'
    '    if (key == "disruptor.dynamic_shadows") return gl_renderer_ddgi_shadows() != 0;\n'
    '    if (key == "disruptor.shot_lights") return gl_renderer_ddgi_lamps() != 0;\n'
    '    if (key == "disruptor.sun_lighting") return gl_renderer_ddgi_sun() != 0;\n'
    '    if (key == "disruptor.air_light") return gl_renderer_ddgi_air() != 0;\n'
    '    if (key == "disruptor.vertical_look") return disruptor_mouse_vertical_look_enabled() != 0;\n'
    '    if (key == "disruptor.crosshair") return disruptor_mouse_crosshair() != 0;\n'
    '    if (key == "disruptor.impact_indicator") return impact_indicator::enabled();\n'
    '    if (key == "disruptor.number_keys") return disruptor_number_keys_enabled() != 0;\n'
    '    if (key == "disruptor.stick_layout") return disruptor::sticks::tuning().layout != disruptor::sticks::Layout::classic;\n'
    '    if (key == "disruptor.achievements_popups") return disruptor::achievements::presentation().popups;\n'
    '    if (key == "disruptor.separate_vertical_speed")\n'
    "        return disruptor_mouse_vertical_follows_horizontal() == 0;\n"
    "    return false;\n"
    "}\n"
    "\n"
    "}  // namespace\n"
    "\n"
    "bool applies(const char *key) {\n"
    "    return disruptor::settings::applies(*find_option(key), prerequisite_on);\n"
    "}\n"
)
key_names = dict(re.findall(r'constexpr const char\* (\w+_key) = "([\w.]+)";', options))
needs_lists = {
    name: [key_names[word.strip()] for word in words.split(",")]
    for name, words in re.findall(r"constexpr const char\* (needs_\w+)\[\] = \{([^}]*)\};", options)
}
table_rows = re.split(
    r"\n    (?=toggle[<(]|choice\(|slider\()", options[options.index("constexpr Option option_list[]") :]
)[1:]
needing = {}
for row in table_rows:
    row = row.split("\n};")[0]
    ending = re.search(r"\b(needs_\w+)(?:, (?:\w+_offered|0)(?:,\s*\"[^\"]*\")?)?\),?\s*$", row)
    if ending:
        key = re.search(r'"([\w.]+)"', row)
        assert key is not None
        needing[key[1]] = needs_lists[ending[1]]
asked = set(re.findall(r'\bapplies\("([\w.]+)"\)', menu))
told = set(re.findall(r'key == "([\w.]+)"', function_body(menu, "prerequisite_on")))
require(
    RULE in options
    and LIVE in menu
    and len(needing) == 53
    and needing["disruptor.field_of_view"] == ["disruptor.geometry_correction"]
    and needing["disruptor.camera_projection"] == ["disruptor.geometry_correction"]
    and needing["disruptor.high_precision_camera"] == ["disruptor.mouse_aim", "disruptor.geometry_correction"]
    and asked
    == set(needing)
    - {"video.frame_interpolation_fps"}
    - fixed_light_amounts
    - automatic_lighting
    - automatic_render_controls
    and told == {key for keys in needing.values() for key in keys} - {"video.frame_interpolation"}
    and "    if (!enabled) ImGui::BeginDisabled();\n" in function_body(present, "disruptor_present_rate_control")
    and "if (!geometry)" not in menu
    and "turn_applies = mouse_aim" not in menu,
    "the menu must grey a control by the shared table's rule alone, asked of the running game, and the "
    "rate control must grey itself while in-between frames are off",
)


def greyed_by_own_rule(source: str, key: str) -> bool:
    rule = re.search(r'const bool (\w+) =[^;]*\bapplies\("' + re.escape(key) + r'"\)[^;]*;\n', source)
    if rule is None:
        return False
    begin, end = f"    if (!{rule[1]}) ImGui::BeginDisabled();\n", f"    if (!{rule[1]}) ImGui::EndDisabled();\n"
    control = re.search(r'\boption_(?:toggle|slider|list)\("' + re.escape(key) + '"', source)
    if control is None or source.count(begin) != 1 or source.count(end) != 1:
        return False
    opened, closed = source.index(begin), source.index(end)
    return (
        rule.end() <= opened < control.start() < closed
        and "Disabled()" not in source[opened + len(begin) : control.start()]
        and "BeginDisabled()" not in source[control.start() : closed]
    )


greyed = asked - {"video.frame_interpolation"}
require(
    len(greyed) == 38
    and all(greyed_by_own_rule(menu, key) for key in greyed)
    and not greyed_by_own_rule(
        menu.replace(
            "    if (!filtering_applies) ImGui::BeginDisabled();\n", "    if (false) ImGui::BeginDisabled();\n"
        ),
        "disruptor.texture_filtering",
    )
    and not greyed_by_own_rule(
        menu.replace('applies("disruptor.texture_filtering")', 'applies("disruptor.vsync")'),
        "disruptor.texture_filtering",
    ),
    "each control that needs something must be drawn inside a disabled block opened by its own rule",
)

HINT = (
    "inline void hint(const char *text) {\n"
    "    if (!*text || !ImGui::BeginItemTooltip()) return;\n"
    "    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);\n"
    "    for (std::string_view rest = text;;) {\n"
    "        const std::size_t end = rest.find('\\n');\n"
    "        const std::string_view line = rest.substr(0, end);\n"
    "        if (const std::size_t name = disruptor::settings::choice_name(line)) {\n"
    "            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.44f, 0.81f, 0.48f, 1.0f));\n"
    "            ImGui::TextUnformatted(line.data(), line.data() + name);\n"
    "            ImGui::PopStyleColor();\n"
    "            ImGui::SameLine(0.0f, 0.0f);\n"
    "            ImGui::TextUnformatted(line.data() + name, line.data() + line.size());\n"
    "        } else {\n"
    "            ImGui::TextUnformatted(line.data(), line.data() + line.size());\n"
    "        }\n"
    "        if (end == std::string_view::npos) break;\n"
    "        rest.remove_prefix(end + 1);\n"
    "    }\n"
    "    ImGui::PopTextWrapPos();\n"
    "    ImGui::EndTooltip();\n"
    "}\n"
)
LITERAL = r'"((?:[^"\\]|\\.)*)"'
shared_hints = [
    "".join(re.findall(LITERAL, pieces))
    for pieces in re.findall(
        r'\b(?:toggle(?:<[^>]*>)?|choice|slider)\(\s*"[\w.]+",\s*"[^"]+",\s*'
        r'(?:-?\d+|PSXRecompV4::\w+),\s*((?:"(?:[^"\\]|\\.)*"\s*)+)',
        options,
    )
]
written = "".join(re.findall(LITERAL, menu + present))
require(
    HINT in read("src/game/ui/hint.h")
    and len(shared_hints) == len(shared_keys)
    and all(not text or 20 <= len(text) <= 240 for text in shared_hints)
    and not [text for text in shared_hints if text and text[:32] in written]
    and "Also needs Exact-provenance geometry"
    in shared_hints[
        [key for key in re.findall(r'\b(?:toggle(?:<[^>]*>)?|choice|slider)\(\s*"([\w.]+)"', options)].index(
            "disruptor.high_precision_camera"
        )
    ],
    "the menu must show an option's description from the shared table while the pointer rests on its control, "
    "and write none of the descriptions itself",
)


runtime = read("psxrecomp/runtime/src/main.cpp")
require(
    'deadzone = 12000\ndefault_mode = "digital"\n# A connected gamepad plays beside the keyboard and mouse.\n'
    'p1_device = "keyboard+gamepad"\n'
    in read("game.toml")
    and "if (gc.runtime.has_default_p1_device)\n                player_device[0] = gc.runtime.default_p1_device;"
    in runtime
    and runtime.index("if (gc.runtime.has_default_p1_device)")
    < runtime.index("if (us.has_p_device[i]) player_device[i] = us.p_device[i];")
    and 'd == "auto" || d == "gamepad" || d == "controller" || d == "keyboard+gamepad"' in runtime,
    "Player 1 reads the keyboard and the first gamepad together unless settings.toml names a device",
)
require(
    'if (changed("controller.deadzone")) psx_input_set_deadzone(pending.deadzone);' in menu
    and '    mark("controller.deadzone", percent);\n    psx_input_set_deadzone(g_preferences.pending.deadzone);\n'
    in menu
    and "psx_input_pad_name(0)" in menu,
    "the game's Controls tab names the pad it reads and moves the dead zone live, as the launcher saves it",
)

require(
    "    set_window_icon(window);\n" in function_body(menu, "on_runtime_ready")
    and "SDL_LoadBMP_IO(SDL_IOFromConstMem(disruptor_window_icon_bmp, disruptor_window_icon_bmp_size), true)" in menu
    and "    SDL_SetWindowIcon(window, icon);\n" in menu
    and 'set(DISRUPTOR_WINDOW_ICON "${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/assets/app-64.bmp")' in cmake
    and 'list(APPEND DISRUPTOR_EXTRA_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/window_icon.cpp")' in cmake
    and 'APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/assets/app.ico"' in cmake,
    "the game's window and executable carry the launcher's icon",
)

print("developer menu contract: PASS")
