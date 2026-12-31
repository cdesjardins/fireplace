/*
 * Fireplace - props: the photo-scanned stump, trunk, rocks, ferns and
 * branches, and the spruces, lit by the fire and the sky.
 *
 * Drawn like the 3D people (avatar.hlsl): projected the way the ray tracer
 * casts its rays, lit by the same lighting, writing the scene's linear
 * depth. Every model is drawn instanced: each instance brings where it
 * stands, how it sways in the breeze, the flags of the part being drawn,
 * and which shadow proxies are its own (it does not shadow itself with
 * them). The materials are metal-roughness PBR, as the models come.
 * Foliage (the spruces' sprays, the ferns) is cut out of its cards by its
 * coverage and lit as leaves: the same from both sides, with the sun
 * shining through it.
 */
#include "common.hlsli"
#include "lighting.hlsli"

Texture2D<float4> t_color : register(t5);   // albedo (sRGB), metalness or coverage in alpha
Texture2D<float4> t_normal : register(t6);  // xy = tangent-space normal, z = occlusion, w = roughness
SamplerState s_tex : register(s1);

static const float3 UP_DIR = float3(0.0, 1.0, 0.0);
static const int PART_CUTOUT = 2;
static const int PART_FOLIAGE = 4;
// The breeze blows along the shore, as it carries the sparks (world.cpp).
static const float3 BREEZE = float3(0.95, 0.0, 0.31);

struct vs_in
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float4 tan : TANGENT;                    // w: the bitangent's sign times the vertex's occlusion
    float2 uv : TEXCOORD0;
    float4 world0 : WORLD0;                  // per instance: model to world, 3x4 rows
    float4 world1 : WORLD1;
    float4 world2 : WORLD2;
    float4 params : PARAMS;                  // x = sway (m at the top, full breeze), y = height, z = part flags, w = phase
    float4 own : OWN;                        // x = the first of its shadow proxies, y = how many
};

struct vs_out
{
    float4 pos : SV_Position;
    float3 wpos : TEXCOORD0;
    float3 nrm : TEXCOORD1;
    float4 tan : TEXCOORD2;
    float2 uv : TEXCOORD3;
    nointerpolation int flags : TEXCOORD4;
    nointerpolation int2 own : TEXCOORD5;
};

struct ps_out
{
    float4 color : SV_Target;
};

vs_out vs_prop(vs_in i)
{
    vs_out o;
    float3x4 m = float3x4(i.world0, i.world1, i.world2);
    int flags = (int)i.params.z;
    float3 mp = i.pos;
    float3 lean = 0.0;

    // The breeze: the tree leans, more the higher up, swaying slowly; its
    // twigs and fronds flutter on their own, more the further out they reach.
    if (i.params.x > 0.0)
    {
        float t = g_res.z;
        float wind = g_light.w;
        float h = saturate(mp.y / max(i.params.y, 0.1));
        float sway = 0.55 + 0.3 * sin(t * 0.8 + i.params.w) + 0.15 * sin(t * 2.1 + i.params.w * 1.7);
        lean = BREEZE * (i.params.x * wind * h * h * sway);
        if ((flags & PART_FOLIAGE) != 0)
        {
            float reach = saturate(length(mp.xz) / 0.6);
            float flutter = 0.012 * wind * reach * sin(t * 4.3 + dot(mp, float3(5.1, 3.7, 4.3)));
            mp += float3(flutter, flutter * 0.5, flutter * 0.6);
        }
    }
    float3 p = mul(m, float4(mp, 1.0)) + lean;
    float3 v = p - g_cam.xyz;
    float z = -v.z;

    // pixel = principal point + focal * (x, -y) / depth, as camera_ray() inverts.
    float2 pix = float2(g_proj.y * z + g_proj.x * v.x, g_proj.z * z - g_proj.x * v.y);
    o.pos = float4(2.0 * pix.x / g_res.x - z, z - 2.0 * pix.y / g_res.y, z - DEPTH_NEAR, z);
    o.wpos = p;
    // The matrix is a turn times a scale along the model's axes, M = R S, so
    // the normal's inverse transpose R S^-1 is M S^-2: divide by the
    // columns' squared lengths.
    float3x3 r = (float3x3)m;
    float3x3 cols = transpose(r);
    float3 s2 = float3(dot(cols[0], cols[0]), dot(cols[1], cols[1]), dot(cols[2], cols[2]));
    o.nrm = mul(r, i.nrm / s2);
    o.tan = float4(mul(r, i.tan.xyz), i.tan.w);
    o.uv = i.uv;
    o.flags = flags;
    o.own = int2(i.own.xy);
    return o;
}

/*
 * What a shiny surface at p sees in direction r: the sky above, the
 * fire-lit ground below.
 */
float3 reflected_world(float3 p, float3 r, float3 total)
{
    float3 sky = sky_lut(normalize(float3(r.x, max(r.y, 0.02), r.z)));
    float3 ground = fire_bounce(p, -r, total) + sky_ambient(UP_DIR) * (0.1 * g_light.z / PI);
    return lerp(ground, sky * g_light.z, smoothstep(-0.1, 0.1, r.y));
}

/*
 * Cut the needles and fronds out of their cards. Smaller mips average the
 * coverage away, so it is raised there to keep the twigs as full. The
 * depth pre-pass and the lit pass cut out exactly the same.
 */
void cut_out(float2 uv, float coverage)
{
    float lod = t_color.CalculateLevelOfDetail(s_tex, uv);
    clip(coverage * (1.0 + 0.25 * max(lod, 0.0)) - 0.5);
}

/*
 * The depth pre-pass: the props' depth alone, so the lit pass, testing for
 * equal depth, shades each pixel once however many cards of a crown
 * overlap there.
 */
void ps_prop_depth(vs_out i)
{
    if ((i.flags & PART_CUTOUT) != 0)
    {
        cut_out(i.uv, t_color.Sample(s_tex, i.uv).a);
    }
}

ps_out ps_prop(vs_out i, bool front : SV_IsFrontFace)
{
    ps_out o;
    bool cutout = (i.flags & PART_CUTOUT) != 0;
    bool foliage = (i.flags & PART_FOLIAGE) != 0;
    float4 cm = t_color.Sample(s_tex, i.uv);
    float4 nm = t_normal.Sample(s_tex, i.uv);
    float metal = cutout ? 0.0 : cm.a;

    if (cutout)
    {
        cut_out(i.uv, cm.a);
    }

    float3 albedo = cm.rgb;
    // Needles are waxy but tiny and every way about: no sharp highlight
    // survives, and a strong sheen turns a dark spruce frosty in the sun.
    float rough = clamp(nm.w, foliage ? 0.85 : 0.05, 1.0);
    // Foliage keeps its normals, bent out of the crown, on both faces.
    float3 N = normalize(i.nrm);
    if (!front && !foliage)
    {
        N = -N;
    }
    float3 T = i.tan.xyz - N * dot(N, i.tan.xyz);
    T = (dot(T, T) > 1e-8) ? normalize(T) : float3(1.0, 0.0, 0.0);
    float3 B = cross(N, T) * sign(i.tan.w);
    float2 nxy = (nm.xy * 2.0 - 1.0) * (foliage ? 0.5 : 1.0);
    float3 n = normalize(T * nxy.x + B * nxy.y + N * sqrt(saturate(1.0 - dot(nxy, nxy))));
    float3 v = normalize(g_cam.xyz - i.wpos);
    float ndv = saturate(dot(n, v));

    // Occlusion: the model's own, the vertex's (deep in a crown), and the
    // ground darkening its foot. Deep in a crown the needles shade the
    // sun as they do the sky.
    float occ_vertex = abs(i.tan.w);
    float feet = lerp(0.55, 1.0, saturate(i.wpos.y / 0.06));
    float ao = nm.z * occ_vertex * feet;
    float sky_vis = saturate(occ_vertex * 1.5 - 0.2);

    // Blinn-Phong exponent for the GGX-style roughness the textures hold.
    float a = rough * rough;
    float gloss = clamp(2.0 / (a * a) - 2.0, 2.0, 3000.0);

    float3 diffuse;
    float3 spec;
    s_own_proxies = i.own;
    outdoor_lighting(i.wpos, n, v, foliage ? 0.5 : 0.0, gloss, ao, sky_vis, CAST_ALL, diffuse, spec);

    // Fresnel (Schlick): metals reflect their own colour; anything shows
    // its surroundings at a grazing angle, less so when it is rough.
    float3 f0 = lerp(0.04, albedo, metal);
    float3 fres = f0 + (max(1.0 - rough, f0) - f0) * pow(1.0 - ndv, 5.0);
    float3 env = reflected_world(i.wpos, reflect(-v, n), fire_total()) * ao * (1.0 - rough * 0.7);

    float3 col = albedo * (1.0 - metal) * diffuse + fres * (env + spec) * (foliage ? 0.35 : 1.0);
    if (foliage && g_sun.y > 0.0)
    {
        // The sun through the needles: brightest looking towards it.
        float through = 0.6 * pow(saturate(dot(-v, g_sun.xyz)), 3.0) + 0.15 * saturate(dot(-n, g_sun.xyz));
        float lit = sky_vis * sky_light_visibility(i.wpos, g_sun.xyz, CAST_ALL);
        col += albedo * sun_light() * (g_light.z / PI) * (through * lit);
    }
    o.color = float4(col, 1.0);
    return o;
}
