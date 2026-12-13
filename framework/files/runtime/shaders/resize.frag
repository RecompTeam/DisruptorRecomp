#version 450
#extension GL_GOOGLE_include_directive : require
layout(binding=0) uniform sampler2D color_source;
layout(binding=1) uniform sampler2D depth_source;
layout(binding=2) uniform usampler2D stencil_source;
#include "resize_core.glsl"
