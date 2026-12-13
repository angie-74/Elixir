// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#version 450

layout(location = 0) in vec4 stored;
layout(location = 1) in vec2 coord;
layout(location = 2) in vec2 screen;
layout(location = 0) out vec4 result;

layout(set = 0, binding = 1) uniform sampler2D glow;
#if DEPTH == 1
layout(set = 0, binding = 2) uniform sampler2D far;
#elif DEPTH == 2
layout(set = 0, binding = 2) uniform sampler2DMS far;
#endif
#if WEATHER == 3
layout(set = 0, binding = 0) uniform sampler2D history;
#endif
#if DEPTH || WEATHER == 3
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
  vec4 sun;
  vec4 sun_light;
  vec4 air;
  vec4 sun_place;
  vec4 shade;
  vec4 lens;
  vec4 tone;
#if WEATHER == 3
  vec4 adjust;
  vec4 tint;
  vec4 live;
#endif
} weather;

const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);
const float kTurn = 2.3999632;
const int kBeamTaps = 12;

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

float Even(float value, vec2 odd) {
  float level = value + dFdxFine(value) * (0.5 - odd.x);
  return level + dFdyFine(level) * (0.5 - odd.y);
}

vec3 Even(vec3 value, vec2 odd) {
  vec3 level = value + dFdxFine(value) * (0.5 - odd.x);
  return level + dFdyFine(level) * (0.5 - odd.y);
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

#if WEATHER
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
#if WEATHER == 3
    float body;
    if (weather.live.x > 1.5) {
#else
    float body;
#endif
#if WEATHER != 1
    float turn = weather.down.w * (0.30 + 0.20 * float((hc >> 16) & 0xFFu) * (1.0 / 255.0)) + float(hc >> 24) * (1.0 / 255.0);
    o += weather.look[k].w * vec2(Wave(turn), Wave(turn * 0.83 + 0.25));
    vec2 away = (f - o) / wide;
    float tall = weather.lean[k].w;
    float up = (fv - tall - (1.0 - 2.0 * tall) * high) / tall;
    body = max(1.0 - dot(away, away) - up * up, 0.0);
    body = body * (2.0 - body);
#endif
#if WEATHER == 3
    } else {
#endif
#if WEATHER != 2
    vec2 away = (f - o) / wide;
    float along = (fv - (1.0 - weather.lean[k].w) * high) / weather.lean[k].w;
    body = max(1.0 - dot(away, away), 0.0) * clamp(along * 7.0, 0.0, 1.0) * clamp((1.0 - along) * 2.0, 0.0, 1.0) *
                 step(0.0, along);
#endif
#if WEATHER == 3
    }
#endif
    shown = body * kept * weather.look[k].y * open;
  }
  return shown;
}
#endif

vec3 Glow(vec2 at, vec2 ratio) {
  return textureLod(glow, clamp(at, vec2(0.0), vec2(1.0)) * ratio / weather.size.xy, 0.0).rgb;
}

vec3 Ghost(vec2 at, vec2 ratio) {
  float central = 1.0 - clamp(length((at - vec2(0.5)) * vec2(weather.sun_place.w, 1.0)) * 1.3, 0.0, 1.0);
  vec3 beside = 0.5 * (Glow(at + vec2(0.09, 0.0), ratio) + Glow(at - vec2(0.09, 0.0), ratio));
  return max(Glow(at, ratio) - beside, vec3(0.0)) * (central * central);
}

#if DEPTH
const int kMirrorSteps = 8;
const int kMirrorFinds = 2;
const float kMirrorFirst = 0.30;
const float kMirrorGrowth = 2.4;
const float kMirrorFar = 400.0;
const float kMirrorNear = 0.2;
const float kSkyReach = 3000.0;
const int kShadeTaps = 8;
const float kShadeRadius = 2.4;
const float kShadeReach = 420.0;
const int kContactSteps = 8;
const int kBlurTaps = 8;

float Reach(ivec2 texel) {
  return 1.0 / max(texelFetch(far, texel, 0).r * weather.ray.w + weather.across.w, 1.0e-6);
}

float Between(vec2 at, ivec2 last) {
  vec2 p = at - 0.5;
  vec2 base = floor(p);
  vec2 f = p - base;
  ivec2 i = ivec2(base);
  float a = texelFetch(far, clamp(i, ivec2(0), last), 0).r;
  float b = texelFetch(far, clamp(i + ivec2(1, 0), ivec2(0), last), 0).r;
  float c = texelFetch(far, clamp(i + ivec2(0, 1), ivec2(0), last), 0).r;
  float e = texelFetch(far, clamp(i + ivec2(1, 1), ivec2(0), last), 0).r;
  float deep = mix(mix(a, b, f.x), mix(c, e, f.x), f.y);
  return 1.0 / max(deep * weather.ray.w + weather.across.w, 1.0e-6);
}

float Plane(ivec2 texel, ivec2 last) {
  float above = texelFetch(far, clamp(texel - ivec2(0, 1), ivec2(0), last), 0).r;
  float here = texelFetch(far, texel, 0).r;
  float below = texelFetch(far, clamp(texel + ivec2(0, 1), ivec2(0), last), 0).r;
  return step(abs(above + below - 2.0 * here), 0.04 * abs(below - above) + 1.0e-7);
}

vec3 Lit(vec2 at, vec2 ratio) {
  vec3 c = textureLod(scene, at * ratio / weather.size.xy, 0.0).rgb;
  return 4.0 * c * c;
}

vec4 Mirror(vec3 from, vec3 toward, vec2 start, vec3 axis, vec3 to_u, vec3 to_v, vec2 ratio, ivec2 last, bool march,
            vec4 around, float first) {
  float t = first;
  float before = 0.0;
  float short_by = 0.05;
  float past_by = 0.0;
  vec2 spot = start;
  float crossed = 0.0;
  float left = 0.0;
  float f0 = dot(axis, from);
  float f1 = dot(axis, toward);
  vec2 p0 = vec2(dot(to_u, from), dot(to_v, from));
  vec2 p1 = vec2(dot(to_u, toward), dot(to_v, toward));
  vec2 base = vec2(dot(to_u, weather.ray.xyz), dot(to_v, weather.ray.xyz));
  if (march) {
    for (int i = 0; i < kMirrorSteps; ++i) {
      float f = f0 + f1 * t;
      vec2 s = (p0 + p1 * t) / max(f, 1.0e-4) - base;
      if (f < kMirrorNear || s.x < 0.0 || s.x > 1.0 || s.y < 0.0 || s.y > 1.0) {
        left = 1.0;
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
      if (t > kMirrorFar) break;
    }
  }
  float weight = 0.0;
  if (crossed > 0.5) {
    float low = before;
    float high = t;
    for (int j = 0; j < kMirrorFinds; ++j) {
      float middle = low + (high - low) * clamp(short_by / (short_by + past_by), 0.12, 0.88);
      float f = f0 + f1 * middle;
      vec2 s = (p0 + p1 * middle) / max(f, 1.0e-4) - base;
      float past = f - Reach(clamp(ivec2(s * ratio), ivec2(0), last)) * 1.01 - 0.05;
      if (past > 0.0) {
        high = middle;
        past_by = past;
      } else {
        low = middle;
        short_by = -past;
      }
    }
    float met = low + (high - low) * clamp(short_by / (short_by + past_by), 0.0, 1.0);
    float f = f0 + f1 * met;
    spot = clamp((p0 + p1 * met) / max(f, 1.0e-4) - base, vec2(0.0), vec2(1.0));
    float thick = past_by / max(f, 1.0);
    weight = clamp(1.5 - thick * 6.0, 0.0, 1.0) * clamp(min(spot.x, 1.0 - spot.x) * 14.0, 0.0, 1.0) *
             clamp(min(spot.y, 1.0 - spot.y) * 12.0, 0.0, 1.0);
  } else {
    if (f1 > 1.0e-3) {
      vec2 s = clamp(p1 / f1 - base, vec2(0.0), vec2(1.0));
      float beyond = Reach(clamp(ivec2(s * ratio), ivec2(0), last));
      if (beyond >= kSkyReach) {
        spot = s;
        weight = 1.0;
      } else if (left < 0.5 && beyond > (f0 + f1 * before) * 1.5 + 8.0) {
        spot = s;
        weight = 0.85;
      }
    }
  }
  vec3 seen = around.rgb;
  if (weight > 0.0) seen = mix(around.rgb, Lit(spot, ratio), weight);
  return vec4(seen, mix(around.a, 1.0, weight));
}
#endif

#if WEATHER == 3
vec3 LiveSample() {
  vec3 rgb = stored.rgb;
  if (weather.live.z > 0.0) {
    vec4 before = textureLod(history, coord, 0.0);
    rgb = mix(rgb, before.rgb, before.a * weather.live.z);
  }
  if (weather.adjust.x > 0.0) {
    vec2 dx = dFdx(coord);
    vec2 dy = dFdy(coord);
    vec3 sum = textureLod(scene, coord + dx, 0.0).rgb + textureLod(scene, coord - dx, 0.0).rgb +
               textureLod(scene, coord + dy, 0.0).rgb + textureLod(scene, coord - dy, 0.0).rgb;
    float edge = dot(stored.rgb - sum * 0.25, kLuma) * weather.adjust.x;
    rgb += clamp(edge, -weather.adjust.y, weather.adjust.y);
  }
  if (weather.live.y > 0.0) {
    vec3 bright = textureLod(glow, coord, 0.0).rgb;
    rgb += sqrt(max(rgb * rgb + bright * weather.live.y, vec3(0.0))) - abs(rgb);
  }
  return rgb;
}

vec3 LiveColour(vec3 rgb) {
  if (weather.adjust.z > 0.0) {
    vec3 held = clamp(rgb, 0.0, 1.0);
    rgb = mix(held, held * held * (3.0 - 2.0 * held), weather.adjust.z);
  }
  if (weather.adjust.w > 0.0) {
    float grey = dot(rgb, kLuma);
    float spread = max(rgb.r, max(rgb.g, rgb.b)) - min(rgb.r, min(rgb.g, rgb.b));
    rgb += (rgb - vec3(grey)) * ((1.0 - clamp(spread, 0.0, 1.0)) * weather.adjust.w);
  }
  rgb *= weather.tint.rgb;
  if (weather.tint.w > 0.0)
    rgb *= 1.0 - weather.tint.w * smoothstep(0.50, 1.45, length(2.0 * screen - 1.0));
  return rgb;
}
#endif

void main() {
  vec3 d = weather.ray.xyz + weather.across.xyz * screen.x + weather.down.xyz * screen.y;
  float d_length = length(d);
  vec3 v = d / d_length;
#if WEATHER == 3
  vec3 s = LiveSample();
  if (weather.live.w < 0.5) {
    result = vec4(LiveColour(s), stored.a);
    return;
  }
#else
  vec3 s = stored.rgb;
#endif
  vec3 lin = 4.0 * s * s;
  float lum = dot(lin, kLuma);
  float kept = 1.0;
  vec3 added = vec3(0.0);
  vec3 swapped = vec3(0.0);
  float shade = 1.0;
  vec3 bounce = vec3(0.0);
  vec3 hazy = lin;
  float blur = 0.0;
  vec3 beam = vec3(0.0);
  vec3 flare = vec3(0.0);

  float across_pixels = 1.0 / max(abs(dFdx(screen.x)), 1.0e-7);
  float down_pixels = 1.0 / max(abs(dFdy(screen.y)), 1.0e-7);
  float tx = fract(screen.x * across_pixels * 0.5 + 0.125) * 2.0;
  float ty = fract(screen.y * down_pixels * 0.5 + 0.125) * 2.0;
  vec2 odd = vec2(((tx > 1.0) == (dFdx(tx) > 0.0)) ? 1.0 : 0.0, ((ty > 1.0) == (dFdy(ty) > 0.0)) ? 1.0 : 0.0);
  float quad = odd.x + 2.0 * odd.y;
  vec2 ratio = coord * weather.size.xy / max(screen, vec2(1.0e-6));

#if WEATHER
  float light_lum = max(dot(weather.light.rgb, kLuma), 1.0e-4);
#endif
#if DEPTH
  ivec2 last = ivec2(weather.size.xy) - 1;
  float larger = weather.tone.w;
#if DEPTH == 2
  ivec2 pixel = ivec2(coord * weather.size.xy);
  ivec2 texel = clamp(pixel + (pixel & 1), ivec2(0), last);
  float surface;
  vec2 here;
  if (larger > 0.0) {
    surface = Between(coord * weather.size.xy, last);
    here = screen;
  } else {
    surface = Reach(texel);
    here = (vec2(texel) + 0.5) / ratio;
  }
  vec3 r0 = (weather.ray.xyz + weather.across.xyz * here.x + weather.down.xyz * here.y) * surface;
  vec3 rx = dFdx(r0);
  vec3 ry = dFdy(r0);
  vec3 n = cross(rx, ry);
  float steady = larger > 0.0 ? step(fwidth(surface) * larger, 0.06 * surface + 0.02)
                              : step(max(abs(dFdx(surface)), abs(dFdy(surface))), 0.12 * surface + 0.04);
  float grain = larger > 0.0 ? length(abs(rx.xz) + abs(ry.xz)) : 0.5 * (length(rx.xz) + length(ry.xz));
#else
  ivec2 texel = clamp(ivec2(coord * weather.size.xy), ivec2(0), last);
  float surface;
  if (larger > 0.0) {
    surface = Between(coord * weather.size.xy, last);
  } else {
    surface = Reach(texel);
  }
  vec3 r0 = d * surface;
  vec3 rx = dFdx(r0);
  vec3 ry = dFdy(r0);
  vec3 n = cross(rx, ry);
  float steady = step(fwidth(surface) * max(larger, 1.0), 0.06 * surface + 0.02);
  float grain = length(abs(rx.xz) + abs(ry.xz));
#endif
  n /= max(length(n), 1.0e-20);
  n = dot(n, d) > 0.0 ? -n : n;
  bool solid = surface < kSkyReach;
  float firm = steady;
  if (steady < 0.5 && solid && n.y > 0.985) firm = Plane(texel, last);
  float rough = clamp(fwidth(lum) * max(larger, 1.0) * 5.0 / (lum + 0.04), 0.0, 1.0) *
                clamp(1.5 - surface * (1.0 / 80.0), 0.0, 1.0);
  vec3 axis = cross(weather.across.xyz, weather.down.xyz);
  axis /= dot(axis, weather.ray.xyz);
  float aa = dot(weather.across.xyz, weather.across.xyz);
  float dd = dot(weather.down.xyz, weather.down.xyz);
  float ad = dot(weather.across.xyz, weather.down.xyz);
  float one = 1.0 / max(aa * dd - ad * ad, 1.0e-12);
  vec3 to_u = (weather.across.xyz * dd - weather.down.xyz * ad) * one;
  vec3 to_v = (weather.down.xyz * aa - weather.across.xyz * ad) * one;
  float facing = clamp(-dot(n, v), 0.0, 1.0);

  if ((weather.shade.x > 0.0 || weather.shade.y > 0.0) && solid) {
    float radius = kShadeRadius;
    vec2 span = radius * vec2(length(to_u), length(to_v)) / surface;
    float most = 0.07 / max(span.y, 1.0e-6);
    if (most < 1.0) {
      span *= most;
      radius *= most;
    }
    float fits = clamp(span.y * ratio.y * 0.5 - 0.5, 0.0, 1.0) *
                 clamp((kShadeReach - surface) / (0.3 * kShadeReach), 0.0, 1.0) * steady;
    if (fits > 0.0) {
      float hidden = 0.0;
      vec3 lit = vec3(0.0);
      float shrink = 1.0 / (radius * radius);
      for (int i = 0; i < kShadeTaps; ++i) {
        float index = float(i * 4) + quad + 0.5;
        float turn = index * kTurn;
        vec2 at = screen + span * (sqrt(index * (1.0 / float(kShadeTaps * 4))) * vec2(cos(turn), sin(turn)));
        if (at.x < 0.0 || at.x > 1.0 || at.y < 0.0 || at.y > 1.0) continue;
        float z = Reach(clamp(ivec2(at * ratio), ivec2(0), last));
        vec3 toward = (weather.ray.xyz + weather.across.xyz * at.x + weather.down.xyz * at.y) * z - r0;
        float apart = dot(toward, toward);
        float tilt = dot(n, toward) * inversesqrt(apart + 1.0e-6);
        float weight = max(1.0 - apart * shrink, 0.0) * max((tilt - 0.14) * (1.0 / 0.86), 0.0);
        hidden += weight;
        if (weather.shade.y > 0.0 && weight > 0.0) lit += Lit(at, ratio) * weight;
      }
      float open = 1.0 - fits * weather.shade.x * min(hidden * (2.2 / float(kShadeTaps)), 1.0);
      float tint = clamp(lum, 0.0, 1.0);
      shade = min(max(open, ((open * (2.0404 * tint - 0.3324) - 4.7951 * tint + 0.6417) * open + 2.7552 * tint + 0.6903) * open),
                  1.0);
      float peak = max(lin.r, max(lin.g, lin.b));
      bounce = lit * mix(vec3(1.0), lin / max(peak, 0.02), 0.7) * (fits * weather.shade.y * (0.7 / float(kShadeTaps)));
    }
  }

  if (weather.shade.w > 0.0 && weather.sun.w > 0.0 && solid && steady > 0.5) {
    float lit = dot(n, weather.sun.xyz);
    float nearby = clamp((260.0 - surface) * (1.0 / 80.0), 0.0, 1.0);
    if (lit > 0.03 && nearby > 0.0) {
      float reach = min(1.8, 0.02 * surface + 0.35);
      vec3 from = r0 + n * (0.03 + 0.004 * surface);
      float contact = 0.0;
      for (int i = 0; i < kContactSteps; ++i) {
        vec3 q = from + weather.sun.xyz * (reach * (float(i) + 0.25 + 0.25 * quad) * (1.0 / float(kContactSteps)));
        float f = dot(axis, q);
        if (f < kMirrorNear) break;
        vec3 w = q / f - weather.ray.xyz;
        vec2 at = vec2(dot(to_u, w), dot(to_v, w));
        if (at.x < 0.0 || at.x > 1.0 || at.y < 0.0 || at.y > 1.0) break;
        float behind = f - Reach(clamp(ivec2(at * ratio), ivec2(0), last));
        if (behind > 0.04 + 0.006 * f && behind < 2.2 + 0.04 * f) {
          contact = 1.0 - 0.6 * float(i) * (1.0 / float(kContactSteps));
          break;
        }
      }
      shade *= 1.0 - weather.shade.w * weather.sun.w * 0.75 * contact * smoothstep(0.03, 0.30, lit) * nearby;
    }
  }

  float damp = 0.0;
  vec3 r = r0;
  float exact = surface;
#if WEATHER
  float limit = weather.amount.w;
  float within = clamp((limit - surface * d_length) / (0.45 * limit), 0.0, 1.0) * firm;
  float level = smoothstep(0.72, 0.93, n.y) * within;
  vec3 glare = weather.light.rgb * min(1.0, lum * 4.0 / light_lum);
#if WEATHER == 3
  if (weather.live.x < 0.5) level = 0.0;
  if (solid && weather.live.x == 1.0) {
#elif WEATHER == 1
  if (solid) {
#endif
#if WEATHER != 2
    float soaked = weather.amount.z * within * (1.0 - smoothstep(0.72, 0.93, n.y));
    float glance = 1.0 - facing;
    glance *= glance;
    glance *= glance * (1.0 - facing);
    kept *= 1.0 - 0.09 * soaked;
    added += glare * (soaked * (0.015 + 0.30 * glance));
    damp = soaked;
  }
#endif
  if (level > 0.0) {
    exact = dot(n, r0) / min(dot(n, d), -1.0e-6);
    r = d * exact;
#if WEATHER == 3
    if (weather.live.x > 1.5) {
#endif
#if WEATHER != 1
    float cover = weather.amount.z * level * 0.75;
    kept *= 1.0 - cover;
    added += weather.light.rgb * (min(1.0, lum * 3.0 / light_lum) * cover);
#endif
#if WEATHER == 3
    } else {
#endif
#if WEATHER != 2
    float wet = weather.amount.z * level;
    damp = max(damp, wet);
    kept *= 1.0 - 0.24 * wet;
    float glance = 1.0 - facing;
    glance *= glance;
    glance *= glance * (1.0 - facing);
    added += glare * (wet * (0.02 + 0.55 * glance) * (weather.tone.y > 0.5 ? 0.25 : 0.74));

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
      float big = 0.55 + 0.45 * float((ph >> 16) & 0xFFu) * (1.0 / 255.0);
      float apart = length(pf - centre);
      float soft = 0.020 + 0.035 * age;
      float fade = (1.0 - age) * (1.0 - age);
      float off = (apart - (0.03 + 0.15 * sqrt(age)) * big) / soft;
      float seen = clamp(1.6 * soft / max(grain * weather.size.z, 1.0e-6) - 0.3, 0.0, 1.0);
      float ring = (1.0 - smoothstep(0.0, 1.0, abs(off))) * fade;
      float speck = (1.0 - smoothstep(0.0, 0.09 * big, apart)) * max(1.0 - age * 3.5, 0.0) * 1.3;
      added += glare * ((ring * 0.22 + speck) * seen * level * weather.amount.y * 0.75);
    }
#endif
#if WEATHER == 3
    }
#endif
  }
#endif

  if (weather.tone.y > 0.5) {
    float gloss = 0.0;
    float flat_ground = smoothstep(0.80, 0.97, n.y);
    if (solid) {
      float graze = 1.0 - facing;
      float steep = graze * graze;
      steep *= steep * graze;
      gloss = weather.shade.z * (weather.tone.y > 1.5 ? 1.0 : flat_ground) * firm *
              (0.04 + mix(0.55, 0.92, damp) * steep) * (1.0 - 0.6 * rough) *
              max(clamp((300.0 - surface) * (1.0 / 120.0), 0.0, 1.0), flat_ground);
    }
    vec4 mirrored = vec4(0.0);
    if (gloss > 0.02) {
      vec3 toward = reflect(v, n);
      vec3 side = cross(toward, n);
      side /= max(length(side), 1.0e-4);
      vec3 lift = cross(side, toward);
      float soft = mix(0.0030, 0.0012, damp) * (1.0 + 2.0 * rough);
      toward = normalize(toward + (side * (odd.x - 0.5) + lift * (odd.y - 0.5)) * (2.0 * soft));
      if (flat_ground > 0.5) toward.y = max(toward.y, 0.03);
      vec4 around = vec4(weather.air.rgb * (0.55 + 0.45 * clamp(toward.y * 2.0 + 0.5, 0.0, 1.0)), 0.8 * weather.air.w);
      float first = clamp(1.2 * max(length(rx), length(ry)), kMirrorFirst, 60.0);
      mirrored = Mirror(r, toward, screen, axis, to_u, to_v, ratio, last, exact * d_length < 260.0, around, first);
    }
    float mine = gloss * mirrored.a;
    vec3 mine_shine = mirrored.rgb * mine;
    float alike = clamp(1.0 - abs(Even(gloss, odd) - gloss) * 6.0, 0.0, 1.0);
    kept *= 1.0 - clamp(mix(mine, Even(mine, odd), alike), 0.0, 1.0);
    added += max(mix(mine_shine, Even(mine_shine, odd), alike), vec3(0.0));
  }

  if (weather.lens.x > 0.0) {
    vec2 middle = vec2(0.5);
    float focus = Reach(clamp(ivec2(middle * ratio), ivec2(0), last));
    focus = min(focus, Reach(clamp(ivec2((middle + vec2(0.03, 0.0)) * ratio), ivec2(0), last)));
    focus = min(focus, Reach(clamp(ivec2((middle - vec2(0.03, 0.0)) * ratio), ivec2(0), last)));
    focus = min(focus, Reach(clamp(ivec2((middle + vec2(0.0, 0.05)) * ratio), ivec2(0), last)));
    focus = min(focus, Reach(clamp(ivec2((middle - vec2(0.0, 0.05)) * ratio), ivec2(0), last)));
    float begins = focus * 1.3 + 3.0;
    float behind = clamp(1.0 - begins / max(surface, begins), 0.0, 1.0);
    float wide = focus < kSkyReach ? weather.lens.x * behind * (0.0085 * weather.size.y) : 0.0;
    if (wide > 0.5) {
      float mine = 1.0 + 0.6 * min(lum, 3.0);
      vec3 sum = lin * mine;
      float total = mine;
      for (int i = 0; i < kBlurTaps; ++i) {
        float index = float(i * 4) + quad + 0.5;
        float turn = index * kTurn;
        vec2 at = clamp(screen + (wide * sqrt(index * (1.0 / float(kBlurTaps * 4)))) * vec2(cos(turn), sin(turn)) / ratio,
                        vec2(0.0), vec2(1.0));
        vec3 tap = Lit(at, ratio);
        float weight = smoothstep(begins * 0.85, begins, Reach(clamp(ivec2(at * ratio), ivec2(0), last))) *
                       (1.0 + 0.6 * min(dot(tap, kLuma), 3.0));
        sum += tap * weight;
        total += weight;
      }
      hazy = sum / total;
      blur = clamp(wide - 0.5, 0.0, 1.0);
    }
  }

#if WEATHER
  if (solid) {
    float veil = min(weather.tone.z * (1.0 - exp(-surface * d_length * 0.0016)), 0.7);
    kept *= 1.0 - veil;
    added = added * (1.0 - veil) + (weather.light.rgb * (lum * 0.75 / light_lum) + glare * 0.25) * veil;
  }
#endif

  if (weather.lens.w > 0.0) {
    float far_off = min(surface, 1600.0) * d_length;
    float rise = v.y * far_off * (1.0 / 70.0);
    float through = abs(rise) < 1.0e-3 ? 1.0 : min((1.0 - exp(-rise)) / rise, 3.0);
    vec2 where = (vec2(weather.ground_cell.zw) + weather.ground.zw) * (1.0 / 9.0) +
                 v.xz * (min(far_off, 160.0) * (0.45 / 63.0)) + vec2(weather.down.w * 0.012, weather.down.w * 0.007);
    float thick = weather.lens.w * 0.0026 * far_off * through * (0.86 + 0.28 * Noise(where, ivec2(0), 0x3C6EF372u));
    float clear = exp(-thick);
    float sunward = max(dot(v, weather.sun.xyz), 0.0);
    sunward *= sunward;
    sunward *= sunward;
    vec3 colour = weather.air.rgb + weather.sun_light.rgb * (0.10 * sunward * sunward * weather.sun.w);
    kept *= clear;
    added = added * clear + colour * (1.0 - clear);
  }
#else
  float surface = 1.0e6;
#endif

  if (weather.lens.y > 0.0 && weather.sun_place.z > 0.5 && weather.sun.w > 0.0) {
    vec2 aim = weather.sun_place.xy;
    vec2 outside = max(max(-aim, aim - vec2(1.0)), vec2(0.0));
    float seen = clamp(1.0 - 1.5 * max(outside.x, outside.y), 0.0, 1.0);
    vec2 way = aim - screen;
    float near = clamp(1.0 - length(way * vec2(weather.sun_place.w, 1.0)) * 0.9, 0.0, 1.0);
    if (seen * near > 0.0) {
      vec2 hop = way * (0.92 / float(kBeamTaps));
      vec2 at = screen + hop * (0.25 + 0.25 * quad);
      vec3 calm = min(Glow(aim + vec2(0.14, 0.0), ratio), Glow(aim - vec2(0.14, 0.0), ratio)) * 1.1;
      float weight = 1.0;
      float total = 0.0;
      for (int i = 0; i < kBeamTaps; ++i) {
        beam += max(Glow(at, ratio) - calm, vec3(0.0)) * weight;
        total += weight;
        weight *= 0.93;
        at += hop;
      }
      beam *= weather.lens.y * 2.4 * seen * near * near * weather.sun.w / total;
    }
  }

  if (weather.lens.z > 0.0) {
    vec2 flipped = vec2(1.0) - screen;
    vec2 hop = (vec2(0.5) - flipped) * 0.37;
    flare = Ghost(flipped, ratio) * vec3(1.0, 0.92, 0.82) + Ghost(flipped + hop, ratio) * vec3(0.82, 0.92, 1.0) +
            Ghost(flipped + hop * 2.0, ratio) * vec3(0.90, 1.0, 0.86) +
            Ghost(flipped + hop * 3.0, ratio) * vec3(1.0, 0.85, 0.94);
    vec2 round_way = hop * vec2(weather.sun_place.w, 1.0);
    vec2 ring = flipped + hop * (0.43 / max(length(round_way), 1.0e-4));
    float rim = 1.0 - clamp(abs(length((screen - vec2(0.5)) * vec2(weather.sun_place.w, 1.0)) - 0.43) * 6.0, 0.0, 1.0);
    vec3 around = 0.5 * (Glow(ring + vec2(0.09, 0.0), ratio) + Glow(ring - vec2(0.09, 0.0), ratio));
    flare += max(Glow(ring, ratio) - around, vec3(0.0)) * vec3(0.80, 0.87, 1.0) * (rim * rim * 0.45);
    flare *= weather.lens.z * 0.65;
  }

  if (weather.shade.x > 0.0 || weather.shade.w > 0.0) shade = clamp(Even(shade, odd), 0.0, 1.0);
  if (weather.shade.y > 0.0) bounce = max(Even(bounce, odd), vec3(0.0));
  if (weather.lens.y > 0.0) beam = max(Even(beam, odd), vec3(0.0));
  if (weather.lens.x > 0.0) {
    float around = Even(blur, odd);
    vec3 evened = max(Even(hazy, odd), vec3(0.0));
    swapped += (mix(hazy, evened, clamp(1.0 - abs(around - blur) * 4.0, 0.0, 1.0)) - lin) * blur;
  }
  kept *= shade;

#if WEATHER
  float fall = 0.0;
  if (weather.amount.x > 0.0) fall = Sheet(0, d, d_length, surface) + Sheet(1, d, d_length, surface) + Sheet(2, d, d_length, surface) +
               Sheet(3, d, d_length, surface);
  fall = min(fall * weather.amount.x, 0.92);
  vec3 drop = weather.light.rgb * min(1.0, lum * weather.light.w / light_lum);
#else
  float fall = 0.0;
  vec3 drop = vec3(0.0);
#endif
  float k = kept * (1.0 - fall);
  vec3 plus = (added + (swapped + bounce) * kept) * (1.0 - fall) + drop * fall + beam + flare;
  if (weather.tone.x > 0.0) {
    vec3 whole = max(lin * k + plus, vec3(0.0));
    vec3 shaped = 0.22 * pow(whole * (1.0 / 0.22), vec3(1.0 + 0.32 * weather.tone.x));
    shaped /= vec3(1.0) + 0.22 * weather.tone.x * max(shaped - vec3(0.9), vec3(0.0));
    float grey = dot(shaped, kLuma);
    shaped = mix(shaped, vec3(grey), 0.35 * weather.tone.x * smoothstep(1.2, 4.0, grey));
    result = vec4(sqrt(max(shaped, vec3(0.0))) * 0.5, stored.a);
  } else {
    float root = sqrt(k);
    result = vec4(s * root + (sqrt(max(s * s * k + 0.25 * plus, vec3(0.0))) - abs(s) * root), stored.a);
  }
#if WEATHER == 3
  result.rgb = LiveColour(result.rgb);
#endif
}
