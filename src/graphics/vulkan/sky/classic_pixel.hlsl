// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from rbxcache (MIT), Copyright (c) 2026 pirxcy. Modified by Elixir.

[[vk::constant_id(0)]] const int RGBE = 0;
[[vk::constant_id(1)]] const int VCOLOR = 1;

#if GLOBALS
[[vk::binding(0, 0)]] cbuffer CB0 { float4 G[21]; };
#define CAMERA_POSITION (G[11].xyz)
#define SUN_DIRECTION (G[16].xyz)
#else
#define CAMERA_POSITION (float3(0.0, 0.0, 0.0))
#define SUN_DIRECTION (float3(-0.45, -0.35, -0.82))
#endif
#if MAPS
[[vk::binding(0, 1)]] Texture2DArray SkyMapTexture;
[[vk::binding(0, 1)]] SamplerState SkyMapSampler;
#else
[[vk::binding(0, 1)]] Texture2D DiffuseMapTexture;
[[vk::binding(0, 1)]] SamplerState DiffuseMapSampler;
#endif

struct SkyIn
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 direction : TEXCOORD1;
    [[vk::location(3)]] float3 clip : TEXCOORD2;
};

@COMMON@

float3 sqr3(float3 x)
{
    return x * x;
}

@FUNCTIONS@

float3 Effect(float3 rgb, SkyIn i, float3 n)
{
    @EFFECT@
}

float SkyboxFace(float3 p)
{
    float3 change = abs(ddx(p)) + abs(ddy(p));
    float flat = min(change.x, min(change.y, change.z)) / max(length(p), 0.0001);
    return 1.0 - smoothstep(0.000015, 0.00006, flat);
}

float4 main(SkyIn i) : SV_Target
{
    float3 n = normalize(i.direction);
#if MAPS
    float3 sent = Effect(float3(0.0, 0.0, 0.0), i, n);
#if GLOBALS
    sent = saturate(sent + Grain(i));
#else
    sent = sqr3(sent);
#endif
    return float4(sent, 1.0);
#else
    float face = SkyboxFace(i.direction);
    float4 texel = DiffuseMapTexture.Sample(DiffuseMapSampler, i.uv);
    float4 tint = (VCOLOR != 0) ? i.colour : float4(1.0, 1.0, 1.0, 1.0);
    float3 rgb;
    float alpha = 1.0;
    float3 scale = float3(1.0, 1.0, 1.0);
    if (RGBE != 0)
    {
        float a = texel.w * tint.w;
        rgb = (a > 0.0) ? ((texel.xyz * tint.xyz) + 0.00196078442968428134918212890625) * exp2((floor(a * 255.0) * 0.125) - 16.0) : float3(0.0, 0.0, 0.0);
    }
    else
    {
        float4 c = texel * tint;
        rgb = c.xyz * c.xyz;
        alpha = c.w;
        scale = float3(c.w, c.w, c.w);
    }
#if GLOBALS
    rgb = sqrt(saturate(rgb * G[20].y));
    rgb = lerp(rgb, Effect(rgb, i, n), face);
#else
    rgb = lerp(rgb, sqr3(Effect(sqrt(saturate(rgb)), i, n)), face);
#endif
    return float4(rgb * scale, alpha);
#endif
}
