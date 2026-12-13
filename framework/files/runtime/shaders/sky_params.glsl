layout(push_constant) uniform Sky {
    vec4 frame;
    vec4 camera;
    vec4 fog;
    vec4 style;
    vec4 range;
    vec4 eye;
    float basin, window;
    int area, tick;
    vec4 projected;
} sky;
