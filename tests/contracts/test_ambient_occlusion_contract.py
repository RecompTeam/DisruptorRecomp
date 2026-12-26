#!/usr/bin/env python3
"""Source contract for the ambient occlusion: its marks in the mirror, its switches and the setting."""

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
settings = read("src/game/settings/game_user_settings.h")

require("    disruptor_contract(ambient_occlusion)\n" in cmake, "this contract is registered")

ao_shader = read("psxrecomp/runtime/shaders/ambient_core.glsl")
require(
    '#include "ambient_core.inc"' in renderer
    and '#include "ambient_core.glsl"' in read("psxrecomp/runtime/shaders/ambient.frag"),
    "both renderers run the same ambient occlusion kernel",
)
depth_shader = between(renderer, "#define SSAO_DEPTH_GLSL", "/* Scalable ambient obscurance")
require(
    "float half_pixel = 0.5*u_ao.w*u_texel.y;" in ao_shader
    and depth_shader.index("uv.y < band.y - half_pixel || uv.y >= band.w + half_pixel")
    < depth_shader.index("texture(u_depth, uv)")
    and "return ao_cam(uv, u_uv_rect, half_pixel);" in ao_shader,
    "SSAO checks the displayed VRAM band's row bounds before sampling depth",
)

require(
    '"  v_deep = abs(a_camz) > 16.0 ? 1.0 : -1000.0;\\n"' in renderer
    and '"  if (v_bill > 0.5 && v_deep > -999.5 && v_deep < 0.999 && (v_bill < 0.9 || !emits)) frag.a = 0.25;'
    in renderer
    and "static float         s_ssao_tilt = 0.35f;" in renderer
    and "float flat_surf(vec2 uv){" in ao_shader
    and "return vec2(flat_surf(v_uv - step), flat_surf(v_uv + step));" in ao_shader
    and "d = mend(d, step_x, step_y, depth_x, depth_y);" in ao_shader
    and "return ao_mend(d, v_uv, step_x, step_y, depth_x, depth_y, u_uv_rect, 0.5*u_ao.w*u_texel.y, true);" in ao_shader
    and "d = ao_mend(d, uv, step_x, step_y, vec2(0.0), vec2(0.0), u_uv_rect, half_pixel, false);" in renderer
    and "frag.g = ao_depth_code(d);" in ao_shader
    and "float code = floor(255.0*ao_depth_code(d)+0.5)/255.0;" in renderer
    and "cross(edge(step_y, p, d, depth_y), edge(step_x, p, d, depth_x))" in ao_shader,
    "a polygon with a corner that has no depth is marked as no surface, a joint under 20 degrees is no corner, and a depth "
    "is mended from surfaces alone",
)

require(
    """static void ssao_mode(void) {
    publish_vk_ambient();
#ifdef PSX_HAVE_VULKAN
    if (gr_backend()==GR_BACKEND_VULKAN) vk_renderer_set_light_enabled(ddgi_wanted() && !s_uv_view);
#endif
    const int mode = s_uv_view ? 0 : s_ssao_view ? s_ssao_view + 1 : (s_ssao_on || ddgi_wanted());
    if (mode && !s_ssao) memset(s_wide_depth_shown, 0xFF, sizeof s_wide_depth_shown);
    s_ssao = mode;
}
void gl_renderer_set_ssao(int enabled) {
    GL_RT_SYNC(__func__);
    s_ssao_on = enabled != 0;
    ssao_mode();
}
void gl_renderer_set_ssao_view(int view) {
    GL_RT_SYNC(__func__);
    s_ssao_view = view >= 1 && view <= 4 ? view : 0;
    ssao_mode();
}
"""
    in renderer
    and """void gl_renderer_set_ssao_tilt(float tilt) {
    GL_RT_SYNC(__func__);
    if (tilt >= 0.0f && tilt < 0.95f) s_ssao_tilt = tilt;
    publish_vk_ambient();
}
void gl_renderer_set_ssao_shape(float radius, float strength) {
    GL_RT_SYNC(__func__);
    if (radius > 0.0f) s_ssao_radius = radius;
    if (strength >= 0.0f) s_ssao_strength = strength;
    publish_vk_ambient();
}
"""
    in renderer
    and "int gl_renderer_ssao(void) { return s_ssao_on; }\n" in renderer
    and "p_glUniform4fv(s_ssao_uAo,1,light.ao);" in renderer,
    "the setting and a diagnostic view are kept apart, the first of them has the mirror's depth made afresh, probe lighting "
    "takes the same path with no occlusion unless the setting is on, and a reach or a strength that is not one changes nothing",
)

enhancements = between(menu, "void draw_enhancements_tab() {", "\n}\n") + "\n"
experimental = between(menu, "void draw_experimental_tab() {", "\n}\n") + "\n"
require(
    """    bool occlusion = gl_renderer_ssao() != 0;
    const bool occlusion_applies = applies("disruptor.ambient_occlusion");
    if (!occlusion_applies) ImGui::BeginDisabled();
    if (option_toggle("disruptor.ambient_occlusion", &occlusion)) {
        gl_renderer_set_ssao(occlusion ? 1 : 0);
        mark_occlusion(occlusion);
    }
    if (!occlusion_applies) ImGui::EndDisabled();
"""
    in enhancements
    and """    const bool shape_applies = applies("disruptor.occlusion_reach") &&
                               applies("disruptor.occlusion_strength");
    if (!shape_applies) ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(260.0f);
    const bool reach_moved = option_slider("disruptor.occlusion_reach", &reach);
"""
    in enhancements
    and """        option_slider("disruptor.occlusion_strength", &strength);
    if (!shape_applies) ImGui::EndDisabled();
    if (reach_moved || strength_moved) {
        gl_renderer_set_ssao_shape(static_cast<float>(reach), strength / 100.0f);
        mark_occlusion_shape(reach, strength);
    }
"""
    in enhancements
    and menu.count('option_toggle("disruptor.ambient_occlusion"') == 1
    and "occlusion" not in experimental
    and "    draw_lighting();\n" in experimental
    and '            if (ImGui::BeginTabItem("Graphics")) {\n                draw_enhancements_tab();\n' in menu,
    "the Enhancements tab holds the occlusion: a switch greyed without geometry correction and two bounded sliders greyed without the switch, "
    "and lighting stays in the Experimental tab",
)

require(
    """void mark_occlusion(bool value) { mark("disruptor.ambient_occlusion", value); }

void mark_occlusion_shape(int reach, int strength) {
    mark("disruptor.occlusion_reach", reach);
    mark("disruptor.occlusion_strength", strength);
}
"""
    in menu
    and STAGED in menu
    and MERGED in menu
    and '    toggle<&Settings::has_ambient_occlusion, &Settings::ambient_occlusion>(\n        "disruptor.ambient_occlusion",'
    in options
    and "write<&Settings::has_occlusion_reach, &Settings::occlusion_reach>, needs_occlusion)" in options
    and "write<&Settings::has_occlusion_strength, &Settings::occlusion_strength>, needs_occlusion)" in options
    and """    if (!env_override_present("PSX_GL_SSAO")) {
        if (settings.has_ambient_occlusion) gl_renderer_set_ssao(settings.ambient_occlusion ? 1 : 0);
"""
    in menu
    and """    gl_renderer_set_ssao_shape(
        !env_override_present("PSX_GL_SSAO_RADIUS")
            ? static_cast<float>(settings.occlusion_reach) : -1.0f,
        !env_override_present("PSX_GL_SSAO_STRENGTH")
            ? settings.occlusion_strength / 100.0f : -1.0f);
"""
    in menu
    and """    if (changed("disruptor.ambient_occlusion"))
        gl_renderer_set_ssao(pending.ambient_occlusion ? 1 : 0);
    if (changed("disruptor.occlusion_reach") ||
        changed("disruptor.occlusion_strength"))
        gl_renderer_set_ssao_shape(static_cast<float>(pending.occlusion_reach), pending.occlusion_strength / 100.0f);
"""
    in menu,
    "the switch and the shape are each staged as options of the shared table, merged into the file's settings, applied at the "
    "next start unless the environment decides that one, and applied when another run saved them",
)

require(
    """            const int reach = toml::find<int>(d, "occlusion_reach");
"""
    in loader
    and """            const int percent = toml::find<int>(d, "occlusion_strength");
"""
    in loader
    and """        if (s.has_occlusion_reach && s.occlusion_reach >= 50 && s.occlusion_reach <= 160)
            f << "occlusion_reach = " << s.occlusion_reach << "\\n";
        if (s.has_occlusion_strength && s.occlusion_strength >= 0 && s.occlusion_strength <= 100)
            f << "occlusion_strength = " << s.occlusion_strength << "\\n";
"""
    in loader
    and """        if (s.has_ambient_occlusion)
            f << "ambient_occlusion = " << (s.ambient_occlusion ? "true" : "false") << "\\n";
"""
    in loader
    and "    bool has_ambient_occlusion = false; bool ambient_occlusion = true;\n" in settings
    and "    bool has_occlusion_reach = false; int occlusion_reach = 100;" in settings
    and "    bool has_occlusion_strength = false; int occlusion_strength = 100;" in settings,
    "the switch defaults to on, while saved values and the reach and strength bounds are respected",
)

switch = between(options, '"disruptor.ambient_occlusion", "Ambient Occlusion", 1,', "),\n")
reach = between(options, 'slider("disruptor.occlusion_reach", "AO Radius", 100,', "),\n")
strength = between(options, 'slider("disruptor.occlusion_strength", "AO Strength", 100,', "),\n")
require(
    switch.endswith("needs_geometry")
    and "50, 160, Unit::none," in reach
    and reach.endswith("needs_occlusion")
    and "0, 100, Unit::percent," in strength
    and strength.endswith("needs_occlusion")
    and "constexpr const char* needs_occlusion[] = {occlusion_key};\n" in options
    and 'constexpr const char* occlusion_key = "disruptor.ambient_occlusion";\n' in options
    and '    {"disruptor.ambient_occlusion", Page::graphics, "Lighting"},\n'
    '    {"disruptor.occlusion_reach", Page::graphics, nullptr, 1},\n'
    '    {"disruptor.occlusion_strength", Page::graphics, nullptr, 1},\n'
    in launcher,
    "Enhancements groups Ambient occlusion with its dependent sliders and their bounds",
)

temporal = read("psxrecomp/runtime/src/gpu_gl_temporal.c.inc")
require(
    "gpu_scene_lighting(lens,centre_x,centre_y,scale,horizon,s_ssao_radius," in renderer
    and "s_ssao_on || s_ssao_view ? s_ssao_strength : 0.f" in renderer
    and "lx, ly, lw, lh, view.horizon," in renderer
    and "picture->horizon = view.horizon;" in renderer
    and "picture->horizon, picture->focal_x, picture->focal_y, picture->camera_mode," in renderer
    and "s_temp_view_horizon - 120.0f," in temporal
    and "s_temp_prev.centre_y,s->centre_y,alpha" in temporal
    and "s->focal_x, s->focal_y, s->camera_mode," in temporal
    and "picture->camera_mode," in temporal
    and "image == s_interp_cur ? s_interp_captures : 0" in renderer
    and "s_interp_picture[s_interp_prev].teleport_warp,s_interp_captures,expires);" in temporal
    and "cached=t->cached.picture && !memcmp(&key,&t->cached,sizeof key);" in renderer,
    "the occlusion takes positions back from the depth about the projection's own centre row: the frame's horizon, an "
    "in-between picture's on its way from the frame before",
)

thread = read("psxrecomp/runtime/src/gpu_gl_render_thread.c.inc")
clear = between(renderer, "static void glb_wide_clear_view(", "static void glb_wide_clear(")
shade = between(renderer, "static int ssao_draw(", "/* A grown copy fills a crack")
require(
    "height == PSX_CAMERA_FRAME_ROWS && psx_game_teleport_warp_active()" in renderer
    and "sky.draw_heading, teleport_warp);" in thread
    and "glb_wide_clear_view(v[0], v[1], v[2], (uint16_t)v[3], sky, v[18]);" in thread
    and "s_off_y,gpu_scene_flow_clock(),teleport_warp));" in clear
    and "picture->teleport_warp = view.teleport_warp;" in renderer
    and "view.fx, view.fy, view.mode, view.teleport_warp, 0, 0);" in renderer
    and "picture->camera_mode, picture->teleport_warp," in renderer
    and temporal.count("->teleport_warp || s_interp_picture[s_interp_prev].teleport_warp") == 2
    and "const int shade = !teleport_warp &&" in shade
    and "if (teleport_warp && !ddgi_wanted()) return 0;" in shade
    and shade.count("if (temporal_expired(expires)) return -1;") == 3
    and shade.index("if (temporal_expired(expires)) return -1;")
    < shade.index("gz_begin_at(thread, GZ_SHADE_AO);")
    < shade.index("ssao_tap_mask(t, color, w, h)")
    < shade.index("if (temporal_expired(expires)) {\n            gz_end_at(thread);\n            return -1;")
    < shade.index("glBindTexture(GL_TEXTURE_2D, t->mask);")
    < shade.index("glDrawArrays(GL_TRIANGLES, 0, 3);\n        gz_end_at(thread);")
    and "ddgi_lamp_pass(" in shade
    and "const GLuint tile_shade = shade && s_ssao == 1 && !s_ssao_view && !s_ddgi_light_view" in shade
    and "u0, v0, u1, v1, lw, lh, lens, teleport_warp, tile_shade);" in shade,
    "a drawn teleport band carries its warp state through threading, AO, lighting and interpolation",
)

lamp_shader = read("psxrecomp/runtime/src/gpu_gl_ddgi.c.inc")
require(
    "radial_cutoff && vv >= r2 && !isinf(vv)" in ao_shader
    and ao_shader.index("if (radial_cutoff") < ao_shader.index("float fall = max(r2 - vv, 0.0);")
    and "u_flat_valid==2 &&" in renderer
    and "texelFetch(u_flat_mask,middle/4,0).g" in renderer
    and "ctx->flat_ready = ctx->ao_tiles && shade ? 2 : 1;" in lamp_shader
    and "ao_tile(ivec2(gl_FragCoord.xy)*4)" in lamp_shader
    and "textureGather(u_ao_shade,vec2(origin+2)*texel)" in lamp_shader
    and "for(int y=-1;y<=5;y+=2) for(int x=-1;x<=5;x+=2)" in lamp_shader
    and "if (!ctx->flat_prog) ctx->ao_tiles = 0;" in lamp_shader,
    "only a current, complete AO tile can bypass the full 5x5 darkness check",
)
print("Disruptor ambient occlusion source contract: PASS")
