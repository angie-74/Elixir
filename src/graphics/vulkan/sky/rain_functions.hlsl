// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from rbxcache (MIT), Copyright (c) 2026 pirxcy. Modified by Elixir.

float Noise2(float2 p)
{
    float2 cell = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(Hash2(cell), Hash2(cell + float2(1.0, 0.0)), f.x),
                lerp(Hash2(cell + float2(0.0, 1.0)), Hash2(cell + float2(1.0, 1.0)), f.x), f.y);
}

float Cloud(float2 p)
{
    float sum = 0.0;
    float weight = 0.5;
    for (int octave = 0; octave < 5; octave++)
    {
        sum += weight * Noise2(p);
        p = (p * 2.03) + 19.19;
        weight *= 0.5;
    }
    return sum;
}

float Pulse(float value, float centre, float width)
{
    float closeness = saturate(1.0 - (abs(value - centre) / width));
    return closeness * closeness;
}

float Pace(float clock)
{
    return PACE;
}

float RainSheet(float2 u, float clock, float sheet, float cols, float rows, float slant, float rate, float streak, float thin, float chance)
{
    float2 q = float2(u.x + (u.y * slant), u.y);
    float px = q.x * cols;
    float column = floor(px);
    float lane = frac(px);
    float py = q.y * rows;
    float3 id = float3(column, floor(py), sheet * 91.0);
    float along = frac(py);

    float pixel = max(abs(ddx(px)), 0.00001);

    float speed = 0.5 + (1.0 * Hash3(id));
    float phase = Hash3(id + 0.37);
    float drive = rate * Pace(clock);

    float edge = 0.25 + (0.25 * SOFT);
    float total = 0.0;
    for (int turn = 0; turn < 4; turn++)
    {

        float beat = (drive * speed) + phase + (turn * 0.25);
        float age = frac(beat);
        float fade = smoothstep(0.0, edge, age) * (1.0 - smoothstep(1.0 - edge, 1.0, age));
        float3 showing = id + float3(floor(beat) * 13.7, turn * 3.1, 1.0);

        float span = streak * (1.0 + (0.6 * SOFT)) * (0.55 + (0.45 * Hash3(showing + 6.6)));
        float centre = 0.15 + (0.70 * Hash3(showing + 2.2));
        float head = 0.03 + (Hash3(showing + 5.1) * (0.94 - span));
        float v = (along - head) / span;
        float gap = (lane - centre) / (pixel * thin);

        float body = smoothstep(0.0, 0.35, v) * (1.0 - smoothstep(0.85, 1.0, v)) * (0.45 + (0.55 * saturate(v)));
        float across = exp(-gap * gap);

        float smear = smoothstep(0.0, 0.60, v) * (1.0 - smoothstep(0.55, 1.0, v)) * (0.70 + (0.30 * saturate(v)));
        float spread = (0.75 * exp(-gap * gap * 0.60)) + (0.25 * exp(-gap * gap * 0.10));
        float bright = 0.6 + (0.4 * Hash3(showing + 7.7));
        total += step(Hash3(showing + 8.4), chance) * fade * lerp(body * across, smear * spread * 0.7, SOFT) * bright;
    }

    return total * 0.45 * (0.75 / (1.0 - edge));
}

float Downpour(float2 screen, float aspect, float clock)
{
    float2 u = float2(screen.x * aspect, screen.y);
    float rain = 0.0;
    rain += RainSheet(u, clock, 0.0, 18.0, 5.0, SLANT, SPEED * 3.2, 0.34, 1.4, 0.50) * 1.20;
    rain += RainSheet(u, clock, 1.0, 28.0, 7.0, SLANT, SPEED * 4.8, 0.30, 1.1, 0.45) * 0.90;
    rain += RainSheet(u, clock, 2.0, 40.0, 9.0, SLANT, SPEED * 7.2, 0.26, 0.9, 0.40) * 0.65;

    rain *= smoothstep(0.0, 0.05, screen.y) * (1.0 - smoothstep(0.92, 1.0, screen.y));
    return 1.0 - exp(-rain * RAIN);
}
