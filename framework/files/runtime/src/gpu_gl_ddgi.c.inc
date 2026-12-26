/* Probe lighting prototype, included once by gpu_gl_renderer.c (DDGI, Majercik 2019): the world triangles of the last world
 * draw go into a BVH, a grid of probes that follows the camera casts rays through it, and each probe keeps its irradiance and
 * distances in octahedral tiles. The picture is multiplied by the probes' light relative to its average. */
#include "gpu_ddgi.h"
#include "gpu_ddgi_bvh.h"
#include "gpu_ddgi_emitters.h"
#include "gpu_ddgi_fit.h"
#include "gpu_ddgi_lamp_grid.h"
#include "gpu_ddgi_partition.h"
#include "gpu_ddgi_probe_history.h"
#include "gpu_ddgi_turn.h"
#include "gpu_ddgi_work.h"

#define DDGI_BOUNCE_WORD (DDGI_MOVER_MAPS * 128)
#if DDGI_BOUNCE_WORD + DDGI_BOUNCE_LIMIT / 32 > DDGI_MOVER_WORDS
#error "The light paths do not fit in the moving shadow mask"
#endif

#define DDGI_NX 20
#define DDGI_NY 8
#define DDGI_NZ 20
#define DDGI_PROBES (DDGI_NX * DDGI_NY * DDGI_NZ)
#define DDGI_RAYS 128
#define DDGI_SPACING 400.0f
#define DDGI_FARTHEST 4000.0f
#define DDGI_IRR 8
#define DDGI_DIST 16
#define DDGI_ROWS 64
#define DDGI_MAX_TRIS GPU_DDGI_FRAME_TRIS
#define DDGI_FRAME_BANKS 4
#define DDGI_OVERRIDE_ROWS ((GPU_DDGI_LEVEL_TRIS + 2047) / 2048)
#define DDGI_LEVEL_ROWS 480
#define DDGI_PROBE_BANKS 4
_Static_assert(sizeof(DdgiStaticOverride) == 2 * sizeof(float), "probe face overrides occupy two texture components");

#define DDGI_GL_RGBA32F 0x8814
#define DDGI_GL_R32UI 0x8236
#define DDGI_GL_RED_INTEGER 0x8D94
#define DDGI_GL_RGBA16F 0x881A
#define DDGI_SUN_UNIT 16 /* the sun map and the sky maps: unit 14 holds the sky grown above the panorama, bound once a level */
#define DDGI_SKY_UNIT 17
#define DDGI_AIR_W 64
#define DDGI_AIR_H 16
#define DDGI_AIR_D 64
#define DDGI_AIR_CELL 256.0f /* 0.13..0.23 ms a game frame at a 4090, lamp light is broad and the sun goes by its map */
#define DDGI_GL_RG32F 0x8230
#define DDGI_GL_RG 0x8227
#define DDGI_GL_R8 0x8229
#define DDGI_GL_RG8 0x822B
#define DDGI_GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#define DDGI_GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define DDGI_GL_CURRENT_PROGRAM 0x8B8D
#define DDGI_GL_VERTEX_ARRAY_BINDING 0x85B5
#define DDGI_GL_ACTIVE_TEXTURE 0x84E0
#define DDGI_GL_CONSTANT_ALPHA 0x8003
#define DDGI_GL_ONE_MINUS_CONSTANT_ALPHA 0x8004
#define DDGI_GL_FUNC_ADD 0x8006
#define DDGI_GL_BLEND_SRC_RGB 0x80C9
#define DDGI_GL_BLEND_DST_RGB 0x80C8
#define DDGI_GL_BLEND_SRC_ALPHA 0x80CB
#define DDGI_GL_BLEND_DST_ALPHA 0x80CA
#define DDGI_GL_BLEND_EQUATION_RGB 0x8009
#define DDGI_GL_BLEND_EQUATION_ALPHA 0x883D
#define DDGI_GL_BLEND_COLOR 0x8005

#define DDGI_STR2(x) #x
#define DDGI_STR(x) DDGI_STR2(x)
#define DDGI_GLSL_COMMON                                                                                                              \
    "#define NX " DDGI_STR(DDGI_NX) "\n#define NY " DDGI_STR(DDGI_NY) "\n#define NZ " DDGI_STR(DDGI_NZ) "\n"                      \
    "#define RAYS " DDGI_STR(DDGI_RAYS) "\n#define IRR " DDGI_STR(DDGI_IRR) "\n#define DIST " DDGI_STR(DDGI_DIST) "\n"             \
    "vec3 fib(int i){ float phi = 2.399963229728653*float(i); float z = 1.0 - (2.0*float(i) + 1.0)/float(RAYS);\n"                  \
    "  float r = sqrt(max(0.0, 1.0 - z*z)); return vec3(r*cos(phi), r*sin(phi), z); }\n"                                          \
    "vec2 sgn2(vec2 v){ return vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0); }\n"                                         \
    "vec2 oct_encode(vec3 v){ v /= abs(v.x) + abs(v.y) + abs(v.z); vec2 e = v.xy; if (v.z < 0.0) e = (1.0 - abs(v.yx))*sgn2(v.xy);\n" \
    "  return e; }\n"                                                                                                              \
    "vec3 oct_decode(vec2 e){ vec3 v = vec3(e, 1.0 - abs(e.x) - abs(e.y)); if (v.z < 0.0) v.xy = (1.0 - abs(v.yx))*sgn2(v.xy);\n"   \
    "  return normalize(v); }\n"                                                                                                   \
    "int posmod(int a, int n){ return a - n*int(floor(float(a)/float(n))); }\n"                                                    \
    "ivec3 slot_of(ivec3 cell){ return ivec3(posmod(cell.x, NX), posmod(cell.y, NY), posmod(cell.z, NZ)); }\n"                     \
    "ivec2 atlas_cell(ivec3 slot){ return ivec2(slot.x + NX*slot.z, slot.y); }\n"                                                  \
    "vec2 tile_uv(ivec3 cell, vec3 dir, int n, vec2 size){ vec2 e = oct_encode(dir)*0.5 + 0.5;\n"                                  \
    "  return (vec2(atlas_cell(slot_of(cell))*(n + 2)) + 1.0 + e*float(n))/size; }\n"

/* The world triangles' BVH and their textures in VRAM, for rays. */
#define DDGI_GLSL_RAY                                                                                                                 \
    "uniform sampler2D u_nodes, u_tris;\n"                                                                                           \
    "uniform usampler2D u_vram;\n"                                                                                                   \
    "vec4 fetch(sampler2D s, int i){ return texelFetch(s, ivec2(i & 1023, i >> 10), 0); }\n"                                       \
    "int vram_at(int x, int y){ return int(texelFetch(u_vram, ivec2(x & 1023, y & 511), 0).r); }\n"                               \
    "int texel(vec2 uv, int tpage, int clut){\n"                                                                                     \
    "  int u = int(floor(uv.x)) & 255, v = int(floor(uv.y)) & 255;\n"                                                                \
    "  int tx = (tpage & 15)*64, ty = ((tpage >> 4) & 1)*256, depth = (tpage >> 7) & 3;\n"                                          \
    "  int cx = (clut & 63)*16, cy = (clut >> 6) & 511;\n"                                                                           \
    "  if (depth == 0) { int px = vram_at(tx + (u >> 2), ty + v); return vram_at(cx + ((px >> ((u & 3)*4)) & 15), cy); }\n"       \
    "  if (depth == 1) { int px = vram_at(tx + (u >> 1), ty + v); return vram_at(cx + ((px >> ((u & 1)*8)) & 255), cy); }\n"      \
    "  return vram_at(tx + u, ty + v); }\n"                                                                                          \
    "vec3 col5(int raw){ return vec3(float(raw & 31), float((raw >> 5) & 31), float((raw >> 10) & 31))/31.0; }\n"                  \
    "vec3 rgb8(float c){ int i = int(c); return vec3(float(i & 255), float((i >> 8) & 255), float((i >> 16) & 255))/255.0; }\n"   \
    "vec2 uv8(float w){ int i = int(w); return vec2(float(i & 255), float((i >> 8) & 255)) + 0.5; }\n"                             \
    "vec2 frame_surface(int i){ vec4 a=fetch(u_tris, " DDGI_STR(DDGI_ROWS) "*1024+i/2); return (i&1)==0 ? a.xy : a.zw; }\n" \
    "/* Static mode 1 uses the frame's palettes, mode 2 also limits the ray to faces drawn in the frame. */\n"                    \
    "int bvh_hit_in(sampler2D nodes, sampler2D tris, vec3 o, vec3 d, float tmin, inout float best, out float hu, out float hv,\n" \
    "               bool solid_only, bool any, bool skip_moving, int static_mode, inout int best_rank){\n" \
    "  vec3 safe = vec3(abs(d.x) < 1e-7 ? 1e-7 : d.x, abs(d.y) < 1e-7 ? 1e-7 : d.y, abs(d.z) < 1e-7 ? 1e-7 : d.z), inv = 1.0/safe;\n" \
    "  int hit = -1; hu = 0.0; hv = 0.0;\n" \
    "  int cursor = 0, end = 1;\n" \
    "  while (cursor < end) {\n" \
    "    int ni = cursor++; vec4 a = fetch(nodes, ni*2), b = fetch(nodes, ni*2 + 1);\n" \
    "    int count = int(b.w); if (ni == 0 && count == 0) end = int(a.w);\n" \
    "    vec3 t0 = (a.xyz - o)*inv, t1 = (b.xyz - o)*inv, tn3 = min(t0, t1), tf3 = max(t0, t1);\n" \
    "    float tn = max(max(tn3.x, tn3.y), max(tn3.z, 0.0)), tf = min(min(tf3.x, tf3.y), min(tf3.z, best));\n" \
    "    if (tn > tf || tf <= tmin) { if (count == 0) cursor = int(a.w); continue; }\n" \
    "    for (int k = 0; k < count; ++k) {\n"                                                                                        \
    "      int i = int(a.w) + k;\n"                                                                                                  \
    "      vec4 v0 = fetch(tris, i*5), v1 = fetch(tris, i*5 + 1), v2 = fetch(tris, i*5 + 2);\n"                               \
    "      vec3 e1 = v1.xyz - v0.xyz, e2 = v2.xyz - v0.xyz, p = cross(d, e2);\n"                                                    \
    "      float det = dot(e1, p); if (abs(det) < 1e-9) continue;\n"                                                                 \
    "      float id = 1.0/det; vec3 s = o - v0.xyz; float u = dot(s, p)*id; if (u < 0.0 || u > 1.0) continue;\n"                    \
    "      vec3 q = cross(s, e1); float v = dot(d, q)*id; if (v < 0.0 || u + v > 1.0) continue;\n"                                   \
    "      float t = dot(e2, q)*id; if (t <= tmin || t > best) continue;\n" \
    "      vec4 m = fetch(tris, i*5 + 3);\n"                                                                                         \
    "      if (skip_moving && (int(m.z) & 8) != 0) continue;\n" \
    "      vec2 framed = static_mode != 0 ? frame_surface(i) : vec2(0.0,m.w); int rank = int(framed.y);\n" \
    "      if (!" DDGI_STR(PSX_DDGI_NEARER(t, rank, best, best_rank)) ") continue;\n" \
    "      if (framed.x < 0.0) continue;  /* conflicting drawn palettes: test the actual frame copies only */\n" \
    "      if (framed.x > 0.0) m.x = framed.x-1.0; else if (static_mode == 2) continue;\n" \
    "      int raw = (int(m.z) & 1) != 0 ? texel(uv8(v0.w)*(1.0 - u - v) + uv8(v1.w)*u + uv8(v2.w)*v, int(m.y), int(m.x)) : 0x8000;\n" \
    "      if (raw == 0) continue;\n"                                                                                                \
    "      /* A blended command blends only texels with the mask bit: the rest of its face is solid. */\n"                          \
    "      if (solid_only && (int(m.z) & 2) != 0 && (raw & 0x8000) != 0) continue;\n"                                               \
    "      best = t; hit = i; hu = u; hv = v; best_rank = rank;\n"                                                                    \
    "      if (any) return hit; }\n"                                                                                                 \
    "  }\n"                                                                                                                          \
    "  return hit; }\n" \
    "int bvh_hit(vec3 o, vec3 d, float tmin, inout float best, out float hu, out float hv, bool solid_only, bool any){\n"            \
    "  int rank = -1; return bvh_hit_in(u_nodes, u_tris, o, d, tmin, best, hu, hv, solid_only, any, false, 0, rank); }\n"

#define DDGI_GLSL_BVH DDGI_GLSL_RAY \
    "uniform sampler2D u_level_nodes, u_level_tris;\n"                                                                              \
    "/* Toward the sun and its strength; its linear colour and how much of the baked light it takes back in shade; 1 with the\n"   \
    " * level's own BVH. */\n"                                                                                                      \
    "uniform vec4 u_sun, u_sun_colour, u_level;\n"                                                                                 \
    "int level_hit(vec3 o, vec3 d, float tmin, inout float best, out float hu, out float hv, bool solid_only, bool any){\n"      \
    "  int rank = -1; return bvh_hit_in(u_level_nodes,u_level_tris,o,d,tmin,best,hu,hv,solid_only,any,u_level.y>0.5,int(u_level.w>0.5),rank); }\n" \
    "int matched_hit(vec3 o, vec3 d, float tmin, inout float best, out float hu, out float hv){\n"                         \
    "  int rank = -1; return bvh_hit_in(u_level_nodes, u_level_tris, o, d, tmin, best, hu, hv, true, true, true, 2, rank); }\n" \
    "bool sun_blocked(vec3 o){\n"                                                                                                   \
    "  float best = 1000000.0, hu, hv;\n"                                                                                             \
    "  if (bvh_hit(o, u_sun.xyz, 1.0, best, hu, hv, true, true) >= 0) return true;\n"                                               \
    "  best = 1000000.0;\n"                                                                                                           \
    "  return u_level.x > 0.5 && level_hit(o, u_sun.xyz, 1.0, best, hu, hv, true, true) >= 0; }\n"

#define DDGI_GLSL_FITTED_RESPONSE \
    "  float side = dot(b.xyz,b.xyz) > 0.25 ? max(0.15,dot(b.xyz,-l)) : 1.0;\n" \
    "  float edge = d2 > 0.64*reach*reach ? 1.0-smoothstep(0.8*reach,reach,dist) : 1.0;\n" \
    "  return b.w*cosine*side*edge/(d2+a.w*a.w); }\n"

#define DDGI_GLSL_FITTED \
    "vec4 fitted_at(int i){ return fetch(u_level_tris, " DDGI_STR(DDGI_LEVEL_ROWS) "*1024+i); }\n" \
    "ivec3 fitted_list(vec3 p){\n" \
    "  vec4 meta = fitted_at(0); if (meta.x == 0.0) return ivec3(0, int(meta.y), -1);\n" \
    "  vec4 layout_info = fitted_at(2); ivec3 dims = ivec3(layout_info.xyz);\n" \
    "  vec3 c = floor(p/meta.x)-fitted_at(1).xyz;\n" \
    "  if (any(lessThan(c,vec3(0.0))) || any(greaterThanEqual(c,vec3(dims)))) return ivec3(0);\n" \
    "  ivec3 cell = ivec3(c); int head = " DDGI_STR(DDGI_LAMP_GRID_META) "+int(meta.y)*" DDGI_STR(DDGI_LAMP_GRID_STRIDE) ";\n" \
    "  vec2 list = fitted_at(head+cell.x+dims.x*(cell.y+dims.y*cell.z)).xy; return ivec3(list,layout_info.w); }\n" \
    "vec2 fitted_entry(ivec3 list, int i){\n" \
    "  if (list.z < 0) return vec2(float(i), 3.4e38);\n" \
    "  int at = list.x+i; vec4 item=fitted_at(list.z+at/2); return (at&1)==0 ? item.xy : item.zw; }\n" \
    "int fitted_base(int lamp){ return " DDGI_STR(DDGI_LAMP_GRID_META) "+lamp*" DDGI_STR(DDGI_LAMP_GRID_STRIDE) "; }\n" \
    "float fitted_give(int base, vec3 point, vec3 normal, bool air, out vec4 a, out vec3 l, out float dist){\n" \
    "  a = fitted_at(base); l = a.xyz-point; float d2 = dot(l,l), reach = float(" DDGI_STR(DDGI_FIT_REACH) ");\n" \
    "  dist = 0.0; if (d2 >= reach*reach) return 0.0;\n" \
    "  dist = sqrt(d2); l /= max(dist, 1e-3); float cosine = air ? 1.0 : dot(normal,l); if (cosine <= 0.0) return 0.0;\n" \
    "  vec4 b = fitted_at(base+1);\n" DDGI_GLSL_FITTED_RESPONSE

static const char *DDGI_VS =
    "#version 330\n"
    "void main(){ vec2 p = vec2((gl_VertexID<<1)&2, gl_VertexID&2); gl_Position = vec4(p*2.0 - 1.0, 0.0, 1.0); }\n";

/* One fragment a ray: x the ray, y the probe. rgb the added lights' light it brings back, a its length, negative for a back
 * face, DDGI_SKIP for a probe out of every added light's reach. */
#define DDGI_SKIP "-1e9"
#define DDGI_GLSL_WORK \
    "uniform usampler2D u_work; uniform int u_sparse;\n" \
    "uint work_at(int i){ return texelFetch(u_work, ivec2(i % 64, i / 64), 0).r; }\n" \
    "int work_row(int probe){ return u_sparse != 0 ? int(work_at(probe)&0x7fffffffU)-1 : probe/2; }\n" \
    "int work_probe(int row, int half){ return u_sparse != 0 ? int(work_at(4096+row)) : row*2+half; }\n"
#define DDGI_FLASH_MIX \
    "float peak_channel(vec3 c){return max(c.r,max(c.g,c.b));}\n" \
    "vec3 flash_mix(vec3 total,float strongest){\n" \
    "  float peak=peak_channel(total), knee=max(0.75,strongest);\n" \
    "  if(peak<=knee)return total;\n" \
    "  float excess=peak-knee;\n" \
    "  return total*((knee+excess/(1.0+2.5*excess))/peak); }\n"

static const char *DDGI_TRACE_FS =
    "#version 330\n" DDGI_GLSL_COMMON DDGI_GLSL_BVH DDGI_GLSL_WORK DDGI_FLASH_MIX
    "#define LAMPS " DDGI_STR(GPU_DDGI_RENDER_LAMPS) "\n"
    "out vec4 frag;\n"
    "uniform vec4 u_origin;  /* the world cell of the grid's corner, spacing */\n"
    "uniform vec4 u_rot0, u_rot1, u_rot2;  /* columns of this update's turn of the rays */\n"
    "uniform vec4 u_camera;  /* where the camera stood, the side the game draws a level face from (1 or -1) */\n"
    "uniform vec4 u_sky;     /* w: the farthest a ray goes */\n"
    "uniform vec4 u_view;    /* w: which half of the probes is traced */\n"
    "uniform vec4 u_lamp[LAMPS*3], u_lamps;  /* the added lights as the lamp pass has them; their count, their strength */\n"
    "vec4 tri(bool level, int i){ return level ? fetch(u_level_tris, i) : fetch(u_tris, i); }\n"
    "bool lamp_near(vec3 p, float margin){\n"
    "  for (int i = 0; i < int(u_lamps.x); ++i) if (u_lamp[3*i + 2].w < 0.0 && distance(u_lamp[3*i].xyz, p) < u_lamp[3*i].w + margin) return true;\n"
    "  return false; }\n"
    "/* The added lights' light at p of normal n before the surface's colour: the lamp pass's, seen past the level's faces. */\n"
    "vec3 lamps_at(vec3 p, vec3 n){\n"
    "  vec3 sum = vec3(0.0); float strongest=0.0;\n"
    "  for (int i = 0; i < int(u_lamps.x); ++i) {\n"
    "    vec4 a = u_lamp[3*i], b = u_lamp[3*i + 1], c = u_lamp[3*i + 2];\n"
    "    if (c.w >= 0.0) continue;\n"
    "    vec3 l = a.xyz - p; float dist = length(l); if (dist >= a.w) continue; l /= max(dist, 1e-3);\n"
    "    float ndl = dot(n, l); if (ndl <= 0.0) continue;\n"
    "    float x = dist/a.w, r = dist/(0.35*a.w), fall = (1.0 - x*x)*(1.0 - x*x)/(1.0 + r*r), far = dist - 2.0, hu, hv;\n"
    "    float give = u_lamps.y*(b.w/(b.w + 20000.0))*2.0*(-c.w)*fall*ndl;\n"
    "    if (give < 0.002) continue;\n"
    "    float moving_far=far;\n"
    "    if (u_level.z>0.5 && far>2.0 && bvh_hit(p,l,2.0,moving_far,hu,hv,true,true)>=0) continue;\n"
    "    if (u_level.x > 0.5 && far > 2.0 && level_hit(p, l, 2.0, far, hu, hv, true, true) >= 0) continue;\n"
    "    float lum = dot(b.rgb, vec3(0.2126, 0.7152, 0.0722));\n"
    "    vec3 contribution=b.rgb/max(lum,1e-3)*give;\n"
    "    sum+=contribution; strongest=max(strongest,peak_channel(contribution)); }\n"
    "  return flash_mix(sum,strongest); }\n"
    "void main(){\n"
    "  ivec2 at = ivec2(gl_FragCoord.xy); int ray = at.x, probe = work_probe(at.y, int(u_view.w));\n"
    "  ivec3 slot = ivec3(probe % NX, probe / (NX*NZ), (probe / NX) % NZ), origin = ivec3(u_origin.xyz);\n"
    "  ivec3 cell = origin + ivec3(posmod(slot.x - origin.x, NX), posmod(slot.y - origin.y, NY), posmod(slot.z - origin.z, NZ));\n"
    "  vec3 o = vec3(cell)*u_origin.w;\n"
    "  if (!lamp_near(o, 2.0*u_origin.w)) { frag = vec4(0.0, 0.0, 0.0, " DDGI_SKIP "); return; }\n"
    "  vec3 d = mat3(u_rot0.xyz, u_rot1.xyz, u_rot2.xyz)*fib(ray);\n"
    "  float best = u_sky.w, hu, hv, lu, lv; int rank = -1;\n"
    "  int hit = bvh_hit_in(u_nodes, u_tris, o, d, 1.0, best, hu, hv, false, false, false, 0, rank); bool level = false;\n"
    "  if (u_level.x > 0.5) { int h = bvh_hit_in(u_level_nodes,u_level_tris,o,d,1.0,best,lu,lv,false,false,u_level.y>0.5,int(u_level.w>0.5),rank);\n"
    "    if (h >= 0) { hit = h; hu = lu; hv = lv; level = true; } }\n"
    "  if (hit < 0) { frag = vec4(0.0, 0.0, 0.0, u_sky.w); return; }\n"
    "  vec4 v0 = tri(level, hit*5), v1 = tri(level, hit*5 + 1), v2 = tri(level, hit*5 + 2), m = tri(level, hit*5 + 3);\n"
    "  float clut = level && u_level.w > 0.5 ? frame_surface(hit).x : 0.0; if (clut > 0.0) m.x = clut-1.0;\n"
    "  vec4 c = tri(level, hit*5 + 4);\n"
    "  vec3 n = cross(v1.xyz - v0.xyz, v2.xyz - v0.xyz);\n"
    "  /* A face the frame drew was seen from its front. */\n"
    "  if ((level && clut <= 0.0) || (int(m.z)&8)!=0) n *= u_camera.w; else if (dot(n, u_camera.xyz - v0.xyz) < 0.0) n = -n;\n"
    "  if (dot(n, d) > 0.0) { frag = vec4(0.0, 0.0, 0.0, -0.2*best); return; }\n"
    "  n = normalize(n);\n"
    "  float w0 = 1.0 - hu - hv; vec3 albedo = rgb8(c.x)*w0 + rgb8(c.y)*hu + rgb8(c.z)*hv;\n"
    "  if ((int(m.z) & 1) != 0) albedo = col5(texel(uv8(v0.w)*w0 + uv8(v1.w)*hu + uv8(v2.w)*hv, int(m.y), int(m.x)));\n"
    "  frag = vec4(pow(albedo, vec3(2.2))*lamps_at(o + d*best + n*8.0, n), best); }\n";

/* One texel of the irradiance or distance atlas: its direction's share of every ray of its probe, blended into what was. */
static const char *DDGI_UPDATE_FS =
    "#version 330\n" DDGI_GLSL_COMMON DDGI_GLSL_WORK
    "out vec4 frag;\n"
    "uniform sampler2D u_rays, u_fresh;\n"
    "uniform vec4 u_rot0, u_rot1, u_rot2;\n"
    "uniform vec4 u_mode;  /* texels a side inside the border, 1 for distances, how much of the old is kept, the farthest */\n"
    "uniform float u_half;\n"
    "ivec2 interior(ivec2 l, int n){\n"
    "  bool left = l.x < 0, right = l.x >= n, top = l.y < 0, bottom = l.y >= n;\n"
    "  if ((left || right) && (top || bottom)) return ivec2(left ? n - 1 : 0, top ? n - 1 : 0);\n"
    "  if (top || bottom) return ivec2(n - 1 - l.x, top ? 0 : n - 1);\n"
    "  if (left || right) return ivec2(left ? 0 : n - 1, n - 1 - l.y);\n"
    "  return l; }\n"
    "void main(){\n"
    "  int n = int(u_mode.x), tile = n + 2;\n"
    "  ivec2 px = ivec2(gl_FragCoord.xy), cellxy = px / tile;\n"
    "  int probe = cellxy.x % NX + NX*(cellxy.x / NX + NZ*cellxy.y);\n"
    "  bool fresh = texelFetch(u_fresh, ivec2(probe % 64, probe / 64), 0).r > 0.5;\n"
    "  if (probe % 2 != int(u_half)) { if (!fresh) discard; frag = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
    "  int row = work_row(probe);\n"
    "  if (row < 0) { if (!fresh && (u_mode.y > 0.5 || (work_at(probe)&0x80000000U)==0U)) discard;\n"
    "    frag = vec4(0.0, 0.0, 0.0, fresh ? 1.0 : 1.0-u_mode.z); return; }\n"
    "  vec3 dir = oct_decode((vec2(interior(px - cellxy*tile - 1, n)) + 0.5)/float(n)*2.0 - 1.0);\n"
    "  dir = dir*mat3(u_rot0.xyz, u_rot1.xyz, u_rot2.xyz);\n"
    "  vec4 sum = vec4(0.0);\n"
    "  for (int r = 0; r < RAYS; ++r) {\n"
    "    vec4 ray = texelFetch(u_rays, ivec2(r, row), 0);\n"
    "    float w = dot(dir, fib(r)); if (w <= 0.0) continue;\n"
    "    if (ray.a < -1e8) { if (u_mode.y < 0.5) sum.w += w; continue; }  /* out of reach: no light, the distances kept */\n"
    "    if (u_mode.y > 0.5) { w = pow(w, 30.0); float dist = min(abs(ray.a), u_mode.w); sum += vec4(dist*w, dist*dist*w, 0.0, w); }\n"
    "    else if (ray.a >= 0.0 && ray.a <= u_mode.w) sum += vec4(ray.rgb*w, w); }\n"
    "  if (sum.w <= 1e-5) { frag = vec4(0.0, 0.0, 0.0, fresh ? 1.0 : 0.0); return; }\n"
    "  frag = vec4(u_mode.y > 0.5 ? vec3(sum.xy/sum.w, 0.0) : sum.rgb/sum.w, fresh ? 1.0 : 1.0 - u_mode.z); }\n";

/* One texel a probe: 0 where more than a quarter of its rays met the back of a face, it stands inside or behind a wall. */
static const char *DDGI_CLASSIFY_FS =
    "#version 330\n" DDGI_GLSL_COMMON DDGI_GLSL_WORK
    "out vec4 frag;\n"
    "uniform sampler2D u_rays, u_fresh;\n"
    "uniform float u_half;\n"
    "void main(){\n"
    "  ivec2 px = ivec2(gl_FragCoord.xy); int probe = px.x + 64*px.y;\n"
    "  if (probe >= NX*NY*NZ) { frag = vec4(0.0); return; }\n"
    "  bool fresh = texelFetch(u_fresh, px, 0).r > 0.5;\n"
    "  vec4 untraced = fresh ? vec4(1.0) : vec4(0.0);\n"
    "  if (probe % 2 != int(u_half)) { frag = untraced; return; }\n"
    "  int row = work_row(probe); if (row < 0) { frag = untraced; return; }\n"
    "  float back = 0.0, skipped = 0.0;\n"
    "  for (int r = 0; r < RAYS; ++r) { float a = texelFetch(u_rays, ivec2(r, row), 0).a;\n"
    "    if (a < -1e8) skipped += 1.0; else if (a < 0.0) back += 1.0; }\n"
    "  frag = skipped >= float(RAYS) ? untraced : vec4(vec3(back > 0.25*float(RAYS) ? 0.0 : 1.0), 1.0); }\n";

/* Move only the tile versions a recycled bank lacks, with exact texels and no filter. */
static const char *DDGI_COPY_VS =
    "#version 330\n"
    "uniform usampler2D u_tiles; uniform vec4 u_copy;\n"
    "void main(){\n"
    "  int entry = gl_VertexID/6, field = int(u_copy.w), tile = int(u_copy.z);\n"
    "  int p = int(texelFetch(u_tiles,ivec2(entry%64,entry/64+64*field),0).r);\n"
    "  int columns = tile == 1 ? 64 : " DDGI_STR(DDGI_NX) "*" DDGI_STR(DDGI_NZ) ";\n"
    "  const vec2 corners[6] = vec2[6](vec2(0,0),vec2(1,0),vec2(0,1),vec2(0,1),vec2(1,0),vec2(1,1));\n"
    "  vec2 at = (vec2(p%columns,p/columns)+corners[gl_VertexID%6])*u_copy.z;\n"
    "  gl_Position = vec4(2.0*at/u_copy.xy-1.0,0.0,1.0); }\n";
static const char *DDGI_COPY_FS =
    "#version 330\n"
    "uniform sampler2D u_source; out vec4 frag;\n"
    "void main(){ frag = texelFetch(u_source,ivec2(gl_FragCoord.xy),0); }\n";

/* What both the measure and the mix need: a screen pixel's world place, normal and the probes' light there. */
#define DDGI_GLSL_APPLY                                                                                                               \
    PSX_CAMERA_RAY_GLSL                                                                                                         \
    "uniform vec4 u_view_lens;\n"                                                                                                    \
    "uniform sampler2D u_tex, u_depth, u_irr, u_dist, u_state;\n"                                                                   \
    "uniform vec4 u_ddgi;    /* strength, 1 for the light alone, spacing, the farthest */\n"                                         \
    "uniform vec4 u_proj;    /* focal x, focal y, centre x, centre y, in texels of the depth */\n"                                   \
    "uniform vec4 u_texel;   /* one texel in uv, one native pixel in texels */\n"                                                    \
    "uniform vec4 u_back0, u_back1, u_back2, u_offset, u_origin, u_fade;  /* u_back: inverse turn, w the shift */\n"                \
    "ivec2 depth_pixel(vec2 uv){\n" \
    "  ivec2 size = textureSize(u_depth, 0);\n" \
    "  return clamp(ivec2(uv*vec2(size)), ivec2(0), size-1); }\n" \
    "float cam(vec2 uv){ float z = texelFetch(u_depth, depth_pixel(uv), 0).r; return (z < 0.00002 || z > 0.99998) ? 0.0 : 16.0/(1.0 - z); }\n" \
    "bool flat_excluded(float mark){ return (mark > 0.4 && mark < 0.6) || (mark > 0.7 && mark < 0.8) || abs(mark - 0.95) < 0.02; }\n" \
    "float surface_mark(vec2 uv){\n"                                                                                                    \
    "  return texelFetch(u_tex, clamp(ivec2(uv*vec2(textureSize(u_tex, 0))), ivec2(0), textureSize(u_tex, 0) - 1), 0).a; }\n"   \
    "float flat_surf(vec2 uv){ return flat_excluded(surface_mark(uv)) ? 0.0 : cam(uv); }\n"          \
    "bool flat_picture(float mark){ return abs(mark - 0.75) < 0.02 || abs(mark - 0.95) < 0.02; }\n"                                  \
    "vec3 at(vec2 uv, float d){ vec2 p=uv/u_texel.xy-u_proj.zw; return u_view_lens.w>0.5 ? camera_ray(p,u_proj.xy,u_view_lens.xyz)*d : vec3(p/u_proj.xy*d,d); }\n" \
    "vec3 edge(vec2 uv, vec2 step, vec3 p, float d){\n"                                                                              \
    "  float a = flat_surf(uv - step), b = flat_surf(uv + step);\n"                                                                  \
    "  if (a == 0.0 && b == 0.0) return vec3(0.0);\n"                                                                                \
    "  return (b == 0.0 || (a != 0.0 && abs(a - d) < abs(b - d))) ? p - at(uv - step, a) : at(uv + step, b) - p; }\n"               \
    "/* The depth samples belong to texel centres, even when the lamp pass runs on a different grid. */\n" \
    "vec3 surface_normal(vec2 uv, float d){\n" \
    "  uv = (vec2(depth_pixel(uv)) + 0.5)/vec2(textureSize(u_depth, 0));\n" \
    "  vec3 p = at(uv, d);\n" \
    "  vec3 n = cross(edge(uv, vec2(0.0, u_texel.w*u_texel.y), p, d), edge(uv, vec2(u_texel.w*u_texel.x, 0.0), p, d));\n" \
    "  if (dot(n, n) <= 1e-12) return vec3(0.0);\n" \
    "  return normalize(dot(n, p) > 0.0 ? -n : n); }\n" \
    "ivec2 state_texel(ivec3 cell){ ivec3 s = slot_of(cell); int p = s.x + NX*(s.z + NZ*s.y); return ivec2(p % 64, p / 64); }\n"    \
    "vec3 back_turn(vec3 c){ return u_back0.xyz*c.x + u_back1.xyz*c.y + u_back2.xyz*c.z; }\n"                                        \
    "vec3 probe_light(vec3 p, vec3 n, vec3 eye){\n"                                                                                  \
    "  float spacing = u_ddgi.z; vec2 irr_size = vec2(textureSize(u_irr, 0)), dist_size = vec2(textureSize(u_dist, 0));\n"          \
    "  vec3 biased = p + (n*0.8 + eye*0.2)*(0.1*spacing);\n"                                                                       \
    "  vec3 g = biased/spacing; ivec3 base = ivec3(floor(g)); vec3 f = g - vec3(base);\n"                                            \
    "  ivec3 lo = ivec3(u_origin.xyz), hi = lo + ivec3(NX, NY, NZ) - 1;\n"                                                           \
    "  vec3 sum = vec3(0.0); float ws = 0.0;\n"                                                                                      \
    "  for (int i = 0; i < 8; ++i) {\n"                                                                                              \
    "    ivec3 off = ivec3(i & 1, (i >> 1) & 1, (i >> 2) & 1), c = clamp(base + off, lo, hi);\n"                                     \
    "    if (texelFetch(u_state, state_texel(c), 0).r < 0.5) continue;\n"                                                            \
    "    vec3 probe = vec3(c)*spacing, to_probe = probe - p; float len = length(to_probe);\n"                                        \
    "    vec3 dir = len > 0.001 ? to_probe/len : n;\n"                                                                               \
    "    float facing = dot(dir, n); if (facing <= -0.015) continue;\n" \
    "    float w = (facing + 1.0)*0.5; w = w*w + 0.2;\n"                                                                        \
    "    vec3 back = biased - probe; float dist = length(back);\n"                                                                   \
    "    vec2 m = texture(u_dist, tile_uv(c, dist > 0.001 ? back/dist : n, DIST, dist_size)).rg;\n"                                 \
    "    float cheb = 1.0;\n"                                                                                                        \
    "    if (dist > m.x) { float var = max(m.y - m.x*m.x,0.0), dd = dist - m.x; cheb = var/max(var + dd*dd,1e-8); cheb = cheb*cheb*cheb; }\n"    \
    "    w *= cheb*smoothstep(-0.015,0.08,facing);\n" \
    "    if (w < 0.2) w *= w*w*25.0;\n"                                                                                              \
    "    vec3 w3 = mix(1.0 - f, f, vec3(off)); w *= w3.x*w3.y*w3.z;\n"                                                               \
    "    if (w <= 1e-7) continue; vec3 e = texture(u_irr, tile_uv(c, n, IRR, irr_size)).rgb;\n"                                                               \
    "    sum += e*w; ws += w; }\n"                                                                                                   \
    "  return ws > 1e-5 ? sum/max(ws,0.06) : vec3(-1.0); }\n" \
    "/* world_only leaves out sprites and blended pixels, which have no surface of their own. */\n"                                  \
    "bool pixel_light(vec2 uv, bool world_only, out vec3 e){\n"                                                                      \
    "  e = vec3(0.0);\n"                                                                                                             \
    "  float d = world_only ? flat_surf(uv) : cam(uv);\n"                                                                            \
    "  if (d <= 0.0) return false;\n"                                                                                                \
    "  vec3 pc = at(uv, d);\n"                                                                                                       \
    "  vec3 nc = surface_normal(uv, d);\n" \
    "  if (dot(nc, nc) == 0.0) return false;\n" \
    "  vec3 v = back_turn(pc - vec3(u_back0.w, u_back1.w, u_back2.w));\n"                                                            \
    "  e = probe_light(v + u_offset.xyz, normalize(back_turn(nc)), normalize(back_turn(-pc)));\n"                                    \
    "  return e.x >= 0.0; }\n"

#define DDGI_GLOW_FROM_MARK \
    "vec2 glow_from_mark(float mark){\n" \
    "  float encoded = round(mark*255.0) - " SHADE_ADD_FIRST ";\n" \
    "  return encoded >= 0.0 && encoded <= " SHADE_ADD_RANGE " ? vec2(encoded/" SHADE_ADD_RANGE ", 1.0) : vec2(0.0); }\n" \
    "vec4 sample_light(vec4 sample_color, bool sunlight){\n" \
    "  vec2 emission = glow_from_mark(sample_color.a);\n" \
    "  if (emission.y == 0.0) return vec4(sunlight ? pow(max(sample_color.rgb, vec3(0.0)), vec3(2.2)) : vec3(0.0), -1.0);\n" \
    "  /* Clipping has discarded the earlier additive layers. Keep their saturated highlight in the emission. */\n" \
    "  float white = min(sample_color.r, min(sample_color.g, sample_color.b));\n" \
    "  return vec4(vec3(0.0), white >= 0.999999 ? 1.0 : emission.x); }\n"
#define DDGI_GLOW_SAMPLES \
    "uniform sampler2DMS u_glow_ms;\n" \
    "uniform int u_glow_source;\n" \
    "vec4 sample_glow(ivec2 pixel, bool sunlight){\n" \
    "  vec4 total = vec4(0.0);\n" \
    "  bool additive = false;\n" \
    "  for (int i = 0; i < u_glow_source; ++i) {\n" \
    "    vec4 sample_light_value = sample_light(texelFetch(u_glow_ms, pixel, i), sunlight);\n" \
    "    total += vec4(sample_light_value.rgb, max(sample_light_value.a, 0.0));\n" \
    "    additive = additive || sample_light_value.a >= 0.0; }\n" \
    "  return additive ? total/float(u_glow_source) : vec4(0.0, 0.0, 0.0, -1.0); }\n"

typedef struct {
    GLuint texture;
    int source;
} DdgiGlow;

enum { DDGI_GLOW_PACKED, DDGI_GLOW_UNAVAILABLE = -1, DDGI_GLOW_SNAPSHOT = -2 };

static DdgiGlow ddgi_multisample_glow(GLuint texture, int samples) {
    return (DdgiGlow){texture, texture ? samples : DDGI_GLOW_UNAVAILABLE};
}

#define DDGI_GLSL_RECEIVER \
    "uniform sampler2D u_cast;\n" \
    "uniform usampler2D u_mask;\n" \
    "/* Caster i's mask at f over its box, bilinear between its cells. */\n" \
    "float mask_at(ivec3 m, vec2 f){\n" \
    "  int stride = (m.y+31)/32;\n" \
    "  vec2 g = f*vec2(m.yz) - 0.5; ivec2 c = ivec2(floor(g)); vec2 w = g - vec2(c); float v = 0.0;\n" \
    "  for (int dy = 0; dy < 2; ++dy) {\n" \
    "    int row = c.y + dy; if (row < 0 || row >= m.z) continue;\n" \
    "    float wy = dy == 0 ? 1.0 - w.y : w.y; int last_word=-1; uint bits=0u;\n" \
    "    for (int dx = 0; dx < 2; ++dx) {\n" \
    "      int col = c.x + dx;\n" \
    "      if (col < 0 || col >= m.y) continue; int at = m.x + row*stride + col/32;\n" \
    "      if(at!=last_word){ bits=texelFetch(u_mask,ivec2(at%1024,at/1024),0).r; last_word=at; }\n" \
    "      if (((bits >> uint(col&31)) & 1u) != 0u) v += wy*(dx == 0 ? 1.0 - w.x : w.x); } }\n" \
    "  return v; }\n" \
    "/* An additive fragment retains the receiver's depth but replaces its sprite mark. */\n" \
    "bool card_receiver(vec3 p, float depth, float tolerance, int i){\n" \
    "  float z = texelFetch(u_cast,ivec2(1,i),0).w; if (z <= 0.0 || abs(depth-z)>tolerance) return false;\n" \
    "  i += " DDGI_STR(GPU_DDGI_CASTERS) ";\n" \
    "  vec4 a = texelFetch(u_cast,ivec2(0,i),0), b = texelFetch(u_cast,ivec2(1,i),0);\n" \
    "  vec4 mask = texelFetch(u_cast,ivec2(2,i),0);\n" \
    "  vec3 rel = p - vec3(a.w,b.w,mask.w);\n" \
    "  vec2 f = 0.5 + vec2(dot(rel,a.xyz),dot(rel,b.xyz));\n" \
    "  return all(greaterThanEqual(f, vec2(0.0))) && all(lessThanEqual(f, vec2(1.0))) && mask_at(ivec3(mask.xyz), f) > 0.35; }\n" \
    "bool mesh_receiver(vec3 eye, vec3 point, float near_span, float far_span, out vec3 albedo){\n" \
    "  vec3 ray = point - eye;\n" \
    "  float ray_length = length(ray);\n" \
    "  if (ray_length <= 1e-3) return false;\n" \
    "  float best = ray_length + far_span, tmin = max(ray_length-near_span, 1.0), hu, hv; ray /= ray_length;\n" \
    "  int rank = -1; int hit = bvh_hit_in(u_nodes,u_tris,eye,ray,tmin,best,hu,hv,true,false,false,0,rank);\n" \
    "  if (u_level.w > 1.5) { float lu, lv; int h = bvh_hit_in(u_level_nodes,u_level_tris,eye,ray,tmin,best,lu,lv,true,false,true,2,rank);\n" \
    "    if (h >= 0) { vec4 m = fetch(u_level_tris, h*5+3);\n" \
    "      vec2 uv = uv8(fetch(u_level_tris,h*5).w)*(1.0-lu-lv)+uv8(fetch(u_level_tris,h*5+1).w)*lu+uv8(fetch(u_level_tris,h*5+2).w)*lv;\n" \
    "      albedo = col5(texel(uv, int(m.y), int(frame_surface(h).x)-1)); return true; } }\n" \
    "  if (hit < 0) return false;\n" \
    "  vec4 v0 = fetch(u_tris, hit*5), v1 = fetch(u_tris, hit*5 + 1), v2 = fetch(u_tris, hit*5 + 2);\n" \
    "  vec4 m = fetch(u_tris, hit*5 + 3), col = fetch(u_tris, hit*5 + 4);\n" \
    "  float w0 = 1.0 - hu - hv;\n" \
    "  albedo = (int(m.z) & 1) != 0 ? col5(texel(uv8(v0.w)*w0 + uv8(v1.w)*hu + uv8(v2.w)*hv, int(m.y), int(m.x)))\n" \
    "                               : rgb8(col.x)*w0 + rgb8(col.y)*hu + rgb8(col.z)*hv;\n" \
    "  return true; }\n"

/* A 3x3 neighbourhood with identical light needs no full-resolution bilateral reconstruction. */
static const char *DDGI_FLAT_FS =
    "#version 330\n"
    "uniform sampler2D u_lamps, u_air; uniform int u_has_air;\n"
    "#ifdef PSX_DDGI_AO_TILES\n"
    "out vec2 masks;\n#define frag masks.r\n"
    "#else\nout float frag;\n#endif\n"
    "void main(){ ivec2 at=ivec2(gl_FragCoord.xy), most=textureSize(u_lamps,0)-1;\n"
    "  vec4 light=texelFetch(u_lamps,at,0), air=u_has_air!=0 ? texelFetch(u_air,at,0) : vec4(0.0);\n"
    "  frag=0.0; for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x){\n"
    "    if(x==0 && y==0) continue; ivec2 q=clamp(at+ivec2(x,y),ivec2(0),most);\n"
    "    if(any(notEqual(light,texelFetch(u_lamps,q,0))) || (u_has_air!=0 && any(notEqual(air,texelFetch(u_air,q,0))))) return; }\n"
    "  bool neutral=all(equal(light,vec4(0.,0.,0.,1.))) && all(equal(air,vec4(0.)));\n"
    "  frag=neutral?1.0:0.75; }\n";

/* The same draw can classify 4x4 blocks of AO centres in its second channel. */
static const char *DDGI_FLAT_AO_END =
    "#undef main\n"
    "uniform sampler2D u_ao_shade;\n"
    "uniform int u_has_ao;\n"
    "float ao_tile(ivec2 origin){\n"
    "  ivec2 size=textureSize(u_ao_shade,0);\n"
    "  if(any(greaterThanEqual(origin,size)))return 0.0;\n"
    "  vec2 texel=1.0/vec2(size);\n"
    "  /* Every 5x5 footprint contains the middle 2x2. Their union spans offsets -2 through 5. */\n"
    "  if(any(lessThan(textureGather(u_ao_shade,vec2(origin+2)*texel),vec4(1.0))))return 0.5;\n"
    "  for(int y=-1;y<=5;y+=2) for(int x=-1;x<=5;x+=2)\n"
    "    if(any(lessThan(textureGather(u_ao_shade,vec2(origin+ivec2(x,y))*texel),vec4(1.0))))return 0.0;\n"
    "  return 1.0;\n"
    "}\n"
    "void main(){lamp_mask();masks.g=u_has_ao!=0 ? ao_tile(ivec2(gl_FragCoord.xy)*4) : 0.0;}\n";

/* The shading's mix with the lamps': SSAO_MIX_FS, then the casters' shadow and the added light from the lamp pass. */
static const char *DDGI_MIX_FS =
    "#version 330\n" SSAO_GATHER_GLSL DDGI_GLSL_COMMON DDGI_GLSL_APPLY
    "in vec2 v_uv; out vec4 frag;\n"
    "uniform sampler2D u_shade, u_lamps, u_lamp_geo, u_lamp_air;\n"
    "uniform sampler2D u_flat_mask; uniform int u_flat_valid;\n"
    "uniform vec4 u_ao_grid, u_span, u_uv_rect; /* AO grid ratios and native-pixel UV step */\n"
    SSAO_SCALE_MIX_GLSL
    "uniform vec4 u_sky_light, u_sky_fill;\n"
    "uniform vec4 u_lit;  /* lamps, lamps alone, air alone, extra buffer (1 air, 2 sky weights) */\n"
    "uniform vec4 u_fog;  /* the game's fog as in the lamp pass */\n"
    PRESENT_UI_SAMPLE
    DDGI_GLOW_FROM_MARK DDGI_GLOW_SAMPLES
    "uniform sampler2D u_glow_snapshot;\n"
    "vec4 scene_glow(vec2 uv, vec4 scene, bool sunlight){\n"
    "  if (u_glow_source == 0) return sample_light(scene, false);\n"
    "  if (u_glow_source == -1) return vec4(0.0);\n"
    "  if (u_glow_source == -2) return texture(u_glow_snapshot, uv);\n"
    "  ivec2 size = textureSize(u_glow_ms);\n"
    "  return sample_glow(clamp(ivec2(uv*vec2(size)), ivec2(0), size-1), sunlight); }\n"
    "float fog_at(vec2 uv, float d){\n"
    "  if (u_fog.w < 0.5 || d <= 0.0) return 0.0;\n"
    "  float side = abs(2.0*(uv.x - u_uv_rect.x)/(u_uv_rect.z - u_uv_rect.x) - 1.0);\n"
    "  return clamp((d*(1.0 + u_fog.z*side) - u_fog.x)/u_fog.y, 0.0, 1.0); }\n"
    "vec3 soft(vec3 r){ return mix(r, 1.0 + (r - 1.0)/(1.0 + 0.5*(r - 1.0)), step(1.0, r)); }\n"
    "bool neutral_lamp(ivec2 q){\n"
    "  return all(equal(texelFetch(u_lamps,q,0),vec4(0.0,0.0,0.0,1.0))) &&\n"
    "         (u_lit.w <= 0.5 || all(equal(texelFetch(u_lamp_air,q,0),vec4(0.0)))); }\n"
    "/* The small lamp texture at uv: nine texels round it weighed by distance, depth and how alike their surface faces, so a\n"
    "   wall's light stays off the floor at its foot, where the depths agree and a depth test alone drew the texels' steps. */\n"
    "vec4 lamp_at(vec2 uv, float d, out vec4 sky_air){\n"
    "  vec2 size = vec2(textureSize(u_lamps, 0)), span = u_uv_rect.zw - u_uv_rect.xy;\n"
    "  vec2 place = (uv - u_uv_rect.xy)/span*size - 0.5; ivec2 base = ivec2(floor(place + 0.5));\n"
    "  ivec2 most = ivec2(size)-1;\n"
    "  ivec2 centre=clamp(base,ivec2(0),most);\n"
    "  float flatness=u_flat_valid!=0 ? texelFetch(u_flat_mask,centre,0).r : 0.0;\n"
    "  if(flatness>0.9){sky_air=vec4(0.0);return vec4(0.0,0.0,0.0,1.0);}\n"
    "  if(flatness>0.5){\n"
    "    sky_air=u_lit.w>0.5 ? texelFetch(u_lamp_air,centre,0) : vec4(0.0); return texelFetch(u_lamps,centre,0); }\n"
    "  if (u_flat_valid==0 && neutral_lamp(centre)) {\n"
    "    bool clear = true;\n"
    "    for (int y=-1; y<=1 && clear; ++y) for (int x=-1; x<=1; ++x) {\n"
    "      if ((x!=0 || y!=0) && !neutral_lamp(clamp(base+ivec2(x,y),ivec2(0),most))) { clear=false; break; } }\n"
    "    if (clear) { sky_air=vec4(0.0); return vec4(0.0,0.0,0.0,1.0); } }\n"
    "  float fd = flat_excluded(surface_mark(uv)) ? 0.0 : d;\n"
    "  vec3 n = fd > 0.0 ? surface_normal(uv, fd) : vec3(0.0);\n"
    "  vec4 sum = vec4(0.0); float ws = 0.0, coverage = 0.0; sky_air = vec4(0.0);\n"
    "  for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {\n"
    "    ivec2 q = clamp(base + ivec2(x, y), ivec2(0), ivec2(size) - 1);\n"
    "    vec4 g = texelFetch(u_lamp_geo, q, 0);\n"
    "    vec2 off = vec2(q) - place; float w = exp(-1.5*dot(off, off)) + 1e-6;\n"
    "    if (d > 0.0 && g.w > 0.0) {\n"
    "      if ((fd > 0.0) != (dot(g.xyz,g.xyz) > 0.5)) w *= 1e-3;\n"
    "      w *= exp(-abs(g.w - d)/(0.02*d + 2.0));\n"
    "      if (dot(n, n) > 0.5 && dot(g.xyz, g.xyz) > 0.5) w *= pow(max(dot(n, g.xyz), 0.0), 8.0) + 1e-4; }\n"
    "    else if ((d > 0.0) != (g.w > 0.0)) w *= 1e-3;\n"
    "    sum += texelFetch(u_lamps, q, 0)*w;\n"
    "    if (u_lit.w > 0.5) {\n"
    "      vec4 extra=texelFetch(u_lamp_air,q,0); sky_air+=extra*w;\n"
    "      if (u_lit.w>1.5) coverage+=step(0.0001,extra.r+extra.b); }\n"
    "    ws += w; }\n"
    "  if (ws < 1e-6) { sky_air = vec4(0.0); return vec4(0.0,0.0,0.0,1.0); }\n"
    "  sky_air /= ws;\n"
    "  /* Diffuse sky covers an area. A narrow shaft of direct light can pass through a slit. */\n"
    "  if (u_lit.w>1.5) sky_air.rgb*=smoothstep(3.0,6.0,coverage);\n"
    "  return sum/ws; }\n"
    "/* The fog's share of a pixel cannot be taken out of it (the game's vertex light scales the fog colour too, and a\n"
    "   * subtraction flattened half-fogged walls), so the lamps' factor and light fade out with the fog instead. */\n"
    "vec3 lamped(vec4 scene, vec3 gain, vec4 lamp, float f, vec4 sky_air){\n"
    "  vec3 c = scene.rgb;\n"
    "  vec3 a = vec3(mix(1.0, lamp.a >= 0.2 ? min(lamp.a, 2.0) : (lamp.a < 0.2 ? 0.2 : 1.0), 1.0 - f));\n"
    "  if (u_lit.w>1.5) {\n"
    "    vec3 weights=sky_air.rgb*(1.0-f);\n"
    "    a=a*(1.0-weights.b)+u_sky_fill.rgb*weights.r;\n"
    "    sky_air.rgb=weights.g*mix(u_sky_fill.rgb,u_sky_light.rgb,0.45)*0.45; }\n"
    "  vec3 added = lamp.rgb*(1.0 - f) + sky_air.rgb;\n"
    "  float sky_gain = sky_air.a*u_sky_light.w*(1.0 - f);\n"
    "  /* Shade the receiver without the known neutral share of the flash. Put that light back once. */\n"
    "  vec3 glow = vec3(0.0);\n"
    "  if (any(notEqual(a,vec3(1.0))) || any(notEqual(gain, vec3(1.0))) || any(notEqual(added, vec3(0.0))) || sky_gain > 0.0) {\n"
    "    vec4 light = scene_glow(v_uv, scene, sky_gain > 0.0);\n"
    "    if (light.a >= 0.0) {\n"
    "      glow = min(max(c, vec3(0.0)), vec3(light.a));\n"
    "      added += u_sky_light.rgb*sky_gain*light.rgb;\n"
    "    } else if (sky_gain > 0.0) added += u_sky_light.rgb*sky_gain*pow(max(c, vec3(0.0)), vec3(2.2)); }\n"
    "  vec3 shaded = max(c - glow, vec3(0.0))*max(gain, vec3(0.0));\n"
    "  return pow(max(pow(shaded, vec3(2.2))*a + added, vec3(0.0)), vec3(1.0/2.2)) + glow; }\n"
    "void main(){\n"
    "  bool over; vec4 seen = present_sample(u_tex, v_uv, over);\n"
    "  bool reduced = u_span.z >= 0.5 && (u_ao_grid.x < 1.0 || u_ao_grid.y < 1.0);\n"
    "  vec4 here = vec4(1.0); ivec2 at_shade = ivec2(0), most = ivec2(0);\n"
    "  if (u_span.z >= 0.5 && !reduced) {\n"
    "  at_shade = ivec2(abs(gl_FragCoord.xy - u_span.xy) / max(u_span.w, 1.0)); most = textureSize(u_shade, 0) - 1;\n"
    "  here = texelFetch(u_shade, clamp(at_shade, ivec2(0), most), 0);\n"
    "  if (u_span.z > 4.5) { frag = vec4(here.g == 0.0 ? vec3(0.0, 0.0, 0.25) : vec3(here.r), 1.0); return; }\n"
    "  if (u_span.z > 2.5) { frag = vec4(here.g == 0.0 ? vec3(0.0, 0.0, 0.25) : here.rgb, 1.0); return; }\n"
    "  }\n"
    "  /* A flat picture over the world (the weapon in hand, the HUD) is no surface of it: it keeps its colours. */\n"
    "  vec4 sky_air = vec4(0.0);\n"
    "  float d = u_lit.x > 0.5 ? cam(v_uv) : 0.0;\n"
    "  float f = fog_at(v_uv, d);\n"
    "  bool need_lamp = f < 1.0 || (u_lit.w > 0.5 && u_lit.w <= 1.5) || u_lit.y > 0.5 || u_lit.z > 0.5;\n"
    "  vec4 lamp = u_lit.x > 0.5 && !over && need_lamp ? lamp_at(v_uv, d, sky_air) : vec4(0.0, 0.0, 0.0, 1.0);\n"
    "  if (u_lit.z > 0.5) { frag = vec4(pow(max(sky_air.rgb, vec3(0.0)), vec3(1.0/2.2)), 1.0); return; }\n"
    "  if (u_lit.y > 0.5) { frag = vec4(vec3(lamp.a*0.5) + pow(max(lamp.rgb + sky_air.rgb, vec3(0.0)), vec3(1.0/2.2)), 1.0); return; }\n"
    "  if (over && u_span.z < 1.5) { frag = seen; return; }\n"
    "  if (u_span.z < 0.5 || (!reduced && here.g == 0.0)) {\n"
    "    frag = vec4(u_span.z > 1.5 || u_ddgi.y > 0.5 ? vec3(0.0, 0.0, 0.25) : lamped(seen, vec3(1.0), lamp, f, sky_air), seen.a);\n"
    "    return; }\n"
    "  if (reduced) { float lit = ao_scaled(abs(gl_FragCoord.xy-u_span.xy)/max(u_span.w, 1.0), v_uv);\n"
    "    frag = vec4(lamped(seen, vec3(lit), lamp, f, sky_air), seen.a); return; }\n"
    "  float lit = 0.0, count = 0.0;\n"
    "  for (int y = -2; y < 2; ++y) for (int x = -2; x < 2; ++x) {\n"
    "    vec4 near = texelFetch(u_shade, clamp(at_shade + ivec2(x, y), ivec2(0), most), 0);\n"
    "    if (near.g == 0.0 || abs(near.g - here.g) > 2.5/255.0) continue;\n"
    "    lit += near.r; count += 1.0; }\n"
    "  lit = count > 0.0 ? lit/count : here.r;\n"
    "  frag = vec4(u_span.z > 1.5 ? vec3(lit) : lamped(seen, vec3(lit), lamp, f, sky_air), seen.a); }\n";

/* Half size: the casters' shadow from the level's lights and under themselves (a), the dynamic lights' light times the
 * surface's own colour (rgb, linear). A caster is an ellipsoid for the shade under it and its own picture, turned to face the
 * light, for the shadow it throws; a light's share of a pixel is its estimate over all of them. */
static const char *DDGI_LAMP_FS =
    "#version 330\n"
    "#if __VERSION__ < 400 && defined(GL_ARB_gpu_shader5)\n#extension GL_ARB_gpu_shader5 : enable\n#endif\n"
    DDGI_GLSL_COMMON DDGI_GLSL_APPLY DDGI_GLSL_BVH DDGI_GLSL_FITTED DDGI_GLSL_RECEIVER DDGI_GLOW_FROM_MARK
    DDGI_FLASH_MIX
    "#ifdef PSX_DDGI_CELL_WEIGHTS\n"
    "float cell_weight(int base, vec3 point, vec3 normal){\n"
    "  vec4 a=fitted_at(base), b=fitted_at(base+1); vec3 l=a.xyz-point;\n"
    "  float d2=dot(l,l), dist=sqrt(d2), reach=float(" DDGI_STR(DDGI_FIT_REACH) ");\n"
    "  l/=max(dist,1e-3); float cosine=dot(normal,l);\n"
    "  if (d2>=reach*reach || cosine<=0.0) return 0.0;\n" DDGI_GLSL_FITTED_RESPONSE
    "#endif\n"
    "#define CASTERS " DDGI_STR(GPU_DDGI_CASTERS) "\n#define LAMPS " DDGI_STR(GPU_DDGI_RENDER_LAMPS) "\n"
    "layout(location = 0) out vec4 frag;\n"
    "layout(location = 1) out vec4 geo;  /* camera normal (0 for a sprite) and its depth */\n"
    "layout(location = 2) out vec4 air;  /* the light the air before it scatters toward the eye, linear */\n"
    "#define AIR_W " DDGI_STR(DDGI_AIR_W) "\n#define AIR_H " DDGI_STR(DDGI_AIR_H) "\n#define AIR_D " DDGI_STR(DDGI_AIR_D) "\n"
    "uniform vec4 u_rect, u_size, u_eye;  /* target size, emitter grid offset and animation phase in u_size */\n"
    "uniform vec4 u_count;   /* casters, lamps, unused, the light every pixel has besides the lamps */\n"
    "uniform vec4 u_caster_grid;\n"
    "#if __VERSION__ >= 400 || defined(GL_ARB_gpu_shader5)\n"
    "int low_bit(uint b){ return findLSB(b); }\n"
    "#else\n"
    "int low_bit(uint b){ int i=0; if((b&65535u)==0u){b>>=16u;i+=16;} if((b&255u)==0u){b>>=8u;i+=8;}\n"
    "  if((b&15u)==0u){b>>=4u;i+=4;} if((b&3u)==0u){b>>=2u;i+=2;} if((b&1u)==0u)++i; return i; }\n"
    "#endif\n"
    "int next_caster(inout uvec2 bits){\n"
    "  if (bits.x!=0u) { int i=low_bit(bits.x); bits.x &= bits.x-1u; return i; }\n"
    "  int i=low_bit(bits.y); bits.y &= bits.y-1u; return i+32; }\n"
    "uniform vec4 u_shadow;  /* shadow strength, contact strength, the most a shadow takes, the dynamic lights' strength */\n"
    "uniform vec4 u_fog;     /* the game's fog: start and length in camera depth, the side term, 1 when known */\n"
    "/* A caster: centre and half width, half height. A lamp: place and size (a dynamic one's reach), linear colour and power,\n"
    " * normal and weight, negative for a dynamic one. */\n"
    "#define FAST_LAMPS " DDGI_STR(GPU_DDGI_FAST_LAMPS) "\n"
    "uniform vec4 u_caster[CASTERS*2], u_lamp[FAST_LAMPS*3];\n"
    "vec4 lamp_value(int i){ return i<FAST_LAMPS*3 ? u_lamp[i] : texelFetch(u_cast,ivec2(i%3,2*CASTERS+i/3-FAST_LAMPS),0); }\n"
    "/* A caster's picture: half sizes and left-to-right vector; centre and depth; base colour. Each mask row takes one word. */\n"
    "float cap_overlap(float ra, float rb, float d){\n"
    "  if (d >= ra + rb) return 0.0;\n"
    "  float whole = min(1.0, (1.0 - cos(min(ra, rb)))/max(1.0 - cos(ra), 1e-6)), inner = abs(ra - rb);\n"
    "  if (d <= inner) return whole;\n"
    "  return whole*smoothstep(0.0, 1.0, 1.0 - (d - inner)/max(ra + rb - inner, 1e-5)); }\n"
    "vec3 caster_scale(int i){ return vec3(1.0/u_caster[2*i].w, 1.0/u_caster[2*i + 1].x, 1.0/u_caster[2*i].w); }\n"
    "/* The share of a light of radius size at q that caster i hides from p, in the space where the caster is a unit sphere. */\n"
    "float hidden(vec3 p, vec3 q, float size, int i){\n"
    "  vec3 k = caster_scale(i), ps = (p - u_caster[2*i].xyz)*k, qs = (q - u_caster[2*i].xyz)*k;\n"
    "  float dc = length(ps); if (dc <= 1.0) return 1.0;\n"
    "  vec3 dir = qs - ps; float dq = length(dir); if (dq < 1e-4) return 0.0; dir /= dq;\n"
    "  float along = dot(-ps, dir); if (along <= 0.0 || along >= dq) return 0.0;\n"
    "  if (length(ps + along*dir) > 1.0 + dc*(0.02 + size*(k.x+k.y+k.z)/(3.0*dq))) return 0.0;\n"
    "  float rs = asin(1.0/dc), phi = acos(clamp(dot(dir, -ps/dc), -1.0, 1.0));\n"
    "  float rl = clamp(atan(size*(k.x + k.y + k.z)/3.0, dq), 0.02, 1.2);\n"
    "  return cap_overlap(rl, rs, phi); }\n"
    "/* The share of a far light of angular radius angle along dir that caster i hides from p. */\n"
    "float hidden_far(vec3 p, vec3 dir, float angle, int i){\n"
    "  vec3 k = caster_scale(i), ps = (p - u_caster[2*i].xyz)*k, ds = normalize(dir*k);\n"
    "  float dc = length(ps); if (dc <= 1.0) return 1.0;\n"
    "  if (dot(-ps, ds) <= 0.0) return 0.0;\n"
    "  return cap_overlap(angle, asin(1.0/dc), acos(clamp(dot(ds, -ps/dc), -1.0, 1.0))); }\n"
    "/* Ground contacts use the stable world footprint, independent of the billboard yaw. */\n"
    "float contact(vec3 p, vec3 n, int i){\n"
    "  vec3 k = caster_scale(i), ps = (p - u_caster[2*i].xyz)*k;\n"
    "  vec3 form = u_caster[2*i + 1].yzw;\n"
    "  bool weapon = form.z > 2.5, lying = form.z < 1.5 || weapon;\n"
    "  if (form.z > 0.0 && lying && n.y > -0.25) return 0.0;\n"
    "  if (weapon) {\n"
    "    vec2 short_axis = vec2(-form.y, form.x);\n"
    "    ps.xz = 0.88*ps.xz + 0.50*dot(ps.xz, short_axis)*short_axis; }\n"
    "  float d2 = dot(ps, ps); if (d2 >= 12.25) return 0.0;\n"
    "  float dc = sqrt(d2);\n"
    "  float shade = dc <= 1.0 ? 1.0 : max(0.0, dot(normalize(n/k), -ps/dc))/d2*(1.0 - smoothstep(2.0, 3.5, dc));\n"
    "  if (form.z <= 0.0) return shade;\n"
    "  if (lying) { if (shade < 0.005) return 0.0; }\n"
    "  else if (n.y > -0.65 || shade < 0.015) return shade;\n"
    "  vec3 origin = texelFetch(u_cast, ivec2(1, i), 0).xyz;\n"
    "  if (p.y <= origin.y) return 0.0;\n"
    "  vec2 half_size = texelFetch(u_cast, ivec2(0, i), 0).xy;\n"
    "  vec2 offset = p.xz - origin.xz, forward = form.xy, right = vec2(-forward.y, forward.x);\n"
    "  vec2 place = vec2(dot(offset, right), dot(offset, forward));\n"
    "  vec2 extent = vec2(half_size.x, max(half_size.y*(lying ? 1.0 : 0.68), half_size.x*(lying ? 0.3 : 0.46)));\n"
    "  if (weapon) extent = vec2(half_size.x, max(half_size.y,0.28*half_size.x));\n"
    "  vec2 f = 0.5 + 0.5*(lying ? place.yx : place)/extent;\n"
    "  if (any(lessThan(f, vec2(-0.2))) || any(greaterThan(f, vec2(1.2)))) return lying ? 0.0 : 0.23*shade;\n"
    "  vec4 info = texelFetch(u_cast,ivec2(2,i),0); if (info.w > 1.5) return shade;\n"
    "  ivec3 mask = ivec3(info.xyz);\n"
    "  float blur = clamp(0.045 + 0.05*abs(p.y - origin.y)/half_size.x, 0.045, 0.16);\n"
    "  vec2 tap = blur*vec2(0.82, 0.57);\n"
    "  vec2 cross_tap = vec2(-tap.y,tap.x);\n"
    "  float silhouette = 0.25*(mask_at(mask,f-tap)+mask_at(mask,f+tap)+mask_at(mask,f-cross_tap)+mask_at(mask,f+cross_tap));\n"
    "  if (weapon) return shade*mix(0.30,1.15,silhouette);\n"
    "  if (lying) return min(1.0, 1.25*shade*silhouette*smoothstep(0.005, 0.025, shade));\n"
    "  return min(1.0, shade*mix(0.23, 1.18, silhouette)); }\n"
    "/* What caster i's picture hides from p of a light toward l of angular radius spread, reach away: the picture stands at\n"
    " * the caster turned to face the light, four taps over the penumbra soften its edge. own: p is on a sprite, none of its own. */\n"
    "float picture_hides(vec3 p, vec3 l, float spread, float reach, int i, bool own, ivec3 mask){\n"
    "  vec4 a = texelFetch(u_cast, ivec2(0, i), 0);\n"
    "  vec3 centre = texelFetch(u_cast, ivec2(1, i), 0).xyz; float level = length(l.xz);\n"
    "  if (level < 1e-3 || a.x <= 0.0 || a.y <= 0.0) return 0.0;\n"
    "  vec2 facing = l.xz/level, side = vec2(-facing.y, facing.x), rel = p.xz - centre.xz;\n"
    "  if (dot(side, u_caster[2*i+1].yz) < 0.0) side = -side;\n"
    "  if (own && abs(dot(rel, side)) < a.x && abs(p.y - centre.y) < a.y && abs(dot(rel, facing)) < 0.5*a.x) return 0.0;\n"
    "  float t = -dot(rel, facing)/level; if (t <= 0.0 || t >= reach) return 0.0;\n"
    "  vec3 q = p + l*t;\n"
    "  vec2 at = vec2(dot(q.xz - centre.xz, side)/a.x, (q.y - centre.y)/a.y)*0.5 + 0.5, blur = vec2(spread*t*0.5)/a.xy;\n"
    "  if (any(greaterThan(abs(at-0.5), 0.55 + 0.5*blur))) return 0.0;\n"
    "  float hide = 0.0;\n"
    "  for (int k = 0; k < 4; ++k) {\n"
    "    vec2 f = at + blur*vec2((k & 1) != 0 ? 0.5 : -0.5, (k & 2) != 0 ? 0.5 : -0.5);\n"
    "    if (f.x <= -0.05 || f.x >= 1.05 || f.y <= -0.05 || f.y >= 1.05) continue;\n"
    "    hide += 0.25*mask_at(mask, f); }\n"
    "  return hide; }\n"
    "/* A light straight above has no upright picture to meet: the ellipsoid takes over as the light climbs. */\n"
    "float caster_hides(vec3 p, vec3 q, float size, vec3 l, float dist, int i, bool own){\n"
    "  vec4 info = texelFetch(u_cast,ivec2(2,i),0); if (info.w > 1.5) return hidden(p,q,size,i);\n"
    "  float upright = smoothstep(0.2, 0.4, length(l.xz));\n"
    "  return mix(upright < 1.0 ? hidden(p, q, size, i) : 0.0, upright > 0.0 ? picture_hides(p, l, size/max(dist, 1.0), dist, i, own, ivec3(info.xyz)) : 0.0, upright); }\n"
    "float caster_hides_far(vec3 p, vec3 dir, float angle, int i){\n"
    "  vec4 info = texelFetch(u_cast,ivec2(2,i),0); if (info.w > 1.5) return hidden_far(p,dir,angle,i);\n"
    "  float upright = smoothstep(0.2, 0.4, length(dir.xz));\n"
    "  return mix(upright < 1.0 ? hidden_far(p, dir, angle, i) : 0.0, upright > 0.0 ? picture_hides(p, dir, angle, 1e9, i, false, ivec3(info.xyz)) : 0.0, upright); }\n"
    "uniform sampler2D u_sunmap, u_skymap;\n"
    "uniform vec4 u_sunrow0, u_sunrow1, u_sunrow2, u_sunlook;  /* light, shade, spread, has maps */\n"
    "uniform vec4 u_sky_fill; /* diffuse sky colour and the distant haze fraction */\n"
    "uniform vec4 u_skyrow[23];  /* five sky maps, two detail projections, moving coverage and detail blend weights */\n"
    "/* Compare against the receiver plane at each texel, so a bias for grazing angles cannot reach through a roof. */\n"
    "float map_lit(sampler2D map, vec4 r0, vec4 r1, vec4 r2, vec3 p, vec3 n, float facing, float tile, float res, float spread){\n"
    "  vec3 q = vec3(dot(r0.xyz,p)+r0.w, dot(r1.xyz,p)+r1.w, dot(r2.xyz,p)+r2.w);\n"
    "  if (any(lessThan(q, vec3(0.0))) || any(greaterThan(q, vec3(1.0)))) return 1.0;\n"
    "  vec2 origin = q.xy*res - 0.5;\n"
    "  float dz = length(r2.xyz);\n"
    "  vec2 slope = vec2(dot(n,r0.xyz)/dot(r0.xyz,r0.xyz), dot(n,r1.xyz)/dot(r1.xyz,r1.xyz))/(res*max(facing,0.12));\n"
    "  float bias = clamp(0.15/(res*length(r0.xyz)), 3.0, 10.0);\n"
    "  vec2 base = floor(origin), f = origin-base;\n"
    "  /* A wider tent on local sun tiles keeps the blocker edge soft without widening the depth bias. */\n"
    "  if (u_sky_fill.w>0.0 && tile>=5.0) {\n"
    "    float sum=0.0;\n"
    "    for (int y=-1; y<=2; ++y) for (int x=-1; x<=2; ++x) {\n"
    "      vec2 offset=vec2(x,y), tap=clamp(base+offset,vec2(0.0),vec2(res-1.0));\n"
    "      vec2 weight=2.0-abs(offset-f);\n"
    "      float plane=clamp(dot(slope,tap-origin),-128.0,128.0);\n"
    "      float depth=texelFetch(map,ivec2(tile*res+tap.x,tap.y),0).r;\n"
    "      sum+=weight.x*weight.y*smoothstep(-bias,0.0,(depth-q.z)/dz-plane+bias); }\n"
    "    return sum*(1.0/16.0); }\n"
    "  float lit = 0.0;\n"
    "  for (int k = 0; k < 4; ++k) {\n"
    "    vec2 side = vec2(float(k & 1),float(k >> 1));\n"
    "    vec2 sample_at = clamp(base+side, vec2(0.0), vec2(res-1.0));\n"
    "    vec2 weights = mix(1.0-f, f, side);\n"
    "    float plane = clamp(dot(slope,sample_at-origin), -128.0, 128.0);\n"
    "    float depth = texelFetch(map,ivec2(tile*res+sample_at.x,sample_at.y),0).r;\n"
    "    lit += weights.x*weights.y*smoothstep(-bias,0.0,(depth-q.z)/dz-plane+bias*spread);\n"
    "  }\n"
    "  return lit; }\n"
    "bool moved(int map, vec4 across, vec4 up, vec3 point){\n"
    "  if (u_skyrow[21].x<0.5) return false;\n"
    "  vec2 uv=vec2(dot(across.xyz,point)+across.w,dot(up.xyz,point)+up.w);\n"
    "  ivec2 c=ivec2(clamp(uv*64.0,vec2(0.0),vec2(63.0)));\n"
    "  uint bits=texelFetch(u_mask,ivec2(map*128+2*c.y+c.x/32," DDGI_STR(DDGI_MOVER_ROW) "),0).r;\n"
    "  return (bits & (1u<<uint(c.x&31)))!=0u; }\n"
    "float sun_visibility(vec3 p, vec3 n, float facing){\n"
    "  if (moved(0,u_sunrow0,u_sunrow1,p)) return sun_blocked(p+n*4.0) ? 0.0 : 1.0;\n"
    "  float vis = 0.0, coarse = 1.0;\n"
    "  for (int tile = 0; tile < 2; ++tile) {\n"
    "    float weight = u_skyrow[22][tile];\n"
    "    if (weight <= 0.0) continue;\n"
    "    int row = 15 + 3*tile;\n"
    "    vec4 across = u_skyrow[row], up = u_skyrow[row + 1];\n"
    "    vec2 at = vec2(dot(across.xyz, p) + across.w, dot(up.xyz, p) + up.w), edge = min(at, 1.0 - at);\n"
    "    weight *= smoothstep(0.015, 0.08, min(edge.x, edge.y));\n"
    "    if (weight <= 0.0) continue;\n"
    "    vis += weight*map_lit(u_skymap, across, up, u_skyrow[row + 2], p, n, facing,\n"
    "                          u_skyrow[21][tile + 1], 1024.0, 1.0);\n"
    "    coarse -= weight; }\n"
    "  if (coarse > 0.0) vis += coarse*map_lit(u_sunmap, u_sunrow0, u_sunrow1, u_sunrow2, p, n, facing, 0.0, 2048.0, u_sunlook.z);\n"
    "  return vis; }\n"
    "/* The share of the sky p sees, each of the five ways weighed by how square the face turns to it: a ceiling sees none. */\n"
    "float sky_seen(vec3 p, vec3 n, bool sprite){\n"
    "  float seen = 0.0, weight = 0.0;\n"
    "  for (int k = 0; k < 5; ++k) {\n"
    "    vec4 r0 = u_skyrow[3*k], r1 = u_skyrow[3*k + 1], r2 = u_skyrow[3*k + 2];\n"
    "    float f = sprite ? 1.0 : dot(n, -normalize(r2.xyz)); if (f <= 0.0) continue;\n"
    "    float visible = map_lit(u_skymap, r0, r1, r2, p, n, f, float(k), 1024.0, 1.0);\n"
    "    /* At a roof edge the nearest sky texels can straddle two rooms. Confirm partial coverage in world space. */\n"
    "    if (u_level.x>0.5 && (moved(k+1,r0,r1,p) || (visible>0.0 && visible<0.9999))) {\n"
    "      vec3 dir = -normalize(r2.xyz), start = p + n*4.0;\n"
    "      float far = 1000000.0, hu, hv; visible=1.0;\n"
    "      if (level_hit(start,dir,1.0,far,hu,hv,true,true)>=0) visible=0.0;\n"
    "      else if (u_level.z>0.5 && bvh_hit(start,dir,1.0,far,hu,hv,true,true)>=0) visible=0.0; }\n"
    "    seen += f*visible;\n"
    "    weight += f; }\n"
    "  float exposure = seen/max(weight,1.0); return exposure*smoothstep(0.01,0.12,exposure); }\n"
    "bool blocked(vec3 o, vec3 q, bool require_current_level){\n"
    "  vec3 d = q - o; float len = length(d); if (len <= 4.0) return false;\n"
    "  float best = len - 2.0, hu, hv; d /= len;\n"
    "  if (bvh_hit(o, d, 2.0, best, hu, hv, true, true) >= 0) return true;\n"
    "  best = len - 2.0;\n"
    "  return u_level.x > 0.5 && (!require_current_level || u_level.y>0.5) &&\n"
    "    level_hit(o, d, 2.0, best, hu, hv, true, true) >= 0; }\n"
    "int emitter_index(int base, int offset){ return int(fitted_at(base+offset/4)[offset&3]); }\n"
    "uniform vec4 u_portal;  /* centre and colour texel in the displayed level's lamp bank */\n"
    "float pad_pulse(){ return 1.0+0.12*sin(u_size.w*8.0); }\n"
    "/* Intersect the eye-to-surface segment with a finite cylinder in units of one pad radius. */\n"
    "vec3 pad_glow(vec3 p){\n"
    "  vec3 start=(u_eye.xyz-u_portal.xyz)*vec3(1.,-1.,1.)/512.;\n"
    "  vec3 ray=(p-u_eye.xyz)*vec3(1.,-1.,1.)/512.;\n"
    "  float len=length(ray);\n"
    "  if(len<0.001) return vec3(0.);\n"
    "  ray/=len;\n"
    "  float plane=dot(ray.xz,ray.xz), mid=-dot(start.xz,ray.xz)/max(plane,1e-8);\n"
    "  vec2 nearest=start.xz+mid*ray.xz;\n"
    "  float chord=1.-dot(nearest,nearest);\n"
    "  if(chord<=0.) return vec3(0.);\n"
    "  float extent=sqrt(chord/max(plane,1e-8));\n"
    "  float lo=max(0.,mid-extent), hi=min(len,mid+extent);\n"
    "  const float top=1.0;\n"
    "  if(abs(ray.y)>1e-5){\n"
    "    vec2 ends=(vec2(0.,top)-start.y)/ray.y;\n"
    "    lo=max(lo,min(ends.x,ends.y)); hi=min(hi,max(ends.x,ends.y));\n"
    "  } else if(start.y<0. || start.y>top) return vec3(0.);\n"
    "  if(hi<=lo) return vec3(0.);\n"
    "  vec3 q=start+ray*(0.5*(lo+hi));\n"
    "  float span=hi-lo;\n"
    "  vec4 tint=fitted_at(int(u_portal.w));\n"
    "  float phase=tint.w*.52359878;\n"
    "  vec2 axis=vec2(cos(phase),sin(phase));\n"
    "  float rays=0., halo=0.;\n"
    "  /* Each axis covers two opposite rim segments, including at a grazing angle. */\n"
    "  vec2 side=mat2(.9659258,.2588190,-.2588190,.9659258)*axis;\n"
    "  float rimDistance2=1.;\n"
    "  for(int i=0;i<6;++i){\n"
    "    vec2 gap=dot(q.xz,side)+vec2(-.85,.85);\n"
    "    float slope=dot(ray.xz,side), elevation=q.y-.03;\n"
    "    vec2 alongLine=-(gap*slope+elevation*ray.y);\n"
    "    vec2 t=clamp(alongLine/max(slope*slope+ray.y*ray.y,1.e-12),-.5*span,.5*span);\n"
    "    vec2 tangent=vec2(-side.y,side.x);\n"
    "    float u=dot(q.xz,tangent), du=dot(ray.xz,tangent);\n"
    "    const float halfEdge=.227757;\n"
    "    /* When the line projection misses a finite side, project its nearer endpoint onto the ray. */\n"
    "    vec2 atEdge=u+t*du;\n"
    "    vec2 corner=clamp(atEdge,-halfEdge,halfEdge);\n"
    "    vec2 atCorner=clamp(alongLine+(corner-u)*du,-.5*span,.5*span);\n"
    "    t=mix(t,atCorner,greaterThan(abs(atEdge),vec2(halfEdge)));\n"
    "    vec2 radial=gap+t*slope, vertical=elevation+t*ray.y;\n"
    "    vec2 beyond=max(abs(u+t*du)-halfEdge,vec2(0.));\n"
    "    vec2 d2=radial*radial+vertical*vertical+beyond*beyond;\n"
    "    rimDistance2=min(rimDistance2,min(d2.x,d2.y));\n"
    "    side=mat2(.8660254,.5,-.5,.8660254)*side;\n"
    "    vec2 offset=q.xz-axis*.88;\n"
    "    float along=clamp(-dot(offset,ray.xz)/max(plane,.0001),-.5*span,.5*span);\n"
    "    vec2 v=offset+ray.xz*along;\n"
    "    float y=q.y+ray.y*along;\n"
    "    float fade=1.-smoothstep(.0,top,y);\n"
    "    float dist=dot(v,v);\n"
    "    rays+=exp2(-dist*3200.)*fade*fade;\n"
    "    halo+=exp2(-dist*490.)*fade*fade;\n"
    "    axis=mat2(.5,.8660254,-.8660254,.5)*axis;\n"
    "  }\n"
    "  float glow=exp2(-rimDistance2*1950.);\n"
    "  float distanceFade=1.-smoothstep(12.,16.,length(start));\n"
    "  vec3 light=(tint.rgb+vec3(.26))*(rays*.46+glow*.58)+tint.rgb*.055*halo;\n"
    "  return light*pad_pulse()*min(span*10.,1.)*distanceFade*smoothstep(.55,1.3,length(start.xz));\n"
    "}\n"
    "vec3 spill_light(vec3 p, vec3 n, bool sprite, float reflectance){\n"
    "  int base = int(u_size.z); vec4 origin = fitted_at(base), layout_info = fitted_at(base+1);\n"
    "  vec3 cell = floor(p/" DDGI_STR(DDGI_EMITTER_CELL) ".0)-origin.xyz;\n"
    "  if (any(lessThan(cell,vec3(0.0))) || any(greaterThanEqual(cell,layout_info.xyz))) return vec3(0.0);\n"
    "  ivec3 c=ivec3(cell), dims=ivec3(layout_info.xyz); int head=int(layout_info.w)+c.x+dims.x*(c.y+dims.y*c.z);\n"
    "  int first=emitter_index(base,head), end=emitter_index(base,head+1);\n"
    "  vec3 light=vec3(0.0);\n"
    "  for (int i=first; i<end; ++i) {\n"
    "    int index=emitter_index(base,i), at=base+2+" DDGI_STR(DDGI_EMITTER_STRIDE) "*index;\n"
    "    vec4 source=fitted_at(at); vec3 delta=source.xyz-p; float d2=dot(delta,delta);\n"
    "    float fall=1.0-d2/(source.w*source.w); if (fall<=0.0) continue;\n"
    "    vec4 face=fitted_at(at+1); bool core=face.w==" DDGI_STR(DDGI_PORTAL) ".0;\n"
    "    bool bounce=face.w==" DDGI_STR(DDGI_BOUNCE) ".0;\n"
    "    float ring=1.;\n"
    "    if(core){\n"
    "      vec2 side=-delta.xz*inversesqrt(max(1.,dot(delta.xz,delta.xz)));\n"
    "      source.xyz+=vec3(side.x*404.,-224.,side.y*404.);\n"
    "      delta=source.xyz-p;\n"
    "      d2=dot(delta,delta);\n"
    "      vec2 twice=vec2(side.x*side.x-side.y*side.y,2.*side.x*side.y);\n"
    "      float sector=twice.x*twice.x-twice.y*twice.y;\n"
    "      ring=1.0+0.28*exp2(-d2/150000.)+.09*sector*sin(u_size.w*5.);\n"
    "    }\n"
    "    float front=core ? sqrt(d2) : -dot(face.xyz,delta);\n"
    "    if (front <= (bounce ? -8.0 : 8.0)) continue;\n"
    "    float inverse=inversesqrt(max(d2,1.0)); float facing=sprite ? 0.6 : max(0.0,dot(n,delta)*inverse);\n"
    "    float weight=facing*smoothstep(8.0,68.0,front)*(0.4+0.6*front*inverse);\n"
    "    if (bounce) {\n"
    "      if (u_eye.w>0.5) {\n"
    "        int path=int(origin.w)-1-index;\n"
    "        uint occluded=texelFetch(u_mask,ivec2(" DDGI_STR(DDGI_BOUNCE_WORD) "+path/32," DDGI_STR(DDGI_MOVER_ROW) "),0).r;\n"
    "        if ((occluded & (1u<<uint(path&31)))!=0u) continue; }\n"
    "      float plane=smoothstep(.88,.99,dot(face.xyz,n))*(1.0-smoothstep(8.,64.,abs(front)));\n"
    "      weight=reflectance*(sprite ? .45 : max(.72*plane,facing*smoothstep(0.,260.,front))); }\n"
    "    weight=fall*fall*weight-0.05;\n"
    "    if (weight<=0.0 || blocked(p+n*3.0,source.xyz,false)) continue;\n"
    "    vec4 flux=fitted_at(at+2);\n"
    "    if (face.w==" DDGI_STR(DDGI_LAVA) ".0 || face.w==" DDGI_STR(DDGI_RIVER) ".0) {\n"
    "      vec3 q=mix(p,source.xyz,0.5); float time=u_size.w;\n"
    "      float ripple=0.24*sin(dot(q,vec3(0.004,0.001,0.003))+time*7.0)+0.14*sin(dot(q,vec3(-0.002,0.003,0.006))-time*11.0);\n"
    "      weight*=1.0+(face.w==" DDGI_STR(DDGI_LAVA) ".0 ? ripple : 0.55*ripple);\n"
    "    } else if (core) weight*=ring*pad_pulse();\n"
    "    light+=flux.rgb*weight; }\n"
    "  return light/(1.0+light); }\n"
    "uniform sampler2D u_air, u_airshot;\n"
    "/* The air atlas: layer y of the volume at x + y*AIR_W; c in cells, centres at .5. Two taps, x kept off the tiles' edges. */\n"
    "vec4 air_fetch(sampler2D t, vec3 c){\n"
    "  c = clamp(c, vec3(0.5), vec3(AIR_W, AIR_H, AIR_D) - 0.5);\n"
    "  float l0 = floor(c.y - 0.5), f = c.y - 0.5 - l0, l1 = min(l0 + 1.0, float(AIR_H) - 1.0);\n"
    "  vec2 size = vec2(float(AIR_W*AIR_H), float(AIR_D));\n"
    "  return mix(texture(t, vec2(c.x + l0*float(AIR_W), c.z)/size), texture(t, vec2(c.x + l1*float(AIR_W), c.z)/size), f); }\n"
    "uniform vec4 u_airbox, u_airlook, u_airtint;  /* the air volume's corner and cell; density a 1000 units, sun, steps, far; the fog's hue */\n"
    "uniform vec4 u_airmode;  /* outdoor share, forward lobe, pack sky weights, sample moving flashes */\n"
    "/* The light the air between the eye and p scatters toward it, each step as much as the game's fog leaves of it there: the\n"
    "   sun by its map at the step (from the volume's cells it lit a corridor exact casts leave dark), lamps and shots by the volume. */\n"
    "vec3 air_light(vec3 p, float depth_end, vec2 uv){\n"
    "  vec3 ray = p - u_eye.xyz; float len = length(ray); vec3 dir = ray/max(len, 1.0);\n"
    "  float side = abs(2.0*(uv.x - u_rect.x)/(u_rect.z - u_rect.x) - 1.0), fog_per = depth_end*(1.0 + u_fog.z*side)/max(len, 1.0);\n"
    "  float reach = u_fog.w > 0.5 && fog_per > 0.0 ? min(len, (u_fog.x + u_fog.y)/fog_per) : len;  /* past it the fog hides all */\n"
    "  int steps = int(u_airlook.z); float dt = reach/float(max(steps, 1)), sigma = u_airlook.x/1000.0;\n"
    "  float jitter = fract(dot(gl_FragCoord.xy,vec2(0.754877666,0.569840296)));\n"
    "  /* Light in the game's units, 1 shows a texel as it is, so a surface's E stands for pi times a radiance: the sun scatters by\n"
    "     Henyey-Greenstein (g 0.5 glared in the eyes looking toward the sun, now 0.25), the lamps evenly, pi/4pi. */\n"
    "  float g = u_airmode.y, cosine = dot(dir, u_sun.xyz), hg = (1.0 - g*g)/(12.566371*pow(1.0 + g*g - 2.0*g*cosine, 1.5));\n"
    "  vec3 hue = dot(u_sun_colour.rgb,vec3(1.0))>0.0 ? u_sun_colour.rgb : u_airtint.rgb;\n"
    "  vec3 sun = hue*(3.14159265*u_airlook.y*hg), size = u_airbox.w*vec3(AIR_W, AIR_H, AIR_D), sum = vec3(0.0);\n"
    "  float bias = length(u_sunrow2.xyz)/max(2048.0*length(u_sunrow0.xyz),1e-6);\n"
    "  for (int k = 0; k < 48 && k < steps; ++k) {\n"
    "    float t = (float(k) + jitter)*dt; vec3 s = u_eye.xyz + dir*t, c = (s - u_airbox.xyz)/max(size, vec3(1.0)), local = vec3(0.0);\n"
    "    if (u_airbox.w > 0.0 && all(greaterThanEqual(c, vec3(0.0))) && all(lessThanEqual(c, vec3(1.0)))) {\n"
    "      vec3 cell = c*vec3(AIR_W, AIR_H, AIR_D);\n"
    "      local = air_fetch(u_air, cell).rgb;\n"
    "      if (u_airmode.w>0.0) local += air_fetch(u_airshot,cell).rgb; }\n"
    "    float lit = 0.0;\n"
    "    if (u_airlook.y > 0.0) {\n"
    "      vec3 q = vec3(dot(u_sunrow0.xyz, s) + u_sunrow0.w, dot(u_sunrow1.xyz, s) + u_sunrow1.w, dot(u_sunrow2.xyz, s) + u_sunrow2.w);\n"
    "      if (all(greaterThanEqual(q.xy,vec2(0.0))) && all(lessThan(q.xy,vec2(1.0))) && !moved(0,u_sunrow0,u_sunrow1,s)) {\n"
    "        float map = texelFetch(u_sunmap,ivec2(q.xy*2048.0),0).r;\n"
    "        if (map >= min(1.0,q.z+bias)) {\n"
    "          vec4 point=vec4(s,1.0);\n"
    "          vec3 up=vec3(dot(u_skyrow[0],point),dot(u_skyrow[1],point),dot(u_skyrow[2],point));\n"
    "          bool covered=all(greaterThanEqual(up.xy,vec2(0.0))) && all(lessThan(up.xy,vec2(1.0))) &&\n"
    "            texelFetch(u_skymap,ivec2(up.xy*1024.0),0).r < min(1.0,up.z-bias);\n"
    "          lit=covered ? 1.0 : u_airmode.x; } } }\n"
    "    float fog = u_fog.w > 0.5 ? clamp((t*fog_per - u_fog.x)/u_fog.y, 0.0, 1.0) : 0.0;\n"
    "    sum += (sun*lit + local*0.25)*(1.0 - fog)*exp(-sigma*t); }\n"
    "  return sum*sigma*dt; }\n"
    "/* For the offline reference (u_airtint.w 2): where the ray ends from the eye and the fog's depth scale there, a sixteenth. */\n"
    "vec4 air_at(vec3 e, float depth_end, vec2 uv){\n"
    "  if (u_airtint.w < 1.5) return vec4(air_light(e, depth_end, uv), 1.0);\n"
    "  float side = abs(2.0*(uv.x - u_rect.x)/(u_rect.z - u_rect.x) - 1.0);\n"
    "  return vec4(e - u_eye.xyz, depth_end*(1.0 + u_fog.z*side))/16.0; }\n"
    "void main(){\n"
    "  vec2 uv = mix(u_rect.xy, u_rect.zw, gl_FragCoord.xy/u_size.xy);\n"
    "  ivec2 tsize = textureSize(u_tex, 0);\n"
    "  vec4 surface = texelFetch(u_tex, clamp(ivec2(uv*vec2(tsize)), ivec2(0), tsize - 1), 0);\n"
    "  float mark = surface.a;\n"
    "  bool sprite = mark > 0.4 && mark < 0.6;\n"
    "  float d = sprite || !flat_excluded(mark) ? cam(uv) : 0.0;\n"
    "  frag = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "  geo = vec4(0.0, 0.0, 0.0, max(d, 0.0));\n"
    "  air = vec4(0.0, 0.0, 0.0, 0.0);\n"
    "  bool airy = u_airlook.x > 0.0 && !flat_picture(mark);  /* the HUD and the weapon take none, the mix leaves them alone */\n"
    "  if (d <= 0.0) {  /* Leave the authored sky untouched except in the diagnostic view. */\n"
    "    if (airy && u_airtint.w > 1.5) {\n"
    "      vec3 e = back_turn(at(uv, u_airlook.w) - vec3(u_back0.w, u_back1.w, u_back2.w)) + u_offset.xyz, ray = e - u_eye.xyz;\n"
    "      float len = length(ray), best = len, hu, hv;\n"
    "      if (u_level.z>0.5 && len>1.0) bvh_hit(u_eye.xyz,ray/len,1.0,best,hu,hv,true,false);\n"
    "      if (u_level.x > 0.5) level_hit(u_eye.xyz, ray/len, 1.0, best, hu, hv, true, false);\n"
    "      air = air_at(u_eye.xyz + ray*(best/len), u_airlook.w*best/len, uv); }\n"
    "    if (u_airtint.w < 1.5) air.a = 0.0;\n"
    "    return; }\n"
    "  float fog = 0.0;\n"
    "  if (u_fog.w > 0.5) fog = clamp((d*(1.0 + u_fog.z*abs(2.0*(uv.x - u_rect.x)/(u_rect.z - u_rect.x) - 1.0)) - u_fog.x)/u_fog.y, 0.0, 1.0);\n"
    "  if (fog >= 1.0 && !(airy && u_airtint.w > 1.5)) return;\n"
    "  vec2 centre_uv = (vec2(depth_pixel(uv))+0.5)/vec2(textureSize(u_depth,0));\n"
    "  vec3 pc = at(centre_uv, d), p = back_turn(pc - vec3(u_back0.w, u_back1.w, u_back2.w)) + u_offset.xyz, n;\n"
    "  vec3 scattering=vec3(0.0);\n"
    "  if (airy && u_airtint.w>1.5) air=air_at(p,d,uv);\n"
    "  else if (airy && fog<1.0) {\n"
    "    vec3 incoming=air_light(p,d,uv);\n"
    "    float peak=max(incoming.r,max(incoming.g,incoming.b));\n"
    "    /* The darkest channel sets one soft limit for all three so a shaft keeps its hue. */\n"
    "    float ceiling=0.00055+0.034*min(surface.r,min(surface.g,surface.b));\n"
    "    scattering=incoming*(ceiling/(ceiling+peak)); }\n"
    "  if (u_airtint.w<0.5) {\n"
    "    air=vec4(scattering,0.0); if (u_airtint.w==0.0) return;\n"
    "    scattering=vec3(0.0); }\n"
    "  if (u_airtint.w < 1.5) air.a = 0.0;\n"
    "  if (fog >= 1.0) return;\n"
    "  int casters = int(u_count.x), lamps = int(u_count.y);\n"
    "  vec3 cell=floor(p/" DDGI_STR(DDGI_CASTER_GRID_CELL) ".0)-u_caster_grid.xyz;\n"
    "  uvec2 near = uvec2(0u);\n"
    "  if(u_caster_grid.w>0.5 && all(greaterThanEqual(cell,vec3(0.0))) && all(lessThan(cell,vec3(16.0,8.0,16.0)))){\n"
    "    ivec3 c=ivec3(cell); int offset=" DDGI_STR(GPU_DDGI_SCENE_MASK_WORDS) "+2*(c.x+16*(c.y+8*c.z));\n"
    "    for(int word=0;word<2;++word){ int at=offset+word; uint bits=texelFetch(u_mask,ivec2(at%1024,at/1024),0).r;\n"
    "      while(bits!=0u){ int j=32*word+low_bit(bits); bits &= bits-1u;\n"
    "        vec3 to=u_caster[2*j].xyz-p; if(dot(to,to)<1.6e7) near[word] |= 1u<<uint(j&31); } }\n"
    "  } else for (int j = 0; j < casters; ++j) { vec3 to = u_caster[2*j].xyz - p; if (dot(to, to) < 1.6e7) near[j/32] |= 1u<<uint(j&31); }\n"
    "  bool emissive = glow_from_mark(mark).y > 0.5;\n"
    "  int receiver = -1;\n"
    "  if (emissive || sprite) for (uvec2 scan=near; (scan.x|scan.y)!=0u;) {\n"
    /* Receiver depth is measured before pitch and Panini, like pc.z. The depth buffer stores the projected distance. */
    "    int id=next_caster(scan); if (card_receiver(p, pc.z, max(6.0, 0.012*pc.z), id)) { receiver=id; sprite=true; break; } }\n"
    "  if (sprite) n = normalize(u_eye.xyz - p);\n"
    "  else {\n"
    "    vec3 nc = surface_normal(uv, d);\n"
    "    if (dot(nc, nc) == 0.0) return;\n"
    "    geo.xyz = nc;\n"
    "    n = normalize(back_turn(nc)); }\n"
    "  float shadow = 1.0;\n"
    "  if (!sprite && (near.x|near.y)!=0u) {\n"
    "    /* Each light fitted to the level's baked light takes its share of it here, the sun too, against what every surface has. */\n"
    "    float shade = 0.0, open = 1.0, total = u_count.w;\n"
    "    ivec3 list = u_count.z > 0.5 && u_shadow.x > 0.0 ? fitted_list(p) : ivec3(0);\n"
    "    if (list.y>0 && fitted_entry(list,0).y<=0.03*total) list.y=0;\n"
    /* Contributions are nonnegative. A light below the running cutoff cannot reach the final one. */
    "    uint candidates=0u; vec4 cached=vec4(0.0);\n"
    "#ifdef PSX_DDGI_CELL_WEIGHTS\n"
    "    int bank = list.y>0 && list.z>=0 ? int(fitted_at(1).w) : 0;\n"
    "    int start=bank+2*list.x, head=bank>0 ? min(list.y,32) : list.y;\n"
    "    for (int i = 0; i < head; ++i) { vec4 a; vec3 l; float dist;\n"
    "      float give=bank>0 ? cell_weight(start+2*i,p,n) :\n"
    "          fitted_give(fitted_base(int(fitted_entry(list,i).x)), p, n, false, a, l, dist);\n"
    "#else\n"
    "    for (int i = 0; i < list.y; ++i) { vec4 a; vec3 l; float dist;\n"
    "      float give=fitted_give(fitted_base(int(fitted_entry(list,i).x)), p, n, false, a, l, dist);\n"
    "#endif\n"
    "      total += give;\n"
    "      if (i<4) cached[i]=give;\n"
    "      if (i<32 && give>0.03*total) candidates |= 1u<<uint(i); }\n"
    /* Issue independent fetches together, preserving the original summation and the final threshold. */
    "#ifdef PSX_DDGI_CELL_WEIGHTS\n"
    "    for (int i=head; i<list.y; i+=4) {\n"
    "      int last=list.y-1;\n"
    "      float w0=cell_weight(start+2*i,p,n), w1=cell_weight(start+2*min(i+1,last),p,n);\n"
    "      float w2=cell_weight(start+2*min(i+2,last),p,n), w3=cell_weight(start+2*min(i+3,last),p,n);\n"
    "      total+=w0; if(i+1<=last)total+=w1; if(i+2<=last)total+=w2; if(i+3<=last)total+=w3; }\n"
    "#endif\n"
    "    for (int i=0; i<list.y; ++i) {\n"
    "      if (i<32) {\n"
    "        if (candidates!=0u) { i=low_bit(candidates); candidates &= candidates-1u; }\n"
    "        else { if(list.y<=32) break; i=32; } }\n"
    "      vec2 entry = fitted_entry(list,i); if (entry.y <= 0.03*total) break;\n"
    "      vec4 a; vec3 l; float dist,share; int base=fitted_base(int(entry.x));\n"
    "      if (i<4) {\n"
    "        share=cached[i]; if (share <= 0.03*total) continue;\n"
    "        a=fitted_at(base); l=a.xyz-p; dist=sqrt(dot(l,l)); l/=max(dist,1e-3);\n"
    "      } else { share=fitted_give(base, p, n, false, a, l, dist); if (share <= 0.03*total) continue; }\n"
    "      float h = 0.0;\n"
    "      for (uvec2 scan=near; (scan.x|scan.y)!=0u;) h = max(h, caster_hides(p, a.xyz, a.w, l, dist, next_caster(scan), false));\n"
    "      if (h > 0.01 && blocked(p + n*8.0, a.xyz, false)) h = 0.0;\n"
    "      shade += share/total*h; }\n"

    "    if (u_shadow.y > 0.0) for (uvec2 scan=near; (scan.x|scan.y)!=0u && open>0.0;) {\n"
    "      int id=next_caster(scan); float h=contact(p,n,id);\n"
    "      if (h>0.005 && !blocked(p+n*6.0,u_caster[2*id].xyz,true)) open *= 1.0-min(1.0,h); }\n"
    "    shadow = 1.0 - clamp(u_shadow.x*shade + u_shadow.y*(1.0 - open), 0.0, u_shadow.z); }\n"
    "  /* Where the sun is on it lights the world: brighter wherever it reaches, under a canopy's edge or through a window too; the\n"
    "   * shade, with the casters' shadows, only under the open sky, so a room keeps the game's own light. */\n"
    "  vec3 atmosphere=vec3(0.0);\n"
    "  if (u_sunlook.w > 0.5 && (u_sun.w > 0.0 || u_sky_fill.w > 0.0)) {\n"
    "    float facing = u_sun.w>0.0 ? (sprite ? 0.7 : dot(n, u_sun.xyz)) : 0.0, vis = 0.0;\n"
    "    if (facing > 0.0) {\n"
    "      vis = sun_visibility(p, n, facing);\n"
    "      if (!sprite) for (uvec2 scan=near; (scan.x|scan.y)!=0u && vis>0.0;)\n"
    "        vis *= 1.0 - caster_hides_far(p, u_sun.xyz, 0.05*u_sunlook.z, next_caster(scan)); }\n"
    "    float direct = u_sunlook.x*max(facing, 0.0)*vis;\n"
    "    float shade_amount = u_sunlook.y*(1.0 - vis);\n"
    "    float open = shade_amount > 0.0 || u_sun_colour.w > 0.0 ? sky_seen(p, n, sprite) : 0.0;\n"
    "    if (direct>0.0 && open<0.05 && (vis<0.9999 || u_sky_fill.w>0.0) && sun_blocked(p+n*4.0)) direct=0.0;\n"
    "    float darken = shade_amount*open;\n"
    "    if (u_sky_fill.w>0.0) {\n"
    "      float mist=u_sky_fill.w*open*smoothstep(2200.0,10500.0,length(p-u_eye.xyz));\n"
    "      float fill=u_sun_colour.w*open, shade=(1.0-darken)*(1.0-mist);\n"
    "      /* Keep the separate weights for the full-resolution material. */\n"
    "      if (u_airmode.z>0.5) air=vec4(fill,mist,1.0-shade,direct);\n"
    "      else {\n"
    "        shadow*=shade;\n"
    "        if (u_airtint.w<1.5) air.a=direct;\n"
    "        if (!emissive) atmosphere=u_sky_fill.rgb*fill*pow(max(surface.rgb,vec3(0.0)),vec3(2.2));\n"
    "        atmosphere+=mist*mix(u_sky_fill.rgb,u_sun_colour.rgb,0.45)*0.45; }\n"
    "    } else if (dot(u_sun_colour.rgb, vec3(1.0)) > 0.0) {\n"
    "      shadow *= 1.0 - darken;\n"
    "      if (u_airtint.w < 1.5) air.a = direct + u_sun_colour.w*open;\n"
    "    } else shadow *= 1.0 + direct - darken; }\n"
    "  vec3 added = vec3(0.0); float strongest=0.0;\n"
    "  for (int i = 0; i < lamps && u_shadow.w > 0.0; ++i) {\n"
    "    vec4 a = lamp_value(3*i), c = lamp_value(3*i + 2);\n"
    "    if (c.w >= 0.0) continue;\n"
    "    vec3 l = a.xyz - p; float dist = length(l); if (dist >= a.w) continue; l /= max(dist, 1e-3);\n"
    "    float ndl = sprite ? 0.6 + 0.4*dot(n, l) : dot(n, l); if (ndl <= 0.0) continue;\n"
    "    float x = dist/a.w, r = dist/(0.35*a.w), fall = (1.0 - x*x)*(1.0 - x*x)/(1.0 + r*r), vis = 1.0;\n"
    "    vec4 b = lamp_value(3*i + 1);\n"
    "    float give = u_shadow.w*(b.w/(b.w + 20000.0))*2.0*(-c.w)*fall*ndl;\n"
    "    if (give < 0.002) continue;  /* under half a step of an 8-bit colour: no ray for it */\n"
    "    if (blocked(p + n*8.0, a.xyz, true)) continue;\n"
    "    for (uvec2 scan=near; (scan.x|scan.y)!=0u && vis>0.0;) {\n"
    "      int id=next_caster(scan); if (id!=receiver) vis *= 1.0 - caster_hides(p,a.xyz,60.0,l,dist,id,sprite && receiver<0); }\n"
    "    float lum = dot(b.rgb, vec3(0.2126, 0.7152, 0.0722));\n"
    "    vec3 contribution=b.rgb/max(lum,1e-3)*give*vis;\n"
    "    added+=contribution; strongest=max(strongest,peak_channel(contribution)); }\n"
    "  added=flash_mix(added,strongest);\n"
    "  /* The added lights' light come back off the surfaces round about, from the probes. */\n"
    "  if (u_ddgi.x > 0.0) { vec3 e = probe_light(p, n, normalize(u_eye.xyz - p)); if (e.x >= 0.0) added += e*u_ddgi.x; }\n"
    "  bool local_light = dot(added, vec3(1.0)) > 1e-4;\n"
    "  if (local_light) {\n"
    "    vec3 albedo = texture(u_tex, uv).rgb, material;\n"
    "    if (!sprite && mesh_receiver(u_eye.xyz, p, 200.0, 100.0, material)) albedo = material;\n"
    "    added *= pow(albedo, vec3(2.2)); }\n"
    "  added+=atmosphere+scattering;\n"
    "  if(u_portal.w>0. && !flat_picture(mark)) added+=pad_glow(p);\n"
    "  float headroom=1.0-max(surface.r,max(surface.g,surface.b));\n"
    "  if (u_size.z>0.0 && !emissive && headroom>0.06) {\n"
    "    vec3 spill=spill_light(p,n,sprite,smoothstep(.02,.16,1.0-headroom));\n"
    "    vec3 base=clamp(surface.rgb,0.0,1.0);\n"
    "    added+=spill*(0.035+0.84*base)*(1.0-base)*smoothstep(0.06,0.32,headroom); }\n"
    "  frag = any(isnan(vec4(added, shadow))) || any(isinf(vec4(added, shadow))) ? vec4(0.0, 0.0, 0.0, 1.0) : vec4(added, shadow); }\n";

typedef struct {
    GLint nodes, tris, vram, origin, rot0, rot1, rot2, camera, sky, view, level_nodes, level_tris, level, lamp, lamps;
    GLint sparse;
} DdgiTraceUniforms;
typedef struct {
    GLint rays, fresh, rot0, rot1, rot2, mode, half;
    GLint sparse;
} DdgiUpdateUniforms;
typedef struct {
    GLint tex, shade, depth, irr, dist, state, span, ddgi, proj, texel, back0, back1, back2, offset, origin, fade, uv_rect,
        rect, view_lens;
} DdgiApplyUniforms;
typedef struct {
    GLint nodes, tris, vram, rect, size, eye, count, shadow, caster, lamp, level_nodes, level_tris, sun, sun_colour, level, fog,
        cast, mask, sunmap, sunrow0, sunrow1, sunrow2, sunlook, skymap, skyrow, air, airshot, airbox, airlook, airtint, airmode,
        caster_grid, sky_fill, portal;
} DdgiLampUniforms;
/* A camera, the BVH drawn under it and its casters and lights: what one context shows. */
typedef struct DdgiFrame {
    int valid, bvh;
    uint64_t bvh_stamp;
    uint32_t pose; /* the camera's: in-between frames move the camera only between two of them */
    float rows[3][4], offset[3], eye[3];
    float back[3][3]; /* the inverse of the rows' turn, a column each: camera to world */
    int level;                   /* the level BVH it was drawn with, -1 for none */
    uint64_t level_stamp;
    int partitioned, overrides;
    int moving_complete, moving_count;
    int sun_map_bank;
    uint64_t sun_map_revision;
    float sun[4], sun_colour[4]; /* as the shaders' u_sun and u_sun_colour, the fit's weight 0 for no sun */
    float sun_look[3];
    float sky_fill[4];
    float sun_detail_weight[2];
    uint64_t sun_detail_stamp[2];
    float ambient;               /* the fit's light every surface has besides the lamps */
    float emitter_phase;
    float centre_y, focal;       /* the projection's centre row (a vertical look moves it off the middle) and its focal */
    int air;                     /* the air volume this frame reads, -1 for none */
    float air_box[4];            /* its corner and cell */
    float air_set[5];
    int air_open, air_ends;
    DdgiProbePicture probe;
    GpuDdgiScene scene;
    DdgiCasterGrid grid;
    DdgiMoverCoverage movers;
    int blocked_paths;
} DdgiFrame;

enum { DDGI_RETAIN_LEVEL, DDGI_RETAIN_FRAME, DDGI_RETAIN_PROBES, DDGI_RETAIN_AIR };
#ifndef PSX_DISABLE_FRAME_INTERPOLATION
static int ddgi_retained_resource(int kind, int slot, uint64_t stamp);
#else
static int ddgi_retained_resource(int kind, int slot, uint64_t stamp) {
    (void)kind; (void)slot; (void)stamp;
    return 0;
}
#endif
/* Programs are made in each context: a program's uniforms are shared between contexts with it. */
typedef struct {
    int built, failed;
    GLuint mix_prog, lamp_prog;
    DdgiApplyUniforms mu, lu;
    DdgiLampUniforms la;
    GLint mix_lamps, mix_lit, mix_fog, mix_geo, mix_air, mix_ao_grid;
    GLint mix_glow_ms, mix_glow_snapshot, mix_glow_source;
    GLint mix_sky_light, mix_sky_fill;
    GLuint lamp_tex, lamp_fbo, cast_tex, mask_tex, geo_tex, air_tex;
    int lamp_w, lamp_h, lamp_ready, lamp_air;
    int cast_rows;
    float picture_cache[GPU_DDGI_CASTERS * 12], receiver_cache[GPU_DDGI_CASTERS * 12];
    int mask_valid, mask_words;
    uint32_t mask_cache[GPU_DDGI_SCENE_MASK_WORDS];
    int grid_valid;
    uint32_t grid_cache[DDGI_CASTER_GRID_WORDS];
    GLuint flat_prog, flat_tex, flat_fbo;
    GLint flat_air, flat_has_ao, mix_flat_mask, mix_flat_valid;
    int flat_ready, flat_failed, ao_tiles;
    DdgiFrame frame;
} DdgiContext;

static int s_ddgi_light = 0, s_ddgi_light_view = 0, s_ddgi_ready = 0, s_ddgi_failed = 0;
static float s_ddgi_strength = 1.0f;
static int s_ddgi_shadows = 0, s_ddgi_lamps = 0, s_ddgi_lamp_view = 0;
typedef struct {
    float turn, raise;
    int set;
} DdgiSunOffset;

static DdgiSunOffset s_ddgi_legacy_sun_offset;
static DdgiSunOffset s_ddgi_mission_sun_offsets[UINT8_MAX + 1u];
static int s_ddgi_sun = 0, s_ddgi_sun_found = 0;
static int s_ddgi_mission = -1, s_ddgi_mission_game = -1; /* the GL side's mission, the game thread's */
static GpuDdgiSkyLight s_ddgi_sky_light;

static DdgiSunOffset ddgi_mission_sun_offset(int level, int fixed_direction) {
    const unsigned mission = (unsigned)level;
    if (mission <= UINT8_MAX && s_ddgi_mission_sun_offsets[mission].set)
        return s_ddgi_mission_sun_offsets[mission];
    return fixed_direction ? (DdgiSunOffset){0} : s_ddgi_legacy_sun_offset;
}
static DdgiSunOffset ddgi_current_sun_offset(void) {
    return ddgi_mission_sun_offset(s_ddgi_mission, gl_renderer_ddgi_sky_light_fixed());
}

static void ddgi_sun_direction(const GpuDdgiSkyLight *profile, DdgiSunOffset offset, const float found[3], float dir[3]) {
    const int has_direction = profile->light_scale > 0.f || profile->fixed_direction;
    float el = has_direction ? profile->elevation * 0.017453293f : asinf(fminf(1.0f, fmaxf(-1.0f, -found[1])));
    el += offset.raise * 0.017453293f;
    const float az = has_direction ? (profile->azimuth + offset.turn) * 0.017453293f :
                                     atan2f(found[0], found[2]) + offset.turn * 0.017453293f;
    el = fminf(fmaxf(el, 0.017453293f), 1.5533430f);
    dir[0] = cosf(el) * sinf(az);
    dir[1] = -sinf(el);
    dir[2] = cosf(el) * cosf(az);
}

#ifdef PSX_HAS_GAME_HOST
static void ddgi_authored_sky_direction(int level, float light[4]) {
    GpuDdgiSkyLight profile = {0};
    if (!psx_game_ddgi_sky_light(level, &profile) || !(profile.fixed_direction || profile.light_scale > 0.f)) return;
    ddgi_sun_direction(&profile, ddgi_mission_sun_offset(level, profile.fixed_direction), NULL, light);
    light[3] = 1.f;
}
#endif
static int ddgi_sun_active(void) {
    return s_ddgi_shadows && s_ddgi_sun && (s_ddgi_sun_found || s_ddgi_sky_light.light_scale > 0.0f);
}
static int ddgi_diffuse_sky(void) {
    return s_ddgi_shadows && s_ddgi_sun && s_ddgi_sky_light.light_scale == 0.0f && s_ddgi_sky_light.fill_scale > 0.0f;
}
static float s_ddgi_shadow_strength = 1.8f, s_ddgi_contact = 1.0f, s_ddgi_lamp_strength = 1.0f;
static DdgiContext s_ddgi_ctx[2]; /* the frame loop's context, the in-between presenter's */
static DdgiFrame s_ddgi_frame_now;
static int s_ddgi_bvh_next;
static GLuint s_ddgi_query;
static int s_ddgi_query_open;
static GLuint s_ddgi_trace_prog, s_ddgi_update_prog, s_ddgi_classify_prog;
static GLint s_ddgi_classify_rays = -1, s_ddgi_classify_half = -1, s_ddgi_classify_sparse = -1;
static DdgiTraceUniforms s_ddgi_tu;
static DdgiUpdateUniforms s_ddgi_uu;
static GLuint s_ddgi_nodes_tex[DDGI_FRAME_BANKS], s_ddgi_tris_tex[DDGI_FRAME_BANKS], s_ddgi_fresh_tex, s_ddgi_rays_tex, s_ddgi_rays_fbo;
static _Atomic uint64_t s_ddgi_bvh_stamps[DDGI_FRAME_BANKS];
static uint64_t s_ddgi_bvh_serial;
static GpuDdgiTriangle *s_ddgi_bvh_cache;
static int s_ddgi_bvh_cached_count = -1, s_ddgi_bvh_cached_slot;
static uint64_t s_ddgi_bvh_cached_roster;
static int s_ddgi_bvh_cached_override_count;
static DdgiStaticOverride *s_ddgi_bvh_cached_overrides;
static uint16_t *s_ddgi_bvh_cached_ranks;
static DdgiStaticRoster s_ddgi_roster_live, s_ddgi_roster_staged;
static uint64_t s_ddgi_roster_version, s_ddgi_roster_live_version, s_ddgi_roster_staged_version;
static GpuDdgiTriangle *s_ddgi_partition_tris;
static int *s_ddgi_partition_matches;
static DdgiStaticOverride *s_ddgi_partition_overrides;
static uint16_t *s_ddgi_partition_ranks;
static int s_ddgi_partition_allocated;
static GLuint s_ddgi_work_tex;
static int s_ddgi_work_failed;
static GLsync s_ddgi_shared_fence; /* sun and air writes */
typedef struct {
    GLuint tex[DDGI_PROBE_FIELDS], fbo[DDGI_PROBE_FIELDS];
    GLsync ready;
    uint64_t stamp, generation, retry_at;
    uint64_t tile[DDGI_PROBE_FIELDS][DDGI_PROBES];
    int made;
} DdgiProbeAtlas;
static DdgiProbeAtlas s_ddgi_probe_bank[DDGI_PROBE_BANKS];
static DdgiProbePicture s_ddgi_probe_head;
static uint64_t s_ddgi_probe_serial, s_ddgi_probe_generation;
static _Atomic uint64_t s_ddgi_probe_min_stamp;
static GLuint s_ddgi_copy_prog, s_ddgi_copy_tex;
static GLint s_ddgi_copy_uniform;
static int s_ddgi_copy_failed;
static _Atomic int s_ddgi_version_diag = -1;
static _Atomic uint64_t s_ddgi_probe_swaps;
typedef struct {
    uint64_t left, right, expected, bound;
    int bank, origin[3], mode;
} DdgiProbeReceipt;
static DdgiProbeReceipt s_ddgi_probe_receipt[2];
static uint8_t s_ddgi_probe_glows[DDGI_PROBES];
static uint32_t s_ddgi_copy_tiles[DDGI_PROBE_FIELDS][DDGI_WORK_CAPACITY];
static uint32_t s_ddgi_updates;
typedef struct {
    int origin[3], cell[DDGI_PROBES][3];
    uint8_t pending[DDGI_PROBES];
} DdgiProbePlacement;
static DdgiProbePlacement s_ddgi_placement[2];
static int s_ddgi_placement_live, s_ddgi_slots_known;
static DdgiNode *s_ddgi_nodes;
static int s_ddgi_node_count;
static DdgiBuildFace *s_ddgi_frame_faces;
static float *s_ddgi_staging;
static unsigned char s_ddgi_fresh[64 * 64];
#define DDGI_FRONT -1.0f    /* the game draws a face seen against its winding: 0 of 54 drawn faces wound toward the eye */
#define DDGI_RESPONSE 0.15f /* seconds the probes take to follow the added lights by 1/e */
static float s_ddgi_shadow_fill = 0.5f; /* the share of the fit's ambient that stands against the lamps: lower, darker shadows */

static float s_ddgi_probe_seconds = -1.0f; /* since an added light was last in the scene, -1 once the probes are dark */
static int s_ddgi_probe_reset = 1;
static uint64_t s_ddgi_update_clock;
static uint32_t s_ddgi_probe_tick, s_ddgi_probe_epoch;
static int s_ddgi_probe_tick_hz;
static float s_ddgi_probe_half_age[2];
static DdgiFit s_ddgi_fit_now; /* the GL thread's copy of the level's fit */

static int ddgi_probes_enabled(void) { return s_ddgi_lamps && s_ddgi_light; }

static void ddgi_probe_begin_picture(int thread) {
    if (s_ddgi_version_diag < 0) s_ddgi_version_diag = getenv("PSX_DDGI_VERSIONS") != NULL;
    if (s_ddgi_version_diag) s_ddgi_probe_receipt[thread] = (DdgiProbeReceipt){.mode = thread};
}

static void ddgi_probe_note_swap(void) {
    if (s_ddgi_version_diag > 0) atomic_fetch_add_explicit(&s_ddgi_probe_swaps, 1, memory_order_relaxed);
}

static uint64_t ddgi_probe_swaps(void) { return atomic_load_explicit(&s_ddgi_probe_swaps, memory_order_relaxed); }

static void ddgi_probe_presented(int thread, float phase, uint64_t swap) {
    if (s_ddgi_version_diag <= 0) return;
    const DdgiProbeReceipt *receipt = &s_ddgi_probe_receipt[thread];
    fprintf(stderr, "probe swap: %llu mode %d phase %.9f left %llu right %llu expected %llu bound %llu bank %d origin %d %d %d\n",
            (unsigned long long)swap, receipt->mode, phase,
            (unsigned long long)receipt->left, (unsigned long long)receipt->right,
            (unsigned long long)receipt->expected, (unsigned long long)receipt->bound, receipt->bank,
            receipt->origin[0], receipt->origin[1], receipt->origin[2]);
}

static const DdgiProbeAtlas *ddgi_probe_atlas(const DdgiFrame *frame) {
    const DdgiProbePicture *probe = &frame->probe;
    if (!ddgi_probes_enabled() || !probe->stamp || probe->stamp < s_ddgi_probe_min_stamp || probe->epoch != frame->scene.epoch ||
        (unsigned)probe->bank >= DDGI_PROBE_BANKS) return NULL;
    const DdgiProbeAtlas *bank = &s_ddgi_probe_bank[probe->bank];
    return bank->stamp == probe->stamp ? bank : NULL;
}


static void ssao_mode(void);
void gl_renderer_set_ddgi(int enabled);

static GLint ddgi_uniform(GLuint prog, const char *name) { return p_glGetUniformLocation(prog, name); }

static DdgiApplyUniforms ddgi_apply_locations(GLuint m) {
    return (DdgiApplyUniforms){ddgi_uniform(m, "u_tex"),   ddgi_uniform(m, "u_shade"),  ddgi_uniform(m, "u_depth"),
                               ddgi_uniform(m, "u_irr"),   ddgi_uniform(m, "u_dist"),
                               ddgi_uniform(m, "u_state"), ddgi_uniform(m, "u_span"),   ddgi_uniform(m, "u_ddgi"),
                               ddgi_uniform(m, "u_proj"),  ddgi_uniform(m, "u_texel"),  ddgi_uniform(m, "u_back0"),
                               ddgi_uniform(m, "u_back1"), ddgi_uniform(m, "u_back2"),  ddgi_uniform(m, "u_offset"),
                               ddgi_uniform(m, "u_origin"), ddgi_uniform(m, "u_fade"),  ddgi_uniform(m, "u_uv_rect"),
                               ddgi_uniform(m, "u_rect"), ddgi_uniform(m, "u_view_lens")};
}

static int ddgi_target(GLuint *tex, GLuint *fbo, GLenum internal, int w, int h, GLenum fmt, int linear) {
    *tex = make_tex(internal, w, h, fmt, GL_FLOAT);
    if (!*tex) return 0;
    glBindTexture(GL_TEXTURE_2D, *tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    if (!make_fbo(fbo, *tex, 0)) return 0;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, *fbo);
    glViewport(0, 0, w, h);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    return 1;
}

static int ddgi_init(void) {
    s_ddgi_version_diag = getenv("PSX_DDGI_VERSIONS") != NULL;
    s_ddgi_trace_prog = build_program(DDGI_VS, DDGI_TRACE_FS);
    s_ddgi_update_prog = build_program(DDGI_VS, DDGI_UPDATE_FS);
    s_ddgi_classify_prog = build_program(DDGI_VS, DDGI_CLASSIFY_FS);
    if (!s_ddgi_trace_prog || !s_ddgi_update_prog || !s_ddgi_classify_prog) return 0;
    s_ddgi_classify_rays = ddgi_uniform(s_ddgi_classify_prog, "u_rays");
    s_ddgi_classify_half = ddgi_uniform(s_ddgi_classify_prog, "u_half");
    s_ddgi_classify_sparse = ddgi_uniform(s_ddgi_classify_prog, "u_sparse");
    const GLuint t = s_ddgi_trace_prog;
    s_ddgi_tu = (DdgiTraceUniforms){ddgi_uniform(t, "u_nodes"),       ddgi_uniform(t, "u_tris"),       ddgi_uniform(t, "u_vram"),
                                    ddgi_uniform(t, "u_origin"),      ddgi_uniform(t, "u_rot0"),       ddgi_uniform(t, "u_rot1"),
                                    ddgi_uniform(t, "u_rot2"),        ddgi_uniform(t, "u_camera"),     ddgi_uniform(t, "u_sky"),
                                    ddgi_uniform(t, "u_view"),        ddgi_uniform(t, "u_level_nodes"), ddgi_uniform(t, "u_level_tris"),
                                    ddgi_uniform(t, "u_level"),       ddgi_uniform(t, "u_lamp"),       ddgi_uniform(t, "u_lamps"),
                                    ddgi_uniform(t, "u_sparse")};
    const GLuint u = s_ddgi_update_prog;
    s_ddgi_uu = (DdgiUpdateUniforms){ddgi_uniform(u, "u_rays"), ddgi_uniform(u, "u_fresh"), ddgi_uniform(u, "u_rot0"),
                                     ddgi_uniform(u, "u_rot1"), ddgi_uniform(u, "u_rot2"),  ddgi_uniform(u, "u_mode"),
                                     ddgi_uniform(u, "u_half"), ddgi_uniform(u, "u_sparse")};
    for (int i = 0; i < DDGI_FRAME_BANKS; ++i) {
        s_ddgi_nodes_tex[i] = make_tex(DDGI_GL_RGBA32F, 1024, DDGI_ROWS, GL_RGBA, GL_FLOAT);
        s_ddgi_tris_tex[i] = make_tex(DDGI_GL_RGBA32F, 1024, DDGI_ROWS + DDGI_OVERRIDE_ROWS, GL_RGBA, GL_FLOAT);
        if (!s_ddgi_nodes_tex[i] || !s_ddgi_tris_tex[i]) return 0;
    }
    s_ddgi_fresh_tex = make_tex(DDGI_GL_R8, 64, 64, GL_RED, GL_UNSIGNED_BYTE);
    s_ddgi_nodes = (DdgiNode *)malloc(sizeof(DdgiNode) * 2 * DDGI_MAX_TRIS);
    s_ddgi_frame_faces = (DdgiBuildFace *)malloc(sizeof(DdgiBuildFace) * DDGI_MAX_TRIS);
    s_ddgi_staging = (float *)malloc(sizeof(float) * 4 * 1024 * DDGI_ROWS);
    if (!s_ddgi_fresh_tex || !s_ddgi_nodes || !s_ddgi_frame_faces ||
        !s_ddgi_staging)
        return 0;
    if (!ddgi_target(&s_ddgi_rays_tex, &s_ddgi_rays_fbo, DDGI_GL_RGBA32F, DDGI_RAYS, DDGI_PROBES / 2, GL_RGBA, 0))
        return 0;
    GLint previous_program;
    glGetIntegerv(0x8B8D /* GL_CURRENT_PROGRAM */, &previous_program);
    p_glUseProgram(t);
    p_glUniform1i(s_ddgi_tu.nodes, 0);
    p_glUniform1i(s_ddgi_tu.tris, 1);
    p_glUniform1i(s_ddgi_tu.vram, 2);
    p_glUniform1i(s_ddgi_tu.level_nodes, 6);
    p_glUniform1i(s_ddgi_tu.level_tris, 7);
    p_glUniform1i(ddgi_uniform(t, "u_work"), 5);
    p_glUseProgram(u);
    p_glUniform1i(s_ddgi_uu.rays, 0);
    p_glUniform1i(s_ddgi_uu.fresh, 1);
    p_glUniform1i(ddgi_uniform(u, "u_work"), 5);
    p_glUseProgram(s_ddgi_classify_prog);
    p_glUniform1i(s_ddgi_classify_rays, 0);
    p_glUniform1i(ddgi_uniform(s_ddgi_classify_prog, "u_fresh"), 1);
    p_glUniform1i(ddgi_uniform(s_ddgi_classify_prog, "u_work"), 5);
    p_glUseProgram((GLuint)previous_program);
    s_ddgi_ready = 1;
    return 1;
}

static void ddgi_upload(GLuint tex, int texels) {
    const int rows = (texels + 1023) / 1024;
    const int padding = rows * 1024 - texels;
    if (padding) memset(s_ddgi_staging + (size_t)texels * 4, 0, (size_t)padding * 4 * sizeof(float));
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1024, rows, GL_RGBA, GL_FLOAT, s_ddgi_staging);
}

static float ddgi_pack_colour(const uint8_t c[3]) { return (float)(c[0] | (c[1] << 8) | (c[2] << 16)); }

static void ddgi_pack_triangle(float *texel, const GpuDdgiTriangle *t) {
    for (int k = 0; k < 3; ++k) {
        texel[k * 4 + 0] = t->world[k][0];
        texel[k * 4 + 1] = t->world[k][1];
        texel[k * 4 + 2] = t->world[k][2];
        texel[k * 4 + 3] = (float)(t->uv[k][0] | (t->uv[k][1] << 8));
    }
    texel[12] = (float)t->clut;
    texel[13] = (float)t->texpage;
    texel[14] = (float)t->flags;
    texel[15] = 0.0f;
    texel[16] = ddgi_pack_colour(t->colour[0]);
    texel[17] = ddgi_pack_colour(t->colour[1]);
    texel[18] = ddgi_pack_colour(t->colour[2]);
    texel[19] = 0.0f;
}

static int ddgi_same_faces(const GpuDdgiTriangle *tris, int count) {
    if (!s_ddgi_bvh_cache || count != s_ddgi_bvh_cached_count) return 0;
    for (int i = 0; i < count; ++i) {
        const GpuDdgiTriangle *a = &tris[i], *b = &s_ddgi_bvh_cache[i];
        if (memcmp(a->world, b->world, sizeof a->world) || memcmp(a->uv, b->uv, sizeof a->uv) ||
            memcmp(a->colour, b->colour, sizeof a->colour) || a->texpage != b->texpage || a->clut != b->clut || a->flags != b->flags)
            return 0;
    }
    return 1;
}

static int ddgi_build(const GpuDdgiTriangle *tris, int count, uint64_t roster, const uint16_t *ranks,
                      const DdgiStaticOverride *overrides, int override_count) {
    if (count > DDGI_MAX_TRIS) count = DDGI_MAX_TRIS;
    const size_t override_bytes = (size_t)override_count * sizeof *overrides;
    const size_t rank_bytes = (size_t)count * sizeof *ranks;
    if (roster == s_ddgi_bvh_cached_roster && override_count == s_ddgi_bvh_cached_override_count &&
        (!override_count || (s_ddgi_bvh_cached_overrides && !memcmp(overrides, s_ddgi_bvh_cached_overrides, override_bytes))) &&
        (!ranks || (s_ddgi_bvh_cached_ranks && !memcmp(ranks, s_ddgi_bvh_cached_ranks, rank_bytes))) &&
        ddgi_same_faces(tris, count)) return s_ddgi_bvh_cached_slot;
    if (s_interp_mutex) SDL_LockMutex(s_interp_mutex);
    int bvh = -1;
    for (int i = 0; i < DDGI_FRAME_BANKS; ++i) {
        const int bank = (s_ddgi_bvh_next + i) % DDGI_FRAME_BANKS;
        if (!ddgi_retained_resource(DDGI_RETAIN_FRAME, bank, s_ddgi_bvh_stamps[bank])) { bvh = bank; break; }
    }
    if (bvh < 0) {
        if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
        return -1;
    }
    s_ddgi_bvh_next = (bvh + 1) % DDGI_FRAME_BANKS;
    s_ddgi_bvh_stamps[bvh] = 0;
    if (s_interp_draw_fence) gz_wait(0, s_interp_draw_fence);
    if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
    for (int i = 0; i < count; ++i) psx_ddgi_face_of(&s_ddgi_frame_faces[i], &tris[i], i);
    DdgiBvhBuild build = {s_ddgi_nodes, s_ddgi_frame_faces, 1};
    psx_ddgi_median_split(&build, 0, 0, count);
    if (!count) s_ddgi_nodes[0].count = -1;
    s_ddgi_node_count = build.node_count;
    for (int i = 0; i < count; ++i) {
        float *texel = s_ddgi_staging + (size_t)i * 5 * 4;
        const int index = s_ddgi_frame_faces[i].index;
        ddgi_pack_triangle(texel, &tris[index]);
        texel[15] = (float)(ranks ? ranks[index] : psx_ddgi_frame_rank(&tris[index], index));
    }
    if (count) ddgi_upload(s_ddgi_tris_tex[bvh], count * 5);
    if (override_count) {
        glBindTexture(GL_TEXTURE_2D, s_ddgi_tris_tex[bvh]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, DDGI_ROWS, 1024, (override_count + 2047) / 2048, GL_RGBA, GL_FLOAT, overrides);
    }
    psx_ddgi_pack_subtree(s_ddgi_staging, s_ddgi_nodes, 0, 0);
    ddgi_upload(s_ddgi_nodes_tex[bvh], s_ddgi_node_count * 2);
    if (wide_get_error() != GL_NO_ERROR) {
        s_ddgi_bvh_cached_count = -1;
        return -1;
    }
    s_ddgi_bvh_stamps[bvh] = ++s_ddgi_bvh_serial;
    if (!s_ddgi_bvh_cache) s_ddgi_bvh_cache = (GpuDdgiTriangle *)malloc(sizeof(GpuDdgiTriangle) * DDGI_MAX_TRIS);
    if (s_ddgi_bvh_cache) {
        if (count) memcpy(s_ddgi_bvh_cache, tris, (size_t)count * sizeof *tris);
        if (override_count && s_ddgi_bvh_cached_overrides) memcpy(s_ddgi_bvh_cached_overrides, overrides, override_bytes);
        if (ranks && s_ddgi_bvh_cached_ranks) memcpy(s_ddgi_bvh_cached_ranks, ranks, rank_bytes);
        s_ddgi_bvh_cached_count = (!override_count || s_ddgi_bvh_cached_overrides) && (!ranks || s_ddgi_bvh_cached_ranks) ? count : -1;
        s_ddgi_bvh_cached_slot = bvh;
        s_ddgi_bvh_cached_roster = roster;
        s_ddgi_bvh_cached_override_count = override_count;
    }
    return bvh;
}


/* Every face of the level's rooms as the game hands them over: a ray to the sun meets walls the frame did not draw. */
#define DDGI_LEVEL_TRIS GPU_DDGI_LEVEL_TRIS

static GpuDdgiTriangle *s_ddgi_level, *s_ddgi_level_incoming;
static DdgiBuildFace *s_ddgi_level_faces;
static DdgiNode *s_ddgi_level_nodes;
static float *s_ddgi_level_tri_staging, *s_ddgi_level_node_staging;
static GLuint s_ddgi_level_nodes_tex[2], s_ddgi_level_tris_tex[2];
static int s_ddgi_level_next, s_ddgi_level_built = -1, s_ddgi_level_node_count, s_ddgi_level_failed, s_ddgi_level_set_up;
static int s_ddgi_level_textures; /* 1 made, -1 could not be made */
/* The BVH is made on its own thread (11 ms for mission 2), the GL thread only uploads it. The rest is under the mutex. */
static SDL_Thread *s_ddgi_level_thread;
static SDL_mutex *s_ddgi_level_mutex;
static SDL_cond *s_ddgi_level_cond;
static int s_ddgi_level_run, s_ddgi_level_incoming_count = -1, s_ddgi_level_generation, s_ddgi_level_staged, s_ddgi_level_uploading;
static uint64_t s_ddgi_level_serial, s_ddgi_topology_version;
static uint64_t s_ddgi_source_revision, s_ddgi_incoming_revision, s_ddgi_consumed_revision;
static uint64_t s_ddgi_level_staged_source, s_ddgi_level_sources[2];
static int s_ddgi_source_count;
static uint64_t s_ddgi_level_retry_at;  /* under the staging mutex, a failed snapshot may be replaced */
static uint64_t s_ddgi_row_versions[DDGI_LEVEL_ROWS], s_ddgi_uploaded_rows[2], s_ddgi_uploaded_nodes[2];
static float s_ddgi_lamp_staging[DDGI_LAMP_GRID_ROWS * 1024 * 4];
static int s_ddgi_emitter_base, s_ddgi_emitter_bank[2], s_ddgi_incoming_mission;
static float s_ddgi_pad[2][4];
static DdgiBouncePath s_ddgi_paths[2][DDGI_BOUNCE_LIMIT];
static int s_ddgi_path_count[2];
static int s_ddgi_lamp_texels, s_ddgi_lamp_count[2];
static uint64_t s_ddgi_lamp_version, s_ddgi_uploaded_lamps[2];
static int s_ddgi_level_staged_faces, s_ddgi_level_staged_nodes, s_ddgi_level_staged_generation;
static int s_ddgi_level_made_count = -1, s_ddgi_level_made_generation = -1; /* the level thread's own */
static float s_ddgi_level_bounds[2][3]; /* GL thread: the uploaded level's box and its faces */
static uint64_t s_ddgi_level_revision;
static _Atomic uint64_t s_ddgi_level_stamps[2];
static int s_ddgi_level_faces_built;
/* The uploaded pose remains immutable while the level worker prepares a replacement. */
static GpuDdgiTriangle s_ddgi_baked_movers[DDGI_MAX_TRIS];
static int s_ddgi_baked_count;
/* What each face gives off: the game thread's, the one handed over, the level thread's. */
static float (*s_ddgi_level_emission_game)[3], (*s_ddgi_level_emission_incoming)[3], (*s_ddgi_level_emission)[3];
/* The sun the game asks for, toward it, w 1 when it asks: the game thread's, the one handed over, the level thread's. */
static float s_ddgi_sun_asked_game[4], s_ddgi_sun_asked_given[4], s_ddgi_sun_asked_incoming[4], s_ddgi_sun_asked[4];
static int s_ddgi_level_emission_fresh;            /* under the mutex: the faces handed over carry new emission */
static uint64_t s_ddgi_level_shape;                /* game thread: the corners the emission was read for */
static DdgiFit s_ddgi_fit_made, s_ddgi_fit_staged; /* the level thread's, the one left for the GL thread */
static DdgiFitWork s_ddgi_fit_work;
static int s_ddgi_fit_staged_fresh;

uint64_t gpu_ddgi_level_source_revision(void) { return s_ddgi_source_revision; }

static void ddgi_level_clear(void) {
    if (s_ddgi_level_mutex) SDL_LockMutex(s_ddgi_level_mutex);
    s_ddgi_level_incoming_count = -1;
    s_ddgi_level_staged = 0;
    s_ddgi_fit_staged_fresh = 0;
    s_ddgi_level_emission_fresh = 0;
    s_ddgi_level_shape = 0;
    s_ddgi_source_count = 0;
    s_ddgi_level_retry_at = 0;
    ++s_ddgi_level_generation;
    if (s_ddgi_level_mutex) {
        SDL_CondBroadcast(s_ddgi_level_cond);
        SDL_UnlockMutex(s_ddgi_level_mutex);
    }
}

static void ddgi_level_make(int count);

/* The faces handed over have the corners of the ones before, in their order: only materials changed. */
static int ddgi_level_same_shape(int count) {
    for (int i = 0; i < count; ++i)
        if (memcmp(s_ddgi_level[i].world, s_ddgi_level_incoming[i].world, sizeof s_ddgi_level[i].world)) return 0;
    return 1;
}

/* The BVH as it was, each face's texture packed anew: an animated texture's entry changes every frame. */
static int ddgi_level_repack(int count) {
    int roster_changed = 0;
    for (int i = 0; i < count; ++i) {
        float packed[20] = {0};
        ddgi_pack_triangle(packed, &s_ddgi_level[s_ddgi_level_faces[i].index]);
        float *old = s_ddgi_level_tri_staging + (size_t)i * 20;
        if (!memcmp(old, packed, sizeof packed)) continue;
        roster_changed |= old[3] != packed[3] || old[7] != packed[7] || old[11] != packed[11] ||
                          old[13] != packed[13] || old[14] != packed[14];
        memcpy(old, packed, sizeof packed);
        s_ddgi_row_versions[i * 5 / 1024] = s_ddgi_level_serial;
        s_ddgi_row_versions[(i * 5 + 4) / 1024] = s_ddgi_level_serial;
    }
    return roster_changed;
}

/* Waits for faces, makes their BVH into the staging and leaves it for the GL thread, unless the level changed meanwhile. */
static int ddgi_level_main(void *opaque) {
    (void)opaque;
    SDL_LockMutex(s_ddgi_level_mutex);
    for (;;) {
        while (s_ddgi_level_run && (s_ddgi_level_incoming_count < 0 || (s_ddgi_level_staged && !s_ddgi_level_retry_at) || s_ddgi_level_uploading))
            SDL_CondWait(s_ddgi_level_cond, s_ddgi_level_mutex);
        if (!s_ddgi_level_run) break;
        s_ddgi_level_staged = 0;
        s_ddgi_level_retry_at = 0;
        const uint64_t previous_revision = s_ddgi_consumed_revision;
        s_ddgi_consumed_revision = s_ddgi_incoming_revision;
        s_ddgi_incoming_revision = previous_revision;
        GpuDdgiTriangle *swap = s_ddgi_level;
        s_ddgi_level = s_ddgi_level_incoming;
        s_ddgi_level_incoming = swap;
        if (s_ddgi_level_emission_fresh) {
            float (*emission)[3] = s_ddgi_level_emission;
            s_ddgi_level_emission = s_ddgi_level_emission_incoming;
            s_ddgi_level_emission_incoming = emission;
            memcpy(s_ddgi_sun_asked, s_ddgi_sun_asked_incoming, sizeof s_ddgi_sun_asked);
            s_ddgi_level_emission_fresh = 0;
        }
        const int count = s_ddgi_level_incoming_count, generation = s_ddgi_level_generation;
        const int mission = s_ddgi_incoming_mission;
        s_ddgi_level_incoming_count = -1;
        /* Under the lock: the next hand-over is copied into the faces before. */
        const int same = count > 0 && count == s_ddgi_level_made_count && generation == s_ddgi_level_made_generation &&
                         (previous_revision == s_ddgi_consumed_revision || ddgi_level_same_shape(count));
        const uint64_t live_roster = s_ddgi_roster_live_version;
        SDL_UnlockMutex(s_ddgi_level_mutex);
        const uint64_t began = SDL_GetPerformanceCounter();
        ++s_ddgi_level_serial;
        if (same) {
            if (ddgi_level_repack(count)) ++s_ddgi_roster_version;
        } else {
            ddgi_level_make(count);
            ++s_ddgi_roster_version;
        }
        if (live_roster != s_ddgi_roster_version && s_ddgi_roster_staged_version != s_ddgi_roster_version) {
            if (psx_ddgi_static_roster_begin(&s_ddgi_roster_staged, count))
                for (int i = 0; i < count; ++i)
                    psx_ddgi_static_roster_add(&s_ddgi_roster_staged, i, &s_ddgi_level[s_ddgi_level_faces[i].index]);
            s_ddgi_roster_staged_version = s_ddgi_roster_version;
        }
        s_ddgi_level_made_count = count;
        s_ddgi_level_made_generation = generation;
        const uint64_t made = SDL_GetPerformanceCounter();
        /* A new shape: the lamps, their powers and the sun fitted to the faces' baked light. */
        const int fitted = count > 0 && !same;
        const char *dump = getenv("PSX_DDGI_LEVEL_DUMP");
        if (fitted && dump) {
            FILE *file = fopen(dump, "wb");
            if (file) {
                fwrite(&count, sizeof count, 1, file);
                fwrite(s_ddgi_level, sizeof(GpuDdgiTriangle), (size_t)count, file);
                fwrite(s_ddgi_level_emission, sizeof(float) * 3, (size_t)count, file);
                fclose(file);
            }
        }
        if (fitted) {
            s_ddgi_fit_made.emitting = psx_ddgi_cluster_lamps(s_ddgi_level, (const float (*)[3])s_ddgi_level_emission, count,
                                                              DDGI_FRONT, s_ddgi_fit_made.lamp, 16);
            s_ddgi_fit_made.lamps = s_ddgi_fit_made.emitting +
                                    psx_ddgi_hot_lamps(s_ddgi_level_nodes, s_ddgi_level_faces, s_ddgi_level, count, DDGI_FRONT,
                                                       s_ddgi_fit_made.lamp + s_ddgi_fit_made.emitting,
                                                       DDGI_FIT_LAMPS - s_ddgi_fit_made.emitting);
            psx_ddgi_fit_level(s_ddgi_level_nodes, s_ddgi_level_faces, s_ddgi_level, count, DDGI_FRONT,
                               s_ddgi_sun_asked[3] > -0.5f, s_ddgi_sun_asked[3] > 0.5f ? s_ddgi_sun_asked : NULL, &s_ddgi_fit_made,
                               &s_ddgi_fit_work);
            s_ddgi_lamp_texels = psx_ddgi_pack_lamp_grid(s_ddgi_lamp_staging, DDGI_LAMP_GRID_ROWS * 1024, &s_ddgi_fit_made);
            /* A full grid keeps the fitted lamps and the original texture allocation. */
            const int extra = s_ddgi_lamp_texels > 0 ? psx_ddgi_pack_emitters(s_ddgi_lamp_staging + s_ddgi_lamp_texels * 4,
                DDGI_LAMP_GRID_ROWS * 1024 - s_ddgi_lamp_texels, s_ddgi_level, (const float (*)[3])s_ddgi_level_emission,
                count, mission, s_ddgi_level_nodes, s_ddgi_level_faces) : 0;
            s_ddgi_emitter_base = extra ? s_ddgi_lamp_texels : 0;
            s_ddgi_lamp_texels += extra;
            s_ddgi_lamp_texels = psx_ddgi_append_lamp_weights(s_ddgi_lamp_staging, s_ddgi_lamp_texels, DDGI_LAMP_GRID_ROWS * 1024);
            if (getenv("PSX_DDGI") && extra)
                fprintf(stderr, "lighting: %d luminous surfaces in %d texels\n", (int)s_ddgi_lamp_staging[4*s_ddgi_emitter_base+3], extra);
            const int padding = (1024 - s_ddgi_lamp_texels % 1024) % 1024;
            memset(s_ddgi_lamp_staging + s_ddgi_lamp_texels * 4, 0, (size_t)padding * 4 * sizeof(float));
            ++s_ddgi_lamp_version;
        }
        if (getenv("PSX_DDGI")) {
            const double tick = 1000.0 / (double)SDL_GetPerformanceFrequency();
            fprintf(stderr, "ddgi level: %d faces, %d nodes, %s in %.2f ms\n", count, s_ddgi_level_node_count,
                    same ? "materials repacked" : "made", (double)(made - began) * tick);
            if (fitted) {
                fprintf(stderr, "lighting: %d fitted lamps, local cells %d x %d x %d, %d texels\n",
                        (int)s_ddgi_lamp_staging[1], (int)s_ddgi_lamp_staging[8], (int)s_ddgi_lamp_staging[9],
                        (int)s_ddgi_lamp_staging[10], s_ddgi_lamp_texels);
                fprintf(stderr, "ddgi fit: %d lamps over %d faces in %.1f ms, ambient %.4f sun %.4f toward %.2f %.2f %.2f (alone %.3f), %d emitting, "
                        "explains %.3f of the variance\n",
                        s_ddgi_fit_made.lamps, s_ddgi_fit_made.samples, (double)(SDL_GetPerformanceCounter() - made) * tick,
                        s_ddgi_fit_made.ambient, s_ddgi_fit_made.sun, s_ddgi_fit_made.sun_dir[0], s_ddgi_fit_made.sun_dir[1],
                        s_ddgi_fit_made.sun_dir[2], s_ddgi_fit_made.sun_gain, s_ddgi_fit_made.emitting,
                        s_ddgi_fit_made.variance > 0.0 ? 1.0 - s_ddgi_fit_made.residual / s_ddgi_fit_made.variance : 0.0);
                for (int k = 0; k < s_ddgi_fit_made.lamps; ++k)
                    if (s_ddgi_fit_made.lamp[k].power > 0.0f)
                        fprintf(stderr, "ddgi fit: lamp %d at %.0f %.0f %.0f size %.0f power %.0f\n", k, s_ddgi_fit_made.lamp[k].position[0],
                                s_ddgi_fit_made.lamp[k].position[1], s_ddgi_fit_made.lamp[k].position[2], s_ddgi_fit_made.lamp[k].size,
                                s_ddgi_fit_made.lamp[k].power);
            }
        }
        SDL_LockMutex(s_ddgi_level_mutex);
        if (generation == s_ddgi_level_generation) {
            if (fitted) {
                s_ddgi_fit_staged = s_ddgi_fit_made;
                s_ddgi_fit_staged_fresh = 1;
            }
            s_ddgi_level_staged = 1;
            s_ddgi_level_staged_faces = count;
            s_ddgi_level_staged_nodes = count ? s_ddgi_level_node_count : 0;
            s_ddgi_level_staged_generation = generation;
            s_ddgi_level_staged_source = s_ddgi_consumed_revision;
        }
    }
    SDL_UnlockMutex(s_ddgi_level_mutex);
    return 0;
}

static void ddgi_level_stop(void) {
    if (s_ddgi_level_thread) {
        SDL_LockMutex(s_ddgi_level_mutex);
        s_ddgi_level_run = 0;
        SDL_CondBroadcast(s_ddgi_level_cond);
        SDL_UnlockMutex(s_ddgi_level_mutex);
        SDL_WaitThread(s_ddgi_level_thread, NULL);
        s_ddgi_level_thread = NULL;
    }
    psx_ddgi_static_roster_free(&s_ddgi_roster_staged);
    psx_ddgi_static_roster_free(&s_ddgi_roster_live);
    s_ddgi_roster_version = s_ddgi_roster_staged_version = s_ddgi_roster_live_version = 0;
    free(s_ddgi_partition_tris);
    free(s_ddgi_partition_matches);
    free(s_ddgi_partition_ranks);
    free(s_ddgi_bvh_cached_ranks);
    free(s_ddgi_partition_overrides);
    free(s_ddgi_bvh_cached_overrides);
    s_ddgi_partition_tris = NULL;
    s_ddgi_partition_matches = NULL;
    s_ddgi_partition_ranks = s_ddgi_bvh_cached_ranks = NULL;
    s_ddgi_partition_overrides = s_ddgi_bvh_cached_overrides = NULL;
    s_ddgi_partition_allocated = 0;
    s_ddgi_bvh_cached_count = -1;
}

/* Memory and the thread, made by the first hand-over. */
static int ddgi_level_start(void) {
    if (s_ddgi_level_set_up) return 1;
    if (s_ddgi_level_failed) return 0;
    s_ddgi_level_mutex = SDL_CreateMutex();
    s_ddgi_level_cond = SDL_CreateCond();
    s_ddgi_level = (GpuDdgiTriangle *)malloc(sizeof(GpuDdgiTriangle) * DDGI_LEVEL_TRIS);
    s_ddgi_level_incoming = (GpuDdgiTriangle *)malloc(sizeof(GpuDdgiTriangle) * DDGI_LEVEL_TRIS);
    s_ddgi_level_faces = (DdgiBuildFace *)malloc(sizeof(DdgiBuildFace) * DDGI_LEVEL_TRIS);
    s_ddgi_level_nodes = (DdgiNode *)malloc(sizeof(DdgiNode) * 2 * DDGI_LEVEL_TRIS);
    s_ddgi_level_tri_staging = (float *)malloc(sizeof(float) * 4 * 1024 * DDGI_LEVEL_ROWS);
    s_ddgi_level_node_staging = (float *)malloc(sizeof(float) * 4 * 1024 * DDGI_LEVEL_ROWS);
    s_ddgi_level_emission_game = (float (*)[3])calloc(DDGI_LEVEL_TRIS, sizeof(float) * 3);
    s_ddgi_level_emission_incoming = (float (*)[3])calloc(DDGI_LEVEL_TRIS, sizeof(float) * 3);
    s_ddgi_level_emission = (float (*)[3])calloc(DDGI_LEVEL_TRIS, sizeof(float) * 3);
    if (s_ddgi_level_mutex && s_ddgi_level_cond && s_ddgi_level && s_ddgi_level_incoming && s_ddgi_level_faces &&
        s_ddgi_level_nodes && s_ddgi_level_tri_staging && s_ddgi_level_node_staging && s_ddgi_level_emission_game &&
        s_ddgi_level_emission_incoming && s_ddgi_level_emission) {
        s_ddgi_level_run = 1;
        s_ddgi_level_thread = SDL_CreateThread(ddgi_level_main, "psx-gl-level", NULL);
    }
    if (!s_ddgi_level_thread) {
        fprintf(stdout, "psxrecomp: GL probe lighting has no room or thread for the level's faces, the sun sees only the frame\n");
        s_ddgi_level_run = 0;
        s_ddgi_level_failed = 1;
        return 0;
    }
    s_ddgi_level_set_up = 1;
    return 1;
}

/* Game thread: the faces are copied, the level thread makes their BVH. 0 when they could not be taken. */
static int ddgi_submit_level(const GpuDdgiTriangle *tris, int count, int material_update) {
    if (count < 0 || (!tris && count)) return 0;
    if (count > DDGI_LEVEL_TRIS) {
        fprintf(stdout, "psxrecomp: GL probe lighting got a level of %d faces, more than %d, the sun sees only the frame\n", count,
                DDGI_LEVEL_TRIS);
        return 0;
    }
    if (!ddgi_level_start()) return 0;
    uint64_t shape = 1469598103934665603ull ^ (uint64_t)count;
    material_update = material_update && count > 0 && count == s_ddgi_source_count;
    if (material_update) shape = s_ddgi_level_shape;
    else for (int i = 0; i < count; ++i) {
        uint32_t bits[9];
        memcpy(bits, tris[i].world, sizeof bits);
        for (int k = 0; k < 9; ++k) shape = (shape ^ bits[k]) * 1099511628211ull;
    }
    /* VRAM is the game thread's: a lamp's texels are read here, only when the corners change. A sun asked anew fits again. */
    const int fresh = shape != s_ddgi_level_shape || memcmp(s_ddgi_sun_asked_game, s_ddgi_sun_asked_given, sizeof s_ddgi_sun_asked_given);
    memcpy(s_ddgi_sun_asked_given, s_ddgi_sun_asked_game, sizeof s_ddgi_sun_asked_given);
    if (fresh) gpu_ddgi_level_emission(tris, count, s_ddgi_level_emission_game);
    s_ddgi_level_shape = shape;
    SDL_LockMutex(s_ddgi_level_mutex);
    if (!material_update) ++s_ddgi_source_revision;
    if (material_update && s_ddgi_incoming_revision == s_ddgi_source_revision) {
        const size_t bytes = sizeof(GpuDdgiTriangle) - offsetof(GpuDdgiTriangle, uv);
        for (int i = 0; i < count; ++i) {
            uint8_t *dst = (uint8_t *)&s_ddgi_level_incoming[i] + offsetof(GpuDdgiTriangle, uv);
            const uint8_t *src = (const uint8_t *)&tris[i] + offsetof(GpuDdgiTriangle, uv);
            if (memcmp(dst, src, bytes)) memcpy(dst, src, bytes);
        }
    } else if (count) memcpy(s_ddgi_level_incoming, tris, sizeof(GpuDdgiTriangle) * (size_t)count);
    s_ddgi_incoming_revision = s_ddgi_source_revision;
    s_ddgi_source_count = count;
    if (fresh) {
        if (count) memcpy(s_ddgi_level_emission_incoming, s_ddgi_level_emission_game, sizeof(float) * 3 * (size_t)count);
        memcpy(s_ddgi_sun_asked_incoming, s_ddgi_sun_asked_game, sizeof s_ddgi_sun_asked_incoming);
        s_ddgi_level_emission_fresh = 1;
    }
    s_ddgi_incoming_mission = s_ddgi_mission_game;
    s_ddgi_level_incoming_count = count;
    SDL_CondBroadcast(s_ddgi_level_cond);
    SDL_UnlockMutex(s_ddgi_level_mutex);
    return 1;
}

int gpu_ddgi_set_level(const GpuDdgiTriangle *tris, int count) { return ddgi_submit_level(tris, count, 0); }

int gpu_ddgi_set_level_materials(const GpuDdgiTriangle *tris, int count) { return ddgi_submit_level(tris, count, 1); }

/* The level thread: the BVH of the first count faces of s_ddgi_level, packed into the two stagings. */
static void ddgi_level_make(int count) {
    const int kept = count;
    s_ddgi_topology_version = s_ddgi_level_serial;
    if (!kept) return;
    for (int i = 0; i < kept; ++i) psx_ddgi_face_of(&s_ddgi_level_faces[i], &s_ddgi_level[i], i);
    DdgiBvhBuild build = {s_ddgi_level_nodes, s_ddgi_level_faces, 1};
    psx_ddgi_sah_split(&build, 0, 0, kept, 0);
    s_ddgi_level_node_count = build.node_count;
    const int tri_rows = (kept * 5 + 1023) / 1024, node_rows = (s_ddgi_level_node_count * 2 + 1023) / 1024;
    for (int row = 0; row < tri_rows; ++row) s_ddgi_row_versions[row] = s_ddgi_level_serial;
    memset(s_ddgi_level_tri_staging, 0, sizeof(float) * 4 * 1024 * (size_t)tri_rows);
    for (int i = 0; i < kept; ++i)
        ddgi_pack_triangle(s_ddgi_level_tri_staging + (size_t)i * 5 * 4, &s_ddgi_level[s_ddgi_level_faces[i].index]);
    memset(s_ddgi_level_node_staging, 0, sizeof(float) * 4 * 1024 * (size_t)node_rows);
    psx_ddgi_pack_subtree(s_ddgi_level_node_staging, s_ddgi_level_nodes, 0, 0);
}

/* Uploads a BVH the level thread made. The BVH being read by the other context is never the one written. */
static void ddgi_level_update(void) {
    if (!s_ddgi_level_set_up || s_ddgi_level_textures < 0) return;
    if (!s_ddgi_level_textures) {
        memset(s_ddgi_uploaded_nodes, 0, sizeof s_ddgi_uploaded_nodes);
        memset(s_ddgi_uploaded_rows, 0, sizeof s_ddgi_uploaded_rows);
        memset(s_ddgi_uploaded_lamps, 0, sizeof s_ddgi_uploaded_lamps);
        for (int i = 0; i < 2; ++i) {
            s_ddgi_level_nodes_tex[i] = make_tex(DDGI_GL_RGBA32F, 1024, DDGI_LEVEL_ROWS, GL_RGBA, GL_FLOAT);
            s_ddgi_level_tris_tex[i] = make_tex(DDGI_GL_RGBA32F, 1024, DDGI_LEVEL_ROWS + DDGI_LAMP_GRID_ROWS, GL_RGBA, GL_FLOAT);
        }
        s_ddgi_level_textures = s_ddgi_level_nodes_tex[0] && s_ddgi_level_nodes_tex[1] && s_ddgi_level_tris_tex[0] &&
                                s_ddgi_level_tris_tex[1] ? 1 : -1;
        if (s_ddgi_level_textures < 0) {
            fprintf(stdout, "psxrecomp: GL probe lighting has no textures for the level's faces, the sun sees only the frame\n");
            return;
        }
    }
    SDL_LockMutex(s_ddgi_level_mutex);
    if (s_ddgi_level_retry_at && (s_ddgi_level_incoming_count >= 0 || SDL_GetPerformanceCounter() < s_ddgi_level_retry_at)) {
        SDL_UnlockMutex(s_ddgi_level_mutex);
        return;
    }
    const int staged = s_ddgi_level_staged, faces = s_ddgi_level_staged_faces, nodes = s_ddgi_level_staged_nodes,
              generation = s_ddgi_level_staged_generation, fit = staged && s_ddgi_fit_staged_fresh;
    const uint64_t source_revision = s_ddgi_level_staged_source;
    static DdgiFit taken;
    if (fit) taken = s_ddgi_fit_staged;
    if (staged) s_ddgi_fit_staged_fresh = 0;
    s_ddgi_level_uploading = staged;
    s_ddgi_level_staged = 0;
    SDL_UnlockMutex(s_ddgi_level_mutex);
    if (!staged) return;
    const int target = s_ddgi_level_next;
    if (faces) {
        if (s_interp_mutex) SDL_LockMutex(s_interp_mutex);
        if (ddgi_retained_resource(DDGI_RETAIN_LEVEL, target, s_ddgi_level_stamps[target])) {
            if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
            SDL_LockMutex(s_ddgi_level_mutex);
            if (generation == s_ddgi_level_generation) {
                s_ddgi_level_staged = 1;
                if (fit) s_ddgi_fit_staged_fresh = 1;
            }
            s_ddgi_level_uploading = 0;
            SDL_CondBroadcast(s_ddgi_level_cond);
            SDL_UnlockMutex(s_ddgi_level_mutex);
            return;
        }
        s_ddgi_level_stamps[target] = 0;
        if (s_interp_draw_fence) gz_wait(0, s_interp_draw_fence);
        if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
        glBindTexture(GL_TEXTURE_2D, s_ddgi_level_tris_tex[target]);
        const int rows = (faces * 5 + 1023) / 1024;
        for (int row = 0; row < rows;) {
            if (s_ddgi_row_versions[row] <= s_ddgi_uploaded_rows[target]) { ++row; continue; }
            const int start = row++;
            while (row < rows && s_ddgi_row_versions[row] > s_ddgi_uploaded_rows[target]) ++row;
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, start, 1024, row - start, GL_RGBA, GL_FLOAT,
                            s_ddgi_level_tri_staging + (size_t)start * 1024 * 4);
        }
        if (s_ddgi_uploaded_lamps[target] != s_ddgi_lamp_version)
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, DDGI_LEVEL_ROWS, 1024, (s_ddgi_lamp_texels + 1023) / 1024, GL_RGBA, GL_FLOAT,
                            s_ddgi_lamp_staging);
        if (s_ddgi_uploaded_nodes[target] != s_ddgi_topology_version) {
            glBindTexture(GL_TEXTURE_2D, s_ddgi_level_nodes_tex[target]);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1024, (nodes * 2 + 1023) / 1024, GL_RGBA, GL_FLOAT, s_ddgi_level_node_staging);
        }
        if (!wide_transfer_succeeded()) {
            s_ddgi_uploaded_rows[target] = s_ddgi_uploaded_nodes[target] = s_ddgi_uploaded_lamps[target] = 0;
            SDL_LockMutex(s_ddgi_level_mutex);
            if (generation == s_ddgi_level_generation) {
                s_ddgi_level_staged = 1;
                s_ddgi_level_retry_at = SDL_GetPerformanceCounter() + SDL_GetPerformanceFrequency() / 4u + 1u;
                /* A same-shape successor reuses this fit even if its predecessor never reached GL. */
                if (fit) s_ddgi_fit_staged_fresh = 1;
            }
            s_ddgi_level_uploading = 0;
            SDL_CondBroadcast(s_ddgi_level_cond);
            SDL_UnlockMutex(s_ddgi_level_mutex);
            return;
        }
        s_ddgi_baked_count = 0;
        for (int i = 0; i < faces; ++i) {
            if (!(s_ddgi_level[i].flags & GPU_DDGI_TRI_MOVING)) continue;
            if (s_ddgi_baked_count == DDGI_MAX_TRIS) { s_ddgi_baked_count = -1; break; }
            s_ddgi_baked_movers[s_ddgi_baked_count++] = s_ddgi_level[i];
        }
        s_ddgi_uploaded_rows[target] = s_ddgi_level_serial;
        s_ddgi_uploaded_nodes[target] = s_ddgi_topology_version;
        s_ddgi_uploaded_lamps[target] = s_ddgi_lamp_version;
        s_ddgi_lamp_count[target] = (int)s_ddgi_lamp_staging[1];
        s_ddgi_emitter_bank[target] = s_ddgi_emitter_base;
        memset(s_ddgi_pad[target],0,sizeof s_ddgi_pad[target]);
        if (s_ddgi_emitter_base) {
            const int sources = (int)s_ddgi_lamp_staging[4*s_ddgi_emitter_base+3];
            for (int i = 0; i < sources; ++i) {
                const int texel = s_ddgi_emitter_base + 2 + i*DDGI_EMITTER_STRIDE;
                const float *source = s_ddgi_lamp_staging + 4*texel;
                if (source[7] != DDGI_PORTAL) continue;
                memcpy(s_ddgi_pad[target],source,3*sizeof(float));
                s_ddgi_pad[target][3] = (float)(texel+2);
                break;
            }
        }
        s_ddgi_path_count[target] = psx_ddgi_bounce_paths(s_ddgi_paths[target],
            s_ddgi_emitter_base ? s_ddgi_lamp_staging + 4*s_ddgi_emitter_base : NULL);
    }
    SDL_LockMutex(s_ddgi_level_mutex);
    /* A level change while uploading leaves this BVH unused, a level of no faces leaves none. */
    if (generation == s_ddgi_level_generation) {
        if (faces) {
            for (int a = 0; a < 3; ++a) {
                s_ddgi_level_bounds[0][a] = s_ddgi_level_node_staging[a];
                s_ddgi_level_bounds[1][a] = s_ddgi_level_node_staging[4 + a];
            }
            s_ddgi_level_faces_built = faces;
            ++s_ddgi_level_revision;
            s_ddgi_level_stamps[target] = s_ddgi_level_revision;
            s_ddgi_level_sources[target] = source_revision;
            if (s_ddgi_version_diag)
                fprintf(stderr, "level published: %llu bank %d source %llu\n", (unsigned long long)s_ddgi_level_revision, target,
                        (unsigned long long)source_revision);
            if (s_ddgi_roster_live_version != s_ddgi_roster_version) {
                DdgiStaticRoster previous = s_ddgi_roster_live;
                s_ddgi_roster_live = s_ddgi_roster_staged;
                s_ddgi_roster_staged = previous;
                s_ddgi_roster_staged_version = s_ddgi_roster_live_version;
                s_ddgi_roster_live_version = s_ddgi_roster_version;
            }
        }
        s_ddgi_level_retry_at = 0;
        s_ddgi_level_built = faces ? target : -1;
        if (faces) s_ddgi_level_next ^= 1;
        if (faces && fit) {
            s_ddgi_fit_now = taken;
            s_ddgi_sun_found = taken.sun > 0.0f;
            ssao_mode();
        }
    }
    s_ddgi_level_uploading = 0;
    SDL_CondBroadcast(s_ddgi_level_cond);
    SDL_UnlockMutex(s_ddgi_level_mutex);
}

/* The sun's map: the level's faces drawn from the sun into a depth map, once for each level and sun. */
#define DDGI_SUNMAP 2048
static const char *DDGI_SUNMAP_VS =
    "#version 330\n"
    "uniform sampler2D u_tris;\n"
    "uniform vec4 u_row0, u_row1, u_row2;\n"
    "out vec2 v_uv; flat out ivec3 v_mat;\n"
    "void main(){ int tri = gl_VertexID / 3, i = tri*5 + gl_VertexID - tri*3, m = tri*5 + 3;\n"
    "  vec4 t = texelFetch(u_tris, ivec2(i & 1023, i >> 10), 0); vec3 p = t.xyz; int word = int(t.w);\n"
    "  v_uv = vec2(float(word & 255), float((word >> 8) & 255)) + 0.5;\n"
    "  v_mat = ivec3(texelFetch(u_tris, ivec2(m & 1023, m >> 10), 0).xyz);\n"
    "  vec3 q = vec3(dot(u_row0.xyz, p) + u_row0.w, dot(u_row1.xyz, p) + u_row1.w, dot(u_row2.xyz, p) + u_row2.w);\n"
    "  gl_Position = vec4(q*2.0 - 1.0, 1.0); }\n";
/* A transparent texel lets the light through, as the rays have it: the game's sky shows through a ceiling of them. */
static const char *DDGI_SUNMAP_FS =
    "#version 330\n" DDGI_GLSL_BVH
    "in vec2 v_uv; flat in ivec3 v_mat;\n"
    "void main(){ int raw = (v_mat.z & 1) != 0 ? texel(v_uv, v_mat.y, v_mat.x) : 0x8000;\n"
    "  if (raw == 0 || ((v_mat.z & 2) != 0 && (raw & 0x8000) != 0)) discard; }\n";
/* One y layer of the air volume round the camera, at points jittered inside their cells: the lamps' light a point of air gets,
 * blended with the last game frame's where the volume held the point, and the shots' apart. */
static const char *DDGI_AIR_FS =
    "#version 330\n" DDGI_GLSL_BVH DDGI_GLSL_FITTED
    "#define LAMPS " DDGI_STR(GPU_DDGI_RENDER_LAMPS) "\n#define AIR_W " DDGI_STR(DDGI_AIR_W) "\n#define AIR_H " DDGI_STR(DDGI_AIR_H) "\n#define AIR_D " DDGI_STR(DDGI_AIR_D) "\n"
    "layout(location = 0) out vec4 frag;\n"
    "layout(location = 1) out vec4 shot;  /* the shots' light, kept apart: no history, they move fast */\n"
    "uniform sampler2D u_was;\n"
    "/* The air atlas: layer y of the volume at x + y*AIR_W; c in cells, centres at .5. Two taps, x kept off the tiles' edges. */\n"
    "vec4 air_fetch(sampler2D t, vec3 c){\n"
    "  c = clamp(c, vec3(0.5), vec3(AIR_W, AIR_H, AIR_D) - 0.5);\n"
    "  float l0 = floor(c.y - 0.5), f = c.y - 0.5 - l0, l1 = min(l0 + 1.0, float(AIR_H) - 1.0);\n"
    "  vec2 size = vec2(float(AIR_W*AIR_H), float(AIR_D));\n"
    "  return mix(texture(t, vec2(c.x + l0*float(AIR_W), c.z)/size), texture(t, vec2(c.x + l1*float(AIR_W), c.z)/size), f); }\n"
    "uint mixed(uint x){ x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16; return x; }\n"
    "uniform vec4 u_box, u_was_box;  /* the corner and cell of this volume and of the last one, w 0 for none */\n"
    "uniform vec4 u_layer;  /* -, the jitter across, up and along in cells */\n"
    "uniform vec4 u_box2;   /* the frame's number, for the lamps' picks */\n"
    "uniform vec4 u_lamp[LAMPS*3], u_aircount;  /* the lamps as the lamp pass has them; their count, lamps' strength, -, shots' */\n"
    "void main(){\n"
    "  ivec3 at = ivec3(int(gl_FragCoord.x) % AIR_W, int(gl_FragCoord.x) / AIR_W, int(gl_FragCoord.y));\n"
    "  vec3 w = u_box.xyz + (vec3(at) + 0.5 + u_layer.yzw)*u_box.w;\n"
    "  /* The level's lamps: one a frame, picked by how much it gives here, tested against the faces and weighed by the whole;\n"
    "     the history averages the picks into the sum, so a lamp past a wall gives nothing. The shots: each, every frame. */\n"
    "  vec3 lamps = vec3(0.0), shots = vec3(0.0);\n"
    "  for (int i = 0; i < int(u_aircount.x); ++i) {\n"
    "    vec4 a = u_lamp[3*i], b = u_lamp[3*i + 1], c = u_lamp[3*i + 2];\n"
    "    vec3 l = a.xyz - w; float d2 = dot(l, l), lum = max(dot(b.rgb, vec3(0.2126, 0.7152, 0.0722)), 1e-3);\n"
    "    float dist = sqrt(d2); if (c.w >= 0.0 || dist >= a.w || u_aircount.w <= 0.0) continue;\n"
    "    float x = dist/a.w, r = dist/(0.35*a.w), fall = (1.0 - x*x)*(1.0 - x*x)/(1.0 + r*r);\n"
    "    float best = dist - 8.0, hu, hv;\n"
    "    if (dist > 40.0 && (bvh_hit(w, l/dist, 2.0, best, hu, hv, true, true) >= 0 ||\n"
    "        (u_level.w > 1.5 && matched_hit(w, l/dist, 2.0, best, hu, hv) >= 0))) continue;\n"
    "    shots += b.rgb/lum*(u_aircount.w*(b.w/(b.w + 20000.0))*2.0*(-c.w)*fall); }\n"
    "  if (u_aircount.y > 0.0) {\n"
    "    uint seed = uint(at.x) + 128U*(uint(at.y) + 32U*(uint(at.z) + 128U*uint(u_box2.x)));\n"
    "    ivec3 list = fitted_list(w); int picked = -1; float total = 0.0, distance = 0.0; vec3 direction = vec3(0.0);\n"
    "    for (int i = 0; i < list.y; ++i) {\n"
    "      int base = fitted_base(int(fitted_entry(list,i).x)); vec4 a; vec3 l; float dist;\n"
    "      float give = fitted_give(base, w, vec3(0.0), true, a, l, dist); if (give <= 0.0) continue; total += give;\n"
    "      float pick = float(mixed(seed+2654435761U*uint(i))&0xffffffU)/16777216.0;\n"
    "      if (pick*total < give) { picked = base; direction = l; distance = dist; } }\n"
    "    if (picked >= 0) { float best = distance*0.95 - 16.0, hu, hv;\n"
    "      bool hidden = distance > 40.0 && (bvh_hit(w, direction, 2.0, best, hu, hv, true, true) >= 0 ||\n"
    "                                          level_hit(w, direction, 2.0, best, hu, hv, true, true) >= 0);\n"
    "      vec3 colour = fitted_at(picked+2).rgb;\n"
    "      if (!hidden) lamps = colour/max(dot(colour, vec3(0.2126, 0.7152, 0.0722)), 1e-3)*(u_aircount.y*total); } }\n"
    "  vec4 now = vec4(lamps, 0.0);\n"
    "  shot = vec4(shots, 0.0);\n"
    "  vec3 was = (u_box.xyz + (vec3(at) + 0.5)*u_box.w - u_was_box.xyz)/max(u_was_box.w, 1.0);  /* the cell's centre: no resampling blur */\n"
    "  if (u_was_box.w > 0.0 && all(greaterThanEqual(was, vec3(0.0))) && all(lessThanEqual(was, vec3(AIR_W, AIR_H, AIR_D))))\n"
    "    now = mix(air_fetch(u_was, was), now, 0.1);\n"
    "  frag = now; }\n";
static GLuint s_ddgi_sunmap_prog;
static GLint s_ddgi_sunmap_tris = -1, s_ddgi_sunmap_vram = -1, s_ddgi_sunmap_row[3] = {-1, -1, -1};
/* Map 0 looks from the sun. Two optional detail tiles let a held frame read its own patch of sky. */
#define DDGI_SKY_TILE 1024
#define DDGI_SKY_MAPS 5
#define DDGI_SUN_DETAIL (1 + DDGI_SKY_MAPS)
#define DDGI_SUN_DETAIL_LAST (DDGI_SUN_DETAIL + 1)
#define DDGI_ATLAS_LAYOUT (3 * (DDGI_SKY_MAPS + 2))
#define DDGI_ATLAS_UNIFORMS (DDGI_ATLAS_LAYOUT + 2)
#define DDGI_DETAIL_SPAN 8192.0f
#define DDGI_DETAIL_STEP 2048.0f
#define DDGI_MAP_COUNT (1 + DDGI_SUN_DETAIL_LAST)
typedef struct {
    GLuint texture[2], framebuffer[2];
    float rows[DDGI_MAP_COUNT][3][4]; /* across, up and depth, each 0..1 */
    float key[DDGI_MAP_COUNT][7];    /* direction, level slot, face count and detail centre */
    uint64_t revision[DDGI_MAP_COUNT], detail_stamp[2], retry_after, detail_retry_after;
    int ready[DDGI_MAP_COUNT], sky_tiles, detail_unsupported, detail_latest;
} DdgiSunMaps;
/* A held frame keeps the maps of its level revision while the render context writes the next one. */
static DdgiSunMaps s_ddgi_sun_maps[2] = {{.detail_latest = DDGI_SUN_DETAIL_LAST}, {.detail_latest = DDGI_SUN_DETAIL_LAST}};
static int s_ddgi_sun_set, s_ddgi_sunmap_failed;
static uint64_t s_ddgi_detail_serial;
static float s_ddgi_sun_light = 0.30f, s_ddgi_sun_shade = 0.4f; /* prototype: how much brighter in sun, darker in shade */

static int ddgi_sunmap_target(DdgiSunMaps *set, int atlas, int tiles) {
    const int size = atlas ? DDGI_SKY_TILE : DDGI_SUNMAP;
    const GLuint texture = depth_stencil_texture(size * tiles, size);
    GLuint fbo = 0;
    if (texture) p_glGenFramebuffers(1, &fbo);
    if (fbo) {
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, fbo);
        p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, texture, 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        if (p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER) == PSXGL_FRAMEBUFFER_COMPLETE) {
            if (set->framebuffer[atlas]) p_glDeleteFramebuffers(1, &set->framebuffer[atlas]);
            if (set->texture[atlas]) glDeleteTextures(1, &set->texture[atlas]);
            set->framebuffer[atlas] = fbo;
            set->texture[atlas] = texture;
            if (atlas) {
                set->sky_tiles = tiles;
                for (int m = 1; m <= DDGI_SUN_DETAIL_LAST; ++m) set->ready[m] = 0;
            }
            return 1;
        }
        p_glDeleteFramebuffers(1, &fbo);
    }
    if (texture) glDeleteTextures(1, &texture);
    return 0;
}

static void ddgi_reserve_sun_detail(DdgiSunMaps *set) {
    if (set->sky_tiles == DDGI_SUN_DETAIL_LAST || set->detail_unsupported) return;
    if (set->detail_retry_after && SDL_GetPerformanceCounter() < set->detail_retry_after) return;
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    if (limit < DDGI_SKY_TILE * DDGI_SUN_DETAIL_LAST) {
        set->detail_unsupported = 1;
        return;
    }
    if (s_interp_mutex) SDL_LockMutex(s_interp_mutex);
    if (s_interp_draw_fence) gz_wait(0, s_interp_draw_fence);
    if (ddgi_sunmap_target(set, 1, DDGI_SUN_DETAIL_LAST))
        set->detail_retry_after = 0;
    else
        set->detail_retry_after = SDL_GetPerformanceCounter() + SDL_GetPerformanceFrequency();
    if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
}

static int ddgi_sunmap_matches(const DdgiSunMaps *set, int map, const float *key, size_t size) {
    return set->ready[map] && set->revision[map] == s_ddgi_level_revision &&
           !memcmp(set->key[map], key, size);
}

/* Draws map m of the level's faces seen along -toward (toward points at the sun or the sky). */
static int ddgi_sunmap_update(DdgiSunMaps *set, int m, const float toward[3], int level, const float *detail_eye) {
    if (level < 0 || s_ddgi_level_faces_built <= 0 || s_ddgi_sunmap_failed) return -1;
    if (set->retry_after && SDL_GetPerformanceCounter() < set->retry_after) return -1;
    float key[7] = {toward[0], toward[1], toward[2], (float)level, (float)s_ddgi_level_faces_built};
    if (detail_eye) {
        const float *previous = set->key[m];
        const int same_projection = ddgi_sunmap_matches(set, m, key, 5 * sizeof(float));
        for (int r = 0; r < 2; ++r) {
            const float *row = set->rows[0][r];
            const float centre = psx_ddgi_dot3(row, detail_eye) / sqrtf(psx_ddgi_dot3(row, row));
            /* Keep the old centre through small movements across a cell boundary. */
            key[5 + r] = same_projection && fabsf(centre - previous[5 + r]) <= 0.75f * DDGI_DETAIL_STEP
                             ? previous[5 + r] : floorf(centre / DDGI_DETAIL_STEP + 0.5f) * DDGI_DETAIL_STEP;
        }
        for (int k = DDGI_SUN_DETAIL; k <= DDGI_SUN_DETAIL_LAST; ++k)
            if (ddgi_sunmap_matches(set, k, key, sizeof key)) return k;
        m = m == DDGI_SUN_DETAIL ? DDGI_SUN_DETAIL_LAST : DDGI_SUN_DETAIL;
    } else if (ddgi_sunmap_matches(set, m, key, sizeof key)) {
        return m;
    }
    if (!s_ddgi_sunmap_prog) {
        s_ddgi_sunmap_prog = build_program(DDGI_SUNMAP_VS, DDGI_SUNMAP_FS);
        if (!s_ddgi_sunmap_prog) {
            s_ddgi_sunmap_failed = 1;
            return -1;
        }
        s_ddgi_sunmap_tris = ddgi_uniform(s_ddgi_sunmap_prog, "u_tris");
        s_ddgi_sunmap_vram = ddgi_uniform(s_ddgi_sunmap_prog, "u_vram");
        s_ddgi_sunmap_row[0] = ddgi_uniform(s_ddgi_sunmap_prog, "u_row0");
        s_ddgi_sunmap_row[1] = ddgi_uniform(s_ddgi_sunmap_prog, "u_row1");
        s_ddgi_sunmap_row[2] = ddgi_uniform(s_ddgi_sunmap_prog, "u_row2");
    }
    const int atlas = m > 0;
    /* Across and up face the light, depth runs the way it goes; the box takes the level's corners. */
    const float forward[3] = {-toward[0], -toward[1], -toward[2]};
    const float helper[3] = {fabsf(forward[1]) < 0.99f ? 0.0f : 1.0f, fabsf(forward[1]) < 0.99f ? 1.0f : 0.0f, 0.0f};
    float across[3] = {helper[1] * forward[2] - helper[2] * forward[1], helper[2] * forward[0] - helper[0] * forward[2],
                       helper[0] * forward[1] - helper[1] * forward[0]};
    const float length = sqrtf(across[0] * across[0] + across[1] * across[1] + across[2] * across[2]);
    for (int a = 0; a < 3; ++a) across[a] /= length;
    const float up[3] = {forward[1] * across[2] - forward[2] * across[1], forward[2] * across[0] - forward[0] * across[2],
                         forward[0] * across[1] - forward[1] * across[0]};
    const float *axes[3] = {across, up, forward};
    float rows[3][4];
    for (int r = 0; r < 3; ++r) {
        if (detail_eye && r < 2) {
            for (int a = 0; a < 3; ++a) rows[r][a] = axes[r][a] / DDGI_DETAIL_SPAN;
            rows[r][3] = 0.5f - key[5 + r] / DDGI_DETAIL_SPAN;
            continue;
        }
        float lo = 1e30f, hi = -1e30f;
        for (int c = 0; c < 8; ++c) {
            const float corner[3] = {s_ddgi_level_bounds[c & 1][0], s_ddgi_level_bounds[(c >> 1) & 1][1], s_ddgi_level_bounds[c >> 2][2]};
            const float v = axes[r][0] * corner[0] + axes[r][1] * corner[1] + axes[r][2] * corner[2];
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
        }
        const float pad = (hi - lo) * 0.01f + 64.0f, span = hi - lo + 2.0f * pad;
        for (int a = 0; a < 3; ++a) rows[r][a] = axes[r][a] / span;
        rows[r][3] = (pad - lo) / span;
    }
    GLint depth_func, depth_mask, scissor_box[4];
    GLfloat clear_depth;
    glGetIntegerv(GL_DEPTH_FUNC, &depth_func);
    glGetIntegerv(GL_DEPTH_WRITEMASK, &depth_mask);
    glGetIntegerv(GL_SCISSOR_BOX, scissor_box);
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clear_depth);
    const GLboolean cull = glIsEnabled(GL_CULL_FACE), scissor = glIsEnabled(GL_SCISSOR_TEST);
    const int x = atlas ? (m - 1) * DDGI_SKY_TILE : 0, size = atlas ? DDGI_SKY_TILE : DDGI_SUNMAP;
    /* The presenter samples the maps: drawn after its queued draws and fenced like the probes. */
    if (s_interp_mutex) SDL_LockMutex(s_interp_mutex);
    if (s_interp_draw_fence) gz_wait(0, s_interp_draw_fence);
    if (!set->texture[atlas] && !ddgi_sunmap_target(set, atlas, atlas ? DDGI_SKY_MAPS : 1)) {
        fprintf(stdout, "psxrecomp: GL probe lighting has no sun map, the sun lights no wall\n");
        p_glDeleteFramebuffers(2, set->framebuffer);
        glDeleteTextures(2, set->texture);
        memset(set->ready, 0, sizeof set->ready);
        memset(set->framebuffer, 0, sizeof set->framebuffer);
        memset(set->texture, 0, sizeof set->texture);
        set->retry_after = SDL_GetPerformanceCounter() + SDL_GetPerformanceFrequency();
        if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
        return -1;
    }
    set->retry_after = 0;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, set->framebuffer[atlas]);
    glViewport(x, 0, size, size);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, 0, size, size);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glClearDepth(1.0);
    glClear(GL_DEPTH_BUFFER_BIT);
    p_glUseProgram(s_ddgi_sunmap_prog);
    p_glActiveTexture(PSXGL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_level_tris_tex[level]);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, s_raw_tex);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform1i(s_ddgi_sunmap_tris, 0);
    p_glUniform1i(s_ddgi_sunmap_vram, 1);
    for (int r = 0; r < 3; ++r)
        p_glUniform4f(s_ddgi_sunmap_row[r], rows[r][0], rows[r][1], rows[r][2], rows[r][3]);
    p_glBindVertexArray(s_present_vao);
    glDrawArrays(GL_TRIANGLES, 0, s_ddgi_level_faces_built * 3);
    glDisable(GL_DEPTH_TEST);
    glDepthFunc((GLenum)depth_func);
    glDepthMask((GLboolean)depth_mask);
    glClearDepth(clear_depth);
    glScissor(scissor_box[0], scissor_box[1], scissor_box[2], scissor_box[3]);
    if (!scissor) glDisable(GL_SCISSOR_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (s_ddgi_shared_fence) p_glDeleteSync(s_ddgi_shared_fence);
    s_ddgi_shared_fence = p_glFenceSync(PSXGL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
    memcpy(set->rows[m], rows, sizeof rows);
    memcpy(set->key[m], key, sizeof key);
    set->revision[m] = s_ddgi_level_revision;
    set->ready[m] = 1;
    if (detail_eye) set->detail_stamp[m - DDGI_SUN_DETAIL] = ++s_ddgi_detail_serial;
    if (m == 0) {
        set->ready[DDGI_SUN_DETAIL] = 0;
        set->ready[DDGI_SUN_DETAIL_LAST] = 0;
    }
    if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
    if (getenv("PSX_DDGI")) {
        if (detail_eye)
            fprintf(stderr, "ddgi sun detail map %d: %d faces, centre %.0f %.0f, stamp %llu\n", m, s_ddgi_level_faces_built,
                    key[5], key[6], (unsigned long long)set->detail_stamp[m - DDGI_SUN_DETAIL]);
        else
            fprintf(stderr, "ddgi %s map %d: %d faces toward %.2f %.2f %.2f\n", m ? "sky" : "sun", m, s_ddgi_level_faces_built,
                    toward[0], toward[1], toward[2]);
    }
    return m;
}

static int ddgi_render_sun_maps(DdgiSunMaps *set, const DdgiFrame *frame, int replace_atlas) {
    static const float sky[DDGI_SKY_MAPS][3] = {{0.0f, -1.0f, 0.0f},
                                              {0.70710678f, -0.70710678f, 0.0f},
                                              {-0.70710678f, -0.70710678f, 0.0f},
                                              {0.0f, -0.70710678f, 0.70710678f},
                                              {0.0f, -0.70710678f, -0.70710678f}};
    if (frame->sun[3] > 0.0f) {
        if (ddgi_sunmap_update(set, 0, frame->sun, frame->level, NULL) < 0) return 0;
        if (replace_atlas) ddgi_reserve_sun_detail(set);
    }
    for (int k = 0; k < DDGI_SKY_MAPS; ++k)
        if (ddgi_sunmap_update(set, 1 + k, sky[k], frame->level, NULL) < 0) return 0;
    return 1;
}

static int ddgi_detail_retry_ready(const DdgiSunMaps *active, const DdgiSunMaps *other) {
    if (active->sky_tiles == DDGI_SUN_DETAIL_LAST ||
        !active->detail_retry_after || other->detail_unsupported) return 0;
    const uint64_t now = SDL_GetPerformanceCounter();
    return now >= active->detail_retry_after && now >= other->detail_retry_after && now >= other->retry_after;
}

static void ddgi_update_sun_maps(DdgiFrame *frame) {
    const float key[5] = {frame->sun[0], frame->sun[1], frame->sun[2], (float)frame->level, (float)s_ddgi_level_faces_built};
    int bank = s_ddgi_sun_set;
    DdgiSunMaps *set = &s_ddgi_sun_maps[bank];
    const int directional = frame->sun[3] > 0.0f;
    const int anchor = directional ? 0 : 1;
    const int current = directional ? ddgi_sunmap_matches(set, 0, key, sizeof key)
                                    : set->ready[1] && set->revision[1] == s_ddgi_level_revision;
    if (current) frame->sun_map_bank = bank;
    if (s_interp_enabled && set->ready[anchor] && (!current || (directional && ddgi_detail_retry_ready(set, &s_ddgi_sun_maps[bank ^ 1])))) {
        bank ^= 1;
        set = &s_ddgi_sun_maps[bank];
    }
    const int replace_atlas = !s_interp_enabled || bank != s_ddgi_sun_set || !set->ready[0];
    if (!ddgi_render_sun_maps(set, frame, replace_atlas)) return;
    if (directional && current && bank != s_ddgi_sun_set && set->sky_tiles != DDGI_SUN_DETAIL_LAST) return;
    s_ddgi_sun_set = bank;
    frame->sun_map_bank = bank;
    if (!directional || set->sky_tiles != DDGI_SUN_DETAIL_LAST) return;
    /* Snap in light space on every sunlit level. The shader blends to the coarse map at the edge. */
    const int tile = ddgi_sunmap_update(set, set->detail_latest, frame->sun, frame->level, frame->eye);
    if (tile >= DDGI_SUN_DETAIL) {
        frame->sun_detail_weight[0] = 1.0f;
        set->detail_latest = tile;
        frame->sun_detail_stamp[0] = set->detail_stamp[tile - DDGI_SUN_DETAIL];
    }
}

static const DdgiSunMaps *ddgi_sun_maps_for(const DdgiFrame *frame) {
    if (!frame->sun_map_revision || frame->sun_map_bank < 0) return NULL;
    const DdgiSunMaps *set = &s_ddgi_sun_maps[frame->sun_map_bank];
    const int directional = frame->sun[3] > 0.0f;
    if (directional && memcmp(set->key[0], frame->sun, 3 * sizeof(float))) return NULL;
    for (int m = directional ? 0 : 1; m <= DDGI_SKY_MAPS; ++m)
        if (!set->ready[m] || set->revision[m] != frame->sun_map_revision) return NULL;
    return set;
}

/* Only affected light-space cells need a live ray, including where a door used to be. */
static void ddgi_mover_coverage(DdgiFrame *frame, const GpuDdgiTriangle *current) {
    const DdgiSunMaps *maps = ddgi_sun_maps_for(frame);
    if (!maps || !frame->moving_complete) return;
    if (s_ddgi_baked_count < 0) {
        memset(frame->movers.bits, 0xff, sizeof frame->movers.bits);
        frame->movers.active = 1;
        return;
    }
    const int count = frame->moving_count > s_ddgi_baked_count ? frame->moving_count : s_ddgi_baked_count;
    for (int i = 0; i < count; ++i) {
        const GpuDdgiTriangle *old = i < s_ddgi_baked_count ? &s_ddgi_baked_movers[i] : NULL;
        const GpuDdgiTriangle *now = i < frame->moving_count ? &current[i] : NULL;
        if (old && now && !memcmp(old, now, sizeof *old)) continue;
        if (!frame->movers.active) memset(frame->movers.bits, 0, sizeof frame->movers.bits);
        for (int map = frame->sun[3] > 0.0f ? 0 : 1; map < DDGI_MOVER_MAPS; ++map) {
            if (old) psx_ddgi_cover_mover(&frame->movers, map, maps->rows[map], old);
            if (now) psx_ddgi_cover_mover(&frame->movers, map, maps->rows[map], now);
        }
    }
}

/* The first leg is common to all pixels of a reflection. Use the same BVH as the frame being published. */
static void ddgi_bounce_visibility(DdgiFrame *frame, const GpuDdgiTriangle *tris, int count) {
    frame->blocked_paths = 0;
    if (!frame->valid || frame->level < 0 || !s_ddgi_shadows || !s_ddgi_path_count[frame->level]) return;
    if (frame->moving_complete && frame->moving_count == s_ddgi_baked_count &&
        (!frame->moving_count || !memcmp(tris + count - frame->moving_count, s_ddgi_baked_movers,
                                         (size_t)frame->moving_count * sizeof *tris))) return;
    uint32_t *mask = frame->movers.bits + DDGI_BOUNCE_WORD;
    memset(mask, 0, (DDGI_BOUNCE_LIMIT / 32) * sizeof *mask);
    for (int i = 0; i < s_ddgi_path_count[frame->level]; ++i) {
        const DdgiBouncePath *path = &s_ddgi_paths[frame->level][i];
        if (psx_ddgi_bvh_blocked(s_ddgi_nodes, s_ddgi_frame_faces, frame->partitioned ? s_ddgi_partition_tris : tris,
                                 path->start, path->direction, 1.0f, path->stop)) {
            mask[i / 32] |= 1u << (i & 31);
            frame->blocked_paths = 1;
        }
    }
}

static int ddgi_posmod(int a, int n) { return ((a % n) + n) % n; }

static void ddgi_turn(float rot[3][3], uint32_t seed) {
    float r[3];
    for (int i = 0; i < 3; ++i) {
        seed = seed * 1664525u + 1013904223u;
        r[i] = (float)(seed >> 8) / 16777216.0f;
    }
    const float a = sqrtf(1.0f - r[0]), b = sqrtf(r[0]), t1 = 6.2831853f * r[1], t2 = 6.2831853f * r[2];
    const float x = a * sinf(t1), y = a * cosf(t1), z = b * sinf(t2), w = b * cosf(t2);
    rot[0][0] = 1 - 2 * (y * y + z * z); rot[0][1] = 2 * (x * y + w * z);     rot[0][2] = 2 * (x * z - w * y);
    rot[1][0] = 2 * (x * y - w * z);     rot[1][1] = 1 - 2 * (x * x + z * z); rot[1][2] = 2 * (y * z + w * x);
    rot[2][0] = 2 * (x * z + w * y);     rot[2][1] = 2 * (y * z - w * x);     rot[2][2] = 1 - 2 * (x * x + y * y);
}

static void ddgi_draw(GLuint fbo, int w, int h) {
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, fbo);
    glViewport(0, 0, w, h);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void gl_renderer_set_ddgi(int enabled);
void gl_renderer_set_ddgi_strength(float strength);
void gl_renderer_set_ddgi_shadows(int enabled);
void gl_renderer_set_ddgi_lamps(int enabled);
void gl_renderer_set_ddgi_shadow_strength(float strength);
void gl_renderer_set_ddgi_lamp_strength(float strength);

/* frame: the picture just drawn, w and h its size and cx, cy its shown centre, in native pixels. */
static int s_ddgi_environment = 1;
void gl_renderer_set_ddgi_environment(int taken) { GL_RT_SYNC(__func__); s_ddgi_environment = taken != 0; }

static int ddgi_probe_work_upload(const float *lamps, int count, int half, const int (*cells)[3], uint32_t *work) {
    static int full = -1;
    if (full < 0) full = getenv("PSX_DDGI_FULL_PROBES") != NULL;
    if (full || s_ddgi_work_failed) return -1;
    p_glActiveTexture(PSXGL_TEXTURE0 + 5);
    if (!s_ddgi_work_tex) {
        s_ddgi_work_tex = make_tex(DDGI_GL_R32UI, DDGI_WORK_SIDE, 2 * DDGI_WORK_SIDE, DDGI_GL_RED_INTEGER, GL_UNSIGNED_INT);
        if (!s_ddgi_work_tex || wide_get_error() != GL_NO_ERROR) {
            if (s_ddgi_work_tex) glDeleteTextures(1, &s_ddgi_work_tex);
            s_ddgi_work_tex = 0;
            s_ddgi_work_failed = 1;
            return -1;
        }
    }
    const int active = psx_ddgi_probe_work(work, cells, DDGI_PROBES, half, DDGI_SPACING, lamps, count);
    if (active < 0) return -1;
    for (int probe = half; probe < DDGI_PROBES; probe += 2)
        if (!work[probe] && s_ddgi_probe_glows[probe]) work[probe] = UINT32_C(0x80000000);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_work_tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, DDGI_WORK_SIDE, DDGI_WORK_SIDE * 2, DDGI_GL_RED_INTEGER, GL_UNSIGNED_INT, work);
    if (wide_get_error() != GL_NO_ERROR) return -1;
    static unsigned updates, rays;
    rays += (unsigned)active;
    if (++updates == 60u) {
        if (getenv("PSX_LIGHTING_DIAG"))
            fprintf(stderr, "lighting: %u/%u probe rows in %u updates\n", rays, updates * (DDGI_PROBES / 2), updates);
        updates = rays = 0;
    }
    return active;
}

static const int s_ddgi_probe_tiles[DDGI_PROBE_FIELDS] = {DDGI_IRR + 2, DDGI_DIST + 2, 1};

static int ddgi_probe_width(int field) { return field == DDGI_PROBE_STATE ? 64 : DDGI_NX * DDGI_NZ * s_ddgi_probe_tiles[field]; }
static int ddgi_probe_height(int field) { return field == DDGI_PROBE_STATE ? 64 : DDGI_NY * s_ddgi_probe_tiles[field]; }

static void ddgi_probe_delete_bank(DdgiProbeAtlas *bank) {
    for (int field = 0; field < DDGI_PROBE_FIELDS; ++field) {
        if (bank->tex[field]) glDeleteTextures(1, &bank->tex[field]);
        if (bank->fbo[field]) p_glDeleteFramebuffers(1, &bank->fbo[field]);
    }
    if (bank->ready) p_glDeleteSync(bank->ready);
    memset(bank, 0, sizeof *bank);
}

static void ddgi_probe_release(int context_current) {
    for (int i = 0; i < DDGI_PROBE_BANKS; ++i) {
        if (context_current) ddgi_probe_delete_bank(&s_ddgi_probe_bank[i]);
        else memset(&s_ddgi_probe_bank[i], 0, sizeof s_ddgi_probe_bank[i]);
    }
    if (context_current) {
        if (s_ddgi_copy_tex) glDeleteTextures(1, &s_ddgi_copy_tex);
        if (s_ddgi_copy_prog) p_glDeleteProgram(s_ddgi_copy_prog);
        if (s_ddgi_shared_fence) p_glDeleteSync(s_ddgi_shared_fence);
    }
    s_ddgi_copy_tex = s_ddgi_copy_prog = 0;
    s_ddgi_copy_failed = 0;
    s_ddgi_shared_fence = NULL;
    s_ddgi_probe_head.stamp = 0;
    s_ddgi_probe_reset = 1;
}

static int ddgi_probe_prepare(DdgiProbeAtlas *bank) {
    if (!bank->made) {
        for (int field = 0; field < DDGI_PROBE_FIELDS; ++field) {
            const GLenum internal = field == DDGI_PROBE_DIST ? DDGI_GL_RG32F : DDGI_GL_RGBA16F;
            const GLenum format = field == DDGI_PROBE_DIST ? DDGI_GL_RG : GL_RGBA;
            if (!ddgi_target(&bank->tex[field], &bank->fbo[field], internal, ddgi_probe_width(field), ddgi_probe_height(field),
                             format, field != DDGI_PROBE_STATE)) {
                ddgi_probe_delete_bank(bank);
                wide_transfer_succeeded();
                fprintf(stderr, "lighting: a probe history bank could not be allocated\n");
                return 0;
            }
        }
        bank->made = 1;
        bank->retry_at = 0;
    }
    if (bank->generation == s_ddgi_probe_generation) return 1;
    for (int field = 0; field < DDGI_PROBE_FIELDS; ++field) {
        const float initial = field == DDGI_PROBE_STATE ? 1.0f : 0.0f;
        glClearColor(initial, initial, initial, initial);
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, bank->fbo[field]);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    if (!wide_transfer_succeeded()) return 0;
    memset(bank->tile, 0, sizeof bank->tile);
    bank->generation = s_ddgi_probe_generation;
    return 1;
}

static int ddgi_probe_reserve(int previous, uint64_t clock) {
    const int limit = s_interp_enabled ? DDGI_PROBE_BANKS : 1;
    int target = -1;
    uint64_t latest = 0;
    if (s_interp_mutex) SDL_LockMutex(s_interp_mutex);
    for (int i = 0; i < limit; ++i) {
        const int slot = (previous + i) % DDGI_PROBE_BANKS;
        DdgiProbeAtlas *bank = &s_ddgi_probe_bank[slot];
        if (clock < bank->retry_at || ddgi_retained_resource(DDGI_RETAIN_PROBES, slot, bank->stamp)) continue;
        const uint64_t age = bank->generation == s_ddgi_probe_generation ? bank->stamp : 0;
        if (target < 0 || age > latest) { target = slot; latest = age; }
        if (slot == previous) break;
    }
    if (target >= 0) {
        DdgiProbeAtlas *bank = &s_ddgi_probe_bank[target];
        bank->stamp = 0;
        if (bank->made && s_interp_draw_fence) gz_wait(0, s_interp_draw_fence);
    }
    if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
    return target;
}

static int ddgi_probe_copy(DdgiProbeAtlas *to, const DdgiProbeAtlas *from) {
    int counts[DDGI_PROBE_FIELDS] = {0};
    int total = 0;
    for (int field = 0; field < DDGI_PROBE_FIELDS; ++field) {
        uint32_t *tiles = s_ddgi_copy_tiles[field];
        for (int probe = 0; probe < DDGI_PROBES; ++probe) {
            if (psx_ddgi_probe_matching_tile(from->tile[field][probe], to->tile[field][probe], s_ddgi_fresh[probe])) continue;
            tiles[counts[field]++] = (uint32_t)probe;
        }
        total += counts[field];
    }
    if (!total) return 1;
    if (s_ddgi_version_diag) fprintf(stderr, "probe copies: %d irradiance, %d distance, %d state\n", counts[0], counts[1], counts[2]);
    glDisable(GL_BLEND);
    if (!s_ddgi_copy_prog && !s_ddgi_copy_failed) {
        s_ddgi_copy_prog = build_program(DDGI_COPY_VS, DDGI_COPY_FS);
        if (s_ddgi_copy_prog) {
            p_glActiveTexture(PSXGL_TEXTURE0 + 1);
            s_ddgi_copy_tex = make_tex(DDGI_GL_R32UI, 64, 64 * DDGI_PROBE_FIELDS, DDGI_GL_RED_INTEGER, GL_UNSIGNED_INT);
        }
        const int setup_ok = wide_transfer_succeeded();
        s_ddgi_copy_failed = !s_ddgi_copy_prog || !s_ddgi_copy_tex || !setup_ok;
        if (!s_ddgi_copy_failed) {
            p_glUseProgram(s_ddgi_copy_prog);
            p_glUniform1i(ddgi_uniform(s_ddgi_copy_prog, "u_source"), 0);
            p_glUniform1i(ddgi_uniform(s_ddgi_copy_prog, "u_tiles"), 1);
            s_ddgi_copy_uniform = ddgi_uniform(s_ddgi_copy_prog, "u_copy");
        }
    }
    if (s_ddgi_copy_failed) {
        if (s_ddgi_vk_active) return 0;
        for (int field = 0; field < DDGI_PROBE_FIELDS; ++field) if (counts[field]) {
            const int w = ddgi_probe_width(field), h = ddgi_probe_height(field);
            p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, from->fbo[field]);
            p_glBindFramebuffer(PSXGL_DRAW_FRAMEBUFFER, to->fbo[field]);
            p_glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        return wide_transfer_succeeded();
    }
    p_glBindVertexArray(s_present_vao);
    p_glUseProgram(s_ddgi_copy_prog);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_copy_tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 64, 64 * DDGI_PROBE_FIELDS, DDGI_GL_RED_INTEGER, GL_UNSIGNED_INT, s_ddgi_copy_tiles);
    p_glActiveTexture(PSXGL_TEXTURE0);
    for (int field = 0; field < DDGI_PROBE_FIELDS; ++field) {
        if (!counts[field]) continue;
        const int w = ddgi_probe_width(field), h = ddgi_probe_height(field);
        glBindTexture(GL_TEXTURE_2D, from->tex[field]);
        p_glUniform4f(s_ddgi_copy_uniform, (float)w, (float)h, (float)s_ddgi_probe_tiles[field], (float)field);
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, to->fbo[field]);
        glViewport(0, 0, w, h);
        glDrawArrays(GL_TRIANGLES, 0, 6 * counts[field]);
    }
    const int copied = wide_transfer_succeeded();
    if (!copied) s_ddgi_copy_failed = 1;
    return copied;
}

static void ddgi_probe_attach(DdgiFrame *now) {
    if (s_ddgi_updates > 2 && s_ddgi_probe_seconds >= 0.0f && s_ddgi_probe_head.epoch == now->scene.epoch)
        now->probe = s_ddgi_probe_head;
}

/* A native update may lag if every bank is still referenced. It never writes into a picture's version. */
static void ddgi_probe_update(DdgiFrame *now) {
    if (s_ddgi_probe_reset || s_ddgi_probe_tick_hz != now->scene.tick_hz || s_ddgi_probe_epoch != now->scene.epoch) {
        ++s_ddgi_probe_generation;
        s_ddgi_probe_head.stamp = 0;
        s_ddgi_slots_known = 0;
        s_ddgi_probe_seconds = -1.0f;
        s_ddgi_updates = 0;
        memset(s_ddgi_probe_glows, 0, sizeof s_ddgi_probe_glows);
        s_ddgi_probe_reset = 0;
        s_ddgi_probe_tick_hz = 0;
        s_ddgi_update_clock = 0;
        s_ddgi_probe_half_age[0] = s_ddgi_probe_half_age[1] = 0.0f;
    }
    const uint64_t clock = SDL_GetPerformanceCounter();
    float dt = s_ddgi_update_clock ? (float)((double)(clock - s_ddgi_update_clock) / (double)SDL_GetPerformanceFrequency())
                                   : 1.0f / 30.0f;
    if (now->scene.tick_hz) {
        const int same_epoch = s_ddgi_probe_tick_hz == now->scene.tick_hz && s_ddgi_probe_epoch == now->scene.epoch;
        const uint32_t elapsed = same_epoch ? now->scene.tick - s_ddgi_probe_tick : 1u;
        if (!elapsed) { ddgi_probe_attach(now); return; }
        dt = (float)elapsed / (float)now->scene.tick_hz;
    }
    dt = dt < 1.0f / 240.0f ? 1.0f / 240.0f : dt > 0.25f ? 0.25f : dt;
    float lamps[GPU_DDGI_RENDER_LAMPS * 3 * 4];
    int lamp_count = 0;
    for (int i = 0; i < now->scene.lamps && s_ddgi_lamps; ++i) {
        const GpuDdgiLamp *l = &now->scene.lamp[i];
        if (!l->dynamic) continue;
        float *at = &lamps[lamp_count++ * 12];
        memcpy(at, l->position, sizeof l->position);
        at[3] = l->size;
        memcpy(at + 4, l->colour, sizeof l->colour);
        at[7] = l->power;
        memcpy(at + 8, l->normal, sizeof l->normal);
        at[11] = -l->weight;
    }
    const float age = lamp_count ? 0.0f : s_ddgi_probe_seconds < 0.0f ? -1.0f : s_ddgi_probe_seconds + dt;
    if (age < 0.0f || age > 8.0f * DDGI_RESPONSE) {
        s_ddgi_probe_seconds = -1.0f;
        s_ddgi_update_clock = clock;
        s_ddgi_probe_epoch = now->scene.epoch;
        s_ddgi_probe_tick = now->scene.tick;
        s_ddgi_probe_tick_hz = now->scene.tick_hz;
        s_ddgi_probe_half_age[0] = s_ddgi_probe_half_age[1] = 0.0f;
        return;
    }
    const int previous = s_ddgi_probe_head.stamp ? s_ddgi_probe_head.bank : 0;
    const int dims[3] = {DDGI_NX, DDGI_NY, DDGI_NZ};
    const int half = (int)((s_ddgi_updates + 1u) & 1u);
    const DdgiProbePlacement *placed = &s_ddgi_placement[s_ddgi_placement_live];
    DdgiProbePlacement *next = &s_ddgi_placement[s_ddgi_placement_live ^ 1];
    for (int a = 0; a < 3; ++a) next->origin[a] = (int)floorf(now->eye[a] / DDGI_SPACING) - dims[a] / 2;
    memset(s_ddgi_fresh, 0, sizeof s_ddgi_fresh);
    for (int sy = 0; sy < DDGI_NY; ++sy)
        for (int sz = 0; sz < DDGI_NZ; ++sz)
            for (int sx = 0; sx < DDGI_NX; ++sx) {
                const int probe = sx + DDGI_NX * (sz + DDGI_NZ * sy), slot[3] = {sx, sy, sz};
                int changed = !s_ddgi_slots_known;
                for (int a = 0; a < 3; ++a) {
                    const int cell = next->origin[a] + ddgi_posmod(slot[a] - next->origin[a], dims[a]);
                    if (cell != placed->cell[probe][a]) changed = 1;
                    next->cell[probe][a] = cell;
                }
                const int pending = changed || placed->pending[probe];
                s_ddgi_fresh[probe] = pending ? 255 : 0;
                next->pending[probe] = (uint8_t)(pending && (probe & 1) != half);
            }
    /* A failed scratch upload must leave even an in-place atlas untouched and published. */
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_fresh_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 64, 64, GL_RED, GL_UNSIGNED_BYTE, s_ddgi_fresh);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (!wide_transfer_succeeded()) {
        if (s_ddgi_version_diag) fprintf(stderr, "probe mask upload failed: tick %u\n", now->scene.tick);
        ddgi_probe_attach(now);
        return;
    }
    const int target = ddgi_probe_reserve(previous, clock);
    if (target < 0) {
        if (s_ddgi_version_diag) fprintf(stderr, "probe deferred: tick %u\n", now->scene.tick);
        ddgi_probe_attach(now);
        return;
    }
    DdgiProbeAtlas *bank = &s_ddgi_probe_bank[target];
    if (!ddgi_probe_prepare(bank)) goto probe_failed;
    if (target != previous && s_ddgi_probe_head.stamp && !ddgi_probe_copy(bank, &s_ddgi_probe_bank[previous])) goto probe_failed;

    float rot[3][3];
    ddgi_turn(rot, (s_ddgi_updates + 1u) * 2654435761u);
    uint32_t work[DDGI_WORK_CAPACITY * 2];
    const int active = ddgi_probe_work_upload(lamps, lamp_count, half, next->cell, work);
    const int sparse = active >= 0;
    float half_age[2] = {s_ddgi_probe_half_age[0], s_ddgi_probe_half_age[1]};
    const float keep = expf(-psx_ddgi_probe_half_elapsed(half_age, half, dt) / DDGI_RESPONSE);
    p_glBindVertexArray(s_present_vao);

    glDisable(GL_BLEND);
    p_glUseProgram(s_ddgi_trace_prog);
    p_glActiveTexture(PSXGL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_nodes_tex[now->bvh]);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_tris_tex[now->bvh]);
    p_glActiveTexture(PSXGL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_2D, s_raw_tex);
    p_glActiveTexture(PSXGL_TEXTURE0 + 6);
    glBindTexture(GL_TEXTURE_2D, now->level >= 0 ? s_ddgi_level_nodes_tex[now->level] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 7);
    glBindTexture(GL_TEXTURE_2D, now->level >= 0 ? s_ddgi_level_tris_tex[now->level] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform4f(s_ddgi_tu.level, now->level >= 0 ? 1.0f : 0.0f, now->moving_complete ? 1.0f : 0.0f,
                   now->moving_count ? 1.0f : 0.0f, now->partitioned ? 2.0f : (float)now->overrides);
    p_glUniform4f(s_ddgi_tu.origin, (float)next->origin[0], (float)next->origin[1], (float)next->origin[2], DDGI_SPACING);
    p_glUniform4f(s_ddgi_tu.rot0, rot[0][0], rot[1][0], rot[2][0], 0.0f);
    p_glUniform4f(s_ddgi_tu.rot1, rot[0][1], rot[1][1], rot[2][1], 0.0f);
    p_glUniform4f(s_ddgi_tu.rot2, rot[0][2], rot[1][2], rot[2][2], 0.0f);
    p_glUniform4f(s_ddgi_tu.camera, now->eye[0], now->eye[1], now->eye[2], DDGI_FRONT);
    p_glUniform4f(s_ddgi_tu.sky, 0.0f, 0.0f, 0.0f, DDGI_FARTHEST);
    p_glUniform4f(s_ddgi_tu.view, 0.0f, 0.0f, 0.0f, (float)half);
    p_glUniform1i(s_ddgi_tu.sparse, sparse);
    p_glUniform4f(s_ddgi_tu.lamps, (float)lamp_count, s_ddgi_lamp_strength, 0.0f, 0.0f);
    if (lamp_count) p_glUniform4fv(s_ddgi_tu.lamp, lamp_count * 3, lamps);
    const int rows = sparse ? active : DDGI_PROBES / 2;
    if (rows) ddgi_draw(s_ddgi_rays_fbo, DDGI_RAYS, rows);
    p_glUseProgram(s_ddgi_classify_prog);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_fresh_tex);
    p_glActiveTexture(PSXGL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_rays_tex);
    p_glUniform1f(s_ddgi_classify_half, (float)half);
    p_glUniform1i(s_ddgi_classify_sparse, sparse);
    glEnable(GL_BLEND);
    p_glBlendEquationSeparate(DDGI_GL_FUNC_ADD, DDGI_GL_FUNC_ADD);
    p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
    ddgi_draw(bank->fbo[DDGI_PROBE_STATE], ddgi_probe_width(DDGI_PROBE_STATE), ddgi_probe_height(DDGI_PROBE_STATE));

    /* Irradiance and distances, blended by each fragment's alpha. */
    p_glUseProgram(s_ddgi_update_prog);
    p_glActiveTexture(PSXGL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_rays_tex);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_fresh_tex);
    p_glUniform1f(s_ddgi_uu.half, (float)half);
    p_glUniform1i(s_ddgi_uu.sparse, sparse);
    p_glUniform4f(s_ddgi_uu.rot0, rot[0][0], rot[1][0], rot[2][0], 0.0f);
    p_glUniform4f(s_ddgi_uu.rot1, rot[0][1], rot[1][1], rot[2][1], 0.0f);
    p_glUniform4f(s_ddgi_uu.rot2, rot[0][2], rot[1][2], rot[2][2], 0.0f);
    p_glUniform4f(s_ddgi_uu.mode, (float)DDGI_IRR, 0.0f, keep, DDGI_FARTHEST);
    ddgi_draw(bank->fbo[DDGI_PROBE_IRR], ddgi_probe_width(DDGI_PROBE_IRR), ddgi_probe_height(DDGI_PROBE_IRR));
    p_glUniform4f(s_ddgi_uu.mode, (float)DDGI_DIST, 1.0f, keep, DDGI_FARTHEST);
    ddgi_draw(bank->fbo[DDGI_PROBE_DIST], ddgi_probe_width(DDGI_PROBE_DIST), ddgi_probe_height(DDGI_PROBE_DIST));
    if (!wide_transfer_succeeded()) goto probe_failed;
    if (bank->ready) p_glDeleteSync(bank->ready);
    bank->ready = s_interp_enabled ? p_glFenceSync(PSXGL_SYNC_GPU_COMMANDS_COMPLETE, 0) : NULL;
    if (s_interp_enabled && !s_ddgi_vk_active && !bank->ready) goto probe_failed;
    const uint64_t stamp = ++s_ddgi_probe_serial;
    if (target != previous && s_ddgi_probe_head.stamp) memcpy(bank->tile, s_ddgi_probe_bank[previous].tile, sizeof bank->tile);
    for (int probe = 0; probe < DDGI_PROBES; ++probe) {
        const int half_updated = (probe & 1) == half;
        const int traced = half_updated && (!sparse || (work[probe] & UINT32_C(0x7fffffff)));
        const unsigned writes = psx_ddgi_probe_writes(s_ddgi_fresh[probe], half_updated, traced, s_ddgi_probe_glows[probe]);
        const uint64_t tile_stamp = s_ddgi_fresh[probe] && !traced ? 0 : stamp;
        for (int field = 0; field < DDGI_PROBE_FIELDS; ++field) if (writes & (1u << field)) bank->tile[field][probe] = tile_stamp;
        if (s_ddgi_fresh[probe] || traced) s_ddgi_probe_glows[probe] = (uint8_t)traced;
    }
    if (bank->ready) glFlush();
    if (s_interp_mutex) SDL_LockMutex(s_interp_mutex);
    bank->stamp = stamp;
    if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
    s_ddgi_probe_head = (DdgiProbePicture){stamp, now->scene.epoch, now->scene.tick, target,
                                         {next->origin[0], next->origin[1], next->origin[2]}};
    s_ddgi_placement_live ^= 1;
    s_ddgi_slots_known = 1;
    ++s_ddgi_updates;
    memcpy(s_ddgi_probe_half_age, half_age, sizeof half_age);
    if (s_ddgi_version_diag)
        fprintf(stderr, "probe published: %llu bank %d epoch %u tick %u origin %d %d %d\n", (unsigned long long)stamp,
                target, now->scene.epoch, now->scene.tick, next->origin[0], next->origin[1], next->origin[2]);
    s_ddgi_probe_seconds = age;
    s_ddgi_update_clock = clock;
    s_ddgi_probe_epoch = now->scene.epoch;
    s_ddgi_probe_tick = now->scene.tick;
    s_ddgi_probe_tick_hz = now->scene.tick_hz;
    ddgi_probe_attach(now);
    return;

probe_failed:
    if (s_ddgi_version_diag) fprintf(stderr, "probe update failed: bank %d tick %u\n", target, now->scene.tick);
    bank->generation = 0;
    bank->retry_at = clock + SDL_GetPerformanceFrequency();
    if (target == previous && s_ddgi_probe_head.stamp) s_ddgi_probe_reset = 1;
    else ddgi_probe_attach(now);
}

/* What an update needs of one shown world draw, taken on the game's thread: at the present itself, or when the present is
 * recorded for the render thread, which reads it up to two frames later. */
typedef struct {
    uint32_t pose;
    int count, scene_ok, moving_complete, moving_count;
    uint64_t moving_revision;
    GteCameraPose cam;
    float turn;
    const GpuDdgiTriangle *tris;
    GpuDdgiTriangle *kept; /* a recorded shot's own copy */
    GpuDdgiScene scene;
} DdgiShot;
#define DDGI_SHOTS 4
static DdgiShot s_ddgi_shots[DDGI_SHOTS], s_ddgi_shot_live;
static unsigned s_ddgi_shot_next;
static uint32_t s_ddgi_shot_pose; /* the last world draw taken */

/* The air volume round the camera: world aligned, so in-between pictures and a moving camera read it without swimming. */
#define DDGI_AIR_SLOTS 4 /* as many as the shots' ring: a frame the presenter still holds keeps its volume */
static GLuint s_ddgi_air_tex[DDGI_AIR_SLOTS], s_ddgi_air_shot[DDGI_AIR_SLOTS], s_ddgi_air_fbo, s_ddgi_air_prog;
static GLint s_ddgi_air_u[13];
static float s_ddgi_air_box[DDGI_AIR_SLOTS][4];
static int s_ddgi_air_next, s_ddgi_air_last = -1, s_ddgi_air_failed;
static uint32_t s_ddgi_air_epoch, s_ddgi_air_tick;
static unsigned s_ddgi_air_frames;
static int s_ddgi_air_on, s_ddgi_air_open;
static float s_ddgi_air_amount[4] = {1.1f, 1.6f, 0.5f, 0.0f}; /* haze (of 0.01), sun, lamps, shots */

/* The settings' values, each PSX_DDGI_AIR_* variable taking the place of its own. */
static void ddgi_air_settings(DdgiFrame *now) {
    static int read, ends;
    static const char *given[7];
    if (!read && s_ddgi_environment) {
        read = 1;
        const char *names[6] = {"PSX_DDGI_AIR_DENSITY", "PSX_DDGI_AIR_SUN", "PSX_DDGI_AIR_LAMPS", "PSX_DDGI_AIR_SHOTS", "PSX_DDGI_AIR_VIEW",
                                "PSX_DDGI_AIR"};
        for (int i = 0; i < 6; ++i) given[i] = getenv(names[i]);
        given[6] = getenv("PSX_DDGI_AIR_OPEN");
        ends = getenv("PSX_DDGI_AIR_ENDS") != NULL;
    }
    const float from_settings[5] = {0.01f * s_ddgi_air_amount[0], s_ddgi_air_amount[1], s_ddgi_air_amount[2], s_ddgi_air_amount[3], 0.0f};
    for (int i = 0; i < 5; ++i) now->air_set[i] = given[i] ? (float)atof(given[i]) : from_settings[i];
    if (given[5]) now->air_set[0] *= (float)atof(given[5]);
    else if (!s_ddgi_air_on || !s_ddgi_shadows) now->air_set[0] = 0.0f;
    now->air_open = given[6] ? atoi(given[6]) != 0 : s_ddgi_air_open;
    now->air_ends = ends;
}

/* Fitted lights are stored with the immutable level BVH. */
static int ddgi_pack_lamps(const DdgiFrame *f, float *lamps) {
    int count = 0;
    for (int i = 0; i < f->scene.lamps && count < GPU_DDGI_RENDER_LAMPS; ++i) {
        const GpuDdgiLamp *l = &f->scene.lamp[i];
        if (!l->dynamic || !s_ddgi_lamps) continue;
        float *at = &lamps[count++ * 12];
        memcpy(at, l->position, sizeof l->position);
        at[3] = l->size;
        memcpy(at + 4, l->colour, sizeof l->colour);
        at[7] = l->power;
        memcpy(at + 8, l->normal, sizeof l->normal);
        at[11] = -l->weight;
    }
    return count;
}

static float ddgi_halton(unsigned i, unsigned base) {
    float f = 1.0f, r = 0.0f;
    for (; i > 0; i /= base) {
        f /= (float)base;
        r += f * (float)(i % base);
    }
    return r;
}

/* Game thread's context, inside ddgi_update: the lamps' and shots' light in the volume round now's eye, the lamps' blended with
 * the last frame's. None while nothing lights the air. */
static void ddgi_air_update(DdgiFrame *now) {
    enum { WAS, BOX, WAS_BOX, LAYER, LAMP, COUNT, NODES, TRIS, VRAM, LEVEL_NODES, LEVEL_TRIS, FRAME, LEVEL, UNIFORMS };
    static const char *const names[UNIFORMS] = {"u_was",  "u_box",  "u_was_box",     "u_layer",      "u_lamp", "u_aircount", "u_nodes",
                                                "u_tris", "u_vram", "u_level_nodes", "u_level_tris", "u_box2", "u_level"};
    ddgi_air_settings(now);
    now->air = -1;
    if (s_ddgi_air_failed || now->air_set[0] <= 0.0f) {
        s_ddgi_air_last = -1;
        return;
    }
    float lamps[GPU_DDGI_RENDER_LAMPS * 3 * 4];
    const int count = now->air_set[3] > 0.0f ? ddgi_pack_lamps(now, lamps) : 0;
    const int fitted = s_ddgi_shadows && now->level >= 0 && s_ddgi_lamp_count[now->level] && now->air_set[2] > 0.0f;
    if (!count && !fitted) {
        s_ddgi_air_last = -1;
        return;
    }
    if (!s_ddgi_air_prog) {
        s_ddgi_air_prog = build_program(DDGI_VS, DDGI_AIR_FS);
        if (!s_ddgi_air_prog) {
            s_ddgi_air_failed = 1;
            return;
        }
        for (int i = 0; i < UNIFORMS; ++i) s_ddgi_air_u[i] = ddgi_uniform(s_ddgi_air_prog, names[i]);
        for (int i = 0; i < 2 * DDGI_AIR_SLOTS; ++i) {
            GLuint *made = i < DDGI_AIR_SLOTS ? &s_ddgi_air_tex[i] : &s_ddgi_air_shot[i - DDGI_AIR_SLOTS];
            glGenTextures(1, made);
            glBindTexture(GL_TEXTURE_2D, *made);
            glTexImage2D(GL_TEXTURE_2D, 0, DDGI_GL_RGBA16F, DDGI_AIR_W * DDGI_AIR_H, DDGI_AIR_D, 0, GL_RGBA, GL_FLOAT, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        p_glGenFramebuffers(1, &s_ddgi_air_fbo);
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, s_ddgi_air_fbo);
        static const GLenum targets[2] = {PSXGL_COLOR_ATTACHMENT0, PSXGL_COLOR_ATTACHMENT0 + 1};
        p_glDrawBuffers(2, targets);
    }
    const int was = s_ddgi_air_last;
    int target = -1;
    if (s_interp_mutex) SDL_LockMutex(s_interp_mutex);
    for (int i = 0; i < DDGI_AIR_SLOTS; ++i) {
        int slot = (s_ddgi_air_next + i) % DDGI_AIR_SLOTS;
        if (slot != was && !ddgi_retained_resource(DDGI_RETAIN_AIR, slot, 1)) { target = slot; break; }
    }
    if (target < 0) {
        if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
        return;
    }
    const float cell = DDGI_AIR_CELL;
    const int size[3] = {DDGI_AIR_W, DDGI_AIR_H, DDGI_AIR_D};
    float *box = s_ddgi_air_box[target];
    for (int a = 0; a < 3; ++a) box[a] = (floorf(now->eye[a] / cell) - (float)(size[a] / 2)) * cell;
    box[3] = cell;
    const unsigned n = ++s_ddgi_air_frames;
    const float jitter[3] = {ddgi_halton(n, 2) - 0.5f, ddgi_halton(n, 3) - 0.5f, ddgi_halton(n, 5) - 0.5f};
    const int history = was >= 0 && s_ddgi_air_epoch == now->scene.epoch && now->scene.tick - s_ddgi_air_tick <= 2u;
    /* A submitted draw may still be reading a released slot. */
    if (s_interp_draw_fence) gz_wait(0, s_interp_draw_fence);
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, s_ddgi_air_fbo);
    glViewport(0, 0, DDGI_AIR_W * DDGI_AIR_H, DDGI_AIR_D);
    glDisable(GL_BLEND);
    p_glUseProgram(s_ddgi_air_prog);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, history ? s_ddgi_air_tex[was] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_nodes_tex[now->bvh]);
    p_glActiveTexture(PSXGL_TEXTURE0 + 3);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_tris_tex[now->bvh]);
    p_glActiveTexture(PSXGL_TEXTURE0 + 4);
    glBindTexture(GL_TEXTURE_2D, s_raw_tex);
    p_glActiveTexture(PSXGL_TEXTURE0 + 5);
    glBindTexture(GL_TEXTURE_2D, now->level >= 0 ? s_ddgi_level_nodes_tex[now->level] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 6);
    glBindTexture(GL_TEXTURE_2D, now->level >= 0 ? s_ddgi_level_tris_tex[now->level] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform1i(s_ddgi_air_u[WAS], 1);
    p_glUniform1i(s_ddgi_air_u[NODES], 2);
    p_glUniform1i(s_ddgi_air_u[TRIS], 3);
    p_glUniform1i(s_ddgi_air_u[VRAM], 4);
    p_glUniform1i(s_ddgi_air_u[LEVEL_NODES], 5);
    p_glUniform1i(s_ddgi_air_u[LEVEL_TRIS], 6);
    p_glUniform4f(s_ddgi_air_u[FRAME], (float)(n & 0xFFFFu), 0.0f, 0.0f, 0.0f);
    p_glUniform4f(s_ddgi_air_u[LEVEL], now->level >= 0 ? 1.0f : 0.0f, now->moving_complete ? 1.0f : 0.0f,
                   0.0f, now->partitioned ? 2.0f : (float)now->overrides);
    p_glUniform4f(s_ddgi_air_u[BOX], box[0], box[1], box[2], box[3]);
    const float *last = history ? s_ddgi_air_box[was] : box;
    p_glUniform4f(s_ddgi_air_u[WAS_BOX], last[0], last[1], last[2], history ? cell : 0.0f);
    p_glUniform4fv(s_ddgi_air_u[LAMP], count * 3, lamps);
    p_glUniform4f(s_ddgi_air_u[COUNT], (float)count, fitted ? now->air_set[2] : 0.0f, 0.0f, now->air_set[3]);
    p_glBindVertexArray(s_present_vao);
    p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_ddgi_air_tex[target], 0);
    p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0 + 1, GL_TEXTURE_2D, s_ddgi_air_shot[target], 0);
    if (p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER) != PSXGL_FRAMEBUFFER_COMPLETE) {
        s_ddgi_air_failed = 1;
        if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
        return;
    }
    p_glUniform4f(s_ddgi_air_u[LAYER], 0.0f, jitter[0], jitter[1], jitter[2]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    s_ddgi_air_epoch = now->scene.epoch;
    s_ddgi_air_tick = now->scene.tick;
    s_ddgi_air_last = target;
    s_ddgi_air_next = (target + 1) % DDGI_AIR_SLOTS;
    now->air = target;
    memcpy(now->air_box, box, sizeof now->air_box);
    /* The presenter reads it: its next draws wait for this fence, as for the probes and the maps. */
    if (s_ddgi_shared_fence) p_glDeleteSync(s_ddgi_shared_fence);
    s_ddgi_shared_fence = p_glFenceSync(PSXGL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
    if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
}

static int ddgi_wanted(void) { return s_ddgi_shadows || s_ddgi_lamps; }

static int ddgi_build_frame(DdgiFrame *frame, const GpuDdgiTriangle *tris, int count) {
    frame->partitioned = 0;
    frame->overrides = 0;
    static int disabled = -1;
    if (disabled < 0) disabled = getenv("PSX_DDGI_NO_PARTITION") != NULL;
    if (frame->level_stamp && s_ddgi_roster_live.faces > 0) {
        if (!s_ddgi_partition_allocated) {
            s_ddgi_partition_tris = (GpuDdgiTriangle *)malloc(DDGI_MAX_TRIS * sizeof *s_ddgi_partition_tris);
            s_ddgi_partition_matches = (int *)malloc(DDGI_MAX_TRIS * sizeof *s_ddgi_partition_matches);
            s_ddgi_partition_ranks = (uint16_t *)malloc(DDGI_MAX_TRIS * sizeof *s_ddgi_partition_ranks);
            s_ddgi_bvh_cached_ranks = (uint16_t *)malloc(DDGI_MAX_TRIS * sizeof *s_ddgi_bvh_cached_ranks);
            s_ddgi_partition_overrides = (DdgiStaticOverride *)calloc(DDGI_OVERRIDE_ROWS * 2048, sizeof *s_ddgi_partition_overrides);
            s_ddgi_bvh_cached_overrides = (DdgiStaticOverride *)malloc(DDGI_LEVEL_TRIS * sizeof *s_ddgi_bvh_cached_overrides);
            s_ddgi_partition_allocated = s_ddgi_partition_tris && s_ddgi_partition_matches && s_ddgi_partition_overrides &&
                                         s_ddgi_partition_ranks ? 1 : -1;
        }
        if (s_ddgi_partition_allocated > 0) {
            if (count > DDGI_MAX_TRIS) count = DDGI_MAX_TRIS;
            const int faces = s_ddgi_roster_live.faces;
            const int compact = !disabled && frame->moving_complete;
            int mapped;
            const int kept = psx_ddgi_partition_frame(&s_ddgi_roster_live, tris, count, compact ? s_ddgi_partition_tris : NULL,
                                                       s_ddgi_partition_matches, s_ddgi_partition_ranks, s_ddgi_partition_overrides,
                                                       &mapped);
            if (mapped) {
                frame->overrides = 1;
                if (!compact || kept == count)
                    return ddgi_build(tris, count, s_ddgi_roster_live_version, NULL, s_ddgi_partition_overrides, faces);
                frame->partitioned = count - kept;
                return ddgi_build(s_ddgi_partition_tris, kept, s_ddgi_roster_live_version, s_ddgi_partition_ranks,
                                  s_ddgi_partition_overrides, faces);
            }
        }
    }
    return ddgi_build(tris, count, 0, NULL, NULL, 0);
}

/* 0 when the frame shows no world draw newer than the last one taken; copy keeps its triangles. cy picks the draw shown. */
static int ddgi_shot_take(DdgiShot *shot, float cy, int copy) {
    const GpuDdgiTriangle *tris;
    int count;
    GteCameraPose cam;
    if (!gpu_ddgi_shown((int)cy, &tris, &count, &cam) || cam.sequence == s_ddgi_shot_pose) return 0;
    if (count > DDGI_MAX_TRIS) count = DDGI_MAX_TRIS;
    const GpuDdgiTriangle *moving = NULL;
    int moving_count = 0;
    shot->moving_revision = 0;
    shot->moving_complete = gpu_ddgi_moving_faces(cam.sequence, &moving, &moving_count, &shot->moving_revision) &&
                            moving_count <= DDGI_MAX_TRIS - count;
    if (!shot->moving_complete) moving_count = 0;
    shot->moving_count = moving_count;
    if (copy || moving_count) {
        if (!shot->kept) shot->kept = (GpuDdgiTriangle *)malloc(sizeof(GpuDdgiTriangle) * DDGI_MAX_TRIS);
        if (!shot->kept) return 0;
        if (count) memcpy(shot->kept, tris, sizeof(GpuDdgiTriangle) * (size_t)count);
        if (moving_count) memcpy(shot->kept + count, moving, (size_t)moving_count * sizeof *moving);
        count += moving_count;
        tris = shot->kept;
    }
    s_ddgi_shot_pose = cam.sequence;
    shot->pose = cam.sequence;
    shot->count = count;
    shot->cam = cam;
    shot->tris = tris;
    shot->turn = gpu_ddgi_turn(cam.sequence);
    shot->scene_ok = gpu_ddgi_scene(cam.sequence, &shot->scene);
    return 1;
}

/* Game thread, recording a present for the render thread: the shot rides in the command list just before it. */
static void ddgi_record_shot(float cy) {
    if (!ddgi_wanted() || s_ddgi_failed) return;
    const int slot = (int)(s_ddgi_shot_next % DDGI_SHOTS);
    if (!ddgi_shot_take(&s_ddgi_shots[slot], cy, 1)) return;
    ++s_ddgi_shot_next;
    const int32_t v[] = {slot};
    rth_rec_call(RTH_DDGI_SHOT, v, 1);
}

/* At a present: the frame's BVH, the scene's casters and added lights, the level's fitted lamps, the probes. cy is the
 * picture's shown centre row in native pixels. */
static void ddgi_update(float cy) {
    const DdgiShot *shot = NULL;
    if (rth_replaying()) {
        if (s_rthx_ddgi_shot >= 0 && s_rthx_ddgi_shot < DDGI_SHOTS) shot = &s_ddgi_shots[s_rthx_ddgi_shot];
        s_rthx_ddgi_shot = -1;
    }
    static int asked;
    if (!asked && s_ddgi_environment) {
        asked = 1;
        const char *light = getenv("PSX_DDGI_LIGHT"), *strength = getenv("PSX_DDGI_STRENGTH");
        if (strength) gl_renderer_set_ddgi_strength((float)atof(strength));
        if (light && light[0] == '1') gl_renderer_set_ddgi(1);
        if (getenv("PSX_DDGI_SHADOW_STRENGTH")) gl_renderer_set_ddgi_shadow_strength((float)atof(getenv("PSX_DDGI_SHADOW_STRENGTH")));
        if (getenv("PSX_DDGI_LAMP_STRENGTH")) gl_renderer_set_ddgi_lamp_strength((float)atof(getenv("PSX_DDGI_LAMP_STRENGTH")));
        if (getenv("PSX_DDGI_LAMP_VIEW")) s_ddgi_lamp_view = atoi(getenv("PSX_DDGI_LAMP_VIEW")) != 0;
        if (getenv("PSX_DDGI_BLOBS")) gpu_ddgi_set_hide_blobs(atoi(getenv("PSX_DDGI_BLOBS")) == 0);
        if (getenv("PSX_DDGI_SHADOWS") && getenv("PSX_DDGI_SHADOWS")[0] == '1') gl_renderer_set_ddgi_shadows(1);
        if (getenv("PSX_DDGI_LAMPS") && getenv("PSX_DDGI_LAMPS")[0] == '1') gl_renderer_set_ddgi_lamps(1);
        if (getenv("PSX_DDGI_SUN") && getenv("PSX_DDGI_SUN")[0] == '1') gl_renderer_set_ddgi_sun(1);
        if (getenv("PSX_DDGI_SUN_LIGHT")) s_ddgi_sun_light = (float)atof(getenv("PSX_DDGI_SUN_LIGHT"));
        if (getenv("PSX_DDGI_SUN_SHADE")) s_ddgi_sun_shade = (float)atof(getenv("PSX_DDGI_SUN_SHADE"));
    }
    if (!ddgi_wanted() || s_ddgi_failed || !s_raster_ok) return;
    const int probes = ddgi_probes_enabled(), sun = ddgi_sun_active();
    if (!rth_replaying() && ddgi_shot_take(&s_ddgi_shot_live, cy, 0)) shot = &s_ddgi_shot_live;
    if (!shot) return;
    const GpuDdgiTriangle *tris = shot->tris;
    const int count = shot->count;
    const GteCameraPose cam = shot->cam;

    GLint draw_fbo, read_fbo, viewport[4], program, vao, active, bound[8], blend_src[2], blend_dst[2], blend_eq[2];
    GLfloat blend_colour[4], clear_colour[4];
    GLboolean masks[4];
    glGetIntegerv(DDGI_GL_DRAW_FRAMEBUFFER_BINDING, &draw_fbo);
    glGetIntegerv(DDGI_GL_READ_FRAMEBUFFER_BINDING, &read_fbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(DDGI_GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(DDGI_GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(DDGI_GL_ACTIVE_TEXTURE, &active);
    glGetIntegerv(DDGI_GL_BLEND_SRC_RGB, &blend_src[0]);
    glGetIntegerv(DDGI_GL_BLEND_SRC_ALPHA, &blend_src[1]);
    glGetIntegerv(DDGI_GL_BLEND_DST_RGB, &blend_dst[0]);
    glGetIntegerv(DDGI_GL_BLEND_DST_ALPHA, &blend_dst[1]);
    glGetIntegerv(DDGI_GL_BLEND_EQUATION_RGB, &blend_eq[0]);
    glGetIntegerv(DDGI_GL_BLEND_EQUATION_ALPHA, &blend_eq[1]);
    glGetFloatv(DDGI_GL_BLEND_COLOR, blend_colour);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clear_colour);
    glGetBooleanv(GL_COLOR_WRITEMASK, masks);
    for (int i = 0; i < 8; ++i) {
        p_glActiveTexture(PSXGL_TEXTURE0 + (GLenum)i);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound[i]);
    }
    const GLboolean blend = glIsEnabled(GL_BLEND), scissor = glIsEnabled(GL_SCISSOR_TEST), depth = glIsEnabled(GL_DEPTH_TEST),
                    stencil = glIsEnabled(GL_STENCIL_TEST);

    if (!s_ddgi_ready && !ddgi_init()) {
        s_ddgi_failed = 1;
        s_ddgi_light = s_ddgi_shadows = s_ddgi_lamps = 0;
        gpu_ddgi_set_shadowing(0);
        ssao_mode();
        fprintf(stdout, "psxrecomp: GL probe lighting could not start, switched off\n");
    } else {
        const int timing = !s_ddgi_vk_active && getenv("PSX_DDGI") != NULL;
        if (timing) {
            if (!s_ddgi_query) p_glGenQueries(1, &s_ddgi_query);
            if (s_ddgi_query_open && s_ddgi_updates % 60u == 31u) {
                GLuint64 spent = 0;
                p_glGetQueryObjectui64v(s_ddgi_query, 0x8866 /* GL_QUERY_RESULT */, &spent);
                fprintf(stderr, "ddgi light: GPU %.3f ms an update\n", (double)spent / 1.0e6);
            }
            p_glBeginQuery(GL_TIME_ELAPSED, s_ddgi_query);
        }
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        DdgiFrame *now = &s_ddgi_frame_now;
        ddgi_level_update();
        now->level = s_ddgi_level_built;
        now->level_stamp = now->level >= 0 ? s_ddgi_level_stamps[now->level] : 0;
        now->moving_complete = shot->moving_complete && now->level_stamp &&
                               s_ddgi_level_sources[now->level] == shot->moving_revision;
        now->moving_count = shot->moving_count;
        const uint64_t build_began = timing ? SDL_GetPerformanceCounter() : 0;
        const uint64_t previous_bvh_serial = s_ddgi_bvh_serial;
        const int bvh = ddgi_build_frame(now, tris, count);
        if (timing) {
            static uint64_t build_ticks;
            static unsigned built, reused;
            build_ticks += SDL_GetPerformanceCounter() - build_began;
            if (bvh >= 0 && previous_bvh_serial == s_ddgi_bvh_serial) ++reused;
            if (++built == 60u) {
                fprintf(stderr, "lighting: BVH %.3f ms CPU a draw, %u/%u reused\n",
                        1000.0 * (double)build_ticks / ((double)SDL_GetPerformanceFrequency() * built), reused, built);
                build_ticks = built = reused = 0;
            }
        }

        now->valid = bvh >= 0;
        now->bvh = bvh;
        now->bvh_stamp = bvh >= 0 ? s_ddgi_bvh_stamps[bvh] : 0;
        now->pose = cam.sequence;
        for (int r = 0; r < 3; ++r) {
            for (int k = 0; k < 3; ++k) now->rows[r][k] = cam.rotation[r * 3 + k] / 4096.0f;
            now->rows[r][3] = (float)cam.translation[r];
        }
        /* The picture was drawn turned about the eye by the smooth turn's part of a step: the rows that read it are too. */
        psx_ddgi_turn_rows(now->rows, shot->turn);
        for (int a = 0; a < 3; ++a) now->offset[a] = (float)cam.offset[a];
        now->centre_y = (float)cam.centre_y16 / 65536.0f;
        now->focal = (float)cam.focal;
        psx_ddgi_camera_back(now->rows, now->offset, now->back, now->eye);
        static int no_grid = -1;
        if (no_grid < 0) no_grid = getenv("PSX_DDGI_NO_CASTER_GRID") != NULL;
        if (no_grid) now->grid.active = 0;
        else psx_ddgi_caster_grid(&now->grid, shot->scene_ok ? &shot->scene : NULL, &now->scene, now->eye);
        if (shot->scene_ok) now->scene = shot->scene;
        else memset(&now->scene, 0, sizeof now->scene);
        now->emitter_phase = psx_ddgi_emitter_phase(now->scene.tick, now->scene.tick_hz, 0.0f);
        now->sun_map_bank = -1;
        now->sun_map_revision = now->level >= 0 ? s_ddgi_level_revision : 0;
        now->ambient = s_ddgi_fit_now.samples ? s_ddgi_fit_now.ambient : 0.03f;
        for (int i = 0; s_ddgi_lamps && i < now->scene.muzzles && now->scene.lamps < GPU_DDGI_RENDER_LAMPS; ++i)
            now->scene.lamp[now->scene.lamps++] = now->scene.muzzle[i];
        memset(now->sun, 0, sizeof now->sun);
        memset(now->sun_colour, 0, sizeof now->sun_colour);
        memset(now->sky_fill, 0, sizeof now->sky_fill);
        now->movers.active = 0;
        memset(now->sun_detail_weight, 0, sizeof now->sun_detail_weight);
        memset(now->sun_detail_stamp, 0, sizeof now->sun_detail_stamp);
        const GpuDdgiSkyLight *profile = &s_ddgi_sky_light;
        const int authored = profile->light_scale > 0.0f;
        now->sun_look[0] = s_ddgi_sun_light * (authored ? profile->light_scale : 1.0f);
        now->sun_look[1] = s_ddgi_sun_shade * (authored ? profile->shade_scale : 1.0f);
        now->sun_look[2] = authored ? profile->spread : 1.0f;
        const int diffuse_only = ddgi_diffuse_sky();
        if ((sun || diffuse_only) && now->level >= 0) {
            if (!diffuse_only) {
                ddgi_sun_direction(profile, ddgi_current_sun_offset(), s_ddgi_fit_now.sun_dir, now->sun);
                now->sun[3] = authored ? 1.0f : s_ddgi_fit_now.sun;
            } else {
                now->sun_look[0] = now->sun_look[1] = 0.0f;
            }
            if (authored || diffuse_only) {
                memcpy(now->sun_colour, profile->colour, sizeof profile->colour);
                now->sun_colour[3] = s_ddgi_sun_light*profile->fill_scale;
#ifdef PSX_HAS_GAME_HOST
                if (profile->fill_scale > 0.0f) {
                    const float through = cloud_surface_light(s_ddgi_mission, now->sun, now->scene.tick, now->sky_fill);
                    if (diffuse_only) now->sun_colour[3] *= through;
                    else now->sun_look[0] *= through;
                }
#endif
            }
            ddgi_update_sun_maps(now);
            ddgi_mover_coverage(now, now->moving_count ? tris + count - now->moving_count : NULL);
        }
        ddgi_bounce_visibility(now, tris, count);
        static GLuint air_stamps[2];
        static unsigned air_timed;
        if (timing && !air_stamps[0]) p_glGenQueries(2, air_stamps);
        if (timing && air_timed && air_timed % 60u == 0u) {
            GLuint64 from = 0, to = 0;
            p_glGetQueryObjectui64v(air_stamps[0], 0x8866 /* GL_QUERY_RESULT */, &from);
            p_glGetQueryObjectui64v(air_stamps[1], 0x8866 /* GL_QUERY_RESULT */, &to);
            fprintf(stderr, "ddgi air: GPU %.3f ms a volume\n", (double)(to - from) / 1.0e6);
        }
        if (timing) p_glQueryCounter(air_stamps[0], GL_TIMESTAMP);
        if (now->valid) ddgi_air_update(now);
        if (timing) {
            p_glQueryCounter(air_stamps[1], GL_TIMESTAMP);
            ++air_timed;
        }
        now->probe.stamp = 0;
        if (probes && now->valid) ddgi_probe_update(now);
        s_ddgi_ctx[0].frame = *now;
        if (timing) {
            p_glEndQuery(GL_TIME_ELAPSED);
            s_ddgi_query_open = 1;
        }
        static unsigned logged;
        if (timing && ++logged % 60u == 30u) {
            int toward = 0, faces = 0;
            for (int i = 0; i < count; ++i) {
                float n[3];
                if (psx_ddgi_face_normal(&tris[i], 1.0f, n) < 1e-3f) continue;
                const float to[3] = {now->eye[0] - tris[i].world[0][0], now->eye[1] - tris[i].world[0][1], now->eye[2] - tris[i].world[0][2]};
                toward += psx_ddgi_dot3(n, to) > 0.0f;
                ++faces;
            }
            fprintf(stderr, "ddgi light: update %u, %d of %d drawn faces wind toward the eye, fit lamps %d ambient %.4f sun %.4f, "
                            "%d lamps, probes %s, camera %.0f %.0f %.0f\n",
                    s_ddgi_updates, toward, faces, s_ddgi_fit_now.lamps, s_ddgi_fit_now.ambient, s_ddgi_fit_now.sun, now->scene.lamps,
                    now->probe.stamp ? "live" : "dark", now->eye[0], now->eye[1], now->eye[2]);
            fprintf(stderr, "lighting: %d moving faces, %d reused static, matching static revision %d, %d/%d native masks, %d words, grid %d\n",
                    now->moving_count, now->partitioned, now->moving_complete, now->scene.native_masks, now->scene.casters,
                    now->scene.mask_words, now->grid.active);
        }
        glFlush();
    }

    p_glBindFramebuffer(PSXGL_DRAW_FRAMEBUFFER, (GLuint)draw_fbo);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, (GLuint)read_fbo);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    p_glUseProgram((GLuint)program);
    p_glBindVertexArray((GLuint)vao);
    for (int i = 0; i < 8; ++i) {
        p_glActiveTexture(PSXGL_TEXTURE0 + (GLenum)i);
        glBindTexture(GL_TEXTURE_2D, (GLuint)bound[i]);
    }
    p_glActiveTexture((GLenum)active);
    p_glBlendFuncSeparate((GLenum)blend_src[0], (GLenum)blend_dst[0], (GLenum)blend_src[1], (GLenum)blend_dst[1]);
    p_glBlendEquationSeparate((GLenum)blend_eq[0], (GLenum)blend_eq[1]);
    p_glBlendColor(blend_colour[0], blend_colour[1], blend_colour[2], blend_colour[3]);
    glClearColor(clear_colour[0], clear_colour[1], clear_colour[2], clear_colour[3]);
    glColorMask(masks[0], masks[1], masks[2], masks[3]);
    if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    if (depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (stencil) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
}

static void ddgi_apply_set(const DdgiApplyUniforms *u, const DdgiFrame *f, float focal_x, float focal_y, float centre_x,
                           float centre_y, int w, int h, int scale, PsxCameraProjection lens, int probes) {
    /* centre_y is the middle, row 120 of 240: the vertical look moves the horizon off it. */
    const int projected = view_lens_active(lens);
    if (!projected && f->focal > 0.0f) centre_y += (f->centre_y - 120.0f) * focal_y / f->focal;
    p_glUniform4f(u->view_lens,(float)lens.sine,(float)lens.cosine,(float)lens.compression,(float)projected);
    p_glUniform1i(u->tex, 0);
    p_glUniform1i(u->depth, 2);
    p_glUniform1i(u->irr, 3);
    p_glUniform1i(u->dist, 4);
    p_glUniform1i(u->state, 6);
    p_glUniform4f(u->ddgi, probes ? s_ddgi_strength : 0.0f, s_ddgi_light_view ? 1.0f : 0.0f, DDGI_SPACING, DDGI_FARTHEST);
    p_glUniform4f(u->proj, focal_x, focal_y, centre_x, centre_y);
    p_glUniform4f(u->texel, 1.0f / (float)w, 1.0f / (float)h, 0.0f, (float)scale);
    p_glUniform4f(u->back0, f->back[0][0], f->back[0][1], f->back[0][2], f->rows[0][3]);
    p_glUniform4f(u->back1, f->back[1][0], f->back[1][1], f->back[1][2], f->rows[1][3]);
    p_glUniform4f(u->back2, f->back[2][0], f->back[2][1], f->back[2][2], f->rows[2][3]);
    p_glUniform4f(u->offset, f->offset[0], f->offset[1], f->offset[2], 0.0f);
    p_glUniform4f(u->origin, (float)f->probe.origin[0], (float)f->probe.origin[1], (float)f->probe.origin[2], 0.0f);
    p_glUniform4f(u->fade, s_ssao_fade_from, s_ssao_fade_to, 0.0f, 0.0f);
}

static void ddgi_bind_probes(GLuint color, GLuint depth, const DdgiProbeAtlas *probe) {
    p_glActiveTexture(PSXGL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_2D, depth);
    p_glActiveTexture(PSXGL_TEXTURE0 + 3);
    glBindTexture(GL_TEXTURE_2D, probe ? probe->tex[DDGI_PROBE_IRR] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 4);
    glBindTexture(GL_TEXTURE_2D, probe ? probe->tex[DDGI_PROBE_DIST] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 6);
    glBindTexture(GL_TEXTURE_2D, probe ? probe->tex[DDGI_PROBE_STATE] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, color);
}

/* This context's programs, made the first time it asks. NULL when they could not be made. */
static DdgiContext *ddgi_context(int thread) {
    DdgiContext *ctx = &s_ddgi_ctx[thread ? 1 : 0];
    if (ctx->failed) return NULL;
    if (ctx->built) return ctx;
    if (!s_ddgi_vk_active && SDL_GL_ExtensionSupported("GL_ARB_texture_gather") && !getenv("PSX_DDGI_NO_FLAT_MASK")) {
        char *tiled = shader_variant(DDGI_MIX_FS, "#define PSX_DDGI_AO_TILES\n", "", "");
        if (tiled) ctx->mix_prog = build_program(PRESENT_VS, tiled);
        free(tiled);
        ctx->ao_tiles = ctx->mix_prog != 0;
    }
    if (!ctx->mix_prog) ctx->mix_prog = build_program(PRESENT_VS, DDGI_MIX_FS);
    char *weighted = shader_variant(DDGI_LAMP_FS, "#define PSX_DDGI_CELL_WEIGHTS\n", "", "");
    ctx->lamp_prog = weighted ? build_program(DDGI_VS, weighted) : 0;
    free(weighted);
    if (!ctx->lamp_prog) ctx->lamp_prog = build_program(DDGI_VS, DDGI_LAMP_FS);
    if (!ctx->mix_prog || !ctx->lamp_prog) {
        fprintf(stdout, "psxrecomp: GL probe lighting programs could not be made in a context\n");
        ctx->failed = 1;
        return NULL;
    }
    ctx->mu = ddgi_apply_locations(ctx->mix_prog);
    ctx->lu = ddgi_apply_locations(ctx->lamp_prog);
    ctx->mix_lamps = ddgi_uniform(ctx->mix_prog, "u_lamps");
    ctx->mix_ao_grid = ddgi_uniform(ctx->mix_prog, "u_ao_grid");
    ctx->mix_lit = ddgi_uniform(ctx->mix_prog, "u_lit");
    ctx->mix_fog = ddgi_uniform(ctx->mix_prog, "u_fog");
    ctx->mix_geo = ddgi_uniform(ctx->mix_prog, "u_lamp_geo");
    ctx->mix_air = ddgi_uniform(ctx->mix_prog, "u_lamp_air");
    ctx->mix_glow_ms = ddgi_uniform(ctx->mix_prog, "u_glow_ms");
    ctx->mix_glow_snapshot = ddgi_uniform(ctx->mix_prog, "u_glow_snapshot");
    ctx->mix_glow_source = ddgi_uniform(ctx->mix_prog, "u_glow_source");
    ctx->mix_sky_light = ddgi_uniform(ctx->mix_prog, "u_sky_light");
    ctx->mix_sky_fill = ddgi_uniform(ctx->mix_prog, "u_sky_fill");
    ctx->mix_flat_mask = ddgi_uniform(ctx->mix_prog, "u_flat_mask");
    ctx->mix_flat_valid = ddgi_uniform(ctx->mix_prog, "u_flat_valid");
    const GLuint l = ctx->lamp_prog;
    ctx->la = (DdgiLampUniforms){ddgi_uniform(l, "u_nodes"), ddgi_uniform(l, "u_tris"),   ddgi_uniform(l, "u_vram"),
                                 ddgi_uniform(l, "u_rect"),  ddgi_uniform(l, "u_size"),   ddgi_uniform(l, "u_eye"),
                                 ddgi_uniform(l, "u_count"), ddgi_uniform(l, "u_shadow"), ddgi_uniform(l, "u_caster"),
                                 ddgi_uniform(l, "u_lamp"),  ddgi_uniform(l, "u_level_nodes"), ddgi_uniform(l, "u_level_tris"),
                                 ddgi_uniform(l, "u_sun"),   ddgi_uniform(l, "u_sun_colour"), ddgi_uniform(l, "u_level"),
                                 ddgi_uniform(l, "u_fog"),   ddgi_uniform(l, "u_cast"), ddgi_uniform(l, "u_mask"),
                                 ddgi_uniform(l, "u_sunmap"), ddgi_uniform(l, "u_sunrow0"), ddgi_uniform(l, "u_sunrow1"),
                                 ddgi_uniform(l, "u_sunrow2"), ddgi_uniform(l, "u_sunlook"), ddgi_uniform(l, "u_skymap"),
                                 ddgi_uniform(l, "u_skyrow"), ddgi_uniform(l, "u_air"), ddgi_uniform(l, "u_airshot"),
                                 ddgi_uniform(l, "u_airbox"), ddgi_uniform(l, "u_airlook"), ddgi_uniform(l, "u_airtint"),
                                 ddgi_uniform(l, "u_airmode"), ddgi_uniform(l, "u_caster_grid"), ddgi_uniform(l, "u_sky_fill"),
                                 ddgi_uniform(l, "u_portal")};
    ctx->built = 1;
    return ctx;
}

static int ddgi_flat_target(DdgiContext *ctx) {
    const int made = ddgi_target(&ctx->flat_tex, &ctx->flat_fbo, ctx->ao_tiles ? DDGI_GL_RG8 : DDGI_GL_R8,
                                 ctx->lamp_w, ctx->lamp_h, ctx->ao_tiles ? DDGI_GL_RG : GL_RED, 0);
    if (wide_transfer_succeeded() && made && ctx->flat_fbo) return 1;
    if (ctx->flat_tex) glDeleteTextures(1, &ctx->flat_tex);
    if (ctx->flat_fbo) p_glDeleteFramebuffers(1, &ctx->flat_fbo);
    ctx->flat_tex = ctx->flat_fbo = 0;
    return 0;
}

static void ddgi_flat_mask(DdgiContext *ctx, GLuint shade) {
    if (ctx->flat_failed) return;
    if (!ctx->flat_prog) {
        if (getenv("PSX_DDGI_NO_FLAT_MASK")) { ctx->flat_failed = 1; return; }
        if (ctx->ao_tiles) {
            char *joint = shader_variant(DDGI_FLAT_FS,
                "#extension GL_ARB_texture_gather : require\n#define PSX_DDGI_AO_TILES\n#define main lamp_mask\n",
                "", DDGI_FLAT_AO_END);
            if (joint) ctx->flat_prog = build_program(DDGI_VS, joint);
            free(joint);
            if (!ctx->flat_prog) ctx->ao_tiles = 0;
        }
        if (!ctx->flat_prog) ctx->flat_prog = build_program(DDGI_VS, DDGI_FLAT_FS);
        if (!ctx->flat_prog) { ctx->flat_failed = 1; return; }
        p_glUseProgram(ctx->flat_prog);
        p_glUniform1i(ddgi_uniform(ctx->flat_prog, "u_lamps"), 0);
        p_glUniform1i(ddgi_uniform(ctx->flat_prog, "u_air"), 1);
        ctx->flat_air = ddgi_uniform(ctx->flat_prog, "u_has_air");
        if (ctx->ao_tiles) {
            p_glUniform1i(ddgi_uniform(ctx->flat_prog, "u_ao_shade"), 7);
            ctx->flat_has_ao = ddgi_uniform(ctx->flat_prog, "u_has_ao");
        }
    }
    if (!ctx->flat_tex) {
        GLfloat clear_colour[4];
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clear_colour);
        int made = ddgi_flat_target(ctx);
        if (!made && ctx->ao_tiles && wide_transfer_ready()) {
            /* R8 keeps the lamp mask and drops the second channel, also on resize. */
            ctx->ao_tiles = 0;
            p_glUseProgram(ctx->flat_prog);
            p_glUniform1i(ctx->flat_has_ao, 0);
            made = ddgi_flat_target(ctx);
        }
        glClearColor(clear_colour[0], clear_colour[1], clear_colour[2], clear_colour[3]);
        if (!made) {
            ctx->flat_failed = 1;
            return;
        }
    }
    p_glUseProgram(ctx->flat_prog);
    p_glUniform1i(ctx->flat_air, ctx->lamp_air);
    if (ctx->ao_tiles) {
        p_glUniform1i(ctx->flat_has_ao, shade != 0);
        p_glActiveTexture(PSXGL_TEXTURE0 + 7);
        glBindTexture(GL_TEXTURE_2D, shade ? shade : ctx->lamp_tex);
    }
    p_glActiveTexture(PSXGL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ctx->lamp_tex);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, ctx->lamp_air ? ctx->air_tex : 0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    ddgi_draw(ctx->flat_fbo, ctx->lamp_w, ctx->lamp_h);
    if (wide_get_error() == GL_NO_ERROR) ctx->flat_ready = ctx->ao_tiles && shade ? 2 : 1;
}

/* Both masks belong to the same retained frame as the eye. Unit 13 holds its R32UI texture. */
static void ddgi_upload_coverage(GLint eye, const DdgiFrame *frame, int sky) {
    if (sky && frame->movers.active)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, DDGI_MOVER_ROW, 1024, 1, DDGI_GL_RED_INTEGER, GL_UNSIGNED_INT, frame->movers.bits);
    else if (frame->blocked_paths)
        glTexSubImage2D(GL_TEXTURE_2D, 0, DDGI_BOUNCE_WORD, DDGI_MOVER_ROW, DDGI_BOUNCE_LIMIT / 32, 1,
                        DDGI_GL_RED_INTEGER, GL_UNSIGNED_INT, frame->movers.bits + DDGI_BOUNCE_WORD);
    p_glUniform4f(eye, frame->eye[0], frame->eye[1], frame->eye[2], (float)frame->blocked_paths);
}

/* The casters' shadows and the dynamic lights' light at half the picture's size, before the mix's target is bound. */
static void ddgi_lamp_pass(int thread, GLuint color, GLuint depth, float focal_x, float focal_y, float centre_x, float centre_y,
                           int w, int h, int scale, float u0, float v0, float u1, float v1, int shown_w, int shown_h,
                           PsxCameraProjection lens, int teleport_warp, GLuint shade) {
    DdgiContext *ctx = s_ddgi_ready ? ddgi_context(thread) : NULL;
    int complete = 1;
    if (ctx) ctx->lamp_ready = ctx->flat_ready = 0;
    if (!ctx || !ctx->frame.valid || !ddgi_wanted()) {
        if (s_ddgi_shadows) gpu_ddgi_set_shadow_ready(0);
        return;
    }
    const DdgiFrame *f = &ctx->frame;
    if (f->bvh < 0 || f->bvh >= DDGI_FRAME_BANKS || f->bvh_stamp != s_ddgi_bvh_stamps[f->bvh]) {
        if (s_ddgi_shadows) gpu_ddgi_set_shadow_ready(0);
        return;
    }
    const int level = f->level >= 0 && f->level < 2 && f->level_stamp == s_ddgi_level_stamps[f->level] ? f->level : -1;
    if (f->partitioned && level < 0) {
        if (s_ddgi_shadows) gpu_ddgi_set_shadow_ready(0);
        return;
    }
    const DdgiProbeAtlas *probe = ddgi_probe_atlas(f);
    if (!thread && s_ddgi_version_diag) {
        DdgiProbeReceipt *receipt = &s_ddgi_probe_receipt[0];
        receipt->left = receipt->right = receipt->expected = f->probe.stamp;
    }
    int has_shots = 0;
    if (s_ddgi_lamps) for (int i = 0; i < f->scene.lamps; ++i)
        if (f->scene.lamp[i].dynamic && f->scene.lamp[i].weight > 0.0f && f->scene.lamp[i].power > 0.0f) { has_shots = 1; break; }
    /* The warped screen position cannot reconstruct a receiver for the sun map. */
    const int sky = !teleport_warp && ((ddgi_sun_active() && f->sun[3] > 0.0f) ||
                                      (ddgi_diffuse_sky() && f->sky_fill[3] > 0.0f));
    const int emitters = !teleport_warp && s_ddgi_shadows && level >= 0 ? s_ddgi_emitter_bank[level] : 0;
    if (!s_ddgi_lamp_view && !s_ddgi_light_view && !f->air_ends && f->air_set[0] <= 0.0f &&
        f->air_set[4] <= 0.5f && !has_shots && !probe && !emitters &&
        !(s_ddgi_shadows && (f->scene.casters || sky))) return;
    if (thread && s_ddgi_shared_fence) gz_wait(1, s_ddgi_shared_fence);
    if (thread && probe && probe->ready) gz_wait(1, probe->ready);
    int lw = (int)((u1 - u0) * (float)w * 0.5f + 0.5f), lh = (int)((v1 - v0) * (float)h * 0.5f + 0.5f);
    static int full = -1;
    if (full < 0) full = getenv("PSX_DDGI_LAMP_FULL") != NULL;
    if (!full && (lw > shown_w / 3 || lh > shown_h / 3) && shown_w > 1 && shown_h > 1) {
        /* A third of the screen: a fast-firing gun's lights made the half-screen pass the frame's heaviest at 1440p. */
        const float fit = fminf((float)(shown_w / 3) / (float)lw, (float)(shown_h / 3) / (float)lh);
        if (fit < 1.0f) { lw = (int)((float)lw * fit + 0.5f); lh = (int)((float)lh * fit + 0.5f); }
    }
    if (lw <= 0 || lh <= 0) { if (s_ddgi_shadows) gpu_ddgi_set_shadow_ready(0); return; }
    static const GLenum targets[3] = {PSXGL_COLOR_ATTACHMENT0, PSXGL_COLOR_ATTACHMENT0 + 1, PSXGL_COLOR_ATTACHMENT0 + 2};
    if (!ctx->lamp_fbo || ctx->lamp_w != lw || ctx->lamp_h != lh) {
        if (ctx->lamp_fbo) p_glDeleteFramebuffers(1, &ctx->lamp_fbo);
        if (ctx->lamp_tex) glDeleteTextures(1, &ctx->lamp_tex);
        if (ctx->geo_tex) glDeleteTextures(1, &ctx->geo_tex);
        if (ctx->air_tex) glDeleteTextures(1, &ctx->air_tex);
        if (ctx->flat_tex) glDeleteTextures(1, &ctx->flat_tex);
        if (ctx->flat_fbo) p_glDeleteFramebuffers(1, &ctx->flat_fbo);
        ctx->flat_tex = ctx->flat_fbo = 0;
        ctx->lamp_fbo = ctx->lamp_tex = ctx->geo_tex = ctx->air_tex = 0;
        GLfloat clear_colour[4];
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clear_colour);
        int made = ddgi_target(&ctx->lamp_tex, &ctx->lamp_fbo, DDGI_GL_RGBA16F, lw, lh, GL_RGBA, 0);
        if (made) {
            ctx->geo_tex = make_tex(DDGI_GL_RGBA16F, lw, lh, GL_RGBA, GL_FLOAT);
            glBindTexture(GL_TEXTURE_2D, ctx->geo_tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            p_glBindFramebuffer(PSXGL_FRAMEBUFFER, ctx->lamp_fbo);
            p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0 + 1, GL_TEXTURE_2D, ctx->geo_tex, 0);
            ctx->air_tex = make_tex(DDGI_GL_RGBA16F, lw, lh, GL_RGBA, GL_FLOAT);
            glBindTexture(GL_TEXTURE_2D, ctx->air_tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0 + 2, GL_TEXTURE_2D, ctx->air_tex, 0);
            p_glDrawBuffers(3, targets);
            made = ctx->geo_tex && ctx->air_tex && p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER) == PSXGL_FRAMEBUFFER_COMPLETE;
        }
        glClearColor(clear_colour[0], clear_colour[1], clear_colour[2], clear_colour[3]);
        if (!made) { if (s_ddgi_shadows) gpu_ddgi_set_shadow_ready(0); return; }
        ctx->lamp_w = lw;
        ctx->lamp_h = lh;
        ctx->lamp_air = 1;
    }
    /* Both presenting threads come here: a shared buffer raced. */
    float casters[GPU_DDGI_CASTERS * 2 * 4], pictures[GPU_DDGI_CASTERS * 3 * 4], lamps[GPU_DDGI_RENDER_LAMPS * 3 * 4];
    float receivers[GPU_DDGI_CASTERS * 3 * 4];
    const GpuDdgiScene *scene = &f->scene;
    const int shadows = s_ddgi_shadows, lit = s_ddgi_lamps;
    int caster_count = scene->casters, lamp_count = 0;
    for (int i = 0; i < caster_count; ++i) {
        const GpuDdgiCaster *c = &scene->caster[i];
        float *at = &casters[i * 8];
        at[0] = c->centre[0];
        at[1] = c->centre[1];
        at[2] = c->centre[2];
        at[3] = c->across;
        at[4] = c->tall;
        at[5] = c->contact_axis[0];
        at[6] = c->contact_axis[1];
        at[7] = (float)c->contact;
        float *picture = &pictures[i * 12];
        picture[0] = c->half_width;
        picture[1] = c->half_height;
        picture[2] = c->side[0];
        picture[3] = c->side[1];
        memcpy(picture + 4, c->picture, sizeof c->picture);
        picture[7] = c->receiver.depth;
        picture[8] = (float)c->mask_offset;
        picture[9] = (float)c->mask_width;
        picture[10] = (float)c->mask_height;
        picture[11] = (float)c->offscreen;
        const GpuDdgiReceiver *receiver = &c->receiver;
        float *row = &receivers[i * 12];
        memcpy(row, receiver->to_u, sizeof receiver->to_u);
        row[3] = receiver->centre[0];
        memcpy(row + 4, receiver->to_v, sizeof receiver->to_v);
        row[7] = receiver->centre[1];
        row[8] = (float)receiver->mask_offset;
        row[9] = (float)receiver->mask_width;
        row[10] = (float)receiver->mask_height;
        row[11] = receiver->centre[2];
    }
    const int fitted = shadows && level >= 0 && s_ddgi_lamp_count[level];
    lamp_count = ddgi_pack_lamps(f, lamps);
    glDisable(GL_BLEND);
    ddgi_bind_probes(color, depth, probe);
    p_glActiveTexture(PSXGL_TEXTURE0 + 7);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_nodes_tex[f->bvh]);
    p_glActiveTexture(PSXGL_TEXTURE0 + 8);
    glBindTexture(GL_TEXTURE_2D, s_ddgi_tris_tex[f->bvh]);
    p_glActiveTexture(PSXGL_TEXTURE0 + 9);
    glBindTexture(GL_TEXTURE_2D, s_raw_tex);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUseProgram(ctx->lamp_prog);
    ddgi_apply_set(&ctx->lu, f, focal_x, focal_y, centre_x, centre_y, w, h, scale, lens, probe != NULL);
    p_glUniform1i(ctx->la.nodes, 7);
    p_glUniform1i(ctx->la.tris, 8);
    p_glUniform1i(ctx->la.vram, 9);
    p_glActiveTexture(PSXGL_TEXTURE0 + 10);
    glBindTexture(GL_TEXTURE_2D, level >= 0 ? s_ddgi_level_nodes_tex[level] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 11);
    glBindTexture(GL_TEXTURE_2D, level >= 0 ? s_ddgi_level_tris_tex[level] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 12);
    if (!ctx->cast_tex) {
        ctx->cast_tex = make_tex(DDGI_GL_RGBA32F, 3,
            2 * GPU_DDGI_CASTERS + GPU_DDGI_RENDER_LAMPS - GPU_DDGI_FAST_LAMPS, GL_RGBA, GL_FLOAT);
        ctx->cast_rows = 0;
    }
    glBindTexture(GL_TEXTURE_2D, ctx->cast_tex);
    const size_t cast_bytes = (size_t)caster_count * 12 * sizeof(float);
    const int refill = s_ddgi_vk_active || caster_count > ctx->cast_rows;
    const int pictures_changed = caster_count && (refill || memcmp(ctx->picture_cache, pictures, cast_bytes));
    const int receivers_changed = caster_count && (refill || memcmp(ctx->receiver_cache, receivers, cast_bytes));
    if (pictures_changed)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3, caster_count, GL_RGBA, GL_FLOAT, pictures);
    if (receivers_changed)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, GPU_DDGI_CASTERS, 3, caster_count, GL_RGBA, GL_FLOAT, receivers);
    if (lamp_count > GPU_DDGI_FAST_LAMPS)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 2 * GPU_DDGI_CASTERS, 3, lamp_count - GPU_DDGI_FAST_LAMPS,
                        GL_RGBA, GL_FLOAT, lamps + GPU_DDGI_FAST_LAMPS * 12);
    p_glActiveTexture(PSXGL_TEXTURE0 + 13);
    if (!ctx->mask_tex) {
        ctx->mask_tex = make_tex(DDGI_GL_R32UI, 1024, (GPU_DDGI_SCENE_MASK_WORDS + DDGI_CASTER_GRID_WORDS) / 1024 + 1,
                                 DDGI_GL_RED_INTEGER, GL_UNSIGNED_INT);
        ctx->mask_valid = ctx->grid_valid = 0;
    }
    glBindTexture(GL_TEXTURE_2D, ctx->mask_tex);
    const size_t mask_bytes = (size_t)scene->mask_words * sizeof(uint32_t);
    const int mask_changed = !ctx->mask_valid || ctx->mask_words != scene->mask_words ||
                             memcmp(ctx->mask_cache, scene->mask_data, mask_bytes);
    if (mask_changed && mask_bytes)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1024, (scene->mask_words + 1023) / 1024,
                        DDGI_GL_RED_INTEGER, GL_UNSIGNED_INT, scene->mask_data);
    const int grid_changed = f->grid.active && (!ctx->grid_valid || memcmp(ctx->grid_cache, f->grid.cells, sizeof ctx->grid_cache));
    if (grid_changed)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, GPU_DDGI_SCENE_MASK_WORDS / 1024, 1024, DDGI_CASTER_GRID_WORDS / 1024,
                        DDGI_GL_RED_INTEGER, GL_UNSIGNED_INT, f->grid.cells);
    ddgi_upload_coverage(ctx->la.eye, f, sky);
    if (wide_get_error() != GL_NO_ERROR || !ctx->mask_tex || !ctx->cast_tex) {
        ctx->cast_rows = ctx->mask_valid = ctx->grid_valid = 0;
        complete = 0;
        goto cleanup;
    }
    ctx->cast_rows = s_ddgi_vk_active ? 0 : caster_count;
    if (ctx->cast_rows && pictures_changed) memcpy(ctx->picture_cache, pictures, cast_bytes);
    if (ctx->cast_rows && receivers_changed) memcpy(ctx->receiver_cache, receivers, cast_bytes);
    if (mask_changed) {
        memcpy(ctx->mask_cache, scene->mask_data, mask_bytes);
        ctx->mask_words = scene->mask_words;
        ctx->mask_valid = 1;
    }
    if (grid_changed) {
        memcpy(ctx->grid_cache, f->grid.cells, sizeof ctx->grid_cache);
        ctx->grid_valid = 1;
    }
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform1i(ctx->la.cast, 12);
    p_glUniform1i(ctx->la.mask, 13);
    p_glActiveTexture(PSXGL_TEXTURE0 + DDGI_SUN_UNIT);
    const DdgiSunMaps *sun_maps = sky ? ddgi_sun_maps_for(f) : NULL;
    const int maps = sun_maps != NULL;
    const int directional = maps && f->sun[3] > 0.0f;
    glBindTexture(GL_TEXTURE_2D, directional ? sun_maps->texture[0] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + DDGI_SKY_UNIT);
    glBindTexture(GL_TEXTURE_2D, maps ? sun_maps->texture[1] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform1i(ctx->la.sunmap, DDGI_SUN_UNIT);
    p_glUniform1i(ctx->la.skymap, DDGI_SKY_UNIT);
    const GLint sun_rows[3] = {ctx->la.sunrow0, ctx->la.sunrow1, ctx->la.sunrow2};
    if (maps) {
        for (int r = 0; r < 3; ++r)
            p_glUniform4fv(sun_rows[r], 1, sun_maps->rows[0][r]);
        float sky_rows[DDGI_ATLAS_UNIFORMS][4] = {0};
        memcpy(sky_rows, sun_maps->rows[1], DDGI_SKY_MAPS * sizeof sun_maps->rows[0]);
        sky_rows[DDGI_ATLAS_LAYOUT][0] = (float)f->movers.active;
        for (int detail = 0; detail < 2; ++detail) {
            if (!f->sun_detail_stamp[detail] || f->sun_detail_weight[detail] <= 0.0f) continue;
            for (int tile = DDGI_SUN_DETAIL; tile <= DDGI_SUN_DETAIL_LAST; ++tile) {
                if (!sun_maps->ready[tile] || f->sun_detail_stamp[detail] != sun_maps->detail_stamp[tile - DDGI_SUN_DETAIL]) continue;
                memcpy(sky_rows + 3 * (DDGI_SKY_MAPS + detail), sun_maps->rows[tile], sizeof sun_maps->rows[0]);
                sky_rows[DDGI_ATLAS_LAYOUT][1 + detail] = (float)(tile - 1);
                sky_rows[DDGI_ATLAS_LAYOUT + 1][detail] = f->sun_detail_weight[detail];
                break;
            }
        }
        p_glUniform4fv(ctx->la.skyrow, DDGI_ATLAS_UNIFORMS, &sky_rows[0][0]);
    }
    p_glUniform4f(ctx->la.sunlook, f->sun_look[0], f->sun_look[1], f->sun_look[2], maps ? 1.0f : 0.0f);
    p_glUniform4fv(ctx->la.sky_fill, 1, f->sky_fill);
    p_glActiveTexture(PSXGL_TEXTURE0 + 5);
    glBindTexture(GL_TEXTURE_2D, f->air >= 0 ? s_ddgi_air_tex[f->air] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, f->air >= 0 ? s_ddgi_air_shot[f->air] : 0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform1i(ctx->la.air, 5);
    p_glUniform1i(ctx->la.airshot, 1);
    p_glUniform4f(ctx->la.airbox, f->air_box[0], f->air_box[1], f->air_box[2], f->air >= 0 ? f->air_box[3] : 0.0f);
    /* The air reaches as far as the fog leaves anything, a long way where there is none. */
    const float air_far = s_fade_rows > 1 && s_fade_step > 0.0f ? s_fade_start + s_fade_step * (float)s_fade_rows : 8000.0f;
    const float air_density = s_ddgi_shadows && !teleport_warp && (f->air >= 0 || directional) ? f->air_set[0] : 0.0f;
    const char *dump_path = s_ddgi_vk_active ? NULL : getenv("PSX_DDGI_AIR_DUMP"), *dump_at = getenv("PSX_DDGI_AIR_DUMP_AT");
    const int sky_target = maps && (f->sun_colour[0] + f->sun_colour[1] + f->sun_colour[2]) > 0.0f && !f->air_ends;
    const int sky_weights = sky_target && f->sky_fill[3] > 0.0f &&
                            !s_ddgi_lamp_view && f->air_set[4] <= 0.5f && !(dump_path && dump_at);
    const int air_target = sky_weights ? 2 : (f->air_ends || f->air_set[4] > 0.5f || (dump_path && dump_at) || sky_target);
    if (ctx->lamp_air != air_target) {
        p_glBindFramebuffer(PSXGL_FRAMEBUFFER, ctx->lamp_fbo);
        p_glDrawBuffers(air_target ? 3 : 2, targets);
        ctx->lamp_air = air_target;
    }
    const float beam = directional ? f->air_set[1] * f->sun_look[0] : 0.0f;
    const int air_steps = directional ? 16 : 8;
    p_glUniform4f(ctx->la.airlook, air_density, beam, (float)air_steps,
                  fminf(air_far, 12000.0f));
    /* The fog's colour gives the air its hue, at the same brightness. */
    const float clear_lum = 0.2126f * s_clear_rgb[0] + 0.7152f * s_clear_rgb[1] + 0.0722f * s_clear_rgb[2];
    float tint[3] = {1.0f, 1.0f, 1.0f};
    if (s_clear_known && clear_lum > 0.02f)
        for (int k = 0; k < 3; ++k) tint[k] = 0.5f + 0.5f * s_clear_rgb[k] / clear_lum;
    const float air_mode = f->air_ends ? 2.0f : f->air_set[4] > 0.5f ? 0.0f : dump_path && dump_at ? 0.25f : 1.0f;
    p_glUniform4f(ctx->la.airtint, tint[0], tint[1], tint[2], air_mode);
    p_glUniform4f(ctx->la.airmode, f->air_open ? 1.0f : 0.10f, 0.20f, (float)sky_weights, f->air_set[3]);
    p_glUniform1i(ctx->la.level_nodes, 10);
    p_glUniform1i(ctx->la.level_tris, 11);
    p_glUniform4f(ctx->la.level, level >= 0 ? 1.0f : 0.0f, level >= 0 && f->moving_complete ? 1.0f : 0.0f,
                   f->moving_count ? 1.0f : 0.0f, level < 0 ? 0.0f : f->partitioned ? 2.0f : (float)f->overrides);
    p_glUniform4f(ctx->la.sun, f->sun[0], f->sun[1], f->sun[2], sky ? f->sun[3] : 0.0f);
    p_glUniform4f(ctx->la.sun_colour, f->sun_colour[0], f->sun_colour[1], f->sun_colour[2], sky ? f->sun_colour[3] : 0.0f);
    const float fog_length = s_fade_step * (float)s_fade_rows;
    p_glUniform4f(ctx->la.fog, s_fade_start, fog_length, s_fade_side, s_fade_rows > 1 && fog_length > 0.0f ? 1.0f : 0.0f);
    p_glUniform4f(ctx->la.rect, u0, v0, u1, v1);
    p_glUniform4f(ctx->la.size, (float)lw, (float)lh, (float)emitters, f->emitter_phase);
    const float *pad = emitters ? s_ddgi_pad[level] : NULL;
    if (pad && pad[3]) {
        const float delta[3] = {pad[0]-f->eye[0],pad[1]-f->eye[1],pad[2]-f->eye[2]};
        if (psx_ddgi_dot3(delta,delta) >= 8192.f*8192.f) pad = NULL;
    }
    if (pad) p_glUniform4fv(ctx->la.portal, 1, pad);
    else p_glUniform4f(ctx->la.portal, 0, 0, 0, 0);
    p_glUniform4f(ctx->la.count, (float)caster_count, (float)lamp_count, (float)fitted, f->ambient * s_ddgi_shadow_fill);
    p_glUniform4f(ctx->la.caster_grid, (float)f->grid.origin[0], (float)f->grid.origin[1], (float)f->grid.origin[2],
                   f->grid.active ? 1.0f : 0.0f);
    p_glUniform4f(ctx->la.shadow, shadows ? 0.85f * s_ddgi_shadow_strength : 0.0f,
                   shadows && f->scene.contact_shadows ? 0.45f * s_ddgi_contact : 0.0f, 0.8f,
                  lit ? s_ddgi_lamp_strength : 0.0f);
    if (caster_count) p_glUniform4fv(ctx->la.caster, caster_count * 2, casters);
    const int fast_lamps = lamp_count < GPU_DDGI_FAST_LAMPS ? lamp_count : GPU_DDGI_FAST_LAMPS;
    if (fast_lamps) p_glUniform4fv(ctx->la.lamp, fast_lamps * 3, lamps);
    static GLuint timer[2];
    static unsigned passes[2];
    const int slot = thread ? 1 : 0, timing = !s_ddgi_vk_active && getenv("PSX_DDGI") != NULL;
    if (timing) {
        if (!timer[slot]) p_glGenQueries(1, &timer[slot]);
        else if (passes[slot] % 120u == 119u) {
            GLuint64 spent = 0;
            p_glGetQueryObjectui64v(timer[slot], 0x8866 /* GL_QUERY_RESULT */, &spent);
            fprintf(stderr, "ddgi lamps %d: GPU %.3f ms a pass at %dx%d\n", slot, (double)spent / 1.0e6, lw, lh);
        }
        p_glBeginQuery(GL_TIME_ELAPSED, timer[slot]);
    }
    ddgi_draw(ctx->lamp_fbo, lw, lh);
    if (timing) {
        p_glEndQuery(GL_TIME_ELAPSED);
        ++passes[slot];
    }
    if (wide_get_error() != GL_NO_ERROR) { complete = 0; goto cleanup; }
    {   /* PSX_DDGI_AIR_DUMP=<file> at lamp pass PSX_DDGI_AIR_DUMP_AT: the air target and what made it, for the offline reference */
        static unsigned air_passes;
        if (dump_path && dump_at && ++air_passes == (unsigned)atoi(dump_at)) {
            float *pixels = (float *)malloc(sizeof(float) * 4u * (size_t)lw * (size_t)lh);
            FILE *out = pixels ? fopen(dump_path, "wb") : NULL;
            if (out) {
                glReadBuffer(PSXGL_COLOR_ATTACHMENT0 + 2);
                glReadPixels(0, 0, lw, lh, GL_RGBA, GL_FLOAT, pixels);
                glReadBuffer(PSXGL_COLOR_ATTACHMENT0);
                const float far_air = s_fade_rows > 1 && s_fade_step > 0.0f ? s_fade_start + s_fade_step * (float)s_fade_rows : 8000.0f;
                fprintf(out, "air %d %d eye %.3f %.3f %.3f sun %.6f %.6f %.6f density %.6f sun_strength %.4f steps %d far %.1f "
                        "fog %.3f %.3f %.4f %d box %.1f %.1f %.1f %.1f level %d ends %d tint %.4f %.4f %.4f\n", lw, lh, f->eye[0], f->eye[1], f->eye[2],
                        f->sun[0], f->sun[1], f->sun[2], air_density, beam, air_steps,
                        fminf(far_air, 12000.0f), s_fade_start, fog_length, s_fade_side, s_fade_rows > 1 && fog_length > 0.0f,
                        f->air_box[0], f->air_box[1], f->air_box[2], f->air_box[3], f->level, f->air_ends, tint[0], tint[1], tint[2]);
                fwrite(pixels, sizeof(float) * 4u, (size_t)lw * (size_t)lh, out);
                const float empty[3][4] = {0};
                fwrite(maps ? sun_maps->rows[0] : empty, sizeof empty, 1, out);
                float *map = directional ? (float *)malloc(sizeof(float) * DDGI_SUNMAP * DDGI_SUNMAP) : NULL;
                if (map) {
                    p_glActiveTexture(PSXGL_TEXTURE0 + DDGI_SUN_UNIT);
                    glGetTexImage(GL_TEXTURE_2D, 0, 0x1902 /* GL_DEPTH_COMPONENT */, GL_FLOAT, map);
                    p_glActiveTexture(PSXGL_TEXTURE0);
                    fwrite(map, sizeof(float), (size_t)DDGI_SUNMAP * DDGI_SUNMAP, out);
                    free(map);
                }
                fclose(out);
            }
            free(pixels);
        }
    }
    ddgi_flat_mask(ctx, shade);
cleanup:
    p_glActiveTexture(PSXGL_TEXTURE0 + 7);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 8);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 9);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 10);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 11);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 12);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 13);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + DDGI_SUN_UNIT);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + DDGI_SKY_UNIT);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 5);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    ctx->lamp_ready = complete;
    if (s_ddgi_version_diag && complete && probe) {
        DdgiProbeReceipt *receipt = &s_ddgi_probe_receipt[thread != 0];
        receipt->bound = probe->stamp;
        receipt->bank = f->probe.bank;
        memcpy(receipt->origin, f->probe.origin, sizeof receipt->origin);
    }
    if (s_ddgi_shadows) gpu_ddgi_set_shadow_ready(complete ? f->scene.epoch : 0u);
}

/* The shading's mix pass with the probes' and the lamps' light, when either has something to give. 0: the plain mix is used. */
static int ddgi_mix_begin(int thread, GLuint color, GLuint depth, DdgiGlow glow, float focal_x, float focal_y, float centre_x, float centre_y, int w,
                          int h, int scale, float u0, float v0, float u1, float v1, float span_x, float span_y, float view,
                          float grown, PsxCameraProjection lens, float grid_x, float grid_y) {
    DdgiContext *ctx = s_ddgi_ready ? ddgi_context(thread) : NULL;
    if (!ctx || !ctx->frame.valid) return 0;
    if (!ctx->lamp_ready) return 0;
    ddgi_bind_probes(color, depth, NULL);
    p_glActiveTexture(PSXGL_TEXTURE0 + 7);
    glBindTexture(GL_TEXTURE_2D, ctx->lamp_tex);
    p_glActiveTexture(PSXGL_TEXTURE0 + 8);
    glBindTexture(GL_TEXTURE_2D, ctx->geo_tex);
    p_glActiveTexture(PSXGL_TEXTURE0 + 9);
    glBindTexture(GL_TEXTURE_2D, ctx->lamp_air ? ctx->air_tex : 0);
    if (glow.source > 0) {
        p_glActiveTexture(PSXGL_TEXTURE0 + 10);
        glBindTexture(PSXGL_TEXTURE_2D_MULTISAMPLE, glow.texture);
    } else if (glow.source == DDGI_GLOW_SNAPSHOT) {
        p_glActiveTexture(PSXGL_TEXTURE0 + 11);
        glBindTexture(GL_TEXTURE_2D, glow.texture);
    }
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUseProgram(ctx->mix_prog);
    ddgi_apply_set(&ctx->mu, &ctx->frame, focal_x, focal_y, centre_x, centre_y, w, h, scale, lens, 0);
    p_glUniform1i(ctx->mu.shade, 1);
    p_glUniform4f(ctx->mix_ao_grid, grid_x, grid_y, scale*(1.0f/w), scale*(1.0f/h));
    p_glUniform1i(ctx->mix_lamps, 7);
    p_glUniform1i(ctx->mix_geo, 8);
    p_glUniform1i(ctx->mix_air, 9);
    p_glUniform1i(ctx->mix_glow_ms, 10);
    p_glUniform1i(ctx->mix_glow_snapshot, 11);
    p_glUniform1i(ctx->mix_glow_source, glow.source);
    p_glActiveTexture(PSXGL_TEXTURE0 + 12);
    glBindTexture(GL_TEXTURE_2D, ctx->flat_ready ? ctx->flat_tex : 0);
    p_glActiveTexture(PSXGL_TEXTURE0);
    p_glUniform1i(ctx->mix_flat_mask, 12);
    p_glUniform1i(ctx->mix_flat_valid, ctx->flat_ready);
    p_glUniform4f(ctx->mix_sky_light, ctx->frame.sun_colour[0], ctx->frame.sun_colour[1], ctx->frame.sun_colour[2],
                  ctx->frame.air_ends || glow.source == DDGI_GLOW_UNAVAILABLE ? 0.0f : 1.0f);
    if (ctx->lamp_air == 2) p_glUniform4fv(ctx->mix_sky_fill, 1, ctx->frame.sky_fill);
    /* A ray endpoint dump holds world coordinates, not scattered light. */
    const int endpoints = ctx->frame.air_ends && ctx->frame.sky_fill[3] > 0.0f;
    p_glUniform4f(ctx->mix_lit, 1.0f, s_ddgi_lamp_view ? 1.0f : 0.0f, ctx->frame.air_set[4] > 0.5f ? 1.0f : 0.0f,
                  endpoints ? 0.0f : (float)ctx->lamp_air);
    const float fog_length = s_fade_step * (float)s_fade_rows;
    p_glUniform4f(ctx->mix_fog, s_fade_start, fog_length, s_fade_side, s_fade_rows > 1 && fog_length > 0.0f ? 1.0f : 0.0f);
    p_glUniform4f(ctx->mu.uv_rect, u0, v0, u1, v1);
    p_glUniform4f(ctx->mu.span, span_x, span_y, view, grown);
    return 1;
}

/* The presenter's frame at alpha between the two it draws between: the camera and the paired casters and lights moved along. */
static void ddgi_present_between(const DdgiFrame *before, const DdgiFrame *after, float alpha) {
    DdgiFrame *shown = &s_ddgi_ctx[1].frame;
    const DdgiProbePicture probes = psx_ddgi_causal_probe(before->valid ? &before->probe : NULL,
                                                        after->valid ? &after->probe : NULL, alpha);
    if (s_ddgi_version_diag)
        s_ddgi_probe_receipt[1] = (DdgiProbeReceipt){.left = before->valid ? before->probe.stamp : 0,
                                                  .right = after->valid ? after->probe.stamp : 0, .expected = probes.stamp,
                                                  .mode = 1};
    if (before->valid && alpha <= 0.0f) {
        *shown = *before;
        return;
    }
    *shown = *after;
    shown->probe = probes;
    if (!after->valid || !before->valid || alpha >= 1.0f) return;
    if (before->scene.epoch != after->scene.epoch) { shown->valid = 0; return; }
    if (before->pose == after->pose) return;
    const float keep = 1.0f - (alpha < 0.0f ? 0.0f : alpha);
    const uint32_t ticks = after->scene.tick - before->scene.tick;
    if (after->scene.tick_hz > 0 && after->scene.tick_hz == before->scene.tick_hz && ticks <= 6u)
        shown->emitter_phase = psx_ddgi_emitter_phase(after->scene.tick, after->scene.tick_hz, keep * (float)ticks);
    psx_ddgi_camera_between(before->rows, before->offset, after->rows, after->offset, keep, shown->rows, shown->offset,
                            shown->back, shown->eye);
    float sum = 0.0f;
    for (int k = 0; k < 3; ++k) sum += shown->eye[k] + shown->back[k][0] + shown->back[k][1] + shown->back[k][2] + shown->rows[k][3];
    if (!isfinite(sum)) {
        const DdgiFrame *nearer = keep > 0.5f ? before : after;
        memcpy(shown->rows, nearer->rows, sizeof shown->rows);
        memcpy(shown->offset, nearer->offset, sizeof shown->offset);
        memcpy(shown->back, nearer->back, sizeof shown->back);
        memcpy(shown->eye, nearer->eye, sizeof shown->eye);
    }
    shown->centre_y = before->centre_y * keep + after->centre_y * (1.0f - keep);
    if (before->sky_fill[3] > 0.0f && after->sky_fill[3] > 0.0f && ticks <= 6u) {
        shown->sun_look[0] += keep * (before->sun_look[0] - after->sun_look[0]);
        shown->sun_colour[3] += keep * (before->sun_colour[3] - after->sun_colour[3]);
        for (int i = 0; i < 3; ++i) shown->sky_fill[i] += keep * (before->sky_fill[i] - after->sky_fill[i]);
    }
    if (before->sun_map_bank == after->sun_map_bank && before->sun_map_revision == after->sun_map_revision &&
        !memcmp(before->sun, after->sun, sizeof after->sun)) {
        if (before->sun_detail_stamp[0] == after->sun_detail_stamp[0]) {
            shown->sun_detail_weight[0] = before->sun_detail_weight[0] * keep + after->sun_detail_weight[0] * (1.0f - keep);
        } else {
            shown->sun_detail_stamp[0] = before->sun_detail_stamp[0];
            shown->sun_detail_weight[0] = before->sun_detail_weight[0] * keep;
            shown->sun_detail_stamp[1] = after->sun_detail_stamp[0];
            shown->sun_detail_weight[1] = after->sun_detail_weight[0] * (1.0f - keep);
        }
    }
    if (after->scene.before != before->scene.pose) return;
    if (shown->grid.before_pose != before->scene.pose) shown->grid.active = 0;
    for (int i = 0; i < shown->scene.casters; ++i) {
        GpuDdgiCaster *c = &shown->scene.caster[i];
        if (c->previous < 0 || c->previous >= before->scene.casters) continue;
        const GpuDdgiCaster *was = &before->scene.caster[c->previous];
        psx_ddgi_picture_between(c, was, keep);
        if (c->receiver.depth > 0.0f && was->receiver.depth > 0.0f) {
            for (int axis = 0; axis < 3; ++axis)
                c->receiver.centre[axis] += keep * (was->receiver.centre[axis] - c->receiver.centre[axis]);
            c->receiver.depth += keep * (was->receiver.depth - c->receiver.depth);
        }
        for (int a = 0; a < 3; ++a) {
            c->centre[a] = was->centre[a] * keep + c->centre[a] * (1.0f - keep);
        }
        c->across = was->across * keep + c->across * (1.0f - keep);
        c->tall = was->tall * keep + c->tall * (1.0f - keep);
        c->depth = was->depth * keep + c->depth * (1.0f - keep);
        if (c->contact == was->contact) {
            const float x = was->contact_axis[0] * keep + c->contact_axis[0] * (1.0f - keep);
            const float z = was->contact_axis[1] * keep + c->contact_axis[1] * (1.0f - keep);
            const float length = sqrtf(x * x + z * z);
            if (length > 0.2f) {
                c->contact_axis[0] = x / length;
                c->contact_axis[1] = z / length;
            }
        }
    }
    for (int i = 0; i < shown->scene.lamps; ++i) {
        GpuDdgiLamp *l = &shown->scene.lamp[i];
        if (l->previous < 0 || l->previous >= before->scene.lamps) continue;
        const GpuDdgiLamp *was = &before->scene.lamp[l->previous];
        for (int a = 0; a < 3; ++a) l->position[a] = was->position[a] * keep + l->position[a] * (1.0f - keep);
        l->weight = was->weight * keep + l->weight * (1.0f - keep);
    }
}

static void ddgi_capture_set(void) {
    gpu_ddgi_set_capture(ddgi_wanted());
    gpu_ddgi_set_shadowing(s_ddgi_shadows);
    s_ddgi_shot_pose = 0;
    if (!ddgi_probes_enabled()) {
        s_ddgi_probe_min_stamp = s_ddgi_probe_serial + 1u;
        s_ddgi_probe_reset = 1;
    }
}

void gl_renderer_set_ddgi(int enabled) {
    GL_RT_SYNC(__func__);
    s_ddgi_light = enabled != 0 && !s_ddgi_failed;
    ddgi_capture_set();
    ssao_mode();
}
int gl_renderer_ddgi(void) { return s_ddgi_light; }
void gl_renderer_set_ddgi_strength(float strength) { GL_RT_SYNC(__func__); s_ddgi_strength = strength < 0.0f ? 0.0f : strength > 2.0f ? 2.0f : strength; }
float gl_renderer_ddgi_strength(void) { return s_ddgi_strength; }
void gl_renderer_set_ddgi_view(int enabled) { GL_RT_SYNC(__func__); s_ddgi_light_view = enabled != 0; }
int gl_renderer_ddgi_view(void) { return s_ddgi_light_view; }
void gl_renderer_set_ddgi_shadows(int enabled) {
    GL_RT_SYNC(__func__);
    s_ddgi_shadows = enabled != 0 && !s_ddgi_failed;
    ddgi_capture_set();
    ssao_mode();
}
int gl_renderer_ddgi_shadows(void) { return s_ddgi_shadows; }
void gl_renderer_set_ddgi_shadow_strength(float strength) {
    GL_RT_SYNC(__func__);
    s_ddgi_shadow_strength = strength < 0.0f ? 0.0f : strength > 4.0f ? 4.0f : strength;
}
float gl_renderer_ddgi_shadow_strength(void) { return s_ddgi_shadow_strength; }
void gl_renderer_set_ddgi_shadow_fill(float share) { GL_RT_SYNC(__func__); s_ddgi_shadow_fill = share < 0.0f ? 0.0f : share > 1.0f ? 1.0f : share; }
float gl_renderer_ddgi_shadow_fill(void) { return s_ddgi_shadow_fill; }
void gl_renderer_set_ddgi_contact(float strength) { GL_RT_SYNC(__func__); s_ddgi_contact = strength < 0.0f ? 0.0f : strength > 2.0f ? 2.0f : strength; }
float gl_renderer_ddgi_contact(void) { return s_ddgi_contact; }
void gl_renderer_set_ddgi_lamps(int enabled) {
    GL_RT_SYNC(__func__);
    s_ddgi_lamps = enabled != 0 && !s_ddgi_failed;
    ddgi_capture_set();
    ssao_mode();
}
int gl_renderer_ddgi_lamps(void) { return s_ddgi_lamps; }
void gl_renderer_set_ddgi_lamp_strength(float strength) {
    GL_RT_SYNC(__func__);
    s_ddgi_lamp_strength = strength < 0.0f ? 0.0f : strength > 4.0f ? 4.0f : strength;
}
float gl_renderer_ddgi_lamp_strength(void) { return s_ddgi_lamp_strength; }
void gl_renderer_set_ddgi_air(int enabled) { GL_RT_SYNC(__func__); s_ddgi_air_on = enabled != 0; }
int gl_renderer_ddgi_air(void) { return s_ddgi_air_on; }
void gl_renderer_set_ddgi_air_open(int enabled) { GL_RT_SYNC(__func__); s_ddgi_air_open = enabled != 0; }
int gl_renderer_ddgi_air_open(void) { return s_ddgi_air_open; }
static void ddgi_air_amount_set(int which, float amount) {
    GL_RT_SYNC(__func__);
    s_ddgi_air_amount[which] = amount < 0.0f ? 0.0f : amount > 4.0f ? 4.0f : amount;
}
void gl_renderer_set_ddgi_air_haze(float amount) { ddgi_air_amount_set(0, amount); }
float gl_renderer_ddgi_air_haze(void) { return s_ddgi_air_amount[0]; }
void gl_renderer_set_ddgi_air_sun(float amount) { ddgi_air_amount_set(1, amount); }
float gl_renderer_ddgi_air_sun(void) { return s_ddgi_air_amount[1]; }
void gl_renderer_set_ddgi_air_lamps(float amount) { ddgi_air_amount_set(2, amount); }
float gl_renderer_ddgi_air_lamps(void) { return s_ddgi_air_amount[2]; }
void gl_renderer_set_ddgi_air_shots(float amount) { ddgi_air_amount_set(3, amount); }
float gl_renderer_ddgi_air_shots(void) { return s_ddgi_air_amount[3]; }
void gl_renderer_set_ddgi_lamp_view(int enabled) { GL_RT_SYNC(__func__); s_ddgi_lamp_view = enabled != 0; }
int gl_renderer_ddgi_lamp_view(void) { return s_ddgi_lamp_view; }
void gl_renderer_set_ddgi_sun(int enabled) {
    GL_RT_SYNC(__func__);
    s_ddgi_sun = enabled != 0 && !s_ddgi_failed;
    ddgi_capture_set();
    ssao_mode();
}
int gl_renderer_ddgi_sun(void) { return s_ddgi_sun; }
void gl_renderer_set_ddgi_mission(int mission) {
    /* The game's thread: its level hand-overs and scene caches start again before the next hand-over, not when the render
     * thread replays this call. */
    if (!rth_replaying() && mission != s_ddgi_mission_game) {
        s_ddgi_mission_game = mission;
        ddgi_level_clear();
        gpu_ddgi_forget_level();
        s_ddgi_shot_pose = 0;
    }
    const int32_t v[] = {mission};
    if (rth_rec_call(RTH_DDGI_MISSION, v, 1)) return;
    if (mission == s_ddgi_mission) return;
    if (s_interp_mutex) SDL_LockMutex(s_interp_mutex);
    s_ddgi_mission = mission;
    s_ddgi_air_last = -1;
    memset(&s_ddgi_sky_light, 0, sizeof s_ddgi_sky_light);
#ifdef PSX_HAS_GAME_HOST
    psx_game_ddgi_sky_light(mission, &s_ddgi_sky_light);
#endif
    if (getenv("PSX_DDGI")) fprintf(stdout, "psxrecomp: DDGI mission %d\n", mission);
    s_ddgi_level_built = -1;
    s_ddgi_sun_found = 0;
    for (int bank = 0; bank < 2; ++bank)
        memset(s_ddgi_sun_maps[bank].ready, 0, sizeof s_ddgi_sun_maps[bank].ready);
    s_ddgi_level_faces_built = 0;
    s_ddgi_bvh_cached_count = -1;
    for (int bank = 0; bank < DDGI_FRAME_BANKS; ++bank) s_ddgi_bvh_stamps[bank] = 0;
    for (int bank = 0; bank < 2; ++bank) s_ddgi_level_stamps[bank] = 0;
    s_ddgi_frame_now.valid = 0;
    s_ddgi_ctx[0].frame.valid = s_ddgi_ctx[1].frame.valid = 0;
    memset(&s_ddgi_fit_now, 0, sizeof s_ddgi_fit_now);
    s_ddgi_probe_reset = 1;
    if (s_interp_mutex) SDL_UnlockMutex(s_interp_mutex);
    ssao_mode();
}
int gl_renderer_ddgi_sun_here(void) { return s_ddgi_sun_found || s_ddgi_sky_light.light_scale > 0.0f; }
int gl_renderer_ddgi_sky_light_fixed(void) { return s_ddgi_sky_light.fixed_direction; }
/* Game thread, before the level is handed over: a sun on this level whatever its light shows. */
void gl_renderer_ddgi_sun_ask(int asked, float azimuth, float elevation) {
    const float az = azimuth * 0.017453293f, el = elevation * 0.017453293f;
    const float want[4] = {asked > 0 ? cosf(el) * sinf(az) : 0.0f, asked > 0 ? -sinf(el) : 0.0f, asked > 0 ? cosf(el) * cosf(az) : 0.0f,
                           asked > 0 ? 1.0f : asked < 0 ? -1.0f : 0.0f};
    memcpy(s_ddgi_sun_asked_game, want, sizeof want);
}
int gl_renderer_ddgi_sun_get(float sun[4]) {
    GL_RT_SYNC(__func__);
    const DdgiSunOffset offset = ddgi_current_sun_offset();
    sun[0] = offset.turn;
    sun[1] = offset.raise;
    sun[2] = s_ddgi_fit_now.sun;
    sun[3] = s_ddgi_fit_now.sun_gain;
    return gl_renderer_ddgi_sun_here() ? s_ddgi_mission : 0;
}
static DdgiSunOffset ddgi_clamped_sun_offset(const float sun[4]) {
    if (!sun) return (DdgiSunOffset){0};
    return (DdgiSunOffset){fminf(fmaxf(sun[0], 0.0f), 360.0f), fminf(fmaxf(sun[1], -45.0f), 45.0f), 1};
}
void gl_renderer_ddgi_sun_set(const float sun[4]) {
    GL_RT_SYNC(__func__);
    s_ddgi_legacy_sun_offset = ddgi_clamped_sun_offset(sun);
}
void gl_renderer_ddgi_sun_set_mission(int mission, const float sun[4]) {
    if (mission <= 0 || mission > UINT8_MAX) return;
    GL_RT_SYNC(__func__);
    s_ddgi_mission_sun_offsets[mission] = ddgi_clamped_sun_offset(sun);
}
