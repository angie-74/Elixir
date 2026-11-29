// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#version 450

layout(location = 0) in vec4 stored;
layout(location = 1) in vec2 coord;
layout(location = 2) in vec2 screen;
layout(location = 0) out vec4 result;

#if DEPTH == 1
layout(set = 0, binding = 2) uniform sampler2D far;
#elif DEPTH == 2
layout(set = 0, binding = 2) uniform sampler2DMS far;
#endif

layout(set = 0, binding = 3, std140) uniform Weather {
  vec4 ray;
  vec4 across;
  vec4 down;
  vec4 amount;
  vec4 light;
  vec4 ground;
  ivec4 ground_cell;
  ivec4 count;
  vec4 beat;
  vec4 size;
  vec4 place[4];
  ivec4 cell[4];
  vec4 grid[4];
  vec4 lean[4];
  vec4 look[4];
} weather;

const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);

uint Scramble(uint x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

uint Spot(ivec2 where, uint salt) {
  return Scramble((uint(where.x) * 0x9E3779B1u) ^ (uint(where.y) * 0x85EBCA77u) ^ salt);
}

float Share(uint bits) {
  return float(bits >> 8) * (1.0 / 16777215.0);
}

float Wave(float x) {
  return abs(fract(x) - 0.5) * 4.0 - 1.0;
}

float Sheet(int k, vec3 d, float d_length, float surface) {
  float radius = weather.place[k].w;
  vec2 level = d.xz - weather.lean[k].xy * d.y;
  float reach = radius * inversesqrt(max(dot(level, level), 1.0e-8));
  float open = clamp((surface - reach) / (0.12 * radius), 0.0, 1.0) * clamp(3.4 - reach * d_length / radius, 0.0, 1.0);
  float shown = 0.0;
  if (open > 0.0) {
    vec2 q = weather.place[k].xy + vec2(dot(weather.grid[k].xy, level), dot(weather.grid[k].zw, level)) * reach;
    vec2 qc = floor(q);
    uint hc = Spot(weather.cell[k].xy + ivec2(qc), uint(weather.cell[k].w) * 0xC2B2AE3Du);
    float v = weather.place[k].z + d.y * reach * weather.lean[k].z + float(hc & 0xFFFFu) * (1.0 / 65536.0);
    float vc = floor(v);
    uint h = Scramble(hc + uint(weather.cell[k].z + int(vc)) * 0x27D4EB2Fu);
    vec2 f = q - qc;
    float fv = v - vc;
    float wide = weather.look[k].x;
    float margin = wide + weather.look[k].w;
    vec2 o = vec2(margin) +
             (1.0 - 2.0 * margin) * vec2(float(h & 0x7FFu), float((h >> 11) & 0x7FFu)) * (1.0 / 2047.0);
    float kept = step(float(h >> 22) * (1.0 / 1023.0), weather.look[k].z);
    float high = float((h * 0x9E3779B1u) >> 16) * (1.0 / 65535.0);
#if SNOW
    float turn = weather.down.w * (0.30 + 0.20 * float((hc >> 16) & 0xFFu) * (1.0 / 255.0)) + float(hc >> 24) * (1.0 / 255.0);
    o += weather.look[k].w * vec2(Wave(turn), Wave(turn * 0.83 + 0.25));
    vec2 away = (f - o) / wide;
    float tall = weather.lean[k].w;
    float up = (fv - tall - (1.0 - 2.0 * tall) * high) / tall;
    float body = max(1.0 - dot(away, away) - up * up, 0.0);
    body = body * (2.0 - body);
#else
    vec2 away = (f - o) / wide;
    float along = (fv - (1.0 - weather.lean[k].w) * high) / weather.lean[k].w;
    float body = max(1.0 - dot(away, away), 0.0) * clamp(along * 7.0, 0.0, 1.0) * clamp((1.0 - along) * 2.0, 0.0, 1.0) *
                 step(0.0, along);
#endif
    shown = body * kept * weather.look[k].y * open;
  }
  return shown;
}

void main() {
  vec3 d = weather.ray.xyz + weather.across.xyz * screen.x + weather.down.xyz * screen.y;
  float d_length = length(d);
  vec3 s = stored.rgb;
  vec3 lin = 4.0 * s * s;
  float lum = dot(lin, kLuma);
  float light_lum = max(dot(weather.light.rgb, kLuma), 1.0e-4);
  float kept = 1.0;
  vec3 added = vec3(0.0);
#if DEPTH
  ivec2 last = ivec2(weather.size.xy) - 1;
#if DEPTH == 2
  ivec2 pixel = ivec2(coord * weather.size.xy);
  ivec2 texel = clamp(pixel + (pixel & 1), ivec2(0), last);
  vec2 pace = screen / max(coord * weather.size.xy, vec2(1.0e-6));
  float surface = 1.0 / max(texelFetch(far, texel, 0).r * weather.ray.w + weather.across.w, 1.0e-6);
  vec2 here = (vec2(texel) + 0.5) * pace;
  vec3 r0 = (weather.ray.xyz + weather.across.xyz * here.x + weather.down.xyz * here.y) * surface;
  vec3 rx = dFdx(r0);
  vec3 ry = dFdy(r0);
  vec3 r = d * surface;
  vec3 n = cross(rx, ry);
  float steady = step(max(abs(dFdx(surface)), abs(dFdy(surface))), 0.12 * surface + 0.04);
  float grain = 0.5 * (length(rx.xz) + length(ry.xz));
#else
  ivec2 texel = clamp(ivec2(coord * weather.size.xy), ivec2(0), last);
  float surface = 1.0 / max(texelFetch(far, texel, 0).r * weather.ray.w + weather.across.w, 1.0e-6);
  vec3 r = d * surface;
  vec3 n = cross(dFdx(r), dFdy(r));
  float steady = step(fwidth(surface), 0.06 * surface + 0.02);
  float grain = length(fwidth(r.xz));
#endif
  n /= max(length(n), 1.0e-20);
  n = dot(n, d) > 0.0 ? -n : n;
  float limit = weather.amount.w;
  float level = smoothstep(0.72, 0.93, n.y) * steady * clamp((limit - surface * d_length) / (0.45 * limit), 0.0, 1.0);
  if (level > 0.0) {
    vec2 g = weather.ground.zw + r.xz * weather.size.w;
    vec2 gc = floor(g);
    vec2 gf = g - gc;
    gf = gf * gf * (3.0 - 2.0 * gf);
    ivec2 gi = weather.ground_cell.zw + ivec2(gc);
    float p00 = Share(Spot(gi, 0x68E31DA4u));
    float p10 = Share(Spot(gi + ivec2(1, 0), 0x68E31DA4u));
    float p01 = Share(Spot(gi + ivec2(0, 1), 0x68E31DA4u));
    float p11 = Share(Spot(gi + ivec2(1, 1), 0x68E31DA4u));
    float pool = smoothstep(0.50, 0.68, mix(mix(p00, p10, gf.x), mix(p01, p11, gf.x), gf.y));
#if SNOW
    float cover = weather.amount.z * level * (0.45 + 0.55 * pool);
    kept *= 1.0 - cover;
    added += weather.light.rgb * (min(1.0, lum * 3.0 / light_lum) * cover);
#else
    float wet = weather.amount.z * level;
    kept *= 1.0 - wet * (0.20 + 0.18 * pool);
    float facing = clamp(dot(n, -d) / d_length, 0.0, 1.0);
    float glance = 1.0 - facing;
    glance = glance * glance * glance * glance * glance;
    float shine = wet * (0.03 + 0.97 * glance) * (0.30 + 0.70 * pool);
    added += weather.light.rgb * (min(1.0, lum * 4.0 / light_lum) * shine * 0.9);

    vec2 p = weather.ground.xy + r.xz * weather.size.z;
    vec2 pc = floor(p);
    vec2 pf = p - pc;
    uint ph = Spot(weather.ground_cell.xy + ivec2(pc), 0x51ED270Bu);
    float beat = weather.beat.x + float(ph & 0xFFFFu) * (1.0 / 65536.0);
    float lap = floor(beat);
    float age = (beat - lap) * weather.beat.y;
    uint eh = Scramble(ph + uint(weather.count.x + int(lap)) * 0x27D4EB2Fu);
    if (age < 1.0 && float(eh >> 20) * (1.0 / 4095.0) < weather.beat.z) {
      vec2 centre = vec2(0.30) + 0.40 * vec2(float(eh & 0x3FFu), float((eh >> 10) & 0x3FFu)) * (1.0 / 1023.0);
      float big = (0.55 + 0.45 * float((ph >> 16) & 0xFFu) * (1.0 / 255.0)) * (1.0 + 0.7 * pool);
      float apart = length(pf - centre);
      float soft = 0.020 + 0.035 * age;
      float fade = (1.0 - age) * (1.0 - age);
      float ring = (1.0 - smoothstep(0.0, soft, abs(apart - (0.03 + 0.15 * sqrt(age)) * big))) * fade * (0.35 + 0.50 * pool);
      ring += (1.0 - smoothstep(0.0, 0.05 * big, apart)) * max(1.0 - age * 5.0, 0.0) * 1.6;
      ring *= clamp(1.6 * soft / max(grain * weather.size.z, 1.0e-6) - 0.3, 0.0, 1.0);
      added += weather.light.rgb * (min(1.0, lum * 3.0 / light_lum) * ring * level * weather.amount.y);
    }
#endif
  }
#else
  float surface = 1.0e6;
#endif
  float fall = Sheet(0, d, d_length, surface) + Sheet(1, d, d_length, surface) + Sheet(2, d, d_length, surface) +
               Sheet(3, d, d_length, surface);
  fall = min(fall * weather.amount.x, 0.92);
  vec3 drop = weather.light.rgb * min(1.0, lum * weather.light.w / light_lum);
  float k = kept * (1.0 - fall);
  vec3 plus = added * (1.0 - fall) + drop * fall;
  float root = sqrt(k);
  result = vec4(s * root + (sqrt(s * s * k + 0.25 * plus) - abs(s) * root), stored.a);
}
