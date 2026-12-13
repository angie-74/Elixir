// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#version 450

layout(set = 0, binding = 0) uniform sampler2D source;
#if TRAIL
layout(set = 1, binding = 0) uniform sampler2D before;
#endif

layout(push_constant) uniform Push {
    vec4 size;
    vec4 values;
    vec4 more;
} push;

#if GLOW
layout(location = 0) out vec4 glow;
#endif
#if TRAIL
layout(location = GLOW) out vec4 trail;
#endif

const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);

vec3 Bright(vec3 stored) {
    vec3 light = 4.0 * stored * stored;
    float bright = max(dot(light, kLuma), push.values.w * max(light.r, max(light.g, light.b)));
    float knee = push.values.y;
    float soft = clamp(bright - push.values.x + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 0.00001);
    float kept = max(soft, bright - push.values.x) / max(bright, 0.0001);
    return light * kept;
}

void main() {
    vec2 at = gl_FragCoord.xy * push.size.xy;
    vec2 texel = push.size.zw;
    vec3 a = textureLod(source, at + vec2(-texel.x, -texel.y), 0.0).rgb;
    vec3 b = textureLod(source, at + vec2(texel.x, -texel.y), 0.0).rgb;
    vec3 c = textureLod(source, at + vec2(-texel.x, texel.y), 0.0).rgb;
    vec3 d = textureLod(source, at + vec2(texel.x, texel.y), 0.0).rgb;
#if GLOW
    glow = vec4((Bright(a) + Bright(b) + Bright(c) + Bright(d)) * (0.25 * push.values.z), 1.0);
#endif
#if TRAIL
    vec3 now = (a + b + c + d) * 0.25;
    vec3 then = texelFetch(before, ivec2(gl_FragCoord.xy), 0).rgb;
    vec3 apart = abs(now - then);
    float gap = max(apart.r, max(apart.g, apart.b));
    float trust = 1.0 - smoothstep(0.35, 0.70, gap);
    float moved = clamp((gap - push.more.y) * push.more.z, 0.0, 1.0);
    trail = vec4(mix(now, then, push.more.x * trust), moved * trust * push.more.w);
#endif
}
