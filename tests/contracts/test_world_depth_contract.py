#!/usr/bin/env python3
"""Source contract for the depth-sorted world: its rule's header, the renderer's two passes and the setting."""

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
overlay = read("framework/FILES.txt")
header = read("psxrecomp/runtime/include/gpu_world_depth.h")
renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
presenter = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")
coverage = read("psxrecomp/runtime/include/gpu_depth_coverage.h")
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

proof = between(renderer, "static int opaque_depth_triangle(", "static void smooth_fade_uniforms(")
batch = between(renderer, "static void flush_tex_batch_now(void) {", "static void flush_tex_batch(void) {")
require(
    "+runtime/include/gpu_depth_coverage.h" in overlay
    and "s_scale<4" in proof
    and "(atomic_load(&s_depth_coverage_pending) & COVERAGE_RAW_UPLOAD)" in proof
    and "p[19] != 3.0f" in proof
    and "p[24] != 0.0f || p[25] != 0.0f || p[26] != 0.0f" in proof
    and "return psx_depth_coverage_test(&s_depth_coverage,&key);" in proof
    and "entry->checked_at==coverage->revision" in coverage
    and batch.index("if (!(capture_uploads ? native_batch_transfer_ready() : wide_transfer_ready())) goto finish;")
    < batch.index("mark_opaque_depth(s_tb,nverts,semi);")
    and "return !(atomic_load(&s_depth_coverage_pending) & COVERAGE_RAW_UPLOAD) || wide_transfer_ready();" in renderer,
    "only a regular world triangle with validated raw texel and palette proof can carry the depth hint",
)
require(
    "atomic_fetch_or(&s_depth_coverage_pending, COVERAGE_RAW_UPLOAD);" in renderer
    and "if (!clean && (pending & COVERAGE_RAW_UPLOAD)) psx_depth_coverage_reset(&s_depth_coverage);" in renderer
    and "if (!clean && (pending & COVERAGE_TEXTURE_COPY)) temporal_coverage_failed();" in renderer
    and "SDL_GL_GetCurrentContext()!=s_ctx" in renderer
    and "psx_depth_coverage_invalidate(&s_depth_coverage, x, y, w, h);" in renderer
    and "if (u_opaque_depth != 0 && v_ground.x == -65536.0 && v_ground.z == 0.0)" in renderer
    and "p_glUniform1i(u->opaque_depth, !clear && s_tb_opaque_any);" in renderer
    and "c->coverage_revision = textured && c->world ? s_draw_coverage_revision : 0;" in presenter
    and "c->coverage_revision==fade_revision && (gap_fade || fade_revision==atomic_load(&s_depth_coverage_fade_revision))"
    in presenter
    and "temporal_bind_depth_program(s,c,0,NULL)" in presenter
    and "temporal_bind_depth_program(s,c,!c->supp,NULL)" in presenter,
    "depth-only bypass uses checked raw data and matching retained fade state, never native clearing",
)
early_depth = between(presenter, "static int temporal_seed_depth(", "\n}")
early_clear = between(presenter, "static void temporal_clear_supplemental_depth(", "\n}")
require(
    "!s_temp_camera_active || !s_temp_marked || !s_temp_solid_prog || !s_world_depth" in early_depth
    and "!(s_ssao || (s_sprite_hold && s_geometry_correction))" in early_depth
    and "s_temp_samples>=2 || s_temp_damage_clip.set || last_mask_test>=0" in early_depth
    and "(s_edge_sky && edge_dissolving())" in early_depth
    and "s_temp_camera_known[i]!=2 || !temporal_index_eligible(c,first_world)" in early_depth
    and "c->first_tri<=first_world || c->mask || (c->semi>=0 && c->semi!=4)" in early_depth
    and early_depth.index("c->coverage_revision!=revision")
    < early_depth.index("if (!draw->solid_count || bottom<=top) continue;")
    < early_depth.index("if (temporal_expired(expires)) break;")
    < early_depth.index("temporal_scissor(0,top*s->scale,s->width*s->scale,(bottom-top)*s->scale);")
    < early_depth.index("camera_draw_elements(draw->buffer,GL_TRIANGLES,draw->depth_index,draw->solid_count);")
    < early_depth.index("glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);")
    < early_depth.index("temporal_scissor(0,0,s->width*s->scale,s->height*s->scale);")
    and presenter.index("temporal_validate_scene_upload(s,index_bytes);")
    < presenter.index("!reuse && !use_msaa && temporal_seed_depth(s,first_world,last_mask_test,expires)")
    < presenter.index("if (packing_underlay) temporal_underlay_join();")
    < presenter.index("s_temp_stream_active=s_temp_camera_active=s_temp_early_depth=0;")
    < presenter.index("return temporal_incomplete(1);", presenter.index("s_temp_early_depth=!reuse"))
    < presenter.index("night_draw(&s_night_between,")
    < presenter.index("temporal_underlay(alpha,0);"),
    "only uploaded, solid world indices with current coverage can hide the sky and previous scene",
)
require(
    "temporal_clear_supplemental_depth(s,c,count,sy,sh,indexed,partition ? depth_program : 0);" in presenter
    and "draw_partitioned_depth(indexed,depth_program);" in presenter
    and "temporal_depth_uniforms(temporal_depth_locations(program),s,c,allow_coverage,gap_fade);" in presenter
    and "draw_partitioned_depth(indexed, depth_program);" in renderer
    and early_clear.index("begin_supplemental_clear(c->check);")
    < early_clear.index("if (!temporal_solid_depth(s,indexed,count,depth_program))")
    < early_clear.index("camera_draw_arrays(indexed,(GLenum)c->mode,0,count);")
    < early_clear.index("end_supplemental_clear();"),
    "partitioned depth clearing keeps the material fallback within the same stencil and depth range",
)

require(
    overlay.count("+runtime/include/gpu_world_depth.h\n") == 1
    and '#include "gpu_world_depth.h"\n' in renderer
    and "    disruptor_unit_test(disruptor_gpu_world_depth tests/unit/gpu_world_depth_test.cpp RUNTIME_HEADERS)\n"
    in cmake
    and "    disruptor_contract(world_depth)\n" in cmake,
    "the rule's header is applied to the framework and its test and this contract are registered",
)

require(
    "    const float stored = 1.0f - 32.0f * (1.0f + pull) / depth;\n" in header
    and "max(1.0 - 32.0*(1.0 + u_pull)/(abs(a_camz*view_den)*(1.0 + max(u_visual_options.w, 0.0))), -1.0)" in renderer
    and "    return depth>16.0f ? 1.0f-32.0f/depth : TEMP_ORDER_NEAR;\n" in presenter,
    "the header, the mirror's shader and the presenter store one depth for one corner",
)

require(
    "        const float near_w[3] = {s_near[0][2], s_near[1][2], s_near[2][2]};\n        int world = psx_world_depth_triangle_class(s_world_depth || s_zbuffer_oracle, visual_flags, near_face, near_w, turned_z, s_world_margin);\n"
    in renderer
    and "            world = psx_world_depth_class(s_world_depth || s_zbuffer_oracle, visual_flags, piece_z, s_world_margin);\n"
    "        }\n"
    "        const int supp = psx_supplemental_draw_kind(s_took_supplemental, s_zbuffer_oracle, near_face, world);\n"
    "        const int deferred = supp != 0 && mirror_depth();  /* kept in order each change of kind ended a batch: 300-640 batches a frame against 7-54 */\n"
    "        if (s_tb_n > 0 && !deferred && world != s_tb_world) flush_tex_batch();\n"
    in renderer
    and "            s_tb_world = world;\n" in renderer
    and "static float s_world_margin = 0.003f;\n" in renderer
    and "static int   s_world_depth = 0;\n" in renderer,
    "a triangle's class comes from the header, is a key of the batch, and the setting starts off with a margin of 0.3 percent",
)

prepass = between(
    renderer,
    "static void tex_batch_depth_prepass(const float *vertices,int nverts,int semi,const CameraIndexDraw *indexed) {",
    "\n}\n",
)
by_depth = between(
    renderer,
    "static void tex_batch_by_depth(const float *vertices, int nverts, int semi,const CameraIndexDraw *indexed,int depth_ready) {",
    "\n}\n",
)
require(
    prepass
    == """static void tex_batch_depth_prepass(const float *vertices,int nverts,int semi,const CameraIndexDraw *indexed) {
    const int held_back = s_tb_held_back;  /* drawn after the batch it came in: a tie, or a hair behind, stays the batch's */
    if (held_back) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.0f, 1.0f);
    }
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDisable(GL_BLEND);
    depth_stencil_within();
    if (held_back && s_supp_stencil) {
        const int surface = wide_surface_of(g_wide_cur);
        if (s_supp_stencil == 1 && surface >= 0)
            s_wide_supplemental_rows[surface] |= wide_depth_rows(s_area_y1, s_area_y2 - s_area_y1 + 1);
        glStencilMask(HELD_BACK_WON_STENCIL | SUPPLEMENTAL_DEPTH_STENCIL);
        glStencilFunc(GL_EQUAL, SUPPLEMENTAL_STENCIL | HELD_BACK_WON_STENCIL |
                                   (s_supp_stencil == 1 ? SUPPLEMENTAL_DEPTH_STENCIL : 0), SUPPLEMENTAL_STENCIL);
        glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    }
    glDepthFunc(held_back ? GL_LESS : GL_LEQUAL);
    glDepthMask(GL_TRUE);
    p_glUniform1i(s_uSemimode, semi < 0 ? 0 : semi);
    p_glUniform1i(s_uSemipass, semi < 0 ? 3 : 4);
    if (s_zbuffer_oracle || !native_depth_draw(nverts, semi, wide_dx(), 0,indexed))
        draw_world_depth(vertices, nverts, !held_back, 0,indexed);"""
    and by_depth
    == """static void tex_batch_by_depth(const float *vertices, int nverts, int semi,const CameraIndexDraw *indexed,int depth_ready) {
    const int held_back=s_tb_held_back;
    if(!depth_ready)tex_batch_depth_prepass(vertices,nverts,semi,indexed);
    else glDepthFunc(GL_LEQUAL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_FALSE);
    p_glUniform1f(s_tex_uPull, held_back ? 0.0f : s_world_margin);
    if (held_back) glDepthFunc(GL_EQUAL);
    s_won_stencil = held_back;
    tex_batch_draw_passes(nverts, semi,indexed);
    s_won_stencil = 0;
    p_glUniform1f(s_tex_uPull, 0.0f);
    glDepthFunc(GL_ALWAYS);
    if (held_back) glDisable(GL_POLYGON_OFFSET_FILL);""",
    "the batch writes its true depth exactly once, then draws pulled colours without writing depth and restores the test",
)

require(
    "            if (world && mirror_depth()) tex_batch_by_depth(vertices, nverts, semi,indexed,depth_first);\n"
    "            else tex_batch_draw_passes(nverts, semi,indexed);\n"
    in renderer
    and "static int mirror_depth(void) {\n    return s_geometry_correction && (s_ssao || s_grown_under || s_crack_fill > 0.0f || s_world_depth || s_sprite_hold || s_zbuffer_oracle);\n}\n"
    in renderer
    and '    s_tex_uPull = p_glGetUniformLocation(s_tex_prog, "u_pull");\n' in renderer,
    "only a batch of the class is drawn by depth, the setting alone keeps the mirror's depth, and the shader's pull is found",
)

require(
    """void gl_renderer_set_world_depth(int enabled) {
    GL_RT_SYNC(__func__);
    if (s_raster_ok) { flush_flat_batch(); flush_tex_batch(); }
    if ((enabled != 0) != s_world_depth) interp_reset_history();
    if (enabled && !mirror_depth()) memset(s_wide_depth_shown, 0xFF, sizeof s_wide_depth_shown);
    s_world_depth = enabled != 0;
#ifdef PSX_HAVE_VULKAN
    if(gr_backend()==GR_BACKEND_VULKAN)vk_renderer_set_world_depth(enabled);
#endif
}
int gl_renderer_world_depth(void) { return s_world_depth; }
"""
    in renderer
    and '            if (getenv("PSX_GL_WORLD_DEPTH")) s_world_depth = atoi(getenv("PSX_GL_WORLD_DEPTH")) != 0;\n'
    in renderer,
    "switching draws what is open under the old rule, starts the presenter's history anew and has the mirror's depth made afresh",
)

require(
    "p_glUniform1f(s_temp_uPull,c->supp?0.0f:s_world_margin);" in presenter
    and "p_glUniform1f(world->pull,c->supp?0.0f:s_world_margin);" in presenter
    and "s_temp_underlaying && !s_temp_fill && !write_after && !c->supp && world && world->program" in presenter
    and "TemporalUniforms *u=prior_world?&world->uniforms:&s_temp_uniforms[t];" in presenter
    and "if (prior_world) p_glUseProgram(s_temp_tex_prog);" in presenter
    and "!s_temp_write_psx_mask && !s_temp_cloud_fog && !c->check" in presenter
    and "temporal_nearest_scene(scene) && (!s_temp_prev.active || temporal_nearest_scene(&s_temp_prev))" in presenter
    and "p_glUniform1f(s_temp_uPull,0.0f);\n        glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE);" in presenter
    and "last_world=gpu_temporal_last_ordinary_world(s->triangles,c->first_tri,c->count/3,c->supp);" in presenter
    and "        if (s_world_depth && (now->world || ti<last_world))\n" in presenter
    and "                if (!(now->world && now->depth[k]>0.0f)) scratch[(j+k)*TEXV+(t?23:9)]=TEMP_ORDER_FAR;\n"
    in presenter,
    "an in-between frame draws the world by the same margin, and a corner without a depth is far while ordinary world faces follow it",
)

require(
    'option_toggle("disruptor.depth_sorted_world"' not in menu
    and 'key == "disruptor.depth_sorted_world"' in options
    and "!always_enabled(key)" in launcher
    and '(!replay || settings.has_depth_sorted_world) && !env_override_present("PSX_GL_WORLD_DEPTH")' in menu
    and "gl_renderer_set_world_depth(!replay || settings.depth_sorted_world)" in menu,
    "the improvement is on in the ordinary game, with saved replay and explicit environment overrides supported",
)

require(
    """        if (d.contains("depth_sorted_world")) try_get([&]{
            s.depth_sorted_world = toml::find<bool>(d, "depth_sorted_world");
            s.has_depth_sorted_world = true;
"""
    in loader
    and """        if (s.has_depth_sorted_world)
            f << "depth_sorted_world = " << (s.depth_sorted_world ? "true" : "false") << "\\n";
"""
    in loader
    and "s.has_depth_sorted_world" in between(loader, "    if (s.has_mouse_aim", "{\n")
    and "    bool has_depth_sorted_world = false; bool depth_sorted_world = false;\n"
    in read("src/game/settings/game_user_settings.h"),
    "the settings file keeps the choice, which is off until made",
)

row = between(options, '"disruptor.depth_sorted_world", "Depth-sorted World", 1,', "),\n")
require(
    row.endswith("needs_geometry")
    and "constexpr const char* needs_geometry[] = {geometry_key};\n" in options
    and options.count('"disruptor.depth_sorted_world"') == 2
    and launcher.count('"disruptor.depth_sorted_world"') == 1
    and '    {"disruptor.depth_sorted_world", Page::graphics},\n' in launcher,
    "the launcher offers it on the Enhancements page, on by default and only with geometry correction",
)

flush = between(renderer, "static void flush_tex_batch_now(void) {", "\n}\n")
require(
    "        if (semi >= 0) s_tb_has_semi = 1;\n" in renderer
    and "if (s_visual_on && s_tb_world && !s_tb_held_back && !s_tb_has_semi && !night && !edge_dissolving())\n"
    "            glDisable(GL_BLEND);\n        else dual_source_blend(0);"
    in renderer,
    "only opaque world batches without sprite, night or edge blending can skip dual source blending",
)
require(
    "static float s_sprite_hold_share = 0.2f;\nstatic int s_sprite_hold = 1;" in renderer
    and "    const int sprite = s_geometry_correction && s_sprite_depth > 0.0f && (visual_flags & 3) == 1;\n"
    in renderer
    and "        if (s_tb_n > 0 && !deferred && world != s_tb_world) flush_tex_batch();\n"
    "        const int held = sprite && s_sprite_hold && !near_face;\n"
    "        if (s_tb_n > 0 && held != s_tb_held) flush_tex_batch();\n"
    in renderer
    and "            s_tb_fillers = 0;\n            s_tb_has_semi = 0;\n            s_tb_held = held;\n" in renderer,
    "with the hold on a world sprite is a batch of its own, so what the game drew before it has its depth written first",
)
require(
    '    static const char holding[] = "  if (u_hold > 0.0) gl_Position.z = abs(a_camz) > 16.0\\n"\n'
    '                              "    ? max(1.0 - 32.0/(abs(a_camz*view_den)*(1.0 - u_hold)), -1.0)*gl_Position.w : -gl_Position.w;\\n";\n'
    in renderer
    and '    if (fade) strcat(out, closing);\n    strcat(out, holding);\n    if (fade) strcat(out, grounding);\n    strcat(out, " }\\n");\n'
    in renderer
    and 'uniform float u_pull; uniform float u_hold;\\n%s",\n                       (int)(body + 1 - source), source, location, fade ? grounded : "");'
    in renderer
    and '    s_tex_uHold = p_glGetUniformLocation(s_tex_prog, "u_hold");\n' in renderer,
    "while a sprite is tested its depth is the one the share nearer, after a near face's own",
)
require(
    "    const int held = s_tb_held;\n" in flush
    and "        s_draw_held = held;\n" in flush
    and "        s_draw_filler = s_draw_world = s_draw_held = 0;\n" in flush
    and "            const int read = held && !world && hold_reads_depth(semi);\n"
    "            if (read) hold_depth_begin();\n"
    "            else if (held) { glDepthFunc(GL_LEQUAL); glDepthMask(GL_FALSE); p_glUniform1f(s_tex_uHold, s_sprite_hold_share); }\n"
    "            if (world && mirror_depth()) tex_batch_by_depth(vertices, nverts, semi,indexed,depth_first);\n"
    "            else tex_batch_draw_passes(nverts, semi,indexed);\n"
    "            if (read) hold_depth_end();\n"
    "            if (held) { p_glUniform1f(s_tex_uHold, 0.0f); glDepthFunc(GL_ALWAYS); }\n"
    in flush
    and "            if (held) glDepthFunc(GL_LEQUAL);" in flush
    and flush.index("            if (held) glDepthFunc(GL_LEQUAL);")
    < flush.index("            if (!native_sprite_depth(semi, nverts)) {")
    < flush.index(
        "                glDrawArrays(GL_TRIANGLES, 0, nverts);\n            }\n            glDepthFunc(GL_ALWAYS);\n"
    )
    and "    p_glUniform1i(u->ground_samples, 0);\n"
    "    p_glUniform1f(s_native_sprite.hold, 0.0f);\n"
    "    p_glUniform1i(u->pass, semi < 0 ? 3 : 4);\n"
    "    glDrawArrays(GL_TRIANGLES, 0, count);\n"
    "    p_glUseProgram(s_tex_prog);"
    in renderer,
    "a sprite batch draws its colours tested and without writing depth, then writes the true depth where it is not "
    "behind what is there, and leaves the depth test and the share as it found them",
)
warmup = between(presenter, "static void temporal_warm_programs(void)", "static int temporal_worker_init(void)")
require(
    warmup.rindex("glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);")
    < warmup.rindex("glDrawArrays(")
    < warmup.rindex("glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);"),
    "the first menu draw must be able to write all channels after the depth-only shader warms up",
)
require(
    "if (animated && !(vertex[28]<=-1048577.f)) c->animated_depth=1;" in presenter
    and "if(v_material_animation.x<=-1048577.)" in renderer
    and "(u_twin.x|u_twin.y)==0 && u_semipass<3" in read("src/game/render/blast_animation_glsl.h")
    and "if (!depth_program || !temporal_depth_locations(depth_program)->coverage_active || !s_temp_solid_prog"
    in presenter
    and "c->coverage_revision==fade_revision" in presenter
    and "p_glUniform1i(u->opaque_depth,u->coverage_active);" in presenter
    and "const int sprite_depth=!sprite && !c->animated_depth && !c->supp && !c->check && (c->semi==4 || c->semi==2) &&\n"
    "            s_temp_tex_prog==s_temp_nearest_prog && temporal_compact_depth() &&\n"
    "            temporal_bind_depth_program(s,c,0,NULL);"
    in presenter
    and "if (clear) clear_supplemental_depth(" in renderer
    and "else if (s_native_solid_prog && s_tb_opaque_any && !s_tb_held_back && !s_tb_supp" in renderer,
    "the solid depth list requires a valid opacity proof and blast interpolation affects colour only",
)
held = between(presenter, "    if (!round && held) {", "        continue;\n    }")
require(
    '"#ifdef PSX_WORLD_TEX_DEPTH\\n"\n    "const vec4 v_sky=vec4(0.0); const int v_sky_on=0;\\n"\n'
    '    "#else\\n"\n    "noperspective in vec4 v_sky; flat in int v_sky_on;\\n"' in renderer,
    "the sprite program keeps the sky inputs used by the full material shader for matching blast colours",
)
require(
    '"flat out float v_bill; noperspective out float v_deep; uniform float u_pull; uniform float u_hold; '
    'flat out vec3 v_ground; noperspective out float v_texel;\\n"'
    in presenter
    and '            "  if (u_hold > 0.0) gl_Position.z = (a_order > -0.9999 && a_order < 0.9999)\\n"\n'
    '            "    ? max(1.0 - (1.0 - view_order)/(1.0 - u_hold), -1.0)*gl_Position.w : -gl_Position.w;\\n"\n'
    in presenter
    and '    s_temp_uHold=p_glGetUniformLocation(s_temp_tex_prog,"u_hold");\n' in presenter
    and "    c->held=textured && s_draw_held;\n" in presenter
    and "    const int opaque_depth=(s_ssao || (s_sprite_hold && s_geometry_correction)) && s_temp_scene_depth"
    in presenter
    and "    const int held=c->held && s_temp_marked && s_temp_scene_depth && !s_temp_underlaying && t &&\n"
    in presenter
    and held.startswith("    if (!round && held) {\n        const int read=temporal_hold_reads(s);\n")
    and held.index("int sprite=read && s_temp_sprite_prog && s_temp_tex_prog==s_temp_nearest_prog")
    < held.index("sprite=psx_nearest_sprite_vertex(")
    < held.index("p_glUniform1f(s_temp_sprite_blast,s_temp_blast_phase);")
    < held.index(
        "        const GLuint write_mask=read ? 0 : 1;\n"
        "        if (read) temporal_hold_begin(s,u);\n"
        "        else { glDepthFunc(GL_LEQUAL); glDepthMask(GL_FALSE); p_glUniform1f(s_temp_uHold,s_sprite_hold_share); }\n"
    )
    and held.count("glDepthMask(GL_TRUE)") == 1
    and held.index("if (read) temporal_hold_end(u);")
    < held.index("if (!sprite) p_glUniform1f(s_temp_uHold,0.0f);")
    < held.index("glDepthMask(GL_TRUE)")
    < held.index("if (sprite_depth || sprite) {")
    < held.index("p_glUseProgram(s_temp_tex_prog);")
    and held.rstrip().endswith("glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthFunc(GL_ALWAYS);")
    and presenter.index("    if (!round && held) {")
    < presenter.index("    if (!c->check && c->semi==4) {\n        dual_source_blend(0);"),
    "an in-between frame tests a sprite batch the same way: the share nearer while its colours are drawn with no depth "
    "written, its true depth after, and with the hold on its blended texels write no depth, as on the real frames",
)

gpu = read("psxrecomp/runtime/src/gpu.c")
thread = read("psxrecomp/runtime/src/gpu_gl_render_thread.c.inc")
reading = between(renderer, "static int hold_reads_depth(int semi) {", "static void flush_tex_batch_now(void) {")
require(
    "    if (!s_hold_reads || !p_glTextureBarrier || i < 0 || !s_wide_depth[i] || s_mask_check || s_tb_mask || s_fill_pass > 0.0f)"
    " return 0;\n"
    "    if (semi >= 0 && semi != 4) return 0;\n"
    "    return !(s_wide_ms_fbo[i] && s_msaa >= 2) || (s_sample_mask_ok && s_wide_ms_depth[i]);\n"
    in reading
    and reading.index("    p_glTextureBarrier();\n")
    < reading.index("    glBindTexture(ms ? PSXGL_TEXTURE_2D_MULTISAMPLE")
    and "    glDepthFunc(GL_ALWAYS);\n    glDepthMask(GL_FALSE);\n}\n" in reading
    and "    p_glUniform1i(s_tex_uGroundSamples, 0);\n" in reading
    and "glBindTexture(GL_TEXTURE_2D, 0);" in reading
    and "glBindTexture(PSXGL_TEXTURE_2D_MULTISAMPLE, 0);" in reading,
    "a held batch reads the depth under it only after a barrier, when its colour draw writes neither depth nor stencil, "
    "and leaves the depth unbound and the test off after",
)
require(
    '"  if (depth > 0.99998 || v_ground.z <= 0.0) return false;\\n"' in renderer
    and '"  float ray_y = u_ground_view.x - pixel.y / u_ground_view.y;\\n"' in renderer
    and "floor(gl_FragCoord.xy) + ((i & 1) == 0 ? u_sample_at[i >> 1].xy : u_sample_at[i >> 1].zw)" in renderer
    and "camera_sample_reciprocal(v_texel,own_gradient,gl_FragCoord.xy,sample_position)" in renderer
    and "own_gradient=vec2(dFdx(v_texel),dFdy(v_texel))" in renderer
    and "memcpy(out+written+front,gradient,sizeof(gradient)-1)" in renderer
    and "sample_position,sample_texel))kept|=1<<i" in renderer
    and '"  if (ray_y > 0.0 && (v_ground.y <= 0.0 || v_ground.x > 16.0)) return z < own;\\n"' in renderer
    and '"  if (v_ground.y <= 0.0) return z < own * (1.0 - u_ground_share);\\n"' in renderer
    and '"  if (z >= own - min(v_ground.y, u_ground_share * own)) return false;\\n"' in renderer
    and '"  float rise=ray_y*z/u_ground_view.z;\\n"' in renderer
    and "rise=-ray.y*z; ray_y=-ray.y; z*=ray.z" in renderer
    and '"  return rise > v_ground.x + 16.0;\\n"' in renderer
    and renderer.index('"  int kept = -1;')
    < renderer.index('"  if (u_ground_samples > 1) {\\n"')
    < renderer.index('"  gl_SampleMask[0] = kept;\\n"'),
    "a nearer surface hides sprites viewed from below with depth alone, while the ground allowance protects sprites "
    "standing at the camera's level, and only a read changes the full sample mask",
)
held_presenter = between(presenter, "    if (!round && held) {", "        continue;\n    }")
temporal_reads = between(presenter, "static int temporal_hold_reads(const TemporalScene *s) {", "\n}\n")
require(
    "    for (int i=0;i<s->nc;++i) if (s->commands[i].check) return 0;\n" in temporal_reads
    and temporal_reads.startswith(
        "static int temporal_hold_reads(const TemporalScene *s) {\n    if (!s_hold_reads || !p_glTextureBarrier ||"
    )
    and held_presenter.count("glStencilMask(write_mask);") == 4
    and held_presenter.count("temporal_draw_sprite(indexed,first,count,clip);") == 5
    and "if (top>sy) temporal_scissor(0,sy*s->scale,s->width*s->scale,sh*s->scale);" in held_presenter
    and held_presenter.index(
        "        glDepthFunc(GL_LEQUAL);  /* a farther sprite leaves the nearer surface's depth */\n"
    )
    < held_presenter.index(
        "const int sprite_depth=!sprite && !c->animated_depth && !c->supp && !c->check && (c->semi==4 || c->semi==2)"
    )
    < held_presenter.index("temporal_bind_depth_program(s,c,0,NULL)")
    < held_presenter.rindex("temporal_draw_sprite(indexed,first,count,clip);")
    < held_presenter.index("if (sprite_depth || sprite) {")
    < held_presenter.index("p_glUseProgram(s_temp_tex_prog);")
    < held_presenter.index("glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthFunc(GL_ALWAYS);"),
    "an in-between frame reads the depth only in a scene that checks no mask, writes no mask bits while it reads, and "
    "writes the sprite's depth after under the depth test",
)
require(
    "    if (!t || t->stamp != (uint32_t)s_frame_count || !(reach > 0.0f)) return;\n" in gpu
    and "            gr_set_temporal_sprite_ground(noted ? noted->ground : 0.0f, noted ? noted->reach : 0.0f);\n" in gpu
    and "const float draw_depth = temporal_sprite_draw_depth(noted, sprite_depth);" in gpu
    and "            gr_set_temporal_sprite(draw_depth, sides);\n" in gpu
    and "    t->ground = t->reach = 0.0f;\n" in gpu
    and "            vp[24] = sprite ? s_sprite_ground[0] : 0.0f;\n            vp[25] = sprite ? s_sprite_ground[1] : 0.0f;\n"
    "            vp[26] = sprite ? s_sprite_depth : 0.0f;\n"
    in renderer
    and "static const GLint tex_attribute_sizes[] = {2, 2, 4, 2, 2, 1, 1, 4, 1, 1, 2, 1, 1, 3, 1, 2};" in renderer
    and "        offset += tex_attribute_sizes[attribute];\n" in renderer
    and "    bind_tex_vertices(s_tex_vao, s_tex_vbo);\n" in renderer
    and "    const int sizes[15]={2,2,4,2,2,1,1,4,1,1,2,1,1,3,1};\n" in presenter
    and "    case RTH_SPRITE_GROUND: glb_set_temporal_sprite_ground(fv[0], fv[1]); break;\n" in thread
    and "    .set_temporal_sprite_ground = rtb_set_temporal_sprite_ground,\n" in thread,
    "a sprite's ground and half width go with its own rectangle only, through the render thread, into every vertex and "
    "the presenter's record",
)

preferences = read("src/game/ui/menu/preferences.cpp")
user_settings = read("src/game/settings/game_user_settings.h")
require(
    "    bool has_sprite_depth_read = false; bool sprite_depth_read = true;" in user_settings
    and '        if (d.contains("sprite_depth_read")) try_get([&]{\n'
    '            s.sprite_depth_read = toml::find<bool>(d, "sprite_depth_read");\n'
    "            s.has_sprite_depth_read = true;\n"
    in loader
    and "s.has_facing_sprites || s.has_sprite_depth_read ||" in loader
    and '            f << "sprite_depth_read = " << (s.sprite_depth_read ? "true" : "false") << "\\n";\n' in loader
    and "    if (settings.has_sprite_depth_read) gl_renderer_set_sprite_depth_read(settings.sprite_depth_read ? 1 : 0);\n"
    in preferences
    and "    s_hold_reads = enabled != 0;\n" in renderer
    and 'fprintf(stdout, "psxrecomp: a held sprite reads the depth under it: %s\\n",' in renderer
    and 'fprintf(stdout, "psxrecomp: GL %s, %s, %s\\n",' in renderer,
    "settings.toml's sprite_depth_read switches the depth read off on every driver and is kept when the file is written "
    "again, and the log names the driver and whether a held sprite reads the depth",
)

print("Disruptor depth-sorted world source contract: PASS")
