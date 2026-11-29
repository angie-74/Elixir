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
        sky = Sea(n, sun, Clouds(horizon, level, sun, horizon, dome), dome);
#else
        sky = Ground(n, Clouds(horizon, level, sun, horizon, dome));
#endif
    }
    else
    {
        sky = Clouds(Air(view, sun) + SunDisc(n, sun), view, sun, horizon, dome);
    }
    return Shown(sky);
#elif SCENE == 1
    float3 sky = Overcast(view, sun, DARK);
    if (n.y < 0.0)
    {
        sky = Ground(n, Overcast(level, sun, DARK));
    }
#if LIGHTNING
    sky += Lightning(view, sky) * step(0.0, n.y);
#endif
#if !ENV
#if RAIN_ON
    float rain = Rainfall(i);
    float mist = saturate(rain) * 0.22;
    sky = lerp(sky, float3(0.62, 0.66, 0.72) * lerp(1.0, 0.55, DARK), mist);
    sky += float3(0.78, 0.84, 0.92) * rain * lerp(0.30, 0.20, DARK);
#endif
#if SNOW_ON
    float snow = Snowfall(i);
    sky = lerp(sky, float3(0.97, 0.98, 1.00), saturate(snow));
#endif
#endif
    return Sent(saturate(sky));
#else
    float3 sky = NightSky(view);
#if MOON
    float disc;
    float3 moon = Moon(n, sun, disc);
    sky = (sky * (1.0 - disc)) + moon;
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
