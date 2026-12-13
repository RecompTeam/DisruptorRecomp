#pragma once

#define PSX_DYNAMIC_SKY_GLSL \
    "#ifndef PSX_NO_DYNAMIC_SKY\n" \
    "uniform sampler2D u_cloud_field;\n" \
    "uniform vec4 u_cloud_frame, u_cloud_focal, u_cloud_lens, u_cloud_motion, u_cloud_palette;\n" \
    "uniform vec4 u_cloud_horizon, u_cloud_zenith, u_cloud_dark, u_cloud_lit, u_cloud_light;\n" \
    "uniform vec4 u_cloud_haze;\n" \
    "uniform vec4 u_deck_eye;\n" \
    "vec3 cloud_world_from_view(vec3 ray){\n" \
    "  return normalize(vec3(u_cloud_focal.z*ray.z+u_cloud_focal.w*ray.x,-ray.y,\n" \
    "                        u_cloud_focal.w*ray.z-u_cloud_focal.z*ray.x));\n" \
    "}\n" \
    "vec3 cloud_world_ray(){\n" \
    "  vec2 pixel=gl_FragCoord.xy/u_cloud_frame.w-u_cloud_frame.xy;\n" \
    "  vec3 ray=u_cloud_lens.w>0.5 ? camera_ray(vec2(pixel.x,pixel.y-120.),u_cloud_focal.xy,u_cloud_lens.xyz)\n" \
    "    : vec3(pixel.x/u_cloud_focal.x,(pixel.y-u_cloud_frame.z)/u_cloud_focal.y,1.);\n" \
    "  return cloud_world_from_view(ray);\n" \
    "}\n" \
    "/* Project to each window's reveal in game space. The opaque jambs trim the small overlap. */\n" \
    "bool deck_opening(vec2 offset,vec2 slope,float depth,float forward){\n" \
    "  return forward>0. && depth>=0. && all(lessThan(abs(offset*forward+slope*depth),vec2(142.,76.)*forward));\n" \
    "}\n" \
    "bool deck_window(vec3 ray){\n" \
    "  vec3 eye=u_deck_eye.xyz;\n" \
    "  /* The lift's solid rear wall is at x 3624. Allow two units behind the jambs for pixel rounding. */\n" \
    "  if(eye.x>=3624. && ray.x>0.){\n" \
    "    float depth=3880.-eye.x;\n" \
    "    if(abs((eye.z-2584.)*ray.x+ray.z*depth)<=98.*ray.x && ray.y*depth<=(2882.-eye.y)*ray.x)return true;\n" \
    "  }\n" \
    "  return deck_opening(eye.zy-vec2(2168.,2780.),ray.zy,eye.x-2516.,-ray.x) ||\n" \
    "         deck_opening(eye.xy-vec2(3368.,2780.),ray.xy,eye.z-1700.,-ray.z) ||\n" \
    "         deck_opening(eye.xy-vec2(2984.,2780.),ray.xy,3532.-eye.z,ray.z);\n" \
    "}\n" \
    "vec2 cloud_plane(vec3 ray,float height,float scale){\n" \
    "  float up=max(ray.y,0.);\n" \
    "  return ray.xz*((2.+height)/(sqrt(up*up+height*(2.+height))+up))*scale;\n" \
    "}\n" \
    "float cloud_star(vec3 ray){\n" \
    "  vec3 cell=floor(ray*185.), p=fract(cell*vec3(.1031,.1030,.0973));\n" \
    "  p+=dot(p,p.yzx+33.33); float chance=fract((p.x+p.y)*p.z);\n" \
    "  return step(.984,chance)*(1.-smoothstep(.07,.24,length(fract(ray*185.)-.5)));\n" \
    "}\n" \
    "vec3 martian_dust(vec3 ray){\n" \
    "  float up=clamp(ray.y,0.,1.);\n" \
    "  vec3 sky=mix(u_cloud_horizon.rgb,u_cloud_zenith.rgb,smoothstep(0.,.90,up));\n" \
    "  float visible=smoothstep(.025,.24,up);\n" \
    "  if(visible<=0.)return sky;\n" \
    "  float phase=u_cloud_motion.x,lod=clamp(3.8-9.*up,0.,3.8);\n" \
    "  mat2 wind=mat2(.92388,-.38268,.38268,.92388);\n" \
    "  vec2 high=wind*cloud_plane(ray,.085,u_cloud_motion.w)*vec2(.75,3.4)+vec2(-9.,1.)*phase;\n" \
    "  vec4 upper=textureLod(u_cloud_field,high,lod+.5);\n" \
    "  vec2 low=wind*cloud_plane(ray,.035,u_cloud_motion.z)*vec2(.80,2.7)+vec2(-16.,2.)*phase;\n" \
    "  low+=.16*(vec2(upper.r,upper.a)-.5);\n" \
    "  float broad=smoothstep(.24,.78,textureLod(u_cloud_field,low,lod).r);\n" \
    "  float thin=smoothstep(.32,.80,upper.a);\n" \
    "  vec3 dust=mix(u_cloud_dark.rgb,u_cloud_lit.rgb,.18+.64*broad);\n" \
    "  sky=mix(sky,dust,visible*u_cloud_horizon.w*(.28+.72*broad));\n" \
    "  sky=mix(sky,mix(u_cloud_dark.rgb,u_cloud_lit.rgb,.70),visible*u_cloud_zenith.w*thin*.65);\n" \
    "  if(u_cloud_light.w>0.){\n" \
    "    float sun_dot=clamp(dot(ray,u_cloud_light.xyz),0.,1.);\n" \
    "    float transmission=1.-.55*mix(broad,thin,.35);\n" \
    "    float halo=.14*smoothstep(.76,.995,sun_dot)+.26*smoothstep(.965,.9999,sun_dot);\n" \
    "    float disk=smoothstep(.99994,.999975,sun_dot);\n" \
    "    sky=mix(sky,vec3(.91,.56,.31),visible*transmission*halo);\n" \
    "    sky=mix(sky,vec3(.98,.81,.54),visible*transmission*disk*.8);\n" \
    "  }\n" \
    "  return sky;\n" \
    "}\n" \
    "vec3 rooftops_front(vec3 ray){\n" \
    "  float up=clamp(ray.y,0.,1.);\n" \
    "  vec3 sky=mix(u_cloud_horizon.rgb,u_cloud_zenith.rgb,sqrt(up));\n" \
    "  float visible=smoothstep(.015,.30,up);\n" \
    "  if(visible<=0.)return u_cloud_horizon.rgb;\n" \
    "  float phase=u_cloud_motion.x,lod=clamp(4.2-10.*up,0.,4.2);\n" \
    "  mat2 wind=mat2(.93969,.34202,-.34202,.93969);\n" \
    "  vec2 high=wind*cloud_plane(ray,.050,u_cloud_motion.w)*vec2(.80,2.6)+vec2(-7.,2.)*phase;\n" \
    "  vec4 upper=textureLod(u_cloud_field,high,lod+.6);\n" \
    "  float veil=smoothstep(1.-u_cloud_zenith.w-.12,1.-u_cloud_zenith.w+.18,upper.a);\n" \
    "  sky=mix(sky,mix(u_cloud_dark.rgb,u_cloud_lit.rgb,.76),visible*veil*.48);\n" \
    "  vec2 low=wind*cloud_plane(ray,.012,u_cloud_motion.z)*vec2(.90,2.1)+vec2(-11.,1.)*phase;\n" \
    "  low+=.13*(vec2(upper.r,upper.a)-.5);\n" \
    "  vec4 front=textureLod(u_cloud_field,low,lod);\n" \
    "  float edge=1.-u_cloud_horizon.w;\n" \
    "  float cover=smoothstep(edge-.085,edge+.12,front.r);\n" \
    "  float thickness=smoothstep(edge+.025,edge+.24,front.r);\n" \
    "  vec2 light_dir=u_cloud_light.w>0.?u_cloud_light.xz:vec2(-.6,.7);\n" \
    "  float silver=clamp(.53-dot((front.gb-.5)*2.,light_dir)*1.15,0.,1.);\n" \
    "  vec3 clouds=mix(u_cloud_dark.rgb,u_cloud_lit.rgb,.32+.35*silver+.20*(1.-thickness));\n" \
    "  sky=mix(sky,clouds,cover*visible*.91);\n" \
    "  if(u_cloud_light.w>0.){\n" \
    "    float sun_dot=clamp(dot(ray,u_cloud_light.xyz),0.,1.);\n" \
    "    float halo=.18*smoothstep(.72,.995,sun_dot)+.27*smoothstep(.965,.9998,sun_dot);\n" \
    "    float transmission=1.-.78*cover;\n" \
    "    sky=mix(sky,vec3(.88,.92,.98),visible*halo*transmission);\n" \
    "    sky=mix(sky,vec3(.98,.97,.92),visible*transmission*smoothstep(.99982,.99994,sun_dot));\n" \
    "  }\n" \
    "  return mix(u_cloud_horizon.rgb,sky,smoothstep(0.,.095,up));\n" \
    "}\n" \
    "vec2 jupiter_eddy(vec2 point,vec2 centre,float inverse_radius_squared,float spin){\n" \
    "  vec2 delta=point-centre;\n" \
    "  float reach=max(0.,1.-dot(delta,delta)*inverse_radius_squared);\n" \
    "  float twist=spin*reach*reach;\n" \
    "  return centre+(delta+twist*vec2(-delta.y,delta.x))*inversesqrt(1.+twist*twist);\n" \
    "}\n" \
    "vec3 jupiter_streams(vec3 ray){\n" \
    "  float up=clamp(ray.y,0.,1.);\n" \
    "  float visible=smoothstep(.015,.23,up);\n" \
    "  if(visible<=0.)return u_cloud_horizon.rgb;\n" \
    "  float phase=u_cloud_motion.x,lod=clamp(3.9-8.5*up,0.,3.9);\n" \
    "  mat2 wind=mat2(.866025,.5,-.5,.866025);\n" \
    "  vec2 high=wind*cloud_plane(ray,.085,u_cloud_motion.w)*vec2(.62,2.4)+vec2(-5.,1.)*phase;\n" \
    "  vec4 upper=textureLod(u_cloud_field,high,lod+.6);\n" \
    "  vec2 ribbon=wind*cloud_plane(ray,.045,u_cloud_motion.z);\n" \
    "  ribbon=jupiter_eddy(ribbon,vec2(-.18,.14),11.,3.2);\n" \
    "  ribbon=jupiter_eddy(ribbon,vec2(.23,-.13),17.,-2.4);\n" \
    "  float shear=.36*(upper.r-.5)+.13*(upper.a-.5);\n" \
    "  vec2 low=ribbon*vec2(.72,3.4)+vec2(.12*(upper.a-.5),shear)+vec2(9.,-2.)*phase;\n" \
    "  vec4 flow=textureLod(u_cloud_field,low,lod);\n" \
    "  float belt=.5+.5*cos(6.2831853*(ribbon.y*3.8+.45*(upper.a-.5)));\n" \
    "  float centre=1.-u_cloud_horizon.w;\n" \
    "  float bands=smoothstep(centre-.20,centre+.31,mix(flow.r,belt,.34));\n" \
    "  float veil=smoothstep(1.-u_cloud_zenith.w-.12,1.-u_cloud_zenith.w+.22,upper.a);\n" \
    "  vec3 deep=mix(u_cloud_zenith.rgb,u_cloud_dark.rgb,.65);\n" \
    "  vec3 gas=mix(deep,u_cloud_lit.rgb,.18+.78*bands);\n" \
    "  float pale=smoothstep(.48,.78,flow.r)*smoothstep(.34,.75,flow.a);\n" \
    "  gas=mix(gas,vec3(.91,.75,.85),pale*.55);\n" \
    "  float amber=smoothstep(.53,.82,upper.r)*smoothstep(.40,.76,flow.a);\n" \
    "  gas=mix(gas,vec3(.88,.65,.50),amber*.60);\n" \
    "  vec3 sky=mix(u_cloud_horizon.rgb,u_cloud_zenith.rgb,smoothstep(.08,.96,up));\n" \
    "  sky=mix(sky,gas,visible*(.84+.12*veil));\n" \
    "  if(u_cloud_light.w>0.){\n" \
    "    float sun_dot=clamp(dot(ray,u_cloud_light.xyz),0.,1.);\n" \
    "    sky=mix(sky,vec3(.96,.74,.57),visible*.19*smoothstep(.66,.995,sun_dot));\n" \
    "  }\n" \
    "  return sky;\n" \
    "}\n" \
    "vec3 triton_neptune(vec3 sky,vec3 ray){\n" \
    "  if(u_cloud_light.w<=0. || dot(ray,u_cloud_light.xyz)<.9979)return sky;\n" \
    "  vec3 centre=normalize(u_cloud_light.xyz);\n" \
    "  vec3 right=normalize(cross(vec3(0.,1.,0.),centre)),north=cross(centre,right);\n" \
    "  vec2 point=vec2(dot(ray,right),dot(ray,north))/.06104854;\n" \
    "  float radius2=dot(point,point); if(radius2>=1.025)return sky;\n" \
    "  float depth=sqrt(max(0.,1.-radius2));\n" \
    "  vec3 normal=normalize(vec3(point,depth));\n" \
    "  float latitude=dot(normal,normalize(vec3(.20,.95,.23)));\n" \
    "  float longitude=atan(normal.x,max(normal.z,.0001))*.159154943;\n" \
    "  vec4 gas=textureLod(u_cloud_field,vec2(1.35*longitude,1.75*latitude),.7);\n" \
    "  float belt=.5+.5*cos(8.5*latitude+.9*(gas.r-.5));\n" \
    "  vec3 planet=mix(vec3(.41,.61,.71),vec3(.72,.85,.91),.25+.38*belt+.14*gas.r);\n" \
    "  float wisps=smoothstep(.64,.86,gas.a)*smoothstep(.43,.76,belt);\n" \
    "  planet=mix(planet,vec3(.83,.91,.94),wisps*.28);\n" \
    "  float incidence=dot(normal,vec3(-.344,.280,.896));\n" \
    "  float illumination=.15+.85*pow(max(incidence,0.),.45);\n" \
    "  planet*=illumination*(.72+.28*depth);\n" \
    "  planet+=vec3(.07,.10,.12)*(1.-depth)*(1.-depth)*smoothstep(0.,.65,incidence);\n" \
    "  float disk=1.-smoothstep(.975,1.025,radius2);\n" \
    "  return mix(sky,planet*1.30,disk);\n" \
    "}\n" \
    "vec3 triton_nitrogen_haze(vec3 ray){\n" \
    "  float up=clamp(ray.y,0.,1.);\n" \
    "  vec3 sky=mix(u_cloud_horizon.rgb,u_cloud_zenith.rgb,sqrt(up));\n" \
    "  float visible=smoothstep(.015,.20,up);\n" \
    "  if(visible<=0.)return u_cloud_horizon.rgb;\n" \
    "  sky+=vec3(.29,.37,.49)*cloud_star(ray)*smoothstep(.20,.60,up);\n" \
    "  sky=triton_neptune(sky,ray);\n" \
    "  float phase=u_cloud_motion.x,lod=clamp(4.5-10.*up,0.,4.5);\n" \
    "  mat2 wind=mat2(.93969,-.34202,.34202,.93969);\n" \
    "  vec2 high=wind*cloud_plane(ray,.065,u_cloud_motion.w)*vec2(.82,2.15)+vec2(-3.,1.)*phase;\n" \
    "  vec4 upper=textureLod(u_cloud_field,high,lod+.6);\n" \
    "  float veil=smoothstep(1.-u_cloud_zenith.w-.10,1.-u_cloud_zenith.w+.18,upper.a*.82+upper.r*.18);\n" \
    "  sky=mix(sky,mix(u_cloud_dark.rgb,u_cloud_lit.rgb,.42+.32*upper.r),visible*veil*.52);\n" \
    "  vec2 low=wind*cloud_plane(ray,.018,u_cloud_motion.z)*vec2(.86,2.7)+vec2(-7.,2.)*phase;\n" \
    "  low+=.12*(vec2(upper.r,upper.a)-.5)+.035*(upper.gb-.5);\n" \
    "  vec4 ice=textureLod(u_cloud_field,low,lod);\n" \
    "  float edge=1.-u_cloud_horizon.w;\n" \
    "  float cover=smoothstep(edge-.10,edge+.10,ice.r);\n" \
    "  float thickness=smoothstep(edge+.04,edge+.25,ice.r);\n" \
    "  vec2 light_dir=u_cloud_light.w>0.?u_cloud_light.xz:vec2(-.6,.7);\n" \
    "  float rim=clamp(.52-dot((ice.gb-.5)*2.,light_dir)*1.6,0.,1.);\n" \
    "  vec3 mist=mix(u_cloud_dark.rgb,u_cloud_lit.rgb,.20+.46*rim+.18*(1.-thickness));\n" \
    "  float low_share=visible*cover*(.63+.12*(1.-thickness))*(1.-.35*smoothstep(.72,1.,up));\n" \
    "  sky=mix(sky,mist,low_share);\n" \
    "  return mix(u_cloud_horizon.rgb,sky,smoothstep(0.,.035,up));\n" \
    "}\n" \
    "vec3 antarctic_wind(vec3 ray){\n" \
    "  float up=clamp(ray.y,0.,1.);\n" \
    "  vec3 sky=mix(u_cloud_horizon.rgb,u_cloud_zenith.rgb,sqrt(up));\n" \
    "  float visible=smoothstep(.015,.18,up);\n" \
    "  if(visible<=0.)return u_cloud_horizon.rgb;\n" \
    "  float phase=u_cloud_motion.x,lod=clamp(4.4-10.*up,0.,4.4);\n" \
    "  mat2 wind=mat2(.965926,.258819,-.258819,.965926);\n" \
    "  vec2 high=wind*cloud_plane(ray,.055,u_cloud_motion.w)*vec2(.80,2.35)+vec2(-6.,2.)*phase;\n" \
    "  vec4 upper=textureLod(u_cloud_field,high,lod+.6);\n" \
    "  float veil=smoothstep(1.-u_cloud_zenith.w-.12,1.-u_cloud_zenith.w+.16,upper.a);\n" \
    "  sky=mix(sky,mix(u_cloud_dark.rgb,u_cloud_lit.rgb,.72+.20*upper.r),visible*veil*.52);\n" \
    "  vec2 low=wind*cloud_plane(ray,.012,u_cloud_motion.z)*vec2(.88,2.15)+vec2(-9.,1.)*phase;\n" \
    "  low+=.10*(vec2(upper.r,upper.a)-.5)+.04*(upper.gb-.5);\n" \
    "  vec4 ice=textureLod(u_cloud_field,low,lod);\n" \
    "  float edge=1.-u_cloud_horizon.w;\n" \
    "  float cover=smoothstep(edge-.085,edge+.12,ice.r);\n" \
    "  float thickness=smoothstep(edge+.035,edge+.25,ice.r);\n" \
    "  float rim=clamp(.52-dot((ice.gb-.5)*2.,vec2(-.6,.7))*1.7,0.,1.);\n" \
    "  vec3 clouds=mix(u_cloud_dark.rgb,u_cloud_lit.rgb,.28+.49*rim+.16*(1.-thickness));\n" \
    "  sky=mix(sky,clouds,visible*cover*.82);\n" \
    "  float ice_haze=smoothstep(.02,.09,up)*(1.-smoothstep(.19,.39,up));\n" \
    "  sky=mix(sky,vec3(.77,.82,.91),ice_haze*.24);\n" \
    "  return mix(u_cloud_horizon.rgb,sky,smoothstep(0.,.07,up));\n" \
    "}\n" \
    "float orbit_distant_light(vec3 ray,vec3 direction,float footprint,float angular_radius){\n" \
    "  float reach=max(angular_radius,1.22*footprint); vec3 delta=ray-direction;\n" \
    "  float radius2=reach*reach,distance2=dot(delta,delta);\n" \
    "  return 1.-smoothstep(.12*radius2,.78*radius2,distance2)\n" \
    "      +.12*(1.-smoothstep(.78*radius2,2.*radius2,distance2));\n" \
    "}\n" \
    "vec3 orbit_space(vec3 ray,float footprint){\n" \
    "  vec3 grid=ray*210.,cell=floor(grid),hash=fract(cell*vec3(.1031,.1030,.0973));\n" \
    "  hash+=dot(hash,hash.yzx+33.33); float seed=fract((hash.x+hash.y)*hash.z);\n" \
    "  float radius=mix(.11,.24,fract(seed*179.));\n" \
    "  float aa=max(.025,210.*footprint*.55);\n" \
    "  float star=step(.985,seed)*(1.-smoothstep(max(0.,radius-aa),radius+aa,length(fract(grid)-.5)));\n" \
    "  float venus=orbit_distant_light(ray,vec3(-.805052,.219511,.551096),footprint,.00015);\n" \
    "  float jupiter=orbit_distant_light(ray,vec3(-.632228,.358420,.686894),footprint,.00012);\n" \
    "  return u_cloud_horizon.rgb+vec3(.78,.87,1.)*star*mix(.38,.90,fract(seed*73.))\n" \
    "      +vec3(1.,.97,.93)*venus*1.50+vec3(.93,.82,.64)*jupiter*1.02;\n" \
    "}\n" \
    "const vec3 orbit_north=vec3(-.601717,.188288,-.776199);\n" \
    "vec2 orbit_map(vec3 normal){\n" \
    "  const vec3 meridian=vec3(.022777,-.967376,-.252319);\n" \
    "  const vec3 east=vec3(.798385,.169504,-.577798);\n" \
    "  return vec2(.486111+atan(dot(normal,east),dot(normal,meridian))*.159154943,\n" \
    "              .5-asin(clamp(dot(normal,orbit_north),-1.,1.))*.318309886);\n" \
    "}\n" \
    "float orbit_cloud_shadow(vec3 normal,vec3 sun,vec2 map_uv,float phase,float incidence,float lod){\n" \
    "  if(incidence<=.02)return 0.;\n" \
    "  vec3 east=cross(normal,orbit_north); float latitude=max(length(east),.12); east/=latitude;\n" \
    "  vec3 north=cross(east,normal); float shift=.004/max(incidence,.16);\n" \
    "  vec2 offset=shift*vec2(dot(sun,east)*.159154943/latitude,-dot(sun,north)*.318309886);\n" \
    "  float cloud=textureLod(u_cloud_field,map_uv+vec2(phase,0.)+offset,lod+1.2).a;\n" \
    "  return .22*smoothstep(.08,.80,cloud)*smoothstep(.02,.28,incidence);\n" \
    "}\n" \
    "vec3 orbit_earth(vec3 ray){\n" \
    "  const vec3 centre=vec3(.393712,.579082,.713901),sun=vec3(-.983425,-.146371,.107005);\n" \
    "  const float distance=1.321733,air2=1.024144,cloud2=1.008016;\n" \
    "  float footprint=max(length(dFdx(ray)),length(dFdy(ray)));\n" \
    "  float along=distance*dot(ray,centre),radial2=distance*distance-along*along;\n" \
    "  float edge=max(.00006,fwidth(radial2)*.55);\n" \
    "  if(along<=0. || radial2>air2+edge)return orbit_space(ray,footprint);\n" \
    "  float disk=1.-smoothstep(1.-edge,1.+edge,radial2);\n" \
    "  float depth=sqrt(clamp(1.-radial2,0.,1.));\n" \
    "  vec3 normal=normalize(ray*(along-depth)-centre*distance);\n" \
    "  float incidence=dot(normal,sun),day=smoothstep(-.11,.18,incidence);\n" \
    "  vec3 air=vec3(.13,.39,.82)*(.16+.84*day);\n" \
    "  float shell=(1.-smoothstep(1.,air2+edge,radial2))*.76;\n" \
    "  if(disk<=0.)return mix(orbit_space(ray,footprint),air,shell);\n" \
    "  float lod=clamp(log2(max(1.,652.*footprint*(along-depth)/max(depth,.055)))+.25,0.,8.);\n" \
    "  vec2 map_uv=orbit_map(normal);\n" \
    "  vec3 albedo=textureLod(u_cloud_field,map_uv+vec2(u_cloud_motion.x,0.),lod).rgb;\n" \
    "  float cloud_phase=.70+4.*u_cloud_motion.x;\n" \
    "  vec3 cloud_normal=normalize(ray*(along-sqrt(max(0.,cloud2-radial2)))-centre*distance);\n" \
    "  float cloud=textureLod(u_cloud_field,orbit_map(cloud_normal)+vec2(cloud_phase,0.),lod).a;\n" \
    "  vec3 cloud_colour=mix(vec3(.71,.80,.94),vec3(.97,.98,1.),smoothstep(.25,.86,cloud));\n" \
    "  float opacity=smoothstep(.025,.72,cloud)*.94;\n" \
    "  if(opacity<.88)albedo*=1.-orbit_cloud_shadow(normal,sun,map_uv,cloud_phase,incidence,lod);\n" \
    "  vec3 surface=mix(albedo,cloud_colour,opacity);\n" \
    "  float light=.12+.88*pow(max(0.,incidence),.42);\n" \
    "  vec3 colour=surface*light+vec3(.006,.015,.035)*(1.-light);\n" \
    "  float rim=1.-depth; float haze=clamp((.035+.14*rim*rim)*day+rim*rim*rim*.58,0.,.80);\n" \
    "  colour=mix(colour,air,haze);\n" \
    "  if(disk>=1.)return colour;\n" \
    "  return mix(mix(orbit_space(ray,footprint),air,shell),colour,disk);\n" \
    "}\n" \
    "vec3 dream_vortex(vec3 ray,float phase,float footprint){\n" \
    "  vec2 point=ray.xz/(1.+max(ray.y,0.))-vec2(.13,-.10);\n" \
    "  float radius=length(point),angle=radius>.0001?atan(point.y,point.x)*.159154943:0.;\n" \
    "  float bend=angle+.62*radius+.07*sin(6.2831853*(angle+.55*radius));\n" \
    "  float lod=clamp(log2(max(1.,1024.*footprint*(2.4+.60/max(radius,.09))))+.2,0.,5.);\n" \
    "  vec2 broad=vec2(2.*bend+2.*phase,radius*2.65+.17*sin(6.2831853*(angle-.3*radius+2.*phase)));\n" \
    "  vec4 flow=textureLod(u_cloud_field,broad,lod);\n" \
    "  vec2 thin=vec2(3.*bend-5.*phase,radius*4.5+.24*(flow.a-.5)+.10*sin(6.2831853*(2.*bend+4.*phase)));\n" \
    "  vec4 veil=textureLod(u_cloud_field,thin,lod+.45);\n" \
    "  float density=.73*flow.r+.27*veil.a;\n" \
    "  vec3 colour=mix(u_cloud_zenith.rgb,u_cloud_dark.rgb,smoothstep(.27,.62,density));\n" \
    "  float heat=smoothstep(.46,.79,density);\n" \
    "  colour=mix(colour,mix(vec3(.47,.020,.012),u_cloud_lit.rgb,smoothstep(.58,.85,flow.r)),heat);\n" \
    "  float ribbon=smoothstep(.57,.82,flow.r)*smoothstep(.42,.80,veil.r);\n" \
    "  float pulse=smoothstep(.35,.92,.5+.5*sin(6.2831853*(2.*bend+2.1*radius-4.*phase)));\n" \
    "  colour=mix(colour,vec3(.99,.31,.050),ribbon*(.28+.52*pulse));\n" \
    "  float core_radius=.32+.025*sin(12.566371*phase);\n" \
    "  float core_rim=smoothstep(.12,core_radius-.045,radius)*(1.-smoothstep(core_radius,core_radius+.14,radius));\n" \
    "  colour=mix(colour,vec3(.94,.18,.028),core_rim*smoothstep(.53,.82,veil.r)*(.18+.27*pulse));\n" \
    "  float core=1.-smoothstep(.07,core_radius,radius);\n" \
    "  return mix(colour,u_cloud_zenith.rgb,core*.93);\n" \
    "}\n" \
    "vec3 dream_abyss(vec3 ray,float phase,float footprint){\n" \
    "  float down=max(0.,-ray.y); vec2 point=ray.xz/(1.+down);\n" \
    "  float radius=length(point),bearing=radius>.0001?atan(point.y,point.x)*.159154943:0.;\n" \
    "  float spiral=bearing-.48*radius;\n" \
    "  float angle=-1.85*dot(point,point)+6.2831853*phase;\n" \
    "  float sine=sin(angle),cosine=cos(angle);\n" \
    "  point=mat2(cosine,sine,-sine,cosine)*point;\n" \
    "  float lod=clamp(log2(max(1.,1024.*footprint*2.7))+.65,0.,5.);\n" \
    "  vec4 slow=textureLod(u_cloud_field,point*vec2(1.20,1.65)+vec2(2.,-1.)*phase,lod);\n" \
    "  vec2 funnel=vec2(2.*spiral-3.*phase,3.15*radius+4.*phase+.16*(slow.r-.5));\n" \
    "  float funnel_share=smoothstep(.035,.17,radius);\n" \
    "  vec4 deep=textureLod(u_cloud_field,funnel,lod+.60+2.*(1.-funnel_share));\n" \
    "  float mass=mix(slow.a,.63*slow.a+.37*deep.r,funnel_share);\n" \
    "  vec3 colour=mix(vec3(.004,.001,.007),vec3(.23,.007,.019),smoothstep(.27,.65,mass));\n" \
    "  colour=mix(colour,vec3(.65,.050,.016),smoothstep(.53,.84,mass)*.78);\n" \
    "  float pulse=smoothstep(.32,.91,.5+.5*sin(6.2831853*(2.*spiral+1.5*radius+3.*phase)));\n" \
    "  float embers=smoothstep(.53,.79,deep.r)*smoothstep(.42,.75,slow.a)*funnel_share;\n" \
    "  colour=mix(colour,vec3(.82,.085,.024),embers*(.13+.29*pulse));\n" \
    "  return mix(colour,vec3(.008,.002,.008),smoothstep(.15,.96,down)*.38);\n" \
    "}\n" \
    "vec3 dream_storm(vec3 ray){\n" \
    "  float phase=u_cloud_motion.x,footprint=max(length(dFdx(ray)),length(dFdy(ray)));\n" \
    "  vec3 colour=ray.y>=0.?dream_vortex(ray,phase,footprint):dream_abyss(ray,phase,footprint);\n" \
    "  float horizon=1.-smoothstep(0.,.31,abs(ray.y));\n" \
    "  if(horizon<=0.)return colour;\n" \
    "  float bearing=atan(ray.z,ray.x);\n" \
    "  float warmth=.47+.22*sin(2.*bearing+12.566371*phase+5.*ray.y)+.12*cos(3.*bearing-18.849556*phase-7.*ray.y);\n" \
    "  vec3 glow=mix(vec3(.33,.016,.011),u_cloud_horizon.rgb,clamp(warmth,0.,1.));\n" \
    "  float wave=smoothstep(.58,.96,.5+.5*sin(4.*bearing-25.132741*phase+9.*ray.y));\n" \
    "  glow=mix(glow,vec3(.78,.105,.022),wave*.18);\n" \
    "  return mix(colour,glow,horizon);\n" \
    "}\n" \
    "vec3 moonlit_disk(vec3 sky,vec3 ray,float footprint){\n" \
    "  vec3 centre=normalize(u_cloud_light.xyz);\n" \
    "  vec3 delta=ray-centre; float distance2=dot(delta,delta);\n" \
    "  float halo=.20*(1.-smoothstep(0.,.009,distance2))+.08*(1.-smoothstep(0.,.10,distance2));\n" \
    "  sky=mix(sky,vec3(.49,.57,.77),halo);\n" \
    "  const float radius=.0078; float aa=clamp(footprint/radius*.55,.015,.55);\n" \
    "  if(distance2>radius*radius*(1.+aa)*(1.+aa))return sky;\n" \
    "  vec3 right=normalize(cross(vec3(0.,1.,0.),centre)),north=cross(centre,right);\n" \
    "  vec2 point=vec2(dot(ray,right),dot(ray,north))/radius;\n" \
    "  float radial=length(point),depth=sqrt(max(0.,1.-dot(point,point)));\n" \
    "  vec4 maria=textureLod(u_cloud_field,point*.37+vec2(.31,.67),clamp(log2(max(1.,footprint/radius*380.)),0.,7.));\n" \
    "  vec3 stone=mix(vec3(.56,.60,.70),vec3(.92,.94,.98),smoothstep(.30,.72,.65*maria.r+.35*maria.a));\n" \
    "  float lit=smoothstep(-.06,.24,dot(vec3(point,depth),vec3(-.45,.20,.87)));\n" \
    "  stone*=mix(.12,1.,lit)*(.78+.22*depth);\n" \
    "  return mix(sky,stone,1.-smoothstep(1.-aa,1.+aa,radial));\n" \
    "}\n" \
    "vec3 moonlit_mountains(vec3 ray){\n" \
    "  float up=clamp(ray.y,0.,1.);\n" \
    "  vec3 sky=mix(u_cloud_horizon.rgb,u_cloud_zenith.rgb,sqrt(up));\n" \
    "  sky+=vec3(.48,.56,.72)*cloud_star(ray)*smoothstep(.04,.52,up);\n" \
    "  float footprint=max(length(dFdx(ray)),length(dFdy(ray)));\n" \
    "  if(u_cloud_light.w>0.)sky=moonlit_disk(sky,ray,footprint);\n" \
    "  float phase=u_cloud_motion.x,lod=clamp(4.0-9.*up,0.,4.0);\n" \
    "  float moon_dot=u_cloud_light.w>0.?max(dot(ray,u_cloud_light.xyz),0.):0.;\n" \
    "  mat2 wind=mat2(.93969,.34202,-.34202,.93969);\n" \
    "  vec2 high=wind*cloud_plane(ray,.085,u_cloud_motion.w)*vec2(.86,1.55)+vec2(-4.,1.)*phase;\n" \
    "  vec4 upper=textureLod(u_cloud_field,high,lod+.6);\n" \
    "  float veil=smoothstep(1.-u_cloud_zenith.w-.09,1.-u_cloud_zenith.w+.19,upper.a);\n" \
    "  vec3 thin=mix(vec3(.083,.063,.15),u_cloud_lit.rgb,.20+.22*upper.r+.23*smoothstep(.38,.98,moon_dot));\n" \
    "  sky=mix(sky,thin,veil*.63);\n" \
    "  vec2 low=wind*cloud_plane(ray,.028,u_cloud_motion.z)*vec2(.90,1.46)+vec2(-9.,3.)*phase;\n" \
    "  low+=.11*(vec2(upper.r,upper.a)-.5)+.04*(upper.gb-.5);\n" \
    "  vec4 front=textureLod(u_cloud_field,low,lod);\n" \
    "  float edge=1.-u_cloud_horizon.w;\n" \
    "  float cover=smoothstep(edge-.075,edge+.13,front.r);\n" \
    "  float thickness=smoothstep(edge+.04,edge+.25,front.r);\n" \
    "  vec2 light_dir=wind*(u_cloud_light.w>0.?u_cloud_light.xz:vec2(-.6,.7));\n" \
    "  float facing=clamp(.48-dot((front.gb-.5)*2.,light_dir)*2.25,0.,1.);\n" \
    "  float rim=(1.-thickness)*facing;\n" \
    "  float silver=clamp(.15+.34*facing+.30*rim+.19*smoothstep(.24,.99,moon_dot)-.18*thickness,0.,1.);\n" \
    "  vec3 clouds=mix(u_cloud_dark.rgb,u_cloud_lit.rgb,silver);\n" \
    "  return mix(sky,clouds,cover*.96);\n" \
    "}\n" \
    "vec3 moonlit_ridge_colour(float distant,float row){\n" \
    "  float veil=(1.-smoothstep(52.,83.,row))*smoothstep(8.,56.,row);\n" \
    "  vec3 ridge=mix(vec3(.009,.012,.023),vec3(.035,.039,.071)+vec3(.012,.008,.020)*veil,smoothstep(0.,1.,distant));\n" \
    "  return ridge*(1.-smoothstep(46.,72.,row));\n" \
    "}\n" \
    "vec3 fortress_storm(vec3 ray){\n" \
    "  float up=clamp(ray.y,0.,1.);\n" \
    "  vec3 horizon=mix(u_cloud_horizon.rgb,vec3(.22,.26,.33),smoothstep(0.,.35,-ray.y));\n" \
    "  vec3 sky=mix(horizon,u_cloud_zenith.rgb,sqrt(up));\n" \
    "  float visible=smoothstep(.0,.19,up);\n" \
    "  if(visible<=0.)return horizon;\n" \
    "  float phase=u_cloud_motion.x,lod=clamp(4.2-11.*up,0.,4.2);\n" \
    "  mat2 wind=mat2(.866025,.5,-.5,.866025);\n" \
    "  vec2 high=wind*cloud_plane(ray,.105,u_cloud_motion.w)*vec2(.72,2.15)+vec2(7.,-3.)*phase;\n" \
    "  vec4 upper=textureLod(u_cloud_field,high,lod+.6);\n" \
    "  float veil=smoothstep(1.-u_cloud_zenith.w-.10,1.-u_cloud_zenith.w+.17,upper.a);\n" \
    "  vec3 stratus=mix(vec3(.12,.17,.26),vec3(.39,.50,.48),.25+.40*upper.r);\n" \
    "  sky=mix(sky,stratus,visible*veil*.55);\n" \
    "  vec2 low=wind*cloud_plane(ray,.036,u_cloud_motion.z)*vec2(.84,1.55)+vec2(-14.,5.)*phase;\n" \
    "  low+=.13*(vec2(upper.r,upper.a)-.5)+.045*(upper.gb-.5);\n" \
    "  vec4 front=textureLod(u_cloud_field,low,lod);\n" \
    "  float edge=1.-u_cloud_horizon.w;\n" \
    "  float cover=smoothstep(edge-.075,edge+.17,front.r);\n" \
    "  float thickness=smoothstep(edge+.045,edge+.28,front.r);\n" \
    "  float facing=clamp(.52-dot((front.gb-.5)*2.,vec2(.42,-.91))*2.8,0.,1.);\n" \
    "  float rim=facing*(1.-thickness);\n" \
    "  float silver=clamp(.09+.42*facing+.27*rim-.23*thickness+.09*(1.-up),0.,1.);\n" \
    "  vec3 clouds=mix(u_cloud_dark.rgb,u_cloud_lit.rgb,silver);\n" \
    "  return mix(sky,clouds,visible*cover*.97);\n" \
    "}\n" \
    "float fortress_sky_share(vec3 colour){\n" \
    "  // The bright neutral horizon and cool sky palette are distinct from the warm rock highlights.\n" \
    "  float peak=max(colour.r,max(colour.g,colour.b)),cool=max(colour.g,colour.b)-colour.r;\n" \
    "  return max(smoothstep(13.5/31.,14./31.,peak),smoothstep(4.5/31.,5./31.,peak)*smoothstep(0.,.030,cool));\n" \
    "}\n" \
    "vec3 fortress_ridge_colour(vec3 rock,float row){\n" \
    "  float haze=smoothstep(18.,88.,row)*(1.-smoothstep(119.,157.,row));\n" \
    "  return mix(rock*vec3(.86,.94,1.),vec3(.07,.09,.105),haze*.13);\n" \
    "}\n" \
    "vec3 cloud_atmosphere(vec3 ray){\n" \
    "  if(u_cloud_haze.w==1.)return martian_dust(ray);\n" \
    "  if(u_cloud_haze.w==2.)return rooftops_front(ray);\n" \
    "  if(u_cloud_haze.w==3.)return jupiter_streams(ray);\n" \
    "  if(u_cloud_haze.w==4.)return triton_nitrogen_haze(ray);\n" \
    "  if(u_cloud_haze.w==5.)return antarctic_wind(ray);\n" \
    "  if(u_cloud_haze.w==6.)return orbit_earth(ray);\n" \
    "  if(u_cloud_haze.w==7.)return dream_storm(ray);\n" \
    "  if(u_cloud_haze.w==8.)return moonlit_mountains(ray);\n" \
    "  if(u_cloud_haze.w==9.)return fortress_storm(ray);\n" \
    "  float up=max(ray.y,0.);\n" \
    "  float clear_share=1.; vec3 haze=u_cloud_horizon.rgb;\n" \
    "  if(u_cloud_haze.y>u_cloud_haze.x){\n" \
    "    clear_share=smoothstep(u_cloud_haze.x,u_cloud_haze.y,up);\n" \
    "    haze=mix(haze,u_cloud_zenith.rgb,.18*smoothstep(0.,u_cloud_haze.y,up));\n" \
    "    if(clear_share<=0.)return haze;\n" \
    "  }\n" \
    "  float phase=u_cloud_motion.x, sun_dot=max(dot(ray,u_cloud_light.xyz),0.);\n" \
    "  vec3 sky=mix(u_cloud_horizon.rgb,u_cloud_zenith.rgb,sqrt(up));\n" \
    "  bool moon=u_cloud_dark.w>1.5;\n" \
    "  if(moon) sky+=vec3(.38,.48,.63)*cloud_star(ray)*smoothstep(.10,.55,up);\n" \
    "  if(u_cloud_light.w>0.){\n" \
    "    vec3 colour=moon?vec3(.65,.79,1.):vec3(1.,.82,.53);\n" \
    "    float halo=.70*smoothstep(.64,.997,sun_dot)+.30*smoothstep(.96,.9998,sun_dot);\n" \
    "    float disk=smoothstep(moon?.99948:.99982,moon?.99965:.99990,sun_dot);\n" \
    "    sky=mix(sky,colour,halo*(moon?.25:.56));\n" \
    "    sky=mix(sky,moon?vec3(.96,.97,1.):vec3(1.,.93,.67),disk);\n" \
    "  }\n" \
    "  float lod=clamp(4.8-13.*up,0.,4.8);\n" \
    "  vec2 high=cloud_plane(ray,.019,u_cloud_motion.w*1.35)*vec2(.83,1.28)+vec2(-2.,3.)*phase;\n" \
    "  vec4 upper=textureLod(u_cloud_field,high,lod);\n" \
    "  float veil=smoothstep(1.-u_cloud_zenith.w,1.14-u_cloud_zenith.w,upper.a*.86+upper.r*.14);\n" \
    "  sky=mix(sky,mix(u_cloud_dark.rgb,u_cloud_lit.rgb,.74),veil*.59);\n" \
    "  vec2 flow=vec2(upper.r,upper.a)-.5+.35*(upper.gb-.5);\n" \
    "  vec2 low=cloud_plane(ray,.005,u_cloud_motion.z*1.55)+vec2(3.,1.)*phase+flow*.055;\n" \
    "  vec4 field=textureLod(u_cloud_field,low,lod);\n" \
    "  float density=field.r;\n" \
    "  float edge=1.-u_cloud_horizon.w;\n" \
    "  float cover=smoothstep(edge-.040,edge+.10,density);\n" \
    "  float thickness=smoothstep(edge+.025,edge+.26,density);\n" \
    "  vec2 light_dir=u_cloud_light.w>0.?u_cloud_light.xz:vec2(-.6,.7);\n" \
    "  float rim=clamp(.47-dot((field.gb-.5)*2.,light_dir)*2.9,0.,1.);\n" \
    "  float lit=clamp(.22+.69*rim-.31*thickness+.24*sun_dot*u_cloud_light.w,0.,1.);\n" \
    "  vec3 clouds=mix(u_cloud_dark.rgb,u_cloud_lit.rgb,lit);\n" \
    "  vec3 atmosphere=mix(sky,clouds,cover*.96);\n" \
    "  return clear_share<1.?mix(haze,atmosphere,clear_share):atmosphere;\n" \
    "}\n" \
    "vec3 cloud_atmosphere(){return cloud_atmosphere(cloud_world_ray());}\n" \
    "vec3 cloud_fog_colour(vec3 fog){\n" \
    "  vec3 ray=cloud_world_ray();\n" \
    "  float share=smoothstep(-.015,.27,atan(ray.y,length(ray.xz)));\n" \
    "  return share>0.?mix(fog,cloud_atmosphere(ray),share):fog;\n" \
    "}\n" \
    "bool cloud_panorama_palette(int clut_x,int clut_y){\n" \
    "  return clut_x==int(u_cloud_palette.x) && clut_y>=int(u_cloud_palette.y) && clut_y<=int(u_cloud_palette.y)+11;\n" \
    "}\n" \
    "float cloud_panorama_share(inout vec3 original,float row,int clut_x,int clut_y){\n" \
    "  if(!cloud_panorama_palette(clut_x,clut_y))return 0.;\n" \
    "  float palette_share=1.-smoothstep(0.,11.,float(clut_y)-u_cloud_palette.y);\n" \
    "  if(u_cloud_haze.w==3.)return palette_share;\n" \
    "  if(u_cloud_haze.w==8.){\n" \
    "    // Prison's two ridge colours have no red and at most one five-bit step of blue.\n" \
    "    float clear=smoothstep(0.,.068,original.r+max(0.,original.b-1./31.));\n" \
    "    float distant=smoothstep(.004,.028,original.g-.30*original.b);\n" \
    "    original=mix(original,moonlit_ridge_colour(distant,row),palette_share);\n" \
    "    return mix(1.,clear,smoothstep(u_cloud_palette.z,u_cloud_palette.w,row))*palette_share;\n" \
    "  }\n" \
    "  if(u_cloud_haze.w==9.){\n" \
    "    float clear=mix(1.,fortress_sky_share(original),smoothstep(u_cloud_palette.z,u_cloud_palette.w,row));\n" \
    "    original=mix(original,fortress_ridge_colour(original,row),(1.-clear)*palette_share);\n" \
    "    return clear*palette_share;\n" \
    "  }\n" \
    "  // The original Mars disk must not survive the panorama-to-haze blend.\n" \
    "  if(u_cloud_haze.w==1.)original=mix(original,u_cloud_horizon.rgb,palette_share);\n" \
    "  float share=1.-smoothstep(u_cloud_palette.z,u_cloud_palette.w,row);\n" \
    "  if(u_cloud_lit.w>0.){\n" \
    "    float clear=u_cloud_lit.w>1.5 ? smoothstep(.07,.16,original.b)*smoothstep(.005,.055,original.b-original.g)\n" \
    "      : smoothstep(.16,.32,max(original.r,max(original.g,original.b)));\n" \
    "    share=mix(1.,clear,smoothstep(u_cloud_palette.z,u_cloud_palette.w,row))\n" \
    "      *(1.-smoothstep(42.,110.,row));\n" \
    "  }\n" \
    "  return share*palette_share;\n" \
    "}\n" \
    "#endif\n"
