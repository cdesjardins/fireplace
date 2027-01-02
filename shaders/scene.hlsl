/*
 * Fireplace - scene pass: a campfire on a lakeshore.
 *
 * Ray-traces the near shore analytically: the ground (flat round the fire
 * pit, then a bank down into the water), the ash bowl in the pit, the ring
 * of field stones (sphere-traced shapes, egg-shaped to blocky, with facets
 * and a relief of noise), the burning logs, the lake (rippled, reflecting
 * the far shore and the sky, over a lake bed seen through the shallows),
 * and the flames, sampled from the fire simulation on a plane through the
 * pit. Beyond the water a forest of conifers stands along the far shore,
 * with hills and mountains behind it, under the sky of sky.hlsli. Writes
 * HDR colour and the hit distance as depth, so the visitors and the sparks
 * drawn afterwards are hidden correctly.
 *
 * The ground, the stones and the bark are photo-scanned materials
 * (tools/room.py). A ray tracer has no triangles to take texture gradients
 * from, so each pixel works out where its neighbours' rays meet the
 * surface's tangent plane and samples with those gradients. The far shore
 * is procedural: at 400 m a tree is a silhouette and a colour.
 *
 * Light comes from the fire, as two grids of lights the simulation sums its
 * flames into (a fine one for the pit, a wide one for the shore, shaded by
 * the ring of stones), and from the sun, the moon and the sky.
 */
#include "lighting.hlsli"

Texture2D<float4> t_fire : register(t0);

// The photo materials (see render_room.cpp): colour (sRGB, roughness in
// alpha), then normal (xy, occlusion in z).
Texture2D<float4> t_grass_c : register(t10);
Texture2D<float4> t_grass_n : register(t11);
Texture2D<float4> t_earth_c : register(t12);
Texture2D<float4> t_earth_n : register(t13);
Texture2D<float4> t_burnt_c : register(t14);
Texture2D<float4> t_burnt_n : register(t15);
Texture2D<float4> t_pebbles_c : register(t16);
Texture2D<float4> t_pebbles_n : register(t17);
Texture2D<float4> t_rock_dark_c : register(t18);
Texture2D<float4> t_rock_dark_n : register(t19);
Texture2D<float4> t_rock_pale_c : register(t20);
Texture2D<float4> t_rock_pale_n : register(t21);
Texture2D<float4> t_oak_c : register(t22);
Texture2D<float4> t_oak_n : register(t23);
Texture2D<float4> t_pine_c : register(t24);
Texture2D<float4> t_pine_n : register(t25);
SamplerState s_aniso : register(s1);

// Metres per repeat of each photo.
static const float GROUND_SIZE = 2.0;
static const float ROCK_SIZE = 0.9;
static const float BARK_SIZE = 1.0;
static const float3 UP = float3(0.0, 1.0, 0.0);
static const float FAR = 1.0e5;

// Directions of the rays through the next pixel right and the next pixel
// down, set once per pixel by ps_scene.
static float3 s_rd_x;
static float3 s_rd_y;

struct vs_out
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

struct ps_out
{
    float4 color : SV_Target0;
    float depth : SV_Depth;
};

#define M_NONE 0
#define M_GROUND 1
#define M_BED 2
#define M_STONE 3
#define M_LOG 4
#define M_WATER 5

struct hit_t
{
    float t;
    float3 n;
    int mat;
    float4 info;
};

struct surf
{
    float3 albedo;
    float3 n;
    float spec;
    float gloss;
    float3 emit;
};

hit_t no_hit()
{
    hit_t h;
    h.t = FAR;
    h.n = UP;
    h.mat = M_NONE;
    h.info = 0.0;
    return h;
}

void consider(inout hit_t h, float t, float3 n, int mat, float4 info)
{
    if (t > 1e-4 && t < h.t)
    {
        h.t = t;
        h.n = n;
        h.mat = mat;
        h.info = info;
    }
}

float sd_capsule(float3 p, float3 a, float3 b, float r)
{
    float3 pa = p - a;
    float3 ba = b - a;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-8));
    return length(pa - ba * h) - r;
}

/* Smooth maximum of a and b over k. */
float smax(float a, float b, float k)
{
    float h = saturate(0.5 + 0.5 * (a - b) / k);
    return lerp(b, a, h) + k * h * (1.0 - h);
}

// ------------------------------------------------------------- the logs

/*
 * A log as it is drawn. The physics sees a capsule (a to b, radius r); a
 * round is that capsule's cylinder, a quarter (world_dims.h) a quarter of a
 * round twice as thick lying in the capsule's square footprint, its pith
 * along a bottom corner. log_quarter_frame (character.cpp) makes the same
 * shape for the logs a visitor carries. Charring rounds a quarter's three
 * sharp edges off, by trimming it to a cylinder round the capsule's axis.
 */
struct log_shape
{
    float3 a;          // the capsule's axis
    float3 b;
    float r;
    float3 pa;         // the pith line (the axis itself for a round)
    float3 pb;
    float R;           // radius round the pith line, and when it was put on
    float R0;
    float3 ax;
    float3 up;         // across the log: up, and to its right looking from a to b
    float3 side;
    float3 n_up;       // the split faces' inward normals (zero for a round)
    float3 n_side;
    float trim;        // radius round the capsule's axis the corners are burnt back to
    float taper;       // a round is this much thicker than R at end a, and as much thinner at b
    float quarter;     // 1 for a quarter, 0 for a round
    float species;     // 0 oak, 1 birch, 2 pine
    float charring;
    float heat;
    float seed;
};

log_shape get_log(int i)
{
    float4 l0 = g_logs[i * 3];
    float4 l1 = g_logs[i * 3 + 1];
    float4 l2 = g_logs[i * 3 + 2];
    log_shape s;
    float cut = floor(l2.z * 0.25 + 0.01);
    float r0 = max(l2.w, 1e-3);

    s.a = l0.xyz;
    s.b = l1.xyz;
    s.r = l0.w;
    s.species = l2.z - cut * 4.0;
    s.charring = l1.w;
    s.heat = l2.x;
    s.seed = l2.y;
    s.ax = normalize(s.b - s.a);
    s.up = UP - s.ax * s.ax.y;
    if (dot(s.up, s.up) < 1e-4)
    {
        // Stood on end: the same fallback as log_quarter_frame.
        s.up = float3(1.0, 0.0, 0.0) - s.ax * s.ax.x;
    }
    s.up = normalize(s.up);
    s.side = cross(s.ax, s.up);
    s.quarter = (cut > 0.5) ? 1.0 : 0.0;
    if (cut > 0.5)
    {
        float sigma = (cut < 1.5) ? 1.0 : -1.0;
        float3 off = s.side * (-sigma * s.r) - s.up * s.r;
        // Its edges burn back as it chars and shrinks, from the corners of
        // the square (sqrt(2) r out) to nearly round.
        float burn = saturate(s.charring * 0.6 + (1.0 - s.r / r0) * 2.5);
        s.pa = s.a + off;
        s.pb = s.b + off;
        s.R = 2.0 * s.r;
        s.R0 = 2.0 * r0;
        s.n_up = s.up;
        s.n_side = s.side * sigma;
        s.trim = s.r * (1.47 - 0.42 * burn);
        s.taper = 0.0;
    }
    else
    {
        s.pa = s.a;
        s.pb = s.b;
        s.R = s.r;
        s.R0 = r0;
        s.n_up = 0.0;
        s.n_side = 0.0;
        s.trim = 1e3;
        // A trunk or branch narrows towards its top: one end of a round is a
        // few millimetres thicker than the capsule, the other as much thinner.
        s.taper = (0.03 + 0.05 * frac(s.seed * 0.618)) * ((frac(s.seed * 1.37) > 0.5) ? 1.0 : -1.0);
    }
    return s;
}

/*
 * Clip the ray interval [tn, tf] to inside the cone round the line through
 * c along ax, of radius R at c, growing by slope per metre along ax (a
 * cylinder for slope 0). The logs taper so little that a cone's apex is
 * metres away, so only the sheet round the log matters.
 */
void clip_cone(float3 ro, float3 rd, float3 c, float3 ax, float R, float slope, float k, inout float tn, inout float tf,
               inout float3 nn, inout float kind)
{
    float3 oc = ro - c;
    float so = dot(oc, ax);
    float sd = dot(rd, ax);
    float3 o = oc - ax * so;
    float3 d = rd - ax * sd;
    float rho = R + slope * so;
    float drho = slope * sd;
    float qa = dot(d, d) - drho * drho;
    float qb = dot(o, d) - rho * drho;
    float qc = dot(o, o) - rho * rho;

    if (qa < 1e-10)
    {
        // Along the axis: inside all the way or not at all.
        if (qc > 0.0)
        {
            tf = -1.0;
        }
    }
    else
    {
        float disc = qb * qb - qa * qc;
        if (disc < 0.0)
        {
            tf = -1.0;
        }
        else
        {
            float h = sqrt(disc);
            float t0 = (-qb - h) / qa;
            if (t0 > tn)
            {
                tn = t0;
                nn = normalize(o + d * t0 - ax * ((rho + drho * t0) * slope));
                kind = k;
            }
            tf = min(tf, (-qb + h) / qa);
        }
    }
}

/* Clip [tn, tf] to the half-space dot(x - p0, n) >= 0. A zero n clips nothing. */
void clip_plane(float3 ro, float3 rd, float3 p0, float3 n, float k, inout float tn, inout float tf,
                inout float3 nn, inout float kind)
{
    float f0 = dot(ro - p0, n);
    float dn = dot(rd, n);

    if (abs(dn) < 1e-9)
    {
        if (f0 < 0.0)
        {
            tf = -1.0;
        }
    }
    else
    {
        float t = -f0 / dn;
        if (dn > 0.0)
        {
            if (t > tn)
            {
                tn = t;
                nn = -n;
                kind = k;
            }
        }
        else
        {
            tf = min(tf, t);
        }
    }
}

/*
 * Ray against a log, the intersection of convex pieces: the cylinder round
 * the pith, the slab between the end faces, the split faces' half-spaces
 * and the burnt-back corners' cylinder. x = t (negative if missed), yzw =
 * the normal; kind says which surface: 0 bark, 1 an end, 2 a split face,
 * 3 a burnt-off edge.
 */
float4 log_hit(float3 ro, float3 rd, log_shape s, out float kind)
{
    float4 res = float4(-1.0, 0.0, 0.0, 0.0);
    float3 mid = (s.pa + s.pb) * 0.5;
    float3 oc = ro - mid;
    float len = length(s.pb - s.pa);
    float bound = len * 0.5 + s.R * (1.0 + abs(s.taper));
    float bb = dot(oc, rd);

    kind = 0.0;
    // A bounding sphere first: most rays miss every log.
    if (bb * bb - dot(oc, oc) + bound * bound > 0.0)
    {
        float tn = -1e5;
        float tf = 1e5;
        float3 nn = UP;
        clip_cone(ro, rd, s.pa, s.ax, s.R * (1.0 + s.taper), -2.0 * s.R * s.taper / max(len, 1e-3), 0.0, tn, tf, nn, kind);
        clip_plane(ro, rd, s.pa, s.ax, 1.0, tn, tf, nn, kind);
        clip_plane(ro, rd, s.pb, -s.ax, 1.0, tn, tf, nn, kind);
        if (s.quarter > 0.5)
        {
            clip_plane(ro, rd, s.pa, s.n_up, 2.0, tn, tf, nn, kind);
            clip_plane(ro, rd, s.pa, s.n_side, 2.0, tn, tf, nn, kind);
            clip_cone(ro, rd, s.a, s.ax, s.trim, 0.0, 3.0, tn, tf, nn, kind);
        }
        if (tn < tf && tn > 0.0)
        {
            res = float4(tn, nn);
        }
    }
    return res;
}

/* Signed distance to a log (exact inside, a lower bound outside), for occlusion. */
float log_sdf(float3 p, log_shape s)
{
    float3 q = p - s.pa;
    float along = dot(q, s.ax);
    float len = length(s.pb - s.pa);
    float d = length(q - s.ax * along) - s.R * (1.0 + s.taper * (1.0 - 2.0 * along / max(len, 1e-3)));

    d = max(d, max(-along, along - len));
    if (s.quarter > 0.5)
    {
        float3 c = p - s.a;
        d = max(d, max(-dot(q, s.n_up), -dot(q, s.n_side)));
        d = max(d, length(c - s.ax * dot(c, s.ax)) - s.trim);
    }
    return d;
}

// ------------------------------------------------------------ the shore

/* Where the bank starts falling, at x: further back towards the sides, and not quite straight. */
float shore_z(float x)
{
    return SHORE_Z - SHORE_BEND * x * x + 0.45 * (vnoise2(float2(x * 0.45, 3.7)) - 0.5);
}

/*
 * Height of the ground, or of the lake bed, at xz: flat round the pit, the
 * ash bowl inside the ring, then the bank, rounded over at its top, falling
 * into the water and levelling off deep under it.
 */
float ground_height(float2 xz)
{
    float2 o = xz - float2(PIT_X, PIT_Z);
    float r2 = dot(o, o);
    float h;

    if (r2 < RING_R_IN * RING_R_IN)
    {
        h = BED_Y * (1.0 - r2 / (RING_R_IN * RING_R_IN));
    }
    else
    {
        static const float K = 0.3;
        float below = shore_z(xz.x) - xz.y;
        float fall = (below <= -K) ? 0.0 : ((below >= K) ? below : (below + K) * (below + K) / (4.0 * K));
        h = -SHORE_SLOPE * fall;
        // Lumps and stones in the bank.
        h += 0.05 * (vnoise2(xz * 2.3) - 0.5) * saturate(fall * 2.0);
        h = max(h, LAKE_BED_MAX);
    }
    return h;
}

float3 ground_normal(float2 xz)
{
    static const float E = 0.02;
    float hx = ground_height(xz + float2(-E, 0.0)) - ground_height(xz + float2(E, 0.0));
    float hz = ground_height(xz + float2(0.0, -E)) - ground_height(xz + float2(0.0, E));
    return normalize(float3(hx, 2.0 * E, hz));
}

/*
 * Where the ray meets the ground, the ash bed or the water. Round the pit
 * the ground is the plane y = 0 and the bowl a paraboloid, both solved
 * exactly; over the bank the ray is marched down to the water.
 */
hit_t trace_ground(float3 ro, float3 rd)
{
    hit_t h = no_hit();

    if (rd.y < -1e-5)
    {
        float t0 = -ro.y / rd.y;
        float tw = (WATER_Y - ro.y) / rd.y;
        float3 p0 = ro + rd * t0;
        float2 o = p0.xz - float2(PIT_X, PIT_Z);

        if (dot(o, o) < RING_R_IN * RING_R_IN)
        {
            // y = BED_Y - k r^2 along the ray: a quadratic in t.
            float k = BED_Y / (RING_R_IN * RING_R_IN);
            float2 q = ro.xz - float2(PIT_X, PIT_Z);
            float2 w = rd.xz;
            float A = k * dot(w, w);
            float B = rd.y + 2.0 * k * dot(q, w);
            float C = ro.y - BED_Y + k * dot(q, q);
            float disc = B * B - 4.0 * A * C;
            float t = t0;
            if (disc >= 0.0 && abs(A) > 1e-8)
            {
                // The paraboloid goes on up outside the ring, so the ray
                // crosses it once on the way in, over the stones, before
                // it gets to y = 0: the bowl is the first crossing after t0.
                float sq = sqrt(disc);
                float ta = (-B - sq) / (2.0 * A);
                float tb = (-B + sq) / (2.0 * A);
                float t_near = min(ta, tb);
                float t_far = max(ta, tb);
                t = (t_near >= t0 - 1e-4) ? t_near : t_far;
            }
            float3 p = ro + rd * t;
            float3 n = normalize(float3(2.0 * k * (p.x - PIT_X), 1.0, 2.0 * k * (p.z - PIT_Z)));
            consider(h, t, n, M_BED, 0.0);
        }
        else if (ground_height(p0.xz) > -1e-4)
        {
            consider(h, t0, UP, M_GROUND, 0.0);
        }
        else
        {
            float3 pw = ro + rd * tw;
            if (ground_height(pw.xz) < WATER_Y)
            {
                consider(h, tw, UP, M_WATER, 0.0);
            }
            else
            {
                // March the bank between y = 0 and the water, then bisect.
                float lo = t0;
                float hi = tw;
                bool found = false;
                int i;
                [loop]
                for (i = 1; i <= 20 && !found; i++)
                {
                    float t = lerp(t0, tw, i / 20.0);
                    float3 p = ro + rd * t;
                    if (p.y < ground_height(p.xz))
                    {
                        hi = t;
                        found = true;
                    }
                    else
                    {
                        lo = t;
                    }
                }
                [unroll]
                for (i = 0; i < 6; i++)
                {
                    float t = (lo + hi) * 0.5;
                    float3 p = ro + rd * t;
                    if (p.y < ground_height(p.xz))
                    {
                        hi = t;
                    }
                    else
                    {
                        lo = t;
                    }
                }
                float3 ph = ro + rd * hi;
                consider(h, hi, ground_normal(ph.xz), M_GROUND, 0.0);
            }
        }
    }
    return h;
}

// --------------------------------------------------------- the stones

/*
 * The plain shape of stone s at p, before its relief: a blend of an
 * ellipsoid and a rounded box by its blockiness, with two flat facets
 * cut off it where it split from the bedrock.
 */
float stone_shape(float3 p, ring_stone s)
{
    float3 q = p - s.c;
    float3 l = float3(dot(q, s.tan), q.y, dot(q, s.rad));
    float k0 = length(l / s.r);
    float k1 = length(l / (s.r * s.r));
    float egg = k0 * (k0 - 1.0) / max(k1, 1e-5);
    float3 bq = abs(l) - (s.r - 0.05);
    float box = length(max(bq, 0.0)) + min(max(bq.x, max(bq.y, bq.z)), 0.0) - 0.05;
    float d = lerp(egg, box, s.boxy * 0.75);
    float3 h1 = hash33(float3(s.seed, 1.0, 2.0)) - 0.5;
    float3 h2 = hash33(float3(s.seed, 5.0, 9.0)) - 0.5;
    float3 n1 = normalize(h1 + float3(0.0, 0.45, 0.0));
    float3 n2 = normalize(h2 + float3(0.0, 0.2, 0.0));
    d = smax(d, dot(l, n1) - dot(abs(n1), s.r) * 0.72, 0.03);
    d = smax(d, dot(l, n2) - dot(abs(n2), s.r) * 0.8, 0.03);
    return d;
}

/* Distance to the ring's stones near p (the stone in p's slot and its neighbours), and which is nearest. */
float ring_sdf(float3 p, out int nearest)
{
    float a = atan2(p.x - PIT_X, p.z - PIT_Z);
    int k = stone_slot(a);
    float d = 1e3;
    int j;

    nearest = k;
    [unroll]
    for (j = -1; j <= 1; j++)
    {
        int i = (int)((uint)(k + j + RING_STONES) % (uint)RING_STONES);
        float di = stone_shape(p, get_stone(i));
        if (di < d)
        {
            d = di;
            nearest = i;
        }
    }
    return d;
}

/* The stones' relief: lumps and pits a centimetre or two deep. */
float stone_relief(float3 p)
{
    return 0.016 * (vnoise3(p * 10.0) - 0.5) + 0.006 * (vnoise3(p * 31.0) - 0.5);
}

float ring_sdf_full(float3 p)
{
    int i;
    float d = ring_sdf(p, i);
    return d + stone_relief(p) * saturate(1.0 - d * 12.0);
}

/* The stones within the ring's bounds, sphere-traced up to the hit so far. */
void trace_ring(float3 ro, float3 rd, inout hit_t h)
{
    static const float RB = RING_R_OUT + 0.08;
    float2 o = ro.xz - float2(PIT_X, PIT_Z);
    float2 w = rd.xz;
    float a = dot(w, w);
    float b = dot(o, w);
    float c = dot(o, o) - RB * RB;
    float disc = b * b - a * c;

    if (disc > 0.0 && rd.y < 0.0)
    {
        float sq = sqrt(disc);
        float t_in = (-b - sq) / a;
        float t_out = (-b + sq) / a;
        float t_top = (RING_H + 0.04 - ro.y) / rd.y;
        float t_bottom = (-0.03 - ro.y) / rd.y;
        float t = max(max(t_in, t_top), 0.0);
        float t_end = min(min(t_out, t_bottom), h.t);
        bool found = false;
        int i;
        [loop]
        for (i = 0; i < 64 && t < t_end && !found; i++)
        {
            float3 p = ro + rd * t;
            int k;
            float d = ring_sdf(p, k);
            if (d < 0.03)
            {
                d += stone_relief(p);
            }
            if (d < 0.0005 * t)
            {
                found = true;
            }
            else
            {
                t += d * 0.75;
            }
        }
        if (found)
        {
            float3 p = ro + rd * t;
            static const float E = 0.0015;
            float3 n = normalize(float3(1.0, -1.0, -1.0) * ring_sdf_full(p + float3(E, -E, -E)) +
                                 float3(-1.0, -1.0, 1.0) * ring_sdf_full(p + float3(-E, -E, E)) +
                                 float3(-1.0, 1.0, -1.0) * ring_sdf_full(p + float3(-E, E, -E)) +
                                 float3(1.0, 1.0, 1.0) * ring_sdf_full(p + float3(E, E, E)));
            int k;
            ring_sdf(p, k);
            consider(h, t, n, M_STONE, float4(k, 0.0, 0.0, 0.0));
        }
    }
}

void trace_logs(float3 ro, float3 rd, inout hit_t h)
{
    int nlogs = (int)g_counts.x;
    int i;

    [loop]
    for (i = 0; i < nlogs; i++)
    {
        // Every log lies within 1.5 r of its capsule's axis: work its shape
        // out only if the ray meets that sphere before anything nearer.
        float4 l0 = g_logs[i * 3];
        float4 l1 = g_logs[i * 3 + 1];
        float3 oc = ro - (l0.xyz + l1.xyz) * 0.5;
        float bound = length(l1.xyz - l0.xyz) * 0.5 + l0.w * 1.5;
        float bb = dot(oc, rd);
        float disc = bb * bb - dot(oc, oc) + bound * bound;
        if (disc > 0.0 && -bb - sqrt(disc) < h.t)
        {
            float kind;
            float4 c = log_hit(ro, rd, get_log(i), kind);
            if (c.x > 0.0)
            {
                consider(h, c.x, c.yzw, M_LOG, float4(i, kind, 0.0, 0.0));
            }
        }
    }
}

// ----------------------------------------------------- shadows and AO

/* Distance to the pit's solids (the bed, the stones, the logs), for occlusion. */
float pit_sdf(float3 p)
{
    int k;
    float d = ring_sdf(p, k);
    int nlogs = (int)g_counts.x;
    int i;

    d = min(d, p.y - ground_height(p.xz));
    [loop]
    for (i = 0; i < nlogs; i++)
    {
        // The capsule fattened to 1.5 r holds the log, so its distance is a
        // lower bound: only a log that could be nearer is worked out.
        float4 l0 = g_logs[i * 3];
        float4 l1 = g_logs[i * 3 + 1];
        if (sd_capsule(p, l0.xyz, l1.xyz, l0.w * 1.5) < d)
        {
            d = min(d, log_sdf(p, get_log(i)));
        }
    }
    return d;
}

/* Ambient occlusion in and round the pit, from five steps out along the normal n. */
float pit_ao(float3 p, float3 n)
{
    float occ = 0.0;
    float w = 1.0;
    int i;

    [unroll]
    for (i = 0; i < 5; i++)
    {
        float h = 0.01 + 0.05 * i;
        occ += (h - pit_sdf(p + n * h)) * w;
        w *= 0.72;
    }
    return saturate(1.0 - 2.2 * occ);
}

/*
 * The shadow the stones and the logs cast towards a far light in direction
 * l from p: soft, by how near the shadow ray passes them.
 */
float pit_shadow(float3 p, float3 l)
{
    float vis = 1.0;
    float2 o = p.xz - float2(PIT_X, PIT_Z);

    if (l.y > 0.0 && dot(o, o) < 36.0)
    {
        // The stones: march towards the light while the ray is low enough to meet them.
        float t = 0.02;
        int i;
        [loop]
        for (i = 0; i < 20 && t < 4.0 && vis > 0.01; i++)
        {
            float3 q = p + l * t;
            if (q.y > RING_H + 0.05)
            {
                t = 5.0;
            }
            else
            {
                int k;
                float d = ring_sdf(q, k);
                vis = min(vis, saturate(8.0 * d / t + 0.15));
                t += max(d, 0.02);
            }
        }
        // The logs.
        int nlogs = (int)g_counts.x;
        [loop]
        for (i = 0; i < nlogs; i++)
        {
            float4 l0 = g_logs[i * 3];
            float4 l1 = g_logs[i * 3 + 1];
            vis *= 1.0 - capsule_block(p, l, 8.0, 8.0 * SKY_LIGHT_SPREAD, l0.xyz, l1.xyz, l0.w);
        }
    }
    return vis;
}

/*
 * How much the sun rather than the moon casts the stones' and logs' shadows:
 * 1 while its light outshines the moon's nineteen times over, 0 once the
 * moon's outshines it as much, and in between while one fades and the other
 * takes over. Switching at a set height of the sun made the moonlit shadows
 * jump in at dusk.
 */
float sun_key()
{
    float s = dot(sun_light(), float3(0.2126, 0.7152, 0.0722));
    float m = dot(moon_light(), float3(0.2126, 0.7152, 0.0722));
    return smoothstep(0.05, 0.95, s / max(s + m, 1e-8));
}

/* The stones' and logs' shadow at p from the sun and the moon, mixed by k = sun_key(). */
float key_shadow(float3 p, float k)
{
    float vis = 0.0;
    int i;

    // The same for every pixel, so only one light is traced but at the handover.
    [loop]
    for (i = 0; i < 2; i++)
    {
        float w = (i == 0) ? k : 1.0 - k;
        if (w > 0.0)
        {
            vis += w * pit_shadow(p, (i == 0) ? g_sun.xyz : g_moon.xyz);
        }
    }
    return vis;
}

// ------------------------------------------------------------ materials

surf make_surf(float3 albedo, float3 n)
{
    surf s;
    s.albedo = albedo;
    s.n = n;
    s.spec = 0.0;
    s.gloss = 16.0;
    s.emit = 0.0;
    return s;
}

/* The fire lights for the pit itself: the fine grid, nothing in the way. */
float3 fire_light_pit(float3 p, surf s, float3 v, float ao)
{
    float3 sum = 0.0;
    float3 spec = 0.0;
    int i;
    int j;

    [loop]
    for (j = 0; j < FINE_LIGHTS_Y; j++)
    {
        [loop]
        for (i = 0; i < FINE_LIGHTS_X; i++)
        {
            float4 L = t_fine_lights.Load(int3(i, j, 0));
            float3 lp = fine_light_pos(i, L.w);
            float3 d = lp - p;
            float dist2 = dot(d, d);
            float3 l = d * rsqrt(dist2);
            float att = 1.0 / (dist2 + 0.035);
            sum += L.rgb * saturate(dot(s.n, l) * 0.9 + 0.1) * att;
            if (s.spec > 0.0)
            {
                float3 hv = normalize(l + v);
                spec += L.rgb * pow(saturate(dot(s.n, hv)), s.gloss) * att;
            }
        }
    }

    // Glowing coals in the bowl light the bottom of everything.
    float3 cp = float3(PIT_X, BED_Y + 0.05, PIT_Z);
    float3 cd = cp - p;
    float cdist2 = dot(cd, cd);
    float3 coal_light = float3(1.0, 0.28, 0.06) * g_coal.y * 0.05;
    sum += coal_light * saturate(dot(s.n, cd * rsqrt(cdist2)) * 0.8 + 0.2) / (cdist2 + 0.02);

    sum *= 0.2 + 0.8 * ao;
    spec *= ao;
    return (s.albedo * sum + spec * s.spec) * g_light.x;
}

/* A hit point, and how far apart the neighbouring pixels' rays land on its tangent plane. */
struct geom
{
    float3 p;
    float3 n;        // the geometric normal
    float3 dpdx;     // to where the ray one pixel right meets the plane
    float3 dpdy;     // ... and the ray one pixel down
};

geom make_geom(float3 ro, float3 p, float3 n)
{
    geom g;
    float3 d = p - ro;
    float dn = min(dot(d, n), -1e-5);
    // Near grazing incidence a neighbour's ray barely meets the plane; cap
    // the step so the filtering blurs rather than going wild.
    float cap = length(d) * 0.05;

    g.p = p;
    g.n = n;
    g.dpdx = ro + s_rd_x * (dn / min(dot(s_rd_x, n), -1e-5)) - p;
    g.dpdy = ro + s_rd_y * (dn / min(dot(s_rd_y, n), -1e-5)) - p;
    g.dpdx *= min(1.0, cap / max(length(g.dpdx), 1e-6));
    g.dpdy *= min(1.0, cap / max(length(g.dpdy), 1e-6));
    return g;
}

struct mat_sample
{
    float3 albedo;
    float rough;
    float3 n;
    float ao;
};

/*
 * Sample a photo material laid flat on the plane spanned by tu and tv (unit
 * vectors in the surface), one repeat every `size` metres, shifted by
 * offset. bump_k scales the normal map's relief.
 */
mat_sample sample_mat(Texture2D<float4> tc, Texture2D<float4> tn, geom g, float3 tu, float3 tv, float size, float2 offset,
                      float bump_k)
{
    mat_sample m;
    float2 uv = float2(dot(g.p, tu), -dot(g.p, tv)) / size + offset;
    float2 dx = float2(dot(g.dpdx, tu), -dot(g.dpdx, tv)) / size;
    float2 dy = float2(dot(g.dpdy, tu), -dot(g.dpdy, tv)) / size;
    float4 c = tc.SampleGrad(s_aniso, uv, dx, dy);
    float4 nm = tn.SampleGrad(s_aniso, uv, dx, dy);
    float2 nxy = (nm.xy * 2.0 - 1.0) * bump_k;
    float nz = sqrt(saturate(1.0 - dot(nxy, nxy)));

    m.albedo = c.rgb;
    m.rough = c.a;
    m.n = normalize(tu * nxy.x + tv * nxy.y + g.n * nz);
    m.ao = nm.z;
    return m;
}

/* The same, wrapped round a solid from three sides (triplanar), for the stones. */
mat_sample sample_triplanar(Texture2D<float4> tc, Texture2D<float4> tn, geom g, float size, float2 offset)
{
    static const float3 TU[3] = { float3(0.0, 0.0, 1.0), float3(1.0, 0.0, 0.0), float3(1.0, 0.0, 0.0) };
    static const float3 TV[3] = { float3(0.0, 1.0, 0.0), float3(0.0, 0.0, 1.0), float3(0.0, 1.0, 0.0) };
    float3 w = pow(abs(g.n), 4.0);
    float3 bump = 0.0;
    mat_sample m;
    int i;

    w /= dot(w, 1.0);
    m.albedo = 0.0;
    m.rough = 0.0;
    m.ao = 0.0;
    [unroll]
    for (i = 0; i < 3; i++)
    {
        float2 uv = float2(dot(g.p, TU[i]), dot(g.p, TV[i])) / size + offset + i * 0.37;
        float2 dx = float2(dot(g.dpdx, TU[i]), dot(g.dpdx, TV[i])) / size;
        float2 dy = float2(dot(g.dpdy, TU[i]), dot(g.dpdy, TV[i])) / size;
        float4 c = tc.SampleGrad(s_aniso, uv, dx, dy);
        float4 nm = tn.SampleGrad(s_aniso, uv, dx, dy);
        float2 nxy = nm.xy * 2.0 - 1.0;
        m.albedo += c.rgb * w[i];
        m.rough += c.a * w[i];
        m.ao += nm.z * w[i];
        bump += (TU[i] * nxy.x + TV[i] * nxy.y) * w[i];
    }
    m.n = normalize(g.n + bump - g.n * dot(g.n, bump));
    return m;
}

/* Move a colour part of the way to its grey. */
float3 desaturate(float3 c, float k)
{
    return lerp(c, dot(c, float3(0.3, 0.55, 0.15)).xxx, k);
}

/* A lit surface from a photo material; spec is how strongly it shines where it is smooth. */
surf photo_surf(mat_sample m, float spec)
{
    // The fire is a big, close light, so the occlusion darkens its light too, not just the fill.
    surf s = make_surf(m.albedo * lerp(1.0, m.ao, 0.8), m.n);
    float a = max(m.rough * m.rough, 0.03);
    s.gloss = clamp(2.0 / (a * a) - 2.0, 2.0, 400.0);
    s.spec = spec * saturate(1.15 - m.rough);
    return s;
}

/* Blend a second material into the first by k. */
mat_sample mix_mat(mat_sample a, mat_sample b, float k)
{
    mat_sample m;
    m.albedo = lerp(a.albedo, b.albedo, k);
    m.rough = lerp(a.rough, b.rough, k);
    m.n = normalize(lerp(a.n, b.n, k));
    m.ao = lerp(a.ao, b.ao, k);
    return m;
}

/*
 * The ground: trodden earth round the fire, burnt black near the stones,
 * grass and twigs further out, pebbles down the bank and under the water,
 * dark and shining where it is wet.
 */
surf ground_surface(geom g)
{
    float3 p = g.p;
    float3 tu = normalize(cross(g.n, float3(0.0, 0.0, 1.0)) + 1e-5);
    float3 tv = cross(tu, g.n);
    float2 o = p.xz - float2(PIT_X, PIT_Z);
    float r = length(o);
    float wob = fbm2(p.xz * 0.7, 3) - 0.5;
    mat_sample m = sample_mat(t_earth_c, t_earth_n, g, tu, tv, GROUND_SIZE, float2(0.0, 0.0), 1.0);
    float k;

    if (p.y < -0.04)
    {
        // The bank and the lake bed: pebbles, in patches up the bank.
        k = smoothstep(WATER_Y + 0.26, WATER_Y + 0.06, p.y + wob * 0.15);
        if (k > 0.0)
        {
            m = mix_mat(m, sample_mat(t_pebbles_c, t_pebbles_n, g, tu, tv, GROUND_SIZE, float2(0.31, 0.17), 1.0), k);
        }
    }
    else if (r < 1.7)
    {
        // Scorched round the pit.
        k = smoothstep(1.45, 0.95, r + wob * 0.5);
        if (k > 0.0)
        {
            m = mix_mat(m, sample_mat(t_burnt_c, t_burnt_n, g, tu, tv, GROUND_SIZE, float2(0.6, 0.2), 1.0), k);
        }
    }
    else
    {
        // Grass creeps in away from the fire, up to where the bank falls away.
        k = smoothstep(1.9, 3.4, r + wob * 1.8) * smoothstep(-0.10, -0.01, p.y + wob * 0.04);
        if (k > 0.0)
        {
            mat_sample q = sample_mat(t_grass_c, t_grass_n, g, tu, tv, GROUND_SIZE, float2(0.15, 0.55), 1.0);
            m = mix_mat(m, q, k);
        }
    }
    // Large, soft patches of lighter and darker ground break up the repeats.
    m.albedo *= 0.8 + 0.4 * fbm2(p.xz * 0.23 + 5.0, 3);
    surf s = photo_surf(m, 0.08);

    // Wet at the waterline and under it: darker, and shining.
    float wet = smoothstep(WATER_Y + 0.09, WATER_Y + 0.01, p.y + wob * 0.03);
    s.albedo *= 1.0 - 0.45 * wet;
    s.spec = lerp(s.spec, 0.5, wet);
    s.gloss = lerp(s.gloss, 160.0, wet);
    return s;
}

/* A ring stone: weathered field stone, dark or pale, sooted black on the faces towards the fire. */
surf stone_surface(geom g, int i)
{
    ring_stone st = get_stone(i);
    float3 p = g.p;
    float2 off = frac(float2(st.seed * 0.137, st.seed * 0.291));
    mat_sample m;

    if (frac(st.seed * 0.618) < 0.5)
    {
        m = sample_triplanar(t_rock_dark_c, t_rock_dark_n, g, ROCK_SIZE, off);
        m.albedo *= 1.15;
    }
    else
    {
        m = sample_triplanar(t_rock_pale_c, t_rock_pale_n, g, ROCK_SIZE, off);
        m.albedo = desaturate(m.albedo, 0.2) * 0.85;
    }
    surf s = photo_surf(m, 0.12);

    float2 o = p.xz - float2(PIT_X, PIT_Z);
    float r = length(o);
    float3 inward = float3(-o.x, 0.0, -o.y) / max(r, 1e-3);
    float facing = saturate(dot(g.n, inward) * 1.3 + 0.15);
    float soot = facing * saturate(1.3 - (r - RING_R_IN) / 0.22) * (0.65 + 0.5 * fbm3(p * 9.0, 3));
    soot = saturate(soot * (0.6 + 0.6 * saturate(1.0 - p.y / RING_H)));
    s.albedo = lerp(s.albedo, float3(0.025, 0.022, 0.02), soot * 0.92);
    s.spec *= 1.0 - soot * 0.7;
    // Earth splashed up round its foot.
    s.albedo = lerp(s.albedo, float3(0.11, 0.085, 0.06), saturate(1.0 - p.y / 0.05) * 0.6);
    return s;
}

/*
 * Seasoned wood inside a log, rad metres from the pith (a log put on at R0
 * round it): darker heartwood inside paler sapwood, and the growth rings,
 * each pale earlywood then a darker band of latewood, blended to their
 * average once they are finer than a pixel (pix metres). wob (-0.5..0.5)
 * makes the rings and the sapwood wander.
 */
float3 wood_color(float species, float rad, float R0, float wob, float pix)
{
    float3 heart = float3(0.36, 0.24, 0.13);
    float3 sap = float3(0.52, 0.42, 0.28);
    float spacing = 0.0035;
    float sap_from = 0.62;
    float dark = 0.28;

    if (species > 0.5 && species < 1.5)
    {
        heart = float3(0.58, 0.49, 0.35);
        sap = float3(0.63, 0.55, 0.41);
        spacing = 0.003;
    }
    else if (species > 1.5)
    {
        // Pine: red-brown heart, yellow sapwood, the most marked rings.
        heart = float3(0.50, 0.30, 0.15);
        sap = float3(0.66, 0.52, 0.32);
        spacing = 0.005;
        sap_from = 0.55;
        dark = 0.45;
    }
    float3 c = lerp(heart, sap, smoothstep(sap_from, sap_from + 0.12, rad / R0 + wob * 0.1));
    float f = frac((rad + wob * 0.004) / spacing);
    float late = smoothstep(0.55, 0.8, f) * smoothstep(1.0, 0.9, f);
    late = lerp(late, 0.25, saturate(pix * 2.5 / spacing - 0.5));
    return c * (1.0 - dark * late);
}

/* The bark seen in section, at an end or along a split face's edge: its thickness, outer and inner colours. */
void bark_section(float species, out float thick, out float3 outer, out float3 inner)
{
    thick = 0.011;
    outer = float3(0.16, 0.12, 0.09);
    inner = float3(0.42, 0.28, 0.16);
    if (species > 0.5 && species < 1.5)
    {
        // Birch: a thin white skin over a dark inner bark.
        thick = 0.004;
        outer = float3(0.66, 0.64, 0.58);
        inner = float3(0.30, 0.22, 0.15);
    }
    else if (species > 1.5)
    {
        thick = 0.009;
        outer = float3(0.30, 0.15, 0.08);
        inner = float3(0.48, 0.30, 0.16);
    }
}

/*
 * How much of a pixel pix metres wide, centred d metres from the middle of
 * a crack w metres either side of it, falls in the crack.
 */
float crack_cover(float d, float w, float pix)
{
    return saturate((min(d + pix * 0.5, w) - max(d - pix * 0.5, -w)) / max(pix, 1e-6));
}

/*
 * The char's cracked blocks, on a surface with coordinates uv (metres: u
 * along the grain, v across it). Charcoal shrinks as it forms, so the char
 * splits into rows along the grain, a couple of centimetres wide, broken
 * across by wider cracks into blocks: the "alligator" skin. Rows and blocks
 * vary in size, and some cracks stay shut. Returns how far p is from the
 * middle of the nearest crack along the grain (x) and across it (y), and
 * p's place in its block (zw, -0.5..0.5); id is the block's, w_row and
 * w_blk those two cracks' half widths once fully open.
 */
float4 char_blocks(float2 uv, float seed, out float id, out float w_row, out float w_blk)
{
    // Warps whose slope stays under 1, so the sizes vary but the order holds.
    float v = uv.y / 0.024;
    v += (vnoise2(float2(v * 0.37, seed)) - 0.5) * 0.8 + (vnoise2(float2(uv.x * 7.0, v * 0.3 + seed)) - 0.5) * 0.7;
    float row = floor(v);
    float fv = frac(v);
    float u = uv.x / 0.022 + hash11(row * 13.0 + 5.0) * 17.0 + (fv - 0.5) * (hash11(row * 3.0 + 11.0) - 0.5) * 0.6;
    u += (vnoise2(float2(u * 0.41, row * 7.3)) - 0.5) * 1.1;
    u += (vnoise2(float2(uv.x * 40.0, row * 1.7 + fv * 2.0)) - 0.5) * 0.3;
    float blk = floor(u);
    float fu = frac(u);
    // Which crack is nearest each way, for its width.
    float row_edge = row + ((fv > 0.5) ? 1.0 : 0.0);
    float blk_edge = blk + ((fu > 0.5) ? 1.0 : 0.0);

    id = hash21(float2(row, blk) + floor(seed));
    w_row = 0.0005 * saturate(hash11(row_edge * 5.0 + floor(seed)) * 2.0 - 1.0);
    w_blk = 0.0013 * saturate(hash21(float2(row, blk_edge) + 3.0 + floor(seed)) * 1.6 - 0.6);
    return float4(min(fv, 1.0 - fv) * 0.024, min(fu, 1.0 - fu) * 0.022, fu - 0.5, fv - 0.5);
}

/*
 * A log's surface at a hit of the given kind (log_hit): bark, an end (end
 * grain), a split face (bare wood along the grain) or an edge burnt round.
 * Then the fire's work on it: a ragged front of scorch and char, the char
 * cracking into blocks, white ash where it burns, and glowing cracks and
 * faces where it is hot.
 */
surf log_surface(geom g, log_shape s, float kind, bool burning)
{
    float3 p = g.p;
    float3 n = g.n;
    float3 rel = p - s.pa;
    float along = dot(rel, s.ax);
    float len = length(s.pb - s.pa);
    float3 radial = rel - s.ax * along;
    float rad = length(radial);
    float3 rdir = (rad > 1e-5) ? radial / rad : s.up;
    float ang = atan2(dot(radial, s.side), dot(radial, s.up));
    float around = ang * s.R0;
    float pix = max(length(g.dpdx), length(g.dpdy));
    // Its radius as put on, at this point along a round's taper.
    float R0 = s.R0 * (1.0 + s.taper * (1.0 - 2.0 * along / max(len, 1e-3)));
    float species = s.species;
    float seed = s.seed;
    float t = g_res.z;
    float bark_thick;
    float3 bark_out;
    float3 bark_in;
    float3 albedo;
    float3 nn = n;
    float2 uv;            // where p is in the surface, in metres: along the grain, then across it
    float3 ta = s.ax;     // ... and which way those run
    float3 tb;
    float spec = 0.03;
    float gloss = 12.0;

    bark_section(species, bark_thick, bark_out, bark_in);
    if (kind > 0.5 && kind < 1.5)
    {
        // End grain, round the pith: rings and wandering sapwood, the grey of
        // seasoned wood, drying checks from the pith, the bark in section.
        float rr = rad / R0;
        float wob = vnoise2(float2(ang * 2.0 + seed * 13.0, rr * 3.0)) - 0.5;
        uv = float2(ang * max(rad, 0.01), rad) + ((along > len * 0.5) ? 7.3 : 0.0);
        ta = cross(s.ax, rdir);
        tb = rdir;
        albedo = wood_color(species, rad, R0, wob, pix) * 0.78;
        albedo = desaturate(albedo, 0.35);
        albedo *= 0.85 + 0.3 * vnoise2(float2(dot(radial, s.side), dot(radial, s.up)) * 90.0 + seed);
        float crack = 0.0;
        int k;
        [unroll]
        for (k = 0; k < 4; k++)
        {
            float ca = (hash11(seed * 7.0 + k) - 0.5) * TAU;
            float reach = 0.35 + 0.6 * hash11(seed * 3.0 + k * 5.0);
            float da = abs(frac((ang - ca) / TAU + 0.5) - 0.5) * TAU * rad;
            float width = (0.0003 + 0.0015 * rr * (1.0 - rr / max(reach, 0.01))) * R0 / 0.065;
            crack = max(crack, step(0.08, rr) * step(rr, reach) * crack_cover(da, width, pix));
        }
        albedo = lerp(albedo, float3(0.05, 0.035, 0.025), crack * 0.85);
        albedo = lerp(albedo, float3(0.08, 0.06, 0.04), smoothstep(0.30, 0.0, rr) * 0.25 * hash11(seed));
        float in_bark = smoothstep(R0 - bark_thick - pix, R0 - bark_thick + pix, rad);
        float outer = smoothstep(R0 - bark_thick * 0.7 - pix, R0 - bark_thick * 0.7 + pix, rad);
        albedo = lerp(albedo, lerp(bark_in, bark_out, outer), in_bark);
    }
    else if (kind > 1.5 && kind < 2.5)
    {
        // A split face: the wood laid open along the grain. The rings run
        // along it in stripes, the heartwood darker; the split tore the
        // fibres, so it is streaked and ridged along the grain, and it
        // undulates where the split wandered.
        float face = (dot(n, s.n_up) < -0.5) ? 0.0 : 1.0;
        float wob = vnoise2(float2(along * 5.0 + seed * 7.0 + face * 3.0, rad * 40.0)) - 0.5;
        uv = float2(along, rad + face * 0.37);
        tb = rdir;
        albedo = wood_color(species, rad, R0, wob, pix);
        // A year in the woodpile greys it.
        albedo = desaturate(albedo, 0.3) * float3(0.97, 0.97, 1.0);
        float fade1 = saturate(1.5 - pix * 2.0 / 0.004);
        float fade2 = saturate(1.5 - pix * 2.0 / 0.0016);
        // Streaks along the grain: broad bands of colour, fibre bundles, and
        // here and there a dark gap where a splinter tore out.
        float2 fu = float2(along * 6.0 + seed * 3.0, rad * 260.0 + face * 40.0);
        float band = vnoise2(float2(along * 2.0 + seed, rad * 70.0 + face * 9.0)) - 0.5;
        float fib = (vnoise2(fu) - 0.5) * fade1 + (vnoise2(fu * float2(2.3, 2.7) + 9.1) - 0.5) * 0.6 * fade2;
        float gap = smoothstep(0.8, 0.9, vnoise2(float2(along * 4.0 + seed * 2.0, rad * 180.0 + face * 13.0))) * fade1;
        albedo *= (0.9 + 0.45 * band) * (0.88 + 0.5 * fib) * (1.0 - 0.55 * gap);
        // Its relief: fibre ridges a millimetre high, and the split's broad
        // undulation, as slopes (finite differences in the noises).
        float e = 0.2;
        float d_fine = (vnoise2(fu + float2(0.0, e)) - vnoise2(fu - float2(0.0, e))) / (2.0 * e);
        float2 bu = float2(along * 3.0 + seed, rad * 40.0 + face * 7.0);
        float d_broad_v = (vnoise2(bu + float2(0.0, e)) - vnoise2(bu - float2(0.0, e))) / (2.0 * e);
        float d_broad_u = (vnoise2(bu + float2(e, 0.0)) - vnoise2(bu - float2(e, 0.0))) / (2.0 * e);
        float slope_v = 0.001 * 260.0 * d_fine * fade1 + 0.005 * 40.0 * d_broad_v;
        float slope_u = 0.005 * 3.0 * d_broad_u;
        nn = normalize(n - tb * slope_v - ta * slope_u);
        float in_bark = smoothstep(R0 - bark_thick - pix, R0 - bark_thick + pix, rad);
        float outer = smoothstep(R0 - bark_thick * 0.7 - pix, R0 - bark_thick * 0.7 + pix, rad);
        albedo = lerp(albedo, lerp(bark_in, bark_out, outer), in_bark);
        spec = 0.04;
    }
    else
    {
        // Photo bark wrapped round the log, the grain along it: sample_mat
        // lays the photo on the plane (tu, ax), so give it the unrolled
        // position, round and along the log. (An edge burnt round shows
        // only char.)
        float3 tu = normalize(cross(s.ax, n) + 1e-5);
        float2 off = frac(seed * float2(0.37, 0.71));
        geom gw = g;
        gw.p = tu * around + s.ax * along;
        uv = float2(along, around);
        tb = tu;
        mat_sample m;
        if (species > 0.5 && species < 1.5)
        {
            // Birch has no photo: chalky white paper bark in thin layers
            // round the log, scattered dark lenticels (dashes round it, in
            // rows a centimetre apart), patches where the paper has peeled
            // to the orange-tan layer under it, and black knots; on the oak
            // photo's relief, nearly flattened (birch has no long furrows).
            m = sample_mat(t_oak_c, t_oak_n, gw, tu, -s.ax, BARK_SIZE * 2.0, off, 0.15);
            float fade = saturate(1.5 - pix * 2.0 / 0.003);
            float paper = vnoise2(float2(along * 220.0, around * 4.0 + seed)) - 0.5;
            float lrow = along / 0.011 + vnoise2(float2(around * 6.0, seed)) * 0.6;
            float lk = floor(lrow);
            float dash = smoothstep(0.55, 0.7, vnoise2(float2(around * 30.0 + lk * 17.0, lk * 3.7))) *
                         crack_cover(abs(frac(lrow) - 0.5) * 0.011, 0.0007 + 0.0009 * hash11(lk + 3.0), pix);
            float peel = smoothstep(0.6, 0.68, fbm2(float2(along * 8.0, around * 5.0) + seed, 2));
            float knot = smoothstep(0.80, 0.86, vnoise2(float2(along * 6.0 + seed, around * 7.0)));
            m.albedo = float3(0.68, 0.65, 0.59) * (1.0 + 0.18 * paper * fade) *
                       (0.86 + 0.2 * vnoise2(float2(along * 12.0, around * 9.0) + seed));
            m.albedo = lerp(m.albedo, float3(0.50, 0.33, 0.21), peel * 0.85);
            m.albedo = lerp(m.albedo, float3(0.08, 0.07, 0.06), saturate(dash * 0.85 + knot));
            spec = 0.02;
        }
        else if (species < 0.5)
        {
            m = sample_mat(t_oak_c, t_oak_n, gw, tu, -s.ax, BARK_SIZE, off, 1.0);
            // Cut and stacked for a year: less green than the living tree.
            float grey = dot(m.albedo, float3(0.3, 0.55, 0.15));
            m.albedo = lerp(m.albedo, grey * float3(1.05, 0.95, 0.85), 0.5);
        }
        else
        {
            m = sample_mat(t_pine_c, t_pine_n, gw, tu, -s.ax, BARK_SIZE, off, 1.0);
        }
        albedo = m.albedo * lerp(1.0, m.ao, 0.8);
        nn = m.n;
    }

    // The char front: the sim's charring says how far it has got; it is
    // ragged, and runs ahead underneath, on bare wood and at the ends, and
    // an edge burnt round is charred already. Ahead of it the wood scorches.
    float under = saturate(0.5 - n.y * 0.5);
    float lead = (kind > 2.5) ? 1.0 : ((kind > 1.5) ? 0.12 : ((kind > 0.5) ? 0.2 : 0.0));
    float front = s.charring * 1.4 - 0.3 +
                  ((fbm2(uv * 9.0 + seed * 3.1, 3) - 0.5) * 0.6 + under * 0.3 + lead) * saturate(s.charring * 4.0);
    float char_amt = smoothstep(0.0, 0.3, front);
    float scorch = smoothstep(-0.15, 0.0, front) * (1.0 - char_amt);
    albedo = lerp(albedo, albedo * float3(0.50, 0.36, 0.24), scorch * 0.85);

    // The char cracks into blocks, the cracks opening as it deepens; each
    // block is a little domed and has a dull silvery sheen.
    float id;
    float w_row;
    float w_blk;
    float4 cb = char_blocks(uv, seed, id, w_row, w_blk);
    float open = char_amt * saturate(s.charring * 1.5 + 0.2);
    float crack = max(crack_cover(cb.x, w_row * open, pix), crack_cover(cb.y, w_blk * open, pix));
    crack *= smoothstep(0.4, 0.9, char_amt);
    float grain = vnoise2(uv * 700.0) * saturate(1.5 - pix * 2.0 / 0.0015);
    float3 char_col = float3(0.032, 0.029, 0.027) * (0.75 + 0.5 * id) * (0.85 + 0.3 * grain);
    char_col = lerp(char_col, float3(0.008, 0.007, 0.006), crack);
    // White ash where the char itself burns: along the blocks' edges first,
    // more as the log wastes away, less on its underside, where it drops off.
    float waste = saturate((1.0 - s.R / s.R0) * 2.0);
    float edge = 1.0 - smoothstep(0.0, 0.004, min(cb.x - w_row * open, cb.y - w_blk * open));
    float ash = saturate(waste * 0.8 + s.heat * 0.1 - 0.55 + (fbm2(uv * float2(5.0, 7.0) + seed * 2.0, 3) - 0.5) * 1.6 +
                         edge * 0.25 * s.heat);
    ash *= char_amt * (1.0 - crack) * saturate(0.3 + 0.9 * n.y);
    char_col = lerp(char_col, float3(0.36, 0.34, 0.32) * (0.8 + 0.4 * vnoise2(uv * 300.0)), ash);
    albedo = lerp(albedo, char_col, char_amt);
    // Flat-topped blocks with rounded edges, each tilted a little its own way.
    float2 bevel = sign(cb.zw) * smoothstep(0.38, 0.5, abs(cb.zw)) * 0.25 + (hash22(float2(id * 4096.0, 7.0)) - 0.5) * 0.12;
    nn = normalize(nn + (ta * bevel.x + tb * bevel.y) * char_amt * (1.0 - crack));
    float sheen = char_amt * (1.0 - crack) * (1.0 - ash) * (0.6 + 0.8 * frac(id * 7.31));
    spec = lerp(spec, 0.05, sheen);
    gloss = lerp(gloss, 20.0, sheen);

    float3 emit = 0.0;
    if (burning)
    {
        // Hot spots drift over the log slowly, mostly underneath, where the
        // coals and the flames are, and towards the ends. The cracks glow
        // first, deep down; the blocks' faces only glow dull red where it is
        // hottest, through their ash.
        float ends = saturate(1.0 - min(along, len - along) / 0.08);
        float spots = vnoise3(float3(uv * float2(8.0, 10.0), t * 0.12 + seed)) + under * 0.45 + ends * 0.2;
        spots = smoothstep(0.5, 0.85, spots);
        float breathe = 0.6 + 0.4 * vnoise3(float3(uv * 30.0, t * 0.7 + seed * 5.0));
        float g_crack = crack * (0.25 + 0.75 * spots) * (0.35 + 0.65 * under);
        float g_face = (1.0 - crack) * char_amt * spots * under * 0.35 * (1.0 - 0.5 * ash);
        float glow = s.heat * char_amt * (g_crack * 1.1 + g_face) * breathe;
        glow *= 0.7 + 0.6 * g_coal.z;
        emit = ember_color(saturate(glow) * 0.85) * 1.3;
        albedo *= 1.0 - saturate(glow) * 0.6;
    }
    surf o = make_surf(albedo, nn);
    o.emit = emit;
    o.spec = spec;
    o.gloss = gloss;
    return o;
}

/* Ash and coals in the pit's bowl, glowing under the logs, scorched earth towards the stones. */
surf bed_surface(geom g)
{
    float3 p = g.p;
    float2 q = p.xz;
    float2 o = q - float2(PIT_X, PIT_Z);
    float r = length(o);
    float3 v = voronoi2(q * 32.0);
    float lump = smoothstep(0.0, 0.25, v.y - v.x);
    float3 albedo = lerp(float3(0.30, 0.29, 0.28), float3(0.16, 0.15, 0.145), lump * 0.6);
    albedo *= 0.7 + 0.45 * fbm2(q * 14.0, 3);

    // Where the coals lie: in the middle, under the logs.
    float spread = saturate(1.0 - r / (RING_R_IN * 0.9));
    float coal = g_coal.x * spread;
    float t = g_res.z;
    float breathe = 0.55 + 0.45 * vnoise3(float3(q * 9.0, t * 0.6));
    float hot = saturate(coal * 1.6 - 0.25) * lump * breathe * (0.5 + 0.5 * v.z);
    hot *= g_coal.y;
    albedo = lerp(albedo, float3(0.05, 0.04, 0.035), saturate(coal * 1.5) * lump);

    // Towards the stones the ash thins over burnt earth.
    float edge = smoothstep(RING_R_IN * 0.55, RING_R_IN, r + (fbm2(q * 6.0, 2) - 0.5) * 0.15);
    if (edge > 0.0)
    {
        mat_sample m = sample_mat(t_burnt_c, t_burnt_n, g, float3(1.0, 0.0, 0.0), float3(0.0, 0.0, 1.0), GROUND_SIZE,
                                  float2(0.6, 0.2), 1.0);
        albedo = lerp(albedo, m.albedo * 0.7, edge);
    }
    float3 nn = normalize(g.n + float3((v.z - 0.5) * 0.4 * lump, 0.0, (frac(v.z * 7.0) - 0.5) * 0.4 * lump));
    surf s = make_surf(albedo, nn);
    s.emit = ember_color(saturate(hot)) * 1.4;
    return s;
}

// ------------------------------------------------------------ the far shore

/*
 * Where a ray from ro meets the far shore: the circle of LAKE_R round
 * (0, LAKE_CZ), from inside. Returns the distance along the ray.
 */
float far_shore_t(float3 ro, float3 rd)
{
    float2 w = rd.xz;
    float ww = max(dot(w, w), 1e-8);
    float2 o = ro.xz - float2(0.0, LAKE_CZ);
    float b = dot(o, w);
    float c = dot(o, o) - LAKE_R * LAKE_R;
    return (-b + sqrt(max(b * b - ww * c, 0.0))) / ww;
}

/* The far shore's bank, above the water, at u metres along the shore. */
float bank_height(float u)
{
    return 0.5 + 1.1 * fbm2(float2(u * 0.025, 1.3), 3);
}

/*
 * One conifer of the far shore, u metres along it from the tree's middle
 * (du) and yy above its foot: a signed distance to its outline (metres,
 * negative inside) and in across the part's half width. h and h2 are the
 * tree's random numbers, height its height. A spruce is a narrow, ragged
 * spire in tiers of drooping branches, widest at the bottom of each tier,
 * every tier its own length; a pine a bare trunk under a flat crown of a
 * few clumps.
 */
float conifer_sdf(float du, float yy, float height, bool pine, float3 h, float3 h2, float seed, out float across)
{
    float f = yy / height;
    float d;

    if (!pine)
    {
        float slim = 0.085 + 0.05 * h2.z;
        float tier_h = 0.5 + 0.35 * h.x;
        float tt = yy / tier_h + h.y * 7.0;
        float tier = frac(tt);
        float reach = 0.65 + 0.5 * hash11(floor(tt) * 13.1 + seed);
        float half_w = height * slim * pow(saturate(1.0 - f), 0.95) * lerp(1.15, 0.55, tier) * reach;
        half_w += (vnoise2(float2(du * 3.3 + seed, yy * 2.9)) - 0.5) * 0.35 * saturate(1.0 - f);
        // The leader, a thin spike at the top.
        half_w = max(half_w, 0.05);
        d = abs(du) - half_w;
        across = du / max(half_w, 0.25);
    }
    else
    {
        // The trunk, leaning a little, up into the crown.
        float lean = (h2.x - 0.5) * 0.04 * yy;
        float trunk = abs(du - lean) - 0.16 * (1.0 - 0.4 * f);
        float crown = 1e3;
        float best = 0.0;
        int j;
        trunk = (f < 0.8) ? trunk : 1e3;
        [unroll]
        for (j = 0; j < 4; j++)
        {
            float3 hj = hash33(float3(seed, j, 91.0));
            float cu = (hj.x - 0.5) * 4.0 + lean;
            float cy = (0.62 + 0.30 * (j + hj.y) / 4.0) * height;
            float rx = 2.0 + 1.8 * hj.z;
            float ry = 1.3 + 1.0 * hj.y;
            float2 e = float2((du - cu) / rx, (yy - cy) / ry);
            float dj = (length(e) - 1.0) * min(rx, ry);
            if (dj < crown)
            {
                crown = dj;
                best = e.x;
            }
        }
        crown += 0.35 * (vnoise2(float2(du * 1.7 + seed, yy * 1.9)) - 0.5);
        d = min(trunk, crown);
        across = (crown < trunk) ? best : 0.0;
    }
    return d;
}

/*
 * The trees of the far shore at u metres along it and y metres above the
 * bank, fw metres to a pixel: how much of the pixel they cover, and in
 * info how the tree is lit (x = across it, -1 to 1; y = up it, 0 to 1;
 * z = its kind, 0 spruce, 1 pine, 2 broadleaf, plus 4 for each row back
 * and a fraction below 1 that varies its colour).
 *
 * Along the bank stands a wall of broadleaf crowns (birch, alder, aspen):
 * rounded crowns wider than the gaps between them, their tops blended
 * into one lumpy canopy under a leafy, lobed edge. Conifers rise out of it
 * in three rows, the rear ones on rising ground. The rows are drawn from
 * the back, so a nearer one's outline wins where they overlap.
 */
float tree_cover(float u, float y, float fw, out float3 info)
{
    float cover = 0.0;
    int row;
    int k;

    info = float3(0.0, 0.2, 2.0);
    [unroll]
    for (row = 2; row >= 0; row--)
    {
        if (row == 0)
        {
            // The broadleaf wall, in front of the rear rows.
            static const float SP = 3.2;
            // How softly the crowns' tops blend into each other (metres).
            static const float BLEND = 0.6;
            float cell = floor(u / SP);
            float floor_top = 4.0 + 1.5 * fbm2(float2(u * 0.03, 8.0), 2);
            float sum = exp((floor_top - 10.0) / BLEND);
            float best = -1e3;
            float best_h = 0.5;
            [unroll]
            for (k = -1; k <= 1; k++)
            {
                float c = cell + k;
                float3 h = hash33(float3(c, 5.0, 19.0));
                float uc = (c + 0.5 + (h.x - 0.5) * 0.7) * SP;
                float r = 2.6 + 1.6 * h.y;
                float du = (u - uc) / r;
                float crown_top = 6.0 + 4.5 * h.z * h.z + 2.5 * fbm2(float2(u * 0.012, 3.0), 2);
                // A rounded top that keeps falling past the crown's edge, so no crown ends in a step.
                float dome = crown_top - 0.9 * r * du * du;
                sum += exp((dome - 10.0) / BLEND);
                if (dome > best)
                {
                    best = dome;
                    best_h = h.z;
                }
            }
            float top = 10.0 + BLEND * log(sum);
            // A leafy edge: lobes of foliage, and twigs and gaps finer still.
            float edge = 0.7 * (vnoise2(float2(u * 0.9, y * 0.9)) - 0.5) + 0.35 * (vnoise2(float2(u * 2.6, y * 2.6)) - 0.5) +
                         0.15 * (vnoise2(float2(u * 7.0, y * 7.0)) - 0.5);
            float cov = 1.0 - smoothstep(-fw, fw, y - top - edge);
            if (cov > 0.0)
            {
                // Lit clump by clump: each leans its own way, not the crown as one drum.
                float lean = (vnoise2(float2(u * 0.8 + 3.1, y * 0.9)) - 0.5) * 2.4;
                info = (cov >= cover) ? float3(lean, saturate(y / max(top, 1.0)), 2.0 + 0.9 * frac(best_h * 7.3)) : info;
                cover = max(cover, cov);
            }
        }
        float spacing = 2.6 + 0.8 * row;
        float base = (row == 0) ? 0.0 : row * 2.5 + 3.0 * fbm2(float2(u * 0.01, 2.0 + row), 2);
        float cell = floor(u / spacing);
        float yy = y - base;
        [unroll]
        for (k = -2; k <= 2; k++)
        {
            float c = cell + k;
            float3 h = hash33(float3(c, row * 17.0 + 3.0, 41.0));
            float3 h2 = hash33(float3(c, row * 17.0 + 9.0, 77.0));
            // Not every spot has a conifer standing out of the canopy.
            if (h2.x < 0.74 && yy > 0.0)
            {
                bool pine = h.z < 0.06;
                float height = pine ? 17.0 + 7.0 * h.y : 11.0 + 17.0 * h.y * h.y + 5.0 * h2.y;
                if (yy < height)
                {
                    float uc = (c + 0.5 + (h.x - 0.5) * 0.8) * spacing;
                    float across;
                    float d = conifer_sdf(u - uc, yy, height, pine, h, h2, c * 3.7 + row * 101.0, across);
                    float cov = 1.0 - smoothstep(-fw, fw, d);
                    if (cov > 0.0)
                    {
                        float kind = pine ? 1.0 : 0.0;
                        info = (cov >= cover) ? float3(across, yy / height, kind + row * 4.0 + 0.9 * h2.z) : info;
                        cover = max(cover, cov);
                    }
                }
            }
        }
    }
    return saturate(cover);
}

/*
 * The colour of the far shore's forest at a point lit as info says, seen
 * along rd: dark spruce, greyer pine with a ruddy trunk, the broadleaf
 * crowns from dark alder to yellow-green birch; deeper rows and low down
 * darker; lit by the sun or moon on the side facing it. tang runs along
 * the shore.
 */
float3 tree_color(float3 info, float3 tang, float3 rd, float u, float y)
{
    float row = floor(info.z / 4.0);
    float kz = info.z - row * 4.0;
    float kind = floor(kz);
    float var = saturate(frac(kz) / 0.9);
    float3 albedo;
    float3 toward = -normalize(float3(rd.x, 0.0, rd.z));
    float3 n = normalize(tang * clamp(info.x, -1.0, 1.0) * 0.8 + toward * 0.7 + UP * 0.35);
    float depth = 0.35 + 0.65 * saturate(info.y * 1.3);
    float3 diffuse;
    float3 spec;

    if (kind < 0.5)
    {
        albedo = float3(0.025, 0.040, 0.025) * (0.8 + 0.4 * var);
    }
    else if (kind < 1.5)
    {
        albedo = (info.y < 0.55) ? float3(0.09, 0.055, 0.035) : float3(0.032, 0.043, 0.025) * (0.85 + 0.3 * var);
    }
    else
    {
        float clump = vnoise2(float2(u * 0.8 + 3.1, y * 0.9)) * 0.6 + vnoise2(float2(u * 2.2, y * 2.4)) * 0.4;
        albedo = lerp(float3(0.032, 0.048, 0.022), float3(0.085, 0.10, 0.036), var * var) * (0.45 + 1.1 * clump);
    }
    albedo *= (0.7 + 0.6 * vnoise2(float2(u * 2.3, y * 2.1))) * (1.0 - 0.12 * row);
    sky_lighting(float3(0.0, 0.0, 0.0), n, toward, 0.2, 8.0, 0.7, depth, 0, diffuse, spec);
    return albedo * diffuse;
}

/* The far bank below the trees: rocks and grass at the water's edge. */
float3 bank_color(float3 rd, float u, float y)
{
    float3 albedo = float3(0.05, 0.052, 0.036) * (0.6 + 0.8 * vnoise2(float2(u * 0.9, y * 3.0)));
    float3 toward = -normalize(float3(rd.x, 0.0, rd.z));
    float3 diffuse;
    float3 spec;

    sky_lighting(float3(0.0, 0.0, 0.0), normalize(toward + UP * 0.6), toward, 0.0, 8.0, 0.8, 1.0, 0, diffuse, spec);
    return albedo * diffuse;
}

/*
 * The ridges behind the lake: forested hills about 2.5 km off and
 * mountains about 9 km off, as heights above the water against the
 * azimuth (radians from straight ahead).
 */
float hill_height(float az)
{
    return 35.0 + 120.0 * fbm2(float2(az * 2.6, 4.1), 4);
}

float mountain_height(float az)
{
    return 60.0 + 620.0 * saturate(fbm2(float2(az * 1.4, 9.3), 4) - 0.32) + 80.0 * fbm2(float2(az * 5.0, 2.0), 3);
}

/*
 * How far along the far shore, and round the ridges behind it, each run's
 * seed moves the view (metres, radians): every start shows another stretch
 * of bank and forest and other hills, the same in the lake's reflection.
 */
float far_shift()
{
    return frac(g_counts.z * 0.75487767) * 2000.0;
}

float ridge_shift()
{
    return frac(g_counts.z * 0.56984029) * 40.0;
}

/*
 * What a ray from ro sees beyond the near shore: the far shore's bank and
 * forest, the hills and mountains, or the sky, the silhouettes
 * antialiased over the pixel (px radians). with_sun: show the sun's disc
 * (not in a reflection). dist is how far it went.
 */
float3 far_color(float3 ro, float3 rd, float px, bool with_sun, out float dist)
{
    float t = far_shore_t(ro, rd);
    float3 q = ro + rd * t;
    float y = q.y - WATER_Y;
    float2 rel = q.xz - float2(0.0, LAKE_CZ);
    float u = atan2(rel.x, -rel.y) * LAKE_R + far_shift();
    float3 tang = normalize(float3(-rel.y, 0.0, rel.x));
    float fw = t * px;
    float3 col = 0.0;
    float cover = 0.0;
    float3 info;

    dist = FAR;
    // The bank, then the trees on it.
    float bank = bank_height(u);
    if (y < bank + 40.0)
    {
        float bank_cover = 1.0 - smoothstep(-fw, fw, y - bank);
        float tc = (y > bank - fw) ? tree_cover(u, y - bank, fw, info) : 0.0;
        if (bank_cover > 0.0)
        {
            col = bank_color(rd, u, y) * bank_cover;
        }
        if (tc > 0.0)
        {
            col += tree_color(info, tang, rd, u, y - bank) * tc * (1.0 - bank_cover);
        }
        cover = saturate(bank_cover + tc * (1.0 - bank_cover));
        col = aerial(col, rd, t);
    }
    if (cover < 1.0)
    {
        // The hills and the mountains, by the ray's elevation from ro.
        float horiz = length(rd.xz);
        float el = rd.y / max(horiz, 1e-5);
        float az = atan2(rd.x, -rd.z) + ridge_shift();
        float hill_el = (hill_height(az) + WATER_Y - ro.y) / 2500.0;
        float mtn_el = (mountain_height(az) + WATER_Y - ro.y) / 9000.0;
        float hpx = px * 1.2;
        float hill = 1.0 - smoothstep(-hpx, hpx, el - hill_el);
        float mtn = 1.0 - smoothstep(-hpx, hpx, el - mtn_el);
        float3 behind = 0.0;
        float3 diffuse;
        float3 spec;
        if (hill < 1.0)
        {
            behind = sky_color(rd, px, with_sun);
            if (mtn > 0.0)
            {
                float3 rock = float3(0.07, 0.07, 0.075) * (0.7 + 0.6 * vnoise2(float2(az * 300.0, el * 900.0)));
                sky_lighting(float3(0.0, 0.0, 0.0), normalize(-rd + UP * 1.5), -rd, 0.0, 8.0, 0.8, 1.0, 0, diffuse, spec);
                behind = lerp(behind, aerial(rock * diffuse, rd, 9000.0), mtn);
            }
        }
        if (hill > 0.0)
        {
            float3 forest = float3(0.03, 0.045, 0.028) * (0.6 + 0.8 * vnoise2(float2(az * 900.0, el * 2500.0)));
            sky_lighting(float3(0.0, 0.0, 0.0), normalize(-rd + UP * 0.8), -rd, 0.0, 8.0, 0.7, 1.0, 0, diffuse, spec);
            behind = lerp(behind, aerial(forest * diffuse, rd, 2500.0), hill);
        }
        col += behind * (1.0 - cover);
    }
    if (cover > 0.5)
    {
        dist = t;
    }
    return col;
}

// ------------------------------------------------------------ the water

/*
 * The lake's surface normal at xz, a pixel covering fw metres there: a few
 * trains of ripples, each faded out where it would be finer than the
 * pixels. var is the slope variance of what was faded, which roughens the
 * sun's and moon's glitter instead.
 */
float3 water_normal(float2 xz, float fw, out float var)
{
    static const float LAM[4] = { 2.6, 1.15, 0.52, 0.23 };
    static const float ANG[4] = { 0.3, -0.7, 1.4, 2.4 };
    float t = g_res.z;
    float strength = g_light.w;
    float2 g = 0.0;
    int i;

    var = 0.0;
    [unroll]
    for (i = 0; i < 4; i++)
    {
        float2 dir = float2(cos(ANG[i]), sin(ANG[i]));
        float k = TAU / LAM[i];
        float speed = sqrt(9.81 / k);
        float amp = 0.035 * strength * (1.0 - 0.15 * i);
        // Gusts: patches of ripples coming and going.
        float gust = 0.55 + 0.9 * vnoise2(xz * 0.06 + float2(t * 0.03, i * 3.1));
        float keep = saturate(1.0 - fw * 2.5 / LAM[i]);
        float ph = dot(xz, dir) * k - t * speed * k + vnoise2(xz * (0.4 / LAM[i]) + i) * 4.0;
        g += dir * cos(ph) * amp * gust * keep;
        var += amp * amp * gust * gust * (1.0 - keep * keep) * 0.5;
    }
    return normalize(float3(-g.x, 1.0, -g.y));
}

/*
 * Light reflected by the rippled water from a far light in direction l
 * with irradiance e: a microfacet (Beckmann) highlight, its roughness the
 * unresolved ripples', which spreads the sun's or moon's path of glitter.
 */
float3 glitter(float3 n, float3 v, float3 l, float3 e, float m2)
{
    float3 h = normalize(l + v);
    float nh = saturate(dot(n, h));
    float nv = max(dot(n, v), 0.02);
    // Kept off zero: with the light behind the eye, h can lie in the surface.
    float c2 = max(nh * nh, 1e-4);
    float tan2 = (1.0 - c2) / max(c2, 1e-4);
    float d = exp(-tan2 / m2) / (PI * m2 * c2 * c2);
    float f = 0.02 + 0.98 * pow(1.0 - saturate(dot(h, v)), 5.0);
    return e * d * f * saturate(dot(n, l) * 4.0) / (4.0 * nv);
}

/*
 * Glints on the water at xz, a pixel covering fx by fz metres there: the
 * path of glitter is single ripples catching the light, so it breaks into
 * sparks that twinkle, 1 on average. Where they would be finer than a
 * pixel they blend into an even 1.
 */
float glints(float2 xz, float fx, float fz)
{
    static const float2 CELL = float2(0.07, 0.2);
    float n = vnoise3(float3(xz / CELL, g_res.z * 1.7));
    // 8.6: the mean of the fourth power of value noise is about 1 / 8.6.
    float s = n * n * n * n * 8.6;
    float fine = saturate(max(fx / CELL.x, fz / CELL.y) - 0.5);
    return lerp(s, 1.0, fine);
}

/*
 * The glitter c of a far light of irradiance e, held under GLARE_CAP times
 * e: the sun's path on the water is wide, and at full strength its bloom
 * would wash over everything in front of it.
 */
float3 cap_glare(float3 c, float3 e)
{
    static const float GLARE_CAP = 30.0;
    static const float3 LUMA = float3(0.2126, 0.7152, 0.0722);
    float lc = dot(c, LUMA);
    float le = dot(e, LUMA);
    return c * min(1.0, GLARE_CAP * le / max(lc, 1e-6));
}

/*
 * The lake seen along rd at p: the far shore and the sky mirrored, by the
 * Fresnel term, over the lake bed through the water where it is shallow,
 * and the glitter of the sun and the moon. px is the pixel's angle.
 */
float3 water_color(float3 ro, float3 rd, float3 p, float px)
{
    float dist = length(p - ro);
    float var;
    float3 n = water_normal(p.xz, dist * px / max(-rd.y, 0.02) * 0.5, var);
    float3 v = -rd;
    float3 r = reflect(rd, n);
    float nv = saturate(dot(n, v));
    float fres = 0.02 + 0.98 * pow(1.0 - nv, 5.0);
    float far_dist;

    r.y = max(r.y, 0.002);
    r = normalize(r);
    float3 refl = far_color(p, r, px, false, far_dist);

    // Under the surface: the lake bed through the shallows, fading into the brown-green deep.
    float3 under = 0.0;
    float depth = WATER_Y - ground_height(p.xz);
    float3 sigma = float3(0.30, 0.11, 0.12);
    float3 amb = sky_ambient(UP) * (g_light.z / PI);
    float3 scatter_col = float3(0.018, 0.03, 0.026) * (amb + sun_light() * max(g_sun.y, 0.0) * (g_light.z / PI) +
                                                       fire_total() * (g_light.x * 0.02 / (1.0 + dist * dist * 0.02)));
    float3 rt = refract(rd, n, 0.75);
    float path = depth / max(-rt.y, 0.08);
    float3 tr = exp(-sigma * (path + depth));
    if (depth < 3.0)
    {
        geom gb;
        gb.p = p + rt * path;
        gb.n = UP;
        gb.dpdx = float3(dist * px, 0.0, 0.0);
        gb.dpdy = float3(0.0, 0.0, dist * px / max(-rd.y, 0.05));
        mat_sample m = sample_mat(t_pebbles_c, t_pebbles_n, gb, float3(1.0, 0.0, 0.0), float3(0.0, 0.0, 1.0), GROUND_SIZE,
                                  float2(0.31, 0.17), 1.0);
        float3 albedo = m.albedo * 0.7 * lerp(1.0, 0.35, saturate(depth * 0.6));
        float3 diffuse;
        float3 spec;
        scene_lighting(gb.p, UP, v, 0.0, 8.0, m.ao, CAST_FIGURES, diffuse, spec);
        under = albedo * diffuse * exp(-sigma * depth);
    }
    under = under * tr + scatter_col * (1.0 - tr);

    float3 col = refl * fres + under * (1.0 - fres);
    float m2 = clamp(0.0016 + var * 2.0, 0.0016, 0.08);
    float sparks = glints(p.xz, dist * px, dist * px / max(-rd.y, 0.02));
    float3 sun = sun_light();
    float3 moon = moon_light();
    col += cap_glare(glitter(n, v, g_sun.xyz, sun, m2) * sparks, sun) * (g_light.z * 0.9);
    col += glitter(n, v, g_moon.xyz, moon, m2) * sparks * (g_light.z * 6.0);
    return col;
}

// ------------------------------------------------------------ the flames

/* Flames and smoke on the fire plane between the camera and an opaque hit at t_hit. */
float3 add_fire(float3 ro, float3 rd, float t_hit, float3 col)
{
    float3 result = col;

    if (rd.z < 0.0)
    {
        float tf = (FIRE_Z - ro.z) / rd.z;
        // The flames are drawn on a sheet through the middle of the pit, but
        // real ones have depth. A log that slants through the sheet would
        // otherwise show a hard line where it crosses it, bare in front and
        // ablaze behind, so the flames fade in over a band either side.
        float behind = (t_hit - tf) * -rd.z;
        float cover = smoothstep(-0.08, 0.14, behind);
        if (cover > 0.0)
        {
            float3 p = ro + rd * tf;
            float2 uv = float2((p.x - FIRE_X0) / (FIRE_X1 - FIRE_X0), (p.y - FIRE_Y0) / (FIRE_Y1 - FIRE_Y0));
            if (uv.x > 0.0 && uv.x < 1.0 && uv.y > 0.0 && uv.y < 1.0)
            {
                // A little rising distortion adds detail finer than the grid.
                float t = g_res.z;
                float2 wob = float2(vnoise2(float2(p.x * 70.0, p.y * 45.0 - t * 5.0)) - 0.5,
                                    vnoise2(float2(p.x * 55.0 + 9.0, p.y * 60.0 - t * 6.5)) - 0.5);
                uv += wob * float2(2.2 / SIM_NX, 2.2 / SIM_NY);
                float4 s = t_fire.SampleLevel(s_linear, float2(uv.x, uv.y), 0);
                // Out of doors the simulation's edges are open air: fade out
                // towards them, and by depth as above.
                float edge = smoothstep(1.0, 0.8, uv.y) * smoothstep(0.0, 0.08, uv.x) * smoothstep(1.0, 0.92, uv.x)
                           * cover;
                float3 e = fire_emission(s.x) * edge;
                // Smoke thins out as it rises, long before the top of the
                // simulation, where it would otherwise pile up under a lid.
                float smoke = (1.0 - exp(-s.z * 1.1)) * edge * smoothstep(1.0, 0.45, uv.y);
                // Smoke is lit by the fire under it and by the daylight.
                float3 smoke_col = float3(0.04, 0.035, 0.03) * g_res.w + sky_ambient(UP) * (0.18 * g_light.z / PI);
                result = result * (1.0 - smoke * 0.8) + smoke_col * smoke + e;
            }
        }
    }
    return result;
}

// ----------------------------------------------------------------- main

/* Shade an opaque hit near the camera: the ground, the bed, a stone or a log. */
float3 shade_near(float3 ro, float3 rd, hit_t h)
{
    float3 p = ro + rd * h.t;
    float3 v = -rd;
    geom g = make_geom(ro, p, h.n);
    float2 o = p.xz - float2(PIT_X, PIT_Z);
    float r2 = dot(o, o);
    // The far light that matters most casts the shadows: the sun by day, the moon by night.
    float key = sun_key();
    float3 diffuse;
    float3 spec;
    float3 col;

    if (h.mat == M_GROUND)
    {
        surf s = ground_surface(g);
        float ao = (r2 < 2.0) ? pit_ao(p, h.n) : 1.0;
        float sky_vis = key_shadow(p + h.n * 0.005, key);
        ao *= prop_ao(p, h.n) * figures_ao(p, h.n);
        outdoor_lighting(p, s.n, v, 0.0, s.gloss, ao, sky_vis, CAST_ALL, diffuse, spec);
        col = s.albedo * diffuse + spec * s.spec + s.emit;
    }
    else
    {
        surf s;
        if (h.mat == M_STONE)
        {
            s = stone_surface(g, (int)h.info.x);
        }
        else if (h.mat == M_BED)
        {
            s = bed_surface(g);
        }
        else
        {
            s = log_surface(g, get_log((int)h.info.x), h.info.y, true);
        }
        float ao = pit_ao(p, h.n);
        float sky_vis = key_shadow(p + h.n * 0.01, key);
        sky_lighting(p, s.n, v, 0.0, s.gloss, ao, sky_vis, CAST_ALL, diffuse, spec);
        col = fire_light_pit(p, s, v, ao) + s.albedo * diffuse + spec * s.spec + s.emit;
    }
    return col;
}

ps_out ps_scene(vs_out input)
{
    float2 pix = input.pos.xy;
    float3 ro = g_cam.xyz;
    float3 rd = camera_ray(pix);
    float px = 1.0 / g_proj.x;
    float3 col;
    float t_depth;
    float near;
    ps_out o;

    s_rd_x = camera_ray(pix + float2(1.0, 0.0));
    s_rd_y = camera_ray(pix + float2(0.0, 1.0));

    hit_t h = trace_ground(ro, rd);
    trace_ring(ro, rd, h);
    trace_logs(ro, rd, h);

    // Alpha marks what is near (the ground, the bed, stones and logs) for the
    // anti-aliasing after tone mapping. The sky, its stars, the far shore
    // and the water's glitter are fine detail on purpose and stay as they
    // are. It is set in each branch, after the shading: testing h.mat at the
    // end kept it alive through all of the shading and cost 0.5 ms a frame.
    if (h.mat == M_NONE)
    {
        col = far_color(ro, rd, px, true, t_depth);
        near = 0.0;
    }
    else if (h.mat == M_WATER)
    {
        col = water_color(ro, rd, ro + rd * h.t, px);
        t_depth = h.t;
        near = 0.0;
    }
    else
    {
        col = shade_near(ro, rd, h);
        t_depth = h.t;
        near = 1.0;
    }
    col = add_fire(ro, rd, t_depth, col);

    o.color = float4(max(col, 0.0), near);
    o.depth = depth_of(t_depth * -rd.z);
    return o;
}
