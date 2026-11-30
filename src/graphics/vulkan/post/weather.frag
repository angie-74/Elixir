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
#if DEPTH && !SNOW
layout(set = 0, binding = 4) uniform sampler2D scene;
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

#if DEPTH
float Reach(ivec2 texel) {
  return 1.0 / max(texelFetch(far, texel, 0).r * weather.ray.w + weather.across.w, 1.0e-6);
}

float Noise(vec2 at, ivec2 base, uint salt) {
  vec2 c = floor(at);
  vec2 f = at - c;
  f = f * f * (3.0 - 2.0 * f);
  ivec2 i = base + ivec2(c);
  float a = Share(Spot(i, salt));
  float b = Share(Spot(i + ivec2(1, 0), salt));
  float e = Share(Spot(i + ivec2(0, 1), salt));
  float g = Share(Spot(i + ivec2(1, 1), salt));
  return mix(mix(a, b, f.x), mix(e, g, f.x), f.y);
}
#endif

#if DEPTH && !SNOW
const int kMirrorSteps = 6;
const int kMirrorFinds = 2;
const float kMirrorFirst = 0.30;
const float kMirrorGrowth = 2.4;
const float kMirrorNear = 0.2;
const float kSkyReach = 3000.0;

vec2 Leave(vec2 inside, vec2 outside) {
  vec2 way = outside - inside;
  float share = 1.0;
  if (outside.x < 0.0) share = min(share, -inside.x / min(way.x, -1.0e-6));
  if (outside.x > 1.0) share = min(share, (1.0 - inside.x) / max(way.x, 1.0e-6));
  if (outside.y < 0.0) share = min(share, -inside.y / min(way.y, -1.0e-6));
  if (outside.y > 1.0) share = min(share, (1.0 - inside.y) / max(way.y, 1.0e-6));
  return clamp(inside + way * share, vec2(0.0), vec2(1.0));
}

vec4 Mirror(vec3 from, vec3 toward, vec2 start, vec3 axis, vec3 to_u, vec3 to_v, vec2 ratio, ivec2 last, bool march) {
  float t = kMirrorFirst;
  float before = 0.0;
  float short_by = 0.05;
  float past_by = 0.0;
  vec2 spot = start;
  float crossed = 0.0;
  float left = 0.0;
  if (march) {
    for (int i = 0; i < kMirrorSteps; ++i) {
      vec3 q = from + toward * t;
      float f = dot(axis, q);
      vec3 w = q / max(f, 1.0e-4) - weather.ray.xyz;
      vec2 s = vec2(dot(to_u, w), dot(to_v, w));
      if (f < kMirrorNear) {
        left = 1.0;
        break;
      }
      if (s.x < 0.0 || s.x > 1.0 || s.y < 0.0 || s.y > 1.0) {
        left = 1.0;
        spot = Leave(spot, s);
        break;
      }
      spot = s;
      float past = f - Reach(clamp(ivec2(s * ratio), ivec2(0), last)) * 1.01 - 0.05;
      if (past > 0.0) {
        crossed = 1.0;
        past_by = past;
        break;
      }
      before = t;
      short_by = -past;
      t *= kMirrorGrowth;
    }
  }
  float weight = 1.0;
  if (crossed > 0.5) {
    float low = before;
    float high = t;
    for (int j = 0; j < kMirrorFinds; ++j) {
      float middle = low + (high - low) * clamp(short_by / (short_by + past_by), 0.12, 0.88);
      vec3 q = from + toward * middle;
      float f = dot(axis, q);
      vec3 w = q / max(f, 1.0e-4) - weather.ray.xyz;
      vec2 s = vec2(dot(to_u, w), dot(to_v, w));
      float past = f - Reach(clamp(ivec2(s * ratio), ivec2(0), last)) * 1.01 - 0.05;
      if (past > 0.0) {
        high = middle;
        past_by = past;
      } else {
        low = middle;
        short_by = -past;
      }
    }
    vec3 q = from + toward * (low + (high - low) * clamp(short_by / (short_by + past_by), 0.0, 1.0));
    float f = dot(axis, q);
    vec3 w = q / max(f, 1.0e-4) - weather.ray.xyz;
    spot = clamp(vec2(dot(to_u, w), dot(to_v, w)), vec2(0.0), vec2(1.0));
    float border = min(min(spot.x, 1.0 - spot.x), min(spot.y, 1.0 - spot.y));
    weight = clamp(border * 14.0, 0.0, 1.0);
  } else if (left < 0.5) {
    float f = dot(axis, toward);
    vec3 w = toward / max(f, 1.0e-4) - weather.ray.xyz;
    vec2 s = vec2(dot(to_u, w), dot(to_v, w));
    if (f < 1.0e-3) {
      left = 1.0;
    } else if (s.x < 0.0 || s.x > 1.0 || s.y < 0.0 || s.y > 1.0) {
      left = 1.0;
      spot = Leave(spot, s);
    } else {
      spot = s;
    }
  }
  if (left > 0.5) {
    spot.y = 0.0;
    weight = step(kSkyReach, Reach(clamp(ivec2(spot * ratio), ivec2(0), last)));
  }
  vec3 seen = vec3(0.0);
  if (weight > 0.0) {
    vec3 c = textureLod(scene, spot * ratio / weather.size.xy, 0.0).rgb;
    seen = 4.0 * c * c;
  }
  return vec4(seen, weight);
}
#endif

void main() {
  vec3 d = weather.ray.xyz + weather.across.xyz * screen.x + weather.down.xyz * screen.y;
  float d_length = length(d);
  vec3 s = stored.rgb;
  vec3 lin = 4.0 * s * s;
  float lum = dot(lin, kLuma);
  float light_lum = max(dot(weather.light.rgb, kLuma), 1.0e-4);
  float kept = 1.0;
  vec3 added = vec3(0.0);
  vec3 swapped = vec3(0.0);
#if DEPTH
  ivec2 last = ivec2(weather.size.xy) - 1;
  vec2 ratio = coord * weather.size.xy / max(screen, vec2(1.0e-6));
#if DEPTH == 2
  ivec2 pixel = ivec2(coord * weather.size.xy);
  ivec2 texel = clamp(pixel + (pixel & 1), ivec2(0), last);
  float surface = Reach(texel);
  vec2 here = (vec2(texel) + 0.5) / ratio;
  vec3 r0 = (weather.ray.xyz + weather.across.xyz * here.x + weather.down.xyz * here.y) * surface;
  vec3 rx = dFdx(r0);
  vec3 ry = dFdy(r0);
  vec3 n = cross(rx, ry);
  float steady = step(max(abs(dFdx(surface)), abs(dFdy(surface))), 0.12 * surface + 0.04);
  float grain = 0.5 * (length(rx.xz) + length(ry.xz));
#else
  ivec2 texel = clamp(ivec2(coord * weather.size.xy), ivec2(0), last);
  float surface = Reach(texel);
  vec3 r0 = d * surface;
  vec3 rx = dFdx(r0);
  vec3 ry = dFdy(r0);
  vec3 n = cross(rx, ry);
  float steady = step(fwidth(surface), 0.06 * surface + 0.02);
  float grain = length(abs(rx.xz) + abs(ry.xz));
#endif
  n /= max(length(n), 1.0e-20);
  n = dot(n, d) > 0.0 ? -n : n;
  float limit = weather.amount.w;
  float level = smoothstep(0.72, 0.93, n.y) * steady * clamp((limit - surface * d_length) / (0.45 * limit), 0.0, 1.0);
  if (level > 0.0) {
    float exact = dot(n, r0) / min(dot(n, d), -1.0e-6);
    vec3 r = d * exact;
    vec2 g = weather.ground.zw + r.xz * weather.size.w;
    float broad = Noise(g, weather.ground_cell.zw, 0x68E31DA4u);
#if SNOW
    float pool = smoothstep(0.50, 0.68, broad);
    float cover = weather.amount.z * level * (0.45 + 0.55 * pool);
    kept *= 1.0 - cover;
    added += weather.light.rgb * (min(1.0, lum * 3.0 / light_lum) * cover);
#else
    float field = 0.72 * broad + 0.28 * Noise(g * 3.0, weather.ground_cell.zw * 3, 0x2F0B4C91u);
    float brim = weather.beat.w;
    float edge = max(0.010, 0.5 * grain);
    float wet = weather.amount.z * level;
    float pond = smoothstep(brim - edge, brim + edge, field) * smoothstep(0.955, 0.990, n.y) * wet;
    float damp = smoothstep(brim - 0.22, brim - 0.02, field);
    vec3 v = d / d_length;
    vec3 glow = weather.light.rgb * min(1.0, lum * 4.0 / light_lum);
    kept *= 1.0 - wet * (0.15 + 0.15 * damp);
    float glance = 1.0 - clamp(-dot(n, v), 0.0, 1.0);
    glance *= glance;
    glance *= glance * (1.0 - clamp(-dot(n, v), 0.0, 1.0));
    added += glow * (wet * (1.0 - pond) * (0.02 + 0.55 * glance) * (0.35 + 0.65 * damp));

    vec2 p = weather.ground.xy + r.xz * weather.size.z;
    vec2 pc = floor(p);
    vec2 pf = p - pc;
    uint ph = Spot(weather.ground_cell.xy + ivec2(pc), 0x51ED270Bu);
    float beat = weather.beat.x + float(ph & 0xFFFFu) * (1.0 / 65536.0);
    float lap = floor(beat);
    float age = (beat - lap) * weather.beat.y;
    uint eh = Scramble(ph + uint(weather.count.x + int(lap)) * 0x27D4EB2Fu);
    vec2 tilt = vec2(0.0);
    float crest = 0.0;
    if (age < 1.0 && float(eh >> 20) * (1.0 / 4095.0) < weather.beat.z) {
      vec2 centre = vec2(0.30) + 0.40 * vec2(float(eh & 0x3FFu), float((eh >> 10) & 0x3FFu)) * (1.0 / 1023.0);
      float big = (0.55 + 0.45 * float((ph >> 16) & 0xFFu) * (1.0 / 255.0)) * (1.0 + 0.7 * pond);
      vec2 out_way = pf - centre;
      float apart = length(out_way);
      float soft = 0.020 + 0.035 * age;
      float fade = (1.0 - age) * (1.0 - age);
      float off = (apart - (0.03 + 0.15 * sqrt(age)) * big) / soft;
      float seen = clamp(1.6 * soft / max(grain * weather.size.z, 1.0e-6) - 0.3, 0.0, 1.0);
      float ring = (1.0 - smoothstep(0.0, 1.0, abs(off))) * fade;
      float speck = (1.0 - smoothstep(0.0, 0.09 * big, apart)) * max(1.0 - age * 3.5, 0.0) * 1.3;
      added += glow * ((ring * 0.22 * (1.0 - pond) + speck) * seen * level * weather.amount.y * 0.75);
      tilt = out_way * (off * exp2(-1.5 * off * off) * fade * seen * 0.60 / max(apart, 1.0e-4));
      crest = ring * seen;
    }
    if (pond > 0.0) {
      float swell = weather.down.w;
      vec2 turn = 6.2832 * g;
      tilt += (0.011 * clamp(1.0 - 2.5 * grain, 0.0, 1.0)) *
              (vec2(0.53, 0.85) * cos(dot(turn, vec2(5.0, 8.0)) + swell * 2.1) +
               vec2(-0.91, 0.41) * cos(dot(turn, vec2(-9.0, 4.0)) - swell * 1.7) +
               vec2(0.96, -0.26) * cos(dot(turn, vec2(11.0, -3.0)) + swell * 2.6));
      vec3 up = normalize(vec3(-tilt.x, 1.0, -tilt.y));
      float facing = clamp(-dot(up, v), 0.0, 1.0);
      float graze = 1.0 - facing;
      graze *= graze;
      float mirror = 0.04 + 0.96 * graze * graze;
      vec3 toward = reflect(v, up);
      toward.y = max(toward.y, 0.03);
      vec3 axis = cross(weather.across.xyz, weather.down.xyz);
      axis /= dot(axis, weather.ray.xyz);
      float aa = dot(weather.across.xyz, weather.across.xyz);
      float dd = dot(weather.down.xyz, weather.down.xyz);
      float ad = dot(weather.across.xyz, weather.down.xyz);
      float one = 1.0 / max(aa * dd - ad * ad, 1.0e-12);
      vec3 to_u = (weather.across.xyz * dd - weather.down.xyz * ad) * one;
      vec3 to_v = (weather.down.xyz * aa - weather.across.xyz * ad) * one;
      vec3 sky = glow;
      if (pond * mirror > 0.04) {
        vec4 image = Mirror(r, toward, screen, axis, to_u, to_v, ratio, last, exact * d_length < 45.0);
        sky = mix(glow, image.rgb, image.a);
      }
      if (dot(tilt, tilt) > 4.0e-4) {
        vec3 shift = vec3(tilt.x, 0.0, tilt.y) * (0.35 / max(exact, 0.5));
        vec2 below = clamp(screen + vec2(dot(to_u, shift), dot(to_v, shift)), vec2(0.0), vec2(1.0));
        vec3 under = textureLod(scene, below * ratio / weather.size.xy, 0.0).rgb;
        swapped = (4.0 * under * under - lin) * pond;
      }
      kept *= mix(1.0, (1.0 - mirror) * 0.86, pond);
      added += sky * (pond * (mirror + 0.10 * crest));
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
  vec3 plus = (added + swapped * kept) * (1.0 - fall) + drop * fall;
  float root = sqrt(k);
  result = vec4(s * root + (sqrt(max(s * s * k + 0.25 * plus, vec3(0.0))) - abs(s) * root), stored.a);
}
