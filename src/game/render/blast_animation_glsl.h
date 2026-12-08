#pragma once

#define PSX_BLAST_GLSL \
    "uniform float u_blast_before;\n" \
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
    "vec3 blast_emission(vec2 uv,int location,bool original,bool smooth_sampling,inout bool valid){\n" \
    "  if(!smooth_sampling && (g_filter&15)==0)return blast_emission_texel(ivec2(floor(uv)),location,original,valid);\n" \
    "  vec2 p=uv-.5; ivec2 cell=ivec2(floor(p)); vec2 f=fract(p);\n" \
    "  vec3 a=blast_emission_texel(cell,location,original,valid);\n" \
    "  vec3 b=blast_emission_texel(cell+ivec2(1,0),location,original,valid);\n" \
    "  vec3 c=blast_emission_texel(cell+ivec2(0,1),location,original,valid);\n" \
    "  vec3 d=blast_emission_texel(cell+ivec2(1,1),location,original,valid);\n" \
    "  return mix(mix(a,b,f.x),mix(c,d,f.x),f.y);\n" \
    "}\n" \
    "int blast_sample_texture(vec2 uv,out vec3 rgb,out int stp){\n" \
    "  int next=-int(v_material_animation.x)-1, previous=int(v_material_animation.y);\n" \
    "  bool drain=(previous&8388608)!=0;\n" \
    "  if(drain && u_semipass==1)return -1;\n" \
    "  int hold=(next>>20)&7, counter=(previous>>20)&7;\n" \
    "  if(hold==0 || counter>hold)return -1;\n" \
    "  float before=u_blast_before;\n" \
    "  float elapsed=float(2*(hold-counter)+((next>>23)&1))-before;\n" \
    "  float amount=clamp(abs(elapsed)/float(2*(hold+1)),0.,1.);\n" \
    "  float fade=clamp((v_col.a+before)/4.,0.,1.);\n" \
    "  if(fade<=0.)return 0;\n" \
    "  if(!drain && amount==0. && fade==1.)return -1;\n" \
    "  int location=(elapsed<0.?previous:next)&1048575;\n" \
    "  bool valid=true;\n" \
    "  vec3 current=blast_emission(uv,0,true,drain,valid);\n" \
    "  int current_location=(v_tpage.x/64)|(v_limits.x<<4)|(v_limits.y<<12);\n" \
    "  vec3 other=amount>0. && (!drain || location!=current_location)?blast_emission(uv,location,false,drain,valid):current;\n" \
    "  if(!valid)return -1;\n" \
    "  rgb=mix(current,other,amount)*fade; stp=1;\n" \
    "  return any(greaterThan(rgb,vec3(0.)))?1:0;\n" \
    "}\n"

#define PSX_BLAST_SAMPLE \
    "  if(v_depth==1 && v_semi==2 && (u_twin.x|u_twin.y)==0 && u_semipass<3){\n" \
    "    int effect=blast_sample_texture(sample_uv,rgb,stp);\n" \
    "    if(effect>=0)return effect!=0;\n" \
    "  }\n"
