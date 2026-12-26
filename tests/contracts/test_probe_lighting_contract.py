#!/usr/bin/env python3
"""Source contract for probe lighting: the tested headers are the code that runs, camera to world by the true inverse,
silhouettes taken as a sprite is drawn, lamp pass buffers of each presenting thread's own, and the render thread fed what
the game's thread took."""

import codecs
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def function_body(source: str, signature: str) -> str:
    start = source.index(signature)
    depth = 0
    for position in range(source.index("{", start), len(source)):
        if source[position] == "{":
            depth += 1
        elif source[position] == "}":
            depth -= 1
            if depth == 0:
                return source[start : position + 1]
    raise AssertionError(f"unterminated function: {signature}")


cmake = read("CMakeLists.txt")
listed = read("framework/FILES.txt")
lighting = read("psxrecomp/runtime/src/gpu_gl_ddgi.c.inc")
capture = read("psxrecomp/runtime/src/gpu_ddgi.c.inc")
scene = read("psxrecomp/runtime/src/gpu_ddgi_scene.c.inc")
header = read("psxrecomp/runtime/include/gpu_ddgi.h")
renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
render_thread = read("psxrecomp/runtime/src/gpu_gl_render_thread.c.inc")

require("    disruptor_contract(probe_lighting)\n" in cmake, "this contract is registered")

panel_packet = function_body(capture, "static int ddgi_hud_panel_packet(uint16_t texpage) {")
flat_flash = function_body(capture, "static void ddgi_note_flash(")
require(
    "!ws_hud.enabled || s_ddgi_hud_widget_page < 0 || (texpage & 0x1Fu) != (unsigned)s_ddgi_hud_widget_page"
    in panel_packet
    and "gp0_cmd_source_addr == UINT32_MAX" in panel_packet
    and "parse_vertex(gp0_cmd_buf[1], &x0, &y0);" in panel_packet
    and "op == 0x64u && gp0_words_needed >= 4" in panel_packet
    and "op == 0x2Cu && gp0_words_needed >= 9 ? 2 : op == 0x3Cu && gp0_words_needed >= 12 ? 3 : 0" in panel_packet
    and "psx_ws_hud_widgets_owns(&ws_hud, x0, y0, x1, y1," in panel_packet
    and "constexpr int kPanelPage[2] = {15, 1};" in read("src/game/render/hud_widgets.cpp")
    and "gpu_ddgi_set_hud_widget_page(kPanelPage[0], kPanelPage[1]);" in read("src/game/render/hud_widgets.cpp")
    and flat_flash.index(
        "if (!psx_ws_hud_allows_flash(&ws_hud, texpage, ws_hud_held_page_x, ws_hud_held_page_y)) return;"
    )
    < flat_flash.index("if (ddgi_hud_panel_packet(texpage)) return;")
    < flat_flash.index("psx_ddgi_card_look(vram, &card, 1, 0);"),
    "flat flashes check the held weapon page in the HUD layer and retain the panel filter for separate lists",
)

normal = function_body(lighting, "vec3 surface_normal(vec2 uv, float d)")
require(
    "texelFetch(u_depth, depth_pixel(uv), 0)" in lighting
    and normal.index("vec2(depth_pixel(uv)) + 0.5") < normal.index("cross(edge(uv")
    and lighting.count("surface_normal(uv, d)") == 2
    and "surface_normal(uv, fd)" in lighting,
    "the depth read and all lighting passes use the same texel centre for the surface normal",
)

sky = read("src/game/render/ddgi_view.cpp")
require(
    "case 1: return &kGauntletSun;" in sky
    and "case 2: return &kFactorySun;" in sky
    and "case 3: return &kRooftopsSun;" in sky
    and "case 4: return &kJupiterSun;" in sky
    and "case 5: return &kTritonMoon;" in sky
    and "case 6: return &kMissionSixSun;" in sky
    and "case 14: return &kPrisonMoon;" in sky
    and "kPrisonMoon{132.0f, 41.0f," in sky
    and "const bool sun_blocked = (loaded_mission >= 7u && loaded_mission <= 9u) || loaded_mission == 11u ||\n"
    "                             loaded_mission == 12u || loaded_mission == 15u;"
    in sky
    and "const bool authored = profile && profile->light_scale > 0.0f;" in sky
    and "const int has_direction = profile->light_scale > 0.f || profile->fixed_direction;" in lighting
    and "ddgi_sun_direction(profile, ddgi_current_sun_offset(), s_ddgi_fit_now.sun_dir, now->sun);" in lighting
    and "ddgi_sun_direction(&profile, ddgi_mission_sun_offset(level, profile.fixed_direction), NULL, light);"
    in lighting
    and "gl_renderer_ddgi_sun_ask(asked, 35.0f, 50.0f);" in sky
    and "p_glUniform4f(ctx->la.sunlook, f->sun_look[0], f->sun_look[1], f->sun_look[2]" in lighting,
    "authored sky directions and their shadow strengths follow the mission into captured frames",
)
require(
    "return vec4(vec3(0.0), white >= 0.999999 ? 1.0 : emission.x);" in lighting
    and "return sample_light(scene, false);" in lighting
    and "sample_light(texelFetch(u_glow_ms, pixel, i), sunlight);" in lighting
    and "return additive ? total/float(u_glow_source) : vec4(0.0, 0.0, 0.0, -1.0);" in lighting
    and "sample_glow(ivec2(gl_FragCoord.xy) + u_origin, true)" in renderer
    and "p->glow_texture = make_tex(DDGI_GL_RGBA16F, p->w, p->h, GL_RGBA, GL_FLOAT);" in renderer
    and "glow = min(max(c, vec3(0.0)), vec3(light.a));" in lighting
    and "added += u_sky_light.rgb*sky_gain*light.rgb;" in lighting
    and "pow(shaded, vec3(2.2))*a + added" in lighting
    and "vec3(1.0/2.2)) + glow;" in lighting,
    "the native, multisample and held pictures keep their clipped additive light out of the receiver's shading",
)
require(
    "if (card_receiver(p, pc.z, max(6.0, 0.012*pc.z), id)) { receiver=id;" in lighting
    and "picture[7] = c->receiver.depth;" in lighting
    and "ddgi_receiver(scene, c, objects->refs ? objects->refs[n].drawn : card);" in scene
    and "receiver->depth = drawn->depth;" in scene
    and 'i += " DDGI_STR(GPU_DDGI_CASTERS)' in lighting,
    "the lamp pass compares sprite receivers and blended pixels at the same pre-projection depth",
)

require(
    all(f"+runtime/include/gpu_ddgi_{name}.h\n" in listed for name in ("bvh", "fit", "mask", "turn"))
    and all(
        f"disruptor_unit_test(disruptor_gpu_ddgi_{name} tests/unit/gpu_ddgi_{name}_test.cpp RUNTIME_HEADERS)" in cmake
        for name in ("turn", "bvh", "mask", "fit")
    )
    and "disruptor_unit_test(disruptor_ddgi_level tests/unit/disruptor_ddgi_level_test.cpp RUNTIME_HEADERS INCLUDES src)"
    in cmake,
    "the four headers are the framework's own files and each has its unit test, the level reader too",
)

build = function_body(lighting, "static int ddgi_build(const GpuDdgiTriangle *tris, int count,")
level = function_body(lighting, "static void ddgi_level_make(int count) {")
require(
    all(f'#include "gpu_ddgi_{name}.h"' in lighting for name in ("bvh", "fit", "partition", "turn"))
    and "psx_ddgi_corner_normals(" not in build
    and "ddgi_same_faces(tris, count)" in build
    and "texel[15] = (float)(ranks ? ranks[index] : psx_ddgi_frame_rank(&tris[index], index));" in build
    and "PSX_DDGI_NEARER(t, rank, best, best_rank)" in lighting
    and "vec2 framed = static_mode != 0 ? frame_surface(i) : vec2(0.0,m.w); int rank = int(framed.y);" in lighting
    and "    psx_ddgi_median_split(&build, 0, 0, count);\n" in build
    and "    psx_ddgi_sah_split(&build, 0, 0, kept, 0);\n" in level
    and not re.search(
        r"static (void|int|float|uint16_t|uint64_t|int64_t) ddgi_(split|level_split|select|face_of|oct16|corner_key|corner_normals|round|back_turn)\(",
        lighting,
    ),
    "the frame's and the level's BVH, the corner normals and their packing are the tested headers' and have no copy here",
)

update = function_body(lighting, "static void ddgi_update(float cy)")
probes = function_body(lighting, "static void ddgi_probe_update(DdgiFrame *now)")
require(
    update.index("        psx_ddgi_turn_rows(now->rows, shot->turn);\n")
    < update.index("        psx_ddgi_camera_back(now->rows, now->offset, now->back, now->eye);\n"),
    "the lighting's camera is turned by the smooth turn's part of a step first, then taken back to the world by its inverse",
)

note = function_body(capture, "static int ddgi_note_card(")
dynamic = function_body(scene, "static void ddgi_scene_dynamic_lamps(")
whole = function_body(scene, "int gpu_ddgi_scene(uint32_t pose, GpuDdgiScene *scene)")
require(
    "    psx_ddgi_pose_back(camera.rotation, back);\n" in note
    and "v += back[row][axis] * (c[row] - camera.translation[row]);" in note
    and "        psx_ddgi_pose_back(camera->rotation, back);\n" in dynamic
    and "v += back[r][a] * (c[r] - camera->translation[r]);" in dynamic
    and "    psx_ddgi_pose_back(camera.rotation, back);\n" in whole
    and "v -= back[r][a] * camera.translation[r];" in whole
    and "rotation[" not in note + dynamic + whole,
    "a sprite card, the muzzle glow and the scene's eye go from camera to world by the true inverse: the game's turn is not "
    "orthonormal and its transpose put them off",
)

casters = function_body(
    scene, "static void ddgi_scene_casters(const DdgiLightingCards *objects, const float eye[3], GpuDdgiScene *scene)"
)
require(
    '#include "gpu_ddgi_mask.h"\n' in capture
    and "    ddgi_card_look(card, semi, !(card->flags & 20));\n" in note
    and "psx_ddgi_native_source(vram, card, entry->source, 0)" in capture
    and "psx_ddgi_native_mask(vram, card, semi, &card->native_mask);" in capture
    and "ddgi_look" not in capture + scene
    and "coverage < 0.02f || bounds[2] <= bounds[0]" in casters
    and "blended > 0.5f" not in casters
    and "    uint32_t mask[GPU_DDGI_MASK_ROWS];" in function_body(header, "typedef struct GpuDdgiCaster")
    and "        memcpy(c->mask, card->mask, sizeof c->mask);\n" in casters
    and "memcpy(scene->mask_data + scene->mask_words, native_kept ? native->bits" in casters
    and "        psx_ddgi_box_picture(card, wide, tall, c->picture, &c->half_width, &c->half_height);\n" in casters
    and '"uniform usampler2D u_mask;\\n"' in lighting
    and "texel(" not in function_body(lighting, "float picture_hides("),
    "a sprite's look and silhouette are taken from VRAM as it is drawn and travel with its caster: by the next present the "
    "game has streamed the next animation frames into the texels they came from",
)
require(
    "psx_ddgi_caster_coverage(card, native_kept)" in casters
    and "psx_ddgi_picture_between(c, was, keep);" in lighting
    and "list->contact_shadows = !s_ddgi_hide_blobs || list->replaces_blobs;" in capture
    and "shadows && f->scene.contact_shadows" in lighting,
    "native silhouettes keep the caster's anchor and explicit original-shadow choices",
)
require(
    "!require_current_level || u_level.y>0.5" in lighting
    and "blocked(p + n*8.0, a.xyz, true)" in lighting
    and "if (u_level.z>0.5 && len>1.0) bvh_hit(u_eye.xyz,ray/len" in lighting
    and "if ((level && clut <= 0.0) || (int(m.z)&8)!=0) n *= u_camera.w;" in lighting,
    "unmatched moving revisions cannot newly obstruct direct light, and supplemental meshes keep their original winding",
)

lamp = function_body(
    lighting, "static void ddgi_lamp_pass(int thread, GLuint color, GLuint depth, float focal_x, float focal_y,"
)
mix = function_body(lighting, "static int ddgi_mix_begin(int thread, GLuint color, GLuint depth, DdgiGlow glow,")
between = function_body(
    lighting, "static void ddgi_present_between(const DdgiFrame *before, const DdgiFrame *after, float alpha)"
)
mission = function_body(lighting, "void gl_renderer_set_ddgi_mission(int mission)")
sun_set = function_body(lighting, "void gl_renderer_ddgi_sun_set_mission(int mission, const float sun[4])")
require(
    "    if (ctx) ctx->lamp_ready = ctx->flat_ready = 0;\n    if (!ctx || !ctx->frame.valid || !ddgi_wanted()) {"
    in lamp
    and "    if (!ctx->lamp_ready) return 0;\n" in mix,
    "lamp light switched off is not mixed in from the last pass that ran",
)
require(
    "return s_ddgi_lamps && s_ddgi_light;" in function_body(lighting, "static int ddgi_probes_enabled(void)")
    and "return s_ddgi_shadows && s_ddgi_sun &&" in function_body(lighting, "static int ddgi_sun_active(void)")
    and "return s_ddgi_shadows || s_ddgi_lamps;" in function_body(lighting, "static int ddgi_wanted(void)")
    and "gpu_ddgi_set_capture(ddgi_wanted());" in function_body(lighting, "static void ddgi_capture_set(void)")
    and "s_ddgi_probe_min_stamp = s_ddgi_probe_serial + 1u;"
    in function_body(lighting, "static void ddgi_capture_set(void)")
    and "const int probes = ddgi_probes_enabled(), sun = ddgi_sun_active();" in update
    and "if (probes && now->valid) ddgi_probe_update(now);" in update
    and "const int sky = !teleport_warp && ((ddgi_sun_active() && f->sun[3] > 0.0f)" in lamp
    and "(ddgi_diffuse_sky() && f->sky_fill[3] > 0.0f)" in lamp
    and "return s_ddgi_shadows && s_ddgi_sun &&" in function_body(lighting, "static int ddgi_diffuse_sky(void)")
    and "directional ? f->air_set[1] * f->sun_look[0] : 0.0f" in lamp
    and "!teleport_warp && (f->air >= 0 || directional)" in lamp
    and "f->sun[2], sky ? f->sun[3] : 0.0f);" in lamp
    and "f->sun_colour[2], sky ? f->sun_colour[3] : 0.0f);" in lamp,
    "each child uses its parent in world capture, render updates and the display of retained frames",
)
reserve_detail = function_body(lighting, "static void ddgi_reserve_sun_detail(")
sunmap_update = function_body(lighting, "static int ddgi_sunmap_update(")
sunmap_matches = function_body(lighting, "static int ddgi_sunmap_matches(")
level_update = function_body(lighting, "static void ddgi_level_update(void)")
sun_map_select = function_body(lighting, "static const DdgiSunMaps *ddgi_sun_maps_for(")
sun_map_write = function_body(lighting, "static void ddgi_update_sun_maps(")
require(
    "if (limit < DDGI_SKY_TILE * DDGI_SUN_DETAIL_LAST)" in reserve_detail
    and "s_ddgi_sunmap_failed" not in reserve_detail
    and "if (ddgi_sunmap_target(set, 1, DDGI_SUN_DETAIL_LAST))" in reserve_detail
    and "if (set->detail_retry_after && SDL_GetPerformanceCounter() < set->detail_retry_after) return;"
    in reserve_detail
    and "m <= DDGI_SKY_MAPS; ++m)" in sun_map_select
    and "!set->ready[m] || set->revision[m] != frame->sun_map_revision" in sun_map_select
    and "&s_ddgi_sun_maps[frame->sun_map_bank]" in sun_map_select
    and "!current || (directional && ddgi_detail_retry_ready(set, &s_ddgi_sun_maps[bank ^ 1]))" in sun_map_write
    and "bank ^= 1;" in sun_map_write
    and "if (!ddgi_render_sun_maps(set, frame, replace_atlas)) return;" in sun_map_write
    and "frame->sun_map_bank = bank;" in sun_map_write
    and "ddgi_sun_maps_for(f)" in lamp
    and "set->revision[map] == s_ddgi_level_revision" in sunmap_matches
    and "s_ddgi_level_faces_built = faces;\n            ++s_ddgi_level_revision;" in level_update
    and "now->sun_map_revision = now->level >= 0 ? s_ddgi_level_revision : 0;" in update
    and "f->sun_detail_stamp[detail] != sun_maps->detail_stamp[tile - DDGI_SUN_DETAIL]" in lamp
    and "if (before->valid && alpha <= 0.0f) {\n        *shown = *before;" in between
    and "shown->sun_detail_stamp[1] = after->sun_detail_stamp[0];" in between
    and "float weight = u_skyrow[22][tile]" in lighting
    and "coarse -= weight" in lighting
    and "if (set->retry_after && SDL_GetPerformanceCounter() < set->retry_after) return -1;" in sunmap_update
    and "m = m == DDGI_SUN_DETAIL ? DDGI_SUN_DETAIL_LAST : DDGI_SUN_DETAIL;" in sunmap_update
    and mission.index("SDL_LockMutex(s_interp_mutex)")
    < mission.index("memset(s_ddgi_sun_maps[bank].ready")
    < mission.index("SDL_UnlockMutex(s_interp_mutex)")
    and sunmap_update.index("    glFlush();")
    < sunmap_update.index("    memcpy(set->rows[m], rows, sizeof rows);")
    < sunmap_update.rindex("    if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);"),
    "a held frame reads its own optional solar tile or falls back to ordinary shadows",
)
menu_lighting = read("src/game/ui/menu/tab_experimental.cpp")
preferences = read("src/game/ui/menu/preferences.cpp")
lighting_preferences = function_body(preferences, "void apply_lighting(")
shadow_settings = function_body(preferences, "void set_dynamic_shadows(")
require(
    'option_toggle("disruptor.probe_lighting"' not in menu_lighting
    and 'option_toggle("disruptor.sun_lighting"' not in menu_lighting
    and "gl_renderer_set_ddgi_lamps(enabled);\n        gl_renderer_set_ddgi(enabled);" in menu_lighting
    and "set_switch(set_dynamic_shadows, shadows)" in menu_lighting
    and "set_dynamic_shadows(shadows);" in lighting_preferences
    and 'gl_renderer_set_ddgi(replay ? value("disruptor.probe_lighting") : shots);' in lighting_preferences
    and "render::apply_shadow_lighting(g_preferences.pending, enabled != 0, lighting_replay());" in shadow_settings
    and 'mark("disruptor.sun_lighting"' not in function_body(preferences, "void mark_lighting("),
    "loading and toggling shadows use the same sky preference and leave the stored override intact",
)
require(
    "before->pose == after->pose) return;" in between
    and "scene.pose == after->scene.pose" not in between
    and "    psx_ddgi_camera_between(before->rows, before->offset, after->rows, after->offset, keep, shown->rows, shown->offset,\n"
    in between
    and "back[k][a] = before->back" not in between,
    "an in-between frame moves the camera whenever the camera moved, and takes the inverse and the eye of the rows it shows",
)
level_upload = function_body(lighting, "static void ddgi_level_update(void)")
retained = function_body(renderer, "static int ddgi_retained_resource(")
require(
    build.index("s_ddgi_bvh_stamps[bvh] = 0;")
    < build.index("gz_wait(0, s_interp_draw_fence)")
    < build.index("ddgi_upload(s_ddgi_tris_tex[bvh]")
    and level_upload.index("s_ddgi_level_stamps[target] = 0;")
    < level_upload.index("gz_wait(0, s_interp_draw_fence)")
    < level_upload.index("glTexSubImage2D(")
    and update.index("ddgi_level_update();")
    < update.index("s_ddgi_level_sources[now->level] == shot->moving_revision;")
    < update.index("const int bvh = ddgi_build_frame(now, tris, count);"),
    "a reused BVH keeps its exact data, and overwritten banks are invalidated before the presenter's last GPU read",
)
probe_writes = [m.start() for m in re.finditer(r"ddgi_draw\(bank->fbo\[DDGI_PROBE_(STATE|IRR|DIST)\]", probes)]
probe_fence = probes.index("bank->ready = s_interp_enabled ? p_glFenceSync(")
reserve_probes = function_body(lighting, "static int ddgi_probe_reserve(int previous, uint64_t clock)")
require(
    len(probe_writes) == 3
    and reserve_probes.index("SDL_LockMutex(s_interp_mutex)")
    < reserve_probes.index("ddgi_retained_resource(DDGI_RETAIN_PROBES,")
    < reserve_probes.index("bank->stamp = 0;")
    < reserve_probes.index("gz_wait(0, s_interp_draw_fence);")
    < reserve_probes.index("SDL_UnlockMutex(s_interp_mutex)")
    and probes.index("ddgi_probe_reserve(previous, clock)") < min(probe_writes)
    and max(probe_writes)
    < probe_fence
    < probes.index("if (bank->ready) glFlush();")
    < probes.index("bank->stamp = stamp;")
    and lamp.index("if (thread && probe && probe->ready) gz_wait(1, probe->ready);")
    < lamp.index("ddgi_bind_probes(color, depth, probe);")
    and "ddgi_bind_probes" not in mix[: mix.index("    if (!ctx->lamp_ready) return 0;\n")],
    "a writer claims an unretained bank, waits after its last GPU reader, and publishes only after all three fields and the "
    "ready fence, which the reader waits for before sampling",
)
units = [int(n) for n in re.findall(r"PSXGL_TEXTURE0 \+ (\d+)", update + probes)]
require(
    mission.index("        ddgi_level_clear();\n        gpu_ddgi_forget_level();\n")
    < mission.index("    if (rth_rec_call(RTH_DDGI_MISSION, v, 1)) return;\n")
    < mission.index("    s_ddgi_probe_reset = 1;\n")
    and "ssao_mode();" in function_body(lighting, "static void ddgi_level_update(void)")
    and "            s_ddgi_sun_found = taken.sun > 0.0f;\n" in lighting
    and f"bound[{max(units) + 1}]" in update
    and update.count(f"for (int i = 0; i < {max(units) + 1}; ++i)") == 2,
    "a new mission forgets the level's hand-overs and the scene's caches on the game's thread before the call is recorded, "
    "the probes' light where the call runs; a level's fit, which may find a sun, recomputes the shading path, and the update puts back every "
    "texture unit it and the probes bind",
)
require(
    probes.index("++s_ddgi_probe_generation;")
    < probes.index("ddgi_probe_reserve(previous, clock);")
    < probes.index("ddgi_probe_prepare(bank)")
    < probes.index("ddgi_probe_copy(bank, &s_ddgi_probe_bank[previous])")
    and "s_ddgi_probe_head.stamp = 0;" in probes
    and probes.index("glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 64, 64, GL_RED, GL_UNSIGNED_BYTE, s_ddgi_fresh);")
    < probes.index('"probe mask upload failed: tick %u\\n"')
    < probes.index("ddgi_probe_reserve(previous, clock);")
    < probes.index("ddgi_probe_work_upload(lamps,")
    and "if (bank->generation == s_ddgi_probe_generation) return 1;" in lighting
    and "s_ddgi_matching->ddgi" in retained
    and "scene_current && s_temp_curr.active" in retained
    and "scene_current && s_temp_prev.active" in retained
    and between.index("shown->probe = probes;") < between.index("if (before->pose == after->pose) return;"),
    "reset clears only the next unretained bank and fractional frames select their own probe history even with the same pose",
)
record = function_body(lighting, "static void ddgi_record_shot(float cy)")
for present, op in (
    ("void gl_renderer_present_vram(", "RTH_PRESENT_VRAM"),
    ("void gl_renderer_present_wide_or_vram(", "RTH_PRESENT_WIDE"),
):
    body = function_body(renderer, present)
    require(
        body.index("ddgi_record_shot(") < body.index(f"rth_rec_call({op}, "),
        "a present recorded for the render thread carries the lighting's shot of the frame just before it",
    )
require(
    "ddgi_shot_take(&s_ddgi_shots[slot], cy, 1)" in record
    and "    rth_rec_call(RTH_DDGI_SHOT, v, 1);\n" in record
    and "    case RTH_DDGI_SHOT: s_rthx_ddgi_shot = v[0]; break;\n" in render_thread
    and update.index("        s_rthx_ddgi_shot = -1;\n") < update.index("    if (!ddgi_wanted() || s_ddgi_failed")
    and "gpu_ddgi_shown(" not in update
    and "gpu_ddgi_scene(" not in update
    and "s_ddgi" not in function_body(render_thread, "static int gl_rth_eligible(void)"),
    "the render thread draws the lighting from a copy the game's thread took at the present, never from the game's lists "
    "that the next frames overwrite, and every shot is used once",
)
require(
    "    float casters[GPU_DDGI_CASTERS * 2 * 4], pictures[GPU_DDGI_CASTERS * 3 * 4], "
    "lamps[GPU_DDGI_RENDER_LAMPS * 3 * 4];\n"
    in lamp
    and "static float casters" not in lighting
    and "memcmp(ctx->mask_cache, scene->mask_data, mask_bytes)" in lamp
    and "ctx->mask_valid = 1;" in lamp,
    "each presenting context only reuses its own validated source masks",
)


def fields(struct: str) -> list[str]:
    body = lighting[
        lighting.rindex("typedef struct {", 0, lighting.index(f"}} {struct};")) : lighting.index(f"}} {struct};")
    ]
    return re.findall(r"\w+", body.split("GLint", 1)[1].replace(";", ""))


def looked_up(start: str, program: str) -> list[str]:
    body = lighting[lighting.index(start) : lighting.index("};", lighting.index(start))]
    return re.findall(rf'ddgi_uniform\({program}, "u_(\w+)"\)', body)


LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')
shade_marks = dict(re.findall(r'^#define (SHADE_ADD_(?:FIRST|RANGE)) "([0-9.]+)"', renderer, re.MULTILINE))


def macro(name: str) -> str:
    """A GLSL macro's text: the string literals of its #define, line continuations followed."""
    start = lighting.index(f"#define {name} ")
    end = start
    while lighting[lighting.index("\n", end) - 1] == "\\":
        end = lighting.index("\n", end) + 1
    return glsl_of(lighting[start + len(f"#define {name} ") : lighting.index("\n", end)])


def glsl_of(code: str) -> str:
    """Expand the shader text read by the uniform binding checks."""
    parts = []
    for match in re.finditer(r'"(?:[^"\\]|\\.)*"|\b(?:DDGI_(?:GLSL|GLOW)_\w+|SHADE_ADD_(?:FIRST|RANGE))\b', code):
        token = match.group(0)
        if token.startswith("SHADE_ADD_"):
            parts.append(shade_marks[token])
        elif token.startswith(("DDGI_GLSL_", "DDGI_GLOW_")):
            parts.append(macro(token))
        else:
            parts.append(codecs.decode(LITERAL.fullmatch(token).group(1), "unicode_escape"))
    return "".join(parts)


def program_source(name: str) -> str:
    start = lighting.index(f"static const char *{name} =")
    return glsl_of(lighting[start : lighting.index(";\n", start)])


lamp_shader = re.sub(r"/\*.*?\*/|//[^\n]*", "", program_source("DDGI_LAMP_FS"), flags=re.DOTALL)
light_context = function_body(lighting, "static DdgiContext *ddgi_context(int thread) {")
require(
    'shader_variant(DDGI_LAMP_FS, "#define PSX_DDGI_CELL_WEIGHTS\\n", "", "")' in light_context
    and light_context.index("ctx->lamp_prog = weighted ? build_program(DDGI_VS, weighted) : 0;")
    < light_context.index("if (!ctx->lamp_prog) ctx->lamp_prog = build_program(DDGI_VS, DDGI_LAMP_FS);")
    < light_context.index("if (!ctx->mix_prog || !ctx->lamp_prog)")
    and "#ifdef PSX_DDGI_CELL_WEIGHTS" in lamp_shader
    and "#else\n    for (int i = 0; i < list.y; ++i)" in lamp_shader,
    "both contexts retry the original lamp loop if the optional table program is unavailable",
)
require(
    lamp_shader.index("total += give;")
    < lamp_shader.index("if (i<4) cached[i]=give;")
    < lamp_shader.index("if (i<32 && give>0.03*total) candidates |= 1u<<uint(i);")
    < lamp_shader.index("i=low_bit(candidates); candidates &= candidates-1u;")
    < lamp_shader.index("if(list.y<=32) break; i=32;")
    < lamp_shader.index("share=cached[i]; if (share <= 0.03*total) continue;")
    < lamp_shader.index("share=fitted_give(base, p, n, false, a, l, dist);"),
    "all fitted lights contribute in order before the final cutoff, including the uncached tail",
)
for signature, call in (
    ("float caster_hides(", "picture_hides(p, l, size/max(dist, 1.0), dist, i, own, ivec3(info.xyz))"),
    ("float caster_hides_far(", "picture_hides(p, dir, angle, 1e9, i, false, ivec3(info.xyz))"),
):
    shadow = function_body(lamp_shader, signature)
    require(
        "vec4 info = texelFetch(u_cast,ivec2(2,i),0); if (info.w > 1.5)" in shadow
        and call in shadow
        and len(re.findall(r"\binfo\b", shadow)) == 3,
        f"{signature} uses info only for the mask offset and dimensions fetch, offscreen check and silhouette call",
    )

picture = function_body(lamp_shader, "float picture_hides(")
taps = function_body(picture, "for (int k = 0; k < 4; ++k)")
expected_taps = """
    for (int k = 0; k < 4; ++k) {
        vec2 f = at + blur*vec2((k & 1) != 0 ? 0.5 : -0.5, (k & 2) != 0 ? 0.5 : -0.5);
        if (f.x <= -0.05 || f.x >= 1.05 || f.y <= -0.05 || f.y >= 1.05) continue;
        hide += 0.25*mask_at(mask, f);
    }
    """
require(
    taps.split() == expected_taps.split(),
    "the four-tap loop retains its offsets, bounds check and equal weights when sharing mask metadata",
)


def declared(source: str) -> set[str]:
    names = set()
    for declaration in re.findall(r"\buniform\s+\w+\s+([^;]+);", source):
        names |= {
            re.sub(r"\[.*", "", part).strip()[2:] for part in declaration.split(",") if part.strip().startswith("u_")
        }
    return names


lamp_names, apply_names = fields("DdgiLampUniforms"), fields("DdgiApplyUniforms")
for struct, start, program, names in (
    ("DdgiLampUniforms", "    ctx->la = (DdgiLampUniforms){", "l", lamp_names),
    ("DdgiApplyUniforms", "    return (DdgiApplyUniforms){", "m", apply_names),
):
    require(
        names == looked_up(start, program),
        f"{struct}: every field is looked up by its own uniform's name in the field's place: a location of -1 makes "
        "glUniform do nothing without an error",
    )

mix_names = re.findall(r'ctx->mix_\w+ = ddgi_uniform\(ctx->mix_prog, "u_(\w+)"\);', lighting)
require(
    f"float encoded = round(mark*255.0) - {shade_marks['SHADE_ADD_FIRST']};" in macro("DDGI_GLOW_FROM_MARK"),
    "the additive marker expression includes the renderer's actual encoded base",
)
programs = {
    "DDGI_MIX_FS": set(apply_names) | set(mix_names),
    "DDGI_LAMP_FS": set(apply_names) | set(lamp_names),
}
for name, looked in programs.items():
    source = program_source(name)
    require(
        source.startswith("#version 330\n") and declared(source) <= looked,
        f"{name}: every uniform the program declares is looked up for it, so none is left at its default unseen",
    )
require(
    set(lamp_names) <= declared(program_source("DDGI_LAMP_FS"))
    and set(mix_names) <= declared(program_source("DDGI_MIX_FS"))
    and set(apply_names) <= set().union(*(declared(program_source(name)) for name in programs)),
    "every uniform looked up is declared by the program it is looked up for, or by one of the programs the shared list "
    "serves",
)

apply_set = function_body(lighting, "static void ddgi_apply_set(const DdgiApplyUniforms *u, const DdgiFrame *f,")
require(
    "    if (!projected && f->focal > 0.0f) centre_y += (f->centre_y - 120.0f) * focal_y / f->focal;\n" in apply_set
    and "        now->centre_y = (float)cam.centre_y16 / 65536.0f;\n" in update
    and "    shown->centre_y = before->centre_y * keep + after->centre_y * (1.0f - keep);\n" in between,
    "a world place taken back from the picture uses the projection's own centre row: the vertical look moves the horizon "
    "off the picture's middle",
)

vk_ambient = read("psxrecomp/runtime/src/gpu_vk_ambient.c.inc")
vk_between = read("psxrecomp/runtime/src/gpu_vk_temporal.c.inc")
require(
    "psx_camera_present_find(s_present_bands[i],y)" in vk_ambient
    and "camera.horizon = gpu_scene_horizon(camera.mode == s_last_scene.camera.mode," in vk_between
    and "s_ddgi_vk_pitch_sin" not in update,
    "Vulkan reconstructs lighting with the displayed band and interpolates its horizon only once",
)

print("Disruptor probe lighting source contract: PASS")
