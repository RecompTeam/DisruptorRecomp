layout(location = 0) noperspective in vec2  v_uv;
layout(location = 1) noperspective in vec4  v_col;
layout(location = 2) flat in ivec2 v_tpage;   /* texture page base, VRAM px */
layout(location = 3) flat in ivec2 v_clut;    /* CLUT base, VRAM px */
layout(location=4, component=0) flat in int   v_depth;   /* 0=4bit 1=8bit 2=15bit */
layout(location=4, component=1) flat in int   v_raw;     /* Bit 0 skips modulation, bits 2+ describe HUD strokes. */
layout(location = 6) flat in ivec4 v_limits;  /* prim uv bounds (inclusive) */
layout(location = 7) smooth in vec2 v_uv_p;   /* perspective-correct UV */
layout(location=4, component=2) flat   in int  v_persp;  /* 1 = use v_uv_p, else affine */

layout(set = 0, binding = 0) uniform usampler2D u_vram;

layout(push_constant) uniform PC {
    float u_shift;
    float u_xoff;
    float u_xhalf;
    int   u_semipass;   /* 0=all texels, 1=STP=0 only, 2=STP=1 only */
    int   u_maskset;    /* GP0(E6h) set-mask: OR bit15 into output */
    int   u_filter;     /* 1 = bilinear */
    int   visual;
    int   semi;
    ivec4 u_twin;       /* texture window: mask_x, mask_y, off_x, off_y */
    ivec4 shape,grown;vec4 sky,frame,fade;
} pc;

layout(location=4, component=3) flat in int v_surface;
layout(location = 10) smooth in vec2 column_distances;
layout(location = 0) out vec4 frag;

int vram_at(int x, int y) {
    return int(texelFetch(u_vram, ivec2(x & 1023, y & 511), 0).r);
}
int palette_row;
int fetch_texel(int u, int v) {
    u &= 255; v &= 255;
    if ((pc.u_twin.x | pc.u_twin.y) != 0) {
        u = (u & ~(pc.u_twin.x * 8)) | ((pc.u_twin.z & pc.u_twin.x) * 8);
        v = (v & ~(pc.u_twin.y * 8)) | ((pc.u_twin.w & pc.u_twin.y) * 8);
    } else {
        u = clamp(u, v_limits.x, v_limits.z);
        v = clamp(v, v_limits.y, v_limits.w);
    }
    if (v_depth == 0) {
        int px = vram_at(v_tpage.x + (u >> 2), v_tpage.y + v);
        return vram_at(v_clut.x + ((px >> ((u & 3) * 4)) & 0xF), palette_row);
    } else if (v_depth == 1) {
        int px = vram_at(v_tpage.x + (u >> 1), v_tpage.y + v);
        return vram_at(v_clut.x + ((px >> ((u & 1) * 8)) & 0xFF), palette_row);
    }
    return vram_at(v_tpage.x + u, v_tpage.y + v);
}
/* Clamp in the base texel's page before fetch_texel wraps: a neighbour past
 * u/v=255 must not wrap to 0 and blend the far side of the prim. */
int neighbour_texel(ivec2 base, ivec2 p) {
    if ((pc.u_twin.x | pc.u_twin.y) == 0) {
        ivec2 pg = base & ivec2(~255);
        p = clamp(p, pg + v_limits.xy, pg + v_limits.zw);
    }
    return fetch_texel(p.x, p.y);
}
vec3 col5(int raw) {
    return vec3(float(raw & 31), float((raw >> 5) & 31), float((raw >> 10) & 31)) / 31.0;
}
bool nearest_texel(vec2 uv, out vec3 rgb, out int stp) {
    int value = fetch_texel(int(floor(uv.x)), int(floor(uv.y)));
    rgb = col5(value);
    stp = (value >> 15) & 1;
    return value != 0;
}
vec2 g_dx,g_dy;
ivec2 g_uv_page;
int clamped_texel(ivec2 p) { return neighbour_texel(g_uv_page,p); }
layout(location=5) flat in vec4 v_material_animation;
layout(location=8) in vec2 g_lava_point;
#define u_filter pc.u_filter
#define u_twin pc.u_twin
#define u_semimode pc.semi
// The sprite depth pass reads base texel coverage, including through animated effects.
#define u_semipass (pc.grown.w == -5 ? 3 + pc.u_semipass : pc.u_semipass)
#define u_blast_before v_material_animation.w
#define u_factory_water_tick 0.
layout(set=0,binding=1,std430) readonly buffer SurfaceData {
    uint water_patch[96*36];
    ivec2 archive_size;
    uint archive_pixels[];
};
#define u_fortress_water_patch_ready true
#define g_row palette_row
#define v_semi (pc.semi+1)
#define v_sampled v_limits
int g_filter, g_water_family;
float g_lava_footprint;
#define u_visual float(pc.visual)
#include "effects_shared.glsl"
#undef u_visual
#undef u_filter
#undef u_twin
#undef u_semipass
#ifdef HELD_SPRITE
#include "sprite_depth.glsl"
#endif
layout(location=14) noperspective in vec2 fade_at;
#ifndef HELD_SPRITE
layout(location=12) flat in vec3 ground;
#endif
layout(constant_id=0) const bool nearest_only = false;
bool material_sample(vec2 uv,out vec3 rgb,out int stp){
    if (pc.visual == 0 || nearest_only) return nearest_texel(uv,rgb,stp);
    float opacity;
    return sample_texture(uv,rgb,stp,opacity);
}
void main() {
#ifdef HELD_SPRITE
    shade_sprite();
#endif
    if(any(lessThan(column_distances,vec2(0))))discard;
    vec2 uv=v_persp!=0?v_uv_p:v_uv;int stp;vec3 rgb;
    g_dx=dFdx(uv); g_dy=dFdy(uv); g_uv_page=ivec2(floor(uv));
    int glyph = pc.visual != 0 && (pc.u_twin.x | pc.u_twin.y) == 0 ? v_raw >> 2 : 0;
    g_filter=glyph != 0 ? 0 : pc.u_filter;
    g_lava_footprint=max(length(dFdx(g_lava_point)),length(dFdy(g_lava_point)));
    int tag=max(int(v_material_animation.x),0);
    g_factory_sign=(tag&3)==3 ? tag>>2 : -1;
    g_factory_sign_mirrored=g_factory_sign>=0 && g_dx.x*g_dy.y<g_dx.y*g_dy.x;
    g_water_family=g_factory_sign>=0 ? 0 : tag&3;
    palette_row=v_clut.y;float fraction=0.;
#ifndef HELD_SPRITE
    if(pc.visual!=0 && pc.fade.z>1. && fade_at.x>0. && ground.z>=0.){
        float range=(1.+pc.fade.w*abs(fade_at.y-pc.sky.x)/pc.sky.y)/fade_at.x;
        float into=(range-pc.fade.x)/(pc.fade.y*pc.fade.z);
        float level=clamp(pc.fade.z*(into>0.?pow(min(into,1.),max(1.,pc.sky.z)):into),0.,pc.fade.z-1.);
        palette_row=int(ground.z)+int(level);fraction=fract(level);
    }
#endif
    if (!material_sample(uv,rgb,stp) && (glyph == 0 || !glyph_edge(uv,glyph,rgb,stp))) discard;
    if(fraction>0. && pc.grown.w!=-2){
        ++palette_row;vec3 next;int next_stp;
        if(material_sample(uv,next,next_stp))rgb=mix(rgb,next,fraction);
    }
    if (pc.u_semipass == 1 && stp == 1) discard;
    if (pc.u_semipass == 2 && stp == 0) discard;
    if ((v_raw & 1) == 0) rgb = clamp(rgb * v_col.rgb * 2.0, 0.0, 1.0);
    frag = vec4(rgb, (stp == 1 || pc.u_maskset == 1) ? 1.0 : 0.0);
    if (pc.visual != 0) {
        bool mask = frag.a > 0.5;
        bool blended = pc.semi >= 0 && pc.u_semipass == 2 && stp != 0;
        if (v_surface == 0) frag.a = mask && !blended ? .95 : .75;
        else if (blended) {
            bool emits = (pc.semi == 1 || pc.semi == 3) && any(greaterThan(rgb, vec3(0)));
            float glow = min(rgb.r, min(rgb.g, rgb.b)) * (pc.semi == 3 ? .25 : 1.);
            frag.a = emits ? (66. + floor(9. * glow)) / 255. : 64. / 255.;
        } else if (v_surface == 2) frag.a = mask ? .52 : .48;
    }
}
