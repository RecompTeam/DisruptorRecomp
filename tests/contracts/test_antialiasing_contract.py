#!/usr/bin/env python3
"""Source contract for the anti-aliasing: multisampling of the mirror, the two filters of the shown picture, the HUD's mark."""

import re
from pathlib import Path

from menu_sources import menu_text

ROOT = Path(__file__).resolve().parents[2]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


cmake = read("CMakeLists.txt")
renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
ambient = read("psxrecomp/runtime/shaders/ambient_core.glsl")
presenter = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")
gpu = read("psxrecomp/runtime/src/gpu.c")
menu = menu_text(ROOT)
experimental = read("src/game/ui/menu/tab_experimental.cpp")
enhancements = read("src/game/ui/menu/tab_enhancements.cpp")
options = read("src/game/settings/options.cpp")
saved = read("src/game/settings/saved.cpp")
fields = read("src/game/settings/game_user_settings.h")
launcher = read("src/launcher/launcher_settings.cpp") + read("src/game/settings/pages.h")

# The canonical backing may use native texels, while the mirror and the temporal mesh keep the chosen scale.
canonical_resize = renderer.partition("static int resize_canonical_raster(int scale) {")[2].partition(
    "static int canonical_require_full(void)"
)[0]
require(
    "glViewport(0, 0, VRAM_W * s_hr_scale, VRAM_H * s_hr_scale);" in renderer
    and "p_glUniform1i(s_uPackScale, s_hr_scale);" in renderer
    and "p_glUniform1i(s_uBlitSrcDiv, s_hr_scale);" in renderer
    and "const int capture_scale = source_path == GL_PRES_VRAM ? s_hr_scale : s_scale;" in renderer
    and "if (s_hr_scale != s_scale) raster_shift(uShift, s_scale);" in renderer
    and "if (s_hr_scale != s_scale) raster_shift(uShift, s_hr_scale);" in renderer
    and "if (!ensure_scratch_target(w, h)) return 0;" in renderer
    and "const int resize_hr = new_hr_scale != old_hr_scale;" in renderer
    and "rescale_into(s_hr_fbo, s_hr_tex, new_hr_fbo, VRAM_W, old_hr_scale, new_hr_scale);" in renderer
    and "if (!wide_transfer_succeeded()) goto fail;" in renderer,
    "canonical pack/upload/capture use the backing scale and the wide mirror keeps its own sample grid and scratch",
)
require(
    "rescale_into(s_hr_fbo, s_hr_tex, fbo, VRAM_W, s_hr_scale, scale);" in canonical_resize
    and canonical_resize.index("rebuild_replacement_stencil(fbo, scratch_fbo ? scratch_fbo : s_scratch_fbo")
    < canonical_resize.index("delete_scale_target(&s_hr_fbo, &s_hr_tex, &s_hr_rb);")
    < canonical_resize.index("(void)replace_scratch_target(w, h);")
    and "const int w = VRAM_W * scale, h = VRAM_H * scale;" in canonical_resize
    and "wide_free_all" not in canonical_resize
    and "deferred_vram_flush();" not in canonical_resize
    and "psx_camera_present_covers(wide_view_pose(fbo, disp_y), disp_y, disp_h);" in renderer
    and "if (ctx_drawing_flat() || !s_geometry_correction || s_ws_ablate)" in renderer
    and "if (canonical_require_full() && restore_world)" in renderer
    and "flush_flat_batch();" not in canonical_resize
    and "flush_tex_batch();" not in canonical_resize
    and "flush_cpu_upload();" not in canonical_resize,
    "native backing begins with a complete mirror, keeps deferred GP0 commands and restores the legacy scale for flat frames",
)

output_resize = renderer.partition("static int resize_gpu_raster(int scale) {")[2].partition(
    "static int init_gpu_raster(void) {"
)[0]
require(
    output_resize.index("rebuild_replacement_stencil(hr, new_scratch_fbo") < output_resize.index("wide_free_twins();")
    and output_resize.index("rebuild_replacement_stencil(new_wide_fbo[i], new_scratch_fbo")
    < output_resize.index("wide_free_twins();")
    and "if (!wide_transfer_succeeded()) goto fail;" in output_resize
    and output_resize.index("s_stencil_valid = 1;") > output_resize.index("wide_free_twins();"),
    "an output resize preserves original color and mask resources until every replacement copy succeeds",
)

require(
    "static int s_aa_average = 0, s_aa_edges = 0;\n" in renderer
    and "    const int grown = s_aa_average && rows > lh ? 2 : 1;\n"
    "    const int on = !s_uv_view && (grown > 1 || (s_aa_edges && edges)) && s_aa_prog && lw > 0 && lh > 0;\n"
    "    if (t->tex && (!on || t->w != lw * grown || t->h != lh * grown)) {\n"
    in renderer
    and "        t->w = lw * grown;\n        t->h = lh * grown;\n        p_glActiveTexture(PSXGL_TEXTURE0);  /* the unit every draw binds for itself */\n"
    "        t->tex = make_tex(GL_RGBA8, t->w, t->h, GL_RGBA, GL_UNSIGNED_BYTE);\n"
    "        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);\n"
    "        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);\n"
    in renderer
    and "    if (on && t->fbo) {\n        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, t->fbo);\n        glViewport(0, 0, t->w, t->h);\n        return grown;\n    }\n"
    "    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, output_target(thread));\n"
    "    glViewport(lx, output_row(thread, ly, lh), lw, lh);\n    return 0;\n}\n"
    in renderer,
    "both filters start off and without them a picture's last draw goes to the window as before: with one the draw goes to a "
    "target, twice the picture's size on screen where a finer source is averaged down and the picture's size where only its "
    "edges are smoothed, read through the linear filter",
)
require(
    "        if (!make_fbo(&t->fbo, t->tex, 0)) {\n"
    '            fprintf(stdout, "psxrecomp: GL anti-aliasing has no target, switched off\\n");\n'
    "            p_glDeleteFramebuffers(1, &t->fbo);\n            glDeleteTextures(1, &t->tex);\n            t->fbo = t->tex = 0;\n"
    "            t->w = t->h = 0;\n            s_aa_average = s_aa_edges = 0;\n        }\n"
    in renderer
    and "        if (t->fbo) p_glDeleteFramebuffers(1, &t->fbo);\n        glDeleteTextures(1, &t->tex);\n        t->fbo = t->tex = 0;\n"
    in renderer
    and "static AaTarget s_aa_target[2];\n" in renderer
    and "    AaTarget *t = &s_aa_target[thread];\n" in renderer,
    "a target that cannot be made is dropped whole and switches both filters off, so that switching one on again tries again: "
    "one of another size or left unused is freed, and each of the two GL contexts has its own",
)
require(
    "static void aa_end(int thread, GLuint vao, int grown, int edges, int lx, int ly, int lw, int lh) {\n"
    "    if (!grown) return;\n"
    "    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, output_target(thread));\n"
    "    glViewport(lx, output_row(thread, ly, lh), lw, lh);\n"
    "    p_glActiveTexture(PSXGL_TEXTURE0);\n"
    "    glBindTexture(GL_TEXTURE_2D, s_aa_target[thread].tex);\n"
    "    p_glUseProgram(s_aa_prog);\n"
    in renderer
    and "    p_glUniform4f(s_aa_uUvRect, 0.0f, 1.0f, 1.0f, 0.0f);" in renderer
    and "    p_glUniform4f(s_aa_uPx, 1.0f / (float)lw, 1.0f / (float)lh, s_aa_edges && edges ? 1.0f : 0.0f, 0.0f);\n"
    in renderer
    and '        s_aa_prog = link_fragment(present_vertex, AA_FS, 0, "anti-aliasing");\n' in renderer,
    "the filter draws the target into the picture's place in the window, the right way up, a screen pixel a step, and smooths "
    "edges only where that filter is on and the picture carries the mirror's marks",
)
require(
    '    "bool flat_ui(float mark){ return abs(mark - 0.75) < 0.02 || abs(mark - 0.95) < 0.02; }\\n"' in renderer
    and '    "  is_ui = flat_ui(point.a);\\n"' in renderer
    and '    "  return is_ui ? point : vec4(filtered.rgb, point.a); }\\n"' in renderer
    and '    "  bool here_ui; vec4 here = present_sample(u_tex, v_uv, here_ui);\\n"\n'
    '    "  frag = vec4(here.rgb, 1.0);\\n"\n'
    '    "  if (u_px.z < 0.5 || here_ui) return;\\n"\n'
    in renderer
    and '    "  if (north_ui || south_ui || east_ui || west_ui) return;\\n"\n' in renderer
    and '    "  if (contrast < max(0.0312, most * 0.125)) return;\\n"\n' in renderer
    and '    "  bool level = across_rows >= across_columns;\\n"\n' in renderer
    and '    "  float side = (level ? px.y : px.x) * (lower ? -1.0 : 1.0);\\n"\n' in renderer
    and '    "  float shift = 0.5 - min(back_far, fore_far) / (back_far + fore_far);\\n"\n'
    '    "  if (((back_far < fore_far ? back_d : fore_d) < 0.0) == (m < mean)) shift = 0.0;\\n"\n'
    in renderer
    and '    "  shift = max(shift, 0.75 * lone * lone);\\n"\n'
    '    "  frag = vec4(texture(u_tex, v_uv + (level ? vec2(0.0, shift * side) : vec2(shift * side, 0.0))).rgb, 1.0);\\n"\n'
    in renderer,
    "a pixel without an edge is the target's mean under it and nothing else, and so is a flat picture's pixel and one beside it: "
    "a world's pixel on an edge is read up to half a pixel across it by its place along the edge's step, and up to three "
    "quarters where it stands alone among its neighbours",
)
require(
    "static int aa_edges_of(int path) { return path == GL_PRES_WIDE || !s_geometry_correction; }\n" in renderer
    and "present_target_quad(s_hr_tex, VRAM_W, VRAM_H, s_hr_scale," in renderer
    and "present_target_quad(tex, g_wide_w, VRAM_H, s_scale," in renderer
    and "                                int lx, int ly, int lw, int lh, int path) {\n"
    "    const int edges = aa_edges_of(path), grown = aa_begin(0, h * source_scale, edges, lx, ly, lw, lh);\n"
    in renderer
    and "    p_glUseProgram(0);\n    aa_end(0, s_present_vao, grown, edges, lx, ly, lw, lh);\n}\n" in renderer
    and "                        disp_x, disp_y, w, h, linear, lx, ly, lw, lh, GL_PRES_VRAM);\n" in renderer
    and "                            0, disp_y, g_wide_w, disp_h, linear, lx, ly, lw, lh, GL_PRES_WIDE);\n" in renderer
    and "    const int edges = aa_edges_of(s_interp_source_path), grown = aa_begin(1, s_interp_h, edges, lx, ly, lw, lh);\n"
    in renderer
    and "    p_glActiveTexture(PSXGL_TEXTURE0);\n    aa_end(1, s_interp_thread_vao, grown, edges, lx, ly, lw, lh);\n    return alpha;\n"
    in renderer
    and "    const int grown=aa_begin(1,s->height*s->scale,1,lx,ly,lw,lh);\n    glBindTexture(GL_TEXTURE_2D,s_temp_tex);\n"
    in presenter
    and "    p_glBindVertexArray(0); p_glUseProgram(0);\n    aa_end(1,s_interp_thread_vao,grown,1,lx,ly,lw,lh);\n    ++s_temp_replays;\n"
    in presenter
    and renderer.count("aa_begin(") == 4
    and renderer.count("aa_end(") == 4
    and "const int grown=aa_begin(1,picture->h,1,lx,ly,lw,lh);" in presenter
    and "aa_end(1,s_interp_thread_vao,grown,1,lx,ly,lw,lh);" in presenter
    and presenter.count("aa_begin(") == presenter.count("aa_end(") == 2,
    "the frame loop's picture, a real frame on the presenter's thread and an in-between frame each go through the target on "
    "their own context: the canonical surface, which carries no marks, has its edges smoothed only without geometry correction, "
    "where it is the world's picture and not a full-2D frame's",
)
require(
    "    const int thread = t == &s_ssao_thread;\n    glDisable(GL_SCISSOR_TEST);\n" in renderer
    and "    gz_begin_at(thread, GZ_SHADE_LAMPS);\n    ddgi_lamp_pass(thread, " in renderer
    and "                   u0, v0, u1, v1, lw, lh, lens, teleport_warp, tile_shade);\n    gz_end_at(thread);\n    if (temporal_expired(expires)) return -1;\n    gz_begin_at(thread, GZ_SHADE_MIX);\n"
    "    const int grown = aa_begin(thread, (int)((v1 - v0) * (float)h + 0.5f), 1, lx, ly, lw, lh);\n"
    in renderer
    and "    const float first_row = grown ? 0.0f : (float)output_row(thread, ly, 0);\n" in renderer
    and "                        v1, grown ? 0.0f : (float)lx, first_row, mix_view, (float)grown, lens, grid_x, grid_y)) {\n"
    in renderer
    and "        p_glUniform4f(s_ssao_mix_uSpan, grown ? 0.0f : (float)lx, first_row, mix_view, (float)grown);\n"
    "    }\n    glDrawArrays(GL_TRIANGLES, 0, 3);\n    p_glBindVertexArray(0);\n    p_glUseProgram(0);\n"
    "    aa_end(thread, vao, grown, 1, lx, ly, lw, lh);\n"
    in renderer
    and '    "  vec2 pixel = abs(gl_FragCoord.xy-u_span.xy)/max(u_span.w, 1.0);\\n"\n' in renderer
    and '    "  ivec2 at = ivec2(pixel), most = textureSize(u_shade, 0) - 1;\\n"\n' in renderer
    and '    "  vec2 at = pixel*u_ao_grid.xy-0.5;\\n"' in renderer
    and "p_glUniform4f(s_ssao_mix_uGrid, grid_x, grid_y, scale*(1.0f/w), scale*(1.0f/h));" in renderer
    and '    "  bool is_ui; vec4 seen = present_sample(u_tex, v_uv, is_ui);\\n"\n    "  if (u_span.z < 0.5) { frag = seen; return; }\\n"\n'
    in renderer
    and '    "  if (u_span.z < 1.5 && is_ui) { frag = seen; return; }\\n"\n' in renderer
    and '    "  frag = vec4(u_span.z > 1.5 ? vec3(0.0, 0.0, 0.25) : c, seen.a);\\n"\n' in renderer
    and '    "  frag = vec4(u_span.z > 1.5 ? vec3(lit) : c*lit, seen.a); }\\n";\n' in renderer,
    "a shaded picture goes through the target too with the mirror's marks handed on, the lighting's own passes drawn before "
    "it and its mix given the same span, and its shading is looked up from the display pixel even for a reduced grid "
    "or a supersampled anti-aliasing target",
)
require(
    "static int s_world_begun = 0, s_frame_drawn = 0;\n"
    "extern int gpu_ws_drawing_flat(void);\n"
    "static float flat_picture_flags(int visual_flags) {\n"
    "    return visual_flags == 0 && (s_world_begun || ctx_drawing_flat()) ? -1.0f : (float)visual_flags;\n"
    "}\n"
    in renderer
    and "    if (world || sprite) s_world_begun = 1;\n    s_frame_drawn = 1;\n" in renderer
    and "    if (s_frame_drawn) s_world_begun = s_frame_drawn = 0;\n    msaa_apply();\n" in renderer
    and "            vp[19] = flat_picture_flags(visual_flags);               /* a_visual_flags */\n" in renderer
    and "int gpu_ws_drawing_flat(void) { return !ws_game_mode_of(0); }\n" in gpu
    and "static int ws_game_mode(void) { return ws_game_mode_of(0); }" in gpu,
    "a flat picture is the HUD's when the frame's world has begun before it or the frame is a full-2D one to the widescreen code's own draw-time question, the backdrop's when "
    "not: a frame runs from one present to the next that something was drawn before",
)
require(
    '"  v_bill = u_visual > 0.5 ? (a_visual_flags < -0.5 && a_visual_flags > -1.5 ? 0.75 : (abs(a_camz) > 16.0 && a_visual_flags < 1.5) ? 2.0 : 1.0) : 0.0;\\n";\n'
    in renderer
    and '            "  v_bill = a_visual_flags < -0.5 && a_visual_flags > -1.5 ? 0.75 : (a_visual_flags < 1.5 && a_order > -0.9999 && a_order < 0.9999) ? 2.0 : 1.0;\\n"\n'
    in presenter
    and '        "  if (v_bill > 0.5 && v_bill < 0.9) frag.a = (!blended && frag.a > 0.5) ? 0.95 : 0.75;\\n"\n'
    '        "  else if (v_bill > 0.5 && blended) frag.a = emits ? (" SHADE_ADD_FIRST " + floor(" SHADE_ADD_RANGE "*glow))/255.0 : 0.25;\\n"\n'
    '        "  else if (v_bill > 1.5) frag.a = 0.5;\\n"\n'
    in renderer
    and '    "  if(c.a<0.5 || (c.a>0.7 && c.a<0.8)) discard; frag=vec4(0.0); }\\n";' in renderer
    and "return (mark > 0.2 && mark < 0.3) || (mark > 0.7 && mark < 0.8);" in ambient
    and "return ao_reject_tap(ao_mark(uv));" in ambient
    and "float depth = cam(uv);" in ambient
    and "depths[j] = ao_excluded(uv) ? 0.0 : depth;" in ambient
    and '    "  return ((mark > 0.2 && mark < 0.6) || (mark > 0.7 && mark < 0.8)) ? 0.0 : ao_cam(uv, band, half_pixel); }\\n"'
    in renderer
    and '    "  return (mark > 0.2 && mark < 0.6) || (mark > 0.7 && mark < 0.8) || abs(mark-0.95) < 0.02; }\\n"'
    in renderer
    and "if (ao_unshaded(ao_mark(v_uv)) && u_span.z < 3.5) return;" in ambient
    and "if (d == 0.0 || ao_unshaded(ao_mark(uv))) return 1.0;" in renderer
    and renderer.count("mark > 0.7 && mark < 0.8") == 2,
    "on the mirror and in an in-between frame a flat picture over the world marks its pixels in the alpha: 0.95 where it is "
    "opaque with the mask bit and 0.75 elsewhere, blended or not. The shading takes 0.75 as it took such a picture's blends, "
    "no surface and nothing to shade, leaves 0.95 alone as a picture with no depth of its own, and the stencil rebuilt from "
    "the alpha takes 0.75 for no mask bit, as that pixel had before",
)
masked_pass = renderer.partition("const int masked = light.ao[1] > 0.0f && ssao_tap_mask(t, color, w, h);")[2]
masked_pass = masked_pass.partition("if(retained_picture)t->cached=key;")[0]
require(
    "layout(location = 0) out uint mask;" in ambient
    and "ivec2 pixel = min(first + ivec2(i & 3, i >> 2), last);" in ambient
    and "if (ao_reject_tap(texelFetch(u_tex, pixel, 0).a)) bits |= 1u << uint(i);" in ambient
    and "u_span.w > 0.5 && all(equal(textureSize(u_tex, 0), ivec2(round(1.0/u_texel))))" in ambient
    and "ivec2 pixel = clamp(ivec2(uv*vec2(size)), ivec2(0), size-1);" in ambient
    and "uint bits = texelFetch(u_tap_mask, pixel >> 2, 0).r;" in ambient
    and "return (bits & (1u << uint((pixel.x & 3) + 4*(pixel.y & 3)))) != 0u;" in ambient
    and "if (!wide_transfer_succeeded() || !ready || !t->mask_fbo) goto failed;" in renderer
    and "if (wide_transfer_succeeded()) return 1;" in renderer
    and "p_glUniform1i(s_ssao_uTapMask, 2);" in masked_pass
    and "(float)s_ssao, (float)masked);" in masked_pass
    and "if (masked) {\n            p_glActiveTexture(PSXGL_TEXTURE0 + 2);\n"
    "            glBindTexture(GL_TEXTURE_2D, t->mask);"
    in masked_pass
    and masked_pass.index("glBindTexture(GL_TEXTURE_2D, t->mask);")
    < masked_pass.index("glDrawArrays(GL_TRIANGLES, 0, 3);")
    < masked_pass.index("glBindTexture(GL_TEXTURE_2D, 0);"),
    "the material mask uses the same 4x4 row order and texel address in both shaders, with direct reads on failure",
)
require(
    "static int s_msaa_asked = 0, s_msaa = 0;\n" in renderer
    and "void gl_renderer_set_multisampling(int samples) { GL_RT_SYNC(__func__); s_msaa_asked = samples >= 2 ? samples : 0; }\n"
    in renderer
    and "    int want = s_geometry_correction && p_glRenderbufferStorageMultisample ? s_msaa_asked : 0;\n"
    "    if (want > s_msaa_most) want = s_msaa_most;\n"
    "    if (want < 2) want = 0;\n"
    "    if (want != s_msaa) {\n"
    "        if (!wide_resolve_twins()) return;\n"
    "        wide_free_twins();\n"
    "        s_msaa = want;\n"
    "    }\n"
    "    const int shaded = s_msaa && s_ssaa_asked && p_glMinSampleShading;\n"
    "    if (shaded != s_ssaa) sample_shading(s_ssaa = shaded);\n"
    in renderer
    and "        glGetIntegerv(PSXGL_MAX_SAMPLES, &s_msaa_most);\n" in renderer
    and '    p_glRenderbufferStorageMultisample = (void *)SDL_GL_GetProcAddress("glRenderbufferStorageMultisample");\n'
    in renderer,
    "multisampling starts off, runs only on the corrected mirror at the driver's most at most, and a change of the samples "
    "takes effect at a present with every twin handed back first",
)
require(
    "static int s_ssaa_asked = 0, s_ssaa = 0;\n" in renderer
    and "void gl_renderer_set_sample_shading(int enabled) { GL_RT_SYNC(__func__); s_ssaa_asked = enabled != 0; }\n"
    in renderer
    and "static void sample_shading(int on) {\n"
    "    if (!on) { glDisable(PSXGL_SAMPLE_SHADING); return; }\n"
    "    glEnable(PSXGL_SAMPLE_SHADING);\n"
    "    p_glMinSampleShading(1.0f);\n"
    "}\n"
    in renderer
    and "#define PSXGL_SAMPLE_SHADING 0x8C36\n" in renderer
    and "        glGetIntegerv(0x821B /* GL_MAJOR_VERSION */, &major);\n"
    '        p_glMinSampleShading = major >= 4 ? (void *)SDL_GL_GetProcAddress("glMinSampleShading")\n'
    '            : SDL_GL_ExtensionSupported("GL_ARB_sample_shading") ? (void *)SDL_GL_GetProcAddress("glMinSampleShadingARB") : NULL;\n'
    in renderer
    and renderer.count("sample_shading(") == 4
    and "    const int shading=use_msaa && s_ssaa;\n"
    "    if (s_temp_shading!=shading) sample_shading(s_temp_shading=shading);\n"
    "    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,use_msaa ? s_temp_ms.fbo : s_temp_fbo);\n"
    in presenter
    and "    memset(&s_temp_ms,0,sizeof(s_temp_ms));\n    s_temp_samples=s_temp_failed_ms_rows=s_temp_shading=0;\n"
    in presenter,
    "supersampling starts off and is multisampling with every sample shaded: it is on only while samples are in use and the "
    "context is GL 4.0 or has the extension, whose call alone is taken, and each of the two GL contexts is told when it "
    "changes, the presenter's before it draws a frame",
)
require(
    "    if (i < 0 || s_msaa < 2) return fbo;\n"
    "    if (!s_wide_ms_fbo[i] && !wide_twin_make(i)) return fbo;\n"
    "    s_wide_ms_fresh[i][1] = 0;\n"
    "    return s_wide_ms_fbo[i];\n"
    in renderer
    and "    ms_color_attach(&s_wide_ms_color[i], &s_wide_ms_rb[i], s_msaa, w, h);\n" in renderer
    and "    p_glRenderbufferStorageMultisample(PSXGL_RENDERBUFFER, samples, GL_RGBA8, w, h);\n" in renderer
    and "        p_glTexImage2DMultisample(PSXGL_TEXTURE_2D_MULTISAMPLE, samples, PSXGL_DEPTH24_STENCIL8, w, h, GL_TRUE);\n"
    in renderer
    and "    ms_depth_attach(&s_wide_ms_depth[i], &s_wide_ms_ds[i], s_msaa, w, h);\n"
    "    if (p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER) != PSXGL_FRAMEBUFFER_COMPLETE ||\n"
    "        !wide_blit(s_wide_fbo[i], s_wide_ms_fbo[i], 0, VRAM_H)) {\n"
    in renderer
    and "        if (made <= 8 && p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER) == PSXGL_FRAMEBUFFER_COMPLETE) return;"
    in renderer
    and "    p_glRenderbufferStorageMultisample(PSXGL_RENDERBUFFER, samples, PSXGL_DEPTH24_STENCIL8, w, h);\n"
    "    p_glBindRenderbuffer(PSXGL_RENDERBUFFER, 0);\n"
    "    p_glFramebufferRenderbuffer(PSXGL_FRAMEBUFFER, PSXGL_DEPTH_STENCIL_ATTACHMENT, PSXGL_RENDERBUFFER, *renderbuffer);\n"
    in renderer
    and "        wide_twin_free(i);\n        s_msaa_asked = 0;\n        if (!wide_resolve_twins()) return 0;\n"
    "        wide_free_twins();\n        s_msaa = 0;\n        return 0;\n"
    in renderer
    and "return rebuild_stencil_pixels(wide_drawn(target_fbo), s_scratch_tex, target_w, target_h);" in renderer
    and "        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, wide_drawn(g_wide_cur));\n    wide_depth_begin();\n" in renderer
    and "    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, wide_drawn(g_wide_cur));\n    wide_depth_begin();\n" in renderer
    and "    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, wide_drawn(fbo));\n    glViewport(0, 0, g_wide_w * s_scale, H);\n"
    in renderer
    and "    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, wide_drawn(fbo));\n    glViewport(0, 0, W, H);\n" in renderer
    and "    const GLuint target = wide_drawn(to);" in renderer
    and "    wide_drawn(fbo);  /* first: making a twin binds framebuffers of its own */\n" in renderer
    and "    const GLuint target = wide_drawn(fbo);" in renderer
    and renderer.count("wide_drawn(") == 9
    and "p_glBindFramebuffer(PSXGL_FRAMEBUFFER, g_wide_cur)" not in renderer,
    "what is drawn into a mirror surface goes to its multisample twin, colour, depth and stencil, and a twin begins as the "
    "surface stands: one that cannot be made switches multisampling off with the others handed back",
)
require(
    "    const int cached = y >= s_wide_ms_fresh[i][0] && y + h <= s_wide_ms_fresh[i][0] + s_wide_ms_fresh[i][1];\n"
    "    if (!wide_restore_captures(fbo, y * s_scale, h * s_scale, !cached)) return 0;\n"
    "    if (cached) return 1;\n"
    "    if (!wide_blit(s_wide_ms_fbo[i], fbo, y, h)) return 0;\n"
    "    wide_overwrite_captures(fbo, y * s_scale, h * s_scale);\n"
    "    s_wide_ms_fresh[i][0] = y;\n    s_wide_ms_fresh[i][1] = h;\n"
    in renderer
    and "                        GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);\n"
    in renderer
    and "    glDisable(GL_SCISSOR_TEST);\n    p_glBlitFramebuffer(0, y * s_scale, w, (y + h) * s_scale, 0, y * s_scale, w, (y + h) * s_scale,\n"
    in renderer
    and "    const int resolved = wide_blit_center(fbo, disp_x, disp_y, disp_h) && wide_resolved(fbo, disp_y, disp_h);\n"
    in renderer
    and "    if (!ensure_scratch_target(target_w, target_h) || !wide_resolved(target_fbo, 0, VRAM_H)) return 0;\n"
    "    if (!copy_stencil_source(target_fbo, s_scratch_fbo, target_w, target_h)) {\n"
    in renderer
    and renderer.count("    if (!wide_resolved(fbo, 0, VRAM_H)) return 0;\n") == 2
    and "    if (!wide_resolved(from, src_y, h) || !wide_transfer_ready()) {\n"
    "        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);\n        return 0;\n    }\n"
    in renderer
    and "    if (!ensure_scratch_target(g_wide_w * s_scale, VRAM_H * s_scale) || !wide_resolved(fbo, src_y, h)) return;\n    const int S = s_scale;\n    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, fbo);\n"
    in renderer
    and renderer.count("wide_resolved(") == 7
    and "        const int copied = wide_blit(s_wide_ms_fbo[i], s_wide_fbo[i], 0, VRAM_H);\n"
    "        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);\n        s_wide_ms_fresh[i][1] = 0;\n        if (!copied) return 0;\n"
    in renderer
    and "    if (!wide_resolve_twins()) goto fail;\n" in renderer
    and "    wide_free_twins();\n    {\n        GLuint old_hr_tex = resize_hr ? s_hr_tex : 0," in renderer
    and "    for (int i = 0; i < WIDE_MAX_SURF; i++) {\n        wide_twin_free(i);\n        if (s_wide_fbo[i]) { p_glDeleteFramebuffers(1, &s_wide_fbo[i]);"
    in renderer,
    "before a mirror surface is shown, captured, read back or rebuilt its twin's rows are resolved into it once for what was "
    "drawn, and a twin is handed back whole before its surface changes scale and freed with it",
)
require(
    "    const int samples=s_msaa;\n    const int rows=layout->storage_rows;\n"
    "    if (!s_temp_fbo || s_temp_width!=width || s_temp_scale!=scale || s_temp_samples!=samples || s_temp_rows!=rows) {\n"
    in presenter
    and "    ms_color_attach(&target.color,&target.color_storage,samples,width*scale,rows);\n" in presenter
    and "    const int use_msaa=temporal_ms_ready(s->height);\n" in presenter
    and "    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,use_msaa ? s_temp_ms.fbo : s_temp_fbo);\n"
    "    // The world vertex shaders still project into the logical VRAM viewport.\n"
    "    glViewport(0,0,s->width*s->scale,VRAM_H*s->scale);\n"
    in presenter
    and "    s_temp_scene_depth=0;\n    glDisable(GL_DEPTH_TEST);\n"
    "    const int resolved=!temporal_expired(expires) && (!use_msaa || temporal_resolve_msaa(layout.width_pixels,s_temp_compact?layout.storage_rows:layout.visible_rows));\n"
    "    gz_end(GZ_BETWEEN_RESOLVE);\n    if (temporal_expired(expires)) return temporal_incomplete(1);\n"
    "    if (!resolved) return temporal_incomplete(0);\n"
    in presenter
    and "    p_glBlitFramebuffer(0,0,width,height,0,0,width,height,GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT,GL_NEAREST);\n"
    "    const int copied=wide_transfer_succeeded();\n    p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_temp_fbo);\n    return copied;\n"
    in presenter
    and "    ms_depth_attach(&target.depth,&target.depth_storage,samples,width*scale,rows);\n" in presenter
    and "    if (!complete || !clean) {\n        temporal_multisample_release(&target);\n        return 0;\n    }\n"
    "    temporal_multisample_release(&s_temp_ms);\n    target.height=s_temp_compact?(rows-(rows<VRAM_H*scale?1:0))/scale:height;\n    s_temp_ms=target;\n"
    in presenter
    and "    return s_temp_ms.fbo && s_temp_ms.height>=height;\n" in presenter
    and "    if (samples>=2 && !temporal_ms_ready(height) &&\n"
    "        (!s_temp_failed_ms_rows || ms_rows<s_temp_failed_ms_rows) &&\n"
    "        !temporal_multisample_target(width,height,scale,samples)) s_temp_failed_ms_rows=ms_rows;\n"
    "    return 1;\n"
    in presenter
    and "    if (s_wide_ms_ds[i]) p_glDeleteRenderbuffers(1, &s_wide_ms_ds[i]);\n" in renderer,
    "an in-between frame is drawn through a twin of the same samples and resolved, colour and depth, before it is shaded, "
    "shown or read: a twin that cannot be made leaves the plain surface in use",
)
target = presenter[presenter.index("static int temporal_target(int width,") :].split("\n}\n", 1)[0]
require(
    "psx_temporal_target_layout(s->width,s->height,s->scale,VRAM_H,s_temp_compact,&layout)" in presenter
    and target.index("new_fbo=0,new_color=make_tex") < target.index("delete_scale_target(&s_temp_fbo")
    and "delete_scale_target(&new_fbo,&new_color,NULL);" in target
    and "s_temp_target_retry=(TemporalTargetRetry){width,rows,scale,samples," in target
    and "s_temp_rows=rows;" in target
    and "layout.width_pixels,layout.storage_rows,0," in presenter
    and "0.5f/s->width,layout.v0,1-0.5f/s->width,layout.v1" in presenter
    and "s_temp_compact?s_temp_rows:height*scale" in presenter
    and "glViewport(0,0,s->width*s->scale,VRAM_H*s->scale);" in presenter,
    "the temporal target changes only its physical storage and sampling coordinates, preserves its logical viewport, "
    "and commits a replacement only after validation",
)

require(
    "inline constexpr int kDisruptorSampleCounts[] = {0, 2, 4, 8};\n" in fields
    and 'constexpr const char* antialiasing_levels[] = {"Off", "2x MSAA", "4x MSAA", "8x MSAA", "2x SSAA", "4x SSAA", "8x SSAA"};\n'
    in options
    and '    choice("disruptor.multisampling", "Anti-Aliasing", 0,\n' in options
    and "           antialiasing_saved, antialiasing, set_antialiasing, needs_geometry, 0,\n"
    '           "Recommended: Off or 2x MSAA\\nCost: 4x and 8x are much heavier, especially SSAA"),\n'
    in options
    and "    return samples > 0 && settings.sample_shading ? samples + sample_levels : samples;\n" in options
    and "    settings.has_multisampling = settings.has_sample_shading = true;\n"
    "    settings.sample_shading = index > sample_levels;\n"
    "    settings.multisampling = PSXRecompV4::kDisruptorSampleCounts[settings.sample_shading ? index - sample_levels : index];\n"
    in options
    and '"disruptor.sample_shading"' not in options
    and '"disruptor.downscale_averaging"' not in options
    and '"disruptor.edge_smoothing"' not in options
    and "                        std::span<const char* const> needs = {}, int offered = 0, const char* notice = nullptr) {\n"
    "    return {key, Kind::choice, label, saved, get, set, initial, 0,\n"
    "            (offered > 0 ? offered : static_cast<int>(choices.size())) - 1, choices, needs, Unit::none, hint, notice};\n"
    in options,
    "anti-aliasing is a saved setting that starts off, one list over the samples and their shading that needs geometry "
    "correction, and the two filters are withdrawn from the shared table",
)
require(
    '            const int read = toml::find<int>(d, "multisampling");\n'
    "            const int samples = read == 16 ? 8 : read;  // 16 was offered once: 40% more GPU work than 8 at 8x scale, no edge seen\n"
    "            if (std::ranges::find(kDisruptorSampleCounts, samples) != std::end(kDisruptorSampleCounts)) {\n"
    "                s.multisampling = samples;\n                s.has_multisampling = true;\n"
    in saved
    and '        if (s.has_multisampling)\n            f << "multisampling = " << s.multisampling << "\\n";\n' in saved
    and '        if (d.contains("downscale_averaging")) try_get([&]{\n            s.downscale_averaging = toml::find<bool>(d, "downscale_averaging");\n'
    "            s.has_downscale_averaging = true;\n"
    in saved
    and '        if (s.has_downscale_averaging)\n            f << "downscale_averaging = " << (s.downscale_averaging ? "true" : "false") << "\\n";\n'
    in saved
    and '        if (d.contains("edge_smoothing")) try_get([&]{\n            s.edge_smoothing = toml::find<bool>(d, "edge_smoothing");\n            s.has_edge_smoothing = true;\n'
    in saved
    and '        if (s.has_edge_smoothing)\n            f << "edge_smoothing = " << (s.edge_smoothing ? "true" : "false") << "\\n";\n'
    in saved
    and '        if (d.contains("sample_shading")) try_get([&]{\n            s.sample_shading = toml::find<bool>(d, "sample_shading");\n            s.has_sample_shading = true;\n'
    in saved
    and '        if (s.has_sample_shading)\n            f << "sample_shading = " << (s.sample_shading ? "true" : "false") << "\\n";\n'
    in saved
    and "        s.has_multisampling || s.has_sample_shading || s.has_downscale_averaging || s.has_edge_smoothing ||\n"
    in saved
    and '    {"disruptor.multisampling", Page::graphics, "Image quality"},\n    {"disruptor.texture_filtering", Page::graphics},\n'
    in launcher
    and launcher.count('"disruptor.multisampling"') == 1
    and '"disruptor.downscale_averaging"' not in launcher
    and '"disruptor.edge_smoothing"' not in launcher
    and '"disruptor.sample_shading"' not in launcher,
    "each of the four keys is read from the file, the samples only as a count the list has, written back and counted as a "
    "setting of its own, so an older file keeps them, and the launcher's Enhancements page shows the anti-aliasing list alone",
)
require(
    "    set_display_samples(settings.multisampling, settings.sample_shading);\n" in menu
    and '"disruptor.sample_shading"' not in menu + enhancements + experimental
    and "mark_sample_shading" not in menu + enhancements + experimental,
    "supersampling is the anti-aliasing list's shading: no row of its own, and every start applies it",
)
require(
    '    const Option& antialiasing = *find_option("disruptor.multisampling");\n'
    "    running.multisampling = display_samples();\n"
    "    running.sample_shading = display_sample_shading();\n"
    "    int level = antialiasing.get(running);\n"
    '    const bool sampling_applies = applies("disruptor.multisampling");\n'
    "    if (!sampling_applies) ImGui::BeginDisabled();\n"
    "    ImGui::SetNextItemWidth(260.0f);\n"
    '    if (option_list("disruptor.multisampling", &level)) {\n'
    "        antialiasing.set(running, level);\n"
    "        set_display_samples(running.multisampling, running.sample_shading);\n"
    "        mark_antialiasing(level);\n"
    "    }\n"
    "    if (!sampling_applies) ImGui::EndDisabled();\n"
    in enhancements
    and "multisampling" not in experimental
    and "downscale_averaging" not in enhancements + experimental
    and "edge_smoothing" not in enhancements + experimental
    and "    set_display_samples(settings.multisampling, settings.sample_shading);\n" in menu
    and "    gl_renderer_set_downscale_averaging(0);\n    gl_renderer_set_edge_smoothing(0);\n" in menu
    and "gl_renderer_set_downscale_averaging(settings" not in menu
    and "gl_renderer_set_edge_smoothing(settings" not in menu
    and '    if (changed("disruptor.multisampling")) {\n'
    "        set_display_samples(pending.multisampling, pending.sample_shading);\n    }\n"
    in menu
    and 'changed("disruptor.downscale_averaging")' not in menu
    and 'changed("disruptor.edge_smoothing")' not in menu
    and 'void mark_antialiasing(int level) { mark("disruptor.multisampling", level); }\n' in menu
    and "void gl_renderer_set_downscale_averaging(int enabled) { GL_RT_SYNC(__func__); s_aa_average = enabled != 0; }\n"
    in renderer
    and "void gl_renderer_set_edge_smoothing(int enabled) { GL_RT_SYNC(__func__); s_aa_edges = enabled != 0; }\n"
    in renderer,
    "the Enhancements tab switches anti-aliasing at once and stages it for saving through the shared table's own reading of "
    "the samples and their shading, a start with it saved applies it, and every start keeps the two withdrawn filters off "
    "whatever an older file says",
)


def members(text: str, opening: str) -> set[str]:
    """Every data member of the record that `opening` begins: the word before each `=` or `;` of its body, comments dropped."""
    body = text[text.index(opening) + len(opening) :]
    closing = re.search(r"^\s*};", body, re.MULTILINE)
    assert closing is not None, f"Missing closing brace for {opening}"
    body = re.sub(r"//[^\n]*", "", body[: closing.start()])
    return set(re.findall(r"(\w+)\s*(?:=[^;]*)?;", body))


own_members = members(fields, "struct GameUserSettings {")
framework_members = members(read("psxrecomp/recompiler/src/config_loader.h"), "struct UserSettings {")
require(
    len(own_members) >= 50
    and {
        "has_edge_smoothing",
        "edge_smoothing",
        "has_multisampling",
        "multisampling",
        "downscale_averaging",
        "sample_shading",
    }
    <= own_members
    and len(framework_members) > 80
    and "parse_error" in framework_members
    and not framework_members.intersection(own_members)
    and "struct UserSettings : GameUserSettings {\n#else\nstruct UserSettings {\n"
    in read("psxrecomp/recompiler/src/config_loader.h"),
    "the framework's settings record derives from the game's: "
    "a game member of a name the framework declares would be hidden by it, read and written as the framework's",
)
require("    disruptor_contract(antialiasing)\n" in cmake, "this contract must remain registered")

require(
    renderer.count("noperspective centroid out vec2 v_uv; noperspective centroid out vec3 v_uvq;") == 1
    and renderer.count("noperspective centroid in vec2 v_uv; noperspective centroid in vec3 v_uvq;") == 1
    and '"centroid out vec2 v_uvw;' in renderer
    and '"centroid in vec2 v_uvw;\\n"' in renderer,
    "with multisampling and no sample shading a pixel is shaded once: its texture place is taken inside the polygon, "
    "not at a pixel centre outside it, which read the texel past a sprite's edge and drew a line along it",
)
hr_end = renderer[renderer.index("static void hr_end(void) {") :]
hr_end = hr_end[: hr_end.index("\n}\n")]
present = renderer[renderer.index("void gl_renderer_present(const uint32_t *pixels") :]
blank = renderer[renderer.index("void gl_renderer_present_blank(void) {") :]
require(
    "BindFramebuffer" not in hr_end
    and present.index("    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);\n")
    < present.index("glClear(GL_COLOR_BUFFER_BIT)")
    and blank.index("    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);\n") < blank.index("glClear(GL_COLOR_BUFFER_BIT)"),
    "a pass leaves its frame buffer bound, as binding the window after every batch cost 40 us a batch, and the two "
    "presents that draw into the window without a bind of their own bind it first",
)
print("Disruptor anti-aliasing source contract: PASS")
