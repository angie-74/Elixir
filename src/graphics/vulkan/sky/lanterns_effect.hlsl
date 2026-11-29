// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from rbxcache (MIT), Copyright (c) 2026 pirxcy. Modified by Elixir.

#if ENV
    float clock = 0.5;
#else
    float clock = saturate(TIME);
#endif
    float phi = atan2(n.z, n.x);
    float e = asin(clamp(n.y, -1.0, 1.0));

    float pixel = max(length(fwidth(n)), 0.0002);

    float below = step(e, 0.0);
    float ripple = below * 0.0015 * sin((phi * 60.0) + (Noise2(float2(phi * 12.0, e * 30.0)) * 4.0) + (Ease(clock) * TAU * 1.5)) * saturate(-e * 12.0);
    float3 seen = (below > 0.5) ? float3(n.x, -n.y, n.z) : n;
    float3 colour = Scene(phi + ripple, abs(e) + (ripple * 0.5), pixel * (1.0 + below), clock, seen);
    if (below > 0.5)
    {
        float shine = 0.22 + (0.48 * exp(e / 0.08));
        colour = lerp(float3(0.010, 0.012, 0.025), colour, shine);
    }
    return colour * LEVEL;
