const float grain_period = 32.0;
float grain(vec2 position){
  position.y = mod(position.y, grain_period);
  vec3 hash = fract(position.xyx * 0.1031);
  hash += dot(hash, hash.yzx + 33.33);
  return fract((hash.x + hash.y) * hash.z);
}
float turbulence(vec2 position){
  vec2 point = floor(position), part = fract(position);
  part = part * part * (3.0 - 2.0 * part);
  float low = mix(grain(point), grain(point + vec2(1.0, 0.0)), part.x);
  float high = mix(grain(point + vec2(0.0, 1.0)), grain(point + vec2(1.0)), part.x);
  return mix(low, high, part.y);
}
void main(){
  float flow = plume.y * 13.0 - smoke.x * (2.0 * grain_period);
  float billow = turbulence(vec2(0.35 + seed * 9.4, flow));
  float across = plume.x - (billow - 0.5) * 0.22;
  float detail = turbulence(vec2(across * 3.1 + seed * 13.7, flow * 2.0 + 4.3));
  float radius = mix(0.61, 0.79, billow);
  float edge = max(0.0, abs(across) + (0.53 - detail) * 0.14) / radius;
  float thickness = sqrt(max(0.0, 1.0 - edge * edge));
  float cover = thickness * (1.0 - smoothstep(0.79, 1.0, edge));
  float falloff = smoothstep(0.0, 0.012, plume.y) * (1.0 - smoothstep(0.48, 1.0, plume.y));
  float haze = smoke.z > smoke.y ? smoothstep(smoke.y, smoke.z, depth) : 0.0;
  float pressure = smoothstep(0.14, 0.88, 0.72 * billow + 0.28 * detail);
  float density = cover * falloff * (0.68 + 0.30 * pressure) * (1.0 - haze);
  frag = vec4(0.105, 0.096, 0.083, density);
}
