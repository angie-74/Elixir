// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from rbxcache (MIT), Copyright (c) 2026 pirxcy. Modified by Elixir.

static const float TAU = 6.2831853;
static const float PI = 3.14159265;

float NoiseLoop(float x, float period)
{
    float i = floor(x);
    float f = frac(x);
    f = f * f * (3.0 - (2.0 * f));
    return lerp(Hash1(fmod(i, period)), Hash1(fmod(i + 1.0, period)), f);
}

float Ease(float clock)
{
    float c = saturate(clock);
    return c * c * (3.0 - (2.0 * c));
}

float Fill(float d, float px)
{
    return saturate(0.5 - (d / px));
}

float SunBearing()
{
    float3 lamp = -SUN_DIRECTION;
    return (dot(lamp.xz, lamp.xz) > 1e-6) ? atan2(lamp.z, lamp.x) : 0.6;
}

float Ridge(float phi, float sun)
{
    float turn = phi - sun;
    turn -= TAU * round(turn / TAU);
    float peaks = 0.0;
    float amp = 0.5;
    float period = 14.0;
    float around = (phi + PI) / TAU;
    for (int k = 0; k < 4; k++)
    {

        peaks += amp * (1.0 - abs((2.0 * NoiseLoop((around * period) + (k * 31.0 * period), period)) - 1.0));
        amp *= 0.5;
        period *= 2.0;
    }
    float valley = 1.0 - (0.75 * exp(-(turn * turn) / 0.08));
    return (0.012 + (0.17 * pow(peaks, 1.6))) * valley;
}
