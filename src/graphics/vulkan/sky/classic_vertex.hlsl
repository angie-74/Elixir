// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from rbxcache (MIT), Copyright (c) 2026 pirxcy. Modified by Elixir.

[[vk::binding(1, 0)]] cbuffer CB1 { float4 P[14]; };

struct VertexIn
{
    [[vk::location(0)]] float4 position : POSITION;
    [[vk::location(2)]] float4 colour : COLOR0;
    [[vk::location(4)]] float2 uv : TEXCOORD0;
};

struct VertexOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 direction : TEXCOORD1;
    [[vk::location(3)]] float3 clip : TEXCOORD2;
};

VertexOut main(VertexIn i)
{
    float4 local = i.position;
    float4 world = float4(dot(P[0], local), dot(P[1], local), dot(P[2], local), dot(P[3], local));
    float4 clip = float4(dot(P[4], world), dot(P[5], world), dot(P[6], world), dot(P[7], world));
    VertexOut o;
    o.position = float4(clip.x, -clip.y, 0.0, clip.w);
    o.uv = i.uv;
    o.colour = i.colour * lerp(P[13], P[12], saturate(world.y * 0.0005882352706976234912872314453125));
    o.direction = world.xyz;
    o.clip = float3(clip.x, -clip.y, clip.w);
    return o;
}
