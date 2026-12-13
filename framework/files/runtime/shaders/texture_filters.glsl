/* xBR after Hyllian (MIT). See THIRD_PARTY_ATTRIBUTION.md. */
vec3 lod_sample(vec2 uv, int stp, vec3 base){
  float lx = length(g_dx), ly = length(g_dy);
  vec2 ax = lx >= ly ? g_dx : g_dy;
  float major = max(lx, ly), minor = max(min(lx, ly), 1.0);
  if (major <= 1.0) return base;
  int n = clamp(int(ceil(major/minor)), 1, max(u_filter >> 8, 1));
  float box = max(minor, major/float(n));
  int k = clamp(int(ceil(box)), 1, 8);
  while (k > 1 && n*k*k > 64) k--;
  vec2 bx = lx < 1e-6 ? vec2(box, 0.0) : normalize(g_dx)*box, by = ly < 1e-6 ? vec2(0.0, box) : normalize(g_dy)*box;
  vec4 sum = vec4(0.0);
  for (int t = 0; t < n; ++t) {
    vec2 c = uv + ax*((float(t) + 0.5)/float(n) - 0.5);
    for (int j = 0; j < k; ++j) for (int i = 0; i < k; ++i) {
      int raw = clamped_texel(ivec2(floor(c + bx*((float(i) + 0.5)/float(k) - 0.5) + by*((float(j) + 0.5)/float(k) - 0.5))));
      if (raw != 0 && ((raw >> 15) & 1) == stp) sum += vec4(col5(raw), 1.0);
    }
  }
  return sum.a > 0.0 ? sum.rgb/sum.a : base;
}
float xbr_d(int a, int b){
  vec3 dv = col5(a) - col5(b);
  float yy = dot(dv, vec3(0.299, 0.587, 0.114));
  float u = dot(dv, vec3(-0.169, -0.331, 0.5)), v = dot(dv, vec3(0.5, -0.419, -0.081));
  return 48.0*abs(yy) + 7.0*abs(u) + 6.0*abs(v) + (((a == 0) != (b == 0)) ? 64.0 : 0.0);
}
int xbr_at(ivec2 e, ivec2 s, int x, int y){ return clamped_texel(e + ivec2(x*s.x, y*s.y)); }
vec3 xbr_sample(vec2 uv, int E){
  ivec2 e = ivec2(floor(uv)); vec2 f = fract(uv), fw = abs(g_dx) + abs(g_dy);
  ivec2 s = ivec2(f.x < 0.5 ? -1 : 1, f.y < 0.5 ? -1 : 1);
  vec2 l = vec2(s.x > 0 ? f.x : 1.0 - f.x, s.y > 0 ? f.y : 1.0 - f.y);  /* 0.5 to 1 toward the corner */
  if (max(fw.x, fw.y) >= 0.5) return col5(E);  /* under 2x the texel stays */
  int F = xbr_at(e, s, 1, 0), H = xbr_at(e, s, 0, 1);
  if (E == F || E == H) return col5(E);
  int I = xbr_at(e, s, 1, 1), B = xbr_at(e, s, 0, -1), C = xbr_at(e, s, 1, -1), D = xbr_at(e, s, -1, 0), G = xbr_at(e, s, -1, 1);
  int F4 = xbr_at(e, s, 2, 0), I4 = xbr_at(e, s, 2, 1), H5 = xbr_at(e, s, 0, 2), I5 = xbr_at(e, s, 1, 2);
  float we = xbr_d(E, C) + xbr_d(E, G) + xbr_d(I, H5) + xbr_d(I, F4) + 4.0*xbr_d(H, F);
  float wi = xbr_d(H, D) + xbr_d(H, I5) + xbr_d(F, I4) + xbr_d(F, B) + 4.0*xbr_d(E, I);
  if (!(we < wi)) return col5(E);
  int side = xbr_d(E, F) <= xbr_d(E, H) ? F : H;
  if (side == 0 || ((side ^ E) & 0x8000) != 0) return col5(E);  /* a semi texel's colour never goes opaque */
  return mix(col5(E), col5(side), clamp((l.x + l.y - 1.5)/max(fw.x + fw.y, 1e-3) + 0.5, 0.0, 1.0));
}
