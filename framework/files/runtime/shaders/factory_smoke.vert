#version 450
#extension GL_GOOGLE_include_directive : require
#include "sky_params.glsl"
#include "sky_project.glsl"
layout(location=0) out vec2 plume;
layout(location=1) out float depth;
layout(location=2) flat out float seed;
void main() {
    const int corners[6] = int[6](0, 1, 2, 2, 1, 3);
    int pipe = gl_VertexIndex / 96, strip = (gl_VertexIndex % 96) / 6, corner = corners[gl_VertexIndex % 6];
    float section = float(strip + corner / 2) / 16.;
    float height = section * section;
    float side = (corner & 1) == 0 ? -1. : 1.;
    seed = float(pipe);
    plume = vec2(side, height);
    vec2 forward = sky_forward(), right = vec2(forward.y, -forward.x);
    float taper = (1. - height) * (1. - height);
    float spread = 48. + 234. * (1. - taper * taper * (1. - height)) + 36. * height;
    float meander = 54. * sin(8.5 * height + seed * 1.8 - sky.eye.w * 12.5663706) * height;
    vec2 offset = vec2(12448. + 256. * seed, 3136.) - sky.eye.xz + vec2(340., 128.) * height * height;
    offset += right * (side * spread + meander);
    float rise = 1788. + (1460. + 72. * sin(seed * 1.5)) * height - sky.eye.y;
    depth = dot(offset, forward);
    gl_Position = sky_position(dot(offset, right), rise, depth);
}
