// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

[[vk::push_constant]] cbuffer SkyClock { float4 SKY; };

#define TIME (SKY.x)
#define PACE (SKY.y)

float2 Screen(SkyIn i)
{
    return ((i.clip.xy / i.clip.z) * 0.5) + 0.5;
}

float PixelSize(SkyIn i)
{
    return max(abs(ddy(Screen(i).y)), 0.000001);
}

float Aspect(SkyIn i)
{
    return PixelSize(i) / max(abs(ddx(Screen(i).x)), 0.000001);
}

uint SkyBits(float x)
{
    uint bits = asuint(x);
    return ((bits << 1) == 0u) ? 0u : bits;
}

uint SkyMix(uint x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float SkyUnit(uint x)
{
    return float(x >> 8) * (1.0 / 16777216.0);
}

float Hash1(float x)
{
    return SkyUnit(SkyMix(SkyBits(x)));
}

float Hash2(float2 p)
{
    return SkyUnit(SkyMix(SkyBits(p.x) ^ SkyMix(SkyBits(p.y) + 0x9e3779b9u)));
}

float Hash3(float3 p)
{
    return SkyUnit(SkyMix(SkyBits(p.x) ^ SkyMix(SkyBits(p.y) + 0x9e3779b9u + SkyMix(SkyBits(p.z) + 0x85ebca6bu))));
}
