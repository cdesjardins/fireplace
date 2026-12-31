/*
 * Fireplace - particles: sparks (additive streaks stretched along their
 * motion), and puffs of smoke, ash and less innocent gases plus the odd
 * heart (alpha blended). The CPU simulates them; each one becomes a
 * camera-facing quad, depth-tested against the scene.
 */
#include "common.hlsli"

struct particle
{
    float4 pos;     // xyz world position, w = size (m)
    float4 vel;     // xyz velocity (m/s), w = kind
    float4 color;   // rgb (HDR for sparks), a = opacity
    float4 extra;   // x = seed, y = age 0..1
};

StructuredBuffer<particle> t_particles : register(t4);

cbuffer particle_constants : register(b1)
{
    float4 g_draw;   // x = first particle of this draw
};

#define KIND_SPARK 0
#define KIND_PUFF 1
#define KIND_HEART 2

struct vs_out
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    float3 info : TEXCOORD1;   // x = kind, y = seed, z = age
};

float2 project(float3 p, out float dist)
{
    float3 rel = p - g_cam.xyz;
    float z = max(-rel.z, 0.05);
    dist = length(rel);
    return float2(g_proj.y + g_proj.x * rel.x / z, g_proj.z - g_proj.x * rel.y / z);
}

vs_out vs_particle(uint id : SV_VertexID)
{
    static const float2 corners[6] =
    {
        float2(-1.0, -1.0), float2(1.0, -1.0), float2(-1.0, 1.0),
        float2(-1.0, 1.0), float2(1.0, -1.0), float2(1.0, 1.0)
    };
    vs_out o;
    particle q = t_particles[(uint)g_draw.x + id / 6];
    float2 c = corners[id % 6];
    float dist;
    float2 centre = project(q.pos.xyz, dist);
    float z = max(g_cam.z - q.pos.z, 0.05);
    float size_px = g_proj.x * q.pos.w / z;
    int kind = (int)q.vel.w;
    float2 offset;

    if (kind == KIND_SPARK)
    {
        // A streak: as long as the spark moves in a 30th of a second, at least round.
        float d2;
        float2 tail = project(q.pos.xyz - q.vel.xyz * (1.0 / 30.0), d2);
        float2 axis = centre - tail;
        float len = length(axis);
        float2 dir = (len > 1e-3) ? axis / len : float2(1.0, 0.0);
        float2 across = float2(-dir.y, dir.x);
        float half_len = 0.5 * len + size_px;
        float2 mid = (centre + tail) * 0.5;
        offset = dir * c.x * half_len + across * c.y * max(size_px, 1.0);
        centre = mid;
        o.uv = float2(c.x * half_len / max(half_len - size_px, 1e-3), c.y);
        o.uv.x = c.x * (half_len / max(size_px, 1.0));
        o.info = float3(kind, half_len / max(size_px, 1.0), 0.0);
    }
    else
    {
        offset = c * size_px;
        o.uv = c;
        o.info = float3(kind, q.extra.x, q.extra.y);
    }

    float2 pix = centre + offset;
    float2 ndc = pix / g_res.xy * float2(2.0, -2.0) + float2(-1.0, 1.0);
    o.pos = float4(ndc, depth_of(z), 1.0);
    o.color = q.color;
    return o;
}

float4 ps_particle(vs_out input) : SV_Target
{
    int kind = (int)input.info.x;
    float4 result = 0.0;

    if (kind == KIND_SPARK)
    {
        // Capsule-shaped glow along the streak.
        float half_len = input.info.y;
        float x = max(abs(input.uv.x) - (half_len - 1.0), 0.0);
        float r2 = x * x + input.uv.y * input.uv.y;
        float g = exp(-r2 * 2.5);
        result = float4(input.color.rgb * g * input.color.a, 0.0);
    }
    else if (kind == KIND_PUFF)
    {
        // A soft, lumpy puff that thins out as it spreads.
        float r = length(input.uv);
        float seed = input.info.y;
        float n = vnoise2(input.uv * 2.2 + seed * 17.0 + input.info.z * 1.5);
        n += 0.5 * vnoise2(input.uv * 5.0 - seed * 9.0);
        float a = smoothstep(1.0, 0.25, r + (n - 0.7) * 0.45) * input.color.a;
        result = float4(input.color.rgb * a, a);
    }
    else
    {
        // A heart.
        float2 q = input.uv * float2(1.0, -1.0) * 1.15 + float2(0.0, 0.25);
        q.x = abs(q.x);
        float d;
        if (q.y + q.x > 1.0)
        {
            d = sqrt(dot(q - float2(0.25, 0.75), q - float2(0.25, 0.75))) - sqrt(2.0) / 4.0;
        }
        else
        {
            float2 a = q - float2(0.0, 1.0);
            float2 b = q - 0.5 * max(q.x + q.y, 0.0);
            d = sqrt(min(dot(a, a), dot(b, b))) * sign(q.x - q.y);
        }
        float fill = smoothstep(0.03, -0.03, d);
        float shine = smoothstep(0.25, 0.0, length(input.uv - float2(-0.3, -0.3))) * 0.6;
        float a = fill * input.color.a;
        result = float4((input.color.rgb + shine) * a, a);
    }
    return result;
}
