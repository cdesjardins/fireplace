/*
 * Fireplace - the 3D people: a skinned mesh lit by the fire.
 *
 * The vertex shader skins the bind-pose vertex (blend shapes already
 * applied on the CPU) with up to four bones and projects it the way the
 * ray tracer casts its rays. The pixel shader lights the textured surface
 * with the same lighting as everything else, adds the fire's rim
 * light, and writes the scene's linear depth.
 */
#include "common.hlsli"
#include "lighting.hlsli"

cbuffer avatar_bones : register(b1)
{
    float4 g_bones[AVATAR_MAX_BONES * 3];    // 3x4 rows per bone
};

cbuffer avatar_draw : register(b2)
{
    float4 g_draw;                           // x = pass (0 opaque, 1 alpha-cut core, 2 soft edge), y = submesh flags
};

Texture2D<float4> t_color : register(t5);
Texture2D<float4> t_normal : register(t6);  // xy = tangent-space normal, z = specular strength
SamplerState s_tex : register(s1);

#define SUBMESH_HEAD 2

struct vs_in
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float4 tan : TANGENT;
    float2 uv : TEXCOORD0;
    uint4 bones : BLENDINDICES;
    float4 weights : BLENDWEIGHT;
};

struct vs_out
{
    float4 pos : SV_Position;
    float3 wpos : TEXCOORD0;
    float3 nrm : TEXCOORD1;
    float4 tan : TEXCOORD2;
    float2 uv : TEXCOORD3;
};

struct ps_out
{
    float4 color : SV_Target;
};

float3x4 bone(uint i)
{
    return float3x4(g_bones[i * 3], g_bones[i * 3 + 1], g_bones[i * 3 + 2]);
}

vs_out vs_avatar(vs_in i)
{
    vs_out o;
    float3x4 m = bone(i.bones.x) * i.weights.x + bone(i.bones.y) * i.weights.y +
                 bone(i.bones.z) * i.weights.z + bone(i.bones.w) * i.weights.w;
    float3 p = mul(m, float4(i.pos, 1.0));
    float3 v = p - g_cam.xyz;
    float z = -v.z;

    // pixel = principal point + focal * (x, -y) / depth, as camera_ray() inverts.
    float2 pix = float2(g_proj.y * z + g_proj.x * v.x, g_proj.z * z - g_proj.x * v.y);
    o.pos = float4(2.0 * pix.x / g_res.x - z, z - 2.0 * pix.y / g_res.y, z - DEPTH_NEAR, z);
    o.wpos = p;
    o.nrm = mul((float3x3)m, i.nrm);
    o.tan = float4(mul((float3x3)m, i.tan.xyz), i.tan.w);
    o.uv = i.uv;
    return o;
}

ps_out ps_avatar(vs_out i, bool front : SV_IsFrontFace)
{
    ps_out o;
    float stage = g_draw.x;
    bool head = (((uint)g_draw.y) & SUBMESH_HEAD) != 0;
    float4 albedo = t_color.Sample(s_tex, i.uv);
    float4 nm = t_normal.Sample(s_tex, i.uv);

    if (stage == 1.0)
    {
        clip(albedo.a - 0.5);
    }
    else if (stage == 2.0)
    {
        clip(0.5 - albedo.a);
        clip(albedo.a - 0.02);
    }

    float3 N = normalize(i.nrm);
    if (!front)
    {
        N = -N;
    }
    float3 T = i.tan.xyz - N * dot(N, i.tan.xyz);
    T = (dot(T, T) > 1e-8) ? normalize(T) : float3(1.0, 0.0, 0.0);
    float3 B = cross(N, T) * i.tan.w;
    float2 nxy = nm.xy * 2.0 - 1.0;
    float3 n = normalize(T * nxy.x + B * nxy.y + N * sqrt(saturate(1.0 - dot(nxy, nxy))));
    float3 v = normalize(g_cam.xyz - i.wpos);

    // The specular map tells skin, cloth, eyes and teeth apart.
    float shine = nm.z;
    float wrap = head ? 0.45 : 0.3;
    float gloss = lerp(10.0, 70.0, shine);
    float spec_k = shine * 0.5;

    float3 diffuse;
    float3 spec;
    scene_lighting(i.wpos, n, v, wrap, gloss, 1.0, CAST_PROPS, diffuse, spec);

    // Rim light from the flames behind the figure.
    float3 to_fire = normalize(float3(0.0, 0.6, FIRE_Z) - i.wpos);
    float fres = pow(1.0 - saturate(dot(n, v)), 3.0);
    float3 rim = fire_total() * g_light.x * 0.10 * fres * saturate(dot(n, to_fire) + 0.35);

    float3 col = albedo.rgb * diffuse + spec * spec_k + rim * (albedo.rgb * 0.7 + 0.05);
    float alpha = (stage == 2.0) ? saturate(albedo.a * 2.0) : 1.0;
    o.color = float4(col * alpha, alpha);
    return o;
}
