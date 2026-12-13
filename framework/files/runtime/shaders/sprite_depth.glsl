layout(location=12) flat in vec3 ground;
layout(location=13) noperspective in float pixel_y;
layout(location=15) noperspective in float own_depth;
#ifdef HELD_MS
layout(set=1,binding=1) uniform sampler2DMS depth_copy;
#else
layout(set=1,binding=1) uniform sampler2D depth_copy;
#endif
bool hidden_by_world(float depth,float y,float own_sample) {
    if(depth>.99998 || ground.z<=0.)return false;
    float z=16./max(1.-depth,1e-6);
    float own=own_sample>0.?16./max(1.-own_sample,1e-6):ground.z;
    float ray_y=(pc.frame.x-y)*pc.frame.w+pc.frame.y*pc.frame.z;
    if(ray_y>0. && (ground.y<=0. || ground.x>16.))return z<own;
    if(ground.y<=0.)return z<own*(1.-pc.sky.w);
    if(z>=own-min(ground.y,pc.sky.w*own))return false;
    return ray_y*z/pc.frame.y>ground.x+16.;
}
void shade_sprite(){
    ivec2 at=ivec2(gl_FragCoord.xy);
#ifdef HELD_MS
    int kept=0;
    for(int i=0;i<pc.grown.x;++i)if(!hidden_by_world(texelFetch(depth_copy,at,i).r,interpolateAtSample(pixel_y,i),interpolateAtSample(own_depth,i)))kept|=1<<i;
    gl_SampleMask[0]=kept;if(kept==0)discard;
#else
    if(hidden_by_world(texelFetch(depth_copy,at,0).r,pixel_y,own_depth))discard;
#endif
}
