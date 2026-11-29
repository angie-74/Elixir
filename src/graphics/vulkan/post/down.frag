// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#version 450

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform Push {
    vec4 size;
    vec4 values;
} push;

layout(location = 0) out vec4 colour;

vec3 Read(vec2 at, float x, float y) {
    return textureLod(source, at + vec2(x, y) * push.size.zw, 0.0).rgb;
}

void main() {
    vec2 at = gl_FragCoord.xy * push.size.xy;
    vec3 middle = Read(at, 0.0, 0.0);
    vec3 corners = Read(at, -2.0, -2.0) + Read(at, 2.0, -2.0) + Read(at, -2.0, 2.0) + Read(at, 2.0, 2.0);
    vec3 edges = Read(at, 0.0, -2.0) + Read(at, -2.0, 0.0) + Read(at, 2.0, 0.0) + Read(at, 0.0, 2.0);
    vec3 inner = Read(at, -1.0, -1.0) + Read(at, 1.0, -1.0) + Read(at, -1.0, 1.0) + Read(at, 1.0, 1.0);
    colour = vec4(middle * 0.125 + corners * 0.03125 + edges * 0.0625 + inner * 0.125, 1.0);
}
