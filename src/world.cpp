/*
 * The world: logs, coals, particles and visits. See world.h.
 *
 * Logs are rods for position-based dynamics: two end particles joined by a
 * length constraint, with five collision spheres along the axis against the
 * ground, the ash bowl and the ring's stones, and capsule contacts between
 * logs. Friction
 * holds a log firmly along its length and lets it roll a little across.
 * Logs that stop moving go to sleep; every so often everything wakes up to
 * see whether the wood that held it up has burnt away, which is what makes
 * the fire settle and slump now and then.
 */
#include "world.h"

#include <string.h>

#include "world_dims.h"

static const float GRAVITY = 9.81f;
static const float STD_LOG_VOLUME = 0.065f * 0.065f * 0.55f;
static const int SOLVER_ITERATIONS = 6;
static const float WAKE_PERIOD = 1.5f;
static const float BURN_MINUTES = 72.0f;    // a standard log burning flat out, at a one-hour interval
static const float VIEW_HALF_SLOPE_DEFAULT = 0.5f * (VIEW_SLOPE_TOP - VIEW_SLOPE_BOTTOM) * 16.0f / 9.0f;
static const float VIEW_MOVE_SECONDS = 4.5f;    // to zoom out to the shore or back in on the fire
static const float VIEW_HOLD_SECONDS = 2.0f;    // stay wide this long after a visitor has gone

void fire_tuning_defaults(fire_tuning* t)
{
    t->buoyancy = 380.0f;
    t->smoke_weight = 40.0f;
    t->vorticity = 6.0f;
    // More, and a gust of it can sweep the base of the plume along the
    // ground for seconds, the flames lying flat over the bed.
    t->turbulence = 300.0f;
    t->burn_rate = 8.0f;
    t->heat_per_fuel = 1.7f;
    t->smoke_per_fuel = 0.05f;
    t->cooling = 6.5f;
    t->radiative = 0.4f;
    t->jet = 15.0f;
    t->emit = 17.0f;
    t->thickness = 1.0f;
    t->smoke_decay = 0.8f;
    t->fuel_decay = 0.8f;
    t->damping = 0.997f;
}

// ------------------------------------------------------------------ helpers

static vec3 rand_vec(rng_state* rng, float scale)
{
    return v3(rng_range(rng, -scale, scale), rng_range(rng, -scale, scale), rng_range(rng, -scale, scale));
}

static float log_volume(const log_body* l)
{
    return l->radius * l->radius * l->length;
}

static vec3 log_centre(const log_body* l)
{
    return (l->p[0] + l->p[1]) * 0.5f;
}

static float view_half_slope(const world* w)
{
    return (w->view_half_slope > 0.05f) ? w->view_half_slope : VIEW_HALF_SLOPE_DEFAULT;
}

void world_set_view(world* w, float half_slope)
{
    w->view_half_slope = half_slope;
}

void world_lens(const world* w, float width, float height, float* f, float* cx, float* cy)
{
    float half_wide = (VIEW_SLOPE_TOP - VIEW_SLOPE_BOTTOM) * 0.5f;
    float centre_wide = (VIEW_SLOPE_TOP + VIEW_SLOPE_BOTTOM) * 0.5f;
    float s = smoothstepf(0.0f, 1.0f, w->view_wide);
    // Zoom at an even rate to the eye: blend the field of view in log space.
    float half = half_wide * powf(CLOSE_ZOOM, s - 1.0f);
    float centre = centre_wide + CLOSE_SHIFT * (1.0f - s);

    *f = height * 0.5f / half;
    *cx = width * 0.5f;
    *cy = (half + centre) * *f;
}

/*
 * Pull the camera back to the whole shore from when the next visitor is
 * chosen (a few seconds before they come in) until a little after they have
 * gone, and zoom in on the fire again after that.
 */
static void view_step(world* w, float dt)
{
    bool visiting = w->vis.active || w->next_who >= 0;
    float target;

    if (visiting)
    {
        w->view_hold = VIEW_HOLD_SECONDS;
    }
    else
    {
        w->view_hold = fmaxf(w->view_hold - dt, 0.0f);
    }
    if (w->view_force >= 0)
    {
        w->view_wide = (float)w->view_force;
    }
    else
    {
        target = (visiting || w->view_hold > 0.0f) ? 1.0f : 0.0f;
        if (w->view_wide < target)
        {
            w->view_wide = fminf(w->view_wide + dt / VIEW_MOVE_SECONDS, target);
        }
        else
        {
            w->view_wide = fmaxf(w->view_wide - dt / VIEW_MOVE_SECONDS, target);
        }
    }
}

// ---------------------------------------------------------------- particles

static world_particle* new_particle(world* w, int kind)
{
    world_particle* p = nullptr;

    if (w->part_count < MAX_PARTICLES)
    {
        p = &w->parts[w->part_count];
        memset(p, 0, sizeof(*p));
        p->kind = kind;
        p->seed = rng_range(&w->rng, 0.0f, 100.0f);
        p->alpha = 1.0f;
        w->part_count++;
    }
    return p;
}

static void spawn_spark(world* w, vec3 pos, vec3 vel, float life, bool bounce)
{
    world_particle* p = new_particle(w, PK_SPARK);

    if (p != nullptr)
    {
        p->pos = pos;
        p->vel = vel;
        p->life = life;
        p->size = rng_range(&w->rng, 0.0025f, 0.0055f);
        p->heat = 1.0f;
        p->buoyancy = bounce ? 0.0f : rng_range(&w->rng, 0.6f, 1.2f);
        p->drag = bounce ? 0.3f : rng_range(&w->rng, 2.0f, 4.0f);
        p->bounce = bounce;
    }
}

static void spawn_puff(world* w, vec3 pos, vec3 vel, float size, float grow, vec3 color, float alpha, float life, float buoyancy,
                       float drag)
{
    world_particle* p = new_particle(w, PK_PUFF);

    if (p != nullptr)
    {
        p->pos = pos;
        p->vel = vel;
        p->size = size;
        p->grow = grow;
        p->color = color;
        p->alpha = alpha;
        p->life = life;
        p->buoyancy = buoyancy;
        p->drag = drag;
    }
}

/* A shower of sparks from around a point, mostly upwards; some may fly out of the ring. */
static void spark_burst(world* w, vec3 at, int count, float speed, float out_chance)
{
    int i;

    for (i = 0; i < count; i++)
    {
        bool out = rng_float(&w->rng) < out_chance;
        vec3 vel;
        if (out)
        {
            vel = v3(rng_range(&w->rng, -0.8f, 0.8f), rng_range(&w->rng, 0.6f, 2.0f), rng_range(&w->rng, 0.9f, 2.2f));
        }
        else
        {
            vel = v3(rng_range(&w->rng, -0.5f, 0.5f), rng_range(&w->rng, 0.5f, 1.6f), rng_range(&w->rng, -0.3f, 0.3f)) * speed;
        }
        spawn_spark(w, at + rand_vec(&w->rng, 0.03f), vel, rng_range(&w->rng, 0.5f, out ? 3.5f : 1.8f), out);
    }
}

/* Square of the distance across the ground from the middle of the pit. */
static float pit_dist2(vec3 p)
{
    float dx = p.x - PIT_X;
    float dz = p.z - PIT_Z;

    return dx * dx + dz * dz;
}

/* Inside the ring and low enough to be in the flames. */
static bool in_pit(vec3 p)
{
    return pit_dist2(p) < (RING_R_IN + 0.05f) * (RING_R_IN + 0.05f) && p.y < FIRE_Y1;
}

/*
 * The ground under p: the ash bowl inside the ring, level ground round it,
 * and beyond the shore the bank (roughly: the shaders add noise to it) down
 * to the water.
 */
static float floor_height(vec3 p)
{
    float r2 = pit_dist2(p);
    float shore = SHORE_Z - SHORE_BEND * p.x * p.x;
    float h = 0.0f;

    if (r2 < RING_R_IN * RING_R_IN)
    {
        h = BED_Y * (1.0f - r2 / (RING_R_IN * RING_R_IN));
    }
    else if (p.z < shore)
    {
        h = fmaxf(-SHORE_SLOPE * (shore - p.z), WATER_Y);
    }
    return h;
}

static void update_particles(world* w, float dt)
{
    int i = 0;

    while (i < w->part_count)
    {
        world_particle* p = &w->parts[i];
        bool dead;
        p->age += dt;
        if (p->kind == PK_SPARK)
        {
            vec3 air = v3(0.0f, 0.0f, 0.0f);
            float gravity = p->bounce ? GRAVITY : 0.35f * GRAVITY;
            p->heat = powf(saturatef(1.0f - p->age / p->life), 0.8f);
            if (!p->bounce)
            {
                // The column of hot air over the fire, widening and weakening
                // as it rises, leaning with the breeze.
                float dx = p->pos.x - PIT_X;
                float dz = p->pos.z - PIT_Z;
                float h = fmaxf(p->pos.y, 0.0f);
                float reach = RING_R_IN + 0.1f + 0.15f * h;
                float inside = saturatef(1.5f - sqrtf(dx * dx + dz * dz) / reach);
                float lift = (0.5f + 1.6f * w->fire_level) * p->buoyancy * expf(-h / 2.5f) * inside;
                air = v3(-dx * 0.4f * inside + 0.25f * w->wind, lift, -dz * 0.4f * inside);
            }
            p->vel += (air - p->vel) * fminf(1.0f, p->drag * dt);
            p->vel.y -= gravity * dt;
            p->vel += rand_vec(&w->rng, 1.6f * dt * (p->bounce ? 0.2f : 1.0f));
            p->pos += p->vel * dt;
            {
                float fh = floor_height(p->pos);
                if (p->pos.y < fh + p->size)
                {
                    p->pos.y = fh + p->size;
                    if (p->vel.y < 0.0f)
                    {
                        p->vel.y = -p->vel.y * 0.25f;
                    }
                    p->vel.x *= 0.85f;
                    p->vel.z *= 0.85f;
                }
            }
        }
        else if (p->kind == PK_PUFF)
        {
            p->vel.y += p->buoyancy * dt;
            p->vel = p->vel * (1.0f - fminf(1.0f, p->drag * dt));
            if (in_pit(p->pos))
            {
                p->vel.y += 1.5f * dt;
            }
            p->pos += p->vel * dt;
            p->size += p->grow * dt;
        }
        else
        {
            // Hearts float towards the viewer with a little wobble.
            p->pos += p->vel * dt;
            p->pos.x += 0.05f * sinf(p->age * 5.0f + p->seed) * dt;
            p->size += p->grow * dt;
        }
        dead = p->age >= p->life;
        if (p->kind == PK_SPARK && (p->pos.y > 5.0f || p->pos.y < WATER_Y + 0.02f))
        {
            // Gone up into the night, or out in the lake.
            dead = true;
        }
        if (p->kind == PK_HEART && p->pos.z > CAM_Z - 0.6f)
        {
            dead = true;
        }
        if (dead)
        {
            w->part_count--;
            w->parts[i] = w->parts[w->part_count];
        }
        else
        {
            i++;
        }
    }
}

// ------------------------------------------------------------------ physics

/* Move the ends of a rod so that the point at parameter s moves by delta. */
static void move_at(log_body* l, float s, vec3 delta)
{
    float w0 = 1.0f - s;
    float w1 = s;
    float denom = w0 * w0 + w1 * w1;

    l->p[0] += delta * (w0 / denom);
    l->p[1] += delta * (w1 / denom);
}

struct contact_sum
{
    vec3 n[2];
    vec3 v[2];                // what was touched moved this far this step (weighted like n)
    float w[2];
};

/* A contact at s along the log, normal n, against something that moved by surface this step. */
static void note_contact(contact_sum* c, float s, vec3 n, vec3 surface)
{
    c->n[0] += n * (1.0f - s);
    c->n[1] += n * s;
    c->v[0] += surface * (1.0f - s);
    c->v[1] += surface * s;
    c->w[0] += 1.0f - s;
    c->w[1] += s;
}

/* How far the point s along a log moved this step. */
static vec3 step_at(const log_body* l, float s)
{
    return lerp3(l->p[0] - l->prev[0], l->p[1] - l->prev[1], s);
}

/* Parameter of the point on segment a-b closest to p. */
static float closest_param(vec3 a, vec3 b, vec3 p)
{
    vec3 ab = b - a;
    float len2 = dot(ab, ab);

    return (len2 > 1e-9f) ? saturatef(dot(p - a, ab) / len2) : 0.0f;
}

/* Push a sphere out of the ring's stones, the ash bowl and the ground. Returns the total push. */
static vec3 collide_static(const world* w, vec3 q, float r)
{
    vec3 p = q;
    float fh;
    int i;

    // Each stone a capsule along the ring, as thick as the stone and with
    // its top where the stone's is.
    for (i = 0; i < RING_STONES; i++)
    {
        const pit_stone* s = &w->stones[i];
        float sr = s->r.z;
        float half = fmaxf(s->r.x - sr * 0.6f, 0.0f);
        vec3 mid = v3(s->c.x, s->top - sr, s->c.z);
        vec3 a = mid - s->tan * half;
        vec3 b = mid + s->tan * half;
        vec3 d = p - lerp3(a, b, closest_param(a, b, p));
        float len = length(d);
        if (len < r + sr && len > 1e-6f)
        {
            p += d * ((r + sr - len) / len);
        }
    }

    // The ash bed, the ground, the bank.
    fh = floor_height(p);
    if (p.y < fh + r)
    {
        p.y = fh + r;
    }
    return p - q;
}

static float inverse_mass(const log_body* l)
{
    return (l->sleeping) ? 0.0f : STD_LOG_VOLUME / fmaxf(log_volume(l), 1e-6f);
}

static void separate(log_body* a, float sa, log_body* b, float sb, float min_dist, contact_sum* ca, contact_sum* cb)
{
    vec3 pa = lerp3(a->p[0], a->p[1], sa);
    vec3 pb = lerp3(b->p[0], b->p[1], sb);
    vec3 d = pa - pb;
    float dist = length(d);
    float ia = inverse_mass(a);
    float ib = inverse_mass(b);

    if (dist < min_dist && ia + ib > 0.0f)
    {
        vec3 n = (dist > 1e-6f) ? d * (1.0f / dist) : v3(0.0f, 1.0f, 0.0f);
        float corr = min_dist - dist;
        vec3 step_a = step_at(a, sa);
        vec3 step_b = step_at(b, sb);
        if (ia > 0.0f)
        {
            move_at(a, sa, n * (corr * ia / (ia + ib)));
            note_contact(ca, sa, n, step_b);
        }
        if (ib > 0.0f)
        {
            move_at(b, sb, n * (-corr * ib / (ia + ib)));
            note_contact(cb, sb, -n, step_a);
        }
    }
}

static void collide_logs(log_body* a, log_body* b, contact_sum* ca, contact_sum* cb)
{
    float min_dist = a->radius + b->radius;
    vec3 ca0 = log_centre(a);
    vec3 cb0 = log_centre(b);
    float reach = 0.5f * (a->length + b->length) + min_dist;
    float s;
    float t;

    if (length(ca0 - cb0) < reach)
    {
        closest_segments(a->p[0], a->p[1], b->p[0], b->p[1], &s, &t);
        separate(a, s, b, t, min_dist, ca, cb);
        // The ends as well, so that logs lying side by side rest evenly.
        separate(a, 0.0f, b, closest_param(b->p[0], b->p[1], a->p[0]), min_dist, ca, cb);
        separate(a, 1.0f, b, closest_param(b->p[0], b->p[1], a->p[1]), min_dist, ca, cb);
        separate(a, closest_param(a->p[0], a->p[1], b->p[0]), b, 0.0f, min_dist, ca, cb);
        separate(a, closest_param(a->p[0], a->p[1], b->p[1]), b, 1.0f, min_dist, ca, cb);
    }
}

static void land(world* w, log_body* l, float speed)
{
    vec3 c = log_centre(l);
    float hot = saturatef(w->fire_level + l->heat * 0.5f);
    int sparks = (int)(speed * 14.0f * hot);
    int i;

    spark_burst(w, c - v3(0.0f, l->radius, 0.0f), sparks, 1.0f + speed * 0.4f, 0.06f);
    for (i = 0; i < 3; i++)
    {
        vec3 at = lerp3(l->p[0], l->p[1], rng_float(&w->rng)) - v3(0.0f, l->radius * 0.6f, 0.0f);
        spawn_puff(w, at, v3(rng_range(&w->rng, -0.2f, 0.2f), 0.15f, rng_range(&w->rng, 0.0f, 0.2f)), 0.05f, 0.12f,
                   v3(0.30f, 0.29f, 0.28f), 0.22f * saturatef(speed - 0.2f), 1.4f, 0.1f, 1.2f);
    }
    if (speed > 0.8f)
    {
        w->flare = fmaxf(w->flare, 0.25f * saturatef(speed - 0.6f));
    }
}

static void physics_step(world* w, float dt)
{
    contact_sum cs[MAX_LOGS];
    float vy_pre[MAX_LOGS];
    float step_pre[MAX_LOGS][2];
    int it;
    int i;
    int j;
    int e;

    memset(cs, 0, sizeof(cs));

    // Integrate.
    for (i = 0; i < w->log_count; i++)
    {
        log_body* l = &w->logs[i];
        vy_pre[i] = 0.0f;
        if (!l->sleeping)
        {
            for (e = 0; e < 2; e++)
            {
                vec3 disp = (l->p[e] - l->prev[e]) * 0.999f;
                disp.y -= GRAVITY * dt * dt;
                l->prev[e] = l->p[e];
                l->p[e] += disp;
                step_pre[i][e] = length(disp);
            }
            vy_pre[i] = ((l->p[0].y + l->p[1].y) - (l->prev[0].y + l->prev[1].y)) * 0.5f / dt;
        }
    }

    // Constraints.
    for (it = 0; it < SOLVER_ITERATIONS; it++)
    {
        for (i = 0; i < w->log_count; i++)
        {
            log_body* l = &w->logs[i];
            if (!l->sleeping)
            {
                vec3 d = l->p[1] - l->p[0];
                float len = length(d);
                if (len > 1e-6f)
                {
                    vec3 corr = d * (0.5f * (len - l->length) / len);
                    l->p[0] += corr;
                    l->p[1] -= corr;
                }
                for (j = 0; j < 5; j++)
                {
                    float s = j * 0.25f;
                    vec3 q = lerp3(l->p[0], l->p[1], s);
                    vec3 push = collide_static(w, q, l->radius);
                    if (dot(push, push) > 1e-12f)
                    {
                        move_at(l, s, push);
                        note_contact(&cs[i], s, normalize(push), v3(0.0f, 0.0f, 0.0f));
                    }
                }
            }
        }
        for (i = 0; i < w->log_count; i++)
        {
            for (j = i + 1; j < w->log_count; j++)
            {
                if (!w->logs[i].sleeping || !w->logs[j].sleeping)
                {
                    collide_logs(&w->logs[i], &w->logs[j], &cs[i], &cs[j]);
                }
            }
        }
    }

    // Pushing logs apart moves them, but must not fling them: a heavy log
    // landing on a thin burnt one used to squeeze it out at 8 m/s, over the
    // stones and across the shore. The push may stop an end, or lift it out
    // of an overlap at a walking pace, but not speed it up beyond that.
    for (i = 0; i < w->log_count; i++)
    {
        log_body* l = &w->logs[i];
        if (!l->sleeping)
        {
            for (e = 0; e < 2; e++)
            {
                vec3 d = l->p[e] - l->prev[e];
                float len = length(d);
                float lim = fmaxf(step_pre[i][e], 1.2f * dt);
                if (len > lim)
                {
                    l->prev[e] = l->p[e] - d * (lim / len);
                }
            }
        }
    }

    // Friction, sleeping and landings.
    for (i = 0; i < w->log_count; i++)
    {
        log_body* l = &w->logs[i];
        if (!l->sleeping)
        {
            vec3 axis = normalize(l->p[1] - l->p[0]);
            float moved = 0.0f;
            float vy_post;
            for (e = 0; e < 2; e++)
            {
                if (cs[i].w[e] > 0.0f)
                {
                    // Friction against what it touches, as that moves: two
                    // logs tossed together that touched in the air used to
                    // hold each other up, gliding a metre or two.
                    vec3 n = normalize(cs[i].n[e]);
                    vec3 base = cs[i].v[e] * (1.0f / cs[i].w[e]);
                    vec3 disp = l->p[e] - l->prev[e] - base;
                    vec3 vn = n * dot(disp, n);
                    vec3 vt = disp - vn;
                    vec3 va = axis * dot(vt, axis);
                    vec3 vc = vt - va;
                    l->p[e] = l->prev[e] + base + vn + va * 0.1f + vc * 0.6f;
                }
                moved = fmaxf(moved, length(l->p[e] - l->prev[e]));
            }
            vy_post = ((l->p[0].y + l->p[1].y) - (l->prev[0].y + l->prev[1].y)) * 0.5f / dt;
            if (vy_pre[i] < -0.3f && vy_post - vy_pre[i] > 0.25f && (cs[i].w[0] + cs[i].w[1]) > 0.0f)
            {
                land(w, l, -vy_pre[i]);
            }
            if (moved < 0.00025f)
            {
                l->rest_time += dt;
            }
            else
            {
                l->rest_time = 0.0f;
            }
            if (l->rest_time > 0.4f)
            {
                l->sleeping = true;
                l->prev[0] = l->p[0];
                l->prev[1] = l->p[1];
            }
        }
    }
}

static void wake_all(world* w)
{
    int i;

    for (i = 0; i < w->log_count; i++)
    {
        w->logs[i].sleeping = false;
        w->logs[i].rest_time = 0.0f;
    }
}

// ------------------------------------------------------------------ burning

static void set_size_from_mass(log_body* l)
{
    float m = fmaxf(l->mass, 0.0f);
    float len_frac = 0.75f + 0.25f * m;
    float r = l->radius0 * sqrtf(m / len_frac);

    if (r < l->radius)
    {
        // Shrink, keeping the bottom of the log where it was, so it settles as it burns.
        float drop = l->radius - r;
        l->p[0].y -= drop;
        l->p[1].y -= drop;
        l->prev[0].y -= drop;
        l->prev[1].y -= drop;
        l->radius = r;
    }
    l->length = l->length0 * len_frac;
}

static void remove_log(world* w, int i)
{
    w->log_count--;
    w->logs[i] = w->logs[w->log_count];
    wake_all(w);
}

static void break_log(world* w, int i)
{
    log_body* l = &w->logs[i];
    log_body* n = &w->logs[w->log_count];
    float s = rng_range(&w->rng, 0.38f, 0.62f);
    vec3 a = l->p[0];
    vec3 b = l->p[1];
    vec3 cut = lerp3(a, b, s);
    vec3 axis = normalize(b - a);
    float gap = 0.012f;
    float sag = 0.004f;

    *n = *l;
    n->id = w->next_log_id++;
    l->p[1] = cut - axis * gap;
    n->p[0] = cut + axis * gap;
    l->length = length(l->p[1] - l->p[0]);
    n->length = length(n->p[1] - n->p[0]);
    l->length0 = l->length / (0.75f + 0.25f * l->mass);
    n->length0 = n->length / (0.75f + 0.25f * n->mass);
    n->seed = l->seed + 17.0f;
    // The broken ends start to sag into the gap.
    l->prev[0] = l->p[0];
    l->prev[1] = l->p[1] + v3(0.0f, sag, 0.0f);
    n->prev[0] = n->p[0] + v3(0.0f, sag, 0.0f);
    n->prev[1] = n->p[1];
    w->log_count++;
    wake_all(w);
    spark_burst(w, cut, 25, 1.2f, 0.05f);
    w->flare = fmaxf(w->flare, 0.3f);
}

static void burn_step(world* w, float dt)
{
    float B = w->burn_scale;
    float ignite = sqrtf(B);
    float activity = 0.0f;
    float coal_made = 0.0f;
    float heats[MAX_LOGS];
    int i;
    int j;

    for (i = 0; i < w->log_count; i++)
    {
        heats[i] = w->logs[i].heat;
    }
    for (i = 0; i < w->log_count; i++)
    {
        log_body* l = &w->logs[i];
        vec3 c = log_centre(l);
        float exposure = 0.0f;
        float target;
        float rate;
        float burning;
        float loss;

        // Heat from the coals for logs low in the pit, and from neighbouring burning logs.
        if (c.y < BED_Y + l->radius + 0.08f && pit_dist2(c) < RING_R_IN * RING_R_IN)
        {
            exposure += 0.75f * w->coal_glow;
        }
        else if (c.y < BED_Y + l->radius + 0.2f && pit_dist2(c) < (RING_R_OUT + 0.1f) * (RING_R_OUT + 0.1f))
        {
            // (Only by the ring: a log that rolled away across the ground
            // used to char black where it lay.)
            exposure += 0.3f * w->coal_glow;
        }
        for (j = 0; j < w->log_count; j++)
        {
            if (j != i)
            {
                const log_body* o = &w->logs[j];
                float s;
                float t;
                float gap;
                closest_segments(l->p[0], l->p[1], o->p[0], o->p[1], &s, &t);
                gap = length(lerp3(l->p[0], l->p[1], s) - lerp3(o->p[0], o->p[1], t)) - l->radius - o->radius;
                // Flames rise: a log above a burning one gets more of its heat.
                {
                    float above = (log_centre(o).y < c.y) ? 1.0f : 0.6f;
                    exposure += heats[j] * 0.55f * above * saturatef(1.0f - gap / 0.12f);
                }
            }
        }
        exposure += w->flare * 0.5f;
        if (!in_pit(c))
        {
            exposure *= 0.3f;
        }
        target = saturatef(heats[i] * 0.5f + exposure);
        if (l->mass < 0.02f)
        {
            target = 0.0f;
        }
        rate = (target > l->heat) ? 0.022f * ignite : 0.012f * ignite;
        l->heat += (target - l->heat) * fminf(1.0f, rate * dt);
        l->charring = saturatef(l->charring + (l->heat + 0.25f * saturatef(exposure)) * 0.012f * ignite * dt);

        // Burning wood away. Thin logs burn faster.
        burning = smoothstepf(0.15f, 0.9f, l->heat);
        loss = burning * B * dt / (BURN_MINUTES * 60.0f) * powf(0.065f / l->radius0, 0.7f);
        {
            float vol_before = log_volume(l);
            l->mass = fmaxf(l->mass - loss, 0.0f);
            set_size_from_mass(l);
            coal_made += (vol_before - log_volume(l)) / STD_LOG_VOLUME * 0.35f;
        }
        activity += burning * l->radius * l->length * (0.55f + 0.45f * sqrtf(l->mass));

        // Resin pockets pop now and then.
        l->pop_timer -= dt * burning * ((l->species == 2) ? 1.0f : ((l->species == 1) ? 0.6f : 0.3f));
        if (l->pop_timer <= 0.0f)
        {
            vec3 at = lerp3(l->p[0], l->p[1], rng_float(&w->rng)) + v3(0.0f, l->radius * 0.5f, 0.0f);
            spark_burst(w, at, 6 + rng_int(&w->rng, 14), 1.6f, 0.2f);
            l->pop_timer = rng_range(&w->rng, 6.0f, 40.0f);
        }
    }

    // Burnt-out logs crumble into the coals; long ones burnt thin break in two.
    i = 0;
    while (i < w->log_count)
    {
        log_body* l = &w->logs[i];
        bool removed = false;
        if (l->mass < 0.04f || l->radius < 0.012f)
        {
            coal_made += log_volume(l) / STD_LOG_VOLUME * 0.8f;
            spark_burst(w, log_centre(l), 10, 0.8f, 0.0f);
            remove_log(w, i);
            removed = true;
        }
        else if (l->mass < 0.5f && l->heat > 0.4f && l->length > 0.22f && w->log_count < MAX_LOGS &&
                 rng_float(&w->rng) < dt * 0.0015f * B * (0.5f - l->mass) * 2.0f)
        {
            break_log(w, i);
        }
        if (!removed)
        {
            i++;
        }
    }

    // The coal bed: fed by the burning wood, slowly burning itself away.
    w->coal += coal_made;
    w->coal -= w->coal * 0.00055f * B * dt;
    w->coal = clampf(w->coal, 0.0f, 1.3f);
    {
        float act = activity / 0.10f;
        float glow_target = saturatef(w->coal * 1.3f) * (0.45f + 0.55f * saturatef(act + 0.25f));
        w->coal_glow += (glow_target - w->coal_glow) * fminf(1.0f, dt * 0.2f);
        act += w->coal_glow * 0.15f + w->flare * 0.6f;
        w->fire_level += (act - w->fire_level) * fminf(1.0f, dt * 0.8f);
    }
    w->flare = fmaxf(0.0f, w->flare - dt * 0.7f);
}

static void ambient_sparks(world* w, float dt)
{
    float total = 0.0f;
    int i;

    w->spark_accum += dt * 9.0f * powf(fmaxf(w->fire_level, 0.0f), 1.5f);
    while (w->spark_accum >= 1.0f && w->log_count > 0)
    {
        // Pick a log weighted by how hard it burns.
        float pick;
        int chosen = 0;
        w->spark_accum -= 1.0f;
        total = 0.0f;
        for (i = 0; i < w->log_count; i++)
        {
            total += w->logs[i].heat * w->logs[i].length;
        }
        pick = rng_float(&w->rng) * total;
        for (i = 0; i < w->log_count; i++)
        {
            float wgt = w->logs[i].heat * w->logs[i].length;
            if (pick >= 0.0f && pick < wgt)
            {
                chosen = i;
            }
            pick -= wgt;
        }
        if (total > 0.01f)
        {
            const log_body* l = &w->logs[chosen];
            vec3 at = lerp3(l->p[0], l->p[1], rng_float(&w->rng)) + v3(0.0f, l->radius * 0.8f, 0.0f);
            vec3 vel = v3(rng_range(&w->rng, -0.25f, 0.25f), rng_range(&w->rng, 0.5f, 1.4f), rng_range(&w->rng, -0.2f, 0.2f));
            spawn_spark(w, at, vel, rng_range(&w->rng, 0.6f, 2.0f), false);
        }
    }
    if (w->log_count == 0)
    {
        w->spark_accum = 0.0f;
    }
}

// ------------------------------------------------------------------- setup

static void make_log(world* w, log_body* l, vec3 centre, float yaw, float length, float radius)
{
    vec3 axis = v3(cosf(yaw), 0.0f, -sinf(yaw));

    memset(l, 0, sizeof(*l));
    l->p[0] = centre - axis * (0.5f * length);
    l->p[1] = centre + axis * (0.5f * length);
    l->prev[0] = l->p[0];
    l->prev[1] = l->p[1];
    l->radius = radius;
    l->radius0 = radius;
    l->length = length;
    l->length0 = length;
    l->mass = 1.0f;
    l->seed = rng_range(&w->rng, 0.0f, 100.0f);
    l->species = rng_int(&w->rng, 3);
    l->cut = log_pick_cut(&w->rng, l->species);
    l->pop_timer = rng_range(&w->rng, 3.0f, 30.0f);
    l->id = w->next_log_id++;
}

// --------------------------------------------------------------------- sky

static const float OBLIQUITY = 23.44f * PI_F / 180.0f;
static const double SYNODIC_MONTH = 29.530588;
static const double NEW_MOON_DAY = 5.76;    // the new moon of 6 January 2000, in days from 1 January 2000
/*
 * The sun's and the moon's light fade out over at least HORIZON_FADE
 * (radians) as they sink into the treetops, and deeper for a fast day, so
 * that it always takes about HORIZON_FADE_SECONDS: in a ten-minute day the
 * sun sinks 0.7 degrees in under two seconds, and the daylight would seem
 * to switch off.
 */
static const float HORIZON_FADE = 0.012f;
static const float HORIZON_FADE_SECONDS = 10.0f;

/* Where the sun and the moon are, and how the sky is turned, right now. */
struct sky_state
{
    vec3 cel[3];              // rows of the rotation from world to celestial directions
    vec3 sun;
    vec3 moon;
    float moon_lit;           // lit fraction of the moon's disc
};

/* The world direction of right ascension ra and declination dec. */
static vec3 from_celestial(const vec3 cel[3], float ra, float dec)
{
    float cd = cosf(dec);

    return cel[0] * (cd * cosf(ra)) + cel[1] * (cd * sinf(ra)) + cel[2] * sinf(dec);
}

/*
 * The sky at day_time (0..1 from midnight) on day day_number. One season
 * (the sun's declination is fixed), solar time (noon is when the sun is due
 * south), and the moon on the ecliptic, its phase from the day number. x is
 * north, y up and z east, so the celestial pole stands SKY_LATITUDE up over
 * the north.
 */
static void sky_at(double day_time, double day_number, sky_state* s)
{
    float lat = SKY_LATITUDE * PI_F / 180.0f;
    float dec = SUN_DECLINATION * PI_F / 180.0f;
    // Late summer: past the solstice, the sun's longitude beyond 90 degrees.
    float sun_lon = PI_F - asinf(sinf(dec) / sinf(OBLIQUITY));
    float sun_ra = atan2f(sinf(sun_lon) * cosf(OBLIQUITY), cosf(sun_lon));
    float lst = sun_ra + (float)((day_time - 0.5) * TWO_PI_F);
    double phase = fmod((day_number + day_time - NEW_MOON_DAY) / SYNODIC_MONTH, 1.0);
    float moon_lon;
    float moon_ra;
    float moon_dec;

    if (phase < 0.0)
    {
        phase += 1.0;
    }
    moon_lon = sun_lon + (float)phase * TWO_PI_F;
    moon_ra = atan2f(sinf(moon_lon) * cosf(OBLIQUITY), cosf(moon_lon));
    moon_dec = asinf(sinf(moon_lon) * sinf(OBLIQUITY));
    s->cel[0] = v3(-sinf(lat) * cosf(lst), cosf(lat) * cosf(lst), -sinf(lst));
    s->cel[1] = v3(-sinf(lat) * sinf(lst), cosf(lat) * sinf(lst), cosf(lst));
    s->cel[2] = v3(cosf(lat), sinf(lat), 0.0f);
    s->sun = normalize(from_celestial(s->cel, sun_ra, dec));
    s->moon = normalize(from_celestial(s->cel, moon_ra, moon_dec));
    s->moon_lit = 0.5f * (1.0f - dot(s->sun, s->moon));
}

/* The sky at w's time of day. */
static void sky_now(const world* w, sky_state* s)
{
    sky_at(w->day_time, w->day_number, s);
}

/* How long a day and its night take, in seconds. */
static double day_period(const world* w)
{
    return (w->cfg.day_minutes > 0.0f) ? w->cfg.day_minutes * 60.0 : 86400.0;
}

/* How deep in the treetops (radians) the sun and the moon fade out at w's pace of day: see HORIZON_FADE. */
static float horizon_fade(const world* w)
{
    // Near the horizon they climb or sink no faster than this (radians a second).
    float rate = (float)(TWO_PI_F / day_period(w)) * cosf(SKY_LATITUDE * PI_F / 180.0f);

    return fmaxf(HORIZON_FADE, rate * HORIZON_FADE_SECONDS);
}

/* How much of the night sky shows: 0 by day, 1 once the sun is well down. */
static float night_sky(const sky_state* s)
{
    return 1.0f - smoothstepf(-0.25f, -0.04f, s->sun.y);
}

/* The top of the sky in the close view, as a tan up from level. */
static float close_view_top(void)
{
    return 0.5f * (VIEW_SLOPE_TOP + VIEW_SLOPE_BOTTOM) + CLOSE_SHIFT + 0.5f * (VIEW_SLOPE_TOP - VIEW_SLOPE_BOTTOM) / CLOSE_ZOOM;
}

static void start_meteor(world* w)
{
    rng_state* r = &w->sky_rng;
    meteor* m = nullptr;
    bool wide = w->view_wide > 0.5f;
    float hx = view_half_slope(w) / (wide ? 1.0f : CLOSE_ZOOM);
    float top = wide ? VIEW_SLOPE_TOP : close_view_top();
    float low = 0.10f;
    float sx;
    float sy;
    float ex;
    float ey;
    float heading;
    float span;
    float side;
    int i;

    for (i = 0; i < MAX_METEORS; i++)
    {
        if (m == nullptr && !w->meteors[i].active)
        {
            m = &w->meteors[i];
        }
    }
    if (m != nullptr)
    {
        // Somewhere in the sky the camera sees now, above the far trees,
        // falling at a slant: as a pinhole camera sees (x, y, -1) at the
        // slopes x and y, pick the streak's ends there.
        sx = rng_range(r, -0.85f, 0.85f) * hx;
        sy = low + 0.03f + (top * 0.95f - low - 0.03f) * rng_range(r, 0.3f, 1.0f);
        heading = wide ? rng_range(r, 0.15f, 1.1f) : rng_range(r, 0.1f, 0.6f);
        span = rng_range(r, 4.0f, 18.0f) * PI_F / 180.0f;
        side = (rng_float(r) < 0.5f) ? -1.0f : 1.0f;
        ex = sx + side * cosf(heading) * span;
        ey = sy - sinf(heading) * span;
        if (ey < low)
        {
            // Burn out before it would drop behind the trees.
            float t = (sy - low) / (sy - ey);
            ex = sx + (ex - sx) * t;
            ey = low;
        }
        m->a = normalize(v3(sx, sy, -1.0f));
        m->b = normalize(v3(ex, ey, -1.0f));
        m->age = 0.0f;
        m->life = rng_range(r, 0.25f, 1.2f);
        m->brightness = (rng_float(r) < 0.1f) ? rng_range(r, 2.0f, 4.0f) : rng_range(r, 0.6f, 2.0f);
        m->active = true;
    }
}

/* The time of day, the breeze, and shooting stars. The sky has its own random numbers, so the fire plays out the same at any hour. */
static void sky_step(world* w, float dt)
{
    double period = day_period(w);
    float t = (float)fmod(w->time, 100000.0);
    float ph = (float)(w->seed % 1000u);
    sky_state s;
    int i;

    w->day_time += dt / period;
    if (w->day_time >= 1.0)
    {
        w->day_time -= 1.0;
        w->day_number += 1.0;
    }

    // A breeze that comes and goes, ruffling the lake.
    w->wind = clampf(0.45f + 0.3f * sinf(t * 0.0123f + ph) + 0.2f * sinf(t * 0.0371f + ph * 1.7f), 0.08f, 1.0f);

    for (i = 0; i < MAX_METEORS; i++)
    {
        meteor* m = &w->meteors[i];
        if (m->active)
        {
            m->age += dt;
            m->active = m->age < m->life;
        }
    }
    // About one shooting star every minute or two once it is dark.
    sky_now(w, &s);
    if (night_sky(&s) > 0.5f)
    {
        w->meteor_wait -= dt;
        if (w->meteor_wait <= 0.0f)
        {
            start_meteor(w);
            w->meteor_wait = rng_range(&w->sky_rng, 60.0f, 120.0f);
        }
    }
}

void world_set_day(world* w, double day_time, double day_number)
{
    w->day_time = day_time - floor(day_time);
    w->day_number = day_number;
}

void world_shooting_star(world* w)
{
    start_meteor(w);
}

double world_moon_day(double phase, double day_time)
{
    // Some 27 years on from the epoch: the 330th new moon.
    return NEW_MOON_DAY + SYNODIC_MONTH * (330.0 + phase) - day_time;
}

/*
 * Lay out the ring's stones: edge to edge round the circle midway between
 * RING_R_IN and RING_R_OUT, one in each of RING_STONES equal slots (the
 * shaders find a stone by its slot), sunk to about half their height. The
 * stones nearest the camera are the low ones, so the fire shows over them.
 */
static void lay_stones(world* w)
{
    float slot = TWO_PI_F / RING_STONES;
    float rc = 0.5f * (RING_R_IN + RING_R_OUT);
    rng_state r;
    int i;

    rng_seed(&r, w->seed * 7919u + 17u);
    for (i = 0; i < RING_STONES; i++)
    {
        pit_stone* s = &w->stones[i];
        float a = (i + 0.5f + rng_range(&r, -0.22f, 0.22f)) * slot;
        float yaw = a + rng_range(&r, -0.175f, 0.175f);
        float dist = rc + rng_range(&r, -0.025f, 0.025f);
        float front = powf(fmaxf(cosf(a), 0.0f), 2.0f);
        s->rad = v3(sinf(yaw), 0.0f, cosf(yaw));
        s->tan = v3(cosf(yaw), 0.0f, -sinf(yaw));
        s->r.x = rc * slot * 0.5f * rng_range(&r, 0.88f, 1.10f);
        s->r.y = rng_range(&r, 0.15f, 0.18f);
        s->r.z = 0.15f * rng_range(&r, 0.85f, 1.15f);
        s->top = RING_H * rng_range(&r, 0.68f, 1.0f) * (1.0f - 0.3f * front);
        s->c = v3(PIT_X + dist * sinf(a), s->top - s->r.y, PIT_Z + dist * cosf(a));
        s->boxy = rng_float(&r);
    }
}

void world_init(world* w, const world_config* cfg, uint64_t seed, float stage, double day_time, double day_number)
{
    float st = saturatef(stage);
    int count;
    int i;
    int k;

    memset(w, 0, sizeof(*w));
    w->cfg = *cfg;
    fire_tuning_defaults(&w->tune);
    w->seed = seed;
    rng_seed(&w->rng, seed);
    w->burn_scale = 60.0f / fmaxf(cfg->visit_minutes, 1.0f);
    rng_seed(&w->sky_rng, seed ^ 0x5157u);
    world_set_day(w, day_time, day_number);
    w->meteor_wait = rng_range(&w->sky_rng, 10.0f, 90.0f);
    lay_stones(w);
    w->last_who = -1;
    w->last_gag = -1;
    w->next_who = -1;
    w->view_force = -1;
    rng_seed(&w->dog_rng, seed ^ 0xd06d06d06ull);
    w->next_dogs = rng_range(&w->dog_rng, 90.0f, 600.0f);

    // A typical stack: two logs side by side on the ash, one or two across the top.
    count = 4 - (int)(st * 2.2f);
    {
        static const float Z[4] = { -0.12f, 0.11f, 0.0f, -0.04f };
        static const float Y[4] = { 0.0f, 0.0f, 0.14f, 0.28f };
        float lean = (rng_float(&w->rng) < 0.5f) ? -1.0f : 1.0f;
        for (i = 0; i < count; i++)
        {
            float radius = rng_range(&w->rng, 0.055f, 0.075f);
            float len = rng_range(&w->rng, 0.46f, 0.62f);
            float yaw = rng_range(&w->rng, -0.1f, 0.1f);
            vec3 c = v3(PIT_X + rng_range(&w->rng, -0.07f, 0.07f), BED_Y + radius + Y[i] + 0.01f, PIT_Z + Z[i]);
            log_body* l = &w->logs[i];
            if (i >= 2)
            {
                // The upper logs lie across the lower ones at an angle.
                yaw = lean * rng_range(&w->rng, 0.35f, 0.6f);
                lean = -lean;
            }
            make_log(w, l, c, yaw, len, radius);
            // How far along it has burnt. The upper logs are the newer ones.
            l->mass = clampf(1.0f - st * rng_range(&w->rng, 0.75f, 0.98f) * ((i < 2) ? 1.0f : 0.85f), 0.12f, 1.0f);
            set_size_from_mass(l);
            l->heat = (st < 0.03f && i >= 2) ? 0.15f : rng_range(&w->rng, 0.6f, 0.95f);
            l->charring = (i < 2) ? saturatef(st * 4.0f + 0.5f) : saturatef(st * 1.8f + 0.05f);
        }
    }
    w->log_count = count;
    w->coal = 0.35f + 0.3f * st;
    w->coal_glow = w->coal;
    w->fire_level = 0.6f;

    // Let it all settle.
    for (k = 0; k < 360; k++)
    {
        physics_step(w, WORLD_DT);
    }
    // Discard any sparks from the settling.
    w->part_count = 0;
    for (i = 0; i < w->log_count; i++)
    {
        w->logs[i].fall_speed = 0.0f;
    }

    // The next visit is due when the fire needs it.
    w->next_visit = (1.0 - st) * cfg->visit_minutes * 60.0 * rng_range(&w->rng, 0.8f, 1.15f) + 20.0;
}

void world_set_interval(world* w, float minutes)
{
    float old_scale = w->burn_scale;
    double remaining = w->next_visit - w->time;

    w->cfg.visit_minutes = minutes;
    w->burn_scale = 60.0f / fmaxf(minutes, 1.0f);
    if (remaining > 0.0 && w->burn_scale > 0.0f)
    {
        w->next_visit = w->time + remaining * old_scale / w->burn_scale;
    }
}

float world_fuel(const world* w)
{
    float sum = 0.0f;
    int i;

    for (i = 0; i < w->log_count; i++)
    {
        sum += log_volume(&w->logs[i]) / STD_LOG_VOLUME;
    }
    return sum;
}

// ------------------------------------------------------------------ visits

static int pick_who(world* w)
{
    int weights[WHO_COUNT] = { 3, 3, 3, 2, 2, 2, 2 };
    int total = 0;
    int pick = WHO_HANK;
    int r;
    int i;

    if (!w->cfg.cheeky)
    {
        weights[WHO_LADY_RED] = 0;
        weights[WHO_LADY_BLONDE] = 0;
        weights[WHO_LADY_PJ] = 3;
    }
    if (w->last_who >= 0 && weights[w->last_who] > 1)
    {
        weights[w->last_who] = 1;
    }
    for (i = 0; i < WHO_COUNT; i++)
    {
        total += weights[i];
    }
    r = rng_int(&w->rng, total);
    for (i = 0; i < WHO_COUNT; i++)
    {
        if (r >= 0 && r < weights[i])
        {
            pick = i;
        }
        r -= weights[i];
    }
    return pick;
}

/* An end's speed over the last step (m/s). */
static float log_speed(const log_body* l)
{
    return fmaxf(length(l->p[0] - l->prev[0]), length(l->p[1] - l->prev[1])) / WORLD_DT;
}

/* Lying out of the fire: outside the ring's inside, on the bank (not down at the water), in reach. */
static bool off_the_fire(const log_body* l)
{
    vec3 c = log_centre(l);

    return pit_dist2(c) > (RING_R_IN + 0.04f) * (RING_R_IN + 0.04f) && floor_height(c) > -0.06f && fabsf(c.x) < 3.5f &&
           c.z < 2.5f;
}

/*
 * The logs lying out of the fire that a visitor could put back (still, cool
 * enough to hold, not burnt to nothing), nearest the front of the ring
 * first, up to max. moving says whether one out of the fire is still rolling.
 */
static int collect_strays(const world* w, stray_log* out, int max, bool* moving)
{
    int idx[MAX_LOGS];
    float key[MAX_LOGS];
    int n = 0;
    int count = 0;
    int i;
    int j;

    *moving = false;
    for (i = 0; i < w->log_count; i++)
    {
        const log_body* l = &w->logs[i];
        if (off_the_fire(l))
        {
            bool still = l->sleeping || log_speed(l) < 0.05f;
            if (!still)
            {
                *moving = true;
            }
            else if (l->heat < 0.35f && l->mass > 0.03f)
            {
                vec3 c = log_centre(l);
                idx[n] = i;
                key[n] = (c.x - PIT_X) * (c.x - PIT_X) + (c.z - 1.0f) * (c.z - 1.0f);
                n++;
            }
        }
    }
    // Nearest first (a few at most: a simple selection).
    for (i = 0; i < n && count < max; i++)
    {
        int best = i;
        for (j = i + 1; j < n; j++)
        {
            if (key[j] < key[best])
            {
                best = j;
            }
        }
        {
            int ti = idx[i];
            float tk = key[i];
            idx[i] = idx[best];
            key[i] = key[best];
            idx[best] = ti;
            key[best] = tk;
        }
        out[count].a = w->logs[idx[i]].p[0];
        out[count].b = w->logs[idx[i]].p[1];
        out[count].radius = w->logs[idx[i]].radius;
        out[count].id = w->logs[idx[i]].id;
        count++;
    }
    return count;
}

void world_drop_log(world* w, float x, float z, float yaw)
{
    if (w->log_count < MAX_LOGS)
    {
        log_body* l = &w->logs[w->log_count];
        float radius = rng_range(&w->rng, 0.055f, 0.07f);
        vec3 c = v3(x, floor_height(v3(x, 0.0f, z)) + radius + 0.01f, z);
        make_log(w, l, c, yaw, rng_range(&w->rng, 0.46f, 0.6f), radius);
        l->charring = 0.25f;
        w->log_count++;
        wake_all(w);
    }
}

bool world_summon(world* w, int who, int gag, int side)
{
    bool started = false;

    if (!w->vis.active)
    {
        int n;
        float fuel = world_fuel(w);
        float s;
        int chosen = (who >= 0 && who < WHO_COUNT) ? who : ((w->next_who >= 0) ? w->next_who : pick_who(w));
        int g = (gag >= 0 && gag < GAG_COUNT) ? gag : visitor_pick_gag(chosen, w->cfg.cheeky, w->last_gag, &w->rng);
        if (side < 0)
        {
            s = (rng_float(&w->rng) < 0.5f) ? -1.0f : 1.0f;
        }
        else
        {
            s = (side == 0) ? -1.0f : 1.0f;
        }
        stray_log strays[MAX_STRAYS];
        bool moving;
        int n_strays = collect_strays(w, strays, MAX_STRAYS, &moving);
        n = (fuel < 0.9f) ? 3 : ((fuel < 1.8f) ? 2 : ((fuel < 2.6f) ? 1 : 0));
        if (n > MAX_LOGS - w->log_count)
        {
            n = MAX_LOGS - w->log_count;
        }
        // The strays they see on the way in are walked round, and fetched after.
        visitor_begin(&w->vis, chosen, g, s, n, view_half_slope(w), strays, n_strays, &w->rng);
        w->last_who = chosen;
        w->last_gag = g;
        w->next_who = -1;
        started = true;
    }
    return started;
}

static void release_logs(world* w)
{
    vec3 a[MAX_CARRIED];
    vec3 b[MAX_CARRIED];
    const visitor* v = &w->vis;
    vec3 from = v3(0.0f, 0.0f, 0.0f);
    vec3 aim = v3(PIT_X + rng_range(&w->rng, -0.12f, 0.12f), 0.0f, PIT_Z + rng_range(&w->rng, -0.12f, 0.12f));
    vec3 toss;
    int i;

    visitor_carried_logs(v, a, b, MAX_CARRIED);
    // A gentle lob into the middle of the pit, give or take, all of the
    // armful together (aimed apart, they met in the air). A fixed 2 m/s
    // forward carried most logs over the far stones.
    for (i = 0; i < v->carried_count; i++)
    {
        from += (a[i] + b[i]) * (0.5f / (float)v->carried_count);
    }
    {
        vec3 across = v3(aim.x - from.x, 0.0f, aim.z - from.z);
        float vy = 0.6f;
        float drop = fmaxf(from.y - (BED_Y + 0.12f), 0.0f);
        float flight = (vy + sqrtf(vy * vy + 2.0f * GRAVITY * drop)) / GRAVITY;
        float dist = length(across);
        float speed = fminf(dist / fmaxf(flight, 0.05f), 2.0f);
        toss = ((dist > 1e-4f) ? across * (speed / dist) : v3(0.0f, 0.0f, 0.0f)) + v3(0.0f, vy, 0.0f);
    }
    for (i = 0; i < v->carried_count && w->log_count < MAX_LOGS; i++)
    {
        const carried_log* c = &v->carried[i];
        log_body* l = &w->logs[w->log_count];
        // A little turn each, the ends going slightly different ways.
        vec3 jitter = rand_vec(&w->rng, 0.05f);
        memset(l, 0, sizeof(*l));
        l->p[0] = a[i];
        l->p[1] = b[i];
        l->prev[0] = a[i] - (toss + jitter) * WORLD_DT;
        l->prev[1] = b[i] - (toss - jitter) * WORLD_DT;
        l->radius = c->radius;
        // One picked up off the ground carries on from how far it had burnt.
        l->radius0 = c->radius0;
        l->length = c->length;
        l->length0 = c->length0;
        l->mass = c->mass;
        l->heat = c->heat;
        l->charring = c->charring;
        l->seed = c->seed;
        l->species = c->species;
        l->cut = c->cut;
        l->pop_timer = rng_range(&w->rng, 10.0f, 40.0f);
        l->id = w->next_log_id++;
        w->log_count++;
    }
    wake_all(w);
}

/* Hand a stray log (by id) to the visitor, as they take hold of it. */
static void pick_up_log(world* w, int id)
{
    visitor* v = &w->vis;
    int found = -1;
    int i;

    for (i = 0; i < w->log_count; i++)
    {
        if (w->logs[i].id == id)
        {
            found = i;
        }
    }
    if (found >= 0)
    {
        const log_body* l = &w->logs[found];
        const skeleton* k = &v->sk;
        carried_log* c = &v->carried[0];
        // visitor_carried_logs runs a log from the right hand to the left:
        // the other way round, a split log's faces swap sides.
        bool flip = dot(k->wrist[1] - k->wrist[0], l->p[1] - l->p[0]) < 0.0f;
        vec3 dir = normalize(flip ? l->p[0] - l->p[1] : l->p[1] - l->p[0]);
        c->radius = l->radius;
        c->length = l->length;
        c->seed = l->seed;
        c->species = l->species;
        c->cut = l->cut;
        if (flip && l->cut == LOG_QUARTER_A)
        {
            c->cut = LOG_QUARTER_B;
        }
        else if (flip && l->cut == LOG_QUARTER_B)
        {
            c->cut = LOG_QUARTER_A;
        }
        c->radius0 = l->radius0;
        c->length0 = l->length0;
        c->mass = l->mass;
        c->heat = l->heat;
        c->charring = l->charring;
        // As it lies, in the body frame, so it does not turn in the hands until lifted.
        c->lie = v3(dot(dir, k->left), dir.y, dot(dir, k->fwd));
        v->carried_count = 1;
        v->released = false;
        remove_log(w, found);
    }
    else
    {
        // Gone since (burnt away, or knocked into the fire): empty hands.
        v->carried_count = 0;
    }
}

static void handle_event(world* w, const visit_event* e)
{
    const skeleton* k = &w->vis.sk;
    int i;

    switch (e->type)
    {
        case EV_RELEASE_LOGS:
            release_logs(w);
            break;
        case EV_PICK_UP:
            pick_up_log(w, e->arg);
            break;
        case EV_FART:
            w->gas.active = true;
            w->gas.amount = 0.6f;
            break;
        case EV_FLARE:
            w->flare = 1.0f;
            spark_burst(w, v3(PIT_X, BED_Y + 0.2f, PIT_Z), 70, 2.0f, 0.12f);
            break;
        case EV_CLAP:
            for (i = 0; i < 3; i++)
            {
                vec3 at = (k->wrist[0] + k->wrist[1]) * 0.5f + rand_vec(&w->rng, 0.03f);
                spawn_puff(w, at, v3(rng_range(&w->rng, -0.15f, 0.15f), -0.1f, rng_range(&w->rng, -0.1f, 0.1f)), 0.02f, 0.08f,
                           v3(0.45f, 0.40f, 0.33f), 0.18f, 1.2f, -0.05f, 2.0f);
            }
            break;
        case EV_KISS:
            {
                world_particle* p = new_particle(w, PK_HEART);
                if (p != nullptr)
                {
                    p->pos = k->wrist[0] + v3(0.0f, 0.05f, 0.05f);
                    p->vel = v3((CAM_X - p->pos.x) * 0.12f, 0.08f, 1.0f);
                    p->size = 0.035f;
                    p->grow = 0.025f;
                    p->color = v3(0.95f, 0.08f, 0.22f);
                    p->alpha = 1.0f;
                    p->life = 3.4f;
                }
            }
            break;
        case EV_SMOKE_BUTT:
            w->butt_smoke = 2.2f;
            break;
        default:
            break;
    }
}

static void visit_step(world* w, float dt)
{
    visit_event events[16];
    int n;
    int i;

    // Choose the next visitor a few seconds early: the renderer loads their
    // model in the background meanwhile.
    if (!w->vis.active && w->next_who < 0 && w->time >= w->next_visit - 5.0)
    {
        w->next_who = pick_who(w);
    }
    if (!w->vis.active && w->time >= w->next_visit)
    {
        world_summon(w, -1, -1, -1);
        w->next_visit = w->time + w->cfg.visit_minutes * 60.0 * rng_range(&w->rng, 0.75f, 1.25f);
    }
    if (w->vis.active)
    {
        visitor* v = &w->vis;
        n = visitor_update(v, dt, &w->rng, events, 16);
        for (i = 0; i < n; i++)
        {
            handle_event(w, &events[i]);
        }

        // Their own logs are in: what is lying out of the fire, once it has
        // stopped rolling (or after a few seconds' watching it), is fetched.
        if (visitor_tidy_due(v) && v->t >= v->tidy_time)
        {
            stray_log strays[MAX_STRAYS];
            bool moving;
            int count = collect_strays(w, strays, MAX_STRAYS, &moving);
            if (!moving || v->t > v->tidy_time + 3.0f)
            {
                visitor_tidy(v, strays, count, &w->rng);
            }
        }

        // Gas drifting from the culprit towards the fire.
        if (w->gas.active)
        {
            const skeleton* k = &v->sk;
            vec3 butt = k->pelvis - k->pz * (0.2f * v->look.scale);
            vec3 to_fire = normalize(v3(PIT_X, 0.55f, PIT_Z) - butt);
            if (rng_float(&w->rng) < dt * 24.0f)
            {
                spawn_puff(w, butt + rand_vec(&w->rng, 0.03f), to_fire * rng_range(&w->rng, 0.45f, 0.7f) + rand_vec(&w->rng, 0.08f),
                           0.05f, 0.16f, v3(0.42f, 0.55f, 0.12f), 0.30f, 2.1f, 0.0f, 0.2f);
            }
            w->gas.amount -= dt;
            if (w->gas.amount <= 0.0f)
            {
                w->gas.active = false;
            }
        }

        // Smoke from a backside that got too close.
        if (w->butt_smoke > 0.0f)
        {
            const skeleton* k = &v->sk;
            vec3 butt = k->pelvis - k->pz * (0.19f * v->look.scale);
            if (rng_float(&w->rng) < dt * 16.0f)
            {
                spawn_puff(w, butt + rand_vec(&w->rng, 0.04f), v3(0.0f, 0.25f, 0.0f) + rand_vec(&w->rng, 0.08f), 0.04f, 0.13f,
                           v3(0.20f, 0.19f, 0.18f), 0.4f * saturatef(w->butt_smoke), 1.6f, 0.15f, 0.8f);
            }
            w->butt_smoke -= dt;
        }
    }
}

// --------------------------------------------------------------------- dogs

/* Between the dogs' visits: they come by now and then, not every night hour. */
static const float DOG_GAP_MIN = 8.0f * 60.0f;
static const float DOG_GAP_MAX = 25.0f * 60.0f;
/* Dark enough for them: the sun's direction this far below level (about 6 degrees down). */
static const float DOG_DARK = -0.10f;
/* They come only when it will stay dark, and nobody come by, for this long. */
static const double DOG_STAY = 150.0;

bool world_dark(const world* w)
{
    sky_state s;

    sky_now(w, &s);
    return s.sun.y < DOG_DARK;
}

/* Whether the dogs may come now: night for a while yet, and no visitor about or due soon. */
static bool dogs_may_come(const world* w)
{
    double later = w->day_time + DOG_STAY / day_period(w);
    sky_state s;

    sky_at(later - floor(later), w->day_number + floor(later), &s);
    return world_dark(w) && s.sun.y < DOG_DARK && !w->vis.active && w->next_who < 0 &&
           w->next_visit - w->time > DOG_STAY;
}

/* Send the dogs in now, to walk round the props and any log lying out of the fire. */
static void dogs_start(world* w, int breed_a, int breed_b)
{
    dog_obstacle obs[DOG_MAX_OBSTACLES];
    int n = 0;
    int i;

    // The fire's ring takes one place of the scene's.
    for (i = 0; i < w->prop_count && n < DOG_MAX_OBSTACLES - 1; i++)
    {
        obs[n] = w->props[i];
        n++;
    }
    for (i = 0; i < w->log_count && n < DOG_MAX_OBSTACLES - 1; i++)
    {
        const log_body* l = &w->logs[i];
        if (off_the_fire(l) && l->mass > 0.03f)
        {
            obs[n].a = l->p[0];
            obs[n].b = l->p[1];
            obs[n].r = l->radius + 0.02f;
            n++;
        }
    }
    dog_scene_obstacles(&w->dogs, obs, n);
    dog_scene_start(&w->dogs, breed_a, breed_b, w->cfg.cheeky, view_half_slope(w), &w->dog_rng);
}

static void dogs_step(world* w, float dt)
{
    if (w->dogs.active)
    {
        // A visitor on the way: off they run.
        if (w->vis.active || w->next_who >= 0)
        {
            dog_scene_flee(&w->dogs, &w->dog_rng);
        }
        dog_scene_step(&w->dogs, dt, &w->dog_rng);
        if (!w->dogs.active)
        {
            w->next_dogs = w->time + rng_range(&w->dog_rng, DOG_GAP_MIN, DOG_GAP_MAX);
        }
    }
    else if (w->time >= w->next_dogs)
    {
        if (dogs_may_come(w))
        {
            dogs_start(w, -1, -1);
        }
        else
        {
            // Not now: look again in a little while, so after dusk they come in their own time.
            w->next_dogs = w->time + rng_range(&w->dog_rng, 15.0f, 150.0f);
        }
    }
}

bool world_call_dogs(world* w, int breed_a, int breed_b)
{
    bool ok = !w->dogs.active && !w->vis.active && w->next_who < 0;

    if (ok)
    {
        dogs_start(w, breed_a, breed_b);
    }
    return ok;
}

void world_set_props(world* w, const float feet[][5], int count)
{
    int i;

    w->prop_count = 0;
    for (i = 0; i < count && w->prop_count < DOG_MAX_OBSTACLES; i++)
    {
        dog_obstacle* o = &w->props[w->prop_count];
        o->a = v3(feet[i][0], 0.0f, feet[i][1]);
        o->b = v3(feet[i][2], 0.0f, feet[i][3]);
        o->r = feet[i][4];
        w->prop_count++;
    }
}

// --------------------------------------------------------------------- step

void world_step(world* w)
{
    float dt = WORLD_DT;
    float before = fmodf((float)w->time, WAKE_PERIOD);

    w->time += dt;
    if (fmodf((float)w->time, WAKE_PERIOD) < before)
    {
        wake_all(w);
    }
    sky_step(w, dt);
    visit_step(w, dt);
    dogs_step(w, dt);
    view_step(w, dt);
    physics_step(w, dt);
    burn_step(w, dt);
    ambient_sparks(w, dt);
    update_particles(w, dt);
}


float world_exposure(const world* w)
{
    sky_state s;
    float fire;
    float day;
    float moon;

    // The eye adapts part of the way: to the fire at night, to the daylight.
    sky_now(w, &s);
    fire = 0.35f * powf(0.3f + 0.7f * clampf(w->fire_level, 0.0f, 1.3f), 0.9f);
    day = 0.55f * powf(saturatef((s.sun.y + 0.18f) / 0.5f), 2.5f);
    moon = 0.002f * s.moon_lit * saturatef(s.moon.y * 4.0f);
    return 0.53f / powf(fire + day + moon, 0.6f);
}

// ------------------------------------------------------------- gpu inputs

/* Where the camera sees p on the fire plane, in simulation cells. */
static void to_cells(vec3 p, float* x, float* y, float* scale)
{
    float k = (FIRE_Z - CAM_Z) / (p.z - CAM_Z);
    vec3 cam = v3(CAM_X, CAM_Y, CAM_Z);
    vec3 q = cam + (p - cam) * k;

    *x = (q.x - FIRE_X0) / SIM_CELL;
    *y = (q.y - FIRE_Y0) / SIM_CELL;
    *scale = k;
}

static void add_emitter(sim_constants* sc, int* n, vec3 a, vec3 b, float radius, float strength, float smoulder, float seed,
                        float thickness_scale)
{
    if (*n < MAX_EMITTERS && strength > 0.001f)
    {
        float k;
        float* e0 = sc->emit[*n * 2];
        float* e1 = sc->emit[*n * 2 + 1];
        to_cells(a, &e0[0], &e0[1], &k);
        to_cells(b, &e0[2], &e0[3], &k);
        e1[0] = strength;
        e1[1] = fmaxf(radius * k / SIM_CELL * 0.55f * thickness_scale, 2.0f);
        e1[2] = smoulder;
        e1[3] = seed;
        (*n)++;
    }
}

void world_sim_constants(const world* w, sim_constants* sc)
{
    const fire_tuning* t = &w->tune;
    int n = 0;
    int i;

    memset(sc, 0, sizeof(*sc));
    sc->step[0] = WORLD_DT;
    sc->step[1] = (float)fmod(w->time, 4096.0);
    sc->step[3] = t->jet;
    sc->flow[0] = t->buoyancy;
    sc->flow[1] = t->smoke_weight;
    sc->flow[2] = t->vorticity;
    sc->flow[3] = t->turbulence;
    sc->burn[0] = t->burn_rate;
    sc->burn[1] = t->heat_per_fuel;
    sc->burn[2] = t->smoke_per_fuel;
    sc->burn[3] = t->cooling;
    sc->decay[0] = t->damping;
    sc->decay[1] = t->smoke_decay;
    sc->decay[2] = t->fuel_decay;
    sc->decay[3] = t->radiative;

    for (i = 0; i < w->log_count; i++)
    {
        const log_body* l = &w->logs[i];
        float flame = smoothstepf(0.1f, 0.7f, l->heat);
        float smoke = 0.35f * saturatef(l->heat * 4.0f) * (1.0f - flame);
        float strength = t->emit * (flame * (0.45f + 0.55f * sqrtf(l->mass)) + smoke) * (1.0f + w->flare * 1.5f);
        if (!in_pit(log_centre(l)))
        {
            strength *= 0.2f;
        }
        {
            vec3 up = v3(0.0f, l->radius * 0.7f, 0.0f);
            add_emitter(sc, &n, l->p[0] + up, l->p[1] + up, l->radius, strength, 1.0f - flame, l->seed, t->thickness);
        }
    }

    // Low flames licking up from the coal bed.
    if (w->coal_glow > 0.02f)
    {
        float strength = t->emit * 0.22f * w->coal_glow;
        vec3 y = v3(PIT_X, BED_Y + 0.015f, PIT_Z);
        add_emitter(sc, &n, y + v3(-0.38f, 0.0f, -0.05f), y + v3(-0.04f, 0.0f, 0.02f), 0.03f, strength, 0.08f, 91.0f, 1.0f);
        add_emitter(sc, &n, y + v3(0.02f, 0.0f, 0.0f), y + v3(0.37f, 0.0f, -0.06f), 0.03f, strength, 0.08f, 57.0f, 1.0f);
    }

    // A sudden flare-up across the whole pit.
    if (w->flare > 0.03f)
    {
        vec3 y = v3(PIT_X, BED_Y + 0.12f, PIT_Z);
        add_emitter(sc, &n, y - v3(0.40f, 0.0f, 0.0f), y + v3(0.40f, 0.0f, 0.0f), 0.08f, t->emit * 2.5f * w->flare, 0.0f, 33.0f, 1.0f);
    }
    sc->step[2] = (float)n;
}

/*
 * Figure g's shadow capsules are caps[first..first + count): a sphere round
 * them, so the shaders can skip the figure wherever a shadow ray passes
 * nowhere near, then where they are.
 */
static void cap_group(frame_constants* fc, int g, int first, int count)
{
    vec3 lo = v3(1e9f, 1e9f, 1e9f);
    vec3 hi = v3(-1e9f, -1e9f, -1e9f);
    vec3 c;
    float r = 0.0f;
    int i;

    for (i = first * 2; i < (first + count) * 2; i++)
    {
        vec3 q = v3(fc->caps[i][0], fc->caps[i][1], fc->caps[i][2]);
        lo = v3(fminf(lo.x, q.x), fminf(lo.y, q.y), fminf(lo.z, q.z));
        hi = v3(fmaxf(hi.x, q.x), fmaxf(hi.y, q.y), fmaxf(hi.z, q.z));
    }
    c = (lo + hi) * 0.5f;
    for (i = first * 2; i < (first + count) * 2; i++)
    {
        vec3 q = v3(fc->caps[i][0], fc->caps[i][1], fc->caps[i][2]);
        r = fmaxf(r, length(q - c) + fc->caps[i][3]);
    }
    fc->cap_groups[g * 2][0] = c.x;
    fc->cap_groups[g * 2][1] = c.y;
    fc->cap_groups[g * 2][2] = c.z;
    fc->cap_groups[g * 2][3] = r;
    fc->cap_groups[g * 2 + 1][0] = (float)first;
    fc->cap_groups[g * 2 + 1][1] = (float)count;
}

void world_frame_constants(const world* w, frame_constants* fc, float width, float height)
{
    sky_state s;
    float f;
    float cx;
    float cy;
    int i;

    world_lens(w, width, height, &f, &cx, &cy);
    memset(fc, 0, sizeof(*fc));
    fc->res[0] = width;
    fc->res[1] = height;
    fc->res[2] = (float)fmod(w->time, 4096.0);
    fc->res[3] = clampf(w->fire_level, 0.0f, 1.5f);
    fc->proj[0] = f;
    fc->proj[1] = cx;
    fc->proj[2] = cy;
    fc->cam[0] = CAM_X;
    fc->cam[1] = CAM_Y;
    fc->cam[2] = CAM_Z;
    fc->coal[0] = clampf(w->coal, 0.0f, 1.2f);
    fc->coal[1] = w->coal_glow;
    fc->coal[2] = clampf(w->fire_level, 0.0f, 1.3f);
    fc->coal[3] = w->flare;
    fc->counts[0] = (float)w->log_count;
    fc->counts[2] = (float)(w->seed % 1000u);
    fc->light[0] = 1.0f;
    fc->light[1] = 1.0f;
    fc->light[2] = 1.0f;
    fc->light[3] = w->wind;

    sky_now(w, &s);
    fc->sun[0] = s.sun.x;
    fc->sun[1] = s.sun.y;
    fc->sun[2] = s.sun.z;
    fc->sun[3] = s.sun.y;
    fc->moon[0] = s.moon.x;
    fc->moon[1] = s.moon.y;
    fc->moon[2] = s.moon.z;
    fc->moon[3] = s.moon_lit;
    fc->sky[0] = (float)w->day_time;
    fc->sky[1] = night_sky(&s);
    fc->sky[2] = (float)fmod(w->day_number, 4096.0);
    fc->sky[3] = horizon_fade(w);
    for (i = 0; i < 3; i++)
    {
        fc->cel[i][0] = s.cel[i].x;
        fc->cel[i][1] = s.cel[i].y;
        fc->cel[i][2] = s.cel[i].z;
    }
    for (i = 0; i < MAX_METEORS; i++)
    {
        const meteor* m = &w->meteors[i];
        fc->meteors[i * 2][0] = m->a.x;
        fc->meteors[i * 2][1] = m->a.y;
        fc->meteors[i * 2][2] = m->a.z;
        fc->meteors[i * 2][3] = m->active ? clampf(m->age / m->life, 0.001f, 0.999f) : 0.0f;
        fc->meteors[i * 2 + 1][0] = m->b.x;
        fc->meteors[i * 2 + 1][1] = m->b.y;
        fc->meteors[i * 2 + 1][2] = m->b.z;
        fc->meteors[i * 2 + 1][3] = m->brightness;
    }
    for (i = 0; i < RING_STONES; i++)
    {
        const pit_stone* st = &w->stones[i];
        fc->stones[i * 3][0] = st->c.x;
        fc->stones[i * 3][1] = st->c.y;
        fc->stones[i * 3][2] = st->c.z;
        fc->stones[i * 3][3] = st->top;
        fc->stones[i * 3 + 1][0] = st->tan.x;
        fc->stones[i * 3 + 1][1] = st->tan.z;
        fc->stones[i * 3 + 1][2] = st->rad.x;
        fc->stones[i * 3 + 1][3] = st->rad.z;
        fc->stones[i * 3 + 2][0] = st->r.x;
        fc->stones[i * 3 + 2][1] = st->r.y;
        fc->stones[i * 3 + 2][2] = st->r.z;
        fc->stones[i * 3 + 2][3] = st->boxy;
    }
    for (i = 0; i < w->log_count; i++)
    {
        const log_body* l = &w->logs[i];
        fc->logs[i * 3][0] = l->p[0].x;
        fc->logs[i * 3][1] = l->p[0].y;
        fc->logs[i * 3][2] = l->p[0].z;
        fc->logs[i * 3][3] = l->radius;
        fc->logs[i * 3 + 1][0] = l->p[1].x;
        fc->logs[i * 3 + 1][1] = l->p[1].y;
        fc->logs[i * 3 + 1][2] = l->p[1].z;
        fc->logs[i * 3 + 1][3] = l->charring;
        fc->logs[i * 3 + 2][0] = l->heat;
        fc->logs[i * 3 + 2][1] = l->seed;
        // The shaders unpack these: species = code mod 4, cut = code / 4.
        fc->logs[i * 3 + 2][2] = (float)(l->species + 4 * l->cut);
        fc->logs[i * 3 + 2][3] = l->radius0;
    }
    // The figures' shadow capsules: the visitor's, then each dog's, each
    // figure's together as a group of its own.
    {
        int groups = 0;
        int used = 0;
        if (w->vis.active)
        {
            used = visitor_shadow_caps(&w->vis, fc->caps);
            cap_group(fc, groups, 0, used);
            groups++;
        }
        for (i = 0; w->dogs.active && i < DOG_COUNT; i++)
        {
            const dog* d = &w->dogs.dogs[i];
            if (d->active && groups < MAX_CAP_GROUPS && used + DOG_CAPS <= MAX_CAPS)
            {
                int n = dog_shadow_caps(d, &fc->caps[used * 2]);
                cap_group(fc, groups, used, n);
                used += n;
                groups++;
            }
        }
        fc->counts[1] = (float)groups;
    }
}

/*
 * The screen rectangle round a figure's bounding sphere (the corners of its
 * box), a little wide, into box; false if none of it is on screen.
 */
static bool figure_box(const world* w, const float bound[4], float width, float height, float box[4])
{
    float f;
    float cx;
    float cy;
    float x0 = 1e9f;
    float y0 = 1e9f;
    float x1 = -1e9f;
    float y1 = -1e9f;
    bool behind = false;
    int i;

    world_lens(w, width, height, &f, &cx, &cy);
    for (i = 0; i < 8; i++)
    {
        float r = bound[3];
        vec3 c = v3(bound[0] + ((i & 1) ? r : -r), bound[1] + ((i & 2) ? r : -r), bound[2] + ((i & 4) ? r : -r));
        float z = CAM_Z - c.z;
        if (z < 0.05f)
        {
            behind = true;
        }
        else
        {
            float px = cx + f * (c.x - CAM_X) / z;
            float py = cy - f * (c.y - CAM_Y) / z;
            x0 = fminf(x0, px);
            x1 = fmaxf(x1, px);
            y0 = fminf(y0, py);
            y1 = fmaxf(y1, py);
        }
    }
    if (behind)
    {
        x0 = 0.0f;
        y0 = 0.0f;
        x1 = width;
        y1 = height;
    }
    x0 = clampf(floorf(x0) - 2.0f, 0.0f, width);
    y0 = clampf(floorf(y0) - 2.0f, 0.0f, height);
    x1 = clampf(ceilf(x1) + 2.0f, 0.0f, width);
    y1 = clampf(ceilf(y1) + 2.0f, 0.0f, height);
    box[0] = x0;
    box[1] = y0;
    box[2] = x1;
    box[3] = y1;
    return x1 > x0 + 0.5f && y1 > y0 + 0.5f;
}

void world_char_draw(const world* w, char_draw* cd, gpu_prim* prims, float width, float height)
{
    int i;

    memset(cd, 0, sizeof(*cd));
    cd->prims = prims;
    if (w->vis.active && w->vis.look.model != nullptr)
    {
        cd->avatar.visible = true;
        cd->avatar.model = w->vis.look.model;
        cd->avatar.variant = w->vis.look.variant;
        cd->avatar.pose = &w->vis.pose;
    }
    else if (!w->vis.active && w->next_who >= 0)
    {
        visitor_model_for(w->next_who, &cd->preload_model, &cd->preload_variant);
    }
    if (w->vis.active)
    {
        int group_count = 0;
        cd->prim_count = visitor_build_prims(&w->vis, prims, MAX_PRIMS, cd->cc.groups, cd->cc.ranges, &group_count, cd->cc.bound);
        cd->cc.info[0] = (float)cd->prim_count;
        cd->cc.info[1] = (float)group_count;
        cd->visible = figure_box(w, cd->cc.bound, width, height, cd->cc.box) && cd->prim_count > 0;
    }
    // Each dog a figure of its own, its primitives after those before it.
    for (i = 0; w->dogs.active && i < DOG_COUNT && cd->dog_count < DRAW_MAX_DOGS; i++)
    {
        char_constants* cc = &cd->dog_cc[cd->dog_count];
        int group_count = 0;
        int n = dog_build_prims(&w->dogs.dogs[i], prims, cd->prim_count, MAX_PRIMS, cc->groups, cc->ranges, &group_count, cc->bound);
        cc->info[0] = (float)n;
        cc->info[1] = (float)group_count;
        if (n > 0 && figure_box(w, cc->bound, width, height, cc->box))
        {
            cd->prim_count += n;
            cd->dog_count++;
        }
    }
}

int world_particles(const world* w, gpu_particle* out, int max)
{
    float dist[MAX_PARTICLES];
    int order[MAX_PARTICLES];
    int n = 0;
    int i;
    int j;

    // Sparks first: they add light, so their order does not matter.
    for (i = 0; i < w->part_count && n < max; i++)
    {
        const world_particle* p = &w->parts[i];
        if (p->kind == PK_SPARK)
        {
            float h = p->heat;
            vec3 col = v3(1.0f, 0.16f + 0.55f * h, 0.02f + 0.25f * h * h) * (1.5f + 22.0f * h * h);
            gpu_particle* g = &out[n];
            g->pos[0] = p->pos.x;
            g->pos[1] = p->pos.y;
            g->pos[2] = p->pos.z;
            g->pos[3] = p->size;
            g->vel[0] = p->vel.x;
            g->vel[1] = p->vel.y;
            g->vel[2] = p->vel.z;
            g->vel[3] = 0.0f;
            g->color[0] = col.x;
            g->color[1] = col.y;
            g->color[2] = col.z;
            g->color[3] = saturatef(h * 4.0f);
            g->extra[0] = p->seed;
            g->extra[1] = p->age / p->life;
            n++;
        }
    }

    // Then puffs and hearts, far to near.
    {
        int m = 0;
        vec3 cam = v3(CAM_X, CAM_Y, CAM_Z);
        for (i = 0; i < w->part_count; i++)
        {
            if (w->parts[i].kind != PK_SPARK)
            {
                order[m] = i;
                dist[m] = length(w->parts[i].pos - cam);
                m++;
            }
        }
        for (i = 1; i < m; i++)
        {
            int oi = order[i];
            float di = dist[i];
            j = i - 1;
            while (j >= 0 && dist[j] < di)
            {
                order[j + 1] = order[j];
                dist[j + 1] = dist[j];
                j--;
            }
            order[j + 1] = oi;
            dist[j + 1] = di;
        }
        for (i = 0; i < m && n < max; i++)
        {
            const world_particle* p = &w->parts[order[i]];
            float u = p->age / p->life;
            float fade = (p->kind == PK_HEART) ? saturatef((1.0f - u) * 4.0f) * saturatef(u * 8.0f)
                                               : powf(saturatef(1.0f - u), 1.5f) * saturatef(u * 6.0f);
            gpu_particle* g = &out[n];
            g->pos[0] = p->pos.x;
            g->pos[1] = p->pos.y;
            g->pos[2] = p->pos.z;
            g->pos[3] = p->size;
            g->vel[0] = p->vel.x;
            g->vel[1] = p->vel.y;
            g->vel[2] = p->vel.z;
            g->vel[3] = (p->kind == PK_HEART) ? 2.0f : 1.0f;
            g->color[0] = p->color.x;
            g->color[1] = p->color.y;
            g->color[2] = p->color.z;
            g->color[3] = p->alpha * fade;
            g->extra[0] = p->seed;
            g->extra[1] = u;
            n++;
        }
    }
    return n;
}
