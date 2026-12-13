// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#version 450

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform Push {
    vec4 size;
    vec4 values;
} push;

layout(location = 0) out vec4 colour;

void main() {
    vec2 stepSize = push.size.zw;
    vec2 sourcePixel = gl_FragCoord.xy * push.size.xy / stepSize - 0.5;
    vec2 base = floor(sourcePixel);
    vec2 f = sourcePixel - base;
    vec2 leftWeight = 3.0 - 2.0 * f;
    vec2 rightWeight = 1.0 + 2.0 * f;
    vec2 lo = (base + 0.5 - (1.0 - f) / leftWeight) * stepSize;
    vec2 hi = (base + 1.5 + f / rightWeight) * stepSize;
    vec2 t = rightWeight * 0.25;
    vec3 top = mix(textureLod(source, lo, 0.0).rgb, textureLod(source, vec2(hi.x, lo.y), 0.0).rgb, t.x);
    vec3 bottom = mix(textureLod(source, vec2(lo.x, hi.y), 0.0).rgb, textureLod(source, hi, 0.0).rgb, t.x);
    colour = vec4(mix(top, bottom, t.y), 1.0);
}
