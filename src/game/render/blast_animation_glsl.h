#pragma once

#include "game/render/shock_strip.h"

#define PSX_SHOCK_TAG "-33554432.0"

#define PSX_BLAST_GLSL \
    "uniform float u_blast_before;\n" \
    "int impact_pixel(ivec2 cell,int address,ivec2 span){\n" \
    "  if(any(lessThan(cell,ivec2(0))) || any(greaterThanEqual(cell,span)))return 0;\n" \
    "  ivec2 at=cell+ivec2((address>>4)&255,(address>>12)&255);\n" \
    "  if(v_depth==0){\n" \
    "    int word=vram_at((address&15)*64+(at.x>>2),v_tpage.y+at.y);\n" \
    "    return vram_at(v_clut.x+((word>>((at.x&3)*4))&15),g_row);\n" \
    "  }\n" \
    "  int bits=vram_at((address&15)*64+(at.x>>1),v_tpage.y+at.y);\n" \
    "  return vram_at(v_clut.x+((bits>>((at.x&1)*8))&255),g_row);\n" \
    "}\n" \
    "vec4 impact_colour(int raw,bool coverage){\n" \
    "  bool opaque=raw!=0 && (v_semi==0 || (raw&32768)==0);\n" \
    "  return opaque && v_semi==3 && !coverage?vec4(0.):vec4(col5(raw),opaque?1.:0.);\n" \
    "}\n" \
    "vec4 impact_emission(vec2 local,int address,ivec2 span,bool coverage,bool soften_edge){\n" \
    "  vec2 p=local+.5*vec2(span)-.5; ivec2 cell=ivec2(floor(p)); vec2 f=fract(p);\n" \
    "  vec4 a=impact_colour(impact_pixel(cell,address,span),coverage), b=impact_colour(impact_pixel(cell+ivec2(1,0),address,span),coverage);\n" \
    "  vec4 c=impact_colour(impact_pixel(cell+ivec2(0,1),address,span),coverage), d=impact_colour(impact_pixel(cell+ivec2(1),address,span),coverage);\n" \
    "  vec4 result=mix(mix(a,b,f.x),mix(c,d,f.x),f.y);\n" \
    "  vec2 edge=.5*vec2(span)-abs(local);\n" \
    "  return soften_edge?result*smoothstep(0.,1.25,min(edge.x,edge.y)):result;\n" \
    "}\n" \
    "int blast_frame_texel(ivec2 pixel,int location,bool original){\n" \
    "  pixel=clamp(pixel,v_limits.xy,v_limits.zw);\n" \
    "  if(original)return fetch_texel(pixel.x,pixel.y);\n" \
    "  ivec2 local=pixel-v_limits.xy;\n" \
    "  int u=((location>>4)&255)+local.x, v=((location>>12)&255)+local.y;\n" \
    "  int texel_word=vram_at((location&15)*64+(u>>1),v_tpage.y+v);\n" \
    "  return vram_at(v_clut.x+((texel_word>>((u&1)*8))&255),g_row);\n" \
    "}\n" \
    "vec3 blast_emission_texel(ivec2 pixel,int location,bool original,inout bool valid){\n" \
    "  int raw=blast_frame_texel(pixel,location,original);\n" \
    "  if(raw!=0 && (raw&32768)==0)valid=false;\n" \
    "  return col5(raw);\n" \
    "}\n" \
    "vec3 blast_emission(vec2 uv,int location,bool original,inout bool valid){\n" \
    "  vec2 p=uv-.5; ivec2 cell=ivec2(floor(p)); vec2 f=fract(p);\n" \
    "  vec3 a=blast_emission_texel(cell,location,original,valid);\n" \
    "  vec3 b=blast_emission_texel(cell+ivec2(1,0),location,original,valid);\n" \
    "  vec3 c=blast_emission_texel(cell+ivec2(0,1),location,original,valid);\n" \
    "  vec3 d=blast_emission_texel(cell+ivec2(1,1),location,original,valid);\n" \
    "  return mix(mix(a,b,f.x),mix(c,d,f.x),f.y);\n" \
    "}\n" \
    "int blast_sample_texture(vec2 uv,out vec3 rgb,out int stp,out float opacity){\n" \
    "  opacity=0.;\n" \
    "  if(v_material_animation.x==" PSX_SHOCK_TAG "){\n" \
    "    int phase=int(v_material_animation.y);\n" \
    "    uv-=vec2(phase&1,(phase>>1)&1);\n" \
    "    uv.x+=10.*(float(phase>>2)+u_blast_before);\n" \
    "    if(uv.x<0. || uv.x>=200.)return 0;\n" \
    "    bool valid=true;\n" \
    "    rgb=blast_emission(uv,0,true,valid);\n" \
    "    if(!valid)return -1;\n" \
    "    rgb*=smoothstep(0.,14.,uv.x)*smoothstep(0.,5.,200.-uv.x);\n" \
    "    stp=1; return any(greaterThan(rgb,vec3(0.)))?1:0;\n" \
    "  }\n" \
    "  int next=-int(v_material_animation.x)-1, previous=int(v_material_animation.y);\n" \
    "  if(v_material_animation.z>=0. && u_semipass==1)return -1;\n" \
    "  int hold=(next>>20)&7, counter=(previous>>20)&7;\n" \
    "  bool lockon=v_material_animation.z<0. && hold==1 && (counter&4)!=0;\n" \
    "  if(lockon)counter&=3;\n" \
    "  if(hold==0 || counter>hold)return -1;\n" \
    "  float before=u_blast_before;\n" \
    "  float elapsed=float(2*(hold-counter)+((next>>23)&1))-before;\n" \
    "  float amount=clamp(abs(elapsed)/float(2*(hold+1)),0.,1.);\n" \
    "  if(v_material_animation.z<0.){\n" \
    "    int sizes=-int(v_material_animation.z);\n" \
    "    ivec2 prev_size=ivec2(sizes&63,(sizes>>6)&63), next_size=ivec2((sizes>>12)&63,(sizes>>18)&63);\n" \
    "    ivec2 span=v_limits.zw-v_limits.xy+1, extent=max(span,max(prev_size,next_size));\n" \
    "    vec2 local=((uv-vec2(v_limits.xy))/vec2(span)-.5)*vec2(extent);\n" \
    "    int here=(v_tpage.x/64)|(v_limits.x<<4)|(v_limits.y<<12);\n" \
    "    bool coverage=v_semi==0 || ((hold==2 || lockon) && u_semimode==4 && u_semipass==0);\n" \
    "    bool soften_edge=v_semi==2 && coverage && hold==2;\n" \
    "    if(!coverage){\n" \
    "      int raw=impact_pixel(ivec2(floor(local+.5*vec2(span))),here,span);\n" \
    "      if(raw!=0 && (raw&32768)==0){rgb=col5(raw);stp=0;return 1;}\n" \
    "      if(u_semipass==1)return 0; }\n" \
    "    int other=(elapsed<0.?previous:next)&1048575;\n" \
    "    vec4 art=impact_emission(local,here,span,coverage,soften_edge);\n" \
    "    ivec2 other_size=elapsed<0.?prev_size:next_size;\n" \
    "    if(amount>0. && (other!=here || any(notEqual(other_size,span))))\n" \
    "      art=mix(art,impact_emission(local,other,other_size,coverage,soften_edge),amount);\n" \
    "    if((previous&8388608)!=0)art*=clamp(1.-elapsed/float(2*(hold+1)),0.,1.);\n" \
    "    if(v_semi==0){if(art.a<.5)return 0;rgb=art.rgb/art.a;stp=0;return 1;}\n" \
    "    rgb=art.rgb; opacity=coverage?art.a:0.;\n" \
    "    stp=opacity>=1.?0:1;return opacity>0. || any(greaterThan(rgb,vec3(0.)))?1:0;\n" \
    "  }\n" \
    "  float fade=clamp((v_col.a+before)/4.,0.,1.);\n" \
    "  if(fade<=0.)return 0;\n" \
    "  int location=(elapsed<0.?previous:next)&1048575;\n" \
    "  bool valid=true;\n" \
    "  vec3 current=blast_emission(uv,0,true,valid);\n" \
    "  int current_location=(v_tpage.x/64)|(v_limits.x<<4)|(v_limits.y<<12);\n" \
    "  vec3 other=amount>0. && location!=current_location?blast_emission(uv,location,false,valid):current;\n" \
    "  if(!valid)return -1;\n" \
    "  rgb=mix(current,other,amount)*fade; stp=1;\n" \
    "  return any(greaterThan(rgb,vec3(0.)))?1:0;\n" \
    "}\n"

#define PSX_BLAST_SAMPLE \
    "  if(((v_depth==1 && (v_semi==2 || (v_semi==0 && v_material_animation.z<0.))) ||\n" \
    "      (v_depth==0 && v_material_animation.z<0. && (v_semi==2 || v_semi==3))) &&\n" \
    "     (u_twin.x|u_twin.y)==0 && u_semipass<3){\n" \
    "    int effect=blast_sample_texture(sample_uv,rgb,stp,opacity);\n" \
    "    if(effect>=0)return effect!=0;\n" \
    "  }\n"
