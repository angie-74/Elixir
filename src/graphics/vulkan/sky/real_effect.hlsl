// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

    float3 sun = SunVector();
    float3 view = normalize(float3(n.x, max(n.y, 0.0), n.z));
    float3 level = normalize(float3(n.x, 0.0001, n.z));
#if SCENE == 0
    float3 horizon = Air(level, sun);
    float3 dome = Air(float3(0.0, 1.0, 0.0), sun);
    float3 sky;
    if (n.y < 0.0)
    {
#if SEA
        sky = Sea(n, sun, horizon, dome);
#else
        sky = Ground(n, horizon);
#endif
    }
    else
    {
        sky = Clouds(Air(view, sun) + SunDisc(n, sun), view, sun, horizon, dome);
    }
    return Shown(sky);
#elif SCENE == 1
    float3 haze = OvercastHaze(DARK);
#if RAIN_ON || SNOW_ON
    float veil = MapAt(float2(((atan2(n.z, n.x) / kTau) * 5.0) + (view.y * SLANT * 1.5) + (SECONDS * 0.0035),
                              0.37 + (SECONDS * 0.0011)), 0.0, 2.0).r;
    float curtain = smoothstep(0.48, 0.80, veil) * (1.0 - smoothstep(0.02, 0.26, view.y));
#if SNOW_ON
    float3 falling = float3(0.90, 0.92, 0.95);
    float heavy = curtain * 0.45;
#else
    float3 falling = haze * float3(0.70, 0.73, 0.80);
    float heavy = curtain * 0.55;
#endif
#else
    float3 falling = haze;
    float heavy = 0.0;
#endif
    float3 sky;
    if (n.y < 0.0)
    {
        sky = Ground(n, lerp(haze, falling, heavy * exp(n.y * 9.0)));
    }
    else
    {
        sky = lerp(Overcast(view, sun, DARK), falling, heavy);
    }
#if LIGHTNING
    sky += Lightning(view, sky) * step(0.0, n.y);
#endif
#if !ENV
#if RAIN_ON
    if (OVER_ALL < 0.5)
    {
        float rain = Rainfall(i);
        float mist = saturate(rain) * 0.25;
        sky = lerp(sky, float3(0.62, 0.66, 0.72) * lerp(1.0, 0.55, DARK), mist);
        sky += float3(0.78, 0.84, 0.92) * rain * lerp(0.19, 0.13, DARK);
    }
#endif
#if SNOW_ON
    if (OVER_ALL < 0.5)
    {
        float snow = Snowfall(i);
        sky = lerp(sky, float3(0.97, 0.98, 1.00), saturate(snow));
    }
#endif
#endif
    return Sent(saturate(sky));
#elif SCENE == 3
    float toward;
    float turn = atan2(n.z, n.x) / kTau;
    float rise = asin(clamp(n.y, -1.0, 1.0));
    float2 gx = ddx(float2(turn, rise));
    float2 gy = ddy(float2(turn, rise));
    gx.x -= round(gx.x);
    gy.x -= round(gy.x);
    float aside;
    float3 horizon = Dusk(level, sun, aside);
    float3 sky;
    if (n.y < 0.0)
    {
        sky = lerp(horizon, float3(0.050, 0.045, 0.085), smoothstep(0.0, 0.022, -n.y));
    }
    else
    {
        sky = Dusk(view, sun, toward);
        sky += StarField(view, 1.0, 0.0) * (smoothstep(0.30, 0.85, view.y) * 0.8);
        sky += EveningStar(view, sun);
        sky += DuskSun(n, sun, turn, rise, gx, gy);
        sky = DuskClouds(sky, view, sun, horizon, turn, rise, toward, gx, gy);
    }
    return Shown(sky);
#else
    float3 sky = NightSky(view);
#if VEIL_ON
    sky = NightVeil(sky, view, sun, float3(0.85, 0.22, 0.09));
#endif
#if MOON
    float disc;
    float3 moon = Moon(n, sun, disc);
    sky = (sky * (1.0 - disc)) + moon;
#endif
#if LANTERNS
    sky += float3(1.00, 0.46, 0.16) * (exp(-max(n.y, 0.0) * 9.0) * 0.018);
#if !ENV
    sky += Lanterns(view);
#endif
#endif
#if METEORS
#if !ENV
    sky += Meteor(view);
#endif
#endif
#if AURORA
    sky += Aurora(view);
#endif
    if (n.y < 0.0)
    {
        sky = Ground(n, float3(0.016, 0.022, 0.040));
    }
    return Shown(sky);
#endif
