#!/usr/bin/env python3
"""Source contract for the in-between presenter: departed faces, world sprites and the capture lock."""

import ast
import re
from pathlib import Path

from menu_sources import menu_text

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


def shader(source: str, name: str) -> str:
    match = re.search(rf"static const char \*{name} =\n(.*?\";)\n", source, re.DOTALL)
    if match is None:
        raise AssertionError(f"shader {name} not found")
    return "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', match.group(1)))


cmake = read("CMakeLists.txt")
temporal = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")
renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
gpu = read("psxrecomp/runtime/src/gpu.c")
billboards = read("src/game/render/billboard_aspect.cpp")

swap_source = read("psxrecomp/runtime/src/gpu_gl_swap_recovery.c.inc")
swap_mode = function_body(swap_source, "static int set_context_swap_interval(")
swap_request = function_body(renderer, "void gl_renderer_set_swap_interval(int interval) {")
presenter_loop = function_body(renderer, "static int interp_thread_main(void *opaque) {")
effective_interval = function_body(
    read("psxrecomp/runtime/src/main.cpp"), "static int present_effective_swap_interval(void) {"
)
render_worker = function_body(read("psxrecomp/runtime/src/main.cpp"), "static void render_thread_vblank(void) {")
runtime = read("psxrecomp/runtime/src/main.cpp")
driver_clock = function_body(runtime, "static int present_vsync_owns_cadence(void) {")
require(
    "psx_present_clock_uncertain(g_gl_active ? PSX_VIDEO_OPENGL : PSX_VIDEO_SOFTWARE)" in driver_clock
    and "psx_present_sdl_observed(sdl_renderer, freq && t1 >= t0 && t1 - t0 > freq / 4u);" in runtime,
    "an unsettled clock uses deadline pacing and normal software presents still retry its last verified interval",
)
require(
    "SDL_GL_SetSwapInterval(requested)" in swap_mode
    and "result != 0 && requested < 0" in swap_mode
    and "read_context_swap_interval(clock);" in swap_mode
    and "SDL_GL_GetSwapInterval(&clock->interval)" in swap_source
    and "return SDL_GL_SetSwapInterval(interval) ? 0 : -1;" in read("psxrecomp/runtime/include/psx_sdl.h")
    and "#define SDL_GL_SetSwapInterval psx_sdl_gl_set_swap_interval" in read("psxrecomp/runtime/include/psx_sdl.h")
    and "set_context_swap_interval(&s_game_clock, s_swap_interval)" in swap_source
    and swap_request.index("SDL_LockMutex(s_interp_mutex)")
    < swap_request.index("s_swap_interval = interval")
    < swap_request.index("SDL_UnlockMutex(s_interp_mutex)")
    and "const int swap_request = s_swap_interval;" in presenter_loop
    and "set_context_swap_interval(&s_present_clock, swap_request)" in presenter_loop
    and renderer.count("gl_window_swap(&s_game_clock, &finished)") == 4
    and "SDL_GL_SwapWindow" not in renderer
    and "g_frame_interpolation" not in effective_interval
    and "host_driver_vsync_unreliable" not in effective_interval,
    "both contexts use the shared recovery policy and honor the selected interval before a stall",
)
require(
    "if (!g_render_thread) return;" not in render_worker
    and "if (g_gl_active) gl_renderer_render_thread_frame_boundary();" in render_worker,
    "the runtime services the game's render-thread request after loading an older profile",
)

require(
    "    disruptor_contract(temporal_presenter)\n" in cmake
    and (read("game.toml") + read("game-widescreen.toml")).count(
        'callback = "disruptor_sprite_depth_instruction_hook"\n'
    )
    == 2,
    "the presenter contract and the sprite depth hook for code that runs from RAM must remain registered",
)

position = function_body(temporal, "static void temporal_position(")
require(
    "if (textured && !corrected)\n        v[22] = 0;" in position,
    "the sprite card's perspective weights must survive baking the regular projection into the retained command",
)

underlay = function_body(temporal, "static void temporal_underlay(float alpha,int covered)")
departed_command = function_body(temporal, "static int temporal_departed_command(")
require(
    "const int opaque=c->semi<0 || (t && c->semi==4);" in departed_command
    and "if (!opaque && !covered) return 0;" in departed_command
    and "if (c->mode==GL_TRIANGLES && !c->check)" in function_body(temporal, "static void temporal_collect_departed(")
    and "if (p->gone[c->first_tri+j/3]) s_temp_departed[count++]=j;" in temporal
    and "if (s_temp_departed_scene!=s_temp_published) temporal_collect_departed(p);" in underlay
    and "const int j=s_temp_departed[at];" in departed_command,
    "the underlay must draw the textured batches the renderer keys 4, and translucent batches only in its second pass",
)
require(
    "else show=opaque && !(t && source[18]!=0.0f) && (!covered || (was->modelled && show==1));" in departed_command,
    "a departed face that is no sprite must be opaque, and only a GTE face with all its depths may go over the "
    "scene: a grown copy has no depth of its own and a held corner has none",
)
require(
    "if (was->sprite) show=covered && !temporal_sprite_replaced(s,&p->gone_to[ti]);" in departed_command
    and "        if (!kept) continue;\n" in underlay
    and "temporal_submit(p,c,s->height,s_temp_under,kept);\n" in underlay
    and "int capacity=!covered && !s_temp_fill ? temporal_underlay_reserve(s) : 0;" in underlay,
    "a departed sprite must be drawn only over the scene and only when no current sprite stands in its place",
)
replaced = function_body(
    read("psxrecomp/runtime/include/gpu_temporal_match.h"), "static inline int gpu_temporal_sprite_replaced("
)
require(
    "gpu_temporal_same_actor(to,&triangles[i])" in replaced
    and "gpu_temporal_sprite_replaced(s->triangles,s->nt,to)" in temporal
    and "triangles[i].effect_cell != to->effect_next" in replaced,
    "only a current sprite whose box meets the departed one's replaces it",
)
require(
    "gpu_temporal_lerp(&p->start[ti],&p->gone_to[ti],alpha,&out);" in departed_command
    and "if (!gpu_temporal_phase_facing(was,&out,s->bounded_turn)) continue;" in departed_command,
    "a departed face must move between the two ends prepared for it and hide when it turns away",
)
require(
    "if (covered) return GL_LESS;" in function_body(temporal, "static GLenum temporal_prior_depth(")
    and "return s_temp_early_depth ? GL_LEQUAL : GL_ALWAYS;" in temporal
    and "glDepthFunc(temporal_prior_depth(covered));\n    glDepthMask(covered ? GL_FALSE : GL_TRUE);" in underlay
    and "v[t?23:9]=temporal_order(gpu_temporal_lerp_depth(&p->gone_to[ti],&out,k)*(covered?TEMP_ORDER_CLEARANCE:1.0f));"
    in departed_command
    and "#define TEMP_ORDER_CLEARANCE 1.03f" in temporal
    and "glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE);" in underlay,
    "the second pass must win only against current faces that lie farther away, and leave depth alone",
)

prepared_vertices = function_body(temporal, "static void temporal_prepare_command(")
batch_view = function_body(temporal, "static void temporal_batch_view(")
present = function_body(
    temporal,
    "static int temporal_present(float alpha,int lx,int ly,int lw,int lh,uint64_t expires,TemporalBatch *batch)",
)
require(
    "glEnable(GL_DEPTH_TEST); glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE); glClearDepth(1.0);" in present
    and "glClear(GL_COLOR_BUFFER_BIT|GL_STENCIL_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);" in present
    and "glDisable(GL_DEPTH_TEST);" in present,
    "every presented frame must start from a cleared depth buffer and leave depth testing off",
)
require(
    "now->world && now->depth[k]>0.0f ? temporal_order(now->depth[k])\n"
    "                : ti<first_world ? TEMP_ORDER_FAR : TEMP_ORDER_NEAR;" in prepared_vertices,
    "a current face must carry its camera depth, the backdrop the far plane and everything else the near plane",
)
require(
    "last_world=-1;\n    for (int i=s->nc-1;i>=0 && last_world<0;--i) {" in batch_view
    and "last_world=gpu_temporal_last_ordinary_world(s->triangles,c->first_tri,c->count/3,c->supp);" in batch_view
    and "if (s_world_depth && (now->world || ti<last_world))" in prepared_vertices,
    "supplemental commands cannot extend the ordinary world's ordering boundary over the screen overlay",
)
require(
    "        gpu_temporal_lerp(&s->from[ti],now,alpha,&out);\n" in prepared_vertices
    and "            if (now->depth[k]>0.0f) v[t?23:9]=temporal_order(gpu_temporal_lerp_depth(now,&out,k));\n"
    in prepared_vertices,
    "a face between two frames must be ordered by the depth it has there, or a wall and its pieces part",
)
require(
    "            temporal_submit(s,c,s->height,scratch,split);\n"
    "            if (!temporal_expired(expires)) {\n"
    "                temporal_underlay(alpha,0);\n"
    "                underlaid=1;\n"
    in present
    and present.index("underlaid=1;")
    < present.index("s_underlay_worker.pending=TEMP_OVERLAY;")
    < present.index(
        "            }\n"
        "            if (!temporal_expired(expires)) temporal_submit(s,c,s->height,scratch+split*TEXV,c->count-split);"
    )
    < present.index("if (underlaid && s_world_depth && !temporal_expired(expires))")
    < present.index(
        "    }\n"
        "    /* Join even on expiry. The worker borrows the scene pair and the departed scratch until here. */\n"
        "    if (preparing_overlay) temporal_underlay_join();\n"
        "    if (underlaid && !temporal_expired(expires)) temporal_underlay(alpha,1);"
    )
    < present.index("if (temporal_expired(expires)) return temporal_incomplete(1);")
    < present.index("gz_begin(GZ_BETWEEN_RIMS);")
    and temporal.count("if (temporal_expired(expires)) return temporal_incomplete(1);\n    gz_begin_at(1,GZ_SHADE);")
    == 2,
    "departed faces must go under the first world face and once more over what covered them",
)
require(
    "return depth>16.0f ? 1.0f-32.0f/depth : TEMP_ORDER_NEAR;" in temporal,
    "depth order must grow with camera depth",
)

for name in ("GEO_VS", "TEX_VS"):
    require(
        shader(renderer, name).endswith("0.0, 1.0); gl_Position *= view_weight; }\\n"),
        f"{name} must end the way the presenter's ordered copy expects",
    )
require(
    "layout(location=4)" not in shader(renderer, "GEO_VS") and "layout(location=12)" not in shader(renderer, "TEX_VS"),
    "the attribute slots of the presenter's depth order must stay free in the canonical shaders",
)
require(
    "char *geo_vs=temporal_ordered_shader(GEO_VS,4), *tex_vs=temporal_ordered_shader(TEX_VS,12);" in temporal
    and "const int offsets[15]={0,2,4,8,10,12,13,14,18,19,20,22,23,24,27};" in temporal
    and "const int gs[5]={2,4,1,2,1}, go[5]={0,2,6,7,9};" in temporal,
    "the presenter must build its own shaders and feed them the depth slot of each vertex",
)
native_mesh = function_body(renderer, "static void flush_tex_batch_now(void)")
native_index = function_body(renderer, "static int native_camera_index_prepare(")
require(
    "camera_index_append(&s_camera_game_indices,s_tb,nverts,1,TEXV,view," in native_index
    and native_index.index("camera_index_append(") < native_index.index("camera_index_pack(")
    and native_mesh.index("prepared_index=native_camera_index_prepare(")
    < native_mesh.index("const int queued = page && deferred_batch_upload(page, nverts, checked_index);")
    < native_mesh.index("temporal_draw(s_tb,")
    < native_mesh.index("camera_split_batch(&s_camera_game_batch,")
    and "native_camera_same_view(&prepared_view,&view)" in native_mesh
    and "if(capture_uploads && page && g_wide_cur" in native_mesh
    and "tex_batch_by_depth(vertices, nverts, semi,indexed,depth_first)" in native_mesh
    and "camera_split_batch(&s_camera_between_batch,vertices" in temporal
    and "s_temp_view_horizon,s_temp_curr.focal_x,s_temp_curr.focal_y" in temporal
    and "picture->camera_mode = view.mode;" in renderer,
    "both displays split the presented curves, not the canonical draw or the matcher's source geometry",
)
stream_write = function_body(renderer, "static int native_stream_write(")
stream_advance = function_body(renderer, "static void native_stream_advance(")
stream_retire = function_body(renderer, "static void native_stream_retire(")
require(
    "prepared_index!=1 || !index_draw.count || index_offset>=0" in native_mesh
    and "s_camera_game_indices.index_offset+=(size_t)*stream_offset;" in native_index
    and "batch->stream_offset=allow_stream ? native_stream_write(" in renderer
    and "if (!--region->references) native_stream_retire(region);" in renderer
    and stream_retire.index("region->references") < stream_retire.index("p_glFenceSync(")
    and "if (!region->fence) native_stream_disable();" in stream_retire
    and "native_stream_disable();" in stream_advance
    and "wide_transfer_ready();" in function_body(renderer, "static void native_stream_disable(")
    and stream_write.index("s_native_stream.regions[s_native_stream.slot].submitted") < stream_write.index("memcpy(")
    and stream_advance.index("if (region->references) continue;")
    < stream_advance.index("p_glClientWaitSync(region->fence,0,0)")
    < stream_advance.index("status!=PSXGL_ALREADY_SIGNALED && status!=PSXGL_CONDITION_SATISFIED")
    < stream_advance.index("*region=(NativeRegion){0};"),
    "native mapped geometry cannot overwrite deferred draws or reuse a region before its fence signals",
)
indexed_scene = function_body(temporal, "static int temporal_build_indices(")
index_upload = function_body(temporal, "static void temporal_index_upload(")
vertex_upload = function_body(temporal, "static int temporal_upload_scene_vertices(")
upload_context = function_body(temporal, "static int temporal_upload_context_ready(")
validate_upload = function_body(temporal, "static void temporal_validate_scene_upload(")
require(
    index_upload.count("p_glBufferData(") == 1
    and indexed_scene.index("camera_index_append(") < indexed_scene.index("camera_index_pack(")
    and "p_glBufferData(" not in indexed_scene
    and indexed_scene.index("if (early) return -1;") < indexed_scene.index("temporal_static_index_prepare(")
    and "wide_transfer_succeeded()" not in index_upload + vertex_upload
    and present.index("if (batch->indexed<0)")
    < present.index("if (index_bytes) temporal_index_upload(index_bytes);")
    < present.index("s_temp_stream_active = temporal_upload_scene_vertices(s);")
    < present.index("temporal_validate_scene_upload(s,index_bytes);")
    < present.index("temporal_submit(")
    and upload_context.index("if (wide_transfer_ready()) return 1;")
    < upload_context.index("s_temp_camera_active=0;")
    < upload_context.index("s_temp_stream_active=0;")
    < upload_context.index("s_temp_camera_failed=1;")
    < upload_context.index("s_temp_stream_failed=1;")
    < upload_context.index("camera_index_release(&s_camera_between_indices);")
    < upload_context.index("return 0;")
    and validate_upload.index("if (!index_bytes && !s_temp_stream_active) return;")
    < validate_upload.index("if (wide_transfer_succeeded()) return;")
    < validate_upload.index("if (!temporal_upload_context_ready()) return;")
    < validate_upload.index("s_temp_stream_active=0;")
    < validate_upload.index("if (!index_bytes)")
    < validate_upload.index("temporal_index_upload(index_bytes);")
    < validate_upload.index("s_temp_camera_active=wide_transfer_succeeded();")
    < validate_upload.index("if (!s_temp_camera_active) {")
    < validate_upload.rindex("if (!temporal_upload_context_ready()) return;")
    < validate_upload.index("s_temp_camera_failed=1;")
    < validate_upload.index("camera_index_release(&s_camera_between_indices);")
    < validate_upload.index("s_temp_stream_active=temporal_upload_scene_vertices(scene);")
    < validate_upload.index(
        "if (s_temp_stream_active && !wide_transfer_succeeded()) {\n        s_temp_stream_active=0;\n        s_temp_stream_failed=1;"
    )
    < validate_upload.index("temporal_upload_context_ready();")
    and "if(split<0){camera_index_release(&s_camera_between_indices);return 0;}" in indexed_scene
    and "camera_index_release(&s_camera_game_indices);\n    return -1;" in native_index
    and "if(!queued && prepared_index>=0)" in native_mesh
    and "count==c->count && vertices==(const float *)s_temp_prepared.data+" in temporal
    and "if(indexed)p_glBindVertexArray(indexed->buffer==&s_temp_static_indices?s_temp_static_camera_vao:" in temporal
    and "indexed->buffer==&s_temp_under_indices?s_temp_departed_stream.draw_vao:s_temp_current_stream.draw_vao);"
    in temporal
    and "const size_t index_bytes=s_temp_camera_active ? batch->bytes : 0;" in present
    and "s_temp_stream_active = 0;\n    s_temp_camera_active=0;" in temporal
    and "tex_batch_draw_passes(nverts, semi,NULL);" in native_mesh,
    "current and departed commands retain distinct checked index streams and never change the canonical draw",
)

require(
    "s_temp_view_horizon=gpu_scene_horizon(s_temp_prev.active && s_temp_prev.camera_mode==s->camera_mode," in temporal
    and "s_temp_view_horizon" not in function_body(temporal, "static void temporal_underlay(float alpha,int covered)")
    and "s_temp_view_horizon - 120.0f," in temporal,
    "current and departed faces share one intermediate lens even when the sky's source shift changes",
)

under_indices = function_body(temporal, "static int temporal_underlay_index_prepare(")
stream_write = function_body(temporal, "static int temporal_index_stream_write(")
draw_ready = function_body(renderer, "static int interp_draw_available(")
submit_picture = function_body(renderer, "static void interp_submit_picture(")
require(
    stream_write.index("stream->draw_vao=fallback;")
    < stream_write.index("bytes>stream->capacity || stream->used>=TEMP_INDEX_PHASES")
    < stream_write.index("memcpy(slice->mapping,data,bytes);")
    < stream_write.index("stream->draw_vao=slice->vao;")
    and submit_picture.index("s_interp_quarter_capture = shown == 0.5f ? s_interp_first_optional : 0;")
    < submit_picture.index("s_interp_quarter_fence = s_interp_quarter_capture ? s_interp_draw_fence : NULL;")
    < submit_picture.index("if (s_interp_draw_fence && !s_interp_quarter_fence) p_glDeleteSync(s_interp_draw_fence);")
    and draw_ready.index("if (!interp_fence_signaled(status))")
    < draw_ready.index("status != 0x911B")
    < draw_ready.index("s_interp_quarter_capture != capture")
    < draw_ready.index("plan->slots != 4 || plan->extra != 3")
    < draw_ready.index("s_temp_current_stream.used >= TEMP_INDEX_PHASES")
    < draw_ready.index("s_temp_departed_stream.used >= TEMP_INDEX_PHASES")
    < draw_ready.index("return interp_fence_signaled(interp_fence_status(s_interp_quarter_fence));")
    < draw_ready.index("s_temp_current_stream.used=s_temp_departed_stream.used=0;")
    and "(!follow && !interp_draw_available(&plan, capture, window))" in renderer
    and "p_glBindVertexArray(s_temp_departed_stream.draw_vao);" in temporal,
    "persistent geometry is immutable until the presenter observes completion and keeps a streaming fallback",
)
packed = function_body(temporal, "static void temporal_pack_underlay(")
require(
    under_indices.index("camera_index_append(") < under_indices.index("camera_index_pack(")
    and "p_gl" not in under_indices + packed
    and "temporal_departed_command(p,s,i,batch->alpha,0,vertices)" in packed
    and "temporal_departed_command(p,s,i,alpha,covered,batch)" in underlay
    and "packed->valid && packed->alpha==alpha" in underlay
    and present.index("temporal_underlay_dispatch(alpha)")
    < present.index("temporal_prepare_batch(")
    < present.index("temporal_underlay_join()")
    < present.index("temporal_underlay(alpha,0);")
    and "wide_transfer_succeeded()" not in under_indices
    and underlay.index("temporal_underlay_index_prepare(p,s,&index_bytes);")
    < underlay.index("p_glBufferData(")
    < underlay.index("if ((index_bytes || used) && !wide_transfer_succeeded())")
    < underlay.index("temporal_upload_context_ready();")
    < underlay.index("if (index_bytes) camera_index_release(&s_temp_under_indices);")
    < underlay.rindex("s_temp_under_camera_active=0;")
    < underlay.rindex("goto draw_commands;")
    < underlay.index("s_temp_under_index_bytes+=index_bytes;")
    < underlay.index("s_temp_under_cached=1;")
    and "if(split<0){camera_index_release(&s_temp_under_indices);return 0;}" in under_indices
    and "if(!range.count || !p->commands[i].textured)continue;" in under_indices
    and "s_temp_under_camera_active=temporal_underlay_index_prepare(p,s,&index_bytes);" in underlay
    and "s_temp_under_cached=0;s_temp_under_camera_active=0;" in present
    and "first_vertex==range.first && count==range.count && vertices==s_temp_under_vertices+" in temporal,
    "the exact split of the departed underlay is shared only within the same prepared alpha and range",
)
probe = function_body(temporal, "static int temporal_restore_probe(")
visibility = temporal[
    temporal.index("static GLuint temporal_visibility_init(") : temporal.index("static int temporal_worker_init(")
]
require(
    'if (automatic ? opt!=NULL : (!opt || strcmp(opt,"2")!=0)) return 0;' in visibility
    and "if (!s_camera_index_enabled || !p_glGenQueries" in visibility
    and "s_temp_tex_prog==s_temp_visibility.program" in probe
    and "s_temp_visibility.automatic && (p->scale<4 || s_temp_damage_clip.set)" in probe
    and "s_temp_visibility.begin(s_temp_visibility.id,TEMP_QUERY_WAIT);" in visibility
    and "s_temp_visibility.end();" in visibility
    and "if(u_semipass==5)" in visibility
    and "gl_SampleMask[0]=-1;" in visibility
    and "if (!wide_transfer_succeeded() || bits<1) return 0;" in visibility
    and "if (!s_temp_tex_prog && marked_fs) s_temp_tex_prog=temporal_visibility_init(" in temporal
    and probe.index("p_glUniform1i(u->pass,5);")
    < probe.index("DEPTH_RESTORE_PASS")
    < probe.index("p_glBeginQuery(TEMP_ANY_SAMPLES,query);")
    < probe.index("camera_draw_elements(&s_temp_under_indices")
    < probe.index("glDrawArrays(GL_TRIANGLES,range.first,range.count)")
    < probe.index("p_glEndQuery(TEMP_ANY_SAMPLES);")
    < probe.index("p_glUniform1i(u->pass,0);")
    < probe.index("if (!wide_transfer_succeeded()) return 0;", probe.index("p_glEndQuery("))
    < probe.index("s_temp_visibility.begin(query,TEMP_QUERY_WAIT);")
    < probe.index("return wide_transfer_succeeded();")
    and "glGetQueryObject" not in probe
    and underlay.index("temporal_restore_probe(p,s->height)")
    < underlay.index("temporal_draw_underlay_ranges(p,s->height)")
    < underlay.index("if (probe && s_temp_visibility.id) s_temp_visibility.end();")
    < underlay.index("goto finish;"),
    "only the current query gates the cached restore, without a CPU wait for its result",
)
choice = function_body(temporal, "static GLuint temporal_restore_query(")
selection = function_body(temporal, "static int temporal_restore_faces_begin(")
positions = function_body(temporal, "static void temporal_restore_positions(")
restore_draw = function_body(temporal, "static void temporal_restore_draw(")
require(
    'const char *position = "gl_Position";' in renderer
    and "s_restore_faces.capture" in visibility
    and "wide_transfer_succeeded() && outputs==1" in visibility
    and positions.index("p_glUseProgram(s_temp_tex_prog);")
    < positions.index("faces->begin(GL_TRIANGLES);")
    < positions.index("camera_draw_elements(indices, GL_TRIANGLES, 0, count);")
    < positions.index("faces->end();")
    < positions.index("glDisable(TEMP_RASTERIZER_DISCARD);")
    < positions.index("glDrawArrays(GL_TRIANGLES, 0, count);")
    and "*upload=(bytes+3) & ~(size_t)3;" in function_body(temporal, "static int temporal_underlay_index_prepare(")
    and choice.index("GL_QUERY_RESULT_AVAILABLE")
    < choice.index("if (ready) p_glGetQueryObjectiv(query, GL_QUERY_RESULT,")
    and probe.index("query = temporal_restore_query(query)") < probe.index("p_glBeginQuery(TEMP_ANY_SAMPLES,query);")
    and "layout(early_fragment_tests) in;" in temporal
    and "indices[j]=original(j);" in temporal
    and selection.index("temporal_restore_positions(scene, indices, -1.0f)")
    < selection.index("faces->barrier(TEMP_STORAGE_BARRIER);")
    < selection.index("temporal_restore_positions(scene, indices, DEPTH_RESTORE_PASS)")
    < selection.index("TEMP_STORAGE_BARRIER | TEMP_ELEMENT_BARRIER | TEMP_BUFFER_UPDATE_BARRIER")
    < selection.index("p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER, faces->output);")
    and "draw->buffer == &s_temp_under_indices" in restore_draw
    and "camera_draw_arrays(draw, GL_TRIANGLES, first, count);" in restore_draw
    and "p_glBindBuffer(PSXGL_ELEMENT_ARRAY_BUFFER, s_restore_faces.source);"
    in function_body(temporal, "static void temporal_restore_faces_end("),
    "GPU face selection preserves both clip rules and the original order, with ordinary draws for unindexed ranges",
)
require(
    "atomicOr(visible,1u)" in temporal
    and "gl_ClipDistance[0]" in temporal
    and "const GLuint zero=0;" in function_body(temporal, "static int temporal_probe_reset(")
    and "s_temp_tex_prog=marked_fs ? temporal_probe_init(" in temporal
    and "p_glUseProgram(s_temp_tex_prog);" in probe
    and "p_glUniform1i(s_temp_probe.enabled,2);" in probe
    and "p_glTextureBarrier();" in probe
    and "s_temp_samples>=2" in probe
    and "!temporal_probe_reset()" in probe
    and "glDepthMask(GL_FALSE);glDepthFunc(GL_LESS);" in probe
    and "DEPTH_RESTORE_PASS" in probe
    and probe.index("camera_draw_elements(&s_temp_under_indices")
    < probe.index("glDrawArrays(GL_TRIANGLES,range.first,range.count)")
    < probe.index("s_temp_probe.barrier(")
    < probe.index("p_glUniform1i(s_temp_probe.enabled,0);")
    < probe.index("if(!wide_transfer_succeeded())return 0;")
    < probe.index("p_glUniform1i(s_temp_probe.enabled,1);")
    and underlay.index("temporal_restore_probe(p,s->height)")
    < underlay.index("temporal_draw_underlay_ranges(p,s->height)")
    < underlay.index("glDisable(0x3000")
    < underlay.index("p_glUniform1i(s_temp_probe.enabled,0);"),
    "only the cached depth restore can use a complete, read-only visibility probe with both kinds of draws",
)
tile_pass = function_body(temporal, "static void temporal_restore_tiles_begin(")
require(
    "if (probe && s_temp_visibility.automatic && !temporal_restore_faces_begin(p)) temporal_restore_tiles_begin();"
    in underlay
    and underlay.index("temporal_restore_tiles_begin();")
    < underlay.index("temporal_draw_underlay_ranges(p,s->height);")
    < underlay.index("temporal_restore_faces_end();")
    < underlay.index("if (s_restore_tiles.active) temporal_restore_tiles_end();")
    and "s_temp_samples>=2 || s_temp_damage_clip.set" in tile_pass
    and "farthest>=0.99999" in temporal
    and "texelFetch(u_scene_depth,ivec2(gl_FragCoord.xy)/4,0)" in temporal
    and tile_pass.index("p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_restore_tiles.fbo);")
    < tile_pass.index("glBindTexture(GL_TEXTURE_2D,s_temp_depth);")
    < tile_pass.index("glDrawArrays(GL_TRIANGLES,0,3);")
    < tile_pass.index("p_glBindFramebuffer(PSXGL_FRAMEBUFFER,s_temp_fbo);")
    < tile_pass.index("glViewport(0,0,width,VRAM_H*s_temp_scale);")
    < tile_pass.index("glEnable(GL_DEPTH_TEST);")
    < tile_pass.index("glEnable(GL_SCISSOR_TEST);")
    < tile_pass.index("p_glUniform1i(s_restore_tiles.enabled,1);")
    < tile_pass.index("s_restore_tiles.active=wide_transfer_succeeded();")
    < tile_pass.index("if (!s_restore_tiles.active) temporal_restore_tiles_end();")
    and "p_glUniform1i(s_restore_tiles.enabled,0);"
    in function_body(temporal, "static void temporal_restore_tiles_end("),
    "restore uses one immutable depth mask for both passes and releases it on setup failure",
)
require(
    "s_temp_restore_tag_seen=0; temporal_underlay(alpha,0);" in present
    and "can_tag=v[19]>1.5f && v[19]<=5.5f && v[23]>-0.9999f && v[23]<0.9999f;" in temporal
    and "if(can_tag){temporal_restore_draw(indexed,first,count);s_temp_restore_tag_seen=1;}" in temporal
    and "if (s_temp_restore_tag_seen) {" in temporal
    and "const int fast=!s_restore_faces.source && !s_restore_tiles.active && s_temp_restore_prog && temporal_compact_depth();"
    in temporal
    and temporal.index("if (s_temp_restore_tag_seen) {")
    < temporal.index("p_glUseProgram(s_temp_restore_prog);")
    < temporal.index("p_glUniform4f(s_temp_restore_uniforms.options,0,0,s->tint,-1.0f);")
    < temporal.index(
        "temporal_restore_draw(indexed,first,count);", temporal.index("p_glUseProgram(s_temp_restore_prog);")
    )
    < temporal.index("if (fast) p_glUseProgram(s_temp_tex_prog);")
    < temporal.index("} else if(s_interp_diag)++s_temp_restore_depth_skipped;"),
    "a clipped tag draw cannot set the restore stencil or make the depth draw useful before any valid tag",
)
require(
    "s_temp_partial_base.capture==s_interp_captures && s_temp_partial_base.scene==s_temp_published" in present
    and "s_temp_partial_base.fbo==s_temp_fbo && s_temp_partial_base.color==retained->color" in present
    and "s_temp_partial_base.damage.left==damage.left && s_temp_partial_base.damage.right==damage.right" in present
    and "s_temp_partial_base.damage.top==damage.top && s_temp_partial_base.damage.bottom==damage.bottom" in present
    and "if(!reuse_base)glClear(GL_COLOR_BUFFER_BIT|GL_STENCIL_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);" in present
    and "if (reuse_base || temporal_copy_retained(retained))" in present
    and "s_temp_partial_base.error_revision==partial_error_revision" in present
    and "if(partial_draw && wide_transfer_succeeded() && atomic_load(&s_wide_error_revision)==partial_error_revision)"
    in present
    and "if(error!=GL_NO_ERROR)atomic_fetch_add(&s_wide_error_revision,1);" in renderer
    and "s_temp_damage_clip.set=0;s_temp_partial_base.valid=0;" in temporal,
    "only the checked retained exterior of the exact same picture and damage survives another partial phase",
)

capture = function_body(renderer, "static int interp_capture(GLuint fbo, int x, int y, int w, int h,")
require(
    "temporal_prepare(fbo, y, w, h);" in capture
    and capture.index("    } else if (s_interp_blend_mode == 2 && !under_lock && !outstanding) {")
    < capture.index("    SDL_LockMutex(s_interp_mutex);\n    const uint64_t locked"),
    "a capture must match its scene before it takes the presenter's lock",
)
publish = function_body(temporal, "static void temporal_publish(GLuint fbo, int y, int h)")
require(
    "if (!s_temp_curr.matched_previous) s_temp_prev.ddgi.valid=0;" in publish,
    "a newly matched scene cannot bring a superseded lighting bank back as its previous frame",
)
require(
    "gpu_temporal_match(" not in publish and "gpu_temporal_mesh_prepare_scene(" not in publish,
    "under the lock a scene is only rotated in",
)
matching = function_body(temporal, "static void temporal_match_scene(TemporalScene *s, const TemporalAgainst *a)")
against = function_body(
    temporal, "static void temporal_against(const TemporalScene *s, int w, int h, TemporalAgainst *a)"
)
require(
    "&s->mesh_stats,s->start,s->gone_to,s->gone," in matching
    and "s_temp_prev" not in matching
    and "s_temp_curr" not in matching
    and "        s->camera=a->camera;" in matching
    and "        s_temp_camera.inliers=0;" not in matching
    and "a->triangles=s_temp_curr.triangles; a->nt=s_temp_curr.nt;" in against
    and "    a->camera=s_temp_camera;" in against
    and "        s_temp_curr.start=s->start; s_temp_curr.gone_to=s->gone_to; s_temp_curr.gone=s->gone;" in publish
    and "        s_temp_camera=s->camera;" in publish
    and "        memset(&s->camera,0,sizeof(s->camera));\n        memset(&s->onward,0,sizeof(s->onward));\n"
    in matching,
    "matching writes the camera and departures into the builder, and publication moves them into the display history",
)
require(
    "psx_game_draw_heading(top) + 1" in read("src/game/render/night_sky_gl.inc")
    and "sky.draw_heading = v[17];" in read("psxrecomp/runtime/src/gpu_gl_render_thread.c.inc")
    and "s_temp_curr.night_view.draw_heading && s->night_view.draw_heading" in against
    and "a->ok=gpu_temporal_yaw_interval_safe(" in against
    and "gpu_temporal_yaw_quarters_safe(before,after,w,s->focal_x)" in against
    and "!s->onward_ok || !s->source_matched || s->camera.stationary" in matching
    and "s->bounded_turn && alpha!=1.0f && !(alpha>=0.25f && alpha<=0.75f)" in present
    and "if (a->ok) {" in matching,
    "the drawn heading follows both render paths and unsafe angular intervals skip geometry matching",
)
job = function_body(renderer, "static void interp_match_job(const InterpMatchJob *job)")
post = function_body(
    renderer,
    "static void interp_match_post(TemporalScene *scene, GLuint fbo, int y, int w, int h, int dst, int linear,",
)
release = function_body(renderer, "static void interp_match_release(void)")
builder = function_body(temporal, "static TemporalScene *temporal_builder(GLuint fbo, int y, int h)")
reset = function_body(temporal, "static void temporal_reset(void)")
begin = function_body(temporal, "static void temporal_begin(GLuint fbo, int y, int h, uint16_t color,")
require(
    job.index("    temporal_match_scene(job->scene, &job->against);") < job.index("    SDL_LockMutex(s_interp_mutex);")
    and job.index("while (s_match_run && s_match_snapshot == MATCH_SNAPSHOT_PENDING)")
    < job.index("SDL_LockMutex(s_interp_mutex);")
    and "const int valid = submitted && job->generation == s_temp_generation;" in job
    and "psx_temporal_scene_finish(&s_temp_publication, s_interp_captures, job->capture, valid && !late)" in job
    and "    temporal_against(scene, w, h, &job.against);\n    job.generation = s_temp_generation;\n" in post
    and post.index("s_temp_held[slot] = 1;")
    < post.index("s_ddgi_matching = scene;")
    < post.index("SDL_LockMutex(s_match_mutex);")
    and job.index("temporal_publish(job->fbo, job->y, job->h);")
    < job.index("s_ddgi_matching = NULL;")
    < job.index("SDL_UnlockMutex(s_interp_mutex);")
    and "    s_match_snapshot = MATCH_SNAPSHOT_PENDING;" in post
    and capture.index("    if (s_match_thread && s_script.pictures) interp_match_wait();")
    < capture.index("    if (apart && !outstanding) {\n        scene = temporal_prepare_scene")
    < capture.index("    SDL_LockMutex(s_interp_mutex);\n    const uint64_t locked")
    and capture.count("ready = s_interp_valid >= 2;") == 2
    and capture.index("if (s_interp_draw_fence) gz_wait(0, s_interp_draw_fence);")
    < capture.index("interp_match_release();")
    < capture.index("s_match_retired = (int)(scene - s_temp_build);")
    and "if (!outstanding) {\n        if (s_interp_draw_fence)" in capture
    and capture.index("s_temp_publication.pending = s_interp_native_pending.capture;")
    < capture.index("interp_match_snapshot(MATCH_SNAPSHOT_SUBMITTED);")
    and capture.index("if (outstanding) interp_activate_native(1);")
    < capture.index("else if (s_interp_valid >= 2) dst = 3 - s_interp_prev - s_interp_cur;")
    and "psx_temporal_native_due(s_interp_valid, job->presented, s_interp_duration," in job
    and "interp_activate_native(late);" in job
    and "a->ok=psx_temporal_scene_current(&s_temp_publication,s_interp_captures) &&" in against
    and "    s_temp_held[s_match_retired] = 0;\n" in release
    and "if (!s_temp_held[i] && fbo && s->capture_fbo==fbo && s->active &&" in builder
    and "        if (!s_temp_held[i]) { s_temp_build[i].active = 0; s_temp_build[i].capture_fbo=0; }\n" in reset
    and "    ++s_temp_generation;\n" in reset
    and begin.count("!s_temp_held[i]") == 3
    and "    else if (s_interp_valid >= 2) dst = 3 - s_interp_prev - s_interp_cur;\n" in capture,
    "the matching thread waits for the snapshot submission and publishes under the lock unless a reset came between, "
    "scripted captures wait for their matching pairs, live captures publish native pictures independently, and a held "
    "scene survives until the job and its last draw fence have both retired",
)
picture_copy = function_body(renderer, "static int interp_picture_copy(")
picture_fence = function_body(renderer, "static int interp_picture_fence(")
wide_present = function_body(
    renderer, "int gl_renderer_present_wide_fbo(int disp_x, int disp_y, int disp_h, int linear) {"
)
require(
    "lighting_pending = rth_replaying() && s_match_thread && temporal_recording()" in wide_present
    and "!s_script.pictures && s_ddgi_ready && ddgi_wanted()" in wide_present
    and wide_present.count("if (lighting_pending) wide_present_lighting(disp_y, disp_h);") == 2
    and "lighting_pending = full_world" not in wide_present,
    "lighting can overlap live matching after switching to native VRAM and runs on both capture failure paths",
)
require(
    capture.index("SDL_UnlockMutex(s_interp_mutex);\n\n    InterpPicture *picture")
    < capture.index("int copied = restored && interp_picture_copy(")
    < capture.rindex("SDL_LockMutex(s_interp_mutex);")
    and capture.index("if (matching) interp_match_post(")
    < capture.index("wide_present_lighting(y, h);")
    < capture.index("int copied = restored && interp_picture_copy(")
    < capture.index("scene->ddgi = picture->lighting;")
    < capture.index("interp_match_snapshot(MATCH_SNAPSHOT_SUBMITTED);")
    and capture.index("copied = interp_picture_fence(")
    < capture.index("copied = wide_remember_capture(")
    < capture.index("interp_match_snapshot(MATCH_SNAPSHOT_SUBMITTED);")
    and capture.index("interp_match_snapshot(MATCH_SNAPSHOT_CANCELED);")
    < capture.index("            interp_match_wait();")
    < capture.index("s_temp_held[scene - s_temp_build] = 0;")
    and capture.index("copied = interp_picture_fence(") < capture.index("interp_capture_published(dst,")
    and capture.index("picture->lighting = s_ddgi_frame_now;") < capture.index("copied = interp_picture_fence(")
    and picture_fence.index("p_glFenceSync(") < picture_fence.index("if (checked && !wide_transfer_succeeded())")
    and "return !checked || wide_transfer_succeeded();" in picture_fence
    and picture_copy.index("gz_wait(0, p->sampled);") < picture_copy.index("p_glBlitFramebuffer(")
    and picture_copy.index("p_glBlitFramebuffer(") < picture_copy.index("const int copied = wide_transfer_succeeded();")
    and "    if (copied) p->has_depth = depth;\n    return copied;\n" in picture_copy
    and "GL_COLOR_BUFFER_BIT | (depth ? GL_DEPTH_BUFFER_BIT : 0)" in picture_copy,
    "snapshot the color and depth before publication without holding the present lock during the copy",
)
reset_wrapper = function_body(renderer, "static void interp_reset_history(void) {")
suspend = function_body(renderer, "static void interp_set_suspended(SDL_atomic_t *reason, int suspended) {")
setter = function_body(renderer, "void gl_renderer_set_interpolation(int enabled, double host_hz, double target_hz,")
loop = function_body(renderer, "static int interp_thread_main(void *opaque) {")
iteration = loop[loop.index("while (SDL_AtomicGet(&s_interp_thread_run)) {") :]
require(
    all(
        body.index("    interp_match_wait();\n") < body.index("SDL_LockMutex(s_interp_mutex);")
        for body in (reset_wrapper, suspend, setter)
    )
    and iteration.index("SDL_LockMutex(s_interp_mutex);")
    < iteration.index("const int diag = s_interp_diag;")
    < iteration.index("SDL_UnlockMutex(s_interp_mutex);")
    and "            if (diag && !s_interp_settle)\n" in loop,
    "a history reset waits for the matching thread before it takes the present mutex, so a captured frame is published "
    "before the reset clears it, and the presenter reads the diagnostics switch under the mutex",
)
require(
    loop.index("const uint64_t generation = s_temp_generation;")
    < loop.index("(void)psx_host_wait_until(wake_at, freq, period);")
    < loop.index("const int timing_current = generation == s_temp_generation")
    < loop.index("presented = interp_present(freq, period, deadline, &retry, &paced_wait);")
    and "if (!timing_current) retry = deadline = clock_period = 0;" in loop
    and "clock_generation != generation || clock_period != period || clock_geometry != geometry" in loop
    and loop.index("retry >= deadline + slack") < loop.index("(void)psx_host_wait_until(wake_at, freq, period);"),
    "the output clock rejects a pending slot after a reset, rate change or mode change",
)
stop = function_body(renderer, "void gl_renderer_shutdown(void)")
require(
    stop.index("    interp_match_stop();\n") < stop.index("        temporal_release(context_current);\n")
    and stop.index("        SDL_WaitThread(s_interp_thread, NULL);\n") < stop.index("    interp_match_stop();\n"),
    "the matching thread stops before the scenes it may hold are freed",
)

quad_draw = function_body(
    renderer,
    "static float interp_draw_quad(TemporalBatch *batch, float alpha, int image, int native, uint64_t deadline, uint64_t expires, int lx, int ly, int lw, int lh) {",
)
require(
    "temporal_dump_alpha(" not in present
    and quad_draw.index("temporal_verify_endpoint(lx, ly, lw, lh);")
    < quad_draw.index("alpha = temporal_dump_alpha(alpha);"),
    "the debug alpha pin must not reach the endpoint check, which renders alpha 1 through temporal_present",
)
require(
    "if (!native) alpha = temporal_dump_alpha(alpha);" in quad_draw
    and "if (scene_current && s_interp_valid >= 2 && !native && alpha < 1.0f &&\n"
    "            (!deadline || psx_live_presentation_optional_on_time(SDL_GetPerformanceCounter(), deadline))) {\n"
    "            const int rendered = temporal_present(alpha, lx, ly, lw, lh, expires, batch);\n"
    "            if (rendered < 0 || temporal_expired(expires)) return -1.0f;"
    in quad_draw
    and quad_draw.index("s_ddgi_probe_receipt[1].mode = 2;")
    < quad_draw.index("return alpha;")
    < quad_draw.index("alpha = 1.0f; /* Unsafe/incomplete geometry")
    and quad_draw.rstrip().endswith("    return alpha;\n}"),
    "a present must report the alpha of the picture it drew, 1 after a fallback to the current frame",
)
swap_wait = function_body(renderer, "static uint64_t interp_wait_for_swap(")
require(
    "if (last_optional)" in swap_wait
    and "if (start >= target) return 0;" in swap_wait
    and "if (target - start <= freq / 1000u)" in swap_wait
    and "SDL_CPUPauseInstruction();" in swap_wait
    and "return psx_host_wait_until(target, freq, period);" in swap_wait,
    "only the last optional phase may poll for at most a millisecond before the checked swap",
)
presented = function_body(
    renderer,
    "static int interp_present(uint64_t freq, uint64_t period, uint64_t deadline, uint64_t *retry, uint64_t *paced_wait) {",
)
require(
    presented.index("if (s_interp_direct_pending || !s_interp_valid) return 0;")
    < presented.index("psx_shown_script_step(")
    and "s_interp_valid, &scripted);" in presented
    and "s_interp_valid < 2 && (!s_interp_direct_cycle || s_interp_picture[s_interp_cur].cycle != s_interp_direct_cycle)"
    in presented
    and "s_interp_picture[s_interp_prev].cycle <= s_interp_direct_cycle" in presented
    and "const int room = now < prepare_deadline" in presented
    and "psx_temporal_native_due(s_interp_valid, s_interp_native_pending.presented, s_interp_duration, now, deadline)"
    in presented
    and "!native && !deadline && s_interp_valid >= 2) temporal_verify_endpoint(" in quad_draw
    and renderer.count(
        "    const int swapped = gl_window_swap(&s_game_clock, &finished);\n"
        "    latency_ring_mark(LAT_SWAP_END);\n    interp_direct_presented(ww, wh, swapped, finished);"
    )
    == 4,
    "live mode keeps the directly presented endpoint and checks the optional deadline again after a retry",
)
require(
    presented.index("pending.deadline = 0;")
    < presented.index("TemporalBatch batch={0};")
    < presented.index("psx_live_follow_draw(&plan, capture, s_interp_first_optional)")
    < presented.index("psx_live_presentation_fit(&plan, alpha, window, period, slack, follow)")
    < presented.index("retry_deadline == deadline && pending.capture == capture")
    < presented.index("pending.generation == s_temp_generation && pending.scene == s_temp_published")
    < presented.index("pending.slots == plan.slots;")
    < presented.index("same_retry && pending.batch.alpha == (float)a")
    < presented.index("batch = pending.batch;")
    < presented.index("temporal_prepare_batch(&s_temp_curr,")
    < presented.index("!interp_copy_available(&s_interp_picture[s_interp_cur])")
    < presented.index("!follow && !interp_draw_available(&plan, capture, window)")
    < presented.index("psx_live_presentation_retry(SDL_GetPerformanceCounter(),")
    < presented.index("if (*retry) {")
    < presented.index("if (batch.prepared) {")
    < presented.index("pending.batch = batch;")
    < presented.index(
        "if (a<1.0 && window!=UINT64_MAX)\n"
        "                a=psx_live_presentation_after_poll((float)a,SDL_GetPerformanceCounter(),expires,freq);"
    )
    < presented.index("psx_live_pair_can_replan(&plan, window, period, slack)")
    < presented.index("s_interp_schedule = plan;")
    < presented.index("interp_draw_quad(&batch,")
    and present.index("if (batch->alpha!=alpha) *batch=(TemporalBatch){0};")
    < present.index("if (!batch->prepared) temporal_prepare_batch("),
    "only an identical retry borrows staging and still rechecks both fences, time and alpha",
)
require(
    "const uint64_t draw_limit = window == UINT64_MAX ? expires : swap_target;" in presented
    and "float shown = interp_draw_quad(&batch, (float)a, image, native, draw_limit, optional_expires, lx, ly, lw, lh);"
    in presented
    and "const int optional = scheduled && a < 1.0;" in presented
    and "const uint64_t optional_expires = optional ? expires : 0;" in presented
    and "optional_expires, &receipt.before_swap" in presented
    and "const double phase = (double)capture + shown;" in presented,
    "the pacing report must take its phase from the alpha that was drawn, not from the alpha asked for",
)
require(
    "psx_live_presentation_slot_after_swap(deadline, s_interp_swap_at, period, slack)" in presented
    and "const uint64_t window = psx_live_presentation_window(" in presented
    and "swap_target + psx_live_presentation_grace(window, period, slack)" in presented
    and "window > slack" in presented
    and "s_present_clock.known && s_present_clock.interval > 0" in presented
    and "const uint64_t prepare_deadline = scheduled && expires > cost ?" in presented
    and "window != UINT64_MAX && expires - cost > swap_target ? swap_target : expires - cost" in presented
    and "deadline >= s_interp_start && deadline - s_interp_start < s_interp_duration" in presented
    and "a < 1.0 && ((rt_running() && rt_frames_ahead())" in presented
    and "const int dump_pending = (scheduled || directly_shown) && shown_dump_readback_pending();" in presented
    and "!dump_pending && !shown_snapshot_pending(0);" in presented
    and "!shown_snapshot_pending(!advancing)" in presented
    and "advancing && !paused && !directly_shown && s_interp_duration > period" in presented
    and presented.index("s_interp_native_pending.capture == capture + 1u && !shown_snapshot_pending(1)")
    < presented.index("psx_live_presentation_window(period, next, interval, deadline,")
    < presented.index("psx_live_successor_retry(now, swap_target, cost, grace, freq)")
    < presented.index("s_interp_shown_layer == s_layer_generation && !shown_snapshot_pending(!advancing)")
    and "psx_live_presentation_retry(now, prepare_deadline, predicted, freq / 2000u + 1u)" in presented
    and "psx_live_presentation_next_slot(deadline, now, last_swap, period, lead, slack)" in loop
    and "native_deadline" not in presented
    and presented.count("interp_window(ww, wh, lx, ly, lw, lh);") == 1
    and presented.index("interp_draw_quad(")
    < presented.index("optional_expires && (shown < 0.0f || temporal_expired(optional_expires))) {")
    < presented.index(
        "if (defer_log) *paced_wait += interp_wait_for_swap(swap_target, freq, period, "
        "optional && window <= period + slack);"
    )
    < presented.index("const int accepted = gl_window_swap_timed_checked(&s_present_clock, &swapped,")
    < presented.index("s_interp_swap_at = swapped;")
    < presented.index("shown_log_picture(1, shown, ww, wh, receipt.before_swap, log_session);"),
    "live geometry prepares within a fixed output slot, drops expired optional work and never compresses the next gap",
)
require(
    presented.index("? shown_log_session() : 0;")
    < presented.index("const int accepted = gl_window_swap_timed_checked(&s_present_clock, &swapped,"),
    "a delayed log write belongs to the recording that accepted the picture before swap",
)
record_prepare = function_body(renderer, "static void pres_prepare_record(")
record_swap = function_body(renderer, "static void interp_prepare_swap(void *opaque) {")
swap_checked = function_body(swap_source, "static int gl_window_swap_timed_checked(")
require(
    record_prepare.count("glReadPixels(") == 2
    and record_prepare.index("if (!probe_pixels) return;")
    < record_prepare.index("GL_PIXEL_PACK_BUFFER_BINDING")
    < record_prepare.index("GL_PACK_SKIP_PIXELS")
    < record_prepare.index("|| pack || row_length || skip_rows || skip_pixels || read) return;")
    < record_prepare.index("glPixelStorei(GL_PACK_ALIGNMENT, 1);")
    < record_prepare.index("glReadPixels(")
    < record_prepare.rindex("glReadPixels(")
    < record_prepare.rindex("if (wide_transfer_succeeded())")
    < record_prepare.index("e->src_valid = 1;")
    < record_prepare.index("glPixelStorei(GL_PACK_ALIGNMENT, alignment);"),
    "both optional RGB probes reject unsafe pack layouts and only publish successfully read VRAM",
)
require(
    "s_pres_seq++" not in record_prepare
    and "path != GL_PRES_INTERP || output_copy_back(0)" in record_prepare
    and "output_back()" not in record_prepare
    and "interp_prepare_swap, &receipt);" in presented
    and "pres_prepare_record(&receipt->event, GL_PRES_INTERP," in record_swap
    and swap_checked.index("set_context_swap_interval(clock, clock->restore->target);")
    < swap_checked.index("if (expires && SDL_GetPerformanceCounter() >= expires) return 0;")
    < swap_checked.index("if (prepare) prepare(opaque);")
    < swap_checked.index("const int measure_start = observe || elapsed || expires || submitted;")
    < swap_checked.index("uint64_t start = measure_start ? SDL_GetPerformanceCounter() : 0;")
    < swap_checked.index("if (expires && start >= expires) return 0;")
    < swap_checked.index("composed = output_present(")
    < swap_checked.index("if (composed < 0) return 0;")
    < swap_checked.index("if (expires && (s_output.failed || gl_composition_visible())) return 0;")
    < swap_checked.rindex("if (expires && SDL_GetPerformanceCounter() >= expires) return 0;")
    < swap_checked.index("!output_size_current() || !output_copy_back(!expires) || !output_size_current()")
    < swap_checked.index("if (measure_start) start = SDL_GetPerformanceCounter();")
    < swap_checked.index("if (expires && (s_output.failed || start >= expires)) return 0;")
    < swap_checked.index("composed || SDL_GL_SwapWindow(s_win)")
    < swap_checked.index("const uint64_t end = ")
    < swap_checked.index("if (swapped && !composed)")
    < swap_checked.index("if (!gl_composition_hide())")
    < swap_checked.index("psx_video_telemetry_present(0);")
    and presented.index("SDL_CondBroadcast(s_interp_swap_cond);")
    < presented.index("if (!accepted) {")
    < presented.index("s_pres_ring[s_pres_seq % GL_PRES_RING_CAP] = receipt.event;")
    < presented.index("s_interp_swap_at = swapped;")
    < presented.index("shown_finish(1, swapped);"),
    "the actual pre-swap timestamp rejects timer, driver or diagnostic overruns before committing a real picture, without leaving ownership blocked",
)
composition = read("src/game/render/gl_composition.cpp")
require(
    presenter_loop.index("SDL_LockMutex(s_interp_mutex);")
    < presenter_loop.index("const int initial_output = opaque && !s_swap_interval;")
    < presenter_loop.index("SDL_UnlockMutex(s_interp_mutex);")
    < presenter_loop.index("output_request(initial_output, &previous_output);")
    < presenter_loop.index("const int swap_request = s_swap_interval;")
    < presenter_loop.index("target_hz <= s_interp_host_hz && !swap_request;")
    < presenter_loop.index("const int requested_output = s_interp_enabled ? compatible : previous_output;")
    < presenter_loop.index("set_context_swap_interval(&s_present_clock, swap_request);")
    < presenter_loop.index("output_request(requested_output, &previous_output);"),
    "a running presentation context can enter the shared path when its captured settings become compatible",
)
close_surface = function_body(composition, 'extern "C" GlCompositionClose gl_composition_close(')
hide_surface = function_body(composition, 'extern "C" int gl_composition_hide() {')
require(
    "visible = nullptr;" not in close_surface
    and "target.Reset()" not in close_surface
    and close_surface.index("if (visible == surface) surface->detach();")
    < close_surface.index("surface->closed = true;")
    < close_surface.index("!surface->driver_retained, visible != surface")
    < close_surface.index("if (result.detached) release_detached(surface);")
    and hide_surface.index("const int accepted = surface->detach();")
    < hide_surface.index("if (surface->closed && visible != surface) release_detached(surface);")
    < hide_surface.index("return accepted;"),
    "a refused detach remains owned until a later SDL exchange confirms it or the device is gone",
)
prepare = function_body(composition, 'extern "C" int gl_composition_prepare(')
output = read("src/game/render/gl_output.inc")
finish = function_body(output, "static void output_finish(")
redraw = function_body(output, "static int output_redraw(")
require(
    all(
        f"GL_{direction}_{field}" in redraw
        for direction in ("PACK", "UNPACK")
        for field in ("ALIGNMENT", "ROW_LENGTH", "SKIP_ROWS", "SKIP_PIXELS")
    )
    and redraw.index("glGetIntegerv(parameters[i], &saved[i])")
    < redraw.index("p_glBindBuffer(pack_buffer, 0)")
    < redraw.index("p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, 0)")
    < redraw.index("glPixelStorei(parameters[i], parameters[i]")
    < redraw.index("int available = wide_transfer_succeeded()")
    < redraw.index("glReadPixels(")
    < redraw.index("glTexSubImage2D(")
    < redraw.index("glPixelStorei(parameters[i], saved[i])")
    < redraw.index("p_glBindBuffer(pack_buffer, (GLuint)pack)")
    < redraw.index("p_glBindBuffer(PSXGL_PIXEL_UNPACK_BUFFER, (GLuint)unpack)")
    and "s_output.failed" not in redraw
    and "s_output.queued" not in redraw,
    "the CPU backup reads and writes a tightly packed client buffer and restores pixel transfer settings",
)
handoff = function_body(composition, 'extern "C" int gl_composition_present(')
require(
    presented.index("interp_submit_picture(image, shown, ww, wh);") < presented.index("interp_wait_for_swap(")
    and "output_finish(shown);" in function_body(renderer, "static void interp_submit_picture(")
    and finish.index("gl_composition_unlock(") < finish.index("gl_composition_prepare(")
    and prepare.index("CheckDeviceState(") < prepare.index("CopyResource(")
    and "CopyResource(" not in handoff
    and handoff.index("guard(visual_lock)")
    < handoff.index("if (!visible && (!endpoint || expires)) return GL_OUTPUT_WAIT_FOR_ENDPOINT;")
    < handoff.index("WaitForCommitCompletion()")
    < handoff.index("if (!surface->fits()) return GL_OUTPUT_RESIZED;")
    < handoff.index("const int result = gl_output_submit(surface, now, expires, submitted, submit_swap);")
    < handoff.index("if (visible || result != 1) return result;")
    < handoff.rindex("if (!surface->fits()) return GL_OUTPUT_RESIZED;")
    < handoff.index("SetRoot(")
    < handoff.index("Commit()")
    < handoff.index("visible = surface;")
    < handoff.rindex("WaitForCommitCompletion()")
    < handoff.rindex("return 1;")
    and composition.index("if (FAILED(compositor->WaitForCommitCompletion()))")
    < composition.index("if (retiring) target.Reset();")
    and "surface->chain->Present(0, timed ? DXGI_PRESENT_DO_NOT_WAIT : 0)" in composition
    and "if (timed && result == DXGI_ERROR_WAS_STILL_DRAWING) return GL_OUTPUT_BUSY;" in composition,
    "check the drawable after waiting, then prime the detached chain before publishing its visual",
)
direct = function_body(
    renderer, "static void interp_direct_presented(int ww, int wh, int accepted, uint64_t swapped) {"
)
direct_result = function_body(
    renderer, "static void interp_direct_result(int ww, int wh, int accepted, uint64_t swapped) {"
)
require(
    "s_pres_seq++" in function_body(direct, "if (accepted) {")
    and direct.index("s_pres_seq++")
    < direct.index("#ifndef PSX_DISABLE_FRAME_INTERPOLATION")
    < direct.index("interp_direct_result(ww, wh, accepted, swapped);")
    and "SDL_GetPerformanceCounter" not in direct
    and direct_result.index("if (!accepted) {")
    < direct_result.index("s_interp_direct_pending = 0;")
    < direct_result.index("shown_finish(0, 0);")
    < direct_result.rindex("return;\n    }")
    < direct_result.index("s_interp_swap_at = swapped;")
    < direct_result.index("s_interp_direct_cycle = s_interp_pending_cycle;")
    < direct_result.index("shown_finish(1, swapped);")
    < direct_result.index("psx_shown_script_presented(&s_script);"),
    "a refused direct picture releases the pending owner without advancing the clock, cycle, or script",
)
drop_optional = "psx_live_presentation_drop_optional(&s_interp_schedule, capture);"
redraw_path = presented[presented.index("const uint64_t draw_start =") : presented.index("interp_window(")]
record_draw = function_body(presented, "if (scheduled && shown < 1.0f) {")
expired = function_body(presented, "if (optional_expires && (shown < 0.0f || temporal_expired(optional_expires))) {")
rejected = function_body(presented, "if (!accepted) {")
require(
    "s_temp_prepared_frames" not in present
    and "batch->upload_ticks=SDL_GetPerformanceCounter()-measured;" in present
    and presented.index("if (!accepted) {")
    < presented.index("if (shown>0.0f && shown<1.0f && batch.upload_ticks)")
    < presented.index("++s_temp_prepared_frames;")
    < presented.index("s_interp_swap_at = swapped;"),
    "only an accepted intermediate picture contributes to upload timing",
)
require(
    " ".join(re.sub(r"/\*.*?\*/", "", redraw_path, flags=re.DOTALL).split())
    == (
        "const uint64_t draw_start = scheduled && a < 1.0 && window != UINT64_MAX ? SDL_GetPerformanceCounter() : 0; "
        "if (draw_start && draw_start < swap_target && batch.prepared && batch.alpha == (float)a && "
        "psx_live_presentation_redraw_late(&s_interp_schedule, draw_start, expires)) { "
        f"{drop_optional} "
        "s_interp_optional_ticks = psx_live_presentation_observe_cost(s_interp_optional_ticks, period, period); "
        "return 0; }"
    )
    and presented.index("interp_window(")
    < presented.index("interp_submit_picture(")
    < presented.index(record_draw)
    < presented.index(expired)
    < presented.index(rejected)
    and " ".join(record_draw.split())
    == (
        "if (scheduled && shown < 1.0f) { const uint64_t submitted = SDL_GetPerformanceCounter(); "
        "if (draw_start && shown >= 0.0f) s_interp_schedule.draw_ticks = submitted - draw_start; "
        "const uint64_t used = submitted - now; "
        "s_interp_optional_ticks = psx_live_presentation_observe_cost(s_interp_optional_ticks, used, period); }"
    )
    and " ".join(expired.split())
    == "if (optional_expires && (shown < 0.0f || temporal_expired(optional_expires))) { "
    + drop_optional
    + " return 0; }"
    and " ".join(rejected.split())
    == (
        "if (!accepted) { if (scripted >= 0.0f) { psx_shown_script_missed(&s_script); "
        "SDL_CondBroadcast(s_script_cond); } if (!defer_log) shown_finish(0, 0); " + drop_optional + " return 0; }"
    ),
    "a late prepared redraw exits before GL submission and all three expiry paths reserve the native endpoint",
)

wait_swap = function_body(renderer, "static void interp_wait_swap_locked(void) {")
reset_history = function_body(renderer, "static void interp_reset_history_unlocked(void) {")
begin_direct = function_body(renderer, "static void interp_begin_direct_present(void) {")
require(
    "while (s_interp_swapping) SDL_CondWait(s_interp_swap_cond, s_interp_mutex);" in wait_swap
    and reset_history.index("interp_wait_swap_locked();") < reset_history.index("temporal_reset();")
    and setter.index("interp_wait_swap_locked();") < setter.index("s_interp_enabled = active;")
    and suspend.index("interp_wait_swap_locked();") < suspend.index("SDL_AtomicSet(reason, suspended);")
    and presented.index("interp_submit_picture(")
    < presented.index("s_interp_swapping = 1;")
    < presented.index("SDL_UnlockMutex(s_interp_mutex);")
    < presented.index("gl_window_swap_timed_checked(&s_present_clock, &swapped,")
    < presented.index("SDL_LockMutex(s_interp_mutex);")
    < presented.index("s_interp_swapping = 0;")
    < presented.index("SDL_CondBroadcast(s_interp_swap_cond);")
    and "const int unlock_swap = !s_script.pictures && s_interp_swap_cond;" in presented
    and presented.index("const uint64_t submitted_layer = s_layer_generation;")
    < presented.index("SDL_UnlockMutex(s_interp_mutex);")
    and "s_interp_shown_layer = submitted_layer;" in presented
    and begin_direct.index("interp_wait_swap_locked();") < begin_direct.index("s_interp_direct_pending = 1;"),
    "offscreen publication can proceed during a live window swap while resets and native window ownership wait for it",
)

release = function_body(temporal, "static void temporal_release(int context_current)")
require(
    "free(s->start); free(s->gone_to); free(s->gone);" in release and "s_temp_ready=NULL;" in release,
    "release must free the departure arrays and forget the prepared scene",
)
require(
    "    SDL_LockMutex(s_interp_mutex);\n    const uint64_t locked = SDL_GetPerformanceCounter();\n" in capture,
    "the reported lock time must start where the lock is taken",
)

draw = function_body(temporal, "static void temporal_draw(")
require(
    "const int sprite = identities && identities[i]==TEMPORAL_SPRITE_IDENTITY &&" in draw
    and "t->sprite = posed ? (int)(uint32_t)identities[i] : sprite;" in draw
    and "t->modelled = !t->sprite && !partial && !cut && identities && identities[i] && identities[i+1] && identities[i+2] &&"
    in draw
    and "if (v[textured ? 19 : 6] <= 0.5f && !t->sprite && !partial) t->world=0;" in draw,
    "a sprite with a camera depth must be a world face without model coordinates",
)
require(
    "const int partial = identities && identities[i]==TEMPORAL_PARTIAL_IDENTITY &&" in draw
    and "identities[i+1]==TEMPORAL_PARTIAL_IDENTITY && identities[i+2]==TEMPORAL_PARTIAL_IDENTITY;" in draw,
    "a world polygon with a corner off its projection must stay a world face without model coordinates",
)
take = function_body(renderer, "static int take_visual_triangle(const int *xs, const int *ys,")
require(
    "if (pz) pz[i] = (exact && s_next_temporal_depth) || partial ? s_next_z[i] : s_sprite_depth;" in take
    and ": s_sprite_depth > 0.0f ? TEMPORAL_SPRITE_IDENTITY : 0u;" in take,
    "a rectangle's sprite depth must reach the recorded vertex",
)
partly = function_body(gpu, "static int resolve_precise_vertices(const int *indices, int count,")
queued = function_body(gpu, "static void queue_precise_triangle(int exact,")
depths = function_body(renderer, "static void glb_set_temporal_depth_triangle(int enabled,")
require(
    "const int partial = !exact && s_next_temporal_depth == 2;" in take
    and ": partial ? TEMPORAL_PARTIAL_IDENTITY" in take
    and partly.count("s_precise_vertex_depth[i] = psx_pinned_corner_depth(unpin, pinned[i], z[i]);") == 2
    and partly.index("                    s_precise_vertex_depth[i] = psx_pinned_corner_depth(unpin, pinned[i], z[i]);")
    < partly.index("    if (resolved != count) {")
    and "            s_precise_vertex_partial = 1;\n#endif\n            psx_pinned_places(count, unpin, pinned,"
    in partly
    and "    s_precise_vertex_partial = 0;\n#endif\n    s_pinned_places.unpinned = 0;\n    if (!gte_geometry_correction_enabled())"
    in partly
    and "        if (geometry_enabled && s_precise_vertex_partial)\n            gr_set_temporal_depth_triangle(2,"
    in queued
    and queued.index("gr_set_precise_triangle(0, 0,0, 0,0, 0,0);") < queued.index("gr_set_temporal_depth_triangle(2,")
    and "if (enabled == 2 ? z0 < 0.0f || z1 < 0.0f || z2 < 0.0f || z0 + z1 + z2 <= 0.0f" in depths
    and "s_next_temporal_depth = enabled == 2 ? 2 : 1;" in depths,
    "the corners of a partly resolved world polygon must keep their depth for the in-between frames only",
)
rect = function_body(renderer, "static void gpu_textured_rect(int x,int y,int w,int h,")
require(
    "    s_sprite_depth = s_next_sprite_depth;\n    s_next_sprite_depth = 0.0f;\n" in rect
    and rect.rstrip().endswith("    s_sprite_depth = 0.0f;\n    memset(s_flat_sides, 0, sizeof(s_flat_sides));\n}"),
    "a sprite depth is for one rectangle and must not leak into the next primitive",
)
quad = function_body(gpu, "static void gp0_exec_textured_quad(void)")
require(
    quad.count("gr_set_temporal_sprite(draw_depth, sides);") == 1
    and quad.index("gr_set_temporal_sprite(draw_depth, sides);") < quad.index("gr_draw_textured_rect(")
    and "                tag, x - draw_offset_x, y - draw_offset_y, w, h, raw_w, raw_h, squashed, sides);" in quad
    and quad.index("const int raw_w = abs(vx[1] - vx[0]) + 1, raw_h = abs(vy[2] - vy[0]) + 1;")
    < quad.index("if (ws_tagged_anchor(&ws_ax)) {"),
    "the depth and the sides must be announced right before the rectangle they belong to, from the packet's size before the squash",
)
require(
    quad.count("temporal_sprite_tag()") == 2
    and "s_geometry_camera_frame.draw.focal_scale >= 1.0 && s_geometry_camera_present_factor >= 1.0" in quad
    and "!(tag = temporal_sprite_tag()))" in quad
    and "            if (!tag) tag = temporal_sprite_tag();\n" in quad,
    "the rectangle reuses a tag already validated during clipping at a wider field of view",
)
require(
    "int gpu_shadow_shape(void) { return psx_ws_x_margin() > 0; }\n" in gpu
    and "gpu_set_shadow_shape" not in gpu
    and "gpu_set_shadow_shape" not in read("psxrecomp/runtime/include/gpu.h")
    and "IMPROVED_SHADOWS" not in read("src/game/host.cpp")
    and "improved_shadows" not in menu_text(ROOT)
    and "improved_shadows" not in read("src/game/settings/options.cpp")
    and "improved_shadows" not in read("src/game/settings/saved.cpp")
    and "improved_shadows" not in read("src/launcher/launcher_settings.cpp"),
    "a shadow keeps the game's shape at 4:3 and lies flat on the floor in a wider picture: no setting, no switch "
    "and no environment variable chooses",
)
host_loop = read("psxrecomp/runtime/src/main.cpp")
require(
    host_loop.count("psx_game_configure(") == host_loop.count("    gpu_init();\n") == 1
    and host_loop.index("int main(int argc, char** argv) {")
    < host_loop.index("psx_game_configure(")
    < host_loop.index("    gpu_init();\n")
    < host_loop.index("    sdl_window = SDL_CreateWindow("),
    "the game is configured before the GPU starts and a window opens: nothing can ask for the shadow switch sooner",
)
sides = function_body(
    gpu,
    "static float temporal_sprite_sides(const WsTag *t,",
)
sizer = function_body(
    gpu, "void gpu_temporal_size_sprite(uint32_t primitive_addr, int32_t row16, int32_t width16, int32_t height16,"
)
sprite_header = read("psxrecomp/runtime/include/gpu_temporal_sprite.h")
require(
    "    if (!t) return 0.0f;" in sides
    and "    const GpuTemporalSprite sprite = gpu_temporal_sprite_from_fixed(\n        t->placed, t->sized, t->shadow, t->whole, t->centre_x, t->offset_y, t->row, t->width, t->height);"
    in sides
    and "    gpu_temporal_sprite_sides(&sprite, (float)x, (float)y, w, h, raw_w, raw_h,\n"
    "                              squashed ? (float)ws_xnum / (float)ws_xden : 1.0f, gpu_shadow_shape(),\n"
    "                              (float)s_geometry_camera_frame.draw.centre_y, sides);"
    in sides
    and '#include "gpu_temporal_sprite.h"' in gpu
    and "static inline void gpu_temporal_sprite_sides(const GpuTemporalSprite *sprite, float left, float top, int w, int h,"
    in sprite_header
    and "tests/unit/gpu_temporal_sprite_test.cpp" in read("CMakeLists.txt")
    and "+runtime/include/gpu_temporal_sprite.h" in read("framework/FILES.txt")
    and "    if (!t || t->stamp != (uint32_t)s_frame_count || !t->placed || width16 <= 0 || height16 <= 0) return;"
    in sizer
    and "    t->placed = t->sized = t->shadow = t->whole = t->effect = 0;\n    t->base_actor = base_actor != 0;\n    t->pose_actor = 0;"
    in gpu,
    "the renderer must hand a sprite's own numbers, the squash and the shadow setting to the tested side arithmetic, and a "
    "tag starts each sprite with none of its kinds",
)
gte = read("psxrecomp/runtime/src/gte.cpp")
runtime_main = read("psxrecomp/runtime/src/main.cpp")
audit = read("tools/audit_codegen.py")
scratch_store = function_body(gte, 'extern "C" void gte_precision_scratch_store_pc_word(')
band = function_body(gte, "static uint32_t precision_scratch_route_clamp(")
require(
    "const uint32_t clipped = route->clamps ? precision_scratch_route_clamp(*route, projection.packed) : projection.packed;"
    in scratch_store
    and "if (clipped != packed) {\n            if (!precision_store_warped_projection(physical, projection, clipped, packed))"
    in scratch_store
    and "pinned.packed = packed;\n        pinned.clamped = 1;\n        precision_store_projection(physical, pinned);"
    in scratch_store
    and "if (x < route.low_x) x = route.low_x;" in band
    and "if (x > route.high_x) x = route.high_x;" in band
    and "if (y < route.low_y) y = route.low_y;" in band
    and "if (y > route.high_y) y = route.high_y;" in band
    and "0x80047A0Cu, 0xACAA0004u, -0x100, 0x240, -0x100, 0x1F0)) {" in read("src/game/render/precision_routes.cpp")
    and any(
        isinstance(loop, ast.For)
        and isinstance(loop.iter, ast.Tuple)
        and [getattr(pin, "value", None) for pin in loop.iter.elts]
        == [
            "cpu->gpr[11] = -256;  /* 0x8004798C: 0x200BFF00 */",
            "cpu->gpr[11] = 576;  /* 0x800479A8: 0x200B0240 */",
            "cpu->gpr[12] = -256;  /* 0x800479C4: 0x200CFF00 */",
            "cpu->gpr[12] = 496;  /* 0x800479E0: 0x200C01F0 */",
        ]
        for loop in ast.walk(ast.parse(audit))
    ),
    "the renderer preserves the stock guard-band clamp before validating an explicitly registered screen warp",
)
require(
    "                pinned[i] = s_packet_corners[i].clamped;\n"
    "                if ((fixed16_integer_floor(precise_x[i]) != raw_x[i] ||\n"
    "                     fixed16_integer_floor(precise_y[i]) != raw_y[i]) &&\n"
    "                    !pinned[i]) {\n"
    "                    reject = GPU_GEOMETRY_REJECT_INTEGER_MISMATCH;" in partly,
    "a projection off its packet word must be refused unless the game pinned that word",
)
lookup = function_body(gpu, "static const WsTag *temporal_sprite_tag(void)")
require(
    lookup.index("!= PSX_WS_TAG_MATCH)") < lookup.index("return NULL;\n    return t;")
    and "    if (!t) return 0.0f;" in sides,
    "a sprite's place must be given only with its depth",
)
place = function_body(
    gpu, "void gpu_temporal_place_sprite(uint32_t primitive_addr, int32_t centre_x16, int32_t offset_y16)"
)
note = function_body(gpu, "void gpu_temporal_note_sprite(CPUState *cpu, uint32_t primitive_addr,")
exact = function_body(gpu, "int32_t psx_ws_project_x16(int x, int32_t fraction16)")
sprite_setter = function_body(renderer, "static void glb_set_temporal_sprite(float depth, const float sides[4])")
require(
    "if (!t || t->stamp != (uint32_t)s_frame_count) return;" in place
    and "t->placed = t->sized" in note
    and "if (ws_mode != 1 || !ws_configured()) return (int32_t)exact;" in exact
    and "return (int32_t)(cx + (exact - cx) * ws_xnum / ws_xden);" in exact
    and "    for (int side = 0; placed && side < 4; ++side) placed = isfinite(sides[side]) && fabsf(sides[side]) < 64.0f;\n#ifndef PSX_NO_DEBUG_TOOLS\n"
    in sprite_setter
    and "    if (whole) placed = 0;\n#endif\n    for (int side = 0; side < 4; ++side) s_next_sprite_sides[side] = placed ? sides[side] : 0.0f;"
    in sprite_setter
    and "const int sprite = !world && s_geometry_correction && s_sprite_depth > 0.0f;" in take
    and "px[i] = (float)xs[i] + (sprite ? s_sprite_sides[xs[i] == s_sprite_x ? 0 : 2] : s_flat_sides[xs[i] == s_sprite_x ? 0 : 1]);"
    in take
    and "py[i] = (float)ys[i] + (sprite ? s_sprite_sides[ys[i] == s_sprite_y ? 1 : 3] : 0.0f);" in take
    and "return (world || sprite || unpinned ? 1 : 0) | (exact ? 2 : 0) | (filler ? 4 : 0);" in take
    and "    memcpy(s_sprite_sides, s_next_sprite_sides, sizeof(s_sprite_sides));\n    memset(s_next_sprite_sides, 0, sizeof(s_next_sprite_sides));\n    memcpy(s_sprite_ground, s_next_sprite_ground, sizeof(s_sprite_ground));\n    memset(s_next_sprite_ground, 0, sizeof(s_next_sprite_ground));\n    memcpy(s_flat_sides, s_next_flat_sides, sizeof(s_flat_sides));\n    memset(s_next_flat_sides, 0, sizeof(s_next_flat_sides));\n    s_sprite_x = x; s_sprite_y = y;\n"
    in rect,
    "a sprite's unrounded place must reach the presentation of its own rectangle only, and only with geometry correction",
)
require(
    "psx_ws_tag_match_result((uint32_t)s_frame_count, t->stamp, 1," in lookup and "!= PSX_WS_TAG_MATCH)" in lookup,
    "a depth must be given only to the packet whose contents it was recorded for",
)
require(
    "    if (!site) return;\n    disruptor_sprite_depth_packet(cpu, pc, cpu->gpr[site->packet_gpr]);" in billboards,
    "every audited billboard packet seam must hand its depth over, whatever the aspect mask says",
)
require(
    "#define TEMP_MAX_VERTS (GPU_TEMPORAL_MAX_TRIANGLES * 3)\n" in temporal,
    "a scene must hold as many triangles as the matcher takes, else a full frame falls back before matching",
)

print("Disruptor in-between presenter source contract: PASS")
