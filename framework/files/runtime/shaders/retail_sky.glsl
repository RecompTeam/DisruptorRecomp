int sky_texel(int u, int v, bool grown){
  int period = u_sky_shape.y * 64;
  u = int(mod(float(u), float(period)));  /* % of a negative is undefined in GLSL */
  if (u_sky_shape.w == 0 && u_sky_grown.x > 0 && v < (grown ? u_sky_grown.y : 0))
    return vram_at(v_clut.x + int(texelFetch(u_sky_ext, ivec2(u, max(u_sky_grown.x - u_sky_grown.y + v, 0)), 0).r), g_row);
  v = clamp(v, 0, u_sky_shape.x * u_sky_shape.z - 1);
  ivec2 cell = u_sky_cells[(v / u_sky_shape.z) * u_sky_shape.y + (u >> 6)];
  int px = vram_at(cell.x + ((u & 63) >> 1), cell.y + v % u_sky_shape.z);
  return vram_at(v_clut.x + ((px >> ((u & 1) * 8)) & 0xFF), g_row);
}
/* The panorama where this pixel looks: as the game lays it, or turned with the world across, its rows as the game
 * has them: rows by the cosine bent the sky into a drum. The same weights as sample_texture's bilinear. */
vec3 sky_rows(int u, int row){  /* two panorama rows, the 16 columns from u - 8: a dither of period 2, 4, 8 or 16 cancels */
  vec3 sum = vec3(0.0); float n = 0.0;
  for (int k = 0; k < 16; ++k) for (int r = 0; r < 2; ++r) {
    int raw = sky_texel(u - 8 + k, row + r, false);
    if (raw != 0) { sum += col5(raw); n += 1.0; }
  }
  return n > 0.0 ? sum / n : vec3(0.0);
}
vec3 sky_cap(int u){
  return sky_rows(u, 0);
}
vec4 sky_weighted(vec2 at, bool grown, out float semi){
  int iu = int(floor(at.x)), iv = int(floor(at.y));
  if ((u_filter & 15) == 0 && u_sky_grown.z == 0) {  /* the panorama takes bilinear under every filter */
    int raw = sky_texel(iu, iv, grown);
    semi = float((raw >> 15) & 1);
    return vec4(col5(raw), raw == 0 ? 0.0 : 1.0);
  }
  float fx = at.x - float(iu) - 0.5, fy = at.y - float(iv) - 0.5;
  int sx = fx < 0.0 ? -1 : 1, sy = fy < 0.0 ? -1 : 1;
  fx = abs(fx); fy = abs(fy);
  if (u_sky_shape.w != 0) { fx = smoothstep(0.0, 1.0, fx); fy = smoothstep(0.0, 1.0, fy); }
  int c00 = sky_texel(iu, iv, grown), c10 = sky_texel(iu + sx, iv, grown), c01 = sky_texel(iu, iv + sy, grown);
  int c11 = sky_texel(iu + sx, iv + sy, grown);
  float w00 = (c00 == 0 ? 0.0 : 1.0) * (1.0 - fx) * (1.0 - fy), w10 = (c10 == 0 ? 0.0 : 1.0) * fx * (1.0 - fy);
  float w01 = (c01 == 0 ? 0.0 : 1.0) * (1.0 - fx) * fy, w11 = (c11 == 0 ? 0.0 : 1.0) * fx * fy;
  semi = float((c00 >> 15) & 1) * w00 + float((c10 >> 15) & 1) * w10 + float((c01 >> 15) & 1) * w01
       + float((c11 >> 15) & 1) * w11;
  return vec4(col5(c00)*w00 + col5(c10)*w10 + col5(c01)*w01 + col5(c11)*w11, w00+w10+w01+w11);
}
bool sky_resolve(vec4 weighted, float semi, out vec3 rgb, out int stp){
  if (weighted.a < 0.5) return false;
  rgb = weighted.rgb / weighted.a;
  stp = semi >= 0.5 * weighted.a ? 1 : 0;
  return true;
}
vec4 sky_panorama_weighted(vec2 at, bool grown, out float semi){
  if (u_sky_grown.z != 2 || at.y >= 112.0) return sky_weighted(at, grown, semi);
  vec2 tile_size = vec2(64.0, float(u_sky_shape.z));
  float top = grown ? float(u_sky_grown.y - u_sky_grown.x) : 0.0;
  float bottom = grown ? float(u_sky_grown.y) : 112.0;
  vec2 origin = vec2(0.0, top);
  vec2 edge = origin + floor((at - origin) / tile_size + 0.5) * tile_size, delta = at - edge;
  vec2 fade = 0.5*(1.0 - smoothstep(vec2(0.0), vec2(8.0), abs(delta)));
  fade *= 1.0 - smoothstep(104.0, 112.0, at.y);  /* keep the mountain ridge crisp */
  if (edge.y <= top || edge.y >= bottom) fade.y = 0.0;
  vec2 here = at + (step(vec2(0.0), delta)*2.0 - 1.0)*4.0*fade;  /* skip the discoloured edge texels */
  vec2 other = 2.0*edge - here;
  vec4 weighted = sky_weighted(here, grown, semi);
  if (fade.x > 0.0) {
    float across_semi; vec4 across = sky_weighted(vec2(other.x, here.y), grown, across_semi);
    weighted = mix(weighted, across, fade.x); semi = mix(semi, across_semi, fade.x);
  }
  if (fade.y > 0.0) {
    float down_semi; vec4 down = sky_weighted(vec2(here.x, other.y), grown, down_semi);
    if (fade.x > 0.0) {
      float corner_semi; vec4 corner = sky_weighted(other, grown, corner_semi);
      down = mix(down, corner, fade.x); down_semi = mix(down_semi, corner_semi, fade.x);
    }
    weighted = mix(weighted, down, fade.y); semi = mix(semi, down_semi, fade.y);
  }
  return weighted;
}
bool sky_filtered(vec2 at, bool grown, out vec3 rgb, out int stp){
  float semi; vec4 weighted = sky_panorama_weighted(at, grown, semi);
  return sky_resolve(weighted, semi, rgb, stp);
}
vec4 sky_overlay(ivec2 pixel,ivec2 size){
  int x=int(mod(float(pixel.x),float(size.x)));
  vec4 c=vec4(texelFetch(u_sky_ext,ivec2(x,clamp(pixel.y,0,size.y-1)),0))/255.;
  return vec4(c.rgb*c.a,c.a);
}
bool sky_sample(out vec3 rgb, out int stp){
  vec2 at = vec2(v_sky.x, v_sky.y - u_sky_frame.w);  /* the vertical look moves the sky with the horizon, whole */
  if (u_sky_frame.z > 0.0) {
    bool angular = u_sky.x > 1.5;
    float scale = angular ? 1.0 : u_sky.z;
    if (angular) {
      float phi = atan(v_sky.z / u_sky_frame.z);
      at.x += u_sky.y * phi - v_sky.z * u_sky.w / u_sky_frame.z * u_sky_focal_scale;
    } else at.x += v_sky.z * u_sky.w / u_sky_frame.z * (scale - u_sky_focal_scale);
    at.y += v_sky.w * (scale / u_sky_focal_scale - 1.0);
  }
  if (u_sky_shape.w != 0 && at.y < float(u_sky_grown.y)) {
    ivec2 size = textureSize(u_sky_ext, 0);
    vec2 extent = vec2(64 * u_sky_shape.y, u_sky_grown.x);
    vec2 upper_at = at + vec2(0.0, float(u_sky_grown.x - u_sky_grown.y));
    vec2 pos = upper_at * vec2(size) / extent - 0.5;
    ivec2 cell = ivec2(floor(pos)); vec2 f = fract(pos);
    vec4 upper = mix(mix(sky_overlay(cell, size), sky_overlay(cell + ivec2(1, 0), size), f.x),
                     mix(sky_overlay(cell + ivec2(0, 1), size), sky_overlay(cell + ivec2(1, 1), size), f.x), f.y);
    if (upper.a >= 1.0) { rgb = upper.rgb; stp = 0; return true; }
    vec3 base; int base_stp;
    bool has_base = sky_filtered(at, false, base, base_stp);
    if (!has_base && upper.a == 0.0) return false;
    rgb = upper.rgb + (has_base ? base : vec3(0.0)) * (1.0 - upper.a);
    stp = has_base ? base_stp : 0; return true;
  }
  if (at.y < 0.0 && u_sky_grown.x == 0) {  /* above the top while no sky is grown there yet: its top rows' colour */
    int iu = int(floor(at.x)), top = sky_texel(iu, 0, false);
    vec3 cap = sky_cap(iu);
    rgb = top == 0 ? cap : mix(col5(top), cap, clamp(-at.y / 8.0, 0.0, 1.0)); stp = 0;
    return true;
  }
  float bottom = float(u_sky_shape.x * u_sky_shape.z);
  if (at.y > bottom - 0.5) {  /* below the last row, as a look down shows it: that row gives way to its rows' colour */
    vec3 last, low = sky_rows(int(floor(at.x)), int(bottom) - 2); int last_stp;
    bool has_last = sky_filtered(vec2(at.x, bottom - 0.5), false, last, last_stp);
    rgb = has_last ? mix(last, low, clamp((at.y - bottom + 0.5) / 16.0, 0.0, 1.0)) : low; stp = has_last ? last_stp : 0;
    return true;
  }
  float given = u_sky_shape.w == 0 && u_sky_grown.x > 0 && u_sky_grown.y > 0
      ? 1.0 - smoothstep(0.0, float(u_sky_grown.y), at.y) : 0.0;
  if (given <= 0.0 || given >= 1.0) return sky_filtered(at, given >= 1.0, rgb, stp);
  float base_semi, grown_semi;
  vec4 base = sky_panorama_weighted(at, false, base_semi), grown = sky_panorama_weighted(at, true, grown_semi);
  return sky_resolve(mix(base, grown, given), mix(base_semi, grown_semi, given), rgb, stp);
}
