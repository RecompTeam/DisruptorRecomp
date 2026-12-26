layout(location = 0) in vec2 screen_uv;
layout(location = 0) out vec4 frag;
layout(push_constant) uniform Params { vec4 u_uv_rect, u_span, u_ao_grid; };
layout(set = 0, binding = 0) uniform sampler2D u_tex;
layout(set = 0, binding = 1) uniform sampler2D u_shade;

#ifdef VK_AMBIENT_MULTISAMPLED
layout(set = 0, binding = 2) uniform sampler2DMS u_depth;
float depth_sample(vec2 uv) {
    ivec2 size = textureSize(u_depth);
    return texelFetch(u_depth, clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1), 0).r;
}
#define AO_DEPTH(uv) depth_sample(uv)
#else
layout(set = 0, binding = 2) uniform sampler2D u_depth;
#define AO_DEPTH(uv) texture(u_depth, uv).r
#endif

vec4 mixed;
vec2 v_uv;
#define main ambient_mix
#define frag mixed
#define VK_AMBIENT_MIX
#include "effects_shared.glsl"
#undef frag
#undef main
void main() {
    vec2 half_texel = 0.5 / vec2(textureSize(u_tex, 0));
    vec2 uv = mix(u_uv_rect.xy, u_uv_rect.zw, screen_uv);
    v_uv = clamp(uv, u_uv_rect.xy + half_texel, u_uv_rect.zw - half_texel);
    ambient_mix();
    frag = vec4(mixed.rgb, 1.0);
}
