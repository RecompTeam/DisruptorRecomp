#!/usr/bin/env python3
"""Source contract for a 24-bit scanout: the CPU copy of VRAM it reads and the columns it blanks."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8-sig")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def body(source: str, signature: str) -> str:
    start = source.index(signature)
    return source[start : source.index("\n}\n", start)]


def enclosing(source: str, block: str) -> list[str]:
    """The conditions open around a block of CMake, a branch after the first shown as such."""
    opened: list[str] = []
    for line in source[: source.index(block)].splitlines():
        command = line.strip()
        if command.startswith("if("):
            opened.append(command)
        elif command.startswith(("elseif(", "else(")):
            opened[-1] = f"{command} of {opened[-1]}"
        elif command.startswith("endif("):
            opened.pop()
    return opened


cmake = read("CMakeLists.txt")
gpu = read("psxrecomp/runtime/src/gpu.c")
renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
main = read("psxrecomp/runtime/src/main.cpp")

REGISTRATION = "    disruptor_contract(depth24_sync)\n"
require(
    cmake.count(REGISTRATION) == 1 and enclosing(cmake, REGISTRATION) == ["if(BUILD_TESTING)"],
    "this contract must stay registered as written, under the condition every contract of the repository is under",
)

mode = body(gpu, "static void gp1_display_mode(uint32_t val)")
require(
    "    uint32_t new_depth = (val >> 4) & 1;\n" in mode
    and "    if (new_depth && !display_depth) (void)gr_vram_read(0, 0);\n    display_depth = new_depth;\n" in mode
    and mode.count("display_depth = ") == 1
    and mode.count("gr_vram_read(") == 1,
    "the CPU copy of VRAM must be brought up to date once, as the display goes from 15-bit to 24-bit, and before the depth changes",
)
require(
    "static uint16_t glb_vram_read(int x,int y){ ensure_cpu(); return sw_vram_read(x,y); }" in renderer
    and ".vram_write = glb_vram_write, .vram_read = glb_vram_read," in renderer,
    "reading VRAM through the GL backend must bring the CPU copy up to date first",
)
ensure = body(renderer, "static void ensure_cpu(void)")
require(
    "    if (!s_raster_ok || !s_gpu_dirty) return;\n" in ensure
    and "    flush_cpu_upload();\n    pack_flush();\n    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_raw_fbo);\n"
    "    glReadPixels(0, 0, VRAM_W, VRAM_H, PSXGL_RED_INTEGER, GL_UNSIGNED_SHORT, s_vram);\n"
    in ensure
    and ensure.count("glReadPixels(") == 1,
    "bringing the CPU copy up to date must first give the GPU every pending upload, or the read back would undo them, and must read the raw copy whole, as halfwords, into the CPU array",
)
policy = body(renderer, "static void depth24_upload_policy(void)")
require(
    "    int d24 = ctx_depth24();\n    if (d24 && !s_depth24_skip_up) {\n        s_up_nrects = 0;" in policy,
    "the GL backend drops pending uploads only once the display is 24-bit, which is after the sync above",
)

scanout = read("psxrecomp/runtime/include/display_scanout.h")
margin = body(scanout, "static inline uint32_t psx_depth24_picture_width(")
stage = body(gpu, "uint32_t gpu_depth24_stage_scanout_with_width(")
require(
    "if (!trim && !fill) return width;" in margin
    and "const uint32_t trimmed = trim ? width - margin : width;" in margin
    and "upload_limit > 0u && upload_limit < trimmed ? upload_limit : trimmed;" in margin
    and "const uint32_t start = psx_depth24_picture_width(w, margin, limit, picture_width != NULL);" in stage
    and "if (picture_width) *picture_width = start;" in stage
    and "picture_width ? s_d24_confirmed_x1 : s_d24_upload_x1;" in stage
    and "s_d24_confirmed_x1" not in body(gpu, "void gpu_depth24_upload_span_reset(void)")
    and "new_y != display_area_y) s_d24_confirmed_x1 = 0u;" in body(gpu, "static void gp1_display_area_start(")
    and "((display_area_y - y) & 511u) < h"
    in body(gpu, "static void depth24_note_upload(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {")
    and "s_sw_hold_valid = 0;" in body(main, "static bool upload_software_scanout(")
    and "return SDL_UpdateTexture(sdl_texture, &source, pixels, pitch)"
    in body(main, "static bool upload_software_scanout(")
    and "const uint32_t *present_pixels = hd_pixels ? hd_pixels : sdl_pixel_buf;" in main
    and main.index("if (!upload_software_scanout(src, present_pixels)) return ep;")
    < main.index("if (!draw_software_scanout(src, dst, movie_area)) return ep;")
    < main.index("s_sw_hold_valid = 1;", main.index("if (!draw_software_scanout(src, dst, movie_area)) return ep;"))
    and "di, buf, w, (uint32_t)g_video_depth24_trailing_margin, movie_area ? &picture_width : nullptr);" in main,
    "scanout keeps every column with no margin and reports the first black column when presenting a cropped movie",
)
require(
    main.count("g_video_depth24_trailing_margin =\n                gc.runtime.video_depth24_trailing_margin;\n") == 1
    and main.count("static int           g_video_depth24_trailing_margin = 8;\n") == 1,
    "the trailing margin must come from the game's config, with the framework's 8 columns until it is read",
)

print("Disruptor 24-bit scanout source contract: PASS")
