#!/usr/bin/env python3
"""Source contract for the launcher's settings pages and language row."""

import re
from pathlib import Path

from menu_sources import menu_text

ROOT = Path(__file__).resolve().parents[2]

# Keys the game saves and the launcher leaves to the in-game menu, the command line or a hand edit.
NOT_OFFERED = {
    "disruptor.fog_shape",  # Earlier profiles keep the value, the renderer uses Original.
    # The framework's own since v0.3.4: not for this game, or not until its render thread is the game's.
    "controller.jogcon_force_feedback",
    "controller.multitap",
    "controller.multitap_analog",
    "video.fov_scale",
    "video.frame_generation",
    "video.present_thread",
    "video.render_thread",
    "video.window_width",
    "video.auto_skip_fmv",
    "video.fast_boot",
    "video.bios_hle",
    "video.low_latency_input",
    "video.frame_interpolation_blend",
    "disruptor.diagnostic_view",
    "disruptor.settings_menu_size",
    "disruptor.sky_light_offsets",
    # Withdrawn for now on the user's word: the game keeps both off whatever the file says.
    "disruptor.downscale_averaging",
    "disruptor.edge_smoothing",
    "disruptor.fast_disc_reads",
    # A way out for a driver that misreads the depth under a held sprite, written by hand.
    "disruptor.sprite_depth_read",
    # game.toml routes Player 1 to the keyboard and the first gamepad together, and locks the pad mode.
    "controller.p1_device",
    "controller.p2_device",
    "controller.p1_mode",
    "controller.p2_mode",
}
# Keys written together with a launcher row, by the language row, or by the Keys table's second column.
COVERED = {
    "controller.p1_deadzone",
    "controller.p2_deadzone",
    "video.adaptive_view",
    "disruptor.language_disc",
    "disruptor.language_discs",
    "disruptor.sample_shading",
    "disruptor.key_second",
}
SHOWN_SECTIONS = ("video", "audio", "disruptor", "controller")
UTF8_PAGE = '<activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>'


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def plain_values(text: str) -> dict[str, str]:
    values, section = {}, ""
    for line in text.splitlines():
        if header := re.fullmatch(r"\[(\w+)\]", line.strip()):
            section = header[1]
        elif pair := re.fullmatch(r"(\w+)\s*=\s*(\S.*)", line.strip()):
            values[f"{section}.{pair[1]}"] = pair[2]
    return values


table = read("src/launcher/launcher_settings.cpp") + read("src/game/settings/pages.h")
options = read("src/game/settings/options.cpp")
window = "".join(
    read(f"src/launcher/{name}") for name in ("main.cpp", "session.h", "session.cpp", "view.cpp", "game_process.cpp")
)
session = read("src/launcher/session.cpp")
region = read("src/launcher/region_disc.cpp")
chd_image = read("src/launcher/chd_image.cpp")
launcher_cmake = read("src/launcher/CMakeLists.txt")
cmake = read("CMakeLists.txt")
loader = read("psxrecomp/recompiler/src/config_loader.cpp")
game_section = read("src/game/settings/saved.cpp")
menu = menu_text(ROOT) + read("src/game/frame/present_rate.cpp")

ROW = r'\b(toggle|choice|slider)(?:<[^>]*>)?\(\s*"([\w.]+)", "([^"]+)", (-?\d+|PSXRecompV4::\w+)'
rows = re.findall(ROW, options)
keys = [key for _, key, _, _ in rows]
constants = dict(re.findall(r"inline constexpr int (\w+) = (-?\d+);", read("src/game/settings/game_user_settings.h")))
initial = {key: int(constants[value.split("::")[1]] if "::" in value else value) for _, key, _, value in rows}
require(len(rows) == 96 and len(set(keys)) == 96, "the shared table must hold its 96 options, each key once")
require(
    initial["disruptor.music_volume"] == initial["disruptor.sound_volume"] == 5,
    "the volumes start at their retail defaults",
)
require(
    initial["disruptor.analog_movement"] == 1 and initial["disruptor.vibration"] == 0,
    "the launcher must show analog movement on and controller vibration off by default",
)
require("disruptor.enhanced_audio" not in initial, "audio enhancement is built in")
require(initial["disruptor.movie_fill"] == 1, "movie fill starts on")
require(initial["disruptor.hd_movies"] == 0, "the optional HD pack starts off")
require(initial["disruptor.enhanced_skyboxes"] == 1, "the enhanced skyboxes stay on for existing and new profiles")
require(initial["disruptor.mouse_wheel_switching"] == 1, "mouse wheel switching starts enabled")
require(initial["disruptor.impact_indicator"] == 0, "the optional impact indicator starts off")
require(initial["disruptor.camera_projection"] == 2, "Panini includes the real camera and correction at wide angles")
bass_default = re.search(r"kDisruptorBassCutDefault = (\d+);", read("src/game/settings/game_user_settings.h"))
require(
    bass_default is not None and initial["disruptor.bass_cut"] == int(bass_default.group(1)) == 1,
    "Bass starts at Reduced in the table the launcher and the menu show and in the cut a build applies at start",
)
placed = re.findall(r'^    \{"([\w.]+)", Page::\w+(?:, (?:"[\w -]+"|nullptr)(?:, [123])?)?\},$', table, re.MULTILINE)
require(
    sorted(placed) == sorted(keys)
    and not re.findall(ROW, table)
    and '    "${PROJECT_SOURCE_DIR}/src/game/settings/options.cpp"\n' in launcher_cmake
    and "std::span<const Placement> layout() { return placed; }\n" in table
    and "    for (const auto& placement : layout()) {\n        const Option& option = *find_option(placement.key);\n"
    in window,
    "the launcher puts each shared option on one page and describes none itself",
)
require(
    "    return settings::applies(option, [this](const Option& needed) { return shown(needed) != 0; });\n" in table
    and "    return change([&](Settings& settings) { option.set(settings, value); });\n" in table
    and "other.needs" not in table,
    "the launcher greys a row by the shared rule asked of its file and writes only the row changed: a row that needs "
    "another keeps its value",
)

writer = loader[loader.index("bool save_user_settings(") :]
require(
    "#ifdef PSX_HAS_GAME_USER_SETTINGS\n    write_game_user_settings(f, s);\n#endif\n\n    f.flush();\n" in writer
    and "#ifdef PSX_HAS_GAME_USER_SETTINGS\n    read_game_user_settings(doc, s);\n#endif\n    return s;\n" in loader
    and "disruptor" not in loader.lower()
    and '    if (doc.contains("disruptor")) {\n        const toml::value& d = toml::find(doc, "disruptor");\n'
    in game_section
    and '        f << "\\n[disruptor]\\n";\n' in game_section,
    "the framework's writer and reader hand the game's section to the game, last, and name no game",
)
settings_struct = read("psxrecomp/recompiler/src/config_loader.h")
require(
    "#ifdef PSX_HAS_GAME_USER_SETTINGS\nstruct UserSettings : GameUserSettings {\n#else\nstruct UserSettings {\n#endif\n"
    in settings_struct
    and '#ifdef PSX_HAS_GAME_USER_SETTINGS\n#include "game_user_settings.h"' in settings_struct
    and "disruptor" not in settings_struct.lower()
    and "struct GameUserSettings {\n" in read("src/game/settings/game_user_settings.h")
    and "void read_game_user_settings(const toml::value& doc, UserSettings& s) {\n" in game_section
    and "void write_game_user_settings(std::ostream& f, const UserSettings& s) {\n" in game_section
    and "#define TOML11_USE_UNRELEASED_TOML_FEATURES\n" in game_section
    and "#define TOML11_USE_UNRELEASED_TOML_FEATURES\n" in loader,
    "the settings struct takes the game's fields from the game, which reads and writes its own section "
    "with the reader's own build of the TOML library",
)
require(
    cmake.index('include_directories("${CMAKE_CURRENT_SOURCE_DIR}/src/game/settings")\n')
    < cmake.index("add_compile_definitions(PSX_HAS_GAME_USER_SETTINGS=1)\n")
    < cmake.index("psxrecomp_add_runtime_target(psx-runtime")
    < cmake.index("    add_subdirectory(src/launcher)")
    and cmake.count('"${CMAKE_CURRENT_SOURCE_DIR}/src/game/settings/saved.cpp"\n') == 3
    and '    "${PROJECT_SOURCE_DIR}/src/game/settings/saved.cpp")\n' in launcher_cmake
    and "PSX_HAS_GAME_USER_SETTINGS" not in launcher_cmake,
    "every target of the build sees the same settings struct, and each that builds the reader builds the game's section",
)
writer += game_section[game_section.index("void write_game_user_settings(") :]
saved, section = set(), ""
for header, key in re.findall(r'f << "(?:\\n)?\[(\w+)\]\\n|f << "(\w+)\s*= ', writer):
    section = header or section
    if key and section in SHOWN_SECTIONS:
        saved.add(f"{section}.{key}")
saved |= {f"controller.{key}" for key in re.findall(r'"(p[12]_(?:device|mode|deadzone))"', writer)}
require(len(saved) >= 34, "the settings writer was not read as expected")
undecided = saved - set(keys) - NOT_OFFERED - COVERED
require(not undecided, f"decide whether the launcher shows these saved keys: {sorted(undecided)}")
require(not set(keys) - saved, f"the launcher shows keys the game does not save: {sorted(set(keys) - saved)}")
require(
    not (NOT_OFFERED | COVERED) - saved,
    f"keys listed here are no longer saved: {sorted((NOT_OFFERED | COVERED) - saved)}",
)

drawn = set(re.findall(r'\boption_(?:toggle|slider|list)\("([\w.]+)"', menu)) | set(
    re.findall(r'find_option\("([\w.]+)"\)->label', menu)
)
fixed_light_amounts = {
    "disruptor.probe_strength",
    "disruptor.shadow_strength",
    "disruptor.shadow_fill",
    "disruptor.shadow_underneath",
    "disruptor.shot_light_strength",
}
automatic_settings = {
    "disruptor.probe_lighting",
    "disruptor.sun_lighting",
    "disruptor.render_thread",
    "disruptor.geometry_correction",
    "disruptor.perspective_textures",
    "disruptor.gap_filling",
    "disruptor.depth_sorted_world",
    "disruptor.high_precision_camera",
    "disruptor.smooth_fade",
    "disruptor.camera_projection",
}
launcher_only = {"disruptor.hd_movies", "video.renderer"}
editable_keys = set(keys) - fixed_light_amounts - automatic_settings - launcher_only
require(
    drawn == editable_keys,
    f"the in-game menu must draw the editable rows by their keys: {sorted(editable_keys ^ drawn)}",
)
require(
    '    {"disruptor.texture_filtering", Page::graphics},\n'
    '    {"disruptor.draw_distance", Page::graphics},\n'
    '    {"disruptor.enhanced_skyboxes", Page::graphics},\n'
    in table
    and "disruptor::sky_grower::configure(settings.enhanced_skyboxes);" in read("src/game/host.cpp")
    and "sky_grower::configure(" not in menu
    and 'if (option_list("disruptor.enhanced_skyboxes", &skyboxes)) mark("disruptor.enhanced_skyboxes", skyboxes);'
    in menu
    and "recorded.enhanced_skyboxes = enhanced_skyboxes;" in read("src/game/session/capsule.cpp"),
    "Skyboxes is saved in the Picture group for the next start; capsules keep the running mode, not a pending change",
)
for kind, key, label, _ in rows:
    require(f'"{label}"' not in menu, f"the in-game menu must take the name of {key} from the shared table")

main_cpp = read("psxrecomp/runtime/src/main.cpp")
require(
    not (ROOT / "release/windows/settings.toml").exists()
    and "settings.toml" not in read("cmake/stage_launcher.cmake")
    and '"settings.toml": ROOT' not in read("tools/package_release.py")
    and 'shipped = {"keybinds.ini"};' in read("src/game/settings/user_folder.cpp"),
    "no settings.toml is shipped or staged: the table's initial values are the defaults",
)
require(
    "        PSXRecompV4::UserSettings us =\n            PSXRecompV4::load_user_settings(settings_path);\n"
    "#ifdef PSX_HAS_GAME_HOST\n        psx_game_settings_defaults(us);\n#endif\n        user_settings_has_renderer = us.has_renderer;\n"
    in main_cpp
    and "    settings = disruptor::settings::with_defaults(settings, disruptor::settings::camera_replay_override());"
    in read("src/game/host.cpp")
    and "    apply_saved_preferences(disruptor::settings::with_defaults(settings, disruptor::settings::camera_replay_override()));"
    in read("src/game/ui/menu/preferences.cpp"),
    "the runtime and the menu must both run with the table's defaults where the file names none",
)
mouse = read("src/game/input/mouse_aim.cpp")
require(
    "constexpr double kDefaultHorizontalSensitivity = 0.080;" in mouse
    and "constexpr double kDefaultVerticalSensitivity = 0.080;" in mouse
    and initial["disruptor.horizontal_sensitivity"] == 80
    and initial["disruptor.vertical_sensitivity"] == 80,
    "the launcher must start from the game's mouse sensitivity",
)
require(
    initial["video.vsync"] == 2
    and "static int           g_video_vsync        = 1;" in read("psxrecomp/runtime/src/main.cpp")
    and initial["disruptor.hud_scale"] == 50
    and initial["audio.master_volume"] == 100,
    "the launcher must start from the runtime's own defaults",
)

require(
    '"${PSXRECOMP_ROOT}/recompiler/src/config_loader.cpp"' in launcher_cmake
    and '"${PROJECT_SOURCE_DIR}/src/game/language/language_disc.cpp"' in launcher_cmake
    and "    Settings fresh = PSXRecompV4::load_user_settings(path_);" in table
    and "    if (!PSXRecompV4::save_user_settings(path_, fresh)) return false;" in table
    and "    if (!readable_) return false;\n    alter(fresh);" in table,
    "the launcher must read and write settings.toml with the game's code, and never over a file it could not read",
)
require(
    "    if (!known_disc(*other, known))" in region and "    if (!laid_out.build(*home, *other, why))" in region,
    "a language disc must be checked with the game's own layout code",
)
require(
    "${PSXRECOMP_ROOT}/runtime/src/iso_reader.cpp" in launcher_cmake
    and "reader_(std::make_unique<PS1::ISOReader>())" in chd_image
    and "!reader_->Open(name)" in chd_image
    and "reader_->ReadRawSector(lba, raw)" in chd_image,
    "a CHD must be checked and read with the game's own reader, so the launcher takes none the game would not mount",
)
worker = session[session.index("    worker_ = std::thread(") : session.index("void Session::finish(")]
require(
    "auto outcome = std::make_unique<Outcome>(run(std::move(request), discs, cancelled_));" in worker
    and "    Step step = after(outcome, cancelled_);" in window
    and "    regions_ = std::move(outcome.regions);" in window,
    "what a task does and what the window does with its outcome are the flow module's, where they are tested",
)
require(
    "        begin(Task::import, outcome.image, outcome.launch);\n        return;" in window
    and "    if (step.disc == DiscAfter::cleared) verified_ = {};\n"
    "    else if (step.disc == DiscAfter::taken) verified_ = std::move(outcome.disc);\n"
    "    if (step.save_language && game_running())\n"
    '        step.status = L"The game started meanwhile, so the language is not saved\\nChoose it again once the game closes";\n'
    "    else if (step.save_language && !settings_.choose_language_disc(utf8(outcome.image))) step.status = settings_error();\n"
    "    if (!step.status.empty()) say(step.status);\n"
    "    if (outcome.task == Task::verify && step.disc == DiscAfter::taken && outcome.language_error.empty()) show({});\n"
    "    if (step.launch && !game_running()) launch(outcome.language);\n"
    in window
    and "        say(running_text(environment_overrides()));" in window
    and "complete()" not in window,
    "the window must do each thing a step names, and write no settings of its own before the game starts",
)
require(
    "        static const disruptor::game_mark::Mark mark(folder);\n" in read("src/game/host.cpp")
    and "    bool game_running() const { return game_ != nullptr || other_game_; }\n" in read("src/launcher/session.h")
    and "bool Session::poll() {\n    const bool other = other_game_;\n    watch_other_game();\n" in window
    and "    if (game_ || game_probe_.marked() == other_game_) return;\n" in window,
    "a game marks the folder of the player's files, and a launcher opened after it holds the same things back as for "
    "a game it started itself",
)
require(
    '    if (code == 0) {\n        show({});\n        activity_.add("Game closed");\n    } else {\n' in window
    and '    status_ = shown_status(text, settings_.readable() ? L"" : settings_error());\n' in window
    and "Press Play to start again" not in window,
    "a game closed as usual clears the status line and leaves its line in the activity only",
)
require(
    window.count("region_disc(") == worker.count("region_disc(") == 2
    and window.count("check_region_disc(") == 1
    and worker.count("import_player_disc(") == 1
    and "verified = import_player_disc(executable_directory(), data, arguments.image, cancelled);" in window
    and worker.count("verify_installed(") == 1
    and window.count("verify_installed(") == 1
    and window.count("verify_disc(") == 2,
    "a disc image is opened on the worker only: one on a share that is gone must not stall the window",
)
require(
    '        platform::unset("PSX_DISRUPTOR_LANGUAGE_DISC");' in window
    and window.count("PSX_DISRUPTOR_LANGUAGE_DISC") == 1
    and "    if (WaitForSingleObject(state_->process.get(), static_cast<DWORD>(most.count())) != WAIT_OBJECT_0) return std::nullopt;"
    in read("src/launcher/platform_windows.cpp")
    and "std::optional<int> Process::ended() { return wait(std::chrono::milliseconds(0)); }"
    in read("src/launcher/platform_windows.cpp")
    and "    const std::optional<int> code = process_->ended();\n" in window
    and "code != STILL_ACTIVE" not in window,
    "Play must start from the file as it is, the language disc reaches the game through settings.toml alone, "
    "and the game's end is asked of its handle: 259 is an exit code too",
)
require(
    "    settings_.load(); // the in-game menu writes the same file" in window
    and "    bool editable() const { return !busy_ && !game_running() && settings_.readable(); }" in window
    and "void Session::set(const Option& option, int value) {\n    if (!editable()) return;\n" in session
    and "    saved(settings_.set(option, value));\n" in session
    and 'if (key == "disruptor.movie_filter" && hd_movies_enabled()) return;' in session
    and "ImGui::BeginDisabled(disruptor::movies::enabled());" in menu,
    "the launcher must not write settings while the game runs and must read them again after it",
)
require(
    "!movie_downloads_.status().blocks_play() && verified_.profile" in read("src/launcher/session.h")
    and "void Session::launch(const std::optional<RegionDisc>& language) {\n    if (movie_downloads_.status().blocks_play())"
    in session,
    "active HD transfers block both the Play control and the game-process launch path",
)
require(
    "                        view.dropped(from_utf8(event.drop.data));" in window
    and "SDL_EVENT_DROP_FILE" in window
    and "                        view.style(SDL_GetWindowDisplayScale(window));" in window
    and "DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2" in window
    and 'log_tail(data_ / "startup.log", log_lines)' in window,
    "drag and drop, the per-monitor layout and the log tail must stay",
)
require(
    UTF8_PAGE in read("src/game/disruptor.manifest")
    and UTF8_PAGE in read("src/launcher/launcher.manifest")
    and '1 RT_MANIFEST "disruptor.manifest"' in read("src/game/disruptor.rc")
    and 'target_sources(psx-runtime PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/game/disruptor.manifest")' in cmake
    and 'target_sources(psx-runtime PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/game/disruptor.rc")' in cmake,
    "the game and the launcher must both run with UTF-8 as their code page, or a path outside it cannot be named",
)
require(
    "add_test(NAME disruptor_launcher_settings COMMAND disruptor-launcher-settings-test)" in launcher_cmake
    and "add_test(NAME disruptor_launcher_flow COMMAND disruptor-launcher-flow-test)" in launcher_cmake
    and "add_test(NAME disruptor_region_disc COMMAND disruptor-region-disc-test)" in launcher_cmake
    and "    disruptor_contract(launcher)\n" in cmake,
    "the launcher's tests must remain registered",
)

report = read("src/launcher/report.cpp")
playing = " ".join(read("docs/PLAYING.md").split())  # the guide is wrapped where it reads best
require(
    'constexpr std::array<const char*, 7> gathered = {"startup.log", "startup.previous.log", "disruptor-mouse-aim.log", "settings.toml",\n'
    in report
    and '"keybinds.ini", "psx_last_run_report.json", "psx_freeze_heartbeat.json"};' in report
    and "        if (present) write(folder / name, without_user_names(end_of(root / name)));\n" in report
    and '    write(folder / "system.txt", without_user_names(note));\n' in report
    and "    if (!archive) return {folder, false};\n    if (!write_zip(folder, zip)) {\n        fs::remove(zip, failed);\n        return {folder, false};\n    }\n"
    "    fs::remove_all(folder, failed);\n    return {zip, true};\n"
    in report
    and '    std::string note = "Disruptor Recompiled " DISRUPTOR_BUILD_VERSION "\\r\\n";\n' in report
    and '    for (const std::string& line : platform::system_lines()) note += line + "\\r\\n";\n' in report
    and '    lines.push_back("Windows: " + windows_name(registry_text(L"ProductName"), registry_text(L"CurrentBuildNumber")) + ", version " +\n'
    in read("src/launcher/platform_windows.cpp"),
    "a report takes the game's log of two runs, the mouse log and the settings, each with user names cut out, and a note "
    "of the system: one ZIP the launcher writes itself, with no folder and no half-made ZIP left beside it",
)
require(
    '    fs::rename(data / "startup.log", data / "startup.previous.log", kept);\n' in window
    and '    launch.output = data / "startup.log";\n' in window
    and '        if (!line.empty()) launch.heading += "launcher: " + std::string(line.begin(), line.end()) + "\\r\\n";\n'
    in window
    and "        WriteFile(output.get(), launch.heading.data(), static_cast<DWORD>(launch.heading.size()), &written, nullptr);\n"
    in read("src/launcher/platform_windows.cpp")
    and "write(output, launch.heading.data(), launch.heading.size())" in read("src/launcher/platform_posix.cpp")
    and "void Session::make_problem_report() {\n    try {\n"
    "        const Report report = make_report(data_, system_note(), report_stamp());\n"
    in window
    and window.count("make_problem_report()") == 3
    and '    if (button(icon::bug, "Report a problem", true) && !held_off("report")) session_.make_problem_report();\n'
    in window
    and "editable"
    not in window[window.index("void Session::make_problem_report() {") : window.index("void Session::open_saves(")]
    and "BeginDisabled"
    not in window[
        window.index("    const auto small = [&](") : window.index('    if (small(icon::folder_open, "Saves folder"')
    ].replace("ImGui::BeginDisabled(!enabled);", "")
    and "        return (clicked && enabled) || onward;\n"
    in window[
        window.index("    const auto small = [&](") : window.index('    if (small(icon::folder_open, "Saves folder"')
    ],
    "the launcher keeps the log of the run before, heads a new log with the build and the system, and has a button that "
    "makes a report at any time, an import or a running game included, on the Troubleshooting page",
)
require(
    '        std::printf("disruptor: mouse %s failed (%s): %s\\n", captured ? "capture" : "release", reason, SDL_GetError());\n'
    in mouse
    and '    std::printf("disruptor: mouse %s (%s)\\n", captured ? "captured" : "released", reason);\n' in mouse
    and "    const char *card = (const char *)glGetString(GL_RENDERER);\n"
    '    fprintf(stdout, "psxrecomp: OpenGL context created (%s, %s)\\n", ver ? ver : "?", card ? card : "?");\n'
    in read("psxrecomp/runtime/src/gpu_gl_renderer.c"),
    "the game's log says each time the mouse is taken or let go and why, a refusal with the system's reason, and names the "
    "graphics card beside its driver",
)
require(
    "    report.cpp\n" in launcher_cmake
    and "execute_process(COMMAND git describe --tags --always --dirty\n" in read("cmake/build_version.cmake")
    and "add_custom_target(disruptor-build-version\n" in launcher_cmake
    and "add_dependencies(disruptor-launcher-model disruptor-build-version)\n" in launcher_cmake
    and '#include "build_version.h"\n' in report
    and "    add_test(NAME disruptor_launcher_report COMMAND disruptor-launcher-report-test)\n" in launcher_cmake
    and "Press **Report a problem** on the launcher's **Troubleshooting** page." in playing
    and "your disc image, BIOS and saves are never included" in playing,
    "the report is built into the launcher with the build's version, its test is registered, and the guide tells a player "
    "of the button and of what it leaves out",
)

boot_state = read("psxrecomp/runtime/src/boot_state.c")
header_writer = boot_state[
    boot_state.index("static int write_header_le(") : boot_state.index("static int write_section_raw(")
]
fields = re.findall(r"pst_w_(?:u32|i32)\(&w, h->(\w+)\)", header_writer)
stamp = read("src/launcher/state_stamp.cpp")
upgrade = read("src/launcher/state_upgrade.cpp")
require(
    fields
    == [
        "magic",
        "version",
        "bios_checksum",
        "entry_pc",
        "codegen_hash",
        "abi_tag",
        "codegen_ver",
        "section_count",
        "reserved",
    ]
    and "constexpr std::size_t hash_at = 16, abi_at = 20, version_at = 24, layout_at = 32;" in stamp
    and fields.index("reserved") * 4 == 32
    and "    if (layout) put_word(bytes, layout_at, *layout);\n" in stamp
    and "        if (const auto layout = recorded_layout(trial)) {\n" in upgrade
    and "    const std::vector<Waiting> states = stuck || cancelled ? std::vector<Waiting>{} : untried(saves, layouts, key);\n"
    in upgrade
    and "                const std::string carried = restamped(waiting.bytes, build_stamp(), layout->second);\n"
    in upgrade
    and upgrade.index("                if (layout == layouts.end()) {\n")
    < upgrade.index("                const std::string carried = restamped(")
    and '                const fs::path slots = trial / "saves" / state.path.parent_path().lexically_relative(saves);\n'
    in upgrade
    and upgrade.count("tried_line(saves, state, ") == 2
    and upgrade.count("target(key, layouts, state.language)") == 2
    and "word(header, 0) != BOOT_STATE_MAGIC || version < BOOT_STATE_VERSION_MIN_READ || version > BOOT_STATE_VERSION"
    in stamp
    and "SavedState state{file, {}, *slot, word(header, 12)};" in stamp
    and '"%s%sstate_%08X%s%s_slot%02d.%s"' in read("psxrecomp/runtime/src/savestate.c")
    and '"savestate: LOADED slot %d -> resuming pc=0x%08X "' in read("psxrecomp/runtime/src/savestate.c")
    and '"savestate: LOAD FAILED slot %d %s\\n",' in read("psxrecomp/runtime/src/savestate.c")
    and 'log->find("savestate: LOADED slot 0")' in upgrade
    and 'log->find("savestate: LOAD FAILED slot 0")' in upgrade
    and '"disruptor: capsule: %zu frames in %s (%s)\\n"' in read("src/game/session/capsule.cpp")
    and 'rest.starts_with(" frames in ") && rest.ends_with(" (the asked length)")' in upgrade
    and 'std::getenv("PSX_HIDDEN_WINDOW")' in read("psxrecomp/runtime/src/main.cpp")
    and '{"PSX_HIDDEN_WINDOW", "1"}' in upgrade,
    "the launcher reads and restamps a save state by the header boot_state.c writes, its layout word (enhancement "
    "memory, execution profile, providers) learned from a state the build writes itself, and judges a trial by the "
    "lines the game prints when it loads a slot and when a recording ends, with the game's window hidden",
)

runtime_main = read("psxrecomp/runtime/src/main.cpp")
folder = read("src/game/settings/user_folder.cpp")
program_sites = re.findall(r"exe_dir_from_argv\((?:argv0|argv\[0\])\)", runtime_main)
require(
    len(program_sites) == 25
    and 'PSXRecompV4::mod_runtime_set_bundled_root((image.empty() ? exe_dir_from_argv(argv[0]) : image) / "mods" / "bundled");'
    in runtime_main
    and "        const auto image = image_dir();\n"
    "        g_user_dir = psx_game_user_folder(image.empty() ? exe_dir_from_argv(argv[0]) : image, problem);\n"
    in runtime_main
    and runtime_main.index("psx_game_user_folder(") < runtime_main.index("    psx_crash_trace_install_handlers();")
    and "    if (!psx_set_note_folder(user_dir_from_argv(argv[0]).string().c_str())) {\n" in runtime_main
    and "    const std::filesystem::path moved = psx_moved_to_user_dir(path, exe_dir_from_argv(argv0), user_dir_from_argv(argv0));\n"
    in runtime_main
    and '    const std::filesystem::path binary = std::filesystem::read_symlink("/proc/self/exe", ec);\n'
    in runtime_main
    and "    return moved != path || image.empty() ? moved : psx_moved_to_user_dir(path, image, user_dir_from_argv(argv0));\n"
    in runtime_main
    and "    return psx_moved_to_user_dir(path, program, user);\n" in folder
    and "    return path.is_relative() ? user_dir_from_argv(argv0) / path : in_user_dir(path, argv0);\n" in runtime_main
    and runtime_main.index("static std::filesystem::path in_user_dir(")
    < runtime_main.index("static std::filesystem::path under_user_dir(")
    and runtime_main.count('user_dir_from_argv(argv[0]) / "settings.toml"') == 6
    and '    fs::path config_path = user_dir_from_argv(argv0) / "input.ini";\n' in runtime_main
    and runtime_main.count("psx_keybinds_init(") == runtime_main.count("psx_keybinds_init(keybinds_folder(") == 5
    and '        return (user_dir_from_argv(argv0) / "").string();\n' in runtime_main
    and 'g_ovl_keybinds = keybinds_folder(argv0) + "keybinds.ini";' in runtime_main
    and 'g_rui_keybinds_path = keybinds_folder(argv0) + "keybinds.ini";' in runtime_main
    and '        return program.substr(0, program.find_last_of("/\\\\") + 1);\n' in runtime_main
    and "    return user_dir_from_argv(argv0) / filename;\n" in runtime_main
    and 'user_dir_from_argv(argv[0]) / "mods", game_id,' in runtime_main
    and 'std::string cache_dir = (user_dir_from_argv(argv[0]) / "cache").string();' in runtime_main
    and "memcard_dir   = in_user_dir(gc.runtime.memcard_dir, argv[0]);" in runtime_main
    and 'psx_note_path("psx_cps_exit_trace.json"' in runtime_main
    and 'psx_note_path("psx_last_run_report.json", kReportPath, sizeof(kReportPath));'
    in read("psxrecomp/runtime/src/crash_trace.c")
    and read("psxrecomp/runtime/src/freeze_heartbeat.c").count("psx_note_path(") == 3
    and read("psxrecomp/runtime/src/memory.c").count('psx_note_path("psx_crash.txt"') == 2
    and read("psxrecomp/runtime/src/traps.c").count('psx_note_path("psx_crash.txt"') == 1
    and 'own_or_shipped("mouse-aim.ini")' in read("src/game/input/mouse_aim.cpp")
    and 'in_user_folder("disruptor-mouse-aim.log")' in read("src/game/input/mouse_aim.cpp")
    and 'in_user_folder("disruptor-control-probe.log")' in read("src/game/input/control_probe.cpp")
    and "std::filesystem::path folder = disruptor::user_folder::prepare(program);" in read("src/game/host.cpp"),
    "in the source, each writable path of the game, from settings and keys to the notes of a crash, is named in the user folder "
    "the game host gives before anything else runs, using the real binary folder inside an AppImage for bundled files. "
    "A configured memory card folder is moved there by the rule the "
    "user folder test checks, also from the binary's own folder (an AppImage's read-only mount), and exe_dir_from_argv "
    "is left only at its 25 program-file sites, each a read, the 25th the build's mod packages",
)
require(
    'constexpr const char* kInstalledName = "DisruptorRecompData";' in read("src/game/settings/user_folder.h")
    and "return (local / kInstalledName).lexically_normal();" in folder
    and 'case Copy::portable: return (folder_of(program).parent_path() / "data").lexically_normal();' in folder
    and 'kind(root / ".portable") == fs::file_type::not_found ? Copy::installed : Copy::portable' in folder
    and window.index("const fs::path data = disruptor::user_folder::ensure_directory(")
    < window.index("const platform::Instance single(data);")
    < window.index("disruptor::user_folder::activate(program, data);")
    and '    platform::Variables given{{"PSX_USER_DIR", utf8(data)}};\n' in window
    and "    launch.environment = platform::with(platform::environment(), given);\n" in window
    and '{{"PSX_USER_DIR", utf8(trial)},' in upgrade
    and 'const fs::path trial = data / "cache" / "state-trial";' in upgrade
    and "carry" not in launcher_cmake
    and not (ROOT / "src/launcher/carry.cpp").exists(),
    "an installed copy keeps the player's files in local application data, a portable one beside its program folder, "
    "the launcher and the game find the same folder and the trial run gets one of its own",
)

package = read("tools/package_release.py")
window_class = re.search(
    r'std::string_view window_class\(\) \{ return "([^"]+)"; \}', read("src/launcher/platform_posix.cpp")
)
require(
    window_class is not None
    and f'PACKAGE_ID = "{window_class.group(1)}"' in package
    and "std::string_view window_class() { return {}; }" in read("src/launcher/platform_windows.cpp")
    and window.index("SDL_SetHint(SDL_HINT_APP_ID, std::string(name).c_str());")
    < window.index("if (!SDL_Init(SDL_INIT_VIDEO)) {")
    and "    if (window) set_window_icon(window);\n" in window
    and 'given.emplace_back("SDL_APP_ID", std::string(name));' in window,
    "on Linux the launcher's and the game's windows carry the AppImage entry's StartupWMClass, Velopack's package id, "
    "and the launcher's window its icon: a desktop shows the entry's icon for both",
)

first_frame = re.search(
    r'inline constexpr std::string_view first_frame_line = "([^"]+)";', read("src/launcher/startup_log.h")
)
require(
    first_frame is not None
    and f'std::printf("{first_frame.group(1)}%.1f s after the start\\n", seconds);'
    in read("src/game/session/diagnostics.cpp")
    and "    std::setvbuf(stdout, nullptr, _IONBF, 0);\n" in runtime_main
    and '    launch.output = data / "startup.log";\n' in window
    and 'if (first_frame_.seen(data_ / "startup.log")) game_showed_ = game_shown_ = true;' in session
    and session.index("        if (!direct_play_ && !game_showed_ && (code || now >= next_look_)) {\n")
    < session.index('if (first_frame_.seen(data_ / "startup.log"))')
    < session.index("        if (code) { game_ended(*code); changed = true; }\n")
    and "        first_frame_ = {};\n" in session
    and "    game_end_ = code;\n" in session,
    "the launcher closes for the game on the line the game writes unbuffered into startup.log at its first picture, "
    "reading each game's log from its start and once more as the game ends, and comes back or ends with its exit code",
)

print("Disruptor launcher source contract: PASS")
