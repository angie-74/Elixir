// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#define SECONDS (SKY.z)
#define OVER_ALL (SKY.w)

static const float kPi = 3.14159265;
static const float kTau = 6.2831853;
static const float3 kRayleighDepth = float3(0.0487, 0.1134, 0.2780);
static const float kMieDepth = 0.0105;
static const float3 kBlue = float3(0.34, 0.62, 1.36);
static const float3 kPale = float3(0.80, 0.93, 1.16);
static const float2 kWind = float2(0.86, 0.51);

float4 Map(float2 uv, float layer)
{
    return SkyMapTexture.Sample(SkyMapSampler, float3(uv, layer));
}

float4 MapAt(float2 uv, float layer, float level)
{
    return SkyMapTexture.SampleLevel(SkyMapSampler, float3(uv, layer), level);
}

float MapLevel(float2 gx, float2 gy, float2 scale, float least)
{
    float2 a = gx * scale;
    float2 b = gy * scale;
    return max(least, 9.5 + (0.5 * log2(max(max(dot(a, a), dot(b, b)), 0.000000000001))));
}

float Remap(float value, float low, float high)
{
    return saturate((value - low) / (high - low));
}

float2 Turn(float2 p, float2 by)
{
    return float2((p.x * by.x) - (p.y * by.y), (p.x * by.y) + (p.y * by.x));
}

float AirMass(float height)
{
    float c = max(height, 0.0);
    return 1.0 / (c + (0.025 * exp(-11.0 * c)));
}

float3 SunVector()
{
    float3 lamp = normalize(-SUN_DIRECTION);
#if SUN_LOW
    float2 flat = normalize(lamp.xz + float2(0.0001, 0.0));
    float low = radians(SUN_HEIGHT);
    return float3(flat.x * cos(low), sin(low), flat.y * cos(low));
#else
    return normalize(float3(lamp.x, max(lamp.y, 0.02), lamp.z));
#endif
}

float3 SunLight(float3 sun, float share)
{
    return exp(-(kRayleighDepth + (kMieDepth * HAZE * 1.1)) * AirMass(sun.y) * share);
}

float Forward(float cosine, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * kPi * pow(max(1.0 + g2 - (2.0 * g * cosine), 0.0001), 1.5));
}

float3 Air(float3 n, float3 sun)
{
    float height = max(n.y, 0.0);
    float mass = AirMass(height);
    float3 depth = kRayleighDepth + (kMieDepth * HAZE);
    float cosine = dot(n, sun);
    float low = pow(1.0 - height, 5.0);
    float3 reach = SunLight(sun, lerp(0.22, 0.92, pow(1.0 - height, 2.2)));
    float3 rayleigh = kRayleighDepth * lerp(kBlue, kPale, low) * (0.0597 * (1.0 + (cosine * cosine)));
    float mie = kMieDepth * HAZE * ((0.75 * Forward(cosine, 0.78)) + (0.25 * Forward(cosine, 0.30)));
    float3 amount = 1.0 - exp(-depth * mass);
    float3 air = reach * ((rayleigh + mie) / depth) * amount * SUN_POWER;
    float2 across = normalize(n.xz + float2(0.00001, 0.0));
    float2 sunward = normalize(sun.xz + float2(0.00001, 0.0));
    float away = smoothstep(-0.2, 0.9, -dot(across, sunward)) * (1.0 - smoothstep(0.05, 0.30, sun.y));
    float grey = dot(air, float3(0.40, 0.45, 0.15));
    air = lerp(air, grey * float3(0.66, 0.78, 1.12), away * smoothstep(0.02, 0.20, height) * exp(-height * 3.5) * 0.65);
    air = lerp(air, grey * float3(1.12, 0.74, 0.88), away * exp(-height * 7.0) * 0.75);
    float green = max(air.g - max(air.r, air.b), 0.0);
    return air + (float3(0.25, -0.70, 0.40) * green);
}

float3 SunDisc(float3 n, float3 sun)
{
    float angle = acos(clamp(dot(n, sun), -1.0, 1.0)) / SUN_SIZE;
    float3 colour = SunLight(sun, 1.0);
    float disc = 1.0 - smoothstep(0.0048, 0.0062, angle);
    float halo = (exp(-angle * 55.0) * 1.3) + (exp(-angle * 11.0) * 0.16);
    return colour * ((disc * 40.0) + halo) * smoothstep(-0.012, 0.004, n.y);
}

float3 Sent(float3 shown)
{
    float3 y = clamp(shown, 0.0, 0.990);
    float3 a = 1.0 - y;
    float3 b = 1.29738 - (1.23941 * y);
    float3 c = 0.39093 * y;
    float3 x = (2.0 * c) / (b + sqrt((b * b) + (4.0 * a * c)));
    return sqrt(x * 0.25);
}

float Grain(SkyIn i)
{
    return (MapAt(i.position.xy * (1.0 / 1024.0), 1.0, 0.0).b - 0.5) * (1.0 / 255.0);
}

float3 Shown(float3 light)
{
    float3 each = 1.0 - exp(-light * EXPOSURE);
    float bright = dot(light, float3(0.2126, 0.7152, 0.0722));
    float3 kept = light * ((1.0 - exp(-bright * EXPOSURE)) / max(bright, 0.00001));
    return Sent(sqrt(saturate(lerp(each, kept, KEEP))));
}

float2 Deck(float3 n, float lift)
{
    return n.xz / (max(n.y, 0.0) + lift);
}

float CloudBroad(float2 p)
{
    float2 drift = kWind * SECONDS * DRIFT;
    return Map(Turn(p + (drift * 0.036), float2(0.8, 0.6)) * 0.024, 0.0).r;
}

float CloudColumn(float2 p, float broad, float carve)
{
    float2 drift = kWind * SECONDS * DRIFT;
    float4 shape = Map((p * 0.078) + (drift * 0.0034), 0.0);
    float mixed = (shape.r * 0.78) + (broad * 0.38) - 0.08;
    return Remap(Remap(mixed, 1.0 - COVER, 1.34 - COVER), ((1.0 - shape.g) * 0.42) + carve, 1.0);
}

float3 CloudsLit(float3 sky, float3 n, float3 sun, float3 horizon, float3 sunlight, float3 ambient, int steps)
{
    float height = max(n.y, 0.0);
    float2 p = Deck(n, 0.055);
    float2 drift = kWind * SECONDS * DRIFT;
    float thick = min(THICK, 1.2 * (height + 0.055));
    float low = CloudBroad(p);
    float high = CloudBroad(p * (1.0 + thick));
    float4 fine = Map((p * 0.27) + (drift * 0.0090), 0.0);
    float4 finer = Map((Turn(p, float2(0.6, 0.8)) * 0.89) + (drift * 0.021), 0.0);
    float carve = ((1.0 - fine.g) * 0.27) + ((1.0 - finer.b) * 0.16);
    float shade = SHADE * 4.4;
    float2 toward = normalize(sun.xz + float2(0.0001, 0.0));
    float climb = sun.y / (max(length(sun.xz), 0.05) * THICK);
    float2 middle = p * (1.0 + (0.5 * thick));
    float between = (low + high) * 0.5;
    float first = CloudColumn(middle + (toward * 0.30), between, carve);
    float second = CloudColumn(middle + (toward * 0.90), between, carve);
    float lining = Forward(dot(n, sun), 0.70) * 0.55;
    float lowness = 1.0 - smoothstep(0.05, 0.30, sun.y);
    float bulk = lerp(0.80, 0.92, lowness);
    float path = (7.2 / float(steps)) * min(1.0 / (height + 0.15), 4.0);
    float through = 1.0;
    float3 light = float3(0.0, 0.0, 0.0);
    for (int k = 0; k < steps; k++)
    {
        float h = (float(k) + 0.5) / float(steps);
        float top = CloudColumn(p * (1.0 + (thick * h)), lerp(low, high, h), carve);
        float inside = saturate((top - h) * 5.0);
        float a = 1.0 - exp(-inside * path);
        float grazing = (max(first - top, 0.0) * 1.1) + (max(second - top, 0.0) * 0.7) + (h * 0.5);
        float falling = (max(top - h, 0.0) * (0.06 + (1.05 * sun.y))) + (max(first - h - (0.30 * climb), 0.0) * 0.85) +
                        (max(second - h - (0.90 * climb), 0.0) * 0.65);
        float depth = lerp(falling, grazing, lowness);
        float lit = (bulk * exp(-depth * shade)) + ((1.0 - bulk) * exp(-depth * shade * 0.12));
        float3 colour = (sunlight * (lit + (lining * (1.0 - inside)))) + (ambient * lerp(0.60, 1.0, h));
        light += colour * (a * through);
        through *= 1.0 - a;
    }
    float far = exp(-0.105 / (height + 0.012));
    float alpha = (1.0 - through) * far;
    float3 body = light / max(1.0 - through, 0.0001);
    float3 result = lerp(sky, lerp(horizon, body, far), (1.0 - through) * smoothstep(0.0, 0.035, height));
#if WISPS_ON
    float2 q = Deck(n, 0.18);
    float streak = Map((Turn(q, float2(0.94, 0.34)) * 0.058) + (drift * 0.0007), 0.0).a;
    float patch = Map((q * 0.013) - (drift * 0.0004), 0.0).r;
    float wisp = Remap(streak, 0.50, 0.98) * Remap(patch, 0.42, 0.78) * WISPS * exp(-0.09 / (height + 0.012));
    result = lerp(result, (sunlight * 0.62) + (ambient * 0.6), wisp * (1.0 - (0.8 * alpha)) * 0.46);
#endif
    return result;
}

float3 CloudsIn(float3 sky, float3 n, float3 sun, float3 horizon, float3 dome, int steps)
{
    float3 sunlight = SunLight(sun, 1.0) * CLOUD_LIGHT;
    float3 ambient = ((horizon * 0.11) + (dome * 0.62) + (kBlue * 0.020)) * GLOOM;
    return CloudsLit(sky, n, sun, horizon, sunlight, ambient, steps);
}

float3 Clouds(float3 sky, float3 n, float3 sun, float3 horizon, float3 dome)
{
    return CloudsIn(sky, n, sun, horizon, dome, 8);
}

float3 OvercastTone(float dark)
{
    return lerp(float3(0.93, 0.96, 1.00), float3(0.72, 0.82, 0.98), dark);
}

float3 OvercastHaze(float dark)
{
    return OvercastTone(dark) * lerp(0.80, 0.30, dark);
}

float3 Overcast(float3 n, float3 sun, float dark)
{
    float height = max(n.y, 0.0);
    float2 p = Deck(n, 0.07);
    float2 drift = kWind * SECONDS * DRIFT;
    float thick = min(0.50, 1.2 * (height + 0.055));
    float broad = Map(Turn(p + (drift * 0.070), float2(0.8, 0.6)) * 0.013, 0.0).r;
    float4 fine = Map((p * 0.17) + (drift * 0.0100), 0.0);
    float bright = lerp(0.90, 0.40, dark);
    float deep = lerp(0.50, 0.050, dark);
    float base = (broad * 0.44) + ((fine.g - 0.5) * 0.12) + ((fine.b - 0.5) * 0.06);
    float through = 1.0;
    float grey = 0.0;
    for (int k = 0; k < 6; k++)
    {
        float h = (float(k) + 0.5) / 6.0;
        float4 shape = Map((p * (1.0 + (thick * h)) * 0.045) + (drift * 0.0040), 0.0);
        float hang = (shape.r * 0.60) + ((shape.g - 0.5) * 0.24) + base;
        float a = saturate((hang - (0.94 - (0.72 * h))) * 6.0);
        grey += lerp(deep, bright, h * h * (3.0 - (2.0 * h))) * (a * through);
        through *= 1.0 - a;
    }
    grey += bright * through;
    float thin = saturate((grey - deep) / (bright - deep));
    float glow = exp(-(1.0 - dot(n, sun)) * 2.4) * 0.16 * (1.0 - dark);
    float3 tone = OvercastTone(dark);
    float3 cloud = (tone * grey) + (float3(1.0, 0.96, 0.88) * glow * thin);
    float far = exp(-0.085 / (height + 0.012));
    return lerp(OvercastHaze(dark), cloud, far);
}

float3 Ground(float3 n, float3 horizon)
{
    float below = smoothstep(0.0, 0.85, -n.y);
    return lerp(horizon, horizon * float3(0.50, 0.53, 0.60), below);
}

float3 Sea(float3 n, float3 sun, float3 horizon, float3 dome)
{
    float depth = saturate(-n.y);
    float2 p = n.xz / (depth + 0.02);
    float2 slide = kWind * SECONDS * 0.035;
    float2 wave = (Map((p * 0.013) + slide, 0.0).gb - 0.5) + ((Map((Turn(p, float2(0.6, 0.8)) * 0.037) - (slide * 1.6), 0.0).gb - 0.5) * 0.6);
    float3 up = normalize(float3(n.x + (wave.x * 0.14), depth + 0.012 + (abs(wave.y) * 0.11), n.z + (wave.x * 0.08)));
    float3 sky = CloudsIn(Air(up, sun), up, sun, horizon, dome, 4);
    float mirror = 0.20 + (0.80 * pow(1.0 - depth, 4.0));
    float3 water = lerp(dome * float3(0.10, 0.16, 0.22), sky, mirror);
    float3 tilted = normalize(float3(n.x + (wave.x * 0.05), depth + (wave.y * 0.16) + 0.02, n.z + (wave.x * 0.03)));
    float glint = pow(saturate(dot(tilted, sun)), 900.0) + (pow(saturate(dot(tilted, sun)), 90.0) * 0.06);
    water += SunLight(sun, 1.0) * glint * 9.0;
    return lerp(horizon, water, smoothstep(0.0, 0.028, depth));
}

float RainSheet(float2 screen, float aspect, float across, float fall, float lean, float shift)
{
    float2 uv = float2((screen.x * aspect * across) + (screen.y * lean * across) + shift,
                       (screen.y * across * 1.05) - (SECONDS * fall));
    return Map(uv, 1.0).r;
}

float Rainfall(SkyIn i)
{
    float2 screen = Screen(i);
    float aspect = Aspect(i);
    float gust = Map((screen * float2(0.21 * aspect, 0.17)) + float2(SECONDS * 0.031, SECONDS * 0.012), 0.0).r;
    float rain = RainSheet(screen, aspect, 0.85, 2.2, SLANT, 0.11) * 0.95;
    rain += RainSheet(screen, aspect, 1.45, 2.9, SLANT * 0.9, 0.47) * 0.70;
    rain += RainSheet(screen, aspect, 2.60, 3.9, SLANT * 0.8, 0.83) * 0.52;
    return rain * (0.45 + (1.0 * gust)) * RAIN;
}

float SnowSheet(float2 screen, float aspect, float across, float fall, float sway, float shift)
{
    float wave = sin((SECONDS * 0.63) + (shift * 9.0) + (screen.y * 3.1)) * sway;
    float2 uv = float2((screen.x * aspect * across) + wave + shift, (screen.y * across) - (SECONDS * fall));
    return Map(uv, 1.0).g;
}

float Snowfall(SkyIn i)
{
    float2 screen = Screen(i);
    float aspect = Aspect(i);
    float snow = SnowSheet(screen, aspect, 0.42, 0.105, 0.030, 0.13) * 0.95;
    snow += SnowSheet(screen, aspect, 0.74, 0.135, 0.024, 0.41) * 0.80;
    snow += SnowSheet(screen, aspect, 1.30, 0.170, 0.018, 0.67) * 0.62;
    snow += SnowSheet(screen, aspect, 2.20, 0.215, 0.012, 0.89) * 0.45;
    return snow * SNOW;
}

float Strike(out float3 where, out float slot)
{
    float beat = SECONDS / 4.3;
    slot = floor(beat);
    float age = (beat - slot) * 4.3;
    float since = age - (Hash1(slot + 9.1) * 2.6);
    float bearing = Hash1(slot + 5.3) * kTau;
    where = normalize(float3(cos(bearing), 0.30 + (0.35 * Hash1(slot + 1.9)), sin(bearing)));
    float first = exp(-since * 26.0);
    float second = exp(-max(since - 0.18, 0.0) * 9.0) * step(0.18, since) * 0.55;
    return step(0.38, Hash1(slot + 3.7)) * step(0.0, since) * (first + second);
}

float3 Lightning(float3 n, float3 base)
{
    float3 where;
    float slot;
    float flash = Strike(where, slot);
    float3 result = float3(0.0, 0.0, 0.0);
    if (flash > 0.004)
    {
        float near = exp(-(1.0 - dot(n, where)) * 5.5);
        float inside = saturate((dot(base, float3(0.33, 0.33, 0.33)) * 6.0) + 0.25);
        result = float3(0.72, 0.80, 1.00) * flash * ((0.08 + (1.0 * near)) * inside);
        float rise = asin(clamp(n.y, -1.0, 1.0));
        float top = asin(where.y);
        float wander = ((MapAt(float2(rise * 0.83, slot * 0.137), 0.0, 0.0).r - 0.5) * 0.42) +
                       ((MapAt(float2(rise * 3.7, slot * 0.311), 0.0, 0.0).g - 0.5) * 0.10);
        float off = atan2(n.z, n.x) - atan2(where.z, where.x) - (wander * saturate((top - rise) * 3.0));
        off -= kTau * round(off / kTau);
        float away = abs(off) * cos(rise);
        float span = step(0.0, rise) * step(rise, top);
        float bolt = ((1.0 - smoothstep(0.0012, 0.0042, away)) * 1.6) + ((1.0 - smoothstep(0.0, 0.035, away)) * 0.22);
        result += float3(0.86, 0.90, 1.00) * bolt * span * min(flash * 1.6, 1.0);
    }
    return result;
}

float3 StarField(float3 n, float scale, float shift)
{
    float3 a = abs(n);
    float2 uv;
    float face;
    if (a.y >= a.x && a.y >= a.z)
    {
        uv = n.xz / a.y;
        face = n.y > 0.0 ? 0.0 : 1.0;
    }
    else if (a.x >= a.z)
    {
        uv = n.zy / a.x;
        face = n.x > 0.0 ? 2.0 : 3.0;
    }
    else
    {
        uv = n.xy / a.z;
        face = n.z > 0.0 ? 4.0 : 5.0;
    }
    float4 star = Map((uv * 0.5 * scale) + (face * 0.173) + shift, 2.0);
    float twinkle = 0.78 + (0.22 * sin((SECONDS * (2.2 + (5.0 * star.a))) + (star.a * 41.0)));
    return star.rgb * star.rgb * twinkle;
}

float3 MilkyWay(float3 n, out float band)
{
    float3 pole = normalize(float3(0.78, 0.33, 0.53));
    float off = dot(n, pole);
    float3 east = normalize(cross(pole, float3(0.0, 1.0, 0.0)));
    float along = atan2(dot(n, cross(pole, east)), dot(n, east)) / kTau;
    float2 uv = float2(along * 4.0, off * 1.5);
    float broad = MapAt(uv + float2(0.0, 0.25), 0.0, 4.0).r;
    band = exp(-off * off * 13.0) * (0.50 + (1.0 * broad));
    float core = exp(-off * off * 65.0) * (0.35 + (1.3 * broad));
    float glow = (band * 0.30) + (core * 0.55);
    float3 colour = lerp(float3(0.56, 0.64, 0.98), float3(1.00, 0.90, 0.76), saturate(core) * 0.5);
    return colour * glow * MILKY;
}

float3 Moon(float3 n, float3 at, out float disc)
{
    float angle = acos(clamp(dot(n, at), -1.0, 1.0));
    float radius = 0.021 * MOON_SIZE;
    disc = 1.0 - smoothstep(radius * 0.94, radius, angle);
    float3 surface = float3(0.0, 0.0, 0.0);
    if (angle < radius)
    {
        float3 right = normalize(cross(at, float3(0.0, 1.0, 0.0)));
        float2 d = float2(dot(n, right), dot(n, cross(right, at))) / radius;
        float maria = MapAt((d * 0.085) + 0.31, 0.0, 0.0).r;
        float rough = MapAt((d * 0.31) + 0.57, 0.0, 0.0).g;
        float shade = (0.62 + (0.38 * smoothstep(0.30, 0.70, maria))) * (0.88 + (0.12 * rough));
        float limb = pow(saturate(1.0 - dot(d, d)), 0.22);
#if MOON == 2
        float edge = saturate((dot(d, float2(-0.62, -0.78)) * 0.5) + 0.5);
        float3 copper = lerp(float3(0.40, 0.040, 0.016), float3(1.00, 0.44, 0.15), pow(edge, 2.4));
        surface = copper * (shade * shade) * (0.50 + (0.50 * limb)) * disc * 0.46;
#else
        surface = float3(0.96, 0.94, 0.88) * (shade * shade) * (0.55 + (0.45 * limb)) * disc * 0.62;
#endif
    }
#if MOON == 2
    float glow = (exp(-angle * 20.0) * 0.060) + (exp(-angle * 5.0) * 0.014);
    return surface + (float3(0.85, 0.22, 0.09) * glow);
#else
    float glow = (exp(-angle * 30.0) * 0.16) + (exp(-angle * 6.0) * 0.030);
    return surface + (float3(0.62, 0.72, 0.95) * glow);
#endif
}

float3 NightVeil(float3 sky, float3 n, float3 at, float3 tint)
{
    float height = max(n.y, 0.0);
    float2 q = Deck(n, 0.20);
    float2 drift = kWind * SECONDS * 0.9;
    float streak = Map((Turn(q, float2(0.94, 0.34)) * 0.050) + (drift * 0.0009), 0.0).a;
    float patch = Map((q * 0.011) - (drift * 0.0005), 0.0).r;
    float cloud = Remap(streak, 0.42, 0.95) * Remap(patch, 0.38, 0.78) * exp(-0.09 / (height + 0.012));
    float near = exp(-(1.0 - dot(n, at)) * 9.0);
    float3 lit = (tint * (0.018 + (0.24 * near))) + float3(0.010, 0.012, 0.020);
    return lerp(sky, lit, saturate(cloud * VEIL));
}

float3 LanternLayer(float turn, float rise, float columns, float climb, float size, float seed)
{
    float2 grid = float2(frac(turn + 1.0) * columns, ((rise * columns) / kTau) - (SECONDS * climb));
    float2 cell = floor(grid);
    float2 inside = grid - cell;
    float pick = Hash2(cell + seed);
    float3 light = float3(0.0, 0.0, 0.0);
    if (pick > 0.50)
    {
        float phase = Hash2(cell + seed + 17.0) * kTau;
        float2 at = float2(0.30 + (0.40 * Hash2(cell + seed + 5.0)), 0.30 + (0.40 * Hash2(cell + seed + 9.0)));
        at.x += 0.07 * sin((SECONDS * 0.55) + phase);
        float w = size * (0.60 + (0.40 * Hash2(cell + seed + 23.0)));
        float tall = w * 1.35;
        float2 d = (inside - at) * (kTau / columns);
        d.x *= cos(rise);
        float taper = 0.86 + (0.28 * saturate((d.y / (tall * 2.0)) + 0.5));
        float round = w * 0.34;
        float2 q = abs(float2(d.x / taper, d.y)) - float2(w, tall) + round;
        float away = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - round;
        float body = 1.0 - smoothstep(-w * 0.10, w * 0.06, away);
        float low = saturate(0.5 - (d.y / (tall * 2.0)));
        float core = saturate(1.0 - (abs(d.x) / w));
        float flicker = 0.86 + (0.14 * sin((SECONDS * (5.0 + (3.0 * pick))) + (phase * 7.0)));
        float3 paper = lerp(float3(0.95, 0.28, 0.05), float3(1.00, 0.78, 0.34), (low * 0.72) + (core * 0.28));
        light = paper * (body * (0.40 + (0.80 * low)) * flicker);
        light += float3(1.00, 0.48, 0.15) * (exp(-max(away, 0.0) / (w * 1.5)) * 0.28 * flicker);
    }
    return light;
}

float3 Lanterns(float3 n)
{
    float turn = atan2(n.z, n.x) / kTau;
    float rise = asin(saturate(n.y));
    float3 sum = LanternLayer(turn, rise, 13.0, 0.050, 0.0230, 1.0);
    sum += LanternLayer(turn, rise, 29.0, 0.085, 0.0105, 7.0) * 0.85;
    sum += LanternLayer(turn, rise, 61.0, 0.130, 0.0050, 13.0) * 0.75;
    float thin = smoothstep(0.02, 0.10, rise) * (1.0 - smoothstep(1.05, 1.35, rise));
    return sum * (thin * LANTERN_GLOW);
}

float3 Dusk(float3 n, float3 sun, out float toward)
{
    float h = saturate(n.y);
    float2 flat = normalize(n.xz + float2(0.00001, 0.0));
    float2 sunward = normalize(sun.xz + float2(0.00001, 0.0));
    toward = pow(saturate((dot(flat, sunward) * 0.5) + 0.5), 1.6);
    float3 warm = lerp(float3(1.30, 0.50, 0.16), float3(0.92, 0.26, 0.42), smoothstep(0.0, 0.16, h));
    warm = lerp(warm, float3(0.36, 0.17, 0.52), smoothstep(0.10, 0.42, h));
    float3 cool = lerp(float3(0.17, 0.20, 0.36), float3(0.62, 0.36, 0.50), smoothstep(0.03, 0.13, h));
    cool = lerp(cool, float3(0.20, 0.17, 0.42), smoothstep(0.13, 0.42, h));
    float3 sky = lerp(cool, warm, toward);
    return lerp(sky, float3(0.040, 0.040, 0.130), smoothstep(0.30, 0.95, h));
}

float3 DuskSun(float3 n, float3 sun, float turn, float rise, float2 gx, float2 gy)
{
    float angle = acos(clamp(dot(n, sun), -1.0, 1.0));
    float radius = 0.036;
    float disc = 1.0 - smoothstep(radius * 0.96, radius, angle);
    float limb = sqrt(saturate(1.0 - ((angle * angle) / (radius * radius))));
    float bands = MapAt(float2(turn * 3.0, (rise * 9.0) + (SECONDS * 0.0015)), 0.0, MapLevel(gx, gy, float2(3.0, 9.0), 1.0)).a;
    float cut = smoothstep(0.50, 0.72, bands);
    float lift = saturate(((rise - asin(sun.y)) / radius) * 0.5 + 0.5);
    float3 colour = lerp(float3(1.00, 0.16, 0.040), float3(1.00, 0.52, 0.15), lift);
    float3 light = colour * (disc * (0.75 + (0.25 * limb)) * 0.95 * (1.0 - (0.84 * cut)));
    light += float3(1.00, 0.36, 0.17) * ((exp(-angle * 9.0) * 0.34 * (1.0 - (0.45 * cut))) + (exp(-angle * 2.6) * 0.16));
    return light * smoothstep(-0.010, 0.004, n.y);
}

float3 DuskClouds(float3 sky, float3 n, float3 sun, float3 horizon, float turn, float rise, float toward, float2 gx,
                  float2 gy)
{
    float h = saturate(n.y);
    float3 sunlight = lerp(float3(0.42, 0.20, 0.30), float3(1.45, 0.44, 0.18), toward);
    sky = CloudsLit(sky, n, sun, horizon, sunlight, float3(0.085, 0.080, 0.170), 8);
    float low = MapAt(float2((turn * 4.0) + (SECONDS * 0.0006), rise * 7.0), 0.0, MapLevel(gx, gy, float2(4.0, 7.0), 1.0)).a;
    float bank = smoothstep(0.50, 0.78, low) * smoothstep(0.004, 0.020, h) * (1.0 - smoothstep(0.030, 0.085, h));
    return lerp(sky, lerp(float3(0.09, 0.06, 0.14), float3(0.55, 0.16, 0.10), toward), bank * 0.80);
}

float3 EveningStar(float3 n, float3 sun)
{
    float2 sunward = normalize(sun.xz + float2(0.00001, 0.0));
    float2 aside = Turn(sunward, float2(0.89, 0.45));
    float3 at = normalize(float3(aside.x * 0.94, 0.34, aside.y * 0.94));
    float away = 1.0 - dot(n, at);
    return float3(1.00, 0.97, 0.90) * ((exp(-away * 260000.0) * 2.4) + (exp(-away * 9000.0) * 0.10));
}

float3 Meteor(float3 n)
{
    float beat = SECONDS / 6.5;
    float slot = floor(beat);
    float age = (beat - slot) * 6.5;
    float since = age - (Hash1(slot + 2.3) * 5.0);
    float bearing = Hash1(slot + 7.7) * kTau;
    float3 from = normalize(float3(cos(bearing) * 0.75, 0.45 + (0.45 * Hash1(slot + 4.1)), sin(bearing) * 0.75));
    float3 side = normalize(cross(from, float3(0.0, 1.0, 0.0)));
    float3 fall = normalize((cross(side, from) * -1.0) + (side * ((Hash1(slot + 6.6) - 0.5) * 1.6)));
    float3 across = cross(from, fall);
    float along = dot(n, fall);
    float aside = dot(n, across);
    float head = since * 0.55;
    float tail = Remap(along, head - 0.16, head) * step(along, head);
    float thin = exp(-(aside * aside) / 0.0000028);
    float life = step(0.0, since) * step(since, 0.75) * smoothstep(0.0, 0.08, since) * (1.0 - smoothstep(0.50, 0.75, since));
    float front = step(0.5, dot(n, from));
    return float3(0.90, 0.95, 1.00) * (tail * tail * thin * life * front * 2.4 * step(0.45, Hash1(slot + 0.9)));
}

float3 Spin(float3 n)
{
#if TURNING
    float angle = SECONDS * (kTau / 900.0);
    float3 axis = normalize(float3(0.22, 0.78, 0.58));
    float c = cos(angle);
    float s = sin(angle);
    return (n * c) + (cross(axis, n) * s) + (axis * (dot(axis, n) * (1.0 - c)));
#else
    return n;
#endif
}

float3 Galaxy(float3 m, out float band)
{
    float3 pole = normalize(float3(-0.850, -0.333, 0.408));
    float3 centre = normalize(float3(0.345, 0.234, 0.909));
    float3 side = cross(pole, centre);
    float lat = asin(clamp(dot(m, pole), -1.0, 1.0));
    float lon = atan2(dot(m, side), dot(m, centre));
    float2 uv = float2(lon / kTau, lat / kPi);
    float2 gx = ddx(uv);
    float2 gy = ddy(uv);
    gx.x -= round(gx.x);
    gy.x -= round(gy.x);
    float warp = MapAt(float2(uv.x * 2.0, (uv.y * 3.0) + 0.37), 0.0, 3.0).r - 0.5;
    float bent = lat + (warp * 0.11);
    float core = exp(-lon * lon * 1.9);
    float4 swell = MapAt(float2(uv.x * 3.0, (uv.y * 1.2) + 0.11), 0.0, 4.0);
    float width = (0.115 + (0.105 * core)) * (0.82 + (0.36 * swell.g));
    float disc = exp(-(bent * bent) / (width * width)) * (0.66 + (0.68 * swell.r));
    float bulge = exp(-(lon * lon * 4.6) - (lat * lat * 19.0));
    float toward = 0.42 + (0.58 * (0.5 + (0.5 * cos(lon))));
    float4 big = MapAt(float2(uv.x * 4.0, (uv.y * 2.6) + 0.5), 0.0, MapLevel(gx, gy, float2(4.0, 2.6), 1.0));
    float4 small = MapAt(float2(uv.x * 12.0, (uv.y * 7.0) + 0.21), 0.0, MapLevel(gx, gy, float2(12.0, 7.0), 1.0));
    float4 tiny = MapAt(float2(uv.x * 31.0, (uv.y * 17.0) + 0.63), 0.0, MapLevel(gx, gy, float2(31.0, 17.0), 0.5));
    float clumps = saturate((big.r * 0.80) + (small.r * 0.52) + (tiny.r * 0.30) - 0.44);
    float lane = MapAt(float2(uv.x * 3.0, (bent * 2.1) + 0.5), 0.0, MapLevel(gx, gy, float2(3.0, 6.6), 1.0)).a;
    float rift = MapAt(float2((uv.x * 7.0) + 0.3, (bent * 4.6) + 0.5), 0.0, MapLevel(gx, gy, float2(7.0, 14.5), 1.0)).b;
    float torn = (small.g * 0.60) + (tiny.g * 0.40);
    float middle = exp(-(bent * bent) / (0.0046 + (0.0070 * core)));
    float dust = saturate(smoothstep(0.50, 0.90, (lane * 0.60) + (rift * 0.32) + (torn * 0.34)) * middle * 1.25);
    float glow = disc * toward * (0.20 + (1.25 * clumps)) * (0.72 + (0.56 * tiny.b));
    float3 colour = lerp(float3(0.58, 0.70, 1.00), float3(1.00, 0.86, 0.62), saturate((bulge * 1.5) + (core * disc * 0.40)));
    float3 light = (colour * glow * 0.95) + (float3(1.00, 0.80, 0.52) * bulge * 2.0);
    light *= 1.0 - (0.82 * dust);
    light += float3(0.60, 0.24, 0.12) * (dust * disc * 0.05);
    float knots = smoothstep(0.72, 0.93, small.g) * smoothstep(0.45, 0.80, big.b) * disc;
    light += float3(1.00, 0.28, 0.44) * knots * 1.5;
    float veils = smoothstep(0.70, 0.94, small.b) * smoothstep(0.50, 0.85, big.g) * disc;
    light += float3(0.30, 0.52, 1.00) * veils * 0.75;
    band = saturate((disc * toward * 1.3) + bulge);
    return light * GALAXY_GLOW;
}

float3 Spiral(float3 m)
{
    float3 at = normalize(float3(0.470, 0.871, 0.111));
    float facing = dot(m, at);
    float3 light = float3(0.0, 0.0, 0.0);
    if (facing > 0.93)
    {
        float3 right = normalize(cross(at, float3(0.0, 1.0, 0.0)));
        float3 over = cross(right, at);
        float2 p = float2(dot(m, right), dot(m, over)) / facing;
        p = Turn(p, float2(0.80, 0.60));
        p.y *= 2.3;
        p /= 0.150;
        float r = length(p);
        float swirl = (2.0 * atan2(p.y, p.x)) - (5.2 * log(r + 0.07));
        float arm = pow(0.5 + (0.5 * cos(swirl)), 1.7);
        float lanes = pow(0.5 + (0.5 * cos(swirl + 1.15)), 3.0) * saturate(r * 2.6);
        float4 fluff = MapAt((p * 0.17) + 0.5, 0.0, 0.5);
        float fall = exp(-r * 2.2);
        float heart = exp(-r * r * 34.0);
        float3 colour = lerp(float3(0.56, 0.72, 1.00), float3(1.00, 0.87, 0.67), saturate((heart * 3.0) + exp(-r * 6.5)));
        light = colour * (fall * (0.14 + (1.50 * arm * (0.40 + (1.05 * fluff.r)))) * (1.0 - (0.55 * lanes)));
        light += float3(1.00, 0.30, 0.46) * (smoothstep(0.74, 0.92, fluff.g) * arm * fall * 1.3);
        light += float3(1.00, 0.90, 0.74) * heart * 2.3;
        light *= (1.0 - smoothstep(1.15, 1.75, r)) * smoothstep(0.93, 0.95, facing) * 0.17;
    }
    return light;
}

float3 NightSky(float3 n)
{
    float height = max(n.y, 0.0);
    float3 m = Spin(n);
    float clear = exp(-0.11 / (height + 0.02));
    float band;
#if GALAXY
    float3 base = lerp(float3(0.011, 0.016, 0.030), float3(0.0014, 0.0022, 0.0058), pow(height, 0.42));
    base += float3(0.010, 0.026, 0.014) * (exp(-height * 8.0) * (0.75 + (0.25 * sin((SECONDS * 0.21) + (n.x * 3.0)))));
    float3 galaxy = Galaxy(m, band) + Spiral(m);
    float3 stars = (StarField(m, 1.0, 0.0) * 1.45) + (StarField(m, 2.3, 0.41) * (0.30 + (0.70 * band))) +
                   (StarField(m, 4.7, 0.77) * (0.10 + (0.80 * band))) + (StarField(m, 8.3, 0.19) * (0.62 * band));
#else
    float3 base = lerp(float3(0.016, 0.024, 0.048), float3(0.0025, 0.0045, 0.012), pow(height, 0.42));
    float3 galaxy = MilkyWay(m, band);
    float3 stars = (StarField(m, 1.0, 0.0) * 1.35) + (StarField(m, 2.3, 0.41) * (0.22 + (0.50 * band))) +
                   (StarField(m, 4.7, 0.77) * (0.42 * band));
#endif
    return base + ((stars + galaxy) * clear);
}

float3 Aurora(float3 n)
{
    float3 sum = float3(0.0, 0.0, 0.0);
    if (n.y > 0.0)
    {
        float turn = atan2(n.z, n.x) / kTau;
        float rise = asin(saturate(n.y)) / radians(AURORA_TOP);
        for (int k = 0; k < 3; k++)
        {
            float fk = float(k);
            float t = SECONDS * ((k == 1) ? -1.0 : 1.0);
            float wander = MapAt(float2(turn + (t * 0.0050) + (fk * 0.37), 0.21 + (fk * 0.29) + (t * 0.0021)), 0.0, 3.0).r - 0.5;
            float foot = (0.11 + (0.13 * fk)) + (0.24 * wander) + (0.040 * sin((kTau * 2.0 * turn) + (t * 0.17) + (fk * 1.7))) +
                         (0.022 * sin((kTau * 5.0 * turn) - (t * 0.36) + (fk * 4.1))) +
                         (0.010 * sin((kTau * 11.0 * turn) + (t * 0.62) + (fk * 2.3)));
            float above = rise - foot;
            float reach = 0.10 + (0.06 * fk);
            float sway = 0.0045 * sin((t * 0.80) + (kTau * 7.0 * turn) + (fk * 1.3));
            float coarse = MapAt(float2(((turn + sway) * 6.0) + (t * 0.016) + (fk * 0.37), 0.31 + (fk * 0.2) + (above * 0.12)), 1.0, 0.0).a;
            float fine = MapAt(float2(((turn + sway) * 15.0) - (t * 0.027) + (fk * 0.11), 0.73 + (above * 0.3)), 1.0, 0.0).a;
            float rays = (coarse * 0.80) + (fine * 0.45);
            float patch = MapAt(float2((turn * 2.0) - (t * 0.0065) + (fk * 0.53), 0.57 + (fk * 0.31) + (t * 0.0017)), 0.0, 3.0).r;
            float lit = smoothstep(0.40, 0.60, patch);
            float surge = 0.55 + (0.45 * sin((kTau * 3.0 * turn) - (t * 0.47) + (fk * 2.9)));
            float body = exp(-max(above, 0.0) / (reach * (0.34 + (1.0 * rays)))) * smoothstep(-0.006, 0.010, above);
            float high = smoothstep(0.12, 1.0, above / (reach * 2.2));
            float3 colour = lerp(float3(0.030, 1.00, 0.22), float3(0.30, 0.040, 0.56) * 2.4, high);
            colour = lerp(colour, float3(0.90, 0.16, 0.36), (1.0 - smoothstep(0.0, 0.022, above)) * 0.40 * rays);
            float edge = exp(-max(above, 0.0) / (reach * 0.16)) * smoothstep(-0.006, 0.010, above);
            float halo = exp(-abs(above) / (reach * 0.55)) * 0.07;
            sum += colour * (((body + (edge * 0.55)) * (0.30 + (0.85 * rays))) + halo) * (lit * surge * (1.0 - (0.25 * fk)));
        }
        float veil = exp(-abs(rise - 0.30) * 5.0) * (0.5 + (0.5 * MapAt(float2(turn + (SECONDS * 0.003), 0.83), 0.0, 4.0).r));
        sum += float3(0.010, 0.30, 0.10) * veil * 0.035;
        sum *= AURORA_GLOW * smoothstep(0.0, 0.05, n.y) * (1.0 - smoothstep(0.82, 0.98, n.y));
    }
    return sum;
}
