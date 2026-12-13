#ifndef AO_DEPTH
#define AO_DEPTH(uv) texture(u_depth,uv).r
#endif
const vec2 kAoSpiral[16] = vec2[16](
  vec2(0.034487408, 0.173379984), vec2(-0.170107885, -0.254584578),
  vec2(0.328667131, 0.219608553), vec2(-0.458720258, -0.091245409),
  vec2(0.520139921, -0.103462375), vec2(-0.487492569, 0.325731477),
  vec2(0.354108504, -0.529959590), vec2(-0.133568767, 0.671497866),
  vec2(-0.142194277, -0.714864174), vec2(0.428094606, 0.640691040),
  vec2(-0.673566585, -0.450064501), vec2(0.831501177, 0.165395868),
  vec2(-0.866900261, 0.172435314), vec2(0.763754750, -0.510322135),
  vec2(-0.528885990, 0.791536234), vec2(0.192016641, -0.965339116));
float cam(vec2 uv){
  float half_pixel = 0.5*u_ao.w*u_texel.y;
  if (uv.y < u_uv_rect.y - half_pixel || uv.y >= u_uv_rect.w + half_pixel) return 0.0;
  float z = AO_DEPTH(uv); return (z < 0.00002 || z > 0.99998) ? 0.0 : 16.0/(1.0-z); }
/* The depth of a surface to shade by: none where a blended fragment or one without a whole depth is marked. */
float surf(vec2 uv){
  float mark = texelFetch(u_tex, clamp(ivec2(uv*vec2(textureSize(u_tex, 0))), ivec2(0), textureSize(u_tex, 0) - 1), 0).a;
  return ((mark > 0.2 && mark < 0.3) || (mark > 0.7 && mark < 0.8)) ? 0.0 : cam(uv); }
/* The same for a pixel's normal: a sprite beside it, or a sliver of a polygon drawn on the game's own pixels, is not its surface. */
float flat_surf(vec2 uv){
  float mark = texelFetch(u_tex, clamp(ivec2(uv*vec2(textureSize(u_tex, 0))), ivec2(0), textureSize(u_tex, 0) - 1), 0).a;
  return ((mark > 0.2 && mark < 0.6) || (mark > 0.7 && mark < 0.8)) ? 0.0 : cam(uv); }
vec3 at(vec2 uv, float d){ return camera_ray(uv/u_texel-u_proj.zw,u_proj.xy,vec3(0.,1.,lens.z))*d; }
vec2 neighbors(vec2 step){ return vec2(flat_surf(v_uv - step), flat_surf(v_uv + step)); }
vec3 edge(vec2 step, vec3 p, float d, vec2 depths){
  float a = depths.x, b = depths.y;
  if (a == 0.0 && b == 0.0) return vec3(0.0);
  return (b == 0.0 || (a != 0.0 && abs(a-d) < abs(b-d))) ? p - at(v_uv - step, a) : at(v_uv + step, b) - p; }
/* A hairline between two polygons shows what lies behind them, or a polygon an in-between frame holds in place under them:
 * where the depths half a pixel or a pixel to both sides agree and this one does not, it is theirs. */
float mend(float d, vec2 step_x, vec2 step_y, vec2 depth_x, vec2 depth_y){
  for (int i = 0; i < 4; ++i) {
    vec2 depths = (i & 1) == 0 ? neighbors((i < 2 ? step_x : step_y)*0.5) : (i < 2 ? depth_x : depth_y);
    float a = depths.x, b = depths.y;
    if (a != 0.0 && b != 0.0 && abs(a - b) < 0.03*min(a, b) + 1.0 && abs(d - 0.5*(a + b)) > 0.04*d + 4.0) return 0.5*(a + b);
  }
  return d; }
void main(){
  float d = cam(v_uv);
  frag = vec4(1.0, 0.0, 0.0, 1.0);
  if (d == 0.0) return;
  vec2 step_x = vec2(u_ao.w*u_texel.x, 0.0), step_y = vec2(0.0, u_ao.w*u_texel.y);
  vec2 depth_x = neighbors(step_x), depth_y = neighbors(step_y);
  d = mend(d, step_x, step_y, depth_x, depth_y);
  frag.g = clamp(log2(d)/16.0, 1.0/255.0, 1.0);
  float clear = u_fade.y > u_fade.x ? 1.0 - clamp((d - u_fade.x)/(u_fade.y - u_fade.x), 0.0, 1.0) : 1.0;
  if (u_span.z > 4.5) { frag.rb = vec2(clear); return; }
  if (clear <= 0.0) return;
  if (u_span.z > 2.5 && u_span.z < 3.5) { frag.rb = vec2(fract(d/256.0), d/4096.0); return; }
  vec3 p = at(v_uv, d);
  vec3 n = cross(edge(step_y, p, d, depth_y), edge(step_x, p, d, depth_x));
  if (dot(n, n) < 1e-12) return;
  n = normalize(n); if (dot(n, p) > 0.0) n = -n;
  float mark = texelFetch(u_tex, ivec2(v_uv*vec2(textureSize(u_tex, 0))), 0).a;
  if (((mark > 0.2 && mark < 0.6) || (mark > 0.7 && mark < 0.8) || abs(mark - 0.95) < 0.02) && u_span.z < 3.5) return;  /* a sprite stands in the floor it is drawn over, under a blended fragment the depth is not its own, a flat picture has none */
  if (u_span.z > 3.5) { frag = vec4(n*0.5 + 0.5, 1.0); return; }
  if (u_ao.y <= 0.0) return;
  float reach = min(u_ao.x*u_proj.x/d, u_ao.z);
  if (reach < u_ao.w) return;
  ivec2 cell = ivec2(gl_FragCoord.xy) & 1;
  vec2 axis = vec2(1-2*cell.x, 1-2*cell.y)*0.70710678;
  mat2 rotation = mat2(axis, vec2(-axis.y, axis.x));
  float r2 = u_ao.x*u_ao.x, sum = 0.0;
  for (int i = 0; i < 16; ++i) {
    vec2 uv = v_uv + (rotation*kAoSpiral[i])*reach*u_texel;
    float ds = surf(uv);
    if (ds == 0.0) continue;
    vec3 v = at(uv, ds) - p;
    float vv = dot(v, v), fall = max(r2 - vv, 0.0);
    sum += fall*fall*fall*max(((dot(v, n) - u_fade.z*sqrt(vv))/(1.0 - u_fade.z) - 0.012*u_ao.x - 0.0015*d)/(vv + 0.0001*r2), 0.0);
  }
  frag.r = mix(1.0, max(0.4, 1.0 - u_ao.y*5.0*u_ao.x*sum/(r2*r2*r2*16.0)), clear); }
