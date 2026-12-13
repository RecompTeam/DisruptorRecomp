void main(){
  bool is_ui; vec4 seen = present_sample(u_tex, v_uv, is_ui);
  if (u_span.z < 0.5) { frag = seen; return; }
  ivec2 at = ivec2((gl_FragCoord.xy - u_span.xy) / max(u_span.w, 1.0)), most = textureSize(u_shade, 0) - 1;
  vec4 here = texelFetch(u_shade, clamp(at, ivec2(0), most), 0);
  vec3 c = seen.rgb;
  if (u_span.z > 4.5) { frag = vec4(here.g == 0.0 ? vec3(0.0, 0.0, 0.25) : vec3(here.r), 1.0); return; }
  if (u_span.z > 2.5) { frag = vec4(here.g == 0.0 ? vec3(0.0, 0.0, 0.25) : here.rgb, 1.0); return; }
  if (u_span.z < 1.5 && is_ui) { frag = seen; return; }
  frag = vec4(u_span.z > 1.5 ? vec3(0.0, 0.0, 0.25) : c, seen.a);
  if (here.g == 0.0) return;
  float lit = 0.0, count = 0.0;
  for (int y = -2; y < 2; ++y) for (int x = -2; x < 2; ++x) {
    vec4 near = texelFetch(u_shade, clamp(at + ivec2(x, y), ivec2(0), most), 0);
    if (near.g == 0.0 || abs(near.g - here.g) > 2.5/255.0) continue;
    lit += near.r; count += 1.0;
  }
  lit = count > 0.0 ? lit/count : here.r;
  frag = vec4(u_span.z > 1.5 ? vec3(lit) : c*lit, seen.a); }
