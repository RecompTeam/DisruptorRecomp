layout(set = 0, binding = 0) uniform sampler2D panorama;
#include "sky_params.glsl"
layout(location = 0) out vec4 color;

#include "camera_shared.glsl"
#ifdef DYNAMIC_FIELD
#define FIELD_SET 1
#include "atmosphere_shared.glsl"
#endif
void main() {
    vec2 p = gl_FragCoord.xy * sky.frame.z - vec2(sky.frame.x, sky.frame.y + 120.0);
    vec3 view_ray = camera_ray(p, sky.projected.xy, vec3(0.,1.,sky.projected.z));
    float side = view_ray.x, down = view_ray.y;
    float ahead = view_ray.z*sky.camera.z + down * sky.camera.y;
    float rise = view_ray.z*sky.camera.y - down * sky.camera.z;
    float u = sky.camera.w + atan(side, ahead) / 6.2831853;
    float elevation = atan(rise, length(vec2(side, ahead)));
    if (sky.fog.w > 0.0) {
        bool storm = sky.fog.w > 1.0 && sky.style.x == 0.0;
        float angle = sky.fog.w > 1.0 && !storm ? elevation : atan(rise, ahead);
        float inset = 1.5 / float(textureSize(panorama, 0).y);
        float v = clamp(1.0 - angle / 1.5707963, inset, 1.0 - inset);
        vec3 clouds = texture(panorama, vec2(u, (sky.style.x + v) / sky.fog.w)).rgb;
#ifdef DYNAMIC_FIELD
        if (u_cloud_motion.y > 0.) clouds = cloud_atmosphere();
#endif
        color = vec4(mix(sky.fog.rgb, clouds, smoothstep(sky.style.y - .015, sky.style.y + .27, elevation)), 0.0);
    } else {
        vec3 stars = texture(panorama, vec2(u, clamp(1.0 - sqrt(max(0.0, sin(elevation))), 0.0, 1.0))).rgb * .87;
#ifdef DYNAMIC_FIELD
        if (u_cloud_motion.y == 5.) stars = cloud_atmosphere();
#endif
        float open = sky.style.w;
        float above = smoothstep(mix(-.02,.12,open), mix(.18,.42,open), elevation);
        float exit_depth = max(sky.range.z, 1.0) / max(rise, .000001);
        if (sky.window > .5) {
            float reach = 1. - smoothstep(sky.range.x,sky.range.y,1./gl_FragCoord.w);
            color = vec4(mix(sky.fog.rgb,stars,above),sky.range.w*reach);
            return;
        }
        float visible = above * (1.0 - smoothstep(sky.range.x, sky.range.y, exit_depth)) * (1.0 - sky.range.w);
        color = vec4(mix(sky.fog.rgb, stars, visible), 0.0);
    }
}
