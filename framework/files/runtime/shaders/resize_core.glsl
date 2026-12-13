layout(push_constant) uniform Scale { int old_scale, new_scale, bit, sample_index; } settings;
layout(location=0) out vec4 result;
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy) * settings.old_scale / settings.new_scale;
    int sample_index = settings.sample_index;
    if (int(texelFetch(stencil_source,at,sample_index).r & 1u) != settings.bit) discard;
    result = texelFetch(color_source,at,sample_index);
    gl_FragDepth = texelFetch(depth_source,at,sample_index).r;
    gl_SampleMask[0] = 1 << sample_index;
}
