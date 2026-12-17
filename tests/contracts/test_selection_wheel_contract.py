#!/usr/bin/env python3
"""Check wheel routing, defaults and the retail inventory identity."""

import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(name: str) -> str:
    return (ROOT / name).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


mouse = read("src/game/input/mouse_aim.cpp")
wheel = read("src/game/input/selection_wheel.cpp")
menu = read("src/game/ui/menu/menu.cpp")
options = read("src/game/settings/options.cpp")
settings = read("src/game/settings/game_user_settings.h")
saved = read("src/game/settings/saved.cpp")
preferences = read("src/game/ui/menu/preferences.cpp")
require(
    "bool has_selection_wheels = false; bool selection_wheels = false;" in settings
    and '"disruptor.selection_wheels", "Selection Wheels", 0,' in options,
    "both wheels must share one option that defaults off",
)
require(
    "s.has_selection_wheels = true;" in saved
    and "if (s.has_selection_wheels)" in saved
    and "settings.has_selection_wheels && settings.selection_wheels" in preferences
    and 'changed("disruptor.selection_wheels")' in preferences,
    "the single wheel preference must save and apply both true and false",
)
require(
    mouse.index("if (disruptor_selection_wheel_frame())")
    < mouse.index("if ((!g_mouse.enabled && !pad) || !sdl_window) {")
    and "press = disruptor_selection_wheel_filter_press(press);" in mouse,
    "wheels must read the final input sample even with modern controls off, and prevent later selector injection",
)
require(
    "{std::pair{PSX_KB_L1, kWeapon}, std::pair{PSX_KB_R1, kPsionic}}" in wheel
    and "if (key_down(keys.data(), psx_keybinds_get_button(1, field)) ||\n" in wheel
    and "disruptor_second_key_held(field, keys.data(), static_cast<int>(keys.size()), held_mouse)" in wheel
    and "SDL_BUTTON_X1MASK" not in wheel,
    "the wheels must follow the configured first and second keys of the selection actions, mouse buttons among them",
)
event_handler = menu.split("int on_sdl_event(", 1)[1]
before_menu = event_handler[: event_handler.index("state_browser_event(")]
require(
    "disruptor_selection_wheel_controller_axis(event->gaxis.axis, event->gaxis.value);" in before_menu
    and "disruptor_selection_wheel_controller_axis(0, 0);" in before_menu
    and "disruptor_selection_wheel_controller_axis(1, 0);" in before_menu,
    "closing Options or Save States must not leave the wheel with a stale stick direction",
)
require(
    "gl_renderer_set_host_ui_suspended(1);" in menu
    and "disruptor_selection_wheels_set_available(g_menu.imgui_ready)" in menu
    and "g_menu.backend != PSX_HOST_UI_BACKEND_OPENGL && g_menu.backend != PSX_HOST_UI_BACKEND_VULKAN" in menu,
    "only a ready overlay can replace the selectors, and drawing must suspend interpolation",
)
require(
    "disruptor_selection_wheel_cancel();" in read("src/game/host.cpp"),
    "loading a save state must cancel stale wheel input",
)
require("disruptor_capsule_note_byte(address" in wheel, "wheel selections must be present in replay capsules")
after_input = read("src/game/host.cpp").partition("void psx_game_after_input(void) {\n")[2].partition("\n}")[0]
require(
    0
    <= after_input.find("disruptor_capsule_after_input();")
    < after_input.find("disruptor_selection_wheel_guard_input();")
    and after_input.count("disruptor_selection_wheel_guard_input();") == 1,
    "open wheels must also neutralise input on fast-forward frames with no presentation hook",
)

retail = (ROOT / "input/SLUS_002.24.code", ROOT / "input/SLUS_002.24")
require(
    "--require-artifacts" not in sys.argv[1:] or all(artifact.exists() for artifact in retail),
    "the build gate must check the retail image and executable: one is absent",
)
path = ROOT / "input/SLUS_002.24.code"
if path.exists():
    image = path.read_bytes()
    for pc, opcode in {
        0x8003E128: 0x24E77629,  # current psionic
        0x8003E134: 0x24A57B5C,  # psionic ownership base
        0x8003E190: 0x2A220005,  # five selectable psionic IDs
        0x80039A30: 0xA0227629,  # native selector stores only the ID
        0x8003D9C0: 0x28620008,  # native ammo display excludes special weapon IDs >= 8
        0x8003D9D4: 0x90226A60,  # secondary ammo index table
        0x8003D9FC: 0x90226A54,  # primary ammo index table
        0x8003DA14: 0x00822021,  # displayed count adds both pools
    }.items():
        actual = struct.unpack_from("<I", image, 0x800 + pc - 0x80011200)[0]
        require(actual == opcode, f"native inventory changed at 0x{pc:08X}")

path = ROOT / "input/SLUS_002.24"
if path.exists():
    image = path.read_bytes()
    load = struct.unpack_from("<I", image, 0x18)[0]
    for address, indices in {
        0x80056A54: (7, 1, 1, 2, 2, 4, 6, 6, 7, 7),
        0x80056A60: (7, 0, 0, 3, 3, 5, 0, 0, 7, 7),
    }.items():
        offset = 0x800 + address - load
        require(
            image[offset : offset + len(indices)] == bytes(indices), f"retail ammo mapping changed at 0x{address:08X}"
        )

print("Weapon and psionic wheel contract: PASS")
