#version 450
layout(binding=0) uniform sampler2D previous;
layout(binding=1) uniform sampler2D current;
layout(push_constant) uniform Blend { float alpha; int mode; } blend;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
void main() {
    vec3 now = texture(current, uv).rgb;
    if (blend.alpha >= 1.) { color = vec4(now, 1.); return; }
    vec3 before = texture(previous, uv).rgb;
    float alpha = blend.alpha;
    if (blend.mode == 1) {
        vec3 delta = abs(before - now);
        float weight = 1. - smoothstep(.08, .20, max(max(delta.r, delta.g), delta.b));
        alpha = mix(step(.5, alpha), alpha, weight);
    }
    color = vec4(mix(before, now, alpha), 1.);
}
