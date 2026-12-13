#version 450
#extension GL_GOOGLE_include_directive : require
#include "sky_params.glsl"
layout(location=0) in vec2 texel;
layout(location=1) in vec3 ray;
layout(location=2) flat in ivec2 tile;
layout(binding=0) uniform usampler2D vram;
layout(location=0) out vec4 frag;
int word(int x,int y) { return int(texelFetch(vram,ivec2(x&1023,y&511),0).r); }
void main() {
    float open = max(sky.style.w,sky.basin);
    float elevation = atan(ray.y / max(length(ray.xz),.01));
    float exposure = open * smoothstep(mix(-.02,.12,open),mix(.18,.42,open),elevation);
    if (tile.y == 65535) {
        float clear = max(smoothstep(.5,1.,texel.y),exposure);
        frag = vec4(sky.fog.rgb,(1.-clear)*smoothstep(0.,.08,min(texel.x,1.-texel.x)));
        return;
    }
    ivec2 uv = ivec2(floor(texel)) & 255;
    int page=tile.y,depth=(page>>7)&3,shift=depth==0?2:depth==1?1:0;
    int pixel=word((page&15)*64+(uv.x>>shift),((page>>4)&1)*256+uv.y);
    if (shift!=0) {
        int bits=16>>shift, idx=(pixel>>((uv.x&((1<<shift)-1))*bits))&((1<<bits)-1);
        pixel=word((tile.x&63)*16+idx,tile.x>>6);
    }
    if (pixel==0) discard;
    frag=vec4(sky.fog.rgb,0.);
}
