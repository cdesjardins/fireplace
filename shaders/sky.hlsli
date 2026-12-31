/*
 * Fireplace - the sky over the lake: the atmosphere, the sun, the moon,
 * the stars, the Milky Way and shooting stars.
 *
 * The atmosphere is single scattering (Rayleigh, Mie and the ozone layer's
 * absorption, which keeps the twilight sky blue) through a spherical
 * atmosphere round the planet, lit by the sun and the moon. A compute pass
 * (sky.hlsl) works it out once a frame into a table of sky colour by
 * direction, and from that the sky's ambient light on surfaces facing six
 * ways and the colour of the sun and moon light at the ground. Everything
 * The Milky Way's glow and the night's airglow go into the table too, as
 * they turn with the stars. The rest is drawn per pixel: the discs of the
 * sun and the moon (its phase from where the sun is), stars on a grid of
 * cells over the celestial sphere, more of them along the galactic plane,
 * and up to MAX_METEORS shooting stars the CPU sets going.
 *
 * Directions are world directions: x north, y up, z east. The CPU gives
 * the rotation to celestial (equatorial) coordinates for the stars.
 */
#ifndef SKY_HLSLI
#define SKY_HLSLI

#include "common.hlsli"

// The sky table (SKY_LUT_W x SKY_LUT_H, world_dims.h): azimuth across (0 =
// west, straight ahead, increasing to the north), elevation up, packed
// closer near the horizon. Its SKY_AUX_COUNT extra texels (t_sky_aux):
// ambient on surfaces facing +x, -x, +y, -y, +z, -z, then the sun's and the
// moon's light at the ground.
#define SKY_AUX_SUN 6
#define SKY_AUX_MOON 7

SamplerState s_linear : register(s0);
#ifndef SKY_CS
Texture2D<float4> t_sky : register(t7);
Texture2D<float4> t_sky_aux : register(t8);
#endif

// --------------------------------------------------------- the atmosphere
//
// Lengths in km. Coefficients from Bruneton's and Hillaire's models.

static const float R_EARTH = 6360.0;
static const float R_TOP = 6420.0;
static const float VIEW_ALT = 0.25;
static const float3 BETA_R = float3(5.802e-3, 13.558e-3, 33.1e-3);
static const float BETA_M = 3.996e-3;
static const float BETA_M_EXT = 4.40e-3;
static const float3 BETA_O = float3(0.650e-3, 1.881e-3, 0.085e-3);
static const float H_R = 8.0;
static const float H_M = 1.2;
static const float MIE_G = 0.78;

// The light. The sun's irradiance sets the scale of everything outdoors
// against the fire; the moon's is far brighter than nature's (1/400000 of
// the sun) so a moonlit night shows the shore.
static const float SUN_E = 6.0;
static const float MOON_RATIO = 1.0 / 160.0;
static const float SUN_RADIUS = 0.0050;      // angular radius, radians (a little over the true 0.00465)
static const float MOON_RADIUS = 0.0058;
// The night sky's own faint glow (airglow), where nothing lights it.
/*
 * The night sky is drawn as a long exposure shows it, a good deal brighter
 * than an eye beside a fire would see it, so that the treeline stands out
 * against it: the Milky Way by NIGHT_GAIN, the airglow more (it would
 * otherwise sink into the tone curve's toe); stars() lifts the faint stars.
 */
static const float NIGHT_GAIN = 5.0;
static const float3 AIRGLOW = float3(0.0095, 0.0125, 0.023);

/* Rayleigh, Mie and ozone densities at height h (km). */
float3 air_density(float h)
{
    return float3(exp(-h / H_R), exp(-h / H_M), max(0.0, 1.0 - abs(h - 25.0) / 15.0));
}

float3 air_extinction(float3 d)
{
    return BETA_R * d.x + BETA_M_EXT * d.y + BETA_O * d.z;
}

/* Distance along d from o (inside the sphere) to where it leaves the sphere of radius r round the planet's centre. */
float sphere_exit(float3 o, float3 d, float r)
{
    float b = dot(o, d);
    float c = dot(o, o) - r * r;
    return -b + sqrt(max(b * b - c, 0.0));
}

/* Distance along d from o to the ground, or -1 if the ray misses the planet. */
float ground_hit(float3 o, float3 d)
{
    float b = dot(o, d);
    float c = dot(o, o) - R_EARTH * R_EARTH;
    float h = b * b - c;
    float t = -1.0;

    if (h >= 0.0 && b < 0.0)
    {
        t = -b - sqrt(h);
    }
    return t;
}

/* Transmittance from the point p up to the light in direction l, or 0 in the planet's shadow. */
float3 transmittance_to(float3 p, float3 l)
{
    float3 result = 0.0;

    if (ground_hit(p, l) < 0.0)
    {
        float t_end = sphere_exit(p, l, R_TOP);
        float3 depth = 0.0;
        int i;
        [loop]
        for (i = 0; i < 8; i++)
        {
            float t = (i + 0.5) / 8.0 * t_end;
            float h = length(p + l * t) - R_EARTH;
            depth += air_extinction(air_density(h)) * (t_end / 8.0);
        }
        result = exp(-depth);
    }
    return result;
}

float phase_rayleigh(float mu)
{
    return 3.0 / (16.0 * PI) * (1.0 + mu * mu);
}

/* Cornette-Shanks. */
float phase_mie(float mu)
{
    float g2 = MIE_G * MIE_G;
    return 3.0 / (8.0 * PI) * (1.0 - g2) * (1.0 + mu * mu) / ((2.0 + g2) * pow(max(1.0 + g2 - 2.0 * MIE_G * mu, 1e-4), 1.5));
}

/* The sun's light above the atmosphere. */
float3 sun_irradiance()
{
    return SUN_E * float3(1.0, 0.98, 0.95);
}

/* The moon's light above the atmosphere: g_moon.w is the lit fraction of its disc. */
float3 moon_irradiance()
{
    float k = g_moon.w;
    return SUN_E * MOON_RATIO * float3(0.92, 0.95, 1.0) * k * sqrt(k);
}

// ------------------------------------------------------- the night sky

/*
 * The celestial (equatorial) direction of d. Each run's seed turns the
 * stars about the pole by an angle of its own, as another night of the
 * year would, so the Milky Way crosses the sky somewhere new.
 */
float3 celestial(float3 d)
{
    float3 c = float3(dot(g_cel[0].xyz, d), dot(g_cel[1].xyz, d), dot(g_cel[2].xyz, d));
    float a = frac(g_counts.z * 0.61803399) * TAU;
    float s = sin(a);
    float k = cos(a);
    return float3(k * c.x - s * c.y, s * c.x + k * c.y, c.z);
}

/* Galactic coordinates (J2000) of a celestial direction: x = toward the centre, z = the north galactic pole. */
float3 galactic(float3 c)
{
    return float3(dot(float3(-0.0548756, -0.8734371, -0.4838350), c),
                  dot(float3(0.4941094, -0.4448296, 0.7469822), c),
                  dot(float3(-0.8676661, -0.1980764, 0.4559838), c));
}

/* How bright the Milky Way is at galactic direction g, before its dust. */
float milky_way(float3 g)
{
    float l = atan2(g.y, g.x);
    float b = g.z;
    // Wider and brighter towards the centre (Sagittarius), thin towards the anticentre.
    float centre = 0.5 + 0.5 * cos(l);
    float width = 0.09 + 0.09 * centre;
    float band = exp(-b * b / (width * width));
    float bulge = exp(-(l * l * 0.9 + b * b * 30.0)) * 1.6;
    // Patchy star clouds, and the dark lanes of dust along the middle (the Great Rift).
    float clouds = fbm3(g * 13.0, 5);
    float lanes = smoothstep(0.42, 0.72, fbm3(g * 16.0 + 3.1, 4)) * exp(-b * b / (width * width * 0.25)) * (0.4 + 0.6 * centre);
    return (band * (0.35 + 0.65 * centre) + bulge) * (0.45 + 1.1 * clouds) * (1.0 - 0.8 * lanes);
}

/* What the table adds to the atmosphere along d: the airglow, and the Milky Way at night. */
float3 night_glow(float3 d)
{
    float air = exp(-0.12 / max(d.y + 0.035, 0.02));
    // Brightest low down, where the eye looks through the most of it.
    float3 col = AIRGLOW * saturate(d.y * 4.0 + 0.4) * (0.55 + 0.45 * exp(-max(d.y, 0.0) * 5.0));
    if (g_sky.y > 0.001 && d.y > -0.05)
    {
        col += float3(1.0, 0.92, 0.84) * milky_way(galactic(celestial(d))) * (0.0022 * NIGHT_GAIN * g_sky.y * air);
    }
    return col;
}

// ------------------------------------------------------------- the table

float2 sky_uv(float3 d)
{
    float az = atan2(d.x, -d.z);
    float el = asin(clamp(d.y, -1.0, 1.0));
    float v = 0.5 + 0.5 * sign(el) * sqrt(abs(el) / (0.5 * PI));
    return float2(az / TAU + 0.5, 1.0 - v);
}

float3 sky_dir(float2 uv)
{
    float az = (uv.x - 0.5) * TAU;
    float v = 1.0 - uv.y;
    float s = (v - 0.5) * 2.0;
    float el = sign(s) * s * s * 0.5 * PI;
    return float3(sin(az) * cos(el), sin(el), -cos(az) * cos(el));
}

#ifndef SKY_CS

/* The atmosphere's colour looking along d (no sun or moon disc, no stars). */
float3 sky_lut(float3 d)
{
    return t_sky.SampleLevel(s_linear, sky_uv(d), 0).rgb;
}

/* Sky light on a surface facing n: the six-way ambient cube, before occlusion. */
float3 sky_ambient(float3 n)
{
    float3 n2 = n * n;
    float3 x = t_sky_aux.Load(int3((n.x >= 0.0) ? 0 : 1, 0, 0)).rgb;
    float3 y = t_sky_aux.Load(int3((n.y >= 0.0) ? 2 : 3, 0, 0)).rgb;
    float3 z = t_sky_aux.Load(int3((n.z >= 0.0) ? 4 : 5, 0, 0)).rgb;
    return x * n2.x + y * n2.y + z * n2.z;
}

/* The sun's light at the ground, facing it (zero when it has set). */
float3 sun_light()
{
    return t_sky_aux.Load(int3(SKY_AUX_SUN, 0, 0)).rgb;
}

float3 moon_light()
{
    return t_sky_aux.Load(int3(SKY_AUX_MOON, 0, 0)).rgb;
}

/*
 * Haze between the eye and something dist metres away along d: its colour
 * fades into the sky's at the horizon in that direction.
 */
float3 aerial(float3 col, float3 d, float dist)
{
    float3 hd = normalize(float3(d.x, max(d.y, 0.0) * 0.5 + 0.01, d.z));
    float3 fog = sky_lut(hd);
    float3 tr = exp(-dist * (BETA_R * 1.0 + BETA_M_EXT * 1.6) * 0.001);
    return col * tr + fog * (1.0 - tr);
}

// --------------------------------------------------------------- stars

/*
 * Stars round direction d, each a little Gaussian a pixel wide: px is the
 * angle one pixel covers, a sky of them drawn afresh for each run's seed.
 * One star at most per cell of a grid on each face of a cube round the
 * celestial sphere, kept off the cell's edges so only the pixel's own
 * cell can light it. A star's magnitude comes from a
 * uniform hash through a power law, which gives about the right number of
 * stars per magnitude (some 6000 to the naked eye over the whole sky).
 */
float3 stars(float3 d, float px)
{
    static const float N = 150.0;
    float3 c = celestial(d);
    float3 a = abs(c);
    float3 col = 0.0;
    float face;
    float2 uv;
    float3 ax_u;
    float3 ax_v;
    float3 ax_w;

    if (a.x >= a.y && a.x >= a.z)
    {
        face = (c.x > 0.0) ? 0.0 : 1.0;
        ax_w = float3(sign(c.x), 0.0, 0.0);
        ax_u = float3(0.0, 1.0, 0.0);
        ax_v = float3(0.0, 0.0, 1.0);
    }
    else if (a.y >= a.z)
    {
        face = (c.y > 0.0) ? 2.0 : 3.0;
        ax_w = float3(0.0, sign(c.y), 0.0);
        ax_u = float3(0.0, 0.0, 1.0);
        ax_v = float3(1.0, 0.0, 0.0);
    }
    else
    {
        face = (c.z > 0.0) ? 4.0 : 5.0;
        ax_w = float3(0.0, 0.0, sign(c.z));
        ax_u = float3(1.0, 0.0, 0.0);
        ax_v = float3(0.0, 1.0, 0.0);
    }
    float w = dot(c, ax_w);
    uv = float2(dot(c, ax_u), dot(c, ax_v)) / w;
    float2 g = (uv * 0.5 + 0.5) * N;
    float2 cell = floor(g);
    // A sky of stars of its own for each run's seed (a whole number, as the hash floors it).
    float3 h = hash33(float3(cell, face * 131.0 + 7.0 + g_counts.z * 1000.0));
    float3 gal = galactic(c);
    // More stars along the galactic plane; the cube's corner cells are smaller.
    float density = (0.55 + 1.6 * exp(-gal.z * gal.z / 0.04)) / pow(1.0 + dot(uv, uv), 1.5) * 0.75;
    if (h.z < density)
    {
        float2 sp = cell + 0.2 + 0.6 * h.xy;
        float2 suv = sp / N * 2.0 - 1.0;
        float3 sd = normalize(ax_w + ax_u * suv.x + ax_v * suv.y);
        float r = h.z / max(density, 1e-4);
        // Magnitudes from about -1.5 (r near 0) to 9.5.
        float mag = max(9.5 + 2.2 * log10(max(r, 1e-6)), -1.5);
        // Compressed: the faint stars lifted more than the bright ones (mag 0
        // four times, mag 6 twelve times), as a long exposure shows them.
        float flux = 5.0e-6 * pow(10.0, -0.32 * mag);
        float3 e = sd - c;
        float dist2 = dot(e, e) / (px * px);
        // Bright stars bloom a touch wider than a pixel.
        float sigma = 0.62 + 0.25 * saturate(1.0 - mag * 0.35);
        float psf = exp(-dist2 / (2.0 * sigma * sigma)) / (2.0 * PI * sigma * sigma * px * px);
        // Colour from blue-white to orange, mostly white.
        float tc = hash11(h.x * 917.0 + h.y * 31.0);
        float3 tint = lerp(float3(0.75, 0.85, 1.0), float3(1.0, 0.97, 0.92), smoothstep(0.1, 0.4, tc));
        tint = lerp(tint, float3(1.0, 0.78, 0.55), smoothstep(0.75, 0.95, tc));
        // Twinkling: stronger lower down, through more air.
        float tw = 1.0 + (0.55 - 0.4 * saturate(d.y * 3.0)) * (vnoise2(float2(g_res.z * 7.0, tc * 97.0)) - 0.5);
        col = tint * flux * psf * tw;
    }
    return col;
}

// ----------------------------------------------------- the sun and moon

/* The sun's disc, limb-darkened, seen along d: its brightness is capped for the bloom's sake. */
float3 sun_disc(float3 d, float px)
{
    float3 s = g_sun.xyz;
    float c = dot(d, s);
    float3 col = 0.0;

    if (c > cos(SUN_RADIUS + 4.0 * px))
    {
        float ang = acos(min(c, 1.0));
        float edge = saturate((SUN_RADIUS - ang) / px + 0.5);
        float mu = sqrt(saturate(1.0 - (ang * ang) / (SUN_RADIUS * SUN_RADIUS)));
        float limb = 0.4 + 0.6 * mu;
        col = sun_light() * (limb * edge * 300.0);
    }
    return col;
}

/*
 * The moon's disc seen along d, lit from the sun's direction (its phase),
 * with maria and a faint earthshine on the dark side.
 */
float3 moon_disc(float3 d, float px, out float cover)
{
    float3 m = g_moon.xyz;
    float c = dot(d, m);
    float3 col = 0.0;

    cover = 0.0;
    if (c > cos(MOON_RADIUS + 3.0 * px))
    {
        float3 q = (d - m * c) / MOON_RADIUS;
        float q2 = dot(q, q);
        float ang = sqrt(q2) * MOON_RADIUS;
        cover = saturate((MOON_RADIUS - ang) / px + 0.5);
        // The surface facing us at this point, and the sun on it.
        float3 n = q - m * sqrt(saturate(1.0 - q2));
        float lit = saturate(dot(n, g_sun.xyz) * 1.5);
        // Maria fixed to the moon's face: a basis from the moon's direction and the celestial pole.
        float3 pole = normalize(float3(g_cel[2].x, g_cel[2].y, g_cel[2].z));
        float3 east = normalize(cross(pole, m) + 1e-5);
        float3 north = cross(m, east);
        float2 f = float2(dot(q, east), dot(q, north));
        float maria = smoothstep(0.45, 0.7, fbm2(f * 2.2 + float2(3.7, 1.3), 4));
        float craters = fbm2(f * 9.0 + 11.0, 3);
        float albedo = (1.0 - 0.42 * maria) * (0.85 + 0.3 * craters);
        // The air between dims and reddens it, as the sun: the moon's light
        // at the ground over what it was above the air.
        float3 tr = moon_light() / max(moon_irradiance(), 1e-6);
        col = (lit + 0.012) * albedo * tr * 1.3;
    }
    return col;
}

// ------------------------------------------------------- shooting stars

/*
 * A shooting star is a short streak along the great circle from its start
 * to its end direction: g_meteors[2i].w is how far along it is (0..1, off
 * outside that), [2i + 1].w its brightness. A bright head and a tail
 * fading behind it, flaring and dying away.
 */
float3 meteors(float3 d, float px)
{
    float3 col = 0.0;
    int i;

    [unroll]
    for (i = 0; i < MAX_METEORS; i++)
    {
        float4 a4 = g_meteors[i * 2];
        float4 b4 = g_meteors[i * 2 + 1];
        float prog = a4.w;
        if (prog > 0.0 && prog < 1.0)
        {
            float3 a = a4.xyz;
            float3 b = b4.xyz;
            float3 n = normalize(cross(a, b));
            float across = abs(dot(d, n)) / px;
            float total = acos(clamp(dot(a, b), -1.0, 1.0));
            float3 bt = normalize(cross(n, a));
            float along = atan2(dot(d, bt), dot(d, a)) / max(total, 1e-4);
            float head = prog;
            float tail = max(prog - 0.35, 0.0);
            float k = saturate((along - tail) / max(head - tail, 1e-3));
            float inside = step(tail, along) * step(along, head + 0.004);
            float light = sin(PI * prog) * (0.5 + 0.5 * sin(PI * saturate(prog * 1.3)));
            float width = 0.7 + 0.5 * light;
            float core = exp(-across * across / (2.0 * width * width));
            float3 tint = lerp(float3(1.0, 0.85, 0.65), float3(0.85, 1.0, 0.9), saturate(b4.w - 1.0));
            col += tint * core * inside * k * k * light * b4.w * 3.0;
        }
    }
    return col;
}

/*
 * The whole sky along d: the table, then the moon, the sun (unless
 * with_sun is false: water shows it as its glitter), the stars (fading
 * with the daylight, g_sky.y) and shooting stars, dimmed near the horizon
 * by the air they shine through.
 */
float3 sky_color(float3 d, float px, bool with_sun)
{
    float3 col = sky_lut(d);
    float cover;
    float3 moon = moon_disc(d, px, cover);
    float night = g_sky.y;
    float air = exp(-0.12 / max(d.y + 0.035, 0.02));
    float3 redden = float3(1.0, 0.92, 0.8) + float3(0.0, 0.08, 0.2) * saturate(d.y * 5.0);

    col += moon;
    if (with_sun)
    {
        col += sun_disc(d, px);
    }
    if (night > 0.001)
    {
        // The moon hides the stars behind it.
        col += stars(d, px) * (night * air * (1.0 - cover)) * redden;
        col += meteors(d, px) * night * air;
    }
    return col;
}

#endif
#endif
