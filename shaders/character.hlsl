/*
 * Fireplace - the figures drawn with distance primitives: what a visitor
 * carries (or a stand-in visitor), and the dogs at night.
 *
 * A figure is a list of signed-distance primitives (tapered capsules,
 * ellipsoids and cylinders) that the CPU poses every frame: body, face,
 * hair, clothes and any logs they carry, or a dog's body, head and legs.
 * This pass draws a quad over the figure's screen rectangle and
 * sphere-traces the smooth union of the primitives, skipping groups (head,
 * torso, each limb) whose bounding sphere is further away than what has
 * been found so far. Each figure is its own draw, over its own rectangle.
 *
 * They are lit by the same lights as the scene, with softer wrap
 * lighting on skin, a rim light from the flames behind them and SDF ambient
 * occlusion. Edges are anti-aliased from the closest miss distance.
 */
#include "lighting.hlsli"

struct prim
{
    float4 a;      // cone/cylinder: end a, radius a. ellipsoid: centre
    float4 b;      // cone/cylinder: end b, radius b. ellipsoid: radii
    float4 ax;     // ellipsoid: local x axis. cone: a reference perpendicular. w = blend radius
    float4 ay;     // ellipsoid: local y axis. w = type
    float4 az;     // ellipsoid: local z axis. w = material
    float4 color;  // albedo, w = pattern
    float4 color2; // second colour, w = pattern parameter
    float4 cut;    // keep the side where dot(p, xyz) <= w; xyz = 0 disables
};

StructuredBuffer<prim> t_prims : register(t3);

cbuffer char_constants : register(b1)
{
    float4 g_box;                    // screen rectangle (x0, y0, x1, y1) in pixels
    float4 g_info;                   // x = primitive count, y = group count
    float4 g_bound;                  // bounding sphere of the whole figure
    float4 g_groups[MAX_GROUPS];     // bounding sphere of each group
    float4 g_ranges[MAX_GROUPS];     // x = first primitive, y = count
};

#define T_CONE 0
#define T_ELLIPSOID 1
#define T_CYLINDER 2
#define T_QUARTER 3     // a split log: the cylinder a-b cut by two half-spaces through its axis (ay, az inward)

#define MAT_SKIN 0
#define MAT_CLOTH 1
#define MAT_HAIR 2
#define MAT_EYE 3
#define MAT_PUPIL 4
#define MAT_WOOD 5
#define MAT_SATIN 6
#define MAT_MOUTH 7
#define MAT_LIPS 8
#define MAT_LEATHER 9
#define MAT_METAL 10
#define MAT_FUR 11

struct vs_out
{
    float4 pos : SV_Position;
};

struct ps_out
{
    float4 color : SV_Target0;
    float depth : SV_Depth;
};

vs_out vs_char(uint id : SV_VertexID)
{
    vs_out o;
    float2 corner = float2(id & 1, (id >> 1) & 1);
    float2 pix = lerp(g_box.xy, g_box.zw, corner);
    float2 ndc = pix / g_res.xy * float2(2.0, -2.0) + float2(-1.0, 1.0);
    o.pos = float4(ndc, 0.0, 1.0);
    return o;
}

// ------------------------------------------------------------ distances

float sd_round_cone(float3 p, float3 a, float3 b, float r1, float r2)
{
    float3 ba = b - a;
    float l2 = max(dot(ba, ba), 1e-8);
    float rr = r1 - r2;
    float a2 = l2 - rr * rr;
    float il2 = 1.0 / l2;
    float3 pa = p - a;
    float y = dot(pa, ba);
    float z = y - l2;
    float3 xv = pa * l2 - ba * y;
    float x2 = dot(xv, xv);
    float y2 = y * y * l2;
    float z2 = z * z * l2;
    float k = sign(rr) * rr * rr * x2;
    float d;

    if (sign(z) * a2 * z2 > k)
    {
        d = sqrt(x2 + z2) * il2 - r2;
    }
    else if (sign(y) * a2 * y2 < k)
    {
        d = sqrt(x2 + y2) * il2 - r1;
    }
    else
    {
        d = (sqrt(x2 * a2 * il2) + y * rr) * il2 - r1;
    }
    return d;
}

float sd_ellipsoid(float3 p, float3 r)
{
    float k0 = length(p / r);
    float k1 = length(p / (r * r));
    return k0 * (k0 - 1.0) / max(k1, 1e-6);
}

float sd_cylinder(float3 p, float3 a, float3 b, float r)
{
    float3 ba = b - a;
    float3 pa = p - a;
    float baba = dot(ba, ba);
    float paba = dot(pa, ba);
    float x = length(pa * baba - ba * paba) - r * baba;
    float y = abs(paba - baba * 0.5) - baba * 0.5;
    float x2 = x * x;
    float y2 = y * y * baba;
    float d = (max(x, y) < 0.0) ? -min(x2, y2) : (((x > 0.0) ? x2 : 0.0) + ((y > 0.0) ? y2 : 0.0));
    return sign(d) * sqrt(abs(d)) / baba;
}

float prim_dist(prim q, float3 p)
{
    int type = (int)q.ay.w;
    float d;

    if (type == T_ELLIPSOID)
    {
        float3 l = p - q.a.xyz;
        float3 lp = float3(dot(l, q.ax.xyz), dot(l, q.ay.xyz), dot(l, q.az.xyz));
        d = sd_ellipsoid(lp, q.b.xyz);
    }
    else if (type == T_CYLINDER)
    {
        d = sd_cylinder(p, q.a.xyz, q.b.xyz, q.a.w - 0.006) - 0.006;
    }
    else if (type == T_QUARTER)
    {
        // Split from a round: its cylinder (round the pith) cut by the two
        // split faces, which meet along the pith (scene.hlsl, log_shape).
        float3 l = p - q.a.xyz;
        d = sd_cylinder(p, q.a.xyz, q.b.xyz, q.a.w - 0.004) - 0.004;
        d = max(d, max(-dot(l, q.ay.xyz), -dot(l, q.az.xyz)));
    }
    else
    {
        d = sd_round_cone(p, q.a.xyz, q.b.xyz, q.a.w, q.b.w);
    }
    if (dot(q.cut.xyz, q.cut.xyz) > 0.0)
    {
        d = max(d, dot(p, q.cut.xyz) - q.cut.w);
    }
    return d;
}

float smin(float a, float b, float k)
{
    float d = min(a, b);

    if (k > 1e-5)
    {
        float h = max(k - abs(a - b), 0.0) / k;
        d -= h * h * k * 0.25;
    }
    return d;
}

/*
 * Distance to the figure, from the groups in mask. A group whose bounding
 * sphere is further away than the surface found so far is skipped; its sphere
 * distance still bounds the result, but is kept apart so it never takes part
 * in the smooth blending.
 */
float map_groups(float3 p, uint mask)
{
    float dr = 1e5;
    float db = 1e5;
    int groups = (int)g_info.y;
    int g;
    int i;

    [loop]
    for (g = 0; g < groups; g++)
    {
        // Groups outside the mask are not on this ray at all.
        if (((mask >> g) & 1u) != 0u)
        {
            float4 s = g_groups[g];
            float dg = length(p - s.xyz) - s.w;
            if (dg < dr + 0.03)
            {
                int first = (int)g_ranges[g].x;
                int count = (int)g_ranges[g].y;
                [loop]
                for (i = first; i < first + count; i++)
                {
                    prim q = t_prims[i];
                    dr = smin(dr, prim_dist(q, p), q.ax.w);
                }
            }
            else
            {
                db = min(db, dg);
            }
        }
    }
    return min(dr, db);
}

float map(float3 p)
{
    return map_groups(p, 0xffu);
}

float3 calc_normal(float3 p, float t)
{
    float e = max(0.0004, t * 0.0002);
    float2 k = float2(1.0, -1.0);
    return normalize(k.xyy * map(p + k.xyy * e) + k.yyx * map(p + k.yyx * e) +
                     k.yxy * map(p + k.yxy * e) + k.xxx * map(p + k.xxx * e));
}

float calc_ao(float3 p, float3 n)
{
    float occ = 0.0;
    float w = 1.0;
    int i;

    [unroll]
    for (i = 1; i <= 3; i++)
    {
        float h = 0.012 * i * i;
        occ += w * (h - map(p + n * h));
        w *= 0.6;
    }
    return saturate(1.0 - occ * 6.0);
}

// ------------------------------------------------------------ materials

/* Local coordinates of p for patterns: xyz in metres, w = position along (0..1 cone, -1..1 ellipsoid). */
float4 prim_local(prim q, float3 p)
{
    int type = (int)q.ay.w;
    float4 r;

    if (type == T_ELLIPSOID)
    {
        float3 l = p - q.a.xyz;
        float3 lp = float3(dot(l, q.ax.xyz), dot(l, q.ay.xyz), dot(l, q.az.xyz));
        r = float4(lp, lp.y / q.b.y);
    }
    else
    {
        float3 ba = q.b.xyz - q.a.xyz;
        float len = max(length(ba), 1e-5);
        float3 dir = ba / len;
        float3 l = p - q.a.xyz;
        float3 side = q.ax.xyz;
        float3 third = cross(dir, side);
        r = float4(dot(l, side), dot(l, dir), dot(l, third), saturate(dot(l, dir) / len));
    }
    return r;
}

float3 prim_color(prim q, float3 p)
{
    int pattern = (int)q.color.w;
    float3 c = q.color.rgb;
    float3 c2 = q.color2.rgb;
    float param = q.color2.w;
    float4 l = prim_local(q, p);

    if (pattern == 1)
    {
        // Split along the primitive: sleeves, shorts, socks.
        c = (l.w > param) ? c2 : c;
    }
    else if (pattern == 2)
    {
        // Plaid: broad dark bands and thin light lines both ways.
        float2 g = frac(float2(l.x + l.z * 0.8, l.y) / param);
        float bands = max(step(g.x, 0.32), step(g.y, 0.32));
        float both = step(g.x, 0.32) * step(g.y, 0.32);
        float thin = max(step(abs(g.x - 0.66), 0.04), step(abs(g.y - 0.66), 0.04));
        c = lerp(c, c2, bands * 0.55 + both * 0.35);
        c = lerp(c, float3(0.75, 0.70, 0.55), thin * 0.5);
    }
    else if (pattern == 3)
    {
        // Stripes around the primitive.
        c = lerp(c, c2, step(0.5, frac(l.w * param)));
    }
    else if (pattern == 4)
    {
        // A band (belt, bra band) around position param.
        c = (abs(l.w - param) < 0.07) ? c2 : c;
    }
    else if (pattern == 5)
    {
        // Below position param in colour 2 (pants on the hips).
        c = (l.w < param) ? c2 : c;
    }
    else if (pattern == 6)
    {
        // Polka dots.
        float2 g = frac(float2(l.x + l.z, l.y) / param) - 0.5;
        c = lerp(c, c2, step(length(g), 0.22));
    }
    else if (pattern == 7)
    {
        // A carried log: bark round it, bare wood (colour 2) at its ends and
        // on a quarter's split faces, which are nearer its axis (the pith).
        float rad = length(float2(l.x, l.z));
        float n = vnoise2(float2(l.y * 18.0, (l.x + l.z) * 50.0));
        float wood = max(step(0.49, abs(l.w - 0.5)), step(rad, q.a.w - 0.008));
        c = c * (0.65 + 0.6 * n);
        c = lerp(c, c2 * (0.85 + 0.3 * vnoise2(float2(l.y * 40.0, rad * 400.0))), wood);
    }
    return c;
}

/* Colour and material at p: the closest primitive, blended into the second over its blend radius. */
void material_at(float3 p, out float3 albedo, out int mat)
{
    int groups = (int)g_info.y;
    float d1 = 1e5;
    float d2 = 1e5;
    int i1 = 0;
    int i2 = 0;
    int g;
    int i;

    // Only groups near p can hold the closest two primitives.
    [loop]
    for (g = 0; g < groups; g++)
    {
        float4 s = g_groups[g];
        if (length(p - s.xyz) - s.w < 0.06)
        {
            int first = (int)g_ranges[g].x;
            int count = (int)g_ranges[g].y;
            [loop]
            for (i = first; i < first + count; i++)
            {
                float d = prim_dist(t_prims[i], p);
                if (d < d1)
                {
                    d2 = d1;
                    i2 = i1;
                    d1 = d;
                    i1 = i;
                }
                else if (d < d2)
                {
                    d2 = d;
                    i2 = i;
                }
            }
        }
    }
    prim q1 = t_prims[i1];
    prim q2 = t_prims[i2];
    // The shapes blend over the full blend radius, but colours only over a
    // fraction of it, or edges of clothing smear into a fog.
    float k = max(0.3 * max(q1.ax.w, q2.ax.w), 0.0015);
    float w2 = 0.5 * (1.0 - smoothstep(0.0, k, d2 - d1));
    if (q1.az.w != q2.az.w)
    {
        // Different materials (hairline, cuff, waistband): a crisp seam.
        w2 = 0.5 * (1.0 - smoothstep(0.0, 0.0015, d2 - d1));
    }
    albedo = lerp(prim_color(q1, p), prim_color(q2, p), w2);
    mat = (int)q1.az.w;
}

// ----------------------------------------------------------------- main

float3 shade(float3 p, float3 rd, float t)
{
    float3 n = calc_normal(p, t);
    float3 v = -rd;
    float3 albedo;
    int mat;
    material_at(p, albedo, mat);
    float ao = calc_ao(p, n);

    float wrap = 0.15;
    float gloss = 16.0;
    float spec_k = 0.03;
    if (mat == MAT_SKIN)
    {
        wrap = 0.45;
        gloss = 24.0;
        spec_k = 0.07;
    }
    else if (mat == MAT_HAIR)
    {
        gloss = 30.0;
        spec_k = 0.12;
    }
    else if (mat == MAT_EYE)
    {
        gloss = 90.0;
        spec_k = 0.6;
        wrap = 0.5;
    }
    else if (mat == MAT_PUPIL)
    {
        gloss = 200.0;
        spec_k = 1.6;
    }
    else if (mat == MAT_SATIN)
    {
        gloss = 40.0;
        spec_k = 0.35;
    }
    else if (mat == MAT_LIPS)
    {
        gloss = 50.0;
        spec_k = 0.25;
        wrap = 0.4;
    }
    else if (mat == MAT_LEATHER)
    {
        gloss = 30.0;
        spec_k = 0.25;
    }
    else if (mat == MAT_METAL)
    {
        gloss = 60.0;
        spec_k = 0.8;
    }
    else if (mat == MAT_MOUTH)
    {
        spec_k = 0.0;
    }
    else if (mat == MAT_FUR)
    {
        // Short fur: a soft terminator and almost no sheen.
        wrap = 0.35;
        gloss = 8.0;
        spec_k = 0.03;
    }

    float3 diffuse;
    float3 spec;
    scene_lighting(p, n, v, wrap, gloss, 1.0, CAST_PROPS, diffuse, spec);

    // Rim light from the flames behind the figure.
    float3 to_fire = normalize(float3(0.0, 0.6, FIRE_Z) - p);
    float fres = pow(1.0 - saturate(dot(n, v)), 3.0);
    float3 rim = fire_total() * g_light.x * 0.10 * fres * saturate(dot(n, to_fire) + 0.35);
    if (mat == MAT_SKIN)
    {
        // A touch of warm subsurface glow where the fire shines through thin skin.
        rim *= float3(1.2, 0.8, 0.6);
    }
    else if (mat == MAT_FUR)
    {
        // Fur scatters the firelight behind it forward, all round the outline
        // that faces the fire: at night that rim is most of a dog. It falls
        // off with the distance from the fire as its light does.
        float2 o = p.xz - float2(PIT_X, PIT_Z);
        float reach = 1.0 / (1.0 + 0.25 * dot(o, o));
        rim = fire_total() * g_light.x * 0.10 * pow(1.0 - saturate(dot(n, v)), 2.0) * saturate(dot(n, to_fire) + 0.6) *
              (8.0 * reach);
    }

    float3 col = albedo * diffuse * ao + spec * spec_k * ao + rim * (albedo * 0.7 + 0.08);
    if (mat == MAT_MOUTH)
    {
        col = albedo * diffuse * 0.4;
    }
    return col;
}

ps_out ps_char(vs_out input)
{
    float2 pix = input.pos.xy;
    float3 ro = g_cam.xyz;
    float3 rd = camera_ray(pix);
    float pixel_angle = 1.0 / g_proj.x;
    ps_out o;

    // Which groups (head, torso, limbs, logs) this ray passes through, and
    // the stretch of the ray inside any of them. Most of the figure's
    // rectangle is empty or crosses only a limb or two, so this saves most
    // of the work of marching.
    float alpha = 0.0;
    float t_hit = 0.0;
    float3 col = 0.0;
    uint mask = 0u;
    float t0 = 1e5;
    float t1 = 0.0;
    int groups = (int)g_info.y;
    int g;

    [loop]
    for (g = 0; g < groups; g++)
    {
        float4 s = g_groups[g];
        float3 oc = ro - s.xyz;
        float b = dot(oc, rd);
        float h = b * b - (dot(oc, oc) - s.w * s.w);
        if (h > 0.0)
        {
            h = sqrt(h);
            if (-b + h > 0.05)
            {
                mask |= 1u << g;
                t0 = min(t0, max(-b - h, 0.05));
                t1 = max(t1, -b + h);
            }
        }
    }

    if (mask != 0u)
    {
        float t = t0;
        float best = 1e5;
        float t_best = t0;
        bool hit = false;
        int i = 0;

        [loop]
        while (i < 160 && !hit && t < t1)
        {
            float d = map_groups(ro + rd * t, mask);
            float ratio = d / (t * pixel_angle);
            if (ratio < best)
            {
                best = ratio;
                t_best = t;
            }
            if (d < t * pixel_angle * 0.4)
            {
                hit = true;
            }
            else
            {
                t += d * 0.95;
            }
            i++;
        }

        if (hit)
        {
            alpha = 1.0;
            t_hit = t;
        }
        else if (best < 1.0)
        {
            // Just missed: shade the closest point and let it cover part of the pixel.
            alpha = saturate(0.5 * (1.0 - best));
            t_hit = t_best;
        }
        if (alpha > 0.0)
        {
            col = shade(ro + rd * t_hit, rd, t_hit);
        }
    }

    if (alpha <= 0.002)
    {
        discard;
    }
    o.color = float4(col * alpha, alpha);
    o.depth = depth_of(t_hit * -rd.z);
    return o;
}
