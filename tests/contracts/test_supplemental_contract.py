#!/usr/bin/env python3
"""Source contract for polygons only the widened portal walk admits: how the renderer keeps them to what nothing drew."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def between(source: str, opening: str, closing: str) -> str:
    start = source.index(opening)
    return source[start : source.index(closing, start)]


gpu = read("psxrecomp/runtime/src/gpu.c")
renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
presenter = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")
module = read("src/game/render/far_rendering.cpp")

require(
    "    if (s_precise_grown) gr_set_world_triangle(2);  /* the game's grown second copy */\n"
    "    else {\n"
    "        int supplemental_kind = s_piece_outside >= 0 ? s_piece_outside : gp0_supplemental();\n"
    in gpu
    and "        if (supplemental_kind) gr_set_world_triangle(supplemental_kind + 2);" in gpu
    and "    const uint32_t key = psx_mod_gpu_dma_resolve_address(gp0_cmd_source_addr - 4u);\n"
    "    return key ? psx_supplemental_find_again(&supplemental, &supplemental_last, key) : NULL;\n"
    in gpu
    and "static int gp0_supplemental(void) { return psx_supplemental_whole_kind(gp0_supplemental_range()); }" in gpu
    and gpu.count("    psx_supplemental_reset(&supplemental);\n") == 2
    and "    s_took_supplemental = !exact || s_next_world < 3 ? 0 : s_next_world - 2;\n" in renderer,
    "an exact polygon from a packet of the admitted table is flagged for the renderer, a grown copy stays a copy, and a "
    "reset or a loaded state forgets the table",
)

require(
    "        const int supp = psx_supplemental_draw_kind(s_took_supplemental, s_zbuffer_oracle, near_face, world);\n"
    in renderer
    and "        if (s_tb_n > 0 && (deferred ? s_tb_supp != 0 : supp != s_tb_supp)) flush_tex_batch();\n" in renderer
    and "            s_tb_supp = deferred ? 0 : supp;\n" in renderer,
    "such a polygon and its kind are a key of its batch, so a batch holds one kind alone",
)
deferred = between(renderer, "static void flush_tex_batch(void) {", "\n}\n")
require(
    "        const int deferred = supp != 0 && mirror_depth();" in renderer
    and deferred.index("    flush_tex_batch_now();\n    if (s_tp_n == 0) return;\n")
    < deferred.index("    for (int kind = 2; kind >= 1 + s_zbuffer_oracle; --kind) {")
    < deferred.index("            memcpy(&s_tb[n * TEXV], &s_tp[at * TEXV], 3 * TEXV * sizeof(float));\n")
    < deferred.index(
        "        s_tb_supp = kind;\n        s_tb_held_back = 1;\n        flush_tex_batch_now();\n        s_tb_held_back = 0;\n"
    )
    and "    if (!s_tb_held_back && !queued) {\n        gz_begin(GZ_CANON);\n        tex_batch_draw_passes(nverts, semi,NULL);"
    in renderer
    and "    glDepthFunc(held_back ? GL_LESS : GL_LEQUAL);\n" in renderer
    and "    p_glUniform1f(s_tex_uPull, held_back ? 0.0f : s_world_margin);\n    if (held_back) glDepthFunc(GL_EQUAL);\n"
    in renderer
    and "        glDepthFunc(c->supp?GL_LESS:GL_LEQUAL); glDepthMask(GL_TRUE);\n" in presenter
    and "        if (c->supp) glDepthFunc(GL_EQUAL);\n" in presenter
    and "    s_won_stencil = held_back;\n    tex_batch_draw_passes(nverts, semi,indexed);\n    s_won_stencil = 0;\n"
    in renderer
    and "glStencilMask(HELD_BACK_WON_STENCIL | SUPPLEMENTAL_DEPTH_STENCIL);" in renderer
    and "    const GLint within = s_supp_stencil ? SUPPLEMENTAL_STENCIL | (s_won_stencil ? HELD_BACK_WON_STENCIL : 0) : 0;\n"
    in renderer
    and "    const GLint within=s_temp_supp|(s_temp_won ? HELD_BACK_WON_STENCIL : 0);\n" in presenter
    and "glStencilMask(HELD_BACK_WON_STENCIL|SUPPLEMENTAL_DEPTH_STENCIL);" in presenter
    and "        if (c->supp) { glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(1.0f,1.0f); s_temp_won=s_temp_supp; }\n"
    in presenter
    and "        if (deferred) vp = &s_tp[s_tp_n * TEXV];\n" in renderer
    and "                vp[0] = whole[0];\n                vp[1] = whole[1];\n"
    "                if (near_face) {\n"
    "                    memcpy(&vp[20], s_near[i], sizeof(s_near[i]));\n"
    "                } else {\n                    vp[20] = px[i];\n                    vp[21] = py[i];\n                }\n"
    in renderer
    and "    const int by_depth=(s_world_depth || c->supp) && c->world && " in presenter,
    "a face of a supplemental kind waits for its batch's end and is drawn there, pieces past their span first, strictly nearer than the batch in the mirror and the in-between pictures, its canonical part left in order as one point in the mirror",
)

mark = between(renderer, "static void supplemental_mark(int nverts, int semi, int set, int kind) {", "\n}\n")
require(
    "    s_fill_pass = set && kind == 2 ? PAST_SPAN_COPY_PASS : SUPPLEMENTAL_MARK_PASS;\n" in mark
    and "    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);\n" in mark
    and "    glStencilMask(SUPPLEMENTAL_STENCIL | (set ? 0 : HELD_BACK_WON_STENCIL));\n" in mark
    and "    glStencilFunc(GL_ALWAYS, set ? SUPPLEMENTAL_STENCIL : 0, SUPPLEMENTAL_STENCIL);\n" in mark
    and "    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);\n" in mark
    and "    glDepthMask(GL_FALSE);\n" in mark
    and "    glDepthFunc(set ? GL_LESS : GL_ALWAYS);\n" in mark
    and "#define SUPPLEMENTAL_STENCIL 0x04\n#define HELD_BACK_WON_STENCIL 0x08  /* a held-back face's prepass won the sample */\n#define SUPPLEMENTAL_DEPTH_STENCIL 0x10\n#define SUPPLEMENTAL_MARK_PASS -2.0f\n"
    in renderer
    and "(u_visual_options.w > 0.0 || u_visual_options.w < -1.5) ? 0.9999995" in renderer
    and "((u_visual_options.w > 0.0 || u_visual_options.w < -1.5) ? 0.9999995" in presenter,
    "for a face only the widened walk admits the mark sets stencil bit 2 where the batch's polygons pass a depth test at the "
    "grown copy's depth, which only the cleared depth lets through, in both shaders, and taking it back sets the bit to 0 "
    "wherever they lie; a piece past its span marks more, see below",
)

flush = between(renderer, "static void flush_tex_batch_now(void) {", "\n}\n")
require(
    "    const int supp = mirror_depth() ? s_tb_supp : 0;\n" in flush
    and flush.index("        s_draw_supp = supp;\n")
    < flush.index(
        "        temporal_draw(s_tb, s_tb_identity, s_tb_fog_origins, s_tb_world_anchors, nverts, 1, GL_TRIANGLES, semi, s_tb_mask,"
    )
    < flush.index("        if (supp) supplemental_mark(nverts, semi, 1, supp);\n        s_supp_stencil = supp;\n")
    < flush.index(
        "            if (mirror_depth() && s_crack_fill > 0.0f) tex_batch_outline(vertices, nverts, semi,indexed);"
    )
    < flush.index("        s_supp_stencil = 0;\n        if (supp) supplemental_mark(nverts, semi, 0, supp);\n")
    and flush.index("        gz_end(GZ_MIRROR_DEPTH);\n") < flush.index("        s_supp_stencil = 0;\n"),
    "the batch is recorded as such for the in-between frames, then marked before its outline, copies, colours and depth, "
    "and the mark is taken back after them",
)

require(
    "    const GLint within = s_supp_stencil ? SUPPLEMENTAL_STENCIL | (s_won_stencil ? HELD_BACK_WON_STENCIL : 0) : 0;\n"
    in renderer
    and "        glStencilFunc(GL_EQUAL, within, (s_mask_check ? 0x01 : 0) | within);\n" in renderer
    and "        glStencilFunc(GL_EQUAL, within, 0x01 | within);\n" in renderer
    and "        glStencilFunc(within ? GL_EQUAL : GL_ALWAYS, (write_val ? 1 : 0) | within, within ? within : 0x01);\n"
    in renderer
    and "        if (!s_mask_check && !s_tb_mask && s_fill_pass <= 0.0f && !s_supp_stencil) glDisable(GL_STENCIL_TEST);\n"
    in renderer
    and "        if (s_tb_mask || s_supp_stencil) draw_mask_stencil(s_tb_mask, !s_tb_mask); else glDisable(GL_STENCIL_TEST);\n"
    in renderer
    and renderer.count("\n    depth_stencil_within();\n") == 1
    and flush.count("            depth_stencil_within();\n") == 1
    and "    glStencilFunc(GL_EQUAL, SUPPLEMENTAL_STENCIL, SUPPLEMENTAL_STENCIL);\n" in renderer,
    "while the mark stands every colour and depth draw of the batch passes only where it is set, the mask bit kept as before",
)

submit = presenter[presenter.rindex("static void temporal_submit_faces(") :]
submit = submit[: submit.index("\n}\n") + 1]
bounds = between(presenter, "static void temporal_extend_supplemental_bounds(", "\n}\n")
require(
    bounds.index("camera_draw_vertex(indexed,vertices,i,TEXV)")
    < bounds.index("if (projected && !full)")
    < bounds.index("psx_camera_rect_bound(lens,s->width*0.5,s_temp_view_horizon,fx,fy,&rect)")
    < bounds.index("if (full) {")
    < bounds.index("if (clipped_left < bounds->left)")
    and "!(flags > 1.5f && flags <= 3.5f)" in bounds
    and "left=0.0f; right=(float)s->width;" in bounds
    and "top=(float)y; bottom=(float)(y+height);" in bounds,
    "bound the actual split geometry at the interpolated horizon and retain the full scissor on unsafe projections",
)
marking = between(submit, "    if (supp) {", "    if(depth_first){")
require(
    [line.strip() for line in marking.splitlines() if line.strip().endswith(";")]
    == [
        "const int nearest=(c->filter&15)==3 && s->sky_known && s->sky.rows==0;",
        "const int coverage_filter=nearest ? 0 : c->filter&~16;",
        "const GLuint depth=temporal_compact_depth() ? temporal_bind_depth_program(s,c,0,NULL) : 0;",
        "TemporalUniforms *mark=depth ? temporal_depth_locations(depth) : u;",
        "if (coverage_filter!=c->filter) p_glUniform1i(mark->filter,coverage_filter);",
        "temporal_supp_mark(s,c,mark,first,count,depth_after,write_after,indexed);",
        "if (depth) p_glUseProgram(s_temp_tex_prog);",
        "else if (coverage_filter!=c->filter) p_glUniform1i(u->filter,c->filter);",
    ]
    and "int mode = v_material_animation.x==12. ? 1 : g_filter & 15;" in renderer
    and "else if ((g_filter & 16) != 0) rgb = lod_sample(sample_uv, stp, rgb);" in renderer,
    "stencil marks retain bilinear coverage and restore the full filter for colour",
)
presenter_mark = between(presenter, "static void temporal_supp_mark(", "\n}\n")
clear_tags = between(presenter, "static void temporal_clear_supp_tags(", "\n}\n")
require(
    "    c->supp=textured ? s_draw_supp : 0;\n" in presenter
    and "const GLuint compare=within ? TEMP_SUPP_MASK|(s_temp_won ? HELD_BACK_WON_STENCIL : 0) : 0;" in presenter
    and "GL_EQUAL,within,(check?1:0)|compare" in presenter
    and "check ? 1|compare : within ? compare : 1" in presenter
    and "glStencilMask(TEMP_SUPP_MASK|HELD_BACK_WON_STENCIL);" in presenter_mark
    and "glStencilFunc(GL_ALWAYS,s_temp_supp,TEMP_SUPP_MASK);" in presenter_mark
    and "c->supp==2 ? PAST_SPAN_COPY_PASS : SUPPLEMENTAL_MARK_PASS" in presenter_mark
    and "glDepthFunc(GL_LESS); glDepthMask(GL_FALSE);" in presenter_mark
    and "glDepthFunc(depth_after); glDepthMask(write_after);" in presenter_mark
    and "    p_glUniform4f(u->options,0,0,s->tint,s_temp_underlaying ? -1.0f : 0.0f);\n" in presenter_mark
    and submit.index("temporal_supp_mark(s,c,mark,first,count,depth_after,write_after,indexed);")
    < submit.index("    if (fill && s_crack_fill>0.0f) {")
    < submit.index("glStencilFunc(GL_EQUAL,s_temp_supp|HELD_BACK_WON_STENCIL|")
    < submit.index("s_temp_supp=0;")
    < submit.index("if(s_temp_supp_serial==TEMP_SUPP_LAST)temporal_clear_supp_tags();")
    and presenter_mark.count("camera_draw_arrays(indexed,GL_TRIANGLES,first,count);") == 2
    and "glStencilFunc(GL_EQUAL,s_temp_supp,TEMP_SUPP_MASK);" in submit,
    "the mark replaces the previous winner and the colour and depth tests compare the complete batch tag",
)
require(
    "TEMP_SUPP_MASK=SUPPLEMENTAL_STENCIL|0xe0, TEMP_SUPP_LAST=15" in presenter
    and "s_temp_supp=((serial>>1)<<5)|((serial&1)*SUPPLEMENTAL_STENCIL);" in presenter_mark
    and clear_tags.index("temporal_scissor(0,0,s->width*s->scale,s->height*s->scale);")
    < clear_tags.index("glStencilMask(TEMP_SUPP_MASK|HELD_BACK_WON_STENCIL);")
    < clear_tags.index("clear_transient_stencil();")
    < clear_tags.index("s_temp_supp_serial=0;")
    and presenter.index("temporal_underlay(alpha,1);")
    < presenter.index("temporal_clear_supp_tags();", presenter.index("temporal_underlay(alpha,1);"))
    < presenter.index("gz_end(GZ_BETWEEN_DRAW);"),
    "transient tags clear across the active redraw before reuse and before resolve without touching persistent bits",
)

require(
    "    const int supp=s_temp_marked && c->mode==GL_TRIANGLES && (s_temp_scene_depth || s_temp_underlaying) ? c->supp : 0;\n"
    in submit
    and "const GLenum depth_after=s_temp_underlaying ? temporal_prior_depth(!s_temp_scene_depth) : GL_ALWAYS;" in submit
    and "    const GLboolean write_after=!s_temp_underlaying || (s_temp_scene_depth && !s_world_depth);\n" in submit
    and "glDepthFunc(temporal_prior_depth(covered));\n    glDepthMask(covered ? GL_FALSE : GL_TRUE);" in presenter
    and "    s_temp_scene_depth=!covered; s_temp_underlaying=1;\n" in presenter
    and "    if (s_world_depth && !covered) glDepthMask(GL_FALSE);" in presenter,
    "a face of the frame before that the in-between frame carries under or over the scene keeps to the mark too, so it "
    "never covers the sky drawn before it, and the carrying pass gets its own depth rule back after the mark",
)

require(
    "    if (g_face_rule.whole || disruptor::portal_reach::beside_span(screen, g_face_rule.left, g_face_rule.right)) {\n"
    "        g_admitted_from = packet;\n        g_admitted_band = disruptor::portal_reach::kWholeFace;\n"
    in module
    and "        keep_marked_faces_on_screen(cpu);\n        note_face(cpu);\n" in module
    and "    note_room(cpu);\n" in module
    and "    gpu_supplemental_frame();\n" in module,
    "the game's module tells the renderer the packets of faces its own walk would drop, after the marked-corner rule",
)

pieces = between(
    gpu,
    "static int band_pieces(const int32_t *vx, const int32_t *fx, int exact, int a, int b, int c, PsxCoveragePiece pieces[PSX_COVERAGE_PIECES]) {",
    "\n}\n",
)
prepass = between(gpu, "static void coverage_prepass(uint32_t start_addr) {", "\n}\n")
require(
    "    const PsxSupplementalRange *range = gte_geometry_correction_enabled() && gr_has_column_band() ? gp0_supplemental_range() : NULL;\n"
    "    if (!range || range->left > range->right) return 0;\n"
    in pieces
    and "int gr_has_column_band(void) { return g_b->set_column_band != NULL; }\n"
    in read("psxrecomp/runtime/src/gpu_render.c")
    and "    const int count = psx_coverage_span_pieces(left, right, pieces);" in pieces
    and "left > -PSX_SUPPLEMENTAL_FAR && left < (int32_t)draw_area_left" in pieces
    and "right < PSX_SUPPLEMENTAL_FAR && right > (int32_t)draw_area_right + 1" in pieces
    and "psx_near_spans_both(s_near_place[a], s_near_place[b], s_near_place[c], visible_left, visible_right)" in pieces
    and "    const int kind = psx_supplemental_span_kind(s_near_face, s_projected_near, two_edges);" in pieces
    and "        if (pieces[piece].outside) pieces[piece].outside = kind;" in pieces
    and "void gpu_ws_prepass_linked_list(uint32_t start_addr) {\n    coverage_list = start_addr;\n" in gpu
    and "    coverage_list_unread = 1;\n    if (coverage_dump_folder()) coverage_read_list();\n" in gpu
    and prepass.endswith("    coverage_current = 1;")
    and "const int sky = offset == 0 && (psx_sky_fog_opening_top(&sky_fog, addr) != INT32_MAX ||" in prepass
    and "range && range->left > range->right ? PSX_COVER_REACH : PSX_COVER_WORLD" in prepass
    and prepass.count("!(op & 0x02u)") == 2
    and "    for (int kind = 2; kind >= 1 + s_zbuffer_oracle; --kind) {" in renderer
    and "    if (s_zbuffer_oracle && c->supp==1) return;  /* the z-buffer view shows the game's own faces alone */\n"
    in presenter
    and gpu.count("band_pieces(vx, ") == 6
    and "reach_face_hidden" not in gpu
    and "psx_coverage_sky_keys_has(&coverage_sky_drawn, addr)" in prepass
    and "    psx_coverage_sky_keys_add(&coverage_sky_drawn, key);\n" in gpu
    and gpu.count("psx_coverage_sky_keys_reset(&coverage_sky_drawn);\n") == 3
    and gpu.count(
        "    coverage_new_buffer = 1;\n    coverage_current = 0;\n    coverage_list_unread = 0;\n    psx_coverage_sky_keys_reset(&coverage_sky_drawn);\n    psx_sky_fog_reset(&sky_fog);\n"
    )
    == 2
    and "    if (draw_offset_x != was_x || draw_offset_y != was_y) coverage_end_buffer();\n" in gpu
    and "sky_cover" not in gpu
    and "+runtime/include/gpu_coverage.h\n" in read("framework/FILES.txt")
    and "disruptor_unit_test(disruptor_gpu_coverage tests/unit/gpu_coverage_test.cpp RUNTIME_HEADERS)\n"
    in read("CMakeLists.txt")
    and "GR_COLUMN_BOTH : GR_COLUMN_MIRROR_ONLY) : GR_COLUMN_NEAR_ONLY;" in gpu
    and "const int low = count ? pieces[piece].low : -PSX_SUPPLEMENTAL_FAR;" in gpu
    and "const int high = count ? pieces[piece].high : PSX_SUPPLEMENTAL_FAR;" in gpu
    and gpu.count("        for (int piece = 0; piece < (pieces > 1 ? pieces : 1); ++piece) {\n") == 4
    and gpu.count("    for (int piece = 0; piece < (pieces > 1 ? pieces : 1); ++piece) {\n") == 6
    and gpu.count("band_piece(band, pieces, piece, ") == 6
    and gpu.count("s_piece_outside = -1;\n") == 6
    and "    const int banded = s_next_band, canonical = !banded || s_next_band_target == GR_COLUMN_BOTH;\n"
    "    const int near_only = banded && s_next_band_target == GR_COLUMN_NEAR_ONLY;\n"
    "    s_next_band = 0;\n"
    in renderer
    and "            vp[0] = (float)xs[canonical ? i : 0];  /* a later piece adds nothing to the game's picture */\n"
    in renderer
    and "    case RTH_COLUMN_BAND: glb_set_column_band(v[0], v[1], v[2]); break;\n"
    in read("psxrecomp/runtime/src/gpu_gl_render_thread.c.inc")
    and "    } else if (g_face_rule.inner) {\n" in module
    and "        g_admitted_band = g_face_rule.band;\n" in module
    and "disruptor::portal_reach::source_span(span, gpu_geometry_camera_visibility_factor())" in module
    and "            gpu_supplemental_band(g_admitted_from, end, g_admitted_band.left, g_admitted_band.right);\n"
    in module,
    "room spans split the displayed face independently of sky coverage, with only the first piece drawing the canonical picture",
)
require(
    "#define PAST_SPAN_MARK_PASS -3.0f" in renderer
    and "    if (set && kind == 2) {\n        s_fill_pass = PAST_SPAN_MARK_PASS;\n" in renderer
    and "        glDepthFunc(GL_GREATER);\n        glDrawArrays(GL_TRIANGLES, 0, nverts);\n    }\n" in renderer
    and renderer.count("supplemental_mark(nverts, semi, ") == 2
    and "    const int supp = mirror_depth() ? s_tb_supp : 0;\n" in renderer
    and renderer.count(
        "u_visual_options.w < -3.5 ? 0.99999925 : u_visual_options.w < -2.5 || u_visual_options.w >= 1.0 ? 0.99999 : "
    )
    == 1
    and presenter.count(
        "u_visual_options.w < -3.5 ? 0.99999925 : u_visual_options.w < -2.5 || u_visual_options.w >= 1.0 ? 0.99999 : "
    )
    == 1
    and "    s_fill_pass = set && kind == 2 ? PAST_SPAN_COPY_PASS : SUPPLEMENTAL_MARK_PASS;\n" in renderer
    and "    p_glUniform4f(u->options,0,0,s->tint,c->supp==2 ? PAST_SPAN_COPY_PASS : SUPPLEMENTAL_MARK_PASS);\n"
    in presenter
    and "    c->supp=textured ? s_draw_supp : 0;\n" in presenter
    and "    if (c->supp==2) { p_glUniform4f(u->options,0,0,s->tint,PAST_SPAN_MARK_PASS); glDepthFunc(GL_GREATER);"
    in presenter,
    "regular span pieces use the kind-2 depth rule while near faces and triangles extending beyond both opening edges use kind 1",
)

print("Disruptor supplemental polygons source contract: PASS")
