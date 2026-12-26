#!/usr/bin/env python3
"""Source contract for the experimental smooth distance fade: the law in the mirror's shaders, the presenter's copy, the setting."""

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
texture_vertex_shader, _, texture_fragment_shader = renderer.partition("static const char *TEX_VS =")[2].partition(
    "static const char *TEX_FS ="
)
texture_fragment_shader = texture_fragment_shader.partition("/* Quad blit:")[0]
factory = read("psxrecomp/runtime/src/gpu_gl_factory_water.c.inc")
presenter = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")
thread = read("psxrecomp/runtime/src/gpu_gl_render_thread.c.inc")
arena = read("src/game/render/render_arena.cpp")
menu = menu_text(ROOT)
enhancements = read("src/game/ui/menu/tab_enhancements.cpp")
options = read("src/game/settings/options.cpp")
saved = read("src/game/settings/saved.cpp")
launcher = read("src/launcher/launcher_settings.cpp") + read("src/game/settings/pages.h")

sign_image = factory.partition("const uint factory_sign_texels[390] = uint[390](")[2].partition(");")[0]
sign_words = [int(word, 16) for word in re.findall(r"0x([0-9A-F]{8})u", sign_image)]
sign_ink = {
    divmod(word_index * 8 + nibble, 52)
    for word_index, word in enumerate(sign_words)
    for nibble in range(8)
    if ((word >> (4 * nibble)) & 15) >= 10
}
sign_bands = (range(4, 11), range(12, 47), range(49, 56))
require(
    len(sign_words) == 390
    and 0 in sign_words
    and all(3 <= column < 49 and any(row in band for band in sign_bands) for row, column in sign_ink)
    and all(any(row in band for row, _ in sign_ink) for band in sign_bands)
    and all(column != 25 for row, column in sign_ink if row in sign_bands[0])
    and all(column != 26 for row, column in sign_ink if row in sign_bands[2]),
    "The warning sign keeps both labels and its emblem inside the plate and leaves a gap at the lettering joints",
)

pool = '"  if (family == 2) { color = factory_water_sample(point, side, phase); return true; }\\n"'
river_visibility = '"  float visibility = float(299 - g_row) * (1.0 / 11.0);\\n"'
water_texel = factory.partition("vec3 factory_water_texel(")[2].partition("vec3 factory_water_sample(")[0]
require(
    '"  if (side == 5 && phase == 1 &&\\n"' in water_texel
    and "phase = 0;" in water_texel
    and water_texel.index("mod(vec2(pos)") < water_texel.index("phase = 0;") < water_texel.index("int word = vram_at(")
    and len(re.findall(r"pos\.x >= \d+ && pos\.x < \d+ && pos\.y >= \d+ && pos\.y < \d+", water_texel)) == 4,
    "The four pale rectangles use the adjacent pool phase at their wrapped texture coordinates",
)

require(
    "factory_water_color(sample_uv, g_water_family, water_color)) rgb = water_color;" in renderer
    and pool in factory
    and river_visibility in factory
    and factory.index(pool) < factory.index(river_visibility)
    and '"  color = mix(color, mix(' in factory[factory.index(river_visibility) :]
    and ', visibility);\\n"' in factory[factory.index(river_visibility) :],
    "Chemical Factory tint applies only to the river and has zero strength on its fully fogged palette row",
)

require(
    "const int fortress = s_level_material_mission == 13;" in factory
    and "psx_fortress_pool_atlas_index(page, u, v) >= 0 ? 2 : 0;" in factory
    and "if (y < 6 || y >= 16 || index < 0 || index >= 27) return false;" in factory
    and "side = 3; tile = 8 - index % 9; phase = index / 9;" in factory
    and "int index = 15 + 9 * phase - tile;" in water_texel
    and "cell = ivec2(36 + index / 10, 6 + index % 10);" in water_texel
    and "v_clut.y < 240 ? 228 : 300" in factory
    and renderer.count("water_clut_base(g_water_family)") == 2,
    "Fortress converts only its pool's 27 cells to continuous coordinates and samples all phases in its own palette",
)

water_sample = factory.partition("vec2 water_sample_position(")[2].partition("vec3 factory_water_sample(")[0]
edge_stretch = water_sample.partition('"  if (side != 3) {\\n"')[2].partition('"  }\\n"')[0]
require(
    '"  vec2 at = point - 0.5;\\n"' in water_sample
    and "at = point - 0.65" in edge_stretch
    and water_sample.count("at = point - 0.65") == 1,
    "The world-aligned Fortress pool samples its continuous atlas without distorting every tile edge",
)

dream_sample = factory.partition("bool dream_lava_sample(")[2].partition("int mars_river_raw(")[0]
require(
    "any(equal(colors, ivec4(0)))" in dream_sample
    and "((colors.x | colors.y | colors.z | colors.w) & 0x8000) != 0" in dream_sample
    and "if (!dream_lava_sample(point + vec2" in dream_sample
    and "if (!dream_lava_sample(ripple, 11, fine)) return false;" in dream_sample
    and "bool world_flow_nearest = g_water_family == 1 && world_flow_palette(v_clut.y) && (mode == 0 || mode == 3);"
    in renderer
    and "g_water_family != 0 && !world_flow_nearest && stp == 0" in renderer,
    "Dream must validate every colour tap and keep the existing filtered opacity when its replacement is unsafe",
)

mars_sample = factory.partition("int mars_river_raw(")[2].partition("int io_lava_raw(")[0]
require(
    "int index = 17 + 23 * ((pos.y / 32) * 2 + pos.x / 32);" in mars_sample
    and "vec2 drift = point * 1.25 + vec2(96.0, -160.0) * (tick / 1024.0);" in mars_sample
    and "(drift.y + 0.5 * drift.x) / 64.0 + tick / 128.0" in mars_sample
    and "(drift.x - 0.25 * drift.y) / 64.0 - tick / 256.0" in mars_sample
    and mars_sample.count("if (!mars_river_sample(") == 1
    and "any(equal(colors, ivec4(0)))" in mars_sample
    and "((colors.x | colors.y | colors.z | colors.w) & 0x8000) != 0" in mars_sample
    and "if (detail <= 0.0) { color = mean; return true; }" in mars_sample,
    "Mars continuously warps one coherent 64-texel source phase, wraps its clock and drops unresolved detail without extra samples",
)

io_sample = factory.partition("int io_lava_raw(")[2].partition("bool factory_water_color(")[0]
require(
    "pos = ivec2(mod(vec2(pos), 96.0));" in io_sample
    and "int index = 5 * ((pos.y / 32) * 3 + pos.x / 32) + phase;" in io_sample
    and "any(equal(colors, ivec4(0)))" in io_sample
    and "((colors.x | colors.y | colors.z | colors.w) & 0x8000) != 0" in io_sample
    and "float cycle = mod(tick, 64.0) * (5.0 / 64.0);" in io_sample
    and "if (!io_lava_sample(drift, (phase + 1) % 5, following)) return false;" in io_sample
    and "vec2 drift = point + vec2(48.0, -96.0) * (tick / 1024.0);" in io_sample
    and "if (detail <= 0.0) { color = mean; return true; }" in io_sample
    and "psx_io_lava_point(ids[j],s_static_fog_origin.offset,out->flow[j])"
    in read("psxrecomp/runtime/src/gpu_scene_material.c.inc")
    and "((visual_flags&2) && psx_io_lava_stretched(pid))" in renderer
    and "psx_io_lava_partial_spike(xs,ys,pz,s_off_x,s_off_y," in renderer
    and "if(!canonical)return;\n        cut_corners=0;\n        if(!(visual_flags&2))visual_flags=1;" in renderer
    and "const int source_corner = deferred || wrapped_io ? 0 : i;" in renderer
    and "if (family == 1 && io_lava_palette(v_clut.y)) return 204;" in factory
    and "const int io = s_level_material_record_mission == 9;" in thread
    and "(io ? psx_io_lava_atlas_index(page, u, v) :" in thread,
    "Io uses all five actual coherent lava phases in a continuous world mosaic, with cheap unresolved-distance sampling",
)

require(
    "if (side == 3) index = fortress_water_index(pos, phase, index);" in water_texel
    and "packed_entry != 0 && (packed_entry & 255) == index ? packed_entry >> 8 : index" in factory
    and "return col5(vram_at(v_clut.x + index, g_row));" in water_texel
    and "fortress_water_patch_uniforms(s_tex_prog);" in renderer
    and "fortress_water_patch_uniforms(p);" in presenter
    and "fortress_water_patch_bind();" in presenter,
    "The Fortress seam indices are conditional on the source and still use its current fog palette in both presenters",
)

packed_water_patch = factory.partition("static const uint16_t fortress_water_patch_entries[][2] = {")[2].partition(
    "};"
)[0]
water_patch_slots = [int(index) for index in re.findall(r"\{\s*(\d+), 0x[0-9A-F]{4}u\}", packed_water_patch)]
require(
    bool(water_patch_slots) and water_patch_slots == sorted(set(water_patch_slots)) and water_patch_slots[-1] < 96 * 36,
    "Fortress patch data has unique addresses inside the upload texture",
)

river_flow = factory.partition(pool)[2].partition(river_visibility)[0]
river_speeds = re.findall(r"vec2\((-?\d+(?:\.\d+)?), (-?\d+(?:\.\d+)?)\) \* time", river_flow)
require(
    "float time = tick / 1024.0;" in river_flow
    and len(river_speeds) == 2
    and all(float(component).is_integer() for speed in river_speeds for component in speed),
    "River layers complete whole 64-texel repeats when the 16-bit tick wraps",
)

require(
    '    "    float old_z=1.0/(v_fade.x*u_fade_at.z);\\n"\n'
    '    "    float range=(1.0+u_fade.w*abs(v_fade.y-u_fade_at.x)/u_fade_at.y)/(v_fade.x*u_fade_at.z);\\n"\n'
    '    "    if(v_source_range_valid!=0){old_z=v_source_range.y/u_fade_at.z; range=(1.0+u_fade.w*abs(u_view_source.z*v_source_range.x/v_source_range.y)/u_fade_at.y)*old_z;}\\n"\n'
    '    "    else if(camera_active()>0.5){vec3 ray=camera_pixel_ray(gl_FragCoord.xy); old_z*=ray.z; range=(1.0+u_fade.w*abs(u_view_source.z*ray.x/max(ray.z,0.0001))/u_fade_at.y)*old_z;}\\n"\n'
    '    "    float into = (range - u_fade.x)/(u_fade.y*float(rows));\\n"\n'
    '    "    float ramp = float(rows)*(into > 0.0 ? pow(min(into, 1.0), max(u_fade_power, 1.0)) : into);\\n"\n'
    '    "    level = clamp(ramp, 0.0, float(rows - 1));\\n"\n'
    '    "    past = clamp(ramp - float(rows - 1), 0.0, 1.0);\\n"\n'
    '    "    if (u_dissolve.y > 0.5) {\\n"\n'
    '    "      dissolve = smoothstep(u_dissolve.x, u_dissolve.w, old_z);\\n"\n'
    '    "      if (night) dissolve = max(dissolve, (u_clear.w-1.0)*smoothstep(0.0,1.0,past));\\n"\n'
    '    "    }\\n"\n'
    '    "    g_row = first + int(level);\\n"\n'
    in renderer
    and '    "  int first = rows > 1 && v_fade.x > 0.0 && v_depth != 2 ? v_fade_first.x : -1;\\n"\n'
    '    "  if (first >= 0) {\\n"\n'
    in renderer
    and '    "  int rows = int(u_fade.z + 0.5); float level = -1.0, dissolve = 0.0, past = 0.0;\\n"\n' in renderer
    and '    "    if (u_fade_blocks[i].x == v_clut.x && v_clut.y >= u_fade_blocks[i].y && v_clut.y < u_fade_blocks[i].y + rows) return u_fade_blocks[i].y;\\n"\n'
    in renderer
    and "fade_first_row(int rows)" in texture_vertex_shader
    and "flat out ivec2 v_fade_first;" in texture_vertex_shader
    and "fade_first_row(" not in texture_fragment_shader
    and "flat in ivec2 v_fade_first;" in texture_fragment_shader
    and '    "  v_fade_first.x = rows > 1 && v_depth != 2 ? fade_first_row(rows) : -1;\\n"\n' in renderer
    and '    "  v_fade_first.y = (v_raw & 0x200000) != 0 && v_depth != 2 ? '
    '(rows == 12 ? v_fade_first.x : fade_first_row(12)) : -1;\\n"\n'
    in renderer
    and '    "    int base = first >= 0 ? first : v_fade_first.y;\\n"\n' in renderer
    and "    publish_fade_blocks();\n" in arena
    and "    const uint32_t table = psx_mod_read_word(kDescriptors), count = psx_mod_read_word(kDescriptorCount);\n"
    in arena,
    "a pixel's fade level is its range past the fade's start in rows: the range is the depth, more by a share of the step aside, "
    "and the palette's block of rows begins at the row a level's texture descriptor names, a palette no descriptor names keeps the game's row",
)
require(
    '    "  bool mix_rows = level >= 0.0 && row_part > 0.0 && int(level) < rows - 1 && u_semipass < 3;\\n"\n'
    in renderer
    and '#define TEX_FOG_BLEND_BEGIN "  if (mix_rows) {\\n"' in renderer
    and '    "  if (v_sky_on != 0 ? !sky_sample(rgb, stp)\\n"\n'
    '    "                    : !sample_texture(sample_uv, rgb, stp, opacity) && (glyph == 0 || !glyph_edge(sample_uv, glyph, rgb, stp))) discard;\\n"\n'
    "    TEX_FOG_BLEND_BEGIN\n"
    '    "    vec3 next; int next_stp; float next_opacity = 0.0; g_row += 1;\\n"\n'
    '    "    if (v_sky_on != 0 ? sky_sample(next, next_stp) : sample_texture(sample_uv, next, next_stp, next_opacity)) {\\n"\n'
    '    "      rgb = mix(rgb, next, row_part);\\n"\n'
    '    "      if (opacity > 0.0 || next_opacity > 0.0) {\\n"\n'
    '    "        opacity = mix(opacity, next_opacity, row_part); stp = opacity >= 1.0 ? 0 : 1; }\\n"\n'
    '    "    }\\n"\n'
    '    "  }\\n"\n'
    in renderer
    and '    "  g_row = v_clut.y;\\n"\n' in renderer
    and renderer.count("), g_row);\\n") == 4
    and "v_clut.y);\\n" not in renderer,
    "the texel is taken from the row of the level and mixed with the next row by the level's fraction, and a triangle "
    "with no fade is sampled from its own row as before",
)
require(
    '    static const char fading[] = "  v_fade = (u_visual > 0.5 && abs(a_camz) > 16.0 && a_visual_flags > 1.5) ? vec2(1.0/abs(a_camz*view_den), a_pos.x) : vec2(-1.0, 0.0);\\n"\n'
    in renderer
    and "depth_writing_shader(GEO_VS, 4, 0), *tex_vs = depth_writing_shader(TEX_VS, 12, 1);" in renderer
    and '    "void main(){ v_uv = a_uv; v_col = a_col; v_fade = vec2(-1.0, 0.0); v_source_range=vec2(0.0); v_source_range_valid=0;\\n"\n'
    in renderer
    and "v_source_range=vec2((source_x-u_view_source.x)*z/u_view_source.z,z);v_source_range_valid=1;" in renderer,
    "only the display mirror fades, and only the world's own triangles with a depth: the game's picture and a sprite keep the row the game chose",
)
require(
    "static int s_smooth_fade = 0, s_fade_rows = 0;\n" in renderer
    and "    p_glUniform4f(fade, s_fade_start, s_fade_step, s_smooth_fade ? (float)s_fade_rows : 0.0f, s_fade_side);\n"
    in renderer
    and "    p_glUniform4f(at, (float)g_wide_cur_base + s_yaw_center_x, s_yaw_center_x > 0.0f ? s_yaw_center_x : 160.0f, nearer, s_uv_view ? 1.0f : 0.0f);\n"
    in renderer
    and "    hr_begin(1);\n    p_glUseProgram(s_tex_prog);\n    smooth_fade_uniforms(s_tex_uFade, s_tex_uFadeAt, s_tex_uFadePower, s_tex_uFadeBlocks, s_tex_uFadeBlockCount, 1.0f);\n    edge_dissolve_batch(s_tex_uDissolve, s_tex_uClear, semi, s_mask_check);\n"
    in renderer
    and "    p_glUseProgram(material->program);\n"
    "    geometry_visual_uniforms(u->visual, material->camera, u->options, &u->lens, 1);\n"
    in renderer
    and "    native_bind_geometry(material, dx);\n"
    "    smooth_fade_uniforms(u->fade, u->fade_at, u->fade_power, u->fade_blocks, u->fade_block_count, 1.0f);\n"
    in renderer
    and renderer.count("smooth_fade_uniforms(") == 3
    and "    s_fade_rows = rows; s_fade_start = start; s_fade_step = step > 0.0f ? step : 1.0f; s_fade_side = side;\n"
    in renderer,
    "the fade is off until it is switched on and the game has said its rows, and a textured batch is told its numbers with its own program bound",
)
require(
    '            "  v_fade = (a_visual_flags > 1.5 && a_order > -0.9999 && a_order < 0.9999) ? vec2((1.0 - view_order)/32.0, a_visual_pos.x) : vec2(-1.0, 0.0);\\n"\n'
    in presenter
    and presenter.count(
        "smooth_fade_uniforms(u->fade, u->fade_at, u->fade_power, u->fade_blocks, u->fade_block_count, s_temp_fade_nearer);"
    )
    == 2
    and '    TEMP_U(fade,"u_fade"); TEMP_U(fade_at,"u_fade_at"); TEMP_U(fade_power,"u_fade_power"); TEMP_U(fade_blocks,"u_fade_blocks"); TEMP_U(fade_block_count,"u_fade_block_count"); TEMP_U(dissolve,"u_dissolve"); TEMP_U(clear,"u_clear");\n'
    in presenter
    and "    if (!s->mesh_stats.departed_faces || p->width!=s->width || p->scale!=s->scale) return;\n"
    "    s_temp_fade_nearer=covered ? TEMP_ORDER_CLEARANCE : 1.0f;\n"
    in presenter
    and "    s_temp_scene_depth=1; s_temp_underlaying=0;\n    s_temp_fade_nearer=1.0f;\n}\n" in presenter
    and "    return depth>16.0f ? 1.0f-32.0f/depth : TEMP_ORDER_NEAR;\n" in presenter,
    "an in-between frame fades as the real ones do: its depth comes back out of the order it sorts by, and a carried face "
    "drawn nearer than its surface is faded by the surface's depth",
)
require(
    "    disruptor_far_rendering_drawn_distances(&far_distance, &fade_start);\n" in arena
    and "    disruptor_far_rendering_fog_ramp(&ramp_start, &ramp_length, &ramp_power);\n" in arena
    and "    gl_renderer_set_palette_fade(12, 8.0f * static_cast<float>(ramp_start), 8.0f * static_cast<float>(ramp_length) / 12.0f, 0.375f);\n"
    in arena,
    "the game fades in twelve rows of 64 units of its range from the start its renderer gets, its own or the draw distance's, and counts "
    "three eighths of the step aside: "
    "the renderer's depth is eight to a unit",
)
require(
    "    toggle<&Settings::has_smooth_fade, &Settings::smooth_fade>(\n"
    '        "disruptor.smooth_fade", "Smooth Distance Fade", 1,\n'
    in options
    and "The world's far edge dissolves instead of appearing in squares\", needs_geometry),\n" in options
    and '        if (d.contains("smooth_fade")) try_get([&]{\n            s.smooth_fade = toml::find<bool>(d, "smooth_fade");\n            s.has_smooth_fade = true;\n'
    in saved
    and '        if (s.has_smooth_fade)\n            f << "smooth_fade = " << (s.smooth_fade ? "true" : "false") << "\\n";\n'
    in saved
    and "s.has_occlusion_strength || s.has_smooth_fade ||" in saved
    and '    {"disruptor.smooth_fade", Page::graphics},\n' in launcher,
    "older files and replay profiles still support the smooth fade key",
)
require(
    'option_toggle("disruptor.smooth_fade"' not in menu
    and "key == smooth_fade_key" in options
    and "!always_enabled(key)" in launcher
    and "    if (!replay || !settings.has_smooth_fade) {\n"
    "        settings.has_smooth_fade = true;\n"
    "        settings.smooth_fade = true;\n"
    "    }\n"
    "    gl_renderer_set_smooth_fade(settings.smooth_fade);\n"
    in menu,
    "the fade is automatic in the game and absent from both menus, with a recorded choice still available to capsule playback",
)
require(
    '    "uniform vec4 u_dissolve;' in renderer
    and '    s_tex_uDissolve = p_glGetUniformLocation(s_tex_prog, "u_dissolve");\n    s_tex_uClear = p_glGetUniformLocation(s_tex_prog, "u_clear");\n'
    in renderer
    and '    "uniform vec4 u_clear;' in renderer
    and '    "  if (dissolve > 0.0 && u_dissolve.z < 0.5 && (u_semipass < 3 || u_visual_options.w > 0.0)) {\\n"\n'
    '    "    vec3 last; int last_stp; int row = g_row; g_row = first + rows - 1;\\n"\n'
    '    "    bool same = u_clear.w > 0.5 && sample_texture(sample_uv, last, last_stp);\\n"\n'
    '    "    g_row = row;\\n"\n'
    '    "    if (same && (v_raw & 1) == 0) last = clamp(last * v_col.rgb * 2.0, 0.0, 1.0);\\n"\n'
    '    "    if (!same || any(greaterThan(abs(last - u_clear.rgb), vec3(1.5/31.0)))) dissolve = 0.0;\\n"\n'
    in renderer
    and renderer.index('"  if (dissolve > 0.0 && u_dissolve.z < 0.5 && (u_semipass < 3 || u_visual_options.w > 0.0)) {')
    > renderer.index('"  if ((v_raw & 1) == 0) rgb = clamp(rgb * v_col.rgb * 2.0, 0.0, 1.0);\\n"')
    and renderer.index('"  if (dissolve > 0.0 && u_dissolve.z < 0.5 && (u_semipass < 3 || u_visual_options.w > 0.0)) {')
    < renderer.index('"  if (dissolve > 0.0 && dst_factor == 0.0) {')
    and "    if (w >= EDGE_CLEAR_WIDTH && h >= EDGE_CLEAR_HEIGHT && x <= s_area_x1 && y <= s_area_y1 && x + w - 1 >= s_area_x2 &&\n        y + h - 1 >= s_area_y2) {\n        s_clear_rgb[0] = r; s_clear_rgb[1] = g; s_clear_rgb[2] = b;\n        s_clear_known = 1;\n        s_clear_serial = s_present_serial;\n    }\n"
    in renderer
    and renderer.count("s_clear_known = 1;") == 1
    and renderer.count("s_clear_rgb[0] = ") == 1
    and "#define EDGE_DISSOLVE_BAND 512.0f " in renderer
    and "EDGE_DISSOLVE_FROM" not in renderer
    and "#define EDGE_CLEAR_WIDTH 256 " in renderer
    and "#define EDGE_CLEAR_HEIGHT 192\n" in renderer
    and '    "  if (dissolve > 0.0 && dst_factor == 0.0) {\\n"\n'
    '    "    if (u_visual_options.w > 0.0) discard;\\n"\n'
    '    "    if (u_semipass == 0) {\\n"\n'
    in renderer
    and '    "      if (u_dissolve.z < 0.5) rgb = mix(rgb, u_clear.rgb, dissolve);\\n"\n'
    '    "      else { rgb *= 1.0 - dissolve; dst_factor = dissolve; }\\n"\n'
    in renderer
    and "u_semipass >= 3) discard" not in renderer
    and renderer.index('"  if (dissolve > 0.0 && dst_factor == 0.0) {')
    > renderer.index('"  if (u_semimode == 4 && v_semi != 0 && stp != 0) {\\n"')
    and "void gl_renderer_set_edge_sky(int sky) {\n    const int32_t v[] = {sky};\n    if (rth_rec_call(RTH_EDGE_SKY, v, 1)) return;\n    s_edge_sky = sky != 0;\n}\n"
    in renderer
    and "void gl_renderer_set_edge_depth(float depth) {\n    int32_t v[1];\n    memcpy(v, &depth, sizeof v);\n    if (rth_rec_call(RTH_EDGE_DEPTH, v, 1)) return;\n    s_edge_depth = depth;\n}\n"
    in renderer
    and "    return s_smooth_fade && (s_edge_sky || s_clear_known) && s_fade_rows > 1 && s_edge_depth > EDGE_DISSOLVE_BAND && !s_uv_view;\n"
    in renderer
    and "    if (night || edge_dissolving()) dual_source_blend(0);\n    else glDisable(GL_BLEND);\n" in renderer
    and "    p_glBlendFuncSeparate(GL_ONE, PSXGL_SRC1_ALPHA, GL_ONE, GL_ZERO);\n" in renderer
    and "static int batch_dissolves(int semi, int check) { return edge_dissolving() && (semi < 0 || (semi == 4 && !check)); }\n"
    in renderer
    and "    p_glUniform4f(dissolve, s_edge_depth - EDGE_DISSOLVE_BAND, batch_dissolves(semi, check) ? 1.0f : 0.0f, s_edge_sky ? 1.0f : 0.0f,\n                  s_edge_depth);\n"
    in renderer
    and "    p_glUniform4f(clear, s_clear_rgb[0], s_clear_rgb[1], s_clear_rgb[2], s_clear_known ? 1.0f : 0.0f);\n"
    in renderer
    and "temporal_colour_without_depth" not in presenter
    and presenter.count("edge_dissolve_batch(u->dissolve,u->clear,c->semi,c->check);") == 3
    and "    if(depth_first)temporal_gap_fade_upload(u,&gap_fade);\n    else if(t){\n        smooth_fade_uniforms(u->fade, u->fade_at, u->fade_power, u->fade_blocks, u->fade_block_count, s_temp_fade_nearer);\n        edge_dissolve_batch(u->dissolve,u->clear,c->semi,c->check);\n        night_terrain_uniform(u->clear, &s_night_between);\n    }\n"
    in presenter
    and "    smooth_fade_uniforms(u->fade, u->fade_at, u->fade_power, u->fade_blocks, u->fade_block_count, s_temp_fade_nearer);\n    edge_dissolve_batch(u->dissolve,u->clear,c->semi,c->check);\n"
    in presenter
    and "    if (semi < 0) {\n        opaque_blend(night);\n" in renderer
    and presenter.count("opaque_blend(night)") == 4
    and "    } else if (c->semi<0) {\n        opaque_blend(night); temporal_mask(c->check,c->mask);\n        p_glUniform1i(u->pass,0);"
    in presenter
    and "    gl_renderer_set_edge_sky(disruptor_backdrop_tiles_sky_behind(psx_mod_read_word(kVBlanks)));\n"
    in read("src/game/render/render_arena.cpp")
    and "    gl_renderer_set_edge_depth(8.0f * static_cast<float>(far_distance + kCullReach));\n"
    in read("src/game/render/render_arena.cpp")
    and "constexpr uint32_t kCullReach = 160u;" in read("src/game/render/render_arena.cpp")
    and "            if (g_sky_seen) g_sky_at = cpu->read_word(kVBlanks);\n"
    in read("src/game/render/backdrop_tiles.cpp")
    and "constexpr uint32_t kSkyVBlanks = 300u;" in read("src/game/render/backdrop_tiles.cpp"),
    "under the smooth fade the world dissolves over the last 64 units before the depth the game drops whole polygons at (far + 160, "
    "the drawn far, so the edge margin does not move it) while the game draws the sky behind it (a sky tile "
    "in the last five seconds), or where its texture's last fog shade is within a step of the frame's background (the last "
    "fill over the whole drawing area). Indoor fog blends into the clear colour so grown copies cannot show through. "
    "The sky still shows through via the second blend output. Fillers and outlines are dropped, depth kept, "
    "for the void fill and the rim eraser read depth as geometry",
)
finish = (
    '    "  if (past > 0.0 && u_semipass < 2 && dst_factor == 0.0 && u_clear.w > 0.5 && u_fade_at.w < 0.5 &&\\n"\n'
    '    "      all(lessThanEqual(abs(rgb - u_clear.rgb), vec3(1.5/31.0)))) {\\n"\n'
    '    "    rgb = mix(rgb, u_clear.rgb, past);'
)
require(
    renderer.count(finish) == 1
    and renderer.index('"  if (u_semimode == 4 && v_semi != 0 && stp != 0) {\\n"')
    < renderer.index(finish)
    < renderer.index('"  if (dissolve > 0.0 && dst_factor == 0.0) {'),
    "past the last fog row the smooth fade goes on into the frame's background, for an opaque texel whose last shade is "
    "within a step and a half of it: the level's palettes stop a five-bit step short of their fog, which left the bright "
    "edges of far shapes as faint lines. The UV view keeps its values",
)
require(
    "if(u_sky_fog!=0 && u_cloud_motion.y>0. && u_visual>0.5 && u_fade_at.w<0.5 && u_clear.w>0.5 &&" in renderer
    and "first>=0 && level>float(rows-2)" in renderer
    and "v_sky_on==0 && v_semi==0 && u_semipass==0 && dst_factor==0.0" in renderer
    and "u_visual_options.w>0.0 && u_visual_options.w!=3.0 && first>=0 && level>float(rows-2)" in renderer
    and "u_visual_options.w!=3.0 && first>=0 && level>haze_start" in renderer
    and "haze_start=u_cloud_haze.z>2.?max(0.,float(rows)-u_cloud_haze.z):float(rows-2);" in renderer
    and "#define DEPTH_RESTORE_PASS 3.0f" in renderer
    and "p_glUniform4f(u->options,0,0,s->tint,DEPTH_RESTORE_PASS);" in presenter
    and "if ((u_visual_options.w == 2.0 || u_visual_options.w == 3.0) && past >= 1.0) discard;" in renderer
    and "rgb=mix(rgb,cloud_fog_colour(u_clear.rgb),max(weight,dissolve));dissolve=0.;" in renderer
    and renderer.index(finish)
    < renderer.index("rgb=mix(rgb,cloud_fog_colour(u_clear.rgb),max(weight,dissolve));dissolve=0.;")
    < renderer.index('"  if (dissolve > 0.0 && dst_factor == 0.0) {'),
    "a successfully drawn dynamic backdrop gives the last fog rows of true opaque world faces the directional sky "
    "colour without revealing other geometry in the destination or changing the depth-only path",
)
thread = read("psxrecomp/runtime/src/gpu_gl_render_thread.c.inc")
require(
    '    "  if ((v_raw & 0x100000) != 0 && u_clear.w > 0.5 && u_fade_at.w < 0.5) rgb = u_clear.rgb;  /* RAW_SKY */\\n"\n'
    in renderer
    and renderer.index('"  if ((v_raw & 1) == 0) rgb = clamp(rgb * v_col.rgb * 2.0, 0.0, 1.0);\\n"')
    < renderer.index('"  if ((v_raw & 0x100000) != 0')
    and "#define RAW_SKY 0x100000" in renderer
    and "    if (!edge_dissolving() || !s_clear_known || s_clear_serial != s_present_serial || depth > 1 || !s_vram ||\n"
    in renderer
    and "            if (fabsf(v - s_clear_rgb[c]) > 1.5f / 31.0f) return 0;\n" in renderer
    and "        s_clear_known = 1;\n        s_clear_serial = s_present_serial;\n" in renderer
    and "static void gl_perf_present_enter(void) {\n    s_present_serial++;\n" in renderer
    and "    const int sky_raw = ctx_sky_fogged() && sky_ends_in_clear(texpage, clut_x, clut_y, col, rawtex) ? RAW_SKY : 0;\n"
    in renderer
    and "    if (gpu_sky_fogged()) flags |= RTHF_SKY;\n" in thread
    and "    s_rthx_sky = (flags & RTHF_SKY) != 0;\n" in thread,
    "a sky tile at its opening's last fog step whose whole palette is within a step and a half of this frame's "
    "background is drawn in it while the edge dissolves: the sky palettes stop a step short of the background, and a "
    "far wall dissolving at the draw edge showed them as a patch. The flag goes with the primitive through the render "
    "thread, and a background not filled this frame is not used",
)
require("    disruptor_contract(smooth_fade)\n" in cmake, "this contract must remain registered")

night_draw = read("src/game/render/night_sky_gl.inc").partition("static int night_draw(")[2]
require(
    "const GLboolean depth_clamp = sky == NIGHT_TERRAIN && (!preserve || glIsEnabled(PSXGL_DEPTH_CLAMP));" in night_draw
    and night_draw.count("if (depth_clamp) glDisable(PSXGL_DEPTH_CLAMP);") == 1
    and night_draw.count("if (depth_clamp) glEnable(PSXGL_DEPTH_CLAMP);") == 1
    and night_draw.index("glDisable(PSXGL_DEPTH_CLAMP)")
    < night_draw.index("glDrawArrays(GL_TRIANGLES, 0, frame.solid_count)")
    < night_draw.index("glEnable(PSXGL_DEPTH_CLAMP)"),
    "the Triton fog mesh must clip faces at the near plane and restore the guest renderer's depth clamp",
)

print("Disruptor smooth fade source contract: PASS")
