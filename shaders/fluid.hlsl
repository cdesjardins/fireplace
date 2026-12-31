/*
 * Fireplace - the fire simulation.
 *
 * A 2D grid of SIM_NX x SIM_NY cells on a vertical plane through the fire
 * pit (z = FIRE_Z), facing the camera. Velocity is in cells per second; the scalar texture holds
 * temperature (x), unburnt fuel gas (y) and smoke (z). Every step:
 *
 *   advect      semi-Lagrangian with an RK2 back-trace; MacCormack for the
 *               scalars so the flames stay crisp
 *   forces      fuel from the burning logs and coals (the CPU sends them as
 *               line emitters), combustion, cooling, buoyancy, turbulence
 *   vorticity   confinement, which keeps the flames curling
 *   project     divergence, Jacobi pressure solve, gradient subtraction
 *
 * The bottom (the ground) is solid; the sides and the top are open air,
 * so the fire draws air in from the sides as it rises. Afterwards the
 * flames are summed into two small grids of lights that the pit, the shore
 * and the visitors are lit by.
 *
 * cs_5_0 cannot load from multi-component typed UAVs, so every pass reads
 * shader resource views and writes a different texture; the CPU rotates them.
 */
#include "common.hlsli"

cbuffer sim_constants : register(b1)
{
    float4 g_step;     // x = dt, y = time, z = emitter count, w = jet speed
    float4 g_flow;     // x = buoyancy, y = smoke weight, z = vorticity, w = turbulence
    float4 g_burn;     // x = burn rate, y = heat per fuel, z = smoke per fuel, w = linear cooling
    float4 g_decay;    // x = velocity damping, y = smoke decay, z = fuel decay, w = radiative cooling
    float4 g_emit[MAX_EMITTERS * 2];   // [0] = x0, y0, x1, y1 (cells); [1] = strength, thickness (cells), smoulder, seed
};

Texture2D<float2> t_vel : register(t0);       // the velocity this pass reads
Texture2D<float4> t_scal : register(t1);      // the scalars this pass reads
Texture2D<float> t_p : register(t2);          // pressure
Texture2D<float> t_aux : register(t3);        // divergence or curl
Texture2D<float4> t_scal2 : register(t4);     // MacCormack: the back-traced estimate
Texture2D<float4> t_scal3 : register(t5);     // MacCormack: the field before advection
Texture2D<float2> t_vel_trace : register(t6); // the velocity the advection traced through

RWTexture2D<float2> u_vel : register(u0);
RWTexture2D<float4> u_scal : register(u1);
RWTexture2D<float> u_out : register(u2);
RWTexture2D<float4> u_light : register(u3);

SamplerState s_linear : register(s0);

static const float2 INV_SIZE = float2(1.0 / SIM_NX, 1.0 / SIM_NY);

bool in_grid(uint3 id)
{
    return id.x < SIM_NX && id.y < SIM_NY;
}

float2 back_trace(float2 pos, float dt)
{
    float2 v0 = t_vel_trace.SampleLevel(s_linear, pos * INV_SIZE, 0);
    float2 mid = pos - 0.5 * dt * v0;
    float2 v1 = t_vel_trace.SampleLevel(s_linear, mid * INV_SIZE, 0);
    return pos - dt * v1;
}

/* Velocity: plain semi-Lagrangian. Scalars: the forward half of MacCormack (phi hat). */
[numthreads(16, 16, 1)]
void cs_advect(uint3 id : SV_DispatchThreadID)
{
    if (in_grid(id))
    {
        float2 pos = float2(id.xy) + 0.5;
        float2 src = back_trace(pos, g_step.x) * INV_SIZE;
        u_vel[id.xy] = t_vel.SampleLevel(s_linear, src, 0) * g_decay.x;
        u_scal[id.xy] = t_scal.SampleLevel(s_linear, src, 0);
    }
}

/* MacCormack, second half: trace phi hat forwards again to estimate the error. */
[numthreads(16, 16, 1)]
void cs_advect_back(uint3 id : SV_DispatchThreadID)
{
    if (in_grid(id))
    {
        float2 pos = float2(id.xy) + 0.5;
        float2 dst = back_trace(pos, -g_step.x) * INV_SIZE;
        u_scal[id.xy] = t_scal.SampleLevel(s_linear, dst, 0);
    }
}

/* How strongly an emitter (a line along a log, in cells) feeds the cell at p. */
float emitter_band(float2 p, float4 e0, float4 e1)
{
    float2 ba = e0.zw - e0.xy;
    float2 pa = p - e0.xy;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-3));
    float2 q = pa - ba * h;
    float2 qn = q / float2(e1.y * 1.2, e1.y);
    return exp(-dot(qn, qn) * 1.6);
}

/*
 * Turbulence as curl noise: the rotated gradient of a noise field, so it
 * swirls the gas without squeezing it. Plain noise added to the velocity
 * diverges at the scale of its lattice, finer than this collocated grid's
 * pressure solve can see, and the leftover rose up the flames as stripes.
 * Returns about -1..1 per component.
 */
float2 curl_noise(float2 p, float freq, float t, float3 offset)
{
    float3 q = float3(p * freq, t) + offset;
    float e = freq;    // one cell, in the noise's units
    float dx = vnoise3(q + float3(e, 0.0, 0.0)) - vnoise3(q - float3(e, 0.0, 0.0));
    float dy = vnoise3(q + float3(0.0, e, 0.0)) - vnoise3(q - float3(0.0, e, 0.0));
    return float2(dy, -dx) / (2.0 * e);
}

/*
 * The MacCormack correction (clamped to the values the back-trace
 * interpolated between, so it cannot overshoot), then sources, combustion,
 * cooling, buoyancy and turbulence.
 *
 * Reads: t_scal = phi hat, t_scal2 = phi back, t_scal3 = phi n,
 * t_vel = advected velocity, t_vel_trace = the velocity advected through.
 */
[numthreads(16, 16, 1)]
void cs_forces(uint3 id : SV_DispatchThreadID)
{
    if (in_grid(id))
    {
        float dt = g_step.x;
        float t = g_step.y;
        float2 p = float2(id.xy) + 0.5;
        float2 src = back_trace(p, dt) - 0.5;
        int2 i0 = clamp(int2(floor(src)), int2(0, 0), int2(SIM_NX - 1, SIM_NY - 1));
        int2 i1 = clamp(i0 + 1, int2(0, 0), int2(SIM_NX - 1, SIM_NY - 1));
        float4 c00 = t_scal3[int2(i0.x, i0.y)];
        float4 c10 = t_scal3[int2(i1.x, i0.y)];
        float4 c01 = t_scal3[int2(i0.x, i1.y)];
        float4 c11 = t_scal3[int2(i1.x, i1.y)];
        float4 lo = min(min(c00, c10), min(c01, c11));
        float4 hi = max(max(c00, c10), max(c01, c11));
        float4 s = t_scal[id.xy] + 0.5 * (t_scal3[id.xy] - t_scal2[id.xy]);
        s = max(clamp(s, lo, hi), 0.0);

        float2 v = t_vel[id.xy];
        int count = (int)g_step.z;
        int i;

        [loop]
        for (i = 0; i < count; i++)
        {
            float4 e0 = g_emit[i * 2];
            float4 e1 = g_emit[i * 2 + 1];
            // An elliptical band hugging the top of the log. In a fast
            // updraft the gas crosses the band in less than a step, so the
            // band is swept back along this step's motion: otherwise each
            // step stamps a copy of it and the copies rise as stripes.
            float w_now = emitter_band(p, e0, e1);
            float w_half = emitter_band(p - v * (0.5 * dt), e0, e1);
            float w_back = emitter_band(p - v * dt, e0, e1);
            float w = (w_now + 2.0 * w_half + w_back) * 0.25;
            float w_pilot = max(w_now, max(w_half, w_back));
            if (w_pilot > 0.004)
            {
                float seed = e1.w;
                // Flame tongues: noise along the log that drifts and boils over time.
                float n1 = vnoise2(float2(p.x * 0.050 + seed * 13.0, t * 1.1 + seed * 7.0));
                float n2 = vnoise2(float2(p.x * 0.120 + seed * 5.0, t * 2.7 - p.y * 0.02));
                float n3 = vnoise2(float2(p.x * 0.021 + seed * 3.0, t * 0.35));
                float tongue = saturate((n1 * 0.65 + n2 * 0.45 + n3 * 0.5) * 1.45 - 0.55);
                float amt = e1.x * w * (0.08 + tongue * tongue * 2.2);
                float smoulder = e1.z;
                s.y += dt * amt * (1.0 - smoulder);
                s.z += dt * e1.x * w * smoulder * 0.9;
                // Pilot heat keeps the base of the flames lit.
                s.x = max(s.x, 0.85 * w_pilot * (1.0 - smoulder) * saturate(e1.x * 0.8) * (0.4 + tongue));
                v.y += dt * amt * g_step.w;
            }
        }

        // Combustion: fuel turns into heat and a little smoke.
        float burn = s.y * (1.0 - exp(-g_burn.x * dt));
        s.y -= burn;
        s.x += burn * g_burn.y;
        s.z += burn * g_burn.z;
        s.y *= exp(-g_decay.z * dt);

        // Cooling: a linear term and a radiative T^4 term that sharpens the flame tips.
        float T = s.x;
        T = max(T - dt * (g_burn.w * T + g_decay.w * T * T * T * T), 0.0);
        s.x = T;
        s.z *= exp(-g_decay.y * dt);

        // Buoyancy, and turbulence that is strongest in the hot gas.
        v.y += dt * (g_flow.x * T - g_flow.y * s.z);
        float2 turb = 0.35 * curl_noise(p, 0.055, t * 1.9, 0.0);
        turb += 0.175 * curl_noise(p, 0.16, t * 3.7, float3(7.7, 19.1, 2.3));
        v += dt * g_flow.w * turb * (0.25 + saturate(T * 0.6));

        u_vel[id.xy] = v;
        u_scal[id.xy] = s;
    }
}

float2 vel_at(int2 c)
{
    return t_vel[clamp(c, int2(0, 0), int2(SIM_NX - 1, SIM_NY - 1))];
}

[numthreads(16, 16, 1)]
void cs_curl(uint3 id : SV_DispatchThreadID)
{
    if (in_grid(id))
    {
        int2 c = int2(id.xy);
        float2 l = vel_at(c + int2(-1, 0));
        float2 r = vel_at(c + int2(1, 0));
        float2 b = vel_at(c + int2(0, -1));
        float2 t = vel_at(c + int2(0, 1));
        u_out[id.xy] = 0.5 * ((r.y - l.y) - (t.x - b.x));
    }
}

float curl_at(int2 c)
{
    return t_aux[clamp(c, int2(0, 0), int2(SIM_NX - 1, SIM_NY - 1))];
}

/* Reads t_vel (after forces) and t_aux (curl), writes the confined velocity. */
[numthreads(16, 16, 1)]
void cs_vorticity(uint3 id : SV_DispatchThreadID)
{
    if (in_grid(id))
    {
        int2 c = int2(id.xy);
        float w = curl_at(c);
        float2 grad = 0.5 * float2(abs(curl_at(c + int2(1, 0))) - abs(curl_at(c + int2(-1, 0))),
                                   abs(curl_at(c + int2(0, 1))) - abs(curl_at(c + int2(0, -1))));
        float2 n = grad / (length(grad) + 1e-5);
        float2 f = g_flow.z * float2(n.y, -n.x) * w;
        u_vel[id.xy] = t_vel[c] + g_step.x * f;
    }
}

[numthreads(16, 16, 1)]
void cs_divergence(uint3 id : SV_DispatchThreadID)
{
    if (in_grid(id))
    {
        int2 c = int2(id.xy);
        float2 vc = t_vel[c];
        float2 l = vel_at(c + int2(-1, 0));
        float2 r = vel_at(c + int2(1, 0));
        float2 b = vel_at(c + int2(0, -1));
        float2 t = vel_at(c + int2(0, 1));
        // The ground is solid: mirror the normal component. The sides and
        // the top are open air.
        if (c.x == 0)
        {
            l = vc;
        }
        if (c.x == SIM_NX - 1)
        {
            r = vc;
        }
        if (c.y == 0)
        {
            b = float2(vc.x, -vc.y);
        }
        if (c.y == SIM_NY - 1)
        {
            t = vc;
        }
        u_out[id.xy] = 0.5 * ((r.x - l.x) + (t.y - b.y));
    }
}

float pressure_at(int2 c, float pc)
{
    float p = pc;

    // Open air (no pressure) at the top and the sides; the ground below
    // (c.y < 0) is solid, no change across it.
    if (c.y >= SIM_NY || c.x < 0 || c.x >= SIM_NX)
    {
        p = 0.0;
    }
    else if (c.y >= 0)
    {
        p = t_p[c];
    }
    return p;
}

[numthreads(16, 16, 1)]
void cs_jacobi(uint3 id : SV_DispatchThreadID)
{
    if (in_grid(id))
    {
        int2 c = int2(id.xy);
        float pc = t_p[c];
        float pl = pressure_at(c + int2(-1, 0), pc);
        float pr = pressure_at(c + int2(1, 0), pc);
        float pb = pressure_at(c + int2(0, -1), pc);
        float pt = pressure_at(c + int2(0, 1), pc);
        u_out[id.xy] = (pl + pr + pb + pt - t_aux[c]) * 0.25;
    }
}

[numthreads(16, 16, 1)]
void cs_project(uint3 id : SV_DispatchThreadID)
{
    if (in_grid(id))
    {
        int2 c = int2(id.xy);
        float pc = t_p[c];
        float pl = pressure_at(c + int2(-1, 0), pc);
        float pr = pressure_at(c + int2(1, 0), pc);
        float pb = pressure_at(c + int2(0, -1), pc);
        float pt = pressure_at(c + int2(0, 1), pc);
        float2 v = t_vel[c] - 0.5 * float2(pr - pl, pt - pb);
        if (c.y == 0)
        {
            v.y = max(v.y, 0.0);
        }
        u_vel[id.xy] = v;
    }
}

// ----------------------------------------------------------- fire lights

groupshared float4 gs_acc[256];

/*
 * Sum the flame emission over one block of the grid. rgb is the light's
 * power; w is the brightness-weighted height of the block's light (in
 * metres), so a low fire lights the shore from low down.
 */
float4 reduce_block(uint2 block, uint gi, uint2 tid, uint nx, uint ny)
{
    uint bw = SIM_NX / nx;
    uint bh = LIGHT_ROWS / ny;
    float4 acc = 0.0;
    uint x;
    uint y;
    uint s;

    for (y = tid.y; y < bh; y += 16)
    {
        for (x = tid.x; x < bw; x += 16)
        {
            uint2 cell = uint2(block.x * bw + x, block.y * bh + y);
            float3 e = fire_emission(t_scal[cell].x);
            float lum = dot(e, float3(0.3, 0.6, 0.1));
            acc += float4(e, lum * (FIRE_Y0 + (cell.y + 0.5) * SIM_CELL));
        }
    }
    gs_acc[gi] = acc;
    GroupMemoryBarrierWithGroupSync();
    for (s = 128; s > 0; s >>= 1)
    {
        if (gi < s)
        {
            gs_acc[gi] += gs_acc[gi + s];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    acc = gs_acc[0];
    float lum_sum = dot(acc.rgb, float3(0.3, 0.6, 0.1));
    float centre = FIRE_Y0 + (block.y + 0.5) * bh * SIM_CELL;
    float height = (lum_sum > 1e-4) ? acc.w / lum_sum : centre;
    return float4(acc.rgb * (SIM_CELL * SIM_CELL), height);
}

[numthreads(16, 16, 1)]
void cs_lights_fine(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint gi : SV_GroupIndex)
{
    float4 l = reduce_block(gid.xy, gi, tid.xy, FINE_LIGHTS_X, FINE_LIGHTS_Y);
    if (gi == 0)
    {
        u_light[gid.xy] = l;
    }
}

[numthreads(16, 16, 1)]
void cs_lights_wide(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint gi : SV_GroupIndex)
{
    float4 l = reduce_block(gid.xy, gi, tid.xy, WIDE_LIGHTS_X, WIDE_LIGHTS_Y);
    if (gi == 0)
    {
        u_light[gid.xy] = l;
    }
}
