#!/usr/bin/env python3
"""Source contract for the sky pass: the panorama drawn pixel by pixel from the level's cell table, as the game lays it or
turned with the world through its projection."""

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


renderer = read("psxrecomp/runtime/src/gpu_gl_renderer.c")
presenter = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")
thread = read("psxrecomp/runtime/src/gpu_gl_render_thread.c.inc")
module = read("src/game/render/backdrop_tiles.cpp")
gpu = read("psxrecomp/runtime/src/gpu.c")

require(
    "    tell_panorama(cpu);\n" in module
    and "    if (now == g_cells_read_at) return;\n" in module
    and "    const bool changed = !(cells == g_cells_told);\n" in module
    and "        gpu_sky_panorama(cells.rows, cells.columns, cells.tall, sky::kPeriod, sky::kFocal, cells.xy.data(), "
    "cells.irregular ? 1 : 0);\n"
    in module
    and "    gr_set_sky_cells(rows, columns, tall, period, focal, cells, irregular);\n" in gpu
    and "        if (rth_put(RTH_SKY_CELLS, 0, payload, sizeof payload)) return;\n" in thread
    and "        glb_set_sky_cells(sky[0], sky[1], sky[2], sky[3], sky[4], sky + 6, sky[5]);\n" in thread
    and "    s_sky.irregular = count && irregular;\n" in renderer
    and "    s_sky.tall = count ? tall : 0;\n" in renderer
    and "    .set_sky_cells = glb_set_sky_cells,\n" in renderer,
    "the game tells the level's cell table once a frame and only when it changed, its cells' rows and whether irregular, and it "
    "reaches the renderer through the render thread",
)

vertex = between(renderer, "static const char *TEX_VS =", "static const char *TEX_FS =")
require(
    "(want >= 0 && (placed || tilted || extended || rescaled) && (u_sky.x > 0.5 || rescaled) && v_depth == 1 &&"
    in vertex
    and "(u_sky_irregular == 0 || tilted || extended || rescaled)" in vertex
    and "float sky_column = world_lava ? 0.0 : a_sky_column;" in vertex
    and '"  int want = int(abs(sky_column) + 0.5) - 1;\\n"' in vertex
    and '"  bool tilted = u_sky_frame.w != 0.0;\\n"' in vertex
    and '"  bool extended = u_sky_shape.w != 0 || u_sky_grown.y > 0 || u_sky_grown.z == 2;\\n"' in vertex
    and '"  bool rescaled = u_sky_focal_scale != 1.0;\\n"' in vertex
    and '"uniform ivec3 u_sky_grown;\\n"' in vertex
    and vertex.count("v_sky_on = 0;") == 1
    and '"      if (i == k ? want >= 0 && k % u_sky_shape.y != want : want < 0 || u_sky_irregular != 0) continue;'
    in vertex
    and '"    ivec2 at = ivec2(v_tpage.x + (u0 >> 1), v_tpage.y + w0);\\n"' in vertex
    and '"      if (at.x < cell.x || at.x >= cell.x + 32 || at.y < cell.y || at.y >= cell.y + u_sky_shape.z) continue;\\n"'
    in vertex
    and '"    float frame_row = p.y - u_sky_frame.y + 120.0 + u_sky_frame.w, nearest = 1.0e9;\\n"' in vertex
    and '"    for (int i = 0; i < 2 * n && (i < n || v_sky_on == 0); ++i) {\\n"' in vertex
    and '"      if (v_sky_on != 0 && abs(found.y - frame_row) >= nearest) continue;\\n"' in vertex
    and "float((k / u_sky_shape.y) * u_sky_shape.z + at.y - cell.y) + a_uv.y - float(w0)" in vertex
    and "+ a_uv.x + (placed ? a_q : 0.0) - float(u0)" in vertex
    and "p.y - u_sky_frame.y);" in vertex,
    "a placed tile's corner, or one with tilt, an extension or a new focal length, finds its cell from its first texel "
    "in the column the tile tells first, a block the column holds twice by its frame row, and "
    "tells the panorama coordinate it shows, a placed one's slide included, and how far it stands from the projection centre",
)

texel = between(renderer, '"int sky_texel(int u, int v, bool grown){\\n"', '"vec3 sky_cap(int u){\\n"')
ROWS_MEAN = (
    '"vec3 sky_rows(int u, int row){  /* two panorama rows, the 16 columns from u - 8: a dither of period 2, 4, 8 or 16 '
    'cancels */\\n"\n'
    '    "  vec3 sum = vec3(0.0); float n = 0.0;\\n"\n'
    '    "  for (int k = 0; k < 16; ++k) for (int r = 0; r < 2; ++r) {\\n"\n'
    '    "    int raw = sky_texel(u - 8 + k, row + r, false);\\n"\n'
    '    "    if (raw != 0) { sum += col5(raw); n += 1.0; }\\n"\n'
    '    "  }\\n"\n'
    '    "  return n > 0.0 ? sum / n : vec3(0.0);\\n"\n'
    '    "}\\n"\n'
    "    "
)
sample = between(renderer, '"bool sky_sample(out vec3 rgb, out int stp){\\n"', '"const vec2 kAround[8]')
band_weight = between(sample, '"  float given =', '"  if (given')
require(
    '"  u = int(mod(float(u), float(period)));  /* % of a negative is undefined in GLSL */\\n"' in texel
    and '"  if (u_sky_shape.w != 1 && u_sky_grown.x > 0 && v < (grown ? u_sky_grown.y : 0))\\n"' in texel
    and "texelFetch(u_sky_ext, ivec2(u, max(u_sky_grown.x - u_sky_grown.y + v, 0)), 0).r" in texel
    and '"  v = clamp(v, 0, u_sky_shape.x * u_sky_shape.z - 1);\\n"' in texel
    and '"  return vram_at(v_clut.x + ((px >> ((u & 1) * 8)) & 0xFF), g_row);\\n"' in texel
    and "float phi = atan(v_sky.z / u_sky_frame.z);" in sample
    and "at.x += u_sky.y * phi - v_sky.z * u_sky.w / u_sky_frame.z * u_sky_focal_scale;" in sample
    and "bool angular = u_sky.x > 1.5;" in sample
    and "at.x += v_sky.z * u_sky.w / u_sky_frame.z * (scale - u_sky_focal_scale);" in sample
    and "at.y += v_sky.w * (scale / u_sky_focal_scale - 1.0);" in sample
    and '"  if ((u_filter & 15) == 0 && u_sky_grown.z == 0) {  /* the panorama takes bilinear under every filter */\\n"'
    in renderer
    and "uniform ivec3 u_sky_grown;" in renderer
    and '"  vec2 at = vec2(v_sky.x, v_sky.y - u_sky_frame.w);  /* the vertical look moves the sky with the horizon, whole */\\n"'
    in sample
    and '"  if (at.y < 0.0 && u_sky_grown.x == 0) {  /* above the top while no sky is grown there yet: its top rows\' colour */\\n"'
    in sample
    and "1.0 - smoothstep(0.0, float(u_sky_grown.y), at.y)" in band_weight
    and "u_sky_frame.w" not in band_weight
    and '"  float bottom = float(u_sky_shape.x * u_sky_shape.z);\\n"' in sample
    and '"  if (at.y > bottom - 0.5) {' in sample
    and '"    vec3 last, low = sky_rows(int(floor(at.x)), int(bottom) - 2); int last_stp;\\n"' in sample
    and '"    bool has_last = sky_filtered(vec2(at.x, bottom - 0.5), false, last, last_stp);\\n"' in sample
    and "mix(last, low, clamp((at.y - bottom + 0.5) / 16.0, 0.0, 1.0))" in sample
    and between(renderer, '"vec3 sky_rows(int u, int row){', '"vec3 sky_cap(int u){\\n"') == ROWS_MEAN
    and '"  return sky_rows(u, 0);\\n"' in renderer
    and "sky_resolve(mix(base, grown, given), mix(base_semi, grown_semi, given), rgb, stp)" in sample
    and "120.0 + u_sky_frame.w)" not in sample
    and '"  if (v_sky_on != 0 ? !sky_sample(rgb, stp)\\n"' in renderer
    and '"    if (v_sky_on != 0 ? sky_sample(next, next_stp) : sample_texture(sample_uv, next, next_stp, next_opacity)) '
    in renderer,
    "each sky pixel reads its texel from the cells with the tile's own palette row, wraps the panorama with a modulo that is "
    "defined for negatives, the fade's next palette row from the same texel, turns it across through the world's focal in the "
    "matched mode, else draws it at the module's size about the horizon, rows with columns, and blends it when the module smooths "
    "it: the vertical look moves the whole sky with the horizon, never stretched, above its top the sky grown from it, its top band "
    "blended by panorama row, its top rows' colour until it is grown, and below its last row "
    "that row giving way over 16 rows to the colour of its last two rows over 16 columns in a row, a dither of 2 to 16 cancelled",
)

require(
    "if ((sky_drawn(pano) <= 0 && focal_scale == 1.0f) || (int)floorf(depth + 0.5f) != 1) return 0;" in renderer
    and "    if (want < 0) return 0;\n" in renderer
    and "(int)floorf(page_x + 0.5f) + ((int)floorf(u0 + 0.5f) >> 1)" in renderer
    and "            x >= pano->cells[2 * i] && x < pano->cells[2 * i] + 32 && y >= pano->cells[2 * i + 1] && "
    "y < pano->cells[2 * i + 1] + pano->tall)\n"
    in renderer
    and "sky_finds(&s_sky, vp[8], vp[9], vp[14], vp[15], vp[12], s_yaw_center_y_relative - 120.0f," in renderer
    and "s_sky_column, presentation_focal_scale())" in renderer
    and "const int any=sky_finds(&s->sky,corner[8],corner[9],corner[14],corner[15],corner[12]," in presenter
    and "s->sky_frame[3]+s_temp_sky_moved,corner[27],s->focal_scale);" in presenter
    and "if (pano->irregular && shift == 0.0f && !pano->ext_kind && pano->ext_band <= 0 && focal_scale == 1.0f)"
    in renderer
    and "        if ((!pano->irregular || i % pano->columns == want) &&\n" in renderer
    and "sky_drawn(&s_sky) > 0;" not in renderer
    and "sky_drawn(&s->sky)>0;" not in presenter,
    "a pinned end slides past its column only when the vertex shader's own test draws the tile from the cells, an irregular table's "
    "by the tile's column with tilt, an extension or a new focal length. The live and held frames use the tile's page, "
    "first texel and depth",
)

require(
    "    const int picked = !sky_mode_forced();\n"
    "    p_glUniform4f(sky, (float)mode, pano->texels_a_radian, picked && pano->scale > 0.0f ? pano->scale : 1.0f, pano->focal);\n"
    in renderer
    and "    p_glUniform3i(grown, pano->ext_rows, pano->ext_band, picked ? pano->smooth : 0);\n" in renderer
    and "    if (*sent == pano->generation) return;\n" in renderer
    and "    p_glUniform1f(focal_scale, scale);\n" in renderer
    and "                     (float)g_wide_cur_base + s_yaw_center_x, (float)s_off_y + s_yaw_center_y_relative, s_yaw_focal_x,\n"
    "                     s_yaw_center_y_relative - 120.0f, presentation_focal_scale());\n"
    in renderer
    and "    sky_uniforms(s_tex_uSky, s_tex_uSkyFrame, s_tex_uSkyCells, s_tex_uSkyShape, s_tex_uSkyIrregular, s_tex_uSkyGrown, "
    "s_tex_uSkyFocalScale,\n"
    "                 &s_tex_sky_generation, &s_sky, s_yaw_center_x, (float)s_off_y + s_yaw_center_y_relative, s_yaw_focal_x,\n"
    "                 s_yaw_center_y_relative - 120.0f, presentation_focal_scale());\n"
    in renderer
    and "    p_glUniform4i(shape, pano->rows, pano->columns, pano->tall, pano->ext_kind);\n" in renderer
    and "    p_glUniform1i(irregular, pano->irregular);\n" in renderer
    and "    s_sky.texels_a_radian = count ? (float)(period / 6.28318530717958647692) : 0.0f;\n" in renderer
    and "    return sky_mode_set() >= 0 ? sky_mode_set() : 1;  /* 2 turns the sky with the world: stretched 2.2x at the 16:9 edge, "
    "kept for a skybox */\n"
    in renderer
    and "sky_perspective" not in read("src/game/settings/options.cpp") + renderer,
    "the mirror and the game's own frame get the panorama with the world's own centre and focal and the horizon's shift, its cells "
    "again only when the table changed, and "
    "the game's own lay is the mode, the world-matched one only through PSX_SKY_MAP=2 and in no menu, and the module's look reaches "
    "the shader unless PSX_SKY_MAP is set",
)

require(
    "                const disruptor::sky_look::Look look = disruptor::sky_look::look(picture.hash);\n"
    "                gpu_sky_look(look.size_per_mille, static_cast<int>(look.sampling));\n"
    in read("src/game/render/sky_grower.cpp")
    and "if (picture.hash == disruptor::sky_art::kJupiterPanoramaHash)" in read("src/game/render/sky_grower.cpp")
    and "                        gpu_sky_extension(art->width, art->rows, art->band, art->indices.data());\n"
    "                        return;\n"
    "                    }\n"
    "                }\n"
    "                gpu_sky_extension(0, 0, 0, nullptr);\n"
    in read("src/game/render/sky_grower.cpp")
    and "                gpu_sky_extension(0, 0, 0, nullptr);\n"
    "                g_grower.ask({revision, std::move(picture), palette, rows});\n"
    in read("src/game/render/sky_grower.cpp")
    and "void gpu_sky_look(int size_per_mille, int smooth) { gr_set_sky_look(size_per_mille, smooth); }\n" in gpu
    and "    if (rth_record_mode()) RTH_REC(RTH_SKY_LOOK, 0, size_per_mille, smooth);\n" in thread
    and "    case RTH_SKY_LOOK: glb_set_sky_look(v[0], v[1]); break;\n" in thread
    and "    const int size = size_per_mille < 250 ? 250 : size_per_mille > 4000 ? 4000 : size_per_mille;\n" in renderer
    and "    if (s_raster_ok) flush_tex_batch();\n    s_sky.scale = scale;\n    s_sky.smooth = sampling;\n" in renderer
    and "0x30776B002F9D32F5ull, {1000, Sampling::kBlendTiles}" in read("src/game/render/sky_look.h")
    and "p_glUniform3i(grown, pano->ext_rows, pano->ext_band, picked ? pano->smooth : 0);" in renderer
    and "u_sky_grown.z != 2 || at.y >= 112.0" in renderer
    and "float top = grown ? float(u_sky_grown.y - u_sky_grown.x) : 0.0;" in renderer
    and "    .set_sky_look = glb_set_sky_look,\n" in renderer
    and "s_sky.scale" not in between(renderer, "static void glb_set_sky_cells(", "static void glb_set_sky_extension(")
    and "PSX_SKY_UNIFORM" not in renderer
    and "PSX_SKY_SMOOTH" not in renderer,
    "a panorama's look is picked by its picture once a revision, crosses the render thread, its size clamped to 250..4000 "
    "thousandths, drawn after the batch before it, and kept across a new cell table until the module tells another",
)

require(
    "            s->sky=s_sky;\n" in presenter
    and "    s->sky_frame[1]-=y;  /* the horizon in the band's rows, as the vertices */\n" in presenter
    and "s->sky_frame[3]+s_temp_sky_moved,s->focal_scale);" in presenter
    and presenter.count("temporal_sky_uniforms(u,s);") == 4
    and "s_temp_uniforms[1].sky_scene=s_temp_clear_uniforms.sky_scene=NULL;" in presenter
    and "s->focal_scale = presentation_focal_scale();" in presenter
    and "s->sky_frame[3]=s_yaw_center_y_relative-120.0f;" in presenter
    and "        s->sky_back=a->sky_known && s->sky_known ? a->sky_shift-s->sky_frame[3] : 0.0f;" in presenter
    and "    a->sky_known=s_temp_curr.sky_known;\n" in presenter
    and "s->sky_known = 0; s->sky_frame[3] = 0.0f;\n" in presenter
    and "    s_temp_sky_moved=(1.0f-alpha)*s->sky_back;\n" in presenter
    and "        if (textured && (v[19] < -1.5f || !s->sky_known)) {" in presenter
    and "            const float room=any ? 1.0e6f : psx_ws_screen_tile_room(corner[2],s->backdrop_column,end);\n"
    in presenter
    and "        *slide = psx_ws_screen_tile_slide(offset, s_tile.moved, s_tile.scale, end,\n"
    "                                          any ? 1.0e6f : psx_ws_screen_tile_room(u, s_tile.column, end),\n"
    in renderer,
    "an in-between picture draws the panorama from the frame's own copy, a 4:3 frame's too, its horizon in the band's rows as its "
    "vertices, the vertical look's shift on its way from the frame before, "
    "and with the pass on no column bounds a pinned end's slide",
)

grower = read("src/game/render/sky_grower.cpp")
require(
    "    if (cells.rows == 0) return;\n" in module
    and "    disruptor::sky_grower::look(cells, clut_x, clut_y, changed, now);\n" in module
    and "constexpr uint32_t kRecheck = 60;\n" in grower
    and "            std::optional<extension::Extension> art = disruptor::sky_art::find(job.picture, job.rows);\n"
    in grower
    and "            Grown grown{job.revision, art ? std::move(*art) : extension::grow(job.picture, job.palette, job.rows, job.revision)};\n"
    in grower
    and "                const int32_t rows = disruptor::sky_look::grown_rows(look, extension::kRows);\n" in grower
    and "                gpu_sky_extension(0, 0, 0, nullptr);\n"
    "                g_grower.ask({revision, std::move(picture), palette, rows});\n"
    in grower
    and "    if (std::optional<Grown> grown = g_grower.take(); grown && grown->revision == g_revision && grown->made.rows > 0)\n"
    "        gpu_sky_extension(grown->made.width, grown->made.rows, grown->made.band, grown->made.indices.data());\n"
    in grower
    and "    gr_set_sky_extension(width, rows, band, indices);\n" in gpu
    and "        glb_set_sky_extension(head[0], head[1], head[2], (const uint8_t *)payload + 12);\n" in thread
    and "        texture = make_tex(PSXGL_R8UI, width, rows, PSXGL_RED_INTEGER, GL_UNSIGNED_BYTE);\n" in renderer
    and "    glFinish();  /* once a level: another context sees an object's change only after it is complete there */\n"
    in renderer
    and "        if (s_sky_ext_retired) glDeleteTextures(1, &s_sky_ext_retired);\n        s_sky_ext_retired = s_sky.ext_tex;\n"
    in renderer
    and "glTexImage2D(GL_TEXTURE_2D, 0, (GLint)PSXGL_R8UI" not in renderer
    and "    ++s_sky.generation;\n    if (width <= 0 || width > 4096" in renderer
    and "    *sent = pano->generation;\n    if (pano->ext_rows > 0) {" in renderer
    and "        glBindTexture(GL_TEXTURE_2D, pano->ext_tex);\n"
    in between(renderer, "static void sky_uniforms(", "static int sky_finds(")
    and "    if (width <= 0 || width > 4096 || rows <= 0 || rows > 512 || band < 0 || band >= rows || !indices) return;\n"
    in renderer
    and '    p_glUniform1i(p_glGetUniformLocation(s_tex_prog, "u_sky_ext"), SKY_EXT_UNIT);\n' in renderer
    and '    p_glUniform1i(p_glGetUniformLocation(p,"u_sky_ext"),SKY_EXT_UNIT);\n' in presenter
    and '    s_tex_uSkyGrown = p_glGetUniformLocation(s_tex_prog, "u_sky_grown");\n' in renderer
    and '    s_tex_uSkyShape = p_glGetUniformLocation(s_tex_prog, "u_sky_shape");\n' in renderer
    and 'TEMP_U(sky_irregular,"u_sky_irregular"); TEMP_U(sky_grown,"u_sky_grown");' in presenter
    and 'TEMP_U(sky_shape,"u_sky_shape");' in presenter,
    "the sky above the panorama uses prepared art or grows on a worker from the level's own indices and palette, asked again only "
    "for a new revision and dropped meanwhile, and reaches the renderer as an index texture through the render thread, a texture of "
    "its own kept by each scene, finished before use and freed a level later, that every context binds on its own unit when the "
    "panorama's generation changes, the in-between presenter's included",
)

night = read("src/game/render/night_sky_gl.inc")
require(
    "s_temp_early_depth ? NIGHT_TEMPORAL_DEPTH : NIGHT_TEMPORAL_STATE" in presenter
    and night.index("if (state == NIGHT_TEMPORAL_DEPTH)")
    < night.index("glEnable(GL_DEPTH_TEST);")
    < night.index("glDepthFunc(GL_EQUAL);")
    < night.index("glDepthMask(GL_FALSE);")
    < night.index("glDepthRange(1.0, 1.0);")
    < night.index("glDrawArrays(GL_TRIANGLES, 0, frame.solid_count);")
    < night.rindex("if (state == NIGHT_TEMPORAL_DEPTH)")
    < night.index("glDepthRange(0.0, 1.0);")
    < night.index("glDepthMask(GL_TRUE);")
    < night.index("glDepthFunc(GL_ALWAYS);"),
    "the temporal sky only shades the far plane and restores the depth state for world rendering",
)
sky_draw = between(night, "if (state == NIGHT_TEMPORAL_DEPTH)", "glDrawArrays(GL_TRIANGLES, 0, frame.solid_count);")
require(
    sky_draw.count("glDisable(GL_DEPTH_TEST);") == 1 and "} else glDisable(GL_DEPTH_TEST);" in sky_draw,
    "the seeded sky must keep the depth test enabled through the terrain draw",
)
smoke_prepare = between(night, "static int night_prepare_smoke(", "static int night_smoke_elapsed(")
require(
    "    if (cells.rows == 0 || !enhanced()) return;\n" in grower
    and "const int enhanced = psx_game_enhanced_skyboxes();" in night
    and "if (color == 0x18A4 && enhanced)" in night
    and "if (color == 0x49EF && enhanced)" in night
    and "if (enhanced)\n        result.atmosphere = psx_game_sky_atmosphere_view" in night
    and "if (!enhanced && result.smoke_tick < 0) result.view = -1;" in night
    and "const int wants_sky = psx_game_enhanced_skyboxes() && (!night->loaded || night->ready);" in night
    and "const int draw_sky = wants_sky && night_prepare(night, sky);" in night
    and "const int draw_smoke = wants_smoke && night_prepare_smoke(night);" in night
    and "factory_smoke_program()" in smoke_prepare
    and "night_pixels(" not in smoke_prepare
    and "glTexImage2D(" not in smoke_prepare
    and "night->outdoor_exposure = 0;" in night
    and "night->outdoor_exposure = fmaxf(outside, basin);" in night,
    "Original skips growth, replacement artwork and the special terrain fog while retaining independent factory smoke",
)
clouds = read("src/game/render/dynamic_sky_gl.inc")
cloud_shader = read("src/game/render/dynamic_sky_glsl.h")
require(
    "const int enhanced = psx_game_enhanced_skyboxes();" in night
    and "chemical_lightning" not in night
    and "factory_flash" not in renderer
    and "float share=smoothstep(camera.z-0.015,camera.z+0.27,elev);" in night
    and "sky.atmosphere_tick = (uint32_t)v[14];" in thread
    and "sky.atmosphere, sky.atmosphere_yaw, atmosphere_bits" in thread
    and "s->night_view = sky_view;" in presenter
    and "return draw_sky && sky == SKY_CHEMICAL && night->clouds.enabled;" in night
    and night.index("prior = *cloud_prior_view(&current,&prior);") < night.index("const float horizon = prior.horizon")
    and clouds.index("prior = cloud_prior_view(current,prior);") < clouds.index("const float horizon = prior->horizon")
    and "cloud_store_band(surface,y,sky_view,atmospheric_fog);" in renderer
    and "cloud_store_band(surface,dst_y,s_cloud_bands[source_surface]" in renderer
    and "s_cloud_fog_bands[source_surface][src_y >= PSX_CAMERA_FRAME_ROWS]" in renderer
    and "cloud_fog_uniform(s_tex_prog,&s_cloud_tiles_game,fog && s_cloud_tiles_game.enabled,1);" in clouds
    and "psx_camera_present_find(s_wide_view[surface],s_area_y1)" in clouds
    and "pose->projection_top >= 0 && pose->projection_top == s_off_y" in clouds
    and "g_wide_w,fog ? pose->top : pose->projection_top,s_scale,pose->fx,pose->fy,fog" in clouds
    and "if (projection_changed) cloud_bands_changed();" in renderer
    and "if (!depth && !s_cloud_has_bands) return;" in renderer
    and "if(u_visual>0.5 && u_cloud_motion.y>0. && u_sky_fog==0 && u_fade_at.w<0.5)" in sample
    and "camera_ray(vec2(pixel.x,pixel.y-120.)" in cloud_shader
    and "if(u_cloud_haze.w==3.)return jupiter_streams(ray);" in cloud_shader
    and "if(u_cloud_haze.w==4.)return triton_nitrogen_haze(ray);" in cloud_shader
    and "vec3 centre=normalize(u_cloud_light.xyz);" in cloud_shader
    and "vec2 point=vec2(dot(ray,right),dot(ray,north))/.06104854;" in cloud_shader
    and "vec2 high=wind*cloud_plane(ray,.065,u_cloud_motion.w)*vec2(.82,2.15)+vec2(-3.,1.)*phase;" in cloud_shader
    and "vec2 low=wind*cloud_plane(ray,.018,u_cloud_motion.z)*vec2(.86,2.7)+vec2(-7.,2.)*phase;" in cloud_shader
    and "if(u_cloud_haze.w==5.)return antarctic_wind(ray);" in cloud_shader
    and "vec2 high=wind*cloud_plane(ray,.055,u_cloud_motion.w)*vec2(.80,2.35)+vec2(-6.,2.)*phase;" in cloud_shader
    and "float ice_haze=smoothstep(.02,.09,up)*(1.-smoothstep(.19,.39,up));" in cloud_shader
    and "if(u_cloud_haze.w==3.)return palette_share;" in cloud_shader
    and "if(u_cloud_haze.w==3. && u_sky_shape.w!=2) return true;" in sample
    and "vec4 towers=jupiter_tower_sample(at);" in sample
    and "atmosphere=towers.rgb+atmosphere*(1.-towers.a);" in sample
    and "if (u_sky_shape.w == 1 && at.y < float(u_sky_grown.y))" in sample
    and "cloud_scene_uniforms(s_temp_tex_prog,&s_cloud_tiles_between,&s_cloud_between,&s->night_view," in presenter
    and "s_temp_cloud_fog=atmospheric_fog && s_cloud_tiles_between.enabled;" in presenter
    and "night_prepare_programs(&s_night_between,0);" in presenter
    and "cloud_fog_uniform(s_temp_tex_prog,&s_cloud_tiles_between,s_temp_cloud_fog,preserve_sky_state);" in presenter,
    "the new atmosphere is presentation-only, uses a captured game clock and frame's camera in both contexts, "
    "and follows the same validated band as the copied or retained picture",
)
require(
    "profile->medium == SKY_ATMOSPHERE_ORBIT_EARTH" in clouds
    and "orbit ? sky_orbit_phase(" in clouds
    and "field->attempted && field->orbit == orbit" in clouds
    and "field->orbit ? GL_CLAMP_TO_EDGE : GL_REPEAT" in clouds
    and "float along=distance*dot(ray,centre)" in cloud_shader
    and "orbit_map(cloud_normal)+vec2(cloud_phase,0.)" in cloud_shader
    and "albedo*=1.-orbit_cloud_shadow(normal,sun,map_uv,cloud_phase,incidence,lod)" in cloud_shader
    and "if(incidence<=.02)return 0.;" in cloud_shader
    and "float venus=orbit_distant_light(" in cloud_shader
    and "float jupiter=orbit_distant_light(" in cloud_shader
    and sample.index("cloud_panorama_palette(v_clut.x,g_row)){rgb=u_semipass>=3?vec3(0.):orbit_earth(")
    < sample.index("if(!sky_sample_at(at,rgb,stp))")
    and "u_cloud_haze.w==6. && u_sky_fog==0" in sample,
    "Orbiting Habitat replaces only tagged sky tiles with a spherical planet using the captured camera and clock",
)
require(
    "if(u_cloud_haze.w==7.)return dream_storm(ray);" in cloud_shader
    and "SKY_ATMOSPHERE_DREAM_STORM ? sky_dream_phase(" in clouds
    and "3.*bend-5.*phase" in cloud_shader
    and "3.15*radius+4.*phase" in cloud_shader
    and "ribbon*(.28+.52*pulse)" in cloud_shader
    and "colour=ray.y>=0.?dream_vortex(ray,phase,footprint):dream_abyss(ray,phase,footprint);" in cloud_shader
    and "horizon=1.-smoothstep(0.,.31,abs(ray.y))" in cloud_shader
    and "return mix(colour,glow,horizon);" in cloud_shader
    and sample.index("cloud_panorama_palette(v_clut.x,g_row)){rgb=u_semipass>=3?vec3(0.):dream_storm(")
    < sample.index("if(!sky_sample_at(at,rgb,stp))"),
    "Dream fills both hemispheres of the tagged sky with a continuous moving storm without adding scene lighting",
)
require(
    "if(u_cloud_haze.w==8.)return moonlit_mountains(ray);" in cloud_shader
    and "if(u_cloud_light.w>0.)sky=moonlit_disk(sky,ray,footprint);" in cloud_shader
    and "vec3 centre=normalize(u_cloud_light.xyz);" in cloud_shader
    and "vec2(-4.,1.)*phase" in cloud_shader
    and "vec2(-9.,3.)*phase" in cloud_shader
    and "vec3 colour=col5(sky_texel(at.x,at.y,false));" in renderer
    and "return vec2(clear,distant*(1.-clear));" in renderer
    and "moonlit_ridge_texel(cell+ivec2(1,1)),f.x),f.y)" in renderer
    and "return ridge*(1.-smoothstep(46.,72.,row));" in cloud_shader
    and "u_cloud_haze.w==8. && u_sky_grown.z==1" in sample
    and "cloud_panorama_palette(v_clut.x,g_row) && g_row==int(u_cloud_palette.y)" in sample
    and sample.index("rgb=u_semipass>=3?vec3(0.):moonlit_panorama(at)")
    < sample.index("if(!sky_sample_at(at,rgb,stp))"),
    "Prison has moonlit cloud fronts and keeps both layers of the source skyline with a soft fade into the valley",
)
require(
    "if(u_cloud_haze.w==9.)return fortress_storm(ray);" in cloud_shader
    and "vec2(7.,-3.)*phase" in cloud_shader
    and "vec2(-14.,5.)*phase" in cloud_shader
    and "return peak>=14 || (peak>=5 && (green>red || blue>red));" in renderer
    and "return clear?vec4(0.,0.,0.,1.):vec4(col5(raw),0.);" in renderer
    and "fortress_ridge_texel(cell+ivec2(1,1)),f.x),f.y)" in renderer
    and "u_cloud_haze.w==9. && u_sky_grown.z==1" in sample
    and sample.index("rgb=u_semipass>=3?vec3(0.):fortress_panorama(at)")
    < sample.index("if(!sky_sample_at(at,rgb,stp))"),
    "Fortress blends wind-driven green storm fronts into a muted horizon without replacing the original rock texture",
)
smoke = read("src/game/render/factory_smoke_gl.inc")
require(
    "camera_aux_triangle(buffer,&count,triangle,6,5" in smoke
    and "factory_smoke_mesh(&night->aux" in night
    and "night_window_mesh(night, eye, yaw, lens" in night
    and "night_terrain_mesh(night, eye, yaw, lens" in night
    and "triangle[i*9+5]=v->page==0xFFFFu?(float)(v->clut&1u):0.0f;" in night
    and "camera_aux_triangle(&night->aux,&count,triangle,9,7" in night
    and "texel=tile.y==65535?(supplied_mesh!=0?translucent_uv" in night
    and "source_depth_scale=ray.z" in night
    and "source_depth_scale/gl_FragCoord.w" in night,
    "all additional sky geometry is clipped by the common Panini strips and its fog uses source depth",
)
require(
    "if (night_terrain_needs_refresh(mesh, current.camera[3], wants_source))" in night
    and "night_terrain_refresh(mesh, current.camera[3], psx_host_mono_ms()," in night
    and "psx_game_night_geometry, night_upload_terrain, night, realloc);" in night
    and "psx_camera_fog_exit_visible(atan((horizon-120.0)/focal_y)" in night,
    "the actual renderer uses the retryable terrain cache and the true upper view keeps needed fog meshes",
)
terrain_prepare = between(night, "static int night_prepare_terrain_frame(", "static NightView night_view(")
require(
    "if (!night_terrain_source_ready(&night->terrain)) return 0;" in terrain_prepare
    and "frame->window_count < 0 || (frame->window_count && !night_aux_bind" in terrain_prepare
    and terrain_prepare.index("frame->window_count = night_window_mesh(")
    < terrain_prepare.index("fog_cull = fog_cull && frame->window_count == 0;")
    < terrain_prepare.index("night->projected_fog_cull == fog_cull")
    < terrain_prepare.index("frame->terrain_count = night_terrain_mesh(")
    and "night_terrain_fog_row(lens, width / (2.0 * lens.focal_x), ceiling, start, end, frame.window_count)" in night
    and "frame->terrain_count < 0 || (frame->terrain_count && !night_aux_bind" in terrain_prepare
    and "stride==3?&night->aux_window_vbo:&night->aux_vbo" in night
    and "has_windows, needs_terrain, vram, &frame)) {\n                night->outdoor_exposure = fmaxf(outside, basin);"
    in night,
    "the replacement is committed only after the required meshes are ready in separate buffers",
)

require(
    '"  if (u_visual > 0.5 && v_sky_on != 0 && sky_column < 0.0) {\\n"' in vertex
    and '"    float down = max(u_sky_frame.w, 0.0); p.y += down; v_sky.yw += vec2(down);\\n"' in vertex
    and "vp[27] = world_flow ? lava_uv[i][1] : (s_sky_column < 0.0f && ys[i] == s_sprite_y ? -s_sky_column : s_sky_column);"
    in renderer
    and "floorf(fabsf(column) + 0.5f)" in renderer
    and "gr_set_sky_column(bottom_edge ? -column : column);" in gpu,
    "only the visual bottom edge of a fixed background follows the horizon, with matching panorama coordinates",
)

require(
    "if (sky_view.camera[3] >= 0 && !(sky_view.fog_end > sky_view.fog_start)) sky_view.view = -1;"
    in between(renderer, "static void glb_wide_clear_view(", "static void glb_wide_clear("),
    "the terrain mask needs a fog range, while standalone skyboxes can draw without one",
)

print("Disruptor sky pass source contract: PASS")
