// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from rbxcache (MIT), Copyright (c) 2026 pirxcy. Modified by Elixir.

[[vk::constant_id(0)]] const int RGBE = 0;
[[vk::constant_id(2)]] const int LINEAR = 0;

[[vk::binding(0, 0)]] cbuffer CB0 { float4 G[21]; };
[[vk::binding(1, 0)]] cbuffer CB1 { float4 P[22]; };
#if MAPS
[[vk::binding(0, 1)]] Texture2DArray SkyMapTexture;
[[vk::binding(0, 1)]] SamplerState SkyMapSampler;
#else
[[vk::binding(0, 1)]] Texture2D DiffuseMapTexture;
[[vk::binding(0, 1)]] SamplerState DiffuseMapSampler;
#endif

#define CAMERA_POSITION (G[11].xyz)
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

float3 Effect(float3 rgb, SkyIn i, float3 n)
{
    @EFFECT@
}

float4 main(SkyIn i) : SV_Target
{
#if MAPS
    float3 sent = Effect(float3(0.0, 0.0, 0.0), i, normalize(i.direction));
    if (LINEAR != 0)
    {
        sent = sent * sent;
    }
    else
    {
        sent = saturate(sent + Grain(i));
    }
    return float4(sent, 1.0);
#else
    float4 texel = DiffuseMapTexture.Sample(DiffuseMapSampler, i.uv);
    float4 c;
    if (RGBE != 0)
    {
        float exponent = texel.w;
        float3 decoded = (texel.xyz + 0.00196078442968428134918212890625) * exp2((floor(exponent * 255.0) * 0.125) - 16.0);
        c = float4(exponent > 0.0 ? decoded : float3(0.0, 0.0, 0.0), 1.0) * i.colour;
    }
    else
    {
        c = texel * i.colour;
        c.xyz = c.xyz * c.xyz;
    }
    float3 n = normalize(i.direction);
    float f = exp2(P[14].x / (0.001000000047497451305389404296875 + pow(max(n.y, 9.9999997473787516355514526367188e-06), P[14].y)));
    float3 up = saturate(n);
    up = up * up;
    float3 down = saturate(-n);
    down = down * down;
    float fs = saturate(f);
    float3 horizon = ((P[16] * up.x) + (P[17] * down.x) + (P[18] * up.y) + (P[19] * down.y) + (P[20] * up.z) + (P[21] * down.z)).xyz * G[19].xyz
        + (G[15].xyz * (saturate(pow(float3(1.0, 1.0, 1.0) * (0.5 + (dot(n, -G[16].xyz) * 0.5)), P[15].xyz) * (1.0 - f)) * P[15].w));
    float3 rgb = lerp(horizon, c.xyz, fs);
    if (LINEAR != 0)
    {
        float3 shown = Effect(sqrt(saturate(rgb)), i, n);
        rgb = shown * shown;
    }
    else
    {
        rgb = sqrt(saturate(rgb * G[20].y));
        rgb = Effect(rgb, i, n);
    }
    return float4(rgb * c.w, max(1.0 - fs, step(0.5, min(texel.x, texel.w))));
#endif
}
