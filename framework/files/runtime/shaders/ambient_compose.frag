#version 450
#extension GL_GOOGLE_include_directive : require
layout(location=0) in vec2 screen_uv;
layout(location=0) out vec4 frag;
layout(push_constant) uniform Params { vec4 u_uv_rect, u_span, u_proj, u_ao, u_fade; };
#define u_texel u_span.xy
#define v_uv (mix(u_uv_rect.xy,u_uv_rect.zw,screen_uv))
layout(set=0,binding=0) uniform sampler2D u_tex;
layout(set=0,binding=1) uniform sampler2D u_shade;
vec4 present_sample(sampler2D picture,vec2 uv,out bool is_ui) {
    vec4 filtered=texture(picture,uv);
    if(filtered.a<=0.0 || filtered.a>=1.0){is_ui=false;return filtered;}
    ivec2 size=textureSize(picture,0);
    vec4 point=texelFetch(picture,clamp(ivec2(uv*vec2(size)),ivec2(0),size-1),0);
    is_ui=abs(point.a-.75)<.02 || abs(point.a-.95)<.02;
    return is_ui ? point : vec4(filtered.rgb,point.a);
}
vec4 mixed;
#define main ambient_mix
#define frag mixed
#include "ambient_mix.glsl"
#undef frag
#undef main
void main(){ambient_mix();frag=vec4(mixed.rgb,1.0);}
