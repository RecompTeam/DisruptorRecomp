#version 450
#extension GL_GOOGLE_include_directive : require
layout(binding=0) uniform sampler2DMS color_source;
layout(binding=1) uniform sampler2DMS depth_source;
layout(binding=2) uniform usampler2DMS stencil_source;
#include "resize_core.glsl"
