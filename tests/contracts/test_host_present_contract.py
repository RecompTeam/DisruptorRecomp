#!/usr/bin/env python3
"""Source contract for the host's present paths that a framework raise lost once: the render thread's wide present,
the menu over a disabled display, unbuffered output, the debug ring's readback, and a refused load leaving the
machine and its picture alone."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


host = read("psxrecomp/runtime/src/main.cpp")
debug = read("psxrecomp/runtime/src/debug_server.c")
renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")

wide = host[host.index("            if (wide_present) {\n                /* GPU-direct native-wide present") :]
wide = wide[: wide.index("            } else {")]
require(
    wide.index(
        "                if (gl_renderer_render_thread_active()) {\n"
        "                    gl_renderer_present_wide_or_vram(wide_base, (int)di.display_y, (int)h,"
    )
    < wide.index("                if (gl_renderer_present_wide_fbo(wide_base, (int)di.display_y,")
    and "(int)w, (int)h, nw_pin ? 1 : 0, (int)di.display_x);" in wide,
    "with the render thread on, the wide present is recorded for it: the game thread has no GL context, so a direct "
    "gl_renderer_present_wide_fbo showed a black screen (main menu, demo after a refused load)",
)
require(
    "    if (rth_record_mode()) {" in renderer[renderer.index("void gl_renderer_present_wide_or_vram(") :][:500]
    and "        if (rth_rec_call(RTH_PRESENT_WIDE, v, sizeof(v) / sizeof(v[0]))) {\n"
    "            s_static_fog_origin_queued = 0;\n            return;\n        }\n"
    in renderer
    and "        gl_renderer_present_vram(canonical_x, disp_y, w, h, linear, force_4_3);\n" in renderer,
    "gl_renderer_present_wide_or_vram records RTH_PRESENT_WIDE under the render thread, its canonical fallback at the "
    "displayed x, not the wide base",
)
require(
    "            if (!s_disabled_frame_presented || s_force_present_after_load ||\n"
    "                psx_host_ui_gl_visible()) {\n" in host,
    "a disabled display keeps presenting while the host menu is shown, or the menu freezes during loads",
)
require(
    "    std::setvbuf(stdout, nullptr, _IONBF, 0);\n    std::setvbuf(stderr, nullptr, _IONBF, 0);\n" in host
    and "std::setvbuf(stderr, nullptr, _IOLBF" not in host,
    "output stays unbuffered: MSVC's _IOLBF buffers fully and a hang cut the log mid-line",
)
ring = debug[debug.index("static void disp_ring_capture(void)") :]
ring = ring[: ring.index("\n}\n")]
require(
    "        if (gl_renderer_render_thread_active()) return;\n" in ring,
    "the debug display ring skips its per-frame VRAM capture while the render thread runs",
)
compat = read("psxrecomp/runtime/src/disruptor_renderer_compat.c")
game_sources = "".join(
    (ROOT / "src" / "game" / name).read_text(encoding="utf-8")
    for name in ("input/mouse_aim.cpp", "input/selection_wheel.cpp", "session/capsule.cpp")
)
resample = host[host.index("            SDL_PumpEvents(); // retain native timing when no policy exists\n") :][:500]
reapply = host[host.index("static void reapply_pad_edits(void) {") :][:600]
controls = host[host.index("    if (pace_before_controls) {") : host.index("    mod_call_frame_hooks();")]
require(
    "pace_offline();\n        SDL_GameControllerUpdate();\n        SDL_PumpEvents();" in controls
    and "if (!pace_before_controls && !manual_turbo_active && !turbo_load_paced) pace_offline();" in host
    and host.count("    mod_call_frame_hooks();") == 1,
    "refresh mouse and sticks after pacing, before the single gameplay turn, without waiting a second time",
)
require(
    "            sample_pad_into_sio(override);\n" in resample
    and "            env_pad_hold_apply();\n            reapply_pad_edits();\n" in resample
    and "            sio_set_pad_state_slot(slot, psx_pad_edits_apply(&s_pad_edits, slot, sio_get_pad_buttons_slot(slot)));\n"
    in reapply
    and "static void sdl_vblank_present(void) {\n    psx_pad_edits_clear(&s_pad_edits);\n" in host
    and "sio_set_pad_state_slot" not in game_sources
    and "sio_set_pad_sticks" not in game_sources,
    "the game edits the pads only through psx_game_pad_*, which the late low-latency re-sample applies again: without it "
    "mouse clicks, weapon and psionic keys and a capsule's replayed input never reached the game",
)
owns = compat[compat.index("int gl_renderer_interpolation_owns_cadence(void) {") :][:80]
fit = compat[compat.index("int gl_renderer_fit_wide_aspect(") :][:200]
require(
    "return 0;" in owns and "memset" not in fit,
    "our in-between frames never own the guest's cadence (the wall pacer stops and the game runs fast), and the wide "
    "aspect fit leaves the aspect as it is",
)
states = read("psxrecomp/runtime/src/savestate.c")
load = states[states.index("        uint8_t* rollback = NULL;\n") :]
load = load[: load.index("        free(slot_file);\n")]


def body(text: str, head: str) -> str:
    """A function's whole text, from its head to its closing brace."""
    found = text[text.index(head) :]
    return found[: found.index("\n}\n") + 3]


demo = body(read("src/game/host.cpp"), "int psx_game_blank_display(")
require(
    "const bool game_blank = psx_game_blank_display() != 0;" in host
    and "if (di.disabled || game_blank || di.width == 0 || di.height == 0)" in host
    and "psx_mod_read_byte(game_mode) == 3u" in demo
    and "psx_mod_read_byte(menu_screen) == 0x10u" in demo
    and "psx_mod_read_byte(demo_cancel) != 0u" in demo,
    "the present path clears the whole window from an accepted demo cancel until the game returns to its menu",
)

require(
    "psx_live_native_rate_matches(source, target) && psx_game_native_frame_cadence()" in host
    and "const double source = g_frame_period_ms > 0.0 ? 1000.0 / g_frame_period_ms : 0.0;" in host
    and "gl_renderer_set_interpolation_suspended(content_suspended || native_cadence);" in host
    and "!disruptor_capsule_replaying_as_shown() && disruptor_frame_rate_native_ready()" in read("src/game/host.cpp")
    and "disruptor_frame_rate_reset_native_cadence();"
    in body(read("src/game/host.cpp"), "void psx_game_state_loaded("),
    "native cadence bypass preserves scripted pictures and requires fresh evidence after a state restore",
)


for function, handoff_return in (
    ("void gl_renderer_present_vram(", "return;"),
    ("int gl_renderer_present_wide_fbo(", "return 1;"),
):
    present = body(renderer, function)
    handoff = present.index("if (interp_pair) {")
    require(
        present.index("glClear(GL_COLOR_BUFFER_BIT)") > present.index(handoff_return, handoff),
        f"{function} clears the window back buffer only on the path that presents natively",
    )
    require(
        present.index(handoff_return, handoff)
        < present.index("interp_begin_direct_present();", handoff)
        < present.index("glClear(GL_COLOR_BUFFER_BIT)"),
        f"{function} claims the window before any native drawing",
    )


require(
    body(states, "static int header_accepted(")
    == "static int header_accepted(const uint8_t* state, size_t len) {\n"
    "    char reason[256];  /* without one the check passes every mismatch but the layout's */\n"
    "    return boot_state_check_buffer(state, len, s_bios_checksum, s_entry_pc, reason, sizeof(reason));\n"
    "}\n"
    and body(states, "static uint8_t* read_state_file(")
    == "static uint8_t* read_state_file(const char* path, size_t* len) {\n"
    '    FILE* f = fopen(path, "rb");\n'
    "    uint8_t* bytes = NULL;\n"
    "    long size = -1;\n"
    "    *len = 0;\n"
    "    if (!f) return NULL;\n"
    "    if (fseek(f, 0, SEEK_END) == 0) size = ftell(f);\n"
    "    if (size > 0 && size <= 64L * 1024L * 1024L && fseek(f, 0, SEEK_SET) == 0)\n"
    "        bytes = (uint8_t*)malloc((size_t)size);\n"
    "    if (bytes && fread(bytes, 1, (size_t)size, f) != (size_t)size) {\n"
    "        free(bytes);\n"
    "        bytes = NULL;\n"
    "    }\n"
    "    fclose(f);\n"
    "    if (bytes) *len = (size_t)size;\n"
    "    return bytes;\n"
    "}\n"
    and "            slot_file = read_state_file(path, &slot_len);\n"
    "        const int refused_unread = s_load_blob && s_load_blob_len > 0\n"
    "            ? !header_accepted(s_load_blob, s_load_blob_len)\n"
    "            : !slot_file || !header_accepted(slot_file, slot_len);\n"
    in load
    and "            loaded = slot_file && boot_state_load_buffer_checked(slot_file, slot_len, s_bios_checksum, s_entry_pc,\n"
    in load
    and "boot_state_load_checked(" not in load
    and load.count(
        "         * the original machine silently, without splitting its input stream. */\n"
        "        if (!loaded && have_rollback && !refused_unread)\n"
        "            (void)boot_state_load_buffer_quiet(rollback, rollback_len,\n"
    )
    == 1
    and load.count("boot_state_load_buffer_quiet(") == 1,
    "a load the header check refuses restores nothing, checked on the very bytes the load applies: the rollback's "
    "GPU and VRAM restore dropped the wide picture, so the menu's background went 4:3 and flashed black",
)
preferences = read("src/game/ui/menu/preferences.cpp")
session = preferences[preferences.index("void load_preferences_for_session() {") :]
session = session[: session.index("\n}\n")]
require(
    "        !gpu_geometry_correction_enabled())\n            g_frame_interpolation = 0;\n" in host
    and session.index(
        "    apply_saved_preferences(disruptor::settings::with_defaults(settings, disruptor::settings::camera_replay_override()));\n"
    )
    < session.index(
        "    if (asked ? std::atoi(asked) != 0 : settings.has_frame_interpolation && settings.frame_interpolation)\n"
        "        (void)disruptor_present_rate_enable(1);\n"
    ),
    "the framework turns geometry in-between frames off at start while exact geometry is still off, and the game "
    "switches that on only later: the game asks for the saved or launcher choice again after it, or they were off "
    "at every start",
)
packages = read("psxrecomp/runtime/include/mod_packages.h")
runtime = read("psxrecomp/runtime/src/mod_runtime.cpp")
start = host[host.index("        std::string mod_error;\n") :][:700]
require(
    'std::filesystem::path bundled_root() const { return bundled_root_.empty() ? root_ / "bundled" : bundled_root_; }'
    in packages
    and "    s.manager.set_root(root);\n    s.manager.set_bundled_root(g_bundled_root);\n" in runtime
    and "void set_bundled_root(std::filesystem::path bundled) { bundled_root_ = std::move(bundled); }" in packages
    and "void mod_runtime_set_bundled_root(const std::filesystem::path& bundled) { g_bundled_root = bundled; }\n"
    in runtime
    and runtime.count("g_bundled_root") == 3
    and packages.count("bundled_root_") == 4
    and start.index(
        "PSXRecompV4::mod_runtime_set_bundled_root((image.empty() ? exe_dir_from_argv(argv[0]) : image) / "
        '"mods" / "bundled");'
    )
    < start.index("PSXRecompV4::mod_runtime_initialize(")
    and 'user_dir_from_argv(argv[0]) / "mods", game_id,' in start,
    "the build's mod packages, the game's own among them, are read beside the binary and the player's mods and state "
    "in the user folder: with the launcher's PSX_USER_DIR the game looked for its own package in the player's folder, "
    "and 0.10.1 ran without a single game hook",
)
session = host[host.index("    auto start_mod_session = [&](bool netplay) -> bool {\n") :]
session = session[
    : session.index("        resolved_audio_buffer_ms = psx_audio_sync_target(configured_audio_buffer_ms);\n")
]
game_host = read("src/game/host.cpp")
manifest = read("CMakeLists.txt")
require(
    session.endswith(
        "        mod_runtime_activate_plugins();\n"
        "        if (const char* error = mod_runtime_activation_error()) {\n"
        '            std::fprintf(stderr,"psxrecomp: %s\\n",error);\n'
        "            return false;\n"
        "        }\n"
        "#ifdef PSX_HAS_GAME_HOST\n"
        "        if (const char* problem = psx_game_session_problem(netplay ? 1 : 0)) {\n"
        "            launcher_warning(s_picker_game_name.c_str(), problem);\n"
        "            return false;\n"
        "        }\n"
        "#endif\n"
    )
    and "const char *psx_game_session_problem(int netplay) {\n"
    "    return disruptor::game_package_problem(netplay != 0, "
    "mod_runtime_snapshot_package_active(disruptor::kGamePackage) != 0);\n}\n"
    in game_host
    and 'id = \\"disruptor.game\\"' in manifest
    and 'inline constexpr const char *kGamePackage = "disruptor.game";' in read("src/game/settings/game_package.h"),
    "a session whose packages leave out the game's own stops with a message after activation: 0.10.0 and 0.10.1 ran "
    "without it and showed nothing wrong but a broken game",
)
require(
    "        if (us.has_aspect_ratio) {\n"
    "            g_video_aspect_num = us.aspect_num;\n"
    "            g_video_aspect_den = us.aspect_den;\n"
    "        }\n"
    "        if (us.has_adaptive_view) g_ws_adaptive_view = us.adaptive_view;\n"
    in host
    and host.index("        if (us.has_adaptive_view) g_ws_adaptive_view = us.adaptive_view;\n")
    < host.index("    if (!ws_adaptive_view_supported) g_ws_adaptive_view = false;\n"),
    "a saved Match window starts the game matching the window: the raise to v0.3.4 dropped this line, and the game "
    "started at the fixed aspect under it, 32:9 letterboxed on a 16:9 or 16:10 screen",
)
print("Host present source contract: PASS")
