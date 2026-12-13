#include "camera_shared.glsl"
vec4 sky_position(float side, float rise, float ahead) {
    float z = ahead * sky.camera.z + rise * sky.camera.y;
    float down = -rise * sky.camera.z + ahead * sky.camera.y;
    float radius = abs(z) > 1e-8 ? abs(z)*camera_radius(side/z) : abs(side);
    z = (z+sky.projected.z*radius)/(1.+sky.projected.z);
    return vec4(side * sky.projected.x / sky.frame.x, down * sky.projected.y / 120., z - 1., z);
}
vec2 sky_forward() {
    float angle = -6.28318530718 * sky.camera.w;
    return vec2(cos(angle), sin(angle));
}
