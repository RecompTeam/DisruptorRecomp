#version 450
#extension GL_GOOGLE_include_directive : require
#include "sky_params.glsl"
#define smoke vec4(sky.eye.w, sky.range.xy, 0)
layout(location=0) in vec2 plume;
layout(location=1) in float depth;
layout(location=2) flat in float seed;
layout(location=0) out vec4 frag;
#include "smoke_density.glsl"
