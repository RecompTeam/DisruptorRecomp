#version 450
#extension GL_GOOGLE_include_directive : require
#include "sky_params.glsl"
#include "sky_project.glsl"
layout(location=0) in vec3 position;
layout(location=1) in vec2 uv;
layout(location=2) in uvec2 material;
layout(location=0) out vec2 texel;
layout(location=1) out vec3 ray;
layout(location=2) flat out ivec2 tile;
void main() {
    ray = position - sky.eye.xyz;
    if (material.y == 65535u && dot(-ray.xz,uv) > 0.) { gl_Position = vec4(2.,2.,2.,1.); return; }
    vec2 forward = sky_forward();
    tile = ivec2(material);
    texel = tile.y == 65535 ? vec2(tile.x & 1,tile.x >> 1) : uv;
    gl_Position = sky_position(dot(ray.xz,vec2(forward.y,-forward.x)),ray.y,dot(ray.xz,forward));
}
