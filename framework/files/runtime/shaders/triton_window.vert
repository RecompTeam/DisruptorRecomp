#version 450
#extension GL_GOOGLE_include_directive : require
#include "sky_params.glsl"
#include "sky_project.glsl"
void main() {
    const vec2 rim[6] = vec2[6](vec2(11776,12032),vec2(11776,11808),vec2(12064,11648),
                                vec2(12448,11648),vec2(12736,11808),vec2(12736,12032));
    const int corners[6] = int[6](0,1,2,2,1,3);
    int side = gl_VertexIndex / 6, corner = corners[gl_VertexIndex % 6];
    vec2 a = rim[side], b = rim[side+1], edge = b-a;
    if (dot(sky.eye.xz-a,vec2(-edge.y,edge.x)) < 0.) { gl_Position=vec4(2.,2.,2.,1.); return; }
    vec2 p = ((corner & 1) == 0 ? a : b) - sky.eye.xz;
    float rise = (corner < 2 ? 1408. : 1664.) - sky.eye.y;
    vec2 forward = sky_forward();
    gl_Position = sky_position(dot(p,vec2(forward.y,-forward.x)),rise,dot(p,forward));
}
