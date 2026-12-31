/*
 * Fireplace - post processing.
 *
 * A fullscreen-triangle vertex shader, the bloom mip chain (13-tap
 * downsample, tent upsample), the composite (heat shimmer over the fire,
 * bloom, ACES tone mapping, vignette, sRGB encoding) and the last pass:
 * FXAA over the near things, and dithering.
 */

Texture2D g_tex0 : register(t0);
Texture2D g_tex1 : register(t1);
SamplerState g_linear : register(s0);

cbuffer post_constants : register(b0)
{
    float2 g_src_texel;       // 1 / size of the texture being sampled
    float  g_karis;           // 1 on the first downsample: tame single bright pixels
    float  g_radius;          // upsample filter radius in source texels
    float  g_bloom_strength;
    float  g_exposure;
    float  g_time;
    float  g_shimmer;         // heat shimmer amplitude, in screen heights
    float2 g_out_size;        // output size in pixels
    float2 g_pad;
    float4 g_shimmer_rect;    // uv rectangle the shimmer is confined to (the fire and above)
};

struct vs_out
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

vs_out vs_fullscreen(uint id : SV_VertexID)
{
    vs_out o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = uv;
    return o;
}

float luma(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 tap(float2 uv)
{
    return g_tex0.SampleLevel(g_linear, uv, 0).rgb;
}

float4 ps_downsample(vs_out input) : SV_Target
{
    float2 t = g_src_texel;
    float2 uv = input.uv;

    float3 a = tap(uv + t * float2(-2.0, -2.0));
    float3 b = tap(uv + t * float2( 0.0, -2.0));
    float3 c = tap(uv + t * float2( 2.0, -2.0));
    float3 d = tap(uv + t * float2(-2.0,  0.0));
    float3 e = tap(uv);
    float3 f = tap(uv + t * float2( 2.0,  0.0));
    float3 g = tap(uv + t * float2(-2.0,  2.0));
    float3 h = tap(uv + t * float2( 0.0,  2.0));
    float3 k = tap(uv + t * float2( 2.0,  2.0));
    float3 j0 = tap(uv + t * float2(-1.0, -1.0));
    float3 j1 = tap(uv + t * float2( 1.0, -1.0));
    float3 j2 = tap(uv + t * float2(-1.0,  1.0));
    float3 j3 = tap(uv + t * float2( 1.0,  1.0));

    float3 result;
    if (g_karis > 0.5)
    {
        float3 g0 = (j0 + j1 + j2 + j3) * 0.25;
        float3 g1 = (a + b + d + e) * 0.25;
        float3 g2 = (b + c + e + f) * 0.25;
        float3 g3 = (d + e + g + h) * 0.25;
        float3 g4 = (e + f + h + k) * 0.25;
        float w0 = 0.5 / (1.0 + luma(g0));
        float w1 = 0.125 / (1.0 + luma(g1));
        float w2 = 0.125 / (1.0 + luma(g2));
        float w3 = 0.125 / (1.0 + luma(g3));
        float w4 = 0.125 / (1.0 + luma(g4));
        result = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / (w0 + w1 + w2 + w3 + w4);
    }
    else
    {
        result = e * 0.125
               + (a + c + g + k) * 0.03125
               + (b + d + f + h) * 0.0625
               + (j0 + j1 + j2 + j3) * 0.125;
    }
    return float4(max(result, 0.0), 1.0);
}

float4 ps_upsample(vs_out input) : SV_Target
{
    float2 t = g_src_texel * g_radius;
    float2 uv = input.uv;

    float3 s = tap(uv) * 4.0;
    s += (tap(uv + float2(-t.x, 0.0)) + tap(uv + float2(t.x, 0.0))
        + tap(uv + float2(0.0, -t.y)) + tap(uv + float2(0.0, t.y))) * 2.0;
    s += tap(uv + float2(-t.x, -t.y)) + tap(uv + float2(t.x, -t.y))
       + tap(uv + float2(-t.x, t.y)) + tap(uv + float2(t.x, t.y));
    return float4(s / 16.0, 1.0);
}

float hash12(float2 p)
{
    float3 p3 = frac(p.xyx * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float value_noise(float2 p)
{
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash12(i);
    float b = hash12(i + float2(1.0, 0.0));
    float c = hash12(i + float2(0.0, 1.0));
    float d = hash12(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

/* ACES filmic curve (Narkowicz fit). */
float3 aces(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

float3 to_srgb(float3 c)
{
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055;
    return (c <= 0.0031308) ? lo : hi;
}

float4 ps_composite(vs_out input) : SV_Target
{
    float2 uv = input.uv;
    float aspect = g_out_size.x / g_out_size.y;

    // Heat shimmer: small rising ripples in front of the opening, fading out above it.
    float2 r = g_shimmer_rect.zw - g_shimmer_rect.xy;
    float2 q = (uv - g_shimmer_rect.xy) / r;
    float mask = smoothstep(0.0, 0.15, q.x) * smoothstep(1.0, 0.85, q.x) * smoothstep(0.0, 0.3, q.y) * smoothstep(1.0, 0.6, q.y);
    float2 sp = float2(uv.x * aspect, uv.y) * 30.0;
    float rx = value_noise(sp + float2(0.0, g_time * 4.0)) - 0.5;
    float ry = value_noise(sp * 1.3 + float2(5.2, g_time * 5.0)) - 0.5;
    float2 off = float2(rx / aspect, ry) * g_shimmer * mask;

    float4 hdr = g_tex0.SampleLevel(g_linear, uv + off, 0);
    float3 bloom = g_tex1.SampleLevel(g_linear, uv, 0).rgb;
    float3 c = (hdr.rgb + bloom * g_bloom_strength) * g_exposure;

    float2 vq = (uv - 0.5) * float2(1.0, 1.4);
    c *= 1.0 - 0.30 * smoothstep(0.1, 0.8, dot(vq, vq));

    // The scene's alpha, which marks the near things, goes on to ps_fxaa.
    return float4(to_srgb(aces(c)), saturate(hdr.a));
}

// ------------------------------------------------------------------ FXAA

/*
 * After Timothy Lottes' FXAA 3.11 (the PC "quality" version, preset 29).
 * A pixel whose neighbours differ enough in luma is on an edge. The edge
 * runs along the axis with the smaller second differences; it is followed
 * both ways until the luma along it changes, and the pixel takes a share
 * of its neighbour across the edge by how near it is to the edge's end,
 * which turns a stair into a slope. Lone pixels that stand out from all
 * eight neighbours (the sub-pixel case) are softened by FXAA_SUBPIX.
 */
#define FXAA_STEPS 12
static const float FXAA_STEP[FXAA_STEPS] = { 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0 };
static const float FXAA_EDGE = 0.125;       // contrast an edge needs, relative to its brightest pixel
static const float FXAA_EDGE_MIN = 0.0312;  // and at least this, so dark noise is left alone
static const float FXAA_SUBPIX = 0.6;       // 0 keeps lone pixels sharp, 1 softens them most

float fxaa_luma(float3 c)
{
    return dot(c, float3(0.299, 0.587, 0.114));
}

float4 ldr_tap(float2 uv)
{
    return g_tex0.SampleLevel(g_linear, uv, 0);
}

/* The anti-aliased colour at uv, given the luma there and at its four neighbours. */
float3 fxaa_blend(float2 uv, float lm, float ln, float ls, float le, float lw, float range)
{
    float2 tx = g_src_texel;
    float lnw = fxaa_luma(ldr_tap(uv + float2(-tx.x, -tx.y)).rgb);
    float lne = fxaa_luma(ldr_tap(uv + float2(tx.x, -tx.y)).rgb);
    float lsw = fxaa_luma(ldr_tap(uv + float2(-tx.x, tx.y)).rgb);
    float lse = fxaa_luma(ldr_tap(uv + float2(tx.x, tx.y)).rgb);

    // A horizontal edge has its contrast across the rows.
    float edge_h = abs(lnw + lsw - 2.0 * lw) + abs(ln + ls - 2.0 * lm) * 2.0 + abs(lne + lse - 2.0 * le);
    float edge_v = abs(lnw + lne - 2.0 * ln) + abs(lw + le - 2.0 * lm) * 2.0 + abs(lsw + lse - 2.0 * ls);
    bool horz = edge_h >= edge_v;

    // Across the edge, towards whichever neighbour differs more.
    float l_neg = horz ? ln : lw;
    float l_pos = horz ? ls : le;
    bool to_neg = abs(l_neg - lm) >= abs(l_pos - lm);
    float gradient = max(abs(l_neg - lm), abs(l_pos - lm));
    float across = (horz ? tx.y : tx.x) * (to_neg ? -1.0 : 1.0);
    float l_edge = (lm + (to_neg ? l_neg : l_pos)) * 0.5;
    bool m_below = lm < l_edge;
    float scaled = gradient * 0.25;

    // Follow the edge both ways, sampling half a pixel across it (between
    // the two rows), until the luma there leaves the edge's.
    float2 along = horz ? float2(tx.x, 0.0) : float2(0.0, tx.y);
    float2 pos_b = uv + (horz ? float2(0.0, across) : float2(across, 0.0)) * 0.5;
    float2 pn = pos_b - along * FXAA_STEP[0];
    float2 pp = pos_b + along * FXAA_STEP[0];
    float end_n = fxaa_luma(ldr_tap(pn).rgb) - l_edge;
    float end_p = fxaa_luma(ldr_tap(pp).rgb) - l_edge;
    bool done_n = abs(end_n) >= scaled;
    bool done_p = abs(end_p) >= scaled;
    int i;
    for (i = 1; i < FXAA_STEPS && !(done_n && done_p); i++)
    {
        if (!done_n)
        {
            pn -= along * FXAA_STEP[i];
            end_n = fxaa_luma(ldr_tap(pn).rgb) - l_edge;
            done_n = abs(end_n) >= scaled;
        }
        if (!done_p)
        {
            pp += along * FXAA_STEP[i];
            end_p = fxaa_luma(ldr_tap(pp).rgb) - l_edge;
            done_p = abs(end_p) >= scaled;
        }
    }

    // Blend by the distance to the nearer end, but only if that end steps
    // the other way from this pixel: otherwise the pixel is not on the stair.
    float dist_n = horz ? (uv.x - pn.x) : (uv.y - pn.y);
    float dist_p = horz ? (pp.x - uv.x) : (pp.y - uv.y);
    bool nearer_n = dist_n < dist_p;
    float dist = min(dist_n, dist_p);
    bool good = nearer_n ? ((end_n < 0.0) != m_below) : ((end_p < 0.0) != m_below);
    float offset = good ? 0.5 - dist / (dist_n + dist_p) : 0.0;

    // The sub-pixel case: how far this pixel stands out from the 3x3 average.
    float avg = ((ln + ls + le + lw) * 2.0 + lnw + lne + lsw + lse) / 12.0;
    float sub = saturate(abs(avg - lm) / range);
    sub = sub * sub * (3.0 - 2.0 * sub);
    offset = max(offset, sub * sub * FXAA_SUBPIX);

    float2 p = uv + (horz ? float2(0.0, across) : float2(across, 0.0)) * offset;
    return ldr_tap(p).rgb;
}

/*
 * The last pass, at the output's size: FXAA where the composite's alpha
 * marks something near (or next to it), then dithering to 8 bits.
 */
float4 ps_fxaa(vs_out input) : SV_Target
{
    float2 uv = input.uv;
    float2 tx = g_src_texel;
    float4 cm = ldr_tap(uv);
    float4 cn = ldr_tap(uv + float2(0.0, -tx.y));
    float4 cs = ldr_tap(uv + float2(0.0, tx.y));
    float4 ce = ldr_tap(uv + float2(tx.x, 0.0));
    float4 cw = ldr_tap(uv + float2(-tx.x, 0.0));
    float near = max(cm.a, max(max(cn.a, cs.a), max(ce.a, cw.a)));
    float lm = fxaa_luma(cm.rgb);
    float ln = fxaa_luma(cn.rgb);
    float ls = fxaa_luma(cs.rgb);
    float le = fxaa_luma(ce.rgb);
    float lw = fxaa_luma(cw.rgb);
    float hi = max(lm, max(max(ln, ls), max(le, lw)));
    float lo = min(lm, min(min(ln, ls), min(le, lw)));
    float range = hi - lo;
    float3 c = cm.rgb;

    if (near > 0.0 && range >= max(FXAA_EDGE_MIN, hi * FXAA_EDGE))
    {
        c = lerp(c, fxaa_blend(uv, lm, ln, ls, le, lw, range), near);
    }
    c += (hash12(input.pos.xy + frac(g_time) * 97.0) - 0.5) / 255.0;
    return float4(c, 1.0);
}
