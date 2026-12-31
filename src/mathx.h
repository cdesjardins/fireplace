/*
 * Small vector helpers and a deterministic random number generator.
 */
#pragma once

#include <math.h>
#include <stdint.h>

static const float PI_F = 3.14159265f;
static const float TWO_PI_F = 6.28318531f;

struct vec3
{
    float x;
    float y;
    float z;
};

static inline vec3 v3(float x, float y, float z)
{
    vec3 r = { x, y, z };
    return r;
}

static inline vec3 operator+(vec3 a, vec3 b)
{
    return v3(a.x + b.x, a.y + b.y, a.z + b.z);
}

static inline vec3 operator-(vec3 a, vec3 b)
{
    return v3(a.x - b.x, a.y - b.y, a.z - b.z);
}

static inline vec3 operator-(vec3 a)
{
    return v3(-a.x, -a.y, -a.z);
}

static inline vec3 operator*(vec3 a, float s)
{
    return v3(a.x * s, a.y * s, a.z * s);
}

static inline vec3 operator*(float s, vec3 a)
{
    return v3(a.x * s, a.y * s, a.z * s);
}

static inline vec3& operator+=(vec3& a, vec3 b)
{
    a.x += b.x;
    a.y += b.y;
    a.z += b.z;
    return a;
}

static inline vec3& operator-=(vec3& a, vec3 b)
{
    a.x -= b.x;
    a.y -= b.y;
    a.z -= b.z;
    return a;
}

static inline float dot(vec3 a, vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline vec3 cross(vec3 a, vec3 b)
{
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

static inline float length(vec3 a)
{
    return sqrtf(dot(a, a));
}

static inline vec3 normalize(vec3 a)
{
    float len = length(a);
    vec3 r = v3(0.0f, 1.0f, 0.0f);

    if (len > 1e-8f)
    {
        r = a * (1.0f / len);
    }
    return r;
}

static inline vec3 lerp3(vec3 a, vec3 b, float t)
{
    return a + (b - a) * t;
}

static inline float lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

static inline float clampf(float v, float lo, float hi)
{
    float r = v;

    if (r < lo)
    {
        r = lo;
    }
    if (r > hi)
    {
        r = hi;
    }
    return r;
}

static inline float saturatef(float v)
{
    return clampf(v, 0.0f, 1.0f);
}

static inline float smoothstepf(float e0, float e1, float x)
{
    float t = saturatef((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

/* Smooth 0..1 ease with zero slope at both ends. */
static inline float ease_in_out(float t)
{
    float u = saturatef(t);
    return u * u * (3.0f - 2.0f * u);
}

/* Rotate v about the y axis by angle a (right-handed, y up). */
static inline vec3 rotate_y(vec3 v, float a)
{
    float c = cosf(a);
    float s = sinf(a);
    return v3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
}

/* Rotate v about an arbitrary unit axis (Rodrigues). */
static inline vec3 rotate_axis(vec3 v, vec3 axis, float a)
{
    float c = cosf(a);
    float s = sinf(a);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1.0f - c));
}

/* Closest points between segments p0-p1 and q0-q1: returns the parameters s and t. */
static inline void closest_segments(vec3 p0, vec3 p1, vec3 q0, vec3 q1, float* s_out, float* t_out)
{
    vec3 d1 = p1 - p0;
    vec3 d2 = q1 - q0;
    vec3 r = p0 - q0;
    float a = dot(d1, d1);
    float e = dot(d2, d2);
    float f = dot(d2, r);
    float c = dot(d1, r);
    float b = dot(d1, d2);
    float denom = a * e - b * b;
    float s = 0.0f;
    float t = 0.0f;

    if (denom > 1e-9f)
    {
        s = clampf((b * f - c * e) / denom, 0.0f, 1.0f);
    }
    if (e > 1e-9f)
    {
        t = (b * s + f) / e;
    }
    if (t < 0.0f)
    {
        t = 0.0f;
        if (a > 1e-9f)
        {
            s = clampf(-c / a, 0.0f, 1.0f);
        }
    }
    else if (t > 1.0f)
    {
        t = 1.0f;
        if (a > 1e-9f)
        {
            s = clampf((b - c) / a, 0.0f, 1.0f);
        }
    }
    *s_out = s;
    *t_out = t;
}

/* Deterministic PCG-style generator, so /render can replay a run exactly. */
struct rng_state
{
    uint64_t s;
};

static inline uint32_t rng_next(rng_state* r)
{
    uint64_t old = r->s;
    uint32_t xorshifted;
    uint32_t rot;

    r->s = old * 6364136223846793005ull + 1442695040888963407ull;
    xorshifted = (uint32_t)(((old >> 18u) ^ old) >> 27u);
    rot = (uint32_t)(old >> 59u);
    return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
}

static inline void rng_seed(rng_state* r, uint64_t seed)
{
    r->s = seed * 2862933555777941757ull + 3037000493ull;
    rng_next(r);
    rng_next(r);
}

/* Uniform in [0, 1). */
static inline float rng_float(rng_state* r)
{
    return (float)(rng_next(r) >> 8) * (1.0f / 16777216.0f);
}

static inline float rng_range(rng_state* r, float lo, float hi)
{
    return lo + (hi - lo) * rng_float(r);
}

static inline int rng_int(rng_state* r, int n)
{
    int v = 0;

    if (n > 0)
    {
        v = (int)(rng_next(r) % (uint32_t)n);
    }
    return v;
}
