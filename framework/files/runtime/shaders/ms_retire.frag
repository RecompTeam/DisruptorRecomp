#version 450
layout(binding=0) uniform sampler2DMS source;
layout(binding=1) uniform sampler2DMS source_depth;
layout(binding=2) uniform usampler2DMS source_stencil;
layout(push_constant) uniform Mode { int bit; int samples; } mode;
layout(location=0) out vec4 color;
void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    if (int(texelFetch(source_stencil,pixel,0).r & 1u) != mode.bit) discard;
    gl_FragDepth = texelFetch(source_depth,pixel,0).r;
    color = texelFetch(source,pixel,0);
    for (int i=1;i<mode.samples;++i) color += texelFetch(source,pixel,i);
    color /= float(mode.samples);
}
