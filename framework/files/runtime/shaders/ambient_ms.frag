#version 450
#extension GL_GOOGLE_include_directive : require
layout(location=0) in vec2 screen_uv;
layout(location=0) out vec4 frag;
layout(push_constant) uniform Params { vec4 u_uv_rect, u_span, u_proj, u_ao, u_fade, lens; };
#define u_texel u_span.xy
#define v_uv (mix(u_uv_rect.xy,u_uv_rect.zw,screen_uv))
layout(set=0,binding=0) uniform sampler2DMS u_depth;
layout(set=0,binding=1) uniform sampler2D u_tex;
#define AO_DEPTH(uv) texelFetch(u_depth,clamp(ivec2((uv)*vec2(textureSize(u_depth))),ivec2(0),textureSize(u_depth)-1),0).r
#include "camera_shared.glsl"
#include "ambient_core.glsl"
