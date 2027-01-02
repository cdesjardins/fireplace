/*
 * Fireplace - lighting shared by the scene, the visitors and the props.
 *
 * The fire simulation sums its flames into two small textures of lights
 * (see fluid.hlsl): a fine grid for the pit itself (the ash, the logs, the
 * inner faces of the stones) and a coarse one for everything further away,
 * whose light has to come over the ring of stones. The sun and the moon are
 * far lights whose colour at the ground, and the sky's ambient light, the
 * sky pass works out (sky.hlsli).
 *
 * The fire's lights cast ray-traced soft shadows. Each is a disc of
 * FIRE_LIGHT_RADIUS; a shadow ray runs from the lit point to its centre,
 * and every occluder near the ray covers some fraction of the disc as seen
 * from the point, worked out analytically (no noise, no accumulation). The
 * occluders are the ring of stones, as a wall round the pit as high as the
 * stones, the figures (the visitor, the dogs) and the props' proxies
 * (capsules standing in for a stump, a rock, a spruce's crown). The
 * figures and the props shade the sun and the moon the same way, and the
 * props darken the sky over the ground beside them.
 */
#ifndef LIGHTING_HLSLI
#define LIGHTING_HLSLI

#include "sky.hlsli"

Texture2D<float4> t_fine_lights : register(t1);
Texture2D<float4> t_wide_lights : register(t2);

// Each of the wide lights stands for a 0.4 x 0.72 m cell of flames.
static const float FIRE_LIGHT_RADIUS = 0.22;
// The sun's and the moon's shadows are softened as if they were this wide (radians).
static const float SKY_LIGHT_SPREAD = 0.02;
// The props cast the fire's shadows from one light as wide as the flames, here.
static const float3 FIRE_CENTRE = float3(PIT_X, 0.3, PIT_Z);
static const float FIRE_CENTRE_RADIUS = 0.3;

// Who casts shadows on what is being lit: the figures (visitor, dogs), the props, or both.
static const int CAST_FIGURES = 1;
static const int CAST_PROPS = 2;
static const int CAST_ALL = 3;

// A prop being lit leaves its own proxies out: [x, x + y) of g_occ.
static int2 s_own_proxies = int2(0, 0);

// ------------------------------------------------------------ the stones

/* One of the ring's stones: where it stands, its half-sizes, and how it lies. */
struct ring_stone
{
    float3 c;        // centre
    float3 r;        // half-sizes: along the ring, up, out from the pit
    float3 tan;      // unit vector along the ring
    float3 rad;      // unit vector out from the pit's centre
    float top;       // height of its top
    float seed;
    float boxy;      // 0 = egg-shaped, 1 = blocky
};

/*
 * Stone i of the ring, as the CPU laid them out (world.cpp): edge to edge
 * round the circle midway between RING_R_IN and RING_R_OUT, sunk into the
 * ground to about half their height, stone i in the i-th of RING_STONES
 * equal slots round the pit, give or take a little.
 */
ring_stone get_stone(int i)
{
    ring_stone s;
    float4 a = g_stones[i * 3];
    float4 b = g_stones[i * 3 + 1];
    float4 c = g_stones[i * 3 + 2];

    s.c = a.xyz;
    s.top = a.w;
    s.tan = float3(b.x, 0.0, b.y);
    s.rad = float3(b.z, 0.0, b.w);
    s.r = c.xyz;
    s.boxy = c.w;
    s.seed = i * 7.31 + 3.0;
    return s;
}

/* The stone slot an angle round the pit falls in (angle from +z towards +x). */
int stone_slot(float a)
{
    return (int)floor(frac(a / TAU) * RING_STONES);
}

/*
 * How high the ring stands at the point xz on its middle circle, for the
 * fire's shadows: each stone a rounded hump over its own span.
 */
float ring_top(float2 xz)
{
    float a = atan2(xz.x - PIT_X, xz.y - PIT_Z);
    int k = stone_slot(a);
    float top = 0.0;
    int j;

    [unroll]
    for (j = -1; j <= 1; j++)
    {
        int i = (int)((uint)(k + j + RING_STONES) % (uint)RING_STONES);
        ring_stone s = get_stone(i);
        float along = dot(float3(xz.x, 0.0, xz.y) - s.c, s.tan) / s.r.x;
        top = max(top, s.top * sqrt(saturate(1.0 - along * along * 0.8)));
    }
    return top;
}

// ---------------------------------------------------------------- lights

float3 fine_light_pos(int i, float height)
{
    return float3(FIRE_X0 + (i + 0.5) * (FIRE_X1 - FIRE_X0) / FINE_LIGHTS_X, height, FIRE_Z);
}

float3 wide_light_pos(int i, float height)
{
    return float3(FIRE_X0 + (i + 0.5) * (FIRE_X1 - FIRE_X0) / WIDE_LIGHTS_X, height, FIRE_Z);
}

// --------------------------------------------------------------- shadows

/* Fraction of a unit disc lying below the line at height u (0 at u <= -1, 1 at u >= 1). */
float disc_below(float u)
{
    float c = clamp(u, -1.0, 1.0);
    return 0.5 + (c * sqrt(1.0 - c * c) + asin(c)) * (1.0 / PI);
}

/*
 * Fraction of a disc light that a capsule (a to b, radius r) hides from a
 * point: the shadow ray runs from the point along dir for len to the
 * light's centre, and the light's disc of radius lr, seen from the point,
 * narrows to rho = lr * t / len where the ray passes the occluder at t.
 */
float capsule_block(float3 p, float3 dir, float len, float lr, float3 a, float3 b, float r)
{
    float3 ba = b - a;
    float3 oa = p - a;
    float baba = dot(ba, ba);
    float bard = dot(ba, dir);
    float baoa = dot(ba, oa);
    float rdoa = dot(dir, oa);
    float denom = baba - bard * bard;
    float t = (denom > 1e-7) ? (baoa * bard - rdoa * baba) / denom : -rdoa;
    float s;
    float3 q;
    float d;
    float rho;
    float block;

    // Closest approach of the ray segment and the axis segment.
    t = clamp(t, 0.0, len);
    // max(): a sphere (a == b) has no axis; HLSL evaluates both sides of ?:.
    s = saturate((baoa + t * bard) / max(baba, 1e-7));
    q = oa + dir * t - ba * s;
    d = length(q);
    rho = max(lr * t / len, 1e-4);
    // The capsule's outline crosses the disc as a band 2r wide, d off centre.
    block = disc_below((d + r) / rho) - disc_below((d - r) / rho);
    // A short one covers only part of that band.
    block *= saturate((sqrt(max(denom, 0.0)) + 2.0 * r) / (2.0 * rho));
    return block;
}

/* True if the shadow ray passes within reach of a sphere round some occluders. */
bool ray_near(float3 p, float3 dir, float len, float lr, float3 c, float r)
{
    float t = clamp(dot(c - p, dir), 0.0, len);
    float3 q = p + dir * t - c;
    float reach = r + lr * t / len;
    return dot(q, q) < reach * reach;
}

/*
 * How much of the fire light at lp (a disc of radius lr) the ring of
 * stones lets through to p: where the shadow ray crosses the ring's middle
 * circle, how far it passes over the stones' tops. Inside the middle
 * circle the stone over p shades it, less and less towards the ring's
 * inner edge, inside which the fire is in plain view. No edge anywhere:
 * the ground once saw the fire fully all the way out to RING_R_OUT, and
 * that edge showed round the stones' feet as a bright oval.
 */
float pit_visibility(float3 p, float3 lp, float lr)
{
    float vis = 1.0;
    float rm = (RING_R_IN + RING_R_OUT) * 0.5;
    float2 o = p.xz - float2(PIT_X, PIT_Z);
    float2 dd = lp.xz - p.xz;
    float r2 = dot(o, o);

    if (r2 > RING_R_IN * RING_R_IN && p.y < RING_H + 0.5)
    {
        float3 q = p;
        float rho = lr;
        float shade = 0.0;
        if (r2 > rm * rm)
        {
            // The first crossing of the middle circle, as a fraction s of the
            // way to the light; just outside it, that is p itself, as inside.
            float a = dot(dd, dd);
            float b = dot(o, dd);
            float c = r2 - rm * rm;
            float disc = b * b - a * c;
            if (disc > 0.0)
            {
                float s = (-b - sqrt(disc)) / max(a, 1e-6);
                if (s > 0.0 && s < 1.0)
                {
                    q = lerp(p, lp, s);
                    rho = max(lr * (1.0 - s), 1e-4);
                    shade = 1.0;
                }
            }
        }
        else
        {
            shade = smoothstep(RING_R_IN, rm, sqrt(r2));
        }
        vis = lerp(1.0, disc_below((q.y - ring_top(q.xz)) / rho), shade);
    }
    return vis;
}

/*
 * The figures' shadow on p from a light along dir, len away, of radius lr.
 * Each figure's capsules are tried only if the ray passes near its sphere.
 */
float figures_block(float3 p, float3 dir, float len, float lr)
{
    float vis = 1.0;
    int figures = (int)g_counts.y;
    int g;

    [loop]
    for (g = 0; g < figures; g++)
    {
        float4 sph = g_cap_groups[g * 2];
        if (ray_near(p, dir, len, lr, sph.xyz, sph.w))
        {
            int first = (int)g_cap_groups[g * 2 + 1].x;
            int end = first + (int)g_cap_groups[g * 2 + 1].y;
            int i;
            [loop]
            for (i = first; i < end; i++)
            {
                float4 a = g_caps[i * 2];
                float4 b = g_caps[i * 2 + 1];
                vis *= 1.0 - capsule_block(p, dir, len, lr, a.xyz, b.xyz, (a.w + b.w) * 0.5);
            }
        }
    }
    return vis;
}

/* The props' shadow on p from a light along dir, len away, of radius lr. */
float prop_block(float3 p, float3 dir, float len, float lr)
{
    float vis = 1.0;
    int count = (int)g_counts.w;
    int i;

    [loop]
    for (i = 0; i < count; i++)
    {
        float4 a = g_occ[i * 2];
        float4 b = g_occ[i * 2 + 1];
        float3 c = (a.xyz + b.xyz) * 0.5;
        float reach = length(b.xyz - a.xyz) * 0.5 + a.w;
        bool own = i >= s_own_proxies.x && i < s_own_proxies.x + s_own_proxies.y;
        if (!own && ray_near(p, dir, len, lr, c, reach))
        {
            vis *= 1.0 - b.w * capsule_block(p, dir, len, lr, a.xyz, b.xyz, a.w);
        }
    }
    return vis;
}

/*
 * How much of the sky the props leave open to p, facing n: a proxy hides
 * about (r / d)^2 of it, d the distance to the nearest point of its axis,
 * the more the more it stands over the point.
 */
float prop_ao(float3 p, float3 n)
{
    float ao = 1.0;
    int count = (int)g_counts.w;
    int i;

    [loop]
    for (i = 0; i < count; i++)
    {
        float4 a = g_occ[i * 2];
        float4 b = g_occ[i * 2 + 1];
        float3 ba = b.xyz - a.xyz;
        float s = saturate(dot(p - a.xyz, ba) / max(dot(ba, ba), 1e-6));
        float3 d = a.xyz + ba * s - p;
        float dist2 = max(dot(d, d), 1e-4);
        float facing = saturate(0.25 + 0.75 * dot(n, d) * rsqrt(dist2));
        ao *= 1.0 - b.w * saturate(a.w * a.w / dist2) * facing;
    }
    return ao;
}

/*
 * How much of the sky the figures leave open to p, facing n, as prop_ao
 * works it out for the props. Next to a foot or a paw that is a dark rim of
 * contact shadow, which more than anything shows it standing on the ground.
 */
float figures_ao(float3 p, float3 n)
{
    float ao = 1.0;
    int figures = (int)g_counts.y;
    int g;

    [loop]
    for (g = 0; g < figures; g++)
    {
        float4 sph = g_cap_groups[g * 2];
        float3 o = p - sph.xyz;
        float reach = sph.w + 0.3;
        if (dot(o, o) < reach * reach)
        {
            int first = (int)g_cap_groups[g * 2 + 1].x;
            int end = first + (int)g_cap_groups[g * 2 + 1].y;
            int i;
            [loop]
            for (i = first; i < end; i++)
            {
                float4 a = g_caps[i * 2];
                float4 b = g_caps[i * 2 + 1];
                float3 ba = b.xyz - a.xyz;
                float s = saturate(dot(p - a.xyz, ba) / max(dot(ba, ba), 1e-6));
                float r = lerp(a.w, b.w, s);
                float3 d = a.xyz + ba * s - p;
                float dist2 = max(dot(d, d), 1e-4);
                float facing = saturate(0.25 + 0.75 * dot(n, d) * rsqrt(dist2));
                ao *= 1.0 - saturate(r * r / dist2) * facing;
            }
        }
    }
    return ao;
}

/*
 * Visibility from p of the fire light at lp. casters: let the figures'
 * capsules cast a shadow (not when shading a figure itself). The props'
 * shadow from the fire comes from outdoor_lighting.
 */
float fire_visibility(float3 p, float3 lp, int casters)
{
    float lr = FIRE_LIGHT_RADIUS;
    float vis = pit_visibility(p, lp, lr);

    if ((casters & CAST_FIGURES) != 0 && vis > 0.002)
    {
        float3 d = lp - p;
        float len = length(d);
        vis *= figures_block(p, d / len, len, lr);
    }
    return vis;
}

/*
 * The figures' and the props' shadows from the sun or the moon, in
 * direction l. A spruce's crown stands high: its shadow rays run far.
 */
float sky_light_visibility(float3 p, float3 l, int casters)
{
    float vis = 1.0;

    if (l.y > 0.0)
    {
        if ((casters & CAST_FIGURES) != 0)
        {
            vis = figures_block(p, l, 30.0, 30.0 * SKY_LIGHT_SPREAD);
        }
        if ((casters & CAST_PROPS) != 0)
        {
            vis *= prop_block(p, l, 60.0, 60.0 * SKY_LIGHT_SPREAD);
        }
    }
    return vis;
}

// ---------------------------------------------------------------- the fire

/* Total power of the fire as the shore sees it (sum of the wide lights). */
float3 fire_total()
{
    float3 total = 0.0;
    int i;
    int j;

    [unroll]
    for (j = 0; j < WIDE_LIGHTS_Y; j++)
    {
        [unroll]
        for (i = 0; i < WIDE_LIGHTS_X; i++)
        {
            total += t_wide_lights.Load(int3(i, j, 0)).rgb;
        }
    }
    return total;
}

/*
 * Light from the fire-lit ground round the pit at p facing n, before
 * occlusion: a warm glow from below for anything near the fire. total is
 * fire_total().
 */
float3 fire_bounce(float3 p, float3 n, float3 total)
{
    float2 o = p.xz - float2(PIT_X, PIT_Z);
    float near = 1.0 / (1.0 + dot(o, o) * 0.7 + p.y * p.y * 0.5);
    float facing = saturate(0.55 - 0.45 * n.y);
    return total * float3(1.0, 0.9, 0.78) * (near * facing * 0.10 * g_light.y);
}

/*
 * Daylight or moonlight at p (normal n, view direction v): the sun, the
 * moon and the sky. sky_vis is the shadow the caller has worked out for
 * the sun and moon, ao the occlusion of the sky; the rest as
 * outdoor_lighting.
 */
void sky_lighting(float3 p, float3 n, float3 v, float wrap, float gloss, float ao, float sky_vis, int casters,
                  out float3 diffuse, out float3 spec)
{
    float norm = (gloss + 8.0) * 0.04;
    float3 lit = 0.0;
    int i;

    spec = 0.0;
    [unroll]
    for (i = 0; i < 2; i++)
    {
        float3 l = (i == 0) ? g_sun.xyz : g_moon.xyz;
        float3 e = (i == 0) ? sun_light() : moon_light();
        float ndl = (dot(n, l) + wrap) / (1.0 + wrap);
        if (ndl > 0.0 && dot(e, 1.0) > 1e-6)
        {
            float vis = sky_vis * sky_light_visibility(p + n * 0.01, l, casters);
            lit += e * ndl * vis;
            spec += e * pow(saturate(dot(n, normalize(l + v))), gloss) * norm * vis;
        }
    }
    diffuse = (lit + sky_ambient(n) * ao) * (g_light.z / PI);
    spec *= g_light.z;
}

/*
 * Light arriving at p (normal n, view direction v).
 *   wrap          0 = Lambert, larger = softer terminator (skin, cloth)
 *   gloss         Blinn-Phong exponent for spec
 *   ao            ambient occlusion at p, for the bounce and the sky light
 *   sky_vis       shadows the caller has worked out for the sun and moon
 *   casters       CAST_FIGURES: the visitor and the dogs cast shadows (not
 *                 when shading them); CAST_PROPS: the props do
 * diffuse is the irradiance to multiply the albedo with; spec is the
 * specular light (multiply by the specular strength).
 */
void outdoor_lighting(float3 p, float3 n, float3 v, float wrap, float gloss, float ao, float sky_vis, int casters,
                      out float3 diffuse, out float3 spec)
{
    float3 direct = 0.0;
    float3 total = 0.0;
    float norm = (gloss + 8.0) * 0.04;
    float prop_fire = 1.0;
    int i;
    int j;

    spec = 0.0;
    if ((casters & CAST_PROPS) != 0 && g_counts.w > 0.5)
    {
        float3 d = FIRE_CENTRE - p;
        float len = length(d);
        prop_fire = prop_block(p + n * 0.01, d / len, len, FIRE_CENTRE_RADIUS);
    }
    [loop]
    for (j = 0; j < WIDE_LIGHTS_Y; j++)
    {
        [loop]
        for (i = 0; i < WIDE_LIGHTS_X; i++)
        {
            float4 L = t_wide_lights.Load(int3(i, j, 0));
            float3 lp = wide_light_pos(i, L.w);
            float3 d = lp - p;
            float dist2 = dot(d, d);
            float3 l = d * rsqrt(dist2);
            float ndl = (dot(n, l) + wrap) / (1.0 + wrap);
            total += L.rgb;
            if (ndl > 0.0 && dot(L.rgb, 1.0) > 1e-5)
            {
                // Start the shadow ray a centimetre off the surface, clear of its own occluder.
                float vis = fire_visibility(p + n * 0.01, lp, casters) * prop_fire;
                float att = vis / (dist2 + 0.08);
                direct += L.rgb * ndl * att;
                float3 hv = normalize(l + v);
                spec += L.rgb * pow(saturate(dot(n, hv)), gloss) * att * norm;
            }
        }
    }
    direct *= g_light.x;
    spec *= g_light.x;

    float3 bounce = fire_bounce(p, n, total) * ao;
    float3 sky_diffuse;
    float3 sky_spec;
    sky_lighting(p, n, v, wrap, gloss, ao, sky_vis, casters, sky_diffuse, sky_spec);

    diffuse = direct + bounce + sky_diffuse;
    spec += sky_spec;
}

/* As outdoor_lighting, with no shadows of the caller's own. */
void scene_lighting(float3 p, float3 n, float3 v, float wrap, float gloss, float ao, int casters, out float3 diffuse,
                    out float3 spec)
{
    outdoor_lighting(p, n, v, wrap, gloss, ao, 1.0, casters, diffuse, spec);
}

#endif
