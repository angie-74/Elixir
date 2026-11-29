// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from rbxcache (MIT), Copyright (c) 2026 pirxcy. Modified by Elixir.

#if ENV
    float clock = 0.5;
#else
    float clock = saturate(TIME);
#endif

    float breeze = Glide(clock);
    float sway = sin(TAU * breeze);

    float u = atan2(n.z, n.x) / TAU;
    float e = asin(clamp(n.y, -1.0, 1.0));

    float footprint = max(length(fwidth(n)), 0.0002);

    float up = saturate(n.y);
    float3 sky = lerp(float3(0.97, 0.86, 0.90), float3(0.80, 0.87, 0.97), smoothstep(0.0, 0.35, up));
    sky = lerp(sky, float3(0.88, 0.92, 0.98), smoothstep(0.30, 1.0, up));

    float2 deck = (n.xz / (abs(n.y) + 0.30)) * 0.9;
    float puff = smoothstep(0.52, 0.75, Cloud(deck + float2(0.02 * sway, 0.0)));
    sky = lerp(sky, float3(1.0, 0.97, 0.98), puff * 0.75 * smoothstep(0.02, 0.15, up));
    float3 haze = float3(0.96, 0.86, 0.90);

    float ridge = 0.018 + (0.030 * Noise2(float2(u * 14.0, 3.7))) + (0.012 * Noise2(float2(u * 41.0, 9.1)));
    float hills = 1.0 - smoothstep(ridge - 0.002, ridge + 0.002, e);
    sky = lerp(sky, lerp(float3(0.70, 0.70, 0.84), haze, 0.35), hills);

    float below = saturate(-n.y * 6.0);
    float2 lawn = (n.xz / (abs(n.y) + 0.05)) * 3.0;
    float fallen = smoothstep(0.50, 0.85, Cloud(lawn * 3.0));
    float3 ground = lerp(float3(0.42, 0.56, 0.35), float3(0.93, 0.76, 0.83), fallen * 0.7);
    sky = lerp(sky, lerp(haze, ground, smoothstep(0.0, 0.45, -n.y) * 0.85), below);

    [branch]
    if (e > -0.11 && e < 0.36 * TREES)
    {
        float4 distant = Grove(u, e, 26.0, -0.012, 0.050 * TREES, 1.0, sway, footprint);
        sky = lerp(sky, lerp(distant.rgb, haze, 0.45), distant.a);
        float4 close = Grove(u + 0.013, e, 13.0, -0.035, 0.105 * TREES, 2.0, sway, footprint);
        sky = lerp(sky, lerp(close.rgb, haze, 0.12), close.a);
    }

    float2 c = n.xz / max(n.y, 0.02);
    float px = max(length(fwidth(c)), 0.0001);
    [branch]
    if (n.y > 0.15)
    {
        float2 tree = Canopy(c);
        float canopy = smoothstep(0.20, 0.45, n.y);

        float gust = (Noise2((c * 1.1) + 5.0) * TAU * 1.5) + dot(c, float2(1.2, 0.7));
        float2 b = c + (0.011 * float2(sin((TAU * breeze * 1.4) + gust), 0.6 * sin((TAU * breeze * 1.1) + (gust * 1.7) + 1.3)));

        float lump = Cloud((b * 2.2) + 3.1);
        float density = (1.0 - smoothstep(0.12, 0.85, tree.y + ((lump - 0.5) * 0.60))) * canopy;

        float mass = smoothstep(0.20, 0.50, density * (0.60 + (0.9 * Cloud((b * 4.0) + 7.7))));
        float3 behind = lerp(float3(0.80, 0.42, 0.58), float3(0.98, 0.74, 0.85), Cloud((b * 7.0) + 1.3));
        sky = lerp(sky, behind, mass * 0.92);

        float bark = (1.0 - smoothstep(-px, px, tree.x)) * smoothstep(0.18, 0.42, n.y);
        sky = lerp(sky, float3(0.11, 0.07, 0.09), bark);

        density *= lerp(0.25, 1.0, smoothstep(-0.02, 0.05, tree.x));
        float4 big = Flowers(b, 14.0, 0.0, px, density);
        sky = lerp(sky, big.rgb, big.a);
        float4 small = Flowers(b + 0.37, 22.0, 1.0, px, density * 0.9);
        sky = lerp(sky, small.rgb, small.a);
    }

    float trunk_high = Trunk(c) / (footprint * sqrt(1.0 + dot(c, c)));
    float trunk_low = TrunkLow(u) / footprint;
    float trunk = lerp(trunk_low, trunk_high, smoothstep(0.03, 0.08, n.y));
    sky = lerp(sky, float3(0.11, 0.07, 0.09), (1.0 - smoothstep(-1.0, 1.0, trunk)) * step(-0.95, n.y));

    float grey = dot(sky, float3(0.30, 0.59, 0.11));
    sky = saturate(lerp(float3(grey, grey, grey), sky, 1.45)) * LEVEL;

#if !ENV

    float phi = u * TAU;
    float3 petal_light = float3(1.00, 0.96, 0.97) * min(LEVEL * 1.45, 1.0);
    float3 petal_deep = float3(0.98, 0.80, 0.87) * min(LEVEL * 1.45, 1.0);
    float2 p1 = PetalSky(phi, e, footprint, clock, 0.0, 0.20, 0.07 * GLIDE, SPEED * 0.9, 0.0135);
    float2 p2 = PetalSky(phi, e, footprint, clock, 1.0, 0.12, 0.05 * GLIDE, SPEED * 1.1, 0.0088);
    float2 p3 = PetalSky(phi, e, footprint, clock, 2.0, 0.076, 0.033 * GLIDE, SPEED * 1.3, 0.0056);
    sky = lerp(sky, lerp(petal_deep, petal_light, p3.x), p3.y * 0.75);
    sky = lerp(sky, lerp(petal_deep, petal_light, p2.x), p2.y * 0.88);
    sky = lerp(sky, lerp(petal_deep, petal_light, p1.x), p1.y);
#endif
    return sky;
