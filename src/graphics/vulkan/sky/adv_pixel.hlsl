// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from rbxcache (MIT), Copyright (c) 2026 pirxcy. Modified by Elixir.

[[vk::constant_id(2)]] const int LINEAR = 0;

[[vk::binding(0, 0)]] cbuffer CB0 { float4 G[21]; };
[[vk::binding(0, 1)]] Texture2DArray SkyMapTexture;
[[vk::binding(0, 1)]] SamplerState SkyMapSampler;

#define SUN_DIRECTION (G[16].xyz)

struct SkyIn
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 direction : TEXCOORD0;
    [[vk::location(1)]] float2 uv : TEXCOORD1;
    [[vk::location(2)]] float4 colour : TEXCOORD2;
    [[vk::location(3)]] float3 clip : TEXCOORD3;
};

@COMMON@

@FUNCTIONS@

float3 Effect(SkyIn i, float3 n)
{
    @EFFECT@
}

float4 main(SkyIn i) : SV_Target
{
    float3 sent = Effect(i, normalize(i.direction));
    if (LINEAR != 0)
    {
        sent = sent * sent;
    }
    else
    {
        sent = saturate(sent + Grain(i));
    }
    return float4(sent, 1.0);
}
