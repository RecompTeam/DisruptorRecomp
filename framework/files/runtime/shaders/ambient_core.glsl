bool ao_reject_tap(float mark){
  return (mark > 0.2 && mark < 0.3) || (mark > 0.7 && mark < 0.8); }

#ifdef AO_WRITE_TAP_MASK
uniform sampler2D u_tex;
layout(location = 0) out uint mask;
void main(){
  ivec2 first = ivec2(gl_FragCoord.xy)*4, last = textureSize(u_tex, 0)-1;
  uint bits = 0u;
  for (int i = 0; i < 16; ++i) {
    ivec2 pixel = min(first + ivec2(i & 3, i >> 2), last);
    if (ao_reject_tap(texelFetch(u_tex, pixel, 0).a)) bits |= 1u << uint(i);
  }
  mask = bits; }
#else
#ifndef AO_DEPTH
#define AO_DEPTH(uv) texture(u_depth,uv).r
#endif
#ifndef AO_DEPTH_HELPERS
float ao_cam(vec2 uv, vec4 band, float half_pixel){
  if (uv.y < band.y - half_pixel || uv.y >= band.w + half_pixel) return 0.0;
  float z = AO_DEPTH(uv); return (z < 0.00002 || z > 0.99998) ? 0.0 : 16.0/(1.0-z); }
float ao_mark(vec2 uv){
  ivec2 size = textureSize(u_tex, 0);
  return texelFetch(u_tex, clamp(ivec2(uv*vec2(size)), ivec2(0), size-1), 0).a; }
float ao_flat_surf(vec2 uv, vec4 band, float half_pixel){
  float mark = ao_mark(uv);
  return ((mark > 0.2 && mark < 0.6) || (mark > 0.7 && mark < 0.8)) ? 0.0 : ao_cam(uv, band, half_pixel); }
bool ao_unshaded(float mark){
  return (mark > 0.2 && mark < 0.6) || (mark > 0.7 && mark < 0.8) || abs(mark-0.95) < 0.02; }
vec2 ao_neighbors(vec2 uv, vec2 step, vec4 band, float half_pixel){
  return vec2(ao_flat_surf(uv-step, band, half_pixel), ao_flat_surf(uv+step, band, half_pixel)); }
float ao_mend(float d, vec2 uv, vec2 step_x, vec2 step_y, vec2 depth_x, vec2 depth_y,
              vec4 band, float half_pixel, bool cached){
  for (int i = 0; i < 4; ++i) {
    vec2 step = (i < 2 ? step_x : step_y) * ((i & 1) == 0 ? 0.5 : 1.0);
    vec2 depths = cached && (i & 1) != 0 ? (i < 2 ? depth_x : depth_y) : ao_neighbors(uv, step, band, half_pixel);
    float a = depths.x, b = depths.y;
    if (a != 0.0 && b != 0.0 && abs(a - b) < 0.03*min(a, b) + 1.0 && abs(d - 0.5*(a + b)) > 0.04*d + 4.0) return 0.5*(a + b);
  }
  return d; }
float ao_depth_code(float d){ return clamp(log2(d)/16.0, 1.0/255.0, 1.0); }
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
#ifdef AO_READ_TAP_MASK
uniform usampler2D u_tap_mask;
#endif
bool ao_excluded(vec2 uv){
#ifdef AO_READ_TAP_MASK
  if (u_span.w > 0.5 && all(equal(textureSize(u_tex, 0), ivec2(round(1.0/u_texel))))) {
    // Match ao_mark's integer address. Sampling depth with these coordinates changes boundary pixels.
    ivec2 size = textureSize(u_tex, 0);
    ivec2 pixel = clamp(ivec2(uv*vec2(size)), ivec2(0), size-1);
    uint bits = texelFetch(u_tap_mask, pixel >> 2, 0).r;
    return (bits & (1u << uint((pixel.x & 3) + 4*(pixel.y & 3)))) != 0u;
  }
#endif
  return ao_reject_tap(ao_mark(uv)); }
float cam(vec2 uv){
  float half_pixel = 0.5*u_ao.w*u_texel.y;
  return ao_cam(uv, u_uv_rect, half_pixel); }
/* For a pixel's normal, a sprite beside it, or a sliver of a polygon drawn on the game's own pixels, is not its surface. */
float flat_surf(vec2 uv){
  return ao_flat_surf(uv, u_uv_rect, 0.5*u_ao.w*u_texel.y); }
vec3 at(vec2 uv, float d){ vec2 p=uv/u_texel-u_proj.zw; return lens.w>0.5 ? camera_ray(p,u_proj.xy,lens.xyz)*d : vec3(p/u_proj.xy*d,d); }
vec2 neighbors(vec2 step){ return vec2(flat_surf(v_uv - step), flat_surf(v_uv + step)); }
vec3 edge(vec2 step, vec3 p, float d, vec2 depths){
  float a = depths.x, b = depths.y;
  if (a == 0.0 && b == 0.0) return vec3(0.0);
  return (b == 0.0 || (a != 0.0 && abs(a-d) < abs(b-d))) ? p - at(v_uv - step, a) : at(v_uv + step, b) - p; }
/* A hairline between two polygons shows what lies behind them, or a polygon an in-between frame holds in place under them:
 * where the depths half a pixel or a pixel to both sides agree and this one does not, it is theirs. */
float mend(float d, vec2 step_x, vec2 step_y, vec2 depth_x, vec2 depth_y){
  return ao_mend(d, v_uv, step_x, step_y, depth_x, depth_y, u_uv_rect, 0.5*u_ao.w*u_texel.y, true); }
void main(){
  float d = cam(v_uv);
  frag = vec4(1.0, 0.0, 0.0, 1.0);
  if (d == 0.0) return;
  vec2 step_x = vec2(u_ao.w*u_texel.x, 0.0), step_y = vec2(0.0, u_ao.w*u_texel.y);
  vec2 depth_x = neighbors(step_x), depth_y = neighbors(step_y);
  d = mend(d, step_x, step_y, depth_x, depth_y);
  frag.g = ao_depth_code(d);
  float clear = u_fade.y > u_fade.x ? 1.0 - clamp((d - u_fade.x)/(u_fade.y - u_fade.x), 0.0, 1.0) : 1.0;
  if (u_span.z > 4.5) { frag.rb = vec2(clear); return; }
  if (clear <= 0.0) return;
  if (u_span.z > 2.5 && u_span.z < 3.5) { frag.rb = vec2(fract(d/256.0), d/4096.0); return; }
  if (ao_unshaded(ao_mark(v_uv)) && u_span.z < 3.5) return;
  float reach = min(u_ao.x*u_proj.x/d, u_ao.z);
  if (u_span.z <= 3.5 && (u_ao.y <= 0.0 || reach < u_ao.w)) return;
  vec3 p = at(v_uv, d);
  vec3 n = cross(edge(step_y, p, d, depth_y), edge(step_x, p, d, depth_x));
  if (dot(n, n) < 1e-12) return;
  n = normalize(n); if (dot(n, p) > 0.0) n = -n;
  if (u_span.z > 3.5) { frag = vec4(n*0.5 + 0.5, 1.0); return; }
  // Reciprocal depth is affine on a projected plane. Scale by d*a*b to avoid dividing by missing neighbours.
  vec2 a = vec2(depth_x.x,depth_y.x), b = vec2(depth_x.y,depth_y.y);
  vec2 product = a*b;
  vec2 bend = 2.0*product - d*(a+b);
  vec2 slope = d*abs(a-b);
  vec2 ridge = (bend - 0.18*slope)/max(slope + 0.001*product,vec2(1e-6));
  ridge = mix(vec2(0.0),ridge,greaterThan(product,vec2(0.0)));
  float support = 1.0 - clamp(max(ridge.x,ridge.y)*2.0,0.0,1.0);
  if (support <= 0.0) return;
  ivec2 cell = ivec2(gl_FragCoord.xy) & 1;
  vec2 axis = vec2(1-2*cell.x, 1-2*cell.y)*0.70710678;
  mat2 rotation = mat2(axis, vec2(-axis.y, axis.x));
  // A single hit on a thin riser must not saturate the whole 16-sample estimate.
  float r2 = u_ao.x*u_ao.x, sum = 0.0;
  float limit = 0.82*r2*r2*r2/u_ao.x;
  // Fetch independent depths and marks together, keeping the original order of the 16 contributions.
#ifdef PSX_GL_AO_SKIP_OUTSIDE_RADIUS
  bool radial_cutoff = u_span.z == 1.0 && u_fade.z >= 0.0 && u_fade.z < 1.0 &&
                       u_ao.x > 0.0 && u_ao.x <= 1024.0 && d > 0.0 && d <= 1048576.0 &&
                       all(lessThanEqual(abs(n), vec3(1.001)));
#endif
  const int batch = 8;
  for (int first = 0; first < 16; first += batch) {
    vec2 coords[batch];
    float depths[batch];
    for (int j = 0; j < batch; ++j) {
      vec2 uv = v_uv + (rotation*kAoSpiral[first+j])*reach*u_texel;
      coords[j] = uv;
      float depth = cam(uv);
      depths[j] = ao_excluded(uv) ? 0.0 : depth;
    }
    for (int j = 0; j < batch; ++j) {
      vec2 uv = coords[j];
      float ds = depths[j];
      if (ds == 0.0) continue;
      vec3 v = at(uv, ds) - p;
      float vv = dot(v, v);
#ifdef PSX_GL_AO_SKIP_OUTSIDE_RADIUS
      // Outside the radius the finite contribution is multiplied by zero.
      if (radial_cutoff && vv >= r2 && !isinf(vv)) continue;
#endif
      float fall = max(r2 - vv, 0.0);
      sum += min(limit,fall*fall*fall*max(((dot(v, n) - u_fade.z*sqrt(vv))/(1.0 - u_fade.z) - 0.012*u_ao.x - 0.0015*d)/(vv + 0.0001*r2), 0.0));
    }
  }
  frag.r = mix(1.0, max(0.4, 1.0 - u_ao.y*5.0*u_ao.x*sum/(r2*r2*r2*16.0)), clear*support); }
#endif
