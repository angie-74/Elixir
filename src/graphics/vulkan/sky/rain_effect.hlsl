// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from rbxcache (MIT), Copyright (c) 2026 pirxcy. Modified by Elixir.

    float clock = TIME;

    float2 deck = (n.xz / (abs(n.y) + 0.30)) * 1.2;
    float cloud = saturate((Cloud(deck) * 0.7) + (Cloud((deck * 2.3) + 40.0) * 0.3));
    float3 sky = lerp(float3(0.14, 0.16, 0.19), float3(0.34, 0.37, 0.42), smoothstep(0.25, 0.80, cloud));
    float haze = pow(1.0 - saturate(abs(n.y)), 4.0);
    sky = lerp(sky, float3(0.40, 0.43, 0.47), haze * 0.60);
    sky *= DARK;

#if !ENV

    float2 screen = Screen(i);
    float rain = Downpour(screen, Aspect(i), clock);

    sky += rain * float3(0.50, 0.55, 0.62) * (0.66 - (0.30 * haze));

    sky = lerp(sky, float3(0.40, 0.43, 0.47), haze * 0.08 * MIST);
#endif
    return sky;
