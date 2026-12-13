#version 450
layout(binding = 0) uniform sampler2DMS depth_samples;
layout(location = 0) out float depth;
void main() {
    depth = texelFetch(depth_samples, ivec2(gl_FragCoord.xy), 0).r;
}
