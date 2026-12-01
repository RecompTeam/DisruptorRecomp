#!/usr/bin/env python3
"""Version and source contract for the light the game sets apart for a shot of a known kind."""

import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TEXT_OFFSET = 0x800

# The shot draw: a sector's first shot into $s3, its kind, the kind's description, its stage picking the hit's frame,
# the effect funnel's projection and its two packets, and the next shot into $s3 at the loop's end.
RETAIL_INSTRUCTIONS = {
    0x800297D4: 0xA242003C,  # The new animation frame reloads the timer before checking its shot.
    0x800297DC: 0x8E820084,
    0x800229A8: 0x2C42000C,  # Only player kinds can take the actor-impact path for this class.
    0x800229AC: 0x144000D2,
    0x800229B0: 0x34020001,
    0x80023270: 0x34020006,  # A hit on the player returns 6.
    0x8002E524: 0x2542000C,  # Player weapon kinds start at 12.
    0x8002F068: 0x14C20006,
    0x8002F074: 0xA222001D,  # Result 6 writes stage 1.
    0x8002F084: 0x14C20006,
    0x8002F090: 0xA222001D,  # Result 5 for player shots also writes stage 1.
    0x8003C03C: 0x8C337BF4,
    0x8003C04C: 0x9262001A,
    0x8003C060: 0x8C236DE8,
    0x8003C554: 0x9263001D,
    0x8003C844: 0x0C013180,
    0x8003CAC8: 0x0C0130F6,
    0x8003CAF4: 0x8E730000,
}


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


cmake = read("CMakeLists.txt")
rules = read("src/game/render/shot_lights.h")
depth = read("src/game/render/sprite_depth.cpp")
gpu = read("psxrecomp/runtime/src/gpu.c")
ddgi = read("psxrecomp/runtime/src/gpu_ddgi.c.inc")
scene = read("psxrecomp/runtime/src/gpu_ddgi_scene.c.inc")
presenter = read("psxrecomp/runtime/src/gpu_gl_ddgi.c.inc")

require(
    "    disruptor_unit_test(disruptor_shot_lights tests/unit/disruptor_shot_lights_test.cpp" in cmake
    and "    disruptor_contract(shot_lights RETAIL)\n" in cmake,
    "the shot lights' unit test and this contract must stay registered",
)
require(
    "inline constexpr uint32_t kKindByte = 26u;" in rules
    and "inline constexpr uint32_t kKinds = 0x80076DE8u;" in rules
    and "inline constexpr uint32_t kNoKind = 255u;" in rules
    and "inline constexpr uint32_t kStageByte = 29u;" in rules
    and "constexpr uint8_t kShotRecordGpr = 19u;" in depth
    and "disruptor::shot_lights::gain(CpuMemory{*cpu}, cpu->gpr[kShotRecordGpr])" in depth
    and "if (gain != 1.0f) gpu_temporal_light_sprite(packet, gain);" in depth,
    "the effect funnel's packet reads the shot's kind and description where the draw holds them",
)
require(
    "if (t && t->stamp == (uint32_t)s_frame_count && gain >= 0.0f) t->light = gain;" in gpu
    and "    t->light = 1.0f;\n" in gpu
    and "card->light = tag->light;" in ddgi
    and "if (card->light <= 0.0f || (card->flags & 12)" in scene
    and "* area * card->light;" in scene,
    "the gain goes with the sprite's tag to its card and into its lamp's power, which sets the reach too",
)
require(
    "    ddgi_scene_dynamic_lamps(list, &camera, eye, scene);\n    ddgi_scene_muzzles(list, eye, scene);" in scene
    and "    const int room = GPU_DDGI_DYNAMIC_LAMPS - scene->lamps;" in scene
    and "    const int room = GPU_DDGI_LAMPS - scene->lamps;" in presenter
    and "        ddgi_level_lamps(now);\n        for (int i = 0; s_ddgi_lamps && i < now->scene.muzzles" in presenter
    and "now->scene.lamps < GPU_DDGI_RENDER_LAMPS; ++i)\n" in presenter
    and "            now->scene.lamp[now->scene.lamps++] = now->scene.muzzle[i];" in presenter,
    "enemy muzzle flashes respect the dynamic limit and have two upload slots after fitted lamps",
)

image_path = ROOT / "input" / "SLUS_002.24"
require(
    "--require-artifacts" not in sys.argv[1:] or image_path.exists(),
    "the build gate must check the retail image: it is absent",
)
if not image_path.exists():
    print("Disruptor shot lights source contract: PASS (retail image absent)")
    sys.exit(0)
image = image_path.read_bytes()
load = struct.unpack_from("<I", image, 0x18)[0]
for address, instruction in RETAIL_INSTRUCTIONS.items():
    require(
        struct.unpack_from("<I", image, TEXT_OFFSET + address - load)[0] == instruction,
        f"the retail instruction at 0x{address:08X} is not 0x{instruction:08X}",
    )

print("Disruptor shot lights source and version contract: PASS")
