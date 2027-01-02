/*
 * Fireplace - shared shader code: the per-frame constants, the camera,
 * hashing and noise, and the fire's colour ramp.
 */
#ifndef COMMON_HLSLI
#define COMMON_HLSLI

#include "world_dims.h"

cbuffer frame_constants : register(b0)
{
    float4 g_res;        // xy = target size in pixels, z = time (s, wrapped), w = fire level
    float4 g_proj;       // x = focal length (px), y = principal point x, z = principal point y
    float4 g_cam;        // xyz = camera position
    float4 g_coal;       // x = coal bed amount, y = coal glow, z = ember glow on logs, w = flare
    float4 g_counts;     // x = log count, y = figures casting shadows, z = seed of this run, w = prop proxy count
    float4 g_light;      // x = fire light gain, y = fire bounce gain, z = daylight gain, w = water ripple strength
    float4 g_sun;        // xyz = direction to the sun, w = sine of its elevation
    float4 g_moon;       // xyz = direction to the moon, w = lit fraction of its disc
    float4 g_sky;        // x = time of day (0..1 from midnight), y = how much of the night sky shows, z = day number,
                         // w = how deep in the treetops the sun and moon fade out (radians)
    float4 g_cel[3];     // rows of the rotation from world to celestial (equatorial) directions
    float4 g_meteors[MAX_METEORS * 2];  // [0] = start direction, progress (0..1); [1] = end direction, brightness
    float4 g_stones[RING_STONES * 3];   // [0] = centre, top; [1] = along the ring (xz), out (xz); [2] = half-sizes, blockiness
    float4 g_logs[MAX_LOGS * 3];   // [0] = end a, radius; [1] = end b, charring; [2] = heat, seed,
                                   // species + 4 * cut (world_dims.h), radius when placed
    float4 g_caps[MAX_CAPS * 2];   // the figures' shadow proxies: [0] = a, radius a; [1] = b, radius b
    float4 g_cap_groups[MAX_CAP_GROUPS * 2];   // per figure: [0] = sphere round its capsules (centre, radius);
                                               // [1].x = its first capsule, .y = how many
    float4 g_occ[MAX_OCCLUDERS * 2];   // the props' shadow proxies: [0] = a, radius; [1] = b, opacity
};

static const float PI = 3.14159265;
static const float TAU = 6.28318531;

float3 camera_ray(float2 pix)
{
    float3 d = float3((pix.x - g_proj.y) / g_proj.x, (g_proj.z - pix.y) / g_proj.x, -1.0);
    return normalize(d);
}

/*
 * Depth written to the depth buffer for a surface z in front of the camera
 * (along its axis, not along the ray): 1 - DEPTH_NEAR / z. The rasterizer
 * gives a triangle drawn with clip-space z = z - DEPTH_NEAR and w = z the
 * same, so the traced passes write it and the drawn ones (the props, the
 * people) need not: the GPU then skips what is hidden before shading it.
 */
#define DEPTH_NEAR 0.05
float depth_of(float z)
{
    return saturate(1.0 - DEPTH_NEAR / max(z, DEPTH_NEAR));
}

// ------------------------------------------------------------- hashing

uint3 pcg3d(uint3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

float3 hash33(float3 p)
{
    return (float3)pcg3d(asuint(int3(floor(p)))) * (1.0 / 4294967296.0);
}

float hash21(float2 p)
{
    return hash33(float3(p, 17.0)).x;
}

float hash11(float p)
{
    return hash33(float3(p, 3.0, 91.0)).x;
}

float2 hash22(float2 p)
{
    return hash33(float3(p, 41.0)).xy;
}

// --------------------------------------------------------------- noise

float vnoise2(float2 p)
{
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float vnoise3(float3 p)
{
    float3 i = floor(p);
    float3 f = p - i;
    float3 u = f * f * (3.0 - 2.0 * f);
    float n000 = hash33(i).x;
    float n100 = hash33(i + float3(1, 0, 0)).x;
    float n010 = hash33(i + float3(0, 1, 0)).x;
    float n110 = hash33(i + float3(1, 1, 0)).x;
    float n001 = hash33(i + float3(0, 0, 1)).x;
    float n101 = hash33(i + float3(1, 0, 1)).x;
    float n011 = hash33(i + float3(0, 1, 1)).x;
    float n111 = hash33(i + float3(1, 1, 1)).x;
    return lerp(lerp(lerp(n000, n100, u.x), lerp(n010, n110, u.x), u.y),
                lerp(lerp(n001, n101, u.x), lerp(n011, n111, u.x), u.y), u.z);
}

float fbm2(float2 p, int octaves)
{
    float sum = 0.0;
    float amp = 0.5;
    int i;

    [loop]
    for (i = 0; i < octaves; i++)
    {
        sum += amp * vnoise2(p);
        p = p * 2.03 + float2(17.1, 9.3);
        amp *= 0.5;
    }
    return sum;
}

float fbm3(float3 p, int octaves)
{
    float sum = 0.0;
    float amp = 0.5;
    int i;

    [loop]
    for (i = 0; i < octaves; i++)
    {
        sum += amp * vnoise3(p);
        p = p * 2.03 + float3(17.1, 9.3, 4.7);
        amp *= 0.5;
    }
    return sum;
}

/* Cellular noise: x = distance to the nearest feature, y = to the second, z = id of the nearest. */
float3 voronoi2(float2 p)
{
    float2 cell = floor(p);
    float2 f = p - cell;
    float d1 = 8.0;
    float d2 = 8.0;
    float id = 0.0;
    int i;
    int j;

    [unroll]
    for (j = -1; j <= 1; j++)
    {
        [unroll]
        for (i = -1; i <= 1; i++)
        {
            float2 o = float2(i, j);
            float2 h = hash22(cell + o);
            float2 r = o + h - f;
            float d = dot(r, r);
            if (d < d1)
            {
                d2 = d1;
                d1 = d;
                id = hash21(cell + o + 0.37);
            }
            else if (d < d2)
            {
                d2 = d;
            }
        }
    }
    return float3(sqrt(d1), sqrt(d2), id);
}

/* Anti-aliased step: 0 below edge, 1 above, blurred over the pixel footprint w. */
float aastep(float edge, float x, float w)
{
    return smoothstep(edge - w, edge + w, x);
}

// ---------------------------------------------------------------- fire

/*
 * Emitted radiance of the flame gas at temperature T (simulation units,
 * roughly 0..4): deep red where it is cooling, through orange, to a
 * yellow-white core.
 */
float3 fire_emission(float T)
{
    float t = max(T - 0.18, 0.0);
    float3 hue = float3(1.0, 0.17 + 0.43 * saturate(t * 0.5), 0.02 + 0.2 * saturate(t * 0.35 - 0.5));
    float energy = t * t * (1.2 + 0.9 * t);
    return hue * energy;
}

/* Colour of glowing embers and coals (0 = dark, 1 = bright orange, >1 towards yellow). */
float3 ember_color(float g)
{
    float3 c = float3(1.0, 0.18, 0.02) * g * 1.6;
    c += float3(0.6, 0.5, 0.12) * max(g - 0.7, 0.0) * 4.0;
    return c * g;
}

#endif
