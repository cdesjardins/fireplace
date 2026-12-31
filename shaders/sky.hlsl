/*
 * Fireplace - the sky table, worked out once a frame (see sky.hlsli).
 *
 * cs_sky_lut: the sky's colour in every direction of the table, single
 * scattering of the sun's and the moon's light along the view ray up to
 * the top of the atmosphere (or down to the ground), plus the airglow and
 * the Milky Way.
 *
 * cs_sky_aux: from the table, the sky's light on surfaces facing six ways
 * (with the ground's bounce for the lower half), and the sun's and the
 * moon's light at the lake, put out by the far shore's trees when they go
 * down behind them.
 */
#define SKY_CS
#include "sky.hlsli"

Texture2D<float4> t_lut : register(t0);
RWTexture2D<float4> u_lut : register(u0);
RWTexture2D<float4> u_aux : register(u1);

static const int VIEW_STEPS = 24;
static const float3 GROUND_ALBEDO = float3(0.10, 0.10, 0.07);

/* The sun's or moon's light scattered towards the eye along d, from a source in direction l with irradiance e. */
float3 scatter(float3 p0, float3 d, float t_end, float3 l, float3 e)
{
    float3 sum = 0.0;
    float3 depth = 0.0;
    float mu = dot(d, l);
    float pr = phase_rayleigh(mu);
    float pm = phase_mie(mu);
    float t_prev = 0.0;
    int i;

    [loop]
    for (i = 0; i < VIEW_STEPS; i++)
    {
        // Steps closer together near the eye, where the air is densest.
        float f = (i + 1.0) / VIEW_STEPS;
        float t = t_end * f * f;
        float dt = t - t_prev;
        float tm = (t + t_prev) * 0.5;
        float3 p = p0 + d * tm;
        float h = length(p) - R_EARTH;
        float3 dens = air_density(h);
        float3 ext = air_extinction(dens);
        float3 tr_view = exp(-(depth + ext * dt * 0.5));
        float3 tr_light = transmittance_to(p, l);
        sum += tr_view * tr_light * (BETA_R * dens.x * pr + BETA_M * dens.y * pm) * dt;
        depth += ext * dt;
        t_prev = t;
    }
    return sum * e;
}

[numthreads(8, 8, 1)]
void cs_sky_lut(uint3 id : SV_DispatchThreadID)
{
    if (id.x < SKY_LUT_W && id.y < SKY_LUT_H)
    {
        float2 uv = (float2(id.xy) + 0.5) / float2(SKY_LUT_W, SKY_LUT_H);
        float3 d = sky_dir(uv);
        float3 p0 = float3(0.0, R_EARTH + VIEW_ALT, 0.0);
        float tg = ground_hit(p0, d);
        float t_end = (tg > 0.0) ? tg : sphere_exit(p0, d, R_TOP);
        float3 col = scatter(p0, d, t_end, g_sun.xyz, sun_irradiance());

        if (g_moon.w > 0.001 && g_moon.y > -0.2)
        {
            col += scatter(p0, d, t_end, g_moon.xyz, moon_irradiance());
        }
        col += night_glow(d);
        u_lut[id.xy] = float4(col, 1.0);
    }
}

/*
 * How high the trees stand against the sky round the camp at a direction's
 * azimuth, as an elevation (radians): about 25 m of forest on a low bank.
 * Ahead it is the far shore, nearer at the sides of the lake; behind and
 * beside the camp, the forest's edge FOREST_BACK away. A smooth stand-in for
 * the treeline the scene draws, enough to say when the sun goes behind it.
 * It must be smooth all the way round: the camera stands just inside the
 * far shore's circle, which passes close behind it, and when that stood
 * for the trees the morning sun stayed hidden until it came round past
 * south at noon, and the daylight jumped on.
 */
float treeline_elevation(float3 d)
{
    float2 h = normalize(d.xz + float2(0.0, -1e-5));
    float2 o = float2(0.0, CAM_Z - LAKE_CZ);
    float b = dot(o, h);
    float c = dot(o, o) - LAKE_R * LAKE_R;
    float dist = max(-b + sqrt(max(b * b - c, 1.0)), FOREST_BACK);
    return (24.0 + WATER_Y - CAM_Y) / dist;
}

/*
 * The light of a source at direction l with irradiance e outside the air, at
 * the lake. It fades as the disc sinks into the treetops: over g_sky.w
 * radians (the CPU makes that deeper for a fast day, so it always takes some
 * seconds), and out before the disc reaches the true horizon, where the
 * planet's shadow would cut off what is left.
 */
float3 light_at_ground(float3 l, float3 e)
{
    float3 p0 = float3(0.0, R_EARTH + VIEW_ALT, 0.0);
    float el = asin(clamp(l.y, -1.0, 1.0));
    float top = treeline_elevation(l);
    float above = smoothstep(-min(g_sky.w, top), 0.006, el - top);
    return e * transmittance_to(p0, l) * above;
}

groupshared float3 s_sum[64][6];

[numthreads(64, 1, 1)]
void cs_sky_aux(uint3 tid : SV_GroupThreadID)
{
    static const int AZ = 32;
    static const int EL = 16;
    static const float3 AXES[6] =
    {
        float3(1.0, 0.0, 0.0), float3(-1.0, 0.0, 0.0), float3(0.0, 1.0, 0.0),
        float3(0.0, -1.0, 0.0), float3(0.0, 0.0, 1.0), float3(0.0, 0.0, -1.0)
    };
    float3 acc[6];
    int i;
    int k;

    [unroll]
    for (k = 0; k < 6; k++)
    {
        acc[k] = 0.0;
    }
    // The upper half of the sky in AZ x EL patches, eight per thread.
    [loop]
    for (i = 0; i < 8; i++)
    {
        uint n = tid.x + 64u * (uint)i;
        uint ia = n % (uint)AZ;
        uint ie = n / (uint)AZ;
        float az = (ia + 0.5) / AZ * TAU;
        float el = (ie + 0.5) / EL * 0.5 * PI;
        float3 d = float3(sin(az) * cos(el), sin(el), -cos(az) * cos(el));
        float d_omega = cos(el) * (0.5 * PI / EL) * (TAU / AZ);
        float3 L = t_lut.SampleLevel(s_linear, sky_uv(d), 0).rgb;
        [unroll]
        for (k = 0; k < 6; k++)
        {
            acc[k] += L * max(dot(AXES[k], d), 0.0) * d_omega;
        }
    }
    [unroll]
    for (k = 0; k < 6; k++)
    {
        s_sum[tid.x][k] = acc[k];
    }
    GroupMemoryBarrierWithGroupSync();

    if (tid.x == 0)
    {
        float3 e[6];
        [unroll]
        for (k = 0; k < 6; k++)
        {
            e[k] = 0.0;
        }
        [loop]
        for (i = 0; i < 64; i++)
        {
            [unroll]
            for (k = 0; k < 6; k++)
            {
                e[k] += s_sum[i][k];
            }
        }
        float3 sun = light_at_ground(g_sun.xyz, sun_irradiance());
        float3 moon = light_at_ground(g_moon.xyz, moon_irradiance());
        // The ground below the horizon, lit by the sky and the sun and moon,
        // returns some of it to surfaces facing down or sideways.
        float3 e_ground = e[2] + sun * max(g_sun.y, 0.0) + moon * max(g_moon.y, 0.0);
        float3 bounce = GROUND_ALBEDO * e_ground;
        e[0] += bounce * 0.5;
        e[1] += bounce * 0.5;
        e[3] += bounce;
        e[4] += bounce * 0.5;
        e[5] += bounce * 0.5;
        [unroll]
        for (k = 0; k < 6; k++)
        {
            u_aux[int2(k, 0)] = float4(e[k], 1.0);
        }
        u_aux[int2(SKY_AUX_SUN, 0)] = float4(sun, 1.0);
        u_aux[int2(SKY_AUX_MOON, 0)] = float4(moon, 1.0);
    }
}
