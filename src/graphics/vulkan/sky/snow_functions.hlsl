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
    for (int octave = 0; octave < 4; octave++)
    {
        sum += weight * Noise2(p);
        p = (p * 2.07) + 17.13;
        weight *= 0.5;
    }
    return sum;
}

float Pace(float clock)
{
    return PACE;
}

float SnowSheet(float2 u, float pixel, float clock, float sheet, float cols, float rows, float rate, float size)
{
    float2 q = float2(u.x + (u.y * SLANT), u.y);
    float px = q.x * cols;
    float py = q.y * rows;
    float3 id = float3(floor(px), floor(py), sheet * 91.0);
    float lane = frac(px);
    float along = frac(py);

    float speed = 0.5 + Hash3(id);
    float phase = Hash3(id + 0.37);
    float drive = rate * Pace(clock);
    float total = 0.0;
    for (int turn = 0; turn < 4; turn++)
    {

        float beat = (drive * speed) + phase + (turn * 0.25);
        float age = frac(beat);
        float fade = smoothstep(0.0, 0.5, age) * (1.0 - smoothstep(0.5, 1.0, age));
        float3 showing = id + float3(floor(beat) * 13.7, turn * 3.1, 1.0);

        float width = max(size * (0.7 + (0.6 * Hash3(showing + 6.6))), pixel * 1.1);
        float2 w = width * float2(cols, rows);

        float smear = 1.2 + (0.8 * Hash3(showing + 4.4));

        float side = min(w.x * 2.7, 0.45);
        float top = min(w.y * smear * 1.8, 0.60);
        float bottom = min(w.y * 1.8, 0.30);
        float centre = side + ((1.0 - (2.0 * side)) * Hash3(showing + 2.2));
        float head = top + ((1.0 - top - bottom) * Hash3(showing + 5.1));

        centre += w.x * 0.9 * sin((beat * 2.2) + (Hash3(showing + 1.9) * 6.2831853));
        float across = (lane - centre) / w.x;
        float down = (along - head) / w.y;

        float up = saturate(-down / smear);
        down = down < 0.0 ? down / smear : down;
        float d = (across * across) + (down * down);

        float flake = exp(-d * sqrt(d)) * (1.0 - (0.45 * up));
        float bright = 0.6 + (0.4 * Hash3(showing + 7.7));
        total += step(Hash3(showing + 8.4), DENSITY) * fade * flake * bright;
    }

    return total * 1.5;
}
