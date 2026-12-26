#!/usr/bin/env python3
"""Source contract for gap filling: what a filler is, how the mirror draws one under its batch, and the setting."""

import re
import struct
from pathlib import Path

from menu_sources import menu_text

ROOT = Path(__file__).resolve().parents[2]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def between(source: str, opening: str, closing: str) -> str:
    start = source.index(opening)
    return source[start : source.index(closing, start)]


cmake = read("CMakeLists.txt")
renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
menu = menu_text(ROOT)
launcher = read("src/launcher/launcher_settings.cpp") + read("src/game/settings/pages.h")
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
loader = read("src/game/settings/saved.cpp")

require("    disruptor_contract(gap_filling)\n" in cmake, "this contract is registered")

require(
    "    const int filler = s_grown_under && exact && s_next_world == 2;\n" in renderer
    and "    return (world || sprite || unpinned ? 1 : 0) | (exact ? 2 : 0) | (filler ? 4 : 0);\n" in renderer
    and "            s_tb_fillers = 0;\n" in renderer
    and "        if (visual_flags & 4) s_tb_fillers++;\n" in renderer
    and "#define GROWN_COPY_PASS 0.5f\n" in renderer
    and "static float s_crack_fill = 0.5f, s_crack_width = 0.5f;\n" in renderer
    and "static int   s_grown_under = 1;\n" in renderer,
    "the game's grown copy of an exact polygon is flagged as a filler and counted in its batch, and both fillers start on",
)

require(
    """static void filler_pass_begin(float pass) {
    s_fill_pass = pass;
    geometry_visual_uniforms(s_tex_uVisual, s_tex_uCamera, s_tex_uVisualOptions, &s_tex_view, 1);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glDepthFunc(GL_LESS);
    glDepthMask(pass < 1.0f ? GL_TRUE : GL_FALSE);  /* a grown copy leaves its depth as a mark, see grown_rims_erase */
}
static void filler_pass_end(void) {
    s_fill_pass = 0.0f;
    geometry_visual_uniforms(s_tex_uVisual, s_tex_uCamera, s_tex_uVisualOptions, &s_tex_view, 1);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilMask(0x01);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_FALSE);
}
"""
    in renderer
    and """    if (s_fill_pass > 0.0f || read_only) {  /* a filler obeys the mask and leaves it as it is */
        if (!s_mask_check && !within) { glDisable(GL_STENCIL_TEST); return; }
        glEnable(GL_STENCIL_TEST);
        glStencilMask(0x00);
        glStencilFunc(GL_EQUAL, within, (s_mask_check ? 0x01 : 0) | within);
        glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
        return;
    }
"""
    in renderer,
    "a filler pass draws colour where the kept depth is farther and leaves the mask bit and the stencil as it found them, "
    "a grown copy leaves its depth as a mark",
)

require(
    """static float filler_line_width(int scale) {
    const float width = s_crack_fill * (float)scale;
    return width < 1.0f ? 1.0f : width > s_line_width_max ? s_line_width_max : width;
}
"""
    in renderer
    and """static void tex_batch_outline(const float *vertices, int nverts, int semi,const CameraIndexDraw *indexed) {
    int exact = 0;
    for (int i = 0; i < nverts && !exact; i += 3) exact = camera_draw_vertex(indexed,vertices,i,TEXV)[19] > 1.5f;
    if (!exact) return;
    filler_pass_begin(2.0f);
    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    glLineWidth(filler_line_width(s_scale));
    if (semi < 0) opaque_blend(!s_uv_view && night_terrain_active(&s_night_game)); else glDisable(GL_BLEND);
    mask_stencil(s_tb_mask);
    GLint mode = s_uSemimode, pass = s_uSemipass;
    const int specialized = s_native_material == NATIVE_WORLD && native_bind_color(semi, &mode, &pass);
    p_glUniform1i(mode, semi < 0 ? 0 : semi);
    p_glUniform1i(pass, semi < 0 ? 0 : 4);
    camera_draw_arrays(indexed,GL_TRIANGLES,0,nverts);
    if (specialized) p_glUseProgram(s_tex_prog);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    filler_pass_end();
}
"""
    in renderer
    and "p_glUniform1f(material->pull, s_tb_held_back || s_fill_pass != 0.0f ? 0.0f : s_world_margin);" in renderer,
    "the outline of a batch's exact polygons is a line of the asked width within what the context draws, drawn as a "
    "filler pass, and the fill mode is put back",
)

flush = between(renderer, "static void flush_tex_batch_now(void) {\n    if (s_tb_n == 0) return;", "\n}\n")
outline = flush.index(
    "            if (mirror_depth() && s_crack_fill > 0.0f) tex_batch_outline(vertices, nverts, semi,indexed);\n"
)
copies = flush.index(
    """            if (mirror_depth() && fillers) {  /* in sequence each copy would break the batch: 135 batches a frame against 2 */
                filler_pass_begin(GROWN_COPY_PASS);
                tex_batch_draw_passes(nverts, semi,indexed);
                filler_pass_end();
            }
"""
)
require(
    "    const int fillers = s_tb_fillers;\n" in flush
    and "        s_draw_filler = mirror_depth() && fillers;\n" in flush
    and outline
    < copies
    < flush.index("filler_pass_end();", copies)
    < flush.index("tex_batch_draw_passes(nverts, semi,indexed);", flush.index("filler_pass_end();", copies)),
    "under a batch the mirror draws the outlines, then the grown copies, then the batch itself, and the presenter is told "
    "that the batch holds copies",
)

presenter = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")
proof = read("psxrecomp/runtime/src/gpu_gl_view_projection.c.inc")
require(
    "camera_fill_depth_first(s_tb,original_count," in flush
    and "world && mirror_depth() && !supp && !held && !s_tb_held_back && !s_mask_check && !s_tb_mask" in flush
    and flush.index("if(depth_first){")
    < flush.index("tex_batch_depth_prepass(vertices,nverts,semi,indexed);")
    < outline
    and "tex_batch_by_depth(vertices, nverts, semi,indexed,depth_first);" in flush
    and "if(!depth_ready)tex_batch_depth_prepass(vertices,nverts,semi,indexed);" in renderer
    and "camera_fill_depth_first(source_vertices,source_count," in presenter
    and "if(depth_first)temporal_gap_fade_upload(u,&gap_fade);" in presenter
    and "temporal_bind_depth_program(s,c,1,&gap_fade);" in presenter
    and "if(gap_fade)temporal_gap_fade_upload(u,gap_fade);" in presenter
    and "p_glUniform1f(u->fade_power,(float)state->power);" in presenter
    and "depth_first=gap_fade.revision!=0 && gap_fade.at[3]==0.0f" in presenter
    and "if(!depth_first){" in presenter
    and "const int no_order=projected" in proof
    and "depth<limit" in proof,
    "only proven ordinary non-dissolving geometry may record depth before its unchanged outline and grown passes, "
    "and the temporal colour and depth share the actual fade state",
)

require(
    """void gl_renderer_set_gap_fill(int enabled) {
    GL_RT_SYNC(__func__);
    if (s_raster_ok) { flush_flat_batch(); flush_tex_batch(); }
    const float width = enabled ? s_crack_width : 0.0f;
    if ((enabled != 0) != s_grown_under || width != s_crack_fill) interp_reset_history();
    if (enabled && !mirror_depth()) memset(s_wide_depth_shown, 0xFF, sizeof s_wide_depth_shown);
    s_grown_under = enabled != 0;
#ifdef PSX_HAVE_VULKAN
    if(gr_backend()==GR_BACKEND_VULKAN)vk_renderer_set_gap_fill(enabled);
#endif
    s_crack_fill = width;
"""
    in renderer
    and "int gl_renderer_gap_fill(void) { return s_grown_under || s_crack_fill > 0.0f; }\n" in renderer
    and '            const char *fill = getenv("PSX_GL_CRACK_FILL"), *under = getenv("PSX_GL_GROWN_UNDER");\n'
    in renderer,
    "the setting switches both fillers together, draws what is open under the old rule, starts the presenter's history "
    "anew and has the mirror's depth made afresh",
)

require(
    'option_toggle("disruptor.gap_filling"' not in menu
    and 'key == "disruptor.gap_filling"' in options
    and "!always_enabled(key)" in launcher
    and '(!replay || settings.has_gap_filling) && !env_override_present("PSX_GL_CRACK_FILL") && !env_override_present("PSX_GL_GROWN_UNDER")'
    in menu
    and "gl_renderer_set_gap_fill(!replay || settings.gap_filling)" in menu,
    "the improvement is on in the ordinary game, with saved replay and explicit environment overrides supported",
)

require(
    """        if (d.contains("gap_filling")) try_get([&]{
            s.gap_filling = toml::find<bool>(d, "gap_filling");
            s.has_gap_filling = true;
"""
    in loader
    and """        if (s.has_gap_filling)
            f << "gap_filling = " << (s.gap_filling ? "true" : "false") << "\\n";
"""
    in loader
    and "s.has_gap_filling" in between(loader, "    if (s.has_mouse_aim", "{\n")
    and "    bool has_gap_filling = false; bool gap_filling = true;\n"
    in read("src/game/settings/game_user_settings.h"),
    "the settings file keeps the choice, which is on until changed",
)

row = between(options, '"disruptor.gap_filling", "Gap Filling", 1,', "),\n")
require(
    row.endswith("needs_geometry")
    and "constexpr const char* needs_geometry[] = {geometry_key};\n" in options
    and options.count('"disruptor.gap_filling"') == 2
    and launcher.count('"disruptor.gap_filling"') == 1
    and '    {"disruptor.gap_filling", Page::graphics},\n' in launcher,
    "the hidden setting remains in the table for older profiles",
)

presenter = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")


def depth_step(clip_z: str) -> int:
    """Returns the step of a 24-bit depth buffer a clip-space z lands on, each product rounded to a float as a GPU has it."""

    def single(value: float) -> float:
        return struct.unpack("f", struct.pack("f", value))[0]

    return round(single((single(float(clip_z)) + 1.0) * 0.5) * (2**24 - 1))


copy_frame = re.findall(
    r"u_visual_options\.w >= 1\.0 \? ([0-9.]+) : \(u_visual_options\.w > 0\.0 \|\| u_visual_options\.w < -1\.5\) \? ([0-9.]+) : \(\(u_visual > 0\.5",
    renderer,
)
copy_between = re.findall(
    r'u_visual_options\.w >= 1\.0 \? ([0-9.]+) : \(\(u_visual_options\.w > 0\.0 \|\| u_visual_options\.w < -1\.5\) \? ([0-9.]+) "',
    presenter,
)
require(
    len(copy_frame) == 1
    and copy_frame == copy_between
    and ') : 0.999999), 1.0);\\n"\n' in renderer
    and renderer.count("glClearDepth(1.0);") == 2
    and "glClearDepth(1.0);" in presenter
    and "PSXGL_DEPTH24_STENCIL8" in renderer
    and depth_step("0.999999") + 2 <= depth_step(copy_frame[0][1]) <= depth_step("1.0") - 2
    and depth_step(copy_frame[0][0]) < depth_step("0.999999")
    and depth_step(repr(1.0 - 32.0 / 65535.0)) < depth_step("0.999999")
    and "#define TEMP_ORDER_FAR 0.999999f\n" in presenter
    and "        p_glUniform4f(u->options,0,0,s->tint,GROWN_COPY_PASS); glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);\n"
    in presenter,
    "a grown copy stands a sixteenth past its polygon, so in both shaders its depth lies between that of what has no depth and the "
    "cleared one, two steps of a 24-bit buffer from each, and the farthest depth a 16-bit camera depth stores is nearer than both: a copy "
    "fills only what nothing has left a depth on, where an outline also covers what has no depth of its own",
)


rims = between(renderer, "static void grown_rims_erase(", "\n}\n")
require(
    "static void grown_rims_erase(RimTargets *t, GLuint vao, GLuint fbo, GLuint depth," in renderer
    and '    "  return q <= 16777208.0 ? 0 : q <= 16777213.0 ? 1 : 2; }\\n"\n' in renderer
    and '    "  for (int i = 1; i <= u_reach; ++i) if (kind(p + d * i) == 0) return true;\\n"\n' in renderer
    and '    "  if ((reaches(p, ivec2(1, 0)) && reaches(p, ivec2(-1, 0))) || (reaches(p, ivec2(0, 1)) && reaches(p, ivec2(0, -1)))) discard;\\n"\n'
    in renderer
    and "    p_glUniform1i(s_rim_uReach, (3 * scale + 1) / 2);\n" in renderer
    and renderer.count("grown_rims_erase(&s_rims_main, s_present_vao, fbo,") == 1
    and presenter.count("grown_rims_erase(&s_rims_thread,s_interp_thread_vao,s_temp_fbo,") == 1
    and rims.index("PSXGL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);")
    < rims.index("glDrawArrays(GL_TRIANGLES, 0, 3);")
    < rims.index("PSXGL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth, 0);")
    and depth_step("0.999999") < depth_step(copy_frame[0][1]) < depth_step("1.0"),
    "a copy's depth marks where it filled: on a frame shown and on an in-between one, a marked pixel with no geometry on both "
    "sides within one and a half native pixels, along a row or a column, takes the void's colour back",
)

print("Disruptor gap filling source contract: PASS")
