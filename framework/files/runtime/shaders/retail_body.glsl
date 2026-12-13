/* Textured fragment: sample raw 1555 VRAM (integer), CLUT-decode per depth,
 * texture window, optional bilinear, texel-0 cutout discard, STP-split discard,
 * PS1 *2-around-0x80 colour modulation. Output alpha = bit15 of the written
 * pixel. Ported verbatim from the GL backend's TEX_FS (usampler2D u_vram = the
 * native R16_UINT raw VRAM mirror). */
layout(location = 0) noperspective in vec2  v_uv;
layout(location = 1) noperspective in vec4  v_col;
layout(location = 2) flat in ivec2 v_tpage;   /* texture page base, VRAM px */
layout(location = 3) flat in ivec2 v_clut;    /* CLUT base, VRAM px */
layout(location=4, component=0) flat in int   v_depth;   /* 0=4bit 1=8bit 2=15bit */
layout(location=4, component=1) flat in int   v_raw;     /* 1 = no colour modulation */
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
    ivec4 shape,grown;vec4 sky,frame,lens;
} pc;

layout(location=4, component=3) flat in int v_surface;
layout(location = 10) smooth in vec2 column_distances;
layout(location = 0) out vec4 frag;

int vram_at(int x, int y) {
    return int(texelFetch(u_vram, ivec2(x & 1023, y & 511), 0).r);
}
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
        return vram_at(v_clut.x + ((px >> ((u & 3) * 4)) & 0xF), v_clut.y);
    } else if (v_depth == 1) {
        int px = vram_at(v_tpage.x + (u >> 1), v_tpage.y + v);
        return vram_at(v_clut.x + ((px >> ((u & 1) * 8)) & 0xFF), v_clut.y);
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
layout(location=11) smooth in vec4 v_sky;
layout(set=1,binding=0,std140) uniform Cells { ivec2 u_sky_cells[96]; };
layout(set=1,binding=1) uniform usampler2D u_sky_ext;
#define u_sky_shape pc.shape
#define u_sky_grown pc.grown
#define u_sky pc.sky
#define u_sky_frame pc.frame
#define u_sky_focal_scale pc.frame.x
#define u_filter pc.u_filter
#define g_row v_clut.y
#define FIELD_SET 2
#include "camera_shared.glsl"
#ifndef PSX_NO_DYNAMIC_SKY
#include "atmosphere_shared.glsl"
#endif
#ifdef PSX_NO_DYNAMIC_SKY
#define u_view_lens vec4(pc.lens.xyz,1.)
#define u_view_target vec4(0.,0.,pc.frame.zy*pc.lens.w)
#else
#define u_view_lens u_cloud_lens
#define u_view_target vec4(0.,0.,u_cloud_focal.xy)
#endif
#define u_view_source vec4(0.,0.,0.,pc.frame.y)
#define u_visual float(pc.visual)
#define u_semipass pc.u_semipass
#define u_sky_fog 0
#define u_fade_at vec4(0.)
#define u_clear u_cloud_clear
#include "retail_shared.glsl"
#undef u_semipass
void main(){
    if(any(lessThan(column_distances,vec2(0))))discard;
    int stp;vec3 rgb;
    if(!sky_sample(rgb,stp) || (pc.u_semipass==1 && stp!=0) || (pc.u_semipass==2 && stp==0))discard;
    if(v_raw==0)rgb=clamp(rgb*v_col.rgb*2.,0.,1.);
    frag=vec4(rgb,(stp!=0 || pc.u_maskset!=0)?1.:0.);
}
