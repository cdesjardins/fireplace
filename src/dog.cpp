/*
 * Fireplace - the little dogs at night (see dog.h).
 *
 * A dog's body frame: fwd along its heading on the ground, left square to
 * it, y up. Its pos is the ground under the middle of its body, between the
 * shoulder and hip joints. Legs are LF, RF, LH, RH. Each leg's paw stays
 * where it was put down until its swing comes round in the gait, then it
 * steps to where its home spot (under the shoulder or hip) will be halfway
 * through its next stance. The rest of the dog is posed from the body's
 * place and the paws: two-bone IK for each leg (elbows bend back, stifles
 * forward), and for the neck and head when the nose goes to a scent.
 */
#include "dog.h"

#include <math.h>
#include <string.h>

#include "world_dims.h"

// As in character.hlsl.
#define T_CONE 0
#define T_ELLIPSOID 1
#define MAT_EYE 3
#define MAT_LEATHER 9
#define MAT_FUR 11

#define DRIVE_STAND 0
#define DRIVE_PATH 1
#define DRIVE_HOLD 2

#define GAIT_WALK 0
#define GAIT_TROT 1
#define GAIT_GALLOP 2

#define LEG_LF 0
#define LEG_RF 1
#define LEG_LH 2
#define LEG_RH 3

/* How far the dogs keep from the fire ring's outer edge, and from props (beyond their own half width). */
#define RING_KEEP 0.2f
#define OBSTACLE_KEEP 0.10f

// ----------------------------------------------------------------- breeds

struct breed_shape
{
    const char* name;
    float height;             // at the withers
    float length;             // shoulder joint to hip joint
    float leg;                // elbow height as a fraction of the withers height
    float width;              // half the body's width
    float head;
    float snout;
    float snout_r;
    float neck;
    int ears;
    float ear;
    int tail;
    float tail_len;
};

static const breed_shape BREEDS[BREED_COUNT] =
{
    { "terrier", 0.30f, 0.27f, 0.50f, 0.062f, 0.050f, 0.055f, 0.026f, 0.10f, EARS_PRICKED, 0.045f, TAIL_UP, 0.11f },
    { "dachshund", 0.22f, 0.40f, 0.30f, 0.060f, 0.050f, 0.075f, 0.024f, 0.10f, EARS_FLOPPY, 0.080f, TAIL_LOW, 0.20f },
    { "chihuahua", 0.20f, 0.17f, 0.55f, 0.045f, 0.050f, 0.026f, 0.018f, 0.06f, EARS_PRICKED, 0.065f, TAIL_CURL, 0.12f },
    { "corgi", 0.27f, 0.36f, 0.33f, 0.080f, 0.056f, 0.052f, 0.028f, 0.09f, EARS_PRICKED, 0.075f, TAIL_STUB, 0.04f },
    { "pug", 0.28f, 0.24f, 0.48f, 0.080f, 0.064f, 0.018f, 0.032f, 0.06f, EARS_FLOPPY, 0.040f, TAIL_CURL, 0.08f },
    { "beagle", 0.36f, 0.34f, 0.50f, 0.072f, 0.060f, 0.068f, 0.030f, 0.12f, EARS_FLOPPY, 0.090f, TAIL_UP, 0.20f },
};

/* Coats, as albedo: a real coat's, as the firelight has to find them in the dark. */
static const vec3 FURS[5] =
{
    { 0.035f, 0.031f, 0.028f },   // black
    { 0.110f, 0.065f, 0.038f },   // dark brown
    { 0.075f, 0.072f, 0.070f },   // charcoal
    { 0.140f, 0.092f, 0.055f },   // brindle
    { 0.300f, 0.190f, 0.100f },   // tan
};

/* The gaits: the share of a cycle each paw is down, and where in the cycle each leg (LF, RF, LH, RH) lifts. */
static const float GAIT_DUTY[3] = { 0.68f, 0.56f, 0.40f };
static const float GAIT_OFFSET[3][4] =
{
    { 0.25f, 0.75f, 0.0f, 0.5f },     // walk: LH, LF, RH, RF in turn
    { 0.0f, 0.5f, 0.5f, 0.0f },       // trot: the diagonal pairs together
    { 0.55f, 0.45f, 0.0f, 0.08f },    // gallop: the hinds, then the fronts
};

int dog_breed_from_name(const char* name)
{
    int found = -1;
    int i;

    for (i = 0; i < BREED_COUNT && found < 0; i++)
    {
        if (name != nullptr && strcmp(name, BREEDS[i].name) == 0)
        {
            found = i;
        }
    }
    return found;
}

// ---------------------------------------------------------------- helpers

static float wrap_angle(float a)
{
    float r = fmodf(a + PI_F, TWO_PI_F);

    if (r < 0.0f)
    {
        r += TWO_PI_F;
    }
    return r - PI_F;
}

static vec3 heading(float yaw)
{
    return v3(sinf(yaw), 0.0f, cosf(yaw));
}

static vec3 left_of(float yaw)
{
    return v3(cosf(yaw), 0.0f, -sinf(yaw));
}

static float yaw_of(vec3 d)
{
    return atan2f(d.x, d.z);
}

static vec3 flat(vec3 v)
{
    return v3(v.x, 0.0f, v.z);
}

static float flat_dist(vec3 a, vec3 b)
{
    float dx = a.x - b.x;
    float dz = a.z - b.z;

    return sqrtf(dx * dx + dz * dz);
}

static float ease(float t)
{
    float s = saturatef(t);

    return s * s * (3.0f - 2.0f * s);
}

static float approach(float v, float target, float rate, float dt)
{
    return v + (target - v) * fminf(1.0f, rate * dt);
}

static vec3 any_perp(vec3 d)
{
    vec3 r = cross(d, v3(0.0f, 1.0f, 0.0f));

    if (length(r) < 0.1f)
    {
        r = cross(d, v3(1.0f, 0.0f, 0.0f));
    }
    return normalize(r);
}

/* Where the level ground ends and the bank begins, at x (as in world.cpp). */
static float shore_line(float x)
{
    return SHORE_Z - SHORE_BEND * x * x;
}

static float ground_at(float x, float z)
{
    float shore = shore_line(x);
    float h = 0.0f;

    if (z < shore)
    {
        h = fmaxf(-SHORE_SLOPE * (shore - z), WATER_Y);
    }
    return h;
}

static vec3 on_ground(vec3 p)
{
    return v3(p.x, ground_at(p.x, p.z), p.z);
}

/*
 * Two-bone IK: the middle joint of a chain from root, l1 then l2 long, that
 * ends at *end, bent towards pole. Near full reach the end is eased in
 * (so the middle joint does not flick as the chain straightens) and it is
 * pulled in if out of reach.
 */
static vec3 two_bone(vec3 root, vec3* end, float l1, float l2, vec3 pole)
{
    vec3 d = *end - root;
    float dist = length(d);
    float reach = (l1 + l2) * 0.999f;
    float soft = 0.92f * reach;
    float least = fabsf(l1 - l2) * 1.001f + 1e-4f;
    vec3 n = (dist > 1e-6f) ? d * (1.0f / dist) : v3(0.0f, -1.0f, 0.0f);
    vec3 side;
    float a;
    float h;

    if (dist > soft)
    {
        dist = soft + (reach - soft) * (1.0f - expf(-(dist - soft) / (reach - soft)));
        *end = root + n * dist;
    }
    else if (dist < least)
    {
        dist = least;
        *end = root + n * dist;
    }
    side = pole - n * dot(pole, n);
    if (length(side) < 1e-5f)
    {
        side = any_perp(n);
    }
    side = normalize(side);
    a = (l1 * l1 - l2 * l2 + dist * dist) / (2.0f * dist);
    h = sqrtf(fmaxf(l1 * l1 - a * a, 0.0f));
    return root + n * a + side * h;
}

/* Distance in x and z from p to the segment a-b. */
static float seg_dist_flat(vec3 a, vec3 b, vec3 p, vec3* closest)
{
    vec3 ab = flat(b - a);
    vec3 ap = flat(p - a);
    float len2 = dot(ab, ab);
    float t = (len2 > 1e-8f) ? saturatef(dot(ap, ab) / len2) : 0.0f;
    vec3 c = a + ab * t;

    if (closest != nullptr)
    {
        *closest = v3(c.x, 0.0f, c.z);
    }
    return flat_dist(c, p);
}

// ------------------------------------------------------------------- build

/* The paw's radius (its pad is a flattened ellipsoid of this size). */
static float paw_r(const dog_look* k)
{
    return 0.11f * k->elbow + 0.006f;
}

/* How far ahead of its middle a dog's nose is with its head up. */
static float nose_reach(const dog_look* k)
{
    return 0.5f * k->length + 0.05f * k->depth + 0.6f * k->neck + 1.1f * k->head + k->snout;
}

/* How far behind its middle the root of its tail is. */
static float rear_reach(const dog_look* k)
{
    return 0.72f * k->length + 0.15f * k->depth;
}

static void make_look(dog_look* k, int breed, rng_state* rng)
{
    const breed_shape* b = &BREEDS[breed];
    float s = rng_range(rng, 0.92f, 1.08f);
    float pick = rng_float(rng);
    int fur = (pick < 0.35f) ? 0 : ((pick < 0.6f) ? 1 : ((pick < 0.75f) ? 2 : ((pick < 0.9f) ? 3 : 4)));

    memset(k, 0, sizeof(*k));
    k->breed = breed;
    k->height = b->height * s;
    k->length = b->length * s * rng_range(rng, 0.95f, 1.05f);
    k->elbow = k->height * b->leg;
    k->depth = k->height - k->elbow;
    k->width = b->width * s;
    k->head = b->head * s;
    k->snout = b->snout * s;
    k->snout_r = b->snout_r * s;
    k->neck = b->neck * s;
    k->ears = b->ears;
    k->ear = b->ear * s;
    k->tail = b->tail;
    k->tail_len = b->tail_len * s;
    k->shoulder_y = k->elbow + 0.3f * k->depth;
    k->hip_y = k->elbow + 0.38f * k->depth;
    k->upper[0] = 0.55f * k->depth + 0.1f * k->elbow;
    k->upper[1] = 0.8f * k->elbow;
    k->pastern = 0.2f * k->elbow;
    k->lower[0] = 0.45f * k->hip_y;
    k->lower[1] = 0.5f * k->hip_y;
    k->hock = 0.34f * k->elbow;
    k->pace = sqrtf(0.15f / k->elbow);
    k->fur = FURS[fur];
    k->fur2 = FURS[fur] * 1.5f + v3(0.01f, 0.008f, 0.006f);
}

/* Where leg i's paw stands at rest with the dog at pos, facing yaw. */
static vec3 leg_home_at(const dog* d, int i, vec3 pos, float yaw)
{
    const dog_look* k = &d->look;
    bool front = i < 2;
    float side = (i == LEG_LF || i == LEG_LH) ? 1.0f : -1.0f;
    float along = front ? 0.5f * k->length - 0.35f * k->depth + d->bow * 0.7f * k->elbow : -0.5f * k->length - 0.1f * k->depth;
    float across = side * k->width * (front ? 0.55f : 0.6f);

    return on_ground(pos + heading(yaw) * along + left_of(yaw) * across);
}

/* A front leg that is up on the other dog's back, out of the gait. */
static bool leg_clasping(const dog* d, int i)
{
    return i < 2 && d->mount > 0.0f;
}

// --------------------------------------------------------------- walking

/* Walk to target by the planned route, at speed; turn to yaw at the end if face. */
static void set_path(dog* d, const vec3* pts, int count, float speed, bool face, float yaw)
{
    int i;

    for (i = 0; i < count && i < DOG_MAX_PATH; i++)
    {
        d->path[i] = pts[i];
    }
    d->path_count = (count < DOG_MAX_PATH) ? count : DOG_MAX_PATH;
    d->path_next = 0;
    d->cruise = speed;
    d->has_final_yaw = face;
    d->final_yaw = yaw;
    d->arrived = false;
    if (d->drive == DRIVE_HOLD)
    {
        d->speed = fmaxf(dot(d->vel, heading(d->yaw)), 0.0f);
    }
    d->drive = (d->path_count > 0) ? DRIVE_PATH : DRIVE_STAND;
}

static void stand(dog* d)
{
    if (d->drive == DRIVE_HOLD)
    {
        d->speed = fmaxf(dot(d->vel, heading(d->yaw)), 0.0f);
    }
    d->drive = DRIVE_STAND;
    d->has_final_yaw = false;
}

static void face(dog* d, float yaw)
{
    stand(d);
    d->has_final_yaw = true;
    d->final_yaw = yaw;
}

static void hold(dog* d, vec3 p, float yaw, float max_speed)
{
    d->drive = DRIVE_HOLD;
    d->hold_pos = p;
    d->hold_yaw = yaw;
    d->hold_speed = max_speed;
}

/* Standing still, done turning. */
static bool settled(const dog* d)
{
    return d->drive == DRIVE_STAND && !d->has_final_yaw && length(d->vel) < 0.05f;
}

static void drive_step(dog* d, float dt)
{
    vec3 fwd = heading(d->yaw);
    float sf = sqrtf(d->look.elbow / 0.15f);
    float turn_max = 3.0f + 1.5f * length(d->vel);
    float want_speed = 0.0f;
    float want_turn = 0.0f;

    if (d->drive == DRIVE_PATH)
    {
        vec3 to = flat(d->path[d->path_next] - d->pos);
        float dist = length(to);
        bool last = d->path_next == d->path_count - 1;
        float pass = last ? 0.025f : fmaxf(0.06f, 0.1f * d->speed);
        // Close by and already past it counts as there (else it can circle the spot for ever).
        bool passed = dist < 2.0f * pass + 0.04f && dot(to, fwd) < 0.0f;
        if (dist < pass || passed)
        {
            d->path_next++;
            if (d->path_next >= d->path_count)
            {
                d->drive = DRIVE_STAND;
                d->arrived = true;
            }
        }
        else
        {
            float err = wrap_angle(yaw_of(to) - d->yaw);
            want_speed = d->cruise * clampf(cosf(err), 0.15f, 1.0f);
            if (last)
            {
                // Brake to stop on the spot.
                want_speed = fminf(want_speed, fminf(sqrtf(2.0f * 2.5f * dist) + 0.02f, 4.0f * dist + 0.03f));
            }
            if (fabsf(err) > 1.4f)
            {
                want_speed = fminf(want_speed, 0.1f);
            }
            want_turn = clampf(err * 6.0f, -turn_max, turn_max);
        }
    }
    if (d->drive == DRIVE_STAND && d->has_final_yaw)
    {
        float err = wrap_angle(d->final_yaw - d->yaw);
        want_turn = clampf(err * 5.0f, -2.4f, 2.4f);
        if (fabsf(err) < 0.03f && fabsf(d->yaw_rate) < 0.25f)
        {
            d->has_final_yaw = false;
        }
    }
    if (d->drive == DRIVE_HOLD)
    {
        // Held to a place and heading, which may move: any direction over the ground.
        vec3 to = flat(d->hold_pos - d->pos);
        float dist = length(to);
        float err = wrap_angle(d->hold_yaw - d->yaw);
        vec3 want = (dist > 1e-5f) ? to * (fminf(dist * 7.0f, d->hold_speed) / dist) : v3(0.0f, 0.0f, 0.0f);
        vec3 dv = want - d->vel;
        float dvl = length(dv);
        float max_dv = 4.0f * dt;
        if (dvl > max_dv)
        {
            dv = dv * (max_dv / dvl);
        }
        d->vel = d->vel + dv;
        want_turn = clampf(err * 7.0f, -turn_max, turn_max);
    }
    else
    {
        // Along its heading, gathering speed and braking at a dog's pace.
        float accel = (want_speed > d->speed) ? 3.0f + 3.0f * sf : 5.0f;
        d->speed += clampf(want_speed - d->speed, -accel * dt, accel * dt);
        d->vel = fwd * d->speed;
    }
    d->yaw_rate += clampf(want_turn - d->yaw_rate, -30.0f * dt, 30.0f * dt);
    d->yaw = wrap_angle(d->yaw + d->yaw_rate * dt);
    d->pos = on_ground(d->pos + d->vel * dt);
}

/* May leg i lift now, without leaving the dog short of support for this gait? */
static bool may_lift(const dog* d, int i, bool settling)
{
    int partner_end = i ^ 1;                  // the other leg at the same end
    int partner_side = (i + 2) % 4;           // the other leg on the same side
    int up = 0;
    bool ok;
    int j;

    for (j = 0; j < 4; j++)
    {
        if (d->legs[j].swing >= 0.0f && !leg_clasping(d, j))
        {
            up++;
        }
    }
    if (settling)
    {
        ok = up == 0;
    }
    else if (d->gait == GAIT_GALLOP)
    {
        ok = up < 3;
    }
    else
    {
        ok = up < 2 && d->legs[partner_end].swing < 0.0f;
        if (d->gait == GAIT_TROT)
        {
            ok = ok && d->legs[partner_side].swing < 0.0f;
        }
    }
    return ok;
}

static void start_swing(dog* d, int i, float swing_time)
{
    dog_leg* g = &d->legs[i];

    g->swing = 0.0f;
    g->swing_time = swing_time;
    g->locked = false;
    g->lift = g->paw;
    g->land = g->paw;
}

/*
 * The gait: which legs step, and where the stepping paws are. A planted paw
 * does not move. A leg lifts when its swing window opens (its place in the
 * cycle wraps round) or, standing, to come back under the dog.
 */
static void legs_step(dog* d, float dt)
{
    const dog_look* k = &d->look;
    float speed = length(d->vel);
    float motion = speed + fabsf(d->yaw_rate) * 0.5f * k->length;
    float sf = sqrtf(k->elbow / 0.15f);
    float limb = k->upper[0] + k->upper[1];
    float tol = 0.012f + 0.04f * k->elbow;
    float off_home = 0.0f;
    float want_freq = 0.0f;
    bool moving = motion > 0.06f;
    bool settling = false;
    int swinging = 0;
    float duty;
    int i;

    for (i = 0; i < 4; i++)
    {
        if (!leg_clasping(d, i))
        {
            if (d->legs[i].swing >= 0.0f)
            {
                swinging++;
            }
            else
            {
                off_home = fmaxf(off_home, flat_dist(d->legs[i].paw, leg_home_at(d, i, d->pos, d->yaw)));
            }
        }
    }
    // The gait for the speed, with some slack either way so it does not flicker.
    if (d->gait == GAIT_WALK && speed > 0.62f * sf)
    {
        d->gait = GAIT_TROT;
    }
    else if (d->gait == GAIT_TROT && speed < 0.5f * sf)
    {
        d->gait = GAIT_WALK;
    }
    else if (d->gait == GAIT_TROT && speed > 1.55f * sf)
    {
        d->gait = GAIT_GALLOP;
    }
    else if (d->gait == GAIT_GALLOP && speed < 1.3f * sf)
    {
        d->gait = GAIT_TROT;
    }
    if (moving)
    {
        if (d->gait == GAIT_WALK)
        {
            want_freq = 1.5f + 1.2f * motion;
        }
        else if (d->gait == GAIT_TROT)
        {
            want_freq = 2.0f + 0.9f * motion;
        }
        else
        {
            want_freq = 2.6f + 0.6f * motion;
        }
        want_freq *= k->pace;
        // Fast enough that the ground a paw covers while it is down is within the leg's reach.
        want_freq = fmaxf(want_freq, GAIT_DUTY[d->gait] * speed / (0.9f * limb));
    }
    else if (swinging > 0 || off_home > tol)
    {
        // Shuffle the paws back under the body, one at a time.
        settling = true;
        d->gait = GAIT_WALK;
        want_freq = 2.4f * k->pace;
    }
    d->freq = approach(d->freq, want_freq, 12.0f, dt);
    if (want_freq <= 0.0f && d->freq < 0.05f)
    {
        d->freq = 0.0f;
    }
    d->phase = fmodf(d->phase + d->freq * dt, 1.0f);
    duty = GAIT_DUTY[d->gait];

    for (i = 0; i < 4; i++)
    {
        dog_leg* g = &d->legs[i];
        float psi = fmodf(d->phase + GAIT_OFFSET[d->gait][i], 1.0f);
        if (leg_clasping(d, i))
        {
            // Out of the gait: where it would stand stays under the shoulder, so the paw comes
            // down there as the dog gets off.
            g->paw = lerp3(g->paw, leg_home_at(d, i, d->pos, d->yaw), fminf(1.0f, 12.0f * dt));
            g->swing = -1.0f;
            g->due = false;
        }
        else
        {
            if (g->swing < 0.0f)
            {
                vec3 home = leg_home_at(d, i, d->pos, d->yaw);
                float off = flat_dist(g->paw, home);
                bool need = off > 0.6f * limb;
                bool want;
                // Its turn comes round as its place in the cycle wraps, and stays while it should be
                // in the air: kept down by the others for a moment, it goes late, not a cycle late.
                if (d->freq > 0.0f && psi < g->last_psi)
                {
                    g->due = true;
                }
                if (psi > 1.0f - duty || d->freq <= 0.0f)
                {
                    g->due = false;
                }
                want = (g->due && ((moving && !settling) || off > tol)) || need;
                if (want && may_lift(d, i, settling && !need))
                {
                    float st = (d->freq > 0.3f) ? (1.0f - duty) / d->freq : 0.22f;
                    start_swing(d, i, clampf(st, 0.07f, 0.4f));
                    g->locked = g->due && moving && !settling;
                    g->lift_gait = d->gait;
                    g->due = false;
                }
            }
            if (g->swing >= 0.0f)
            {
                float s;
                float t_rem;
                float e;
                float lift_h;
                vec3 land;
                vec3 step;
                float step_len;
                float max_step = 1.5f * limb + 1.5f * speed / fmaxf(d->freq, 0.5f);
                if (g->locked && d->gait == g->lift_gait && d->freq > 0.3f && psi < 1.0f - duty)
                {
                    // In step with the gait: down by the end of its window in the cycle, however
                    // the cycle's rate changes (so the next pair is never kept waiting).
                    float left = (1.0f - duty) - psi;
                    float rate = (1.0f - g->swing) * d->freq / fmaxf(left, 0.01f);
                    g->swing += clampf(rate, 2.0f, 12.0f) * dt;
                }
                else
                {
                    g->swing += dt / g->swing_time;
                }
                s = fminf(g->swing, 1.0f);
                // Aim for where home will be halfway through the next stance.
                t_rem = (1.0f - s) * g->swing_time;
                if (moving)
                {
                    t_rem += 0.5f * duty / fmaxf(d->freq, 0.5f);
                }
                land = leg_home_at(d, i, d->pos + d->vel * t_rem, d->yaw + d->yaw_rate * t_rem);
                step = flat(land - g->lift);
                step_len = length(step);
                if (step_len > max_step)
                {
                    land = on_ground(g->lift + step * (max_step / step_len));
                }
                g->land = land;
                e = ease(s);
                lift_h = k->elbow * ((d->gait == GAIT_WALK) ? 0.2f : ((d->gait == GAIT_TROT) ? 0.28f : 0.35f));
                if (settling)
                {
                    lift_h = 0.15f * k->elbow;
                }
                g->paw = lerp3(g->lift, land, e);
                g->paw.y = lerpf(g->lift.y, land.y, e) + lift_h * sinf(PI_F * s);
                if (g->swing >= 1.0f)
                {
                    g->paw = land;
                    g->swing = -1.0f;
                }
            }
        }
        g->last_psi = psi;
    }

    // The body's rise and fall and its rocking, from the gait.
    if (d->freq > 0.0f && moving)
    {
        float ph = TWO_PI_F * d->phase;
        if (d->gait == GAIT_GALLOP)
        {
            d->bob = 0.05f * k->height * sinf(ph);
            d->pitch_bob = 0.12f * sinf(ph + 1.2f);
            d->flex = sinf(ph - 0.4f);
        }
        else
        {
            float a = (d->gait == GAIT_TROT) ? 0.014f : 0.007f;
            d->bob = a * k->height * cosf(2.0f * ph);
            d->pitch_bob = approach(d->pitch_bob, 0.0f, 6.0f, dt);
            d->flex = approach(d->flex, 0.0f, 6.0f, dt);
        }
    }
    else
    {
        d->bob = approach(d->bob, 0.0f, 6.0f, dt);
        d->pitch_bob = approach(d->pitch_bob, 0.0f, 6.0f, dt);
        d->flex = approach(d->flex, 0.0f, 6.0f, dt);
    }
}

// ------------------------------------------------------------------- pose

/* The top of the back over the loin (for the one mounting it). */
static vec3 back_top(const dog* d)
{
    const dog_look* k = &d->look;
    vec3 mid = (d->sk.shoulder + d->sk.hip) * 0.5f;

    return mid + d->sk.up * (k->height - 0.5f * (k->shoulder_y + k->hip_y)) - d->sk.spine * (0.12f * k->length);
}

/* The root of the tail (what the other dog sniffs). */
static vec3 tail_root(const dog* d)
{
    const dog_look* k = &d->look;

    return d->sk.hip - d->sk.spine * (0.24f * k->length + 0.17f * k->depth) + d->sk.up * (0.3f * k->depth);
}

static void pose_body(dog* d, const dog* partner)
{
    const dog_look* k = &d->look;
    dog_skeleton* sk = &d->sk;
    vec3 fwd = heading(d->yaw);
    vec3 up = v3(0.0f, 1.0f, 0.0f);
    float half = 0.5f * k->length;
    float flex = d->flex * 0.06f * k->length;
    float bow_front = d->bow * (k->shoulder_y - 0.5f * k->elbow);
    vec3 s_ground = on_ground(d->pos + fwd * half);
    vec3 h_ground = on_ground(d->pos - fwd * half);
    vec3 s = s_ground + fwd * (flex + d->jostle) +
             up * (k->shoulder_y - d->drop_front - bow_front + d->bob + d->pitch_bob * half);
    vec3 h = h_ground - fwd * (flex - d->jostle) +
             up * (k->hip_y - d->drop_hind + 0.06f * d->bow * k->hip_y + d->bob - d->pitch_bob * half);

    if (d->mount > 0.0f && partner != nullptr)
    {
        // Up on its hind legs, the chest on the other's back, the hips pumping.
        float m = ease(d->mount);
        float rise = back_top(partner).y + 0.3f * k->depth - h.y;
        float sb = clampf(rise / k->length, 0.0f, 0.96f);
        float cb = sqrtf(1.0f - sb * sb);
        float w = TWO_PI_F * d->hump_phase;
        vec3 hm = h + fwd * (d->hump_amp * sinf(w)) + up * (0.3f * d->hump_amp * sinf(w + 1.2f));
        vec3 sm = h + fwd * (k->length * cb) + up * (k->length * sb);
        s = lerp3(s, sm, m);
        h = lerp3(h, hm, m);
    }
    sk->fwd = fwd;
    sk->left = left_of(d->yaw);
    sk->shoulder = s;
    sk->hip = h;
    sk->spine = normalize(s - h);
    sk->up = normalize(up - sk->spine * dot(up, sk->spine));
}

/* Where the paws of a mounting dog hold on: round the other's flanks. */
static vec3 clasp_point(const dog* d, const dog* partner, int i)
{
    const dog_look* p = &partner->look;
    float side = (i == LEG_LF) ? 1.0f : -1.0f;
    vec3 mid = (partner->sk.shoulder + partner->sk.hip) * 0.5f - partner->sk.spine * (0.18f * p->length);
    vec3 c = mid + partner->sk.left * (side * (p->width * 0.95f + 0.5f * paw_r(&d->look))) +
             partner->sk.up * (0.25f * p->depth);

    return c;
}

static void pose_legs(dog* d, const dog* partner)
{
    const dog_look* k = &d->look;
    const dog_skeleton* sk = &d->sk;
    float pr = paw_r(k);
    int i;

    for (i = 0; i < 4; i++)
    {
        dog_leg* g = &d->legs[i];
        bool front = i < 2;
        float side = (i == LEG_LF || i == LEG_LH) ? 1.0f : -1.0f;
        float s = (g->swing >= 0.0f) ? sinf(PI_F * fminf(g->swing, 1.0f)) : 0.0f;
        vec3 top = (front ? sk->shoulder : sk->hip) + sk->left * (side * k->width * (front ? 0.6f : 0.55f));
        vec3 paw = g->paw + v3(0.0f, 0.6f * pr, 0.0f);
        vec3 fwd = sk->fwd;
        vec3 up = v3(0.0f, 1.0f, 0.0f);
        vec3 low;
        vec3 pole;
        vec3 foot;
        float beta;

        if (front)
        {
            // The pastern slopes back up from the paw; in a step the wrist folds and the paw trails.
            beta = -0.26f + 1.15f * s;
            pole = fwd * -1.0f;
            if (leg_clasping(d, i) && partner != nullptr)
            {
                float m = smoothstepf(0.15f, 0.8f, d->mount);
                paw = lerp3(paw, clasp_point(d, partner, i), m);
                beta = lerpf(beta, 1.2f, m);
                pole = normalize(lerp3(pole, sk->left * side * 0.6f - up * 0.8f, m));
            }
            foot = (up * cosf(beta) + fwd * sinf(beta)) * k->pastern;
            low = paw + foot;
            g->mid = two_bone(top, &low, k->upper[0], k->upper[1], pole);
        }
        else
        {
            // The hock stands behind the paw; in a step it bends and the paw swings under.
            beta = -0.42f + 0.5f * s;
            pole = fwd;
            foot = (up * cosf(beta) + fwd * sinf(beta)) * k->hock;
            low = paw + foot;
            g->mid = two_bone(top, &low, k->lower[0], k->lower[1], pole);
        }
        g->top = top;
        g->low = low;
        // Out of reach, the wrist or hock was pulled in: the paw comes with it, off the ground.
        g->pad = low - foot;
    }
}

/* The head's reach from its pivot to the tip of the nose, in its own frame (forward, up). */
static void head_reach(const dog_look* k, float* f, float* u)
{
    *f = 0.35f * k->head + 0.75f * k->head + k->snout + 0.75f * k->snout_r;
    *u = 0.3f * k->head - 0.3f * k->head - 0.15f * k->snout;
}

static void pose_head(dog* d)
{
    const dog_look* k = &d->look;
    dog_skeleton* sk = &d->sk;
    vec3 x = sk->spine;
    vec3 y = sk->up;
    vec3 z = normalize(cross(y, x));
    vec3 n = sk->shoulder + x * (0.05f * k->depth) + y * (0.4f * k->depth - d->bow * 0.1f * k->depth);
    float rf;
    float ru;
    float neck_yaw = 0.4f * d->head_yaw;
    vec3 neck_dir;
    vec3 look_pivot;
    vec3 look_fwd;
    vec3 pivot;
    vec3 hf;
    vec3 hl;

    head_reach(k, &rf, &ru);
    // Head up: the neck rises at neck_pitch from the back, the head turned and tipped.
    neck_dir = rotate_axis(x * cosf(d->neck_pitch) + y * sinf(d->neck_pitch), y, neck_yaw);
    look_pivot = n + neck_dir * k->neck;
    look_fwd = x * (cosf(d->head_pitch) * cosf(d->head_yaw)) + z * (cosf(d->head_pitch) * sinf(d->head_yaw)) +
               y * sinf(d->head_pitch);
    // Nose down to a scent: the neck and head reach for it as two bones, arched up.
    if (d->sniff > 0.001f)
    {
        vec3 target = d->sniff_now + v3(0.0f, d->twitch, 0.0f);
        float l2 = sqrtf(rf * rf + ru * ru);
        float delta = atan2f(ru, rf);
        float ahead = dot(target - n, x);
        float least_ahead = 0.4f * k->neck + 0.04f;
        vec3 sniff_pivot;
        // A scent beside or behind the neck is reached for ahead of it (the body turns to it).
        if (ahead < least_ahead)
        {
            target = target + x * (least_ahead - ahead);
        }
        // Bent in the body's own upright plane, square to the reach: the neck arches over a
        // scent on the ground and reaches up to one higher than itself, without flipping between.
        sniff_pivot = two_bone(n, &target, k->neck, l2, cross(normalize(target - n), z) + y * 0.2f);
        vec3 v = normalize(target - sniff_pivot);
        vec3 axis = cross(v3(0.0f, 1.0f, 0.0f), v);
        vec3 sniff_fwd = (length(axis) > 1e-4f) ? rotate_axis(v, normalize(axis), delta) : v;
        float sn = ease(d->sniff);
        pivot = lerp3(look_pivot, sniff_pivot, sn);
        hf = normalize(lerp3(look_fwd, sniff_fwd, sn));
    }
    else
    {
        pivot = look_pivot;
        hf = normalize(look_fwd);
    }
    hl = cross(v3(0.0f, 1.0f, 0.0f), hf);
    if (length(hl) < 0.05f)
    {
        hl = z;
    }
    hl = normalize(hl);
    sk->neck_base = n;
    sk->head = pivot;
    sk->head_fwd = hf;
    sk->head_left = hl;
    sk->head_up = cross(hf, hl);
    sk->nose = pivot + hf * rf + sk->head_up * ru;
    d->nose_now = sk->nose;
}

/* The tail, base to tip: carried by breed, raised or tucked by mood, wagging in a wave down its length. */
static void pose_tail(dog* d)
{
    static const float ANGLES[4][3] =
    {
        { 0.9f, 1.25f, 1.6f },
        { 1.3f, 2.2f, 2.9f },
        { 0.4f, 0.4f, 0.4f },
        { -0.15f, -0.35f, -0.3f },
    };
    static const float SHARE[4][3] =
    {
        { 0.4f, 0.33f, 0.27f },
        { 0.35f, 0.35f, 0.3f },
        { 0.4f, 0.3f, 0.3f },
        { 0.4f, 0.33f, 0.27f },
    };
    const dog_look* k = &d->look;
    dog_skeleton* sk = &d->sk;
    vec3 p = tail_root(d);
    int i;

    sk->tail[0] = p;
    for (i = 0; i < 3; i++)
    {
        float a = ANGLES[k->tail][i] + 0.45f * d->tail_raise;
        float wag = d->tail_wag * sinf(d->tail_phase - 0.8f * (float)i);
        vec3 dir = sk->spine * -cosf(a) + sk->up * sinf(a);
        dir = rotate_axis(dir, sk->up, wag);
        p = p + dir * (k->tail_len * SHARE[k->tail][i]);
        sk->tail[i + 1] = p;
    }
}

/* Floppy ears swing as the head moves; the tail wags. */
static void step_extras(dog* d, float dt)
{
    vec3 v = (d->sk.head - d->last_head) * (1.0f / dt);
    vec3 a = (v - d->last_head_vel) * (1.0f / dt);
    float push = -dot(a, d->sk.head_fwd) * 0.5f + a.y * 0.3f;
    int i;

    if (length(d->last_head) > 0.0f)
    {
        for (i = 0; i < 2; i++)
        {
            float acc = -60.0f * d->ear_swing[i] - 6.0f * d->ear_vel[i] + clampf(push, -60.0f, 60.0f) * (i == 0 ? 1.0f : 0.85f);
            d->ear_vel[i] += acc * dt;
            d->ear_swing[i] = clampf(d->ear_swing[i] + d->ear_vel[i] * dt, -1.1f, 1.1f);
        }
    }
    d->last_head_vel = (length(d->last_head) > 0.0f) ? v : v3(0.0f, 0.0f, 0.0f);
    d->last_head = d->sk.head;
    d->tail_phase = fmodf(d->tail_phase + TWO_PI_F * d->tail_rate * dt, TWO_PI_F * 64.0f);
}

/* Smooth the head towards what the dog attends to: the scent, or what it looks at. */
static void steer_head(dog* d, float dt, float t)
{
    vec3 fwd = heading(d->yaw);
    vec3 left = left_of(d->yaw);
    float want_yaw = 0.0f;
    float want_pitch = -0.15f + 0.05f * sinf(t * 0.7f + (float)d->look.breed);
    float want_neck = 0.85f;
    float running = saturatef((length(d->vel) - 0.8f) / 1.5f);

    d->sniff = approach(d->sniff, d->sniff_want, 3.5f, dt);
    // The nose follows the scent it is after; with the head up it can jump to the next.
    if (d->sniff < 0.02f)
    {
        d->sniff_now = d->sniff_at;
    }
    else
    {
        d->sniff_now = lerp3(d->sniff_now, d->sniff_at, fminf(1.0f, 6.0f * dt));
    }
    if (d->looking)
    {
        vec3 v = d->look_at - d->sk.neck_base;
        float h = sqrtf(dot(v, fwd) * dot(v, fwd) + dot(v, left) * dot(v, left));
        want_yaw = clampf(atan2f(dot(v, left), dot(v, fwd)), -1.75f, 1.75f);
        want_pitch = clampf(atan2f(v.y - 0.05f, h), -0.9f, 0.8f);
    }
    // Running, the head reaches forward.
    want_neck = lerpf(want_neck, 0.45f, running);
    want_pitch = lerpf(want_pitch, -0.1f, running);
    d->head_yaw = approach(d->head_yaw, want_yaw, 7.0f, dt);
    d->head_pitch = approach(d->head_pitch, want_pitch, 7.0f, dt);
    d->neck_pitch = approach(d->neck_pitch, want_neck, 5.0f, dt);
    // Nose to the ground it works in quick little bursts.
    d->twitch = d->sniff * 0.006f * sinf(27.0f * t) * fmaxf(sinf(2.3f * t + 1.7f * (float)d->look.breed), 0.0f);
}

static void pose_dog(dog* d, const dog* partner)
{
    pose_body(d, partner);
    pose_legs(d, partner);
    pose_head(d);
    pose_tail(d);
}

// ----------------------------------------------------------------- routes

/* On the level and in the close view's floor: where the dogs stop to do anything. */
static bool in_bounds(vec3 p)
{
    return p.z >= shore_line(p.x) + 0.1f && p.z <= 0.5f;
}

/* On the level at all: a route may pass in front of the fire, low in the view. */
static bool on_level(vec3 p)
{
    return p.z >= shore_line(p.x) + 0.1f && p.z <= 1.4f;
}

/* How far p is from the nearest obstacle's edge (negative inside one). */
static float clearance(const dog_scene* s, vec3 p, const dog_obstacle* extra)
{
    float best = 1e9f;
    int i;

    for (i = 0; i < s->obstacle_count; i++)
    {
        const dog_obstacle* o = &s->obstacles[i];
        best = fminf(best, seg_dist_flat(o->a, o->b, p, nullptr) - o->r);
    }
    if (extra != nullptr)
    {
        best = fminf(best, seg_dist_flat(extra->a, extra->b, p, nullptr) - extra->r);
    }
    return best;
}

/* The room round p: to the nearest obstacle, or the top of the bank behind. */
static float room_at(const dog_scene* s, vec3 p, const dog_obstacle* extra)
{
    return fminf(clearance(s, p, extra), p.z - (shore_line(p.x) + 0.1f));
}

/*
 * Does the walk from p to q pass within pad of o? If p (or q, when p_free or
 * q_free) is already that close, the walk may go no closer than it is: a dog
 * may leave or reach a spot near something, not cut through it.
 */
static bool walk_blocked(const dog_obstacle* o, vec3 p, vec3 q, float pad, bool p_free, bool q_free)
{
    vec3 fp = flat(p);
    vec3 fq = flat(q);
    vec3 oa = flat(o->a);
    vec3 ob = flat(o->b);
    float limit = o->r + pad;
    float dist;
    float sa;
    float tb;

    if (p_free)
    {
        limit = fminf(limit, seg_dist_flat(o->a, o->b, p, nullptr) - 0.005f);
    }
    if (q_free)
    {
        limit = fminf(limit, seg_dist_flat(o->a, o->b, q, nullptr) - 0.005f);
    }
    if (length(ob - oa) < 1e-4f)
    {
        // Round (closest_segments wants a segment with some length).
        dist = seg_dist_flat(p, q, o->a, nullptr);
    }
    else
    {
        closest_segments(fp, fq, oa, ob, &sa, &tb);
        dist = length((fp + (fq - fp) * sa) - (oa + (ob - oa) * tb));
    }
    return dist < limit;
}

static bool walk_clear(const dog_scene* s, const dog_obstacle* extra, vec3 p, vec3 q, float pad, bool p_free, bool q_free)
{
    int count = s->obstacle_count + ((extra != nullptr) ? 1 : 0);
    bool clear = true;
    int i;

    for (i = 0; i < count && clear; i++)
    {
        const dog_obstacle* o = (i < s->obstacle_count) ? &s->obstacles[i] : extra;
        clear = !walk_blocked(o, p, q, pad, p_free, q_free);
    }
    return clear;
}

#define ROUTE_RING 8
#define ROUTE_MAX_NODES (2 + (DOG_MAX_OBSTACLES + 1) * 2 * ROUTE_RING)

/*
 * A route from a to b that goes round what is in the way: up to max points,
 * ending at b. The way round is the shortest through points set in a ring
 * just outside each obstacle (A*, testing a leg only when it would help).
 */
static int plan_route(const dog_scene* s, const dog_obstacle* extra, vec3 a, vec3 b, float pad, vec3* out, int max)
{
    vec3 nodes[ROUTE_MAX_NODES];
    float cost[ROUTE_MAX_NODES];
    int from[ROUTE_MAX_NODES];
    bool done[ROUTE_MAX_NODES];
    int count = s->obstacle_count + ((extra != nullptr) ? 1 : 0);
    int n = 2;
    int result = 1;
    int i;

    out[0] = b;
    if (!walk_clear(s, extra, a, b, pad, true, true))
    {
        bool searching = true;
        nodes[0] = a;
        nodes[1] = b;
        for (i = 0; i < count; i++)
        {
            const dog_obstacle* o = (i < s->obstacle_count) ? &s->obstacles[i] : extra;
            // Far enough out that the straight legs between neighbours clear it too.
            float ring = (o->r + pad) / 0.92f + 0.02f;
            int ends = (flat_dist(o->a, o->b) > 0.01f) ? 2 : 1;
            int e;
            int k;
            for (e = 0; e < ends; e++)
            {
                vec3 c = (e == 0) ? o->a : o->b;
                for (k = 0; k < ROUTE_RING; k++)
                {
                    float ang = ((float)k + 0.5f) * (TWO_PI_F / (float)ROUTE_RING);
                    vec3 v = on_ground(c + v3(cosf(ang), 0.0f, sinf(ang)) * ring);
                    if (n < ROUTE_MAX_NODES && on_level(v) && clearance(s, v, extra) > pad + 0.005f)
                    {
                        nodes[n] = v;
                        n++;
                    }
                }
            }
        }
        for (i = 0; i < n; i++)
        {
            cost[i] = 1e9f;
            from[i] = -1;
            done[i] = false;
        }
        cost[0] = 0.0f;
        while (searching)
        {
            int best = -1;
            float best_f = 1e9f;
            for (i = 0; i < n; i++)
            {
                float f = cost[i] + flat_dist(nodes[i], b);
                if (!done[i] && cost[i] < 1e8f && f < best_f)
                {
                    best_f = f;
                    best = i;
                }
            }
            if (best < 0 || best == 1)
            {
                searching = false;
            }
            else
            {
                done[best] = true;
                for (i = 1; i < n; i++)
                {
                    float c = cost[best] + flat_dist(nodes[best], nodes[i]);
                    if (!done[i] && c < cost[i] && walk_clear(s, extra, nodes[best], nodes[i], pad, best == 0, i == 1))
                    {
                        cost[i] = c;
                        from[i] = best;
                    }
                }
            }
        }
        if (from[1] >= 0)
        {
            // Back from b to a, then out in order. Too long a route loses its last turns, never b.
            int chain[ROUTE_MAX_NODES];
            int len = 0;
            int k = 1;
            while (k > 0 && len < n)
            {
                chain[len] = k;
                len++;
                k = from[k];
            }
            result = (len < max) ? len : max;
            for (i = 0; i < result; i++)
            {
                out[i] = nodes[chain[len - 1 - i]];
            }
            out[result - 1] = b;
        }
    }
    return result;
}

/* The width of the close view at z, from the middle: off-screen begins beyond it. */
static float close_edge(const dog_scene* s, float z)
{
    return s->view_slope / CLOSE_ZOOM * (CAM_Z - z);
}

static float wide_edge(const dog_scene* s, float z)
{
    return s->view_slope * (CAM_Z - z);
}

static void go_to(dog_scene* s, dog* d, const dog_obstacle* extra, vec3 target, float speed, bool turn, float yaw)
{
    vec3 pts[DOG_MAX_PATH];
    int n = plan_route(s, extra, d->pos, on_ground(target), d->look.width + OBSTACLE_KEEP, pts, DOG_MAX_PATH);

    set_path(d, pts, n, speed, turn, yaw);
}

/* How far p is from the nearest prop's edge: everything but the fire's ring. */
static float prop_clearance(const dog_scene* s, vec3 p)
{
    float best = 1e9f;
    int i;

    for (i = 1; i < s->obstacle_count; i++)
    {
        const dog_obstacle* o = &s->obstacles[i];
        best = fminf(best, seg_dist_flat(o->a, o->b, p, nullptr) - o->r);
    }
    return best;
}

/*
 * A spot near want, in view and on the level: room clear of the props,
 * ring_room clear of the fire's ring and shore_room back from the top of
 * the bank; want itself if none is found.
 */
static vec3 clear_spot(const dog_scene* s, vec3 want, float room, float ring_room, float shore_room)
{
    const dog_obstacle* ring = &s->obstacles[0];

    vec3 found = want;
    bool ok = false;
    int r;
    int a;

    // Out in widening rings: from the middle of the fire it is 1.7 m to anywhere with room.
    for (r = 0; r < 30 && !ok; r++)
    {
        for (a = 0; a < 16 && !ok; a++)
        {
            float ang = (float)a * (TWO_PI_F / 16.0f) + 0.3f * (float)r;
            vec3 p = on_ground(want + v3(cosf(ang), 0.0f, sinf(ang)) * (0.12f * (float)r));
            if (in_bounds(p) && fabsf(p.x) < close_edge(s, p.z) - 0.45f && prop_clearance(s, p) > room &&
                seg_dist_flat(ring->a, ring->b, p, nullptr) - ring->r > ring_room &&
                p.z - (shore_line(p.x) + 0.1f) > shore_room)
            {
                found = p;
                ok = true;
            }
        }
    }
    return found;
}

/*
 * A place on the dog's own side to sniff at: round the fire's ring (where
 * the scraps fall), by a prop, or on the open ground.
 */
static void choose_spot(dog_scene* s, int i, float side, rng_state* rng)
{
    dog* d = &s->dogs[i];
    int n = s->spot_count[i];
    vec3 spot = v3(0.0f, 0.0f, 0.0f);
    vec3 nose = v3(0.0f, 0.0f, 0.0f);
    float pick = rng_float(rng);
    bool ok = false;
    int t;

    // By something that smells interesting: the ring, or a prop's edge, nose to it.
    if (pick < 0.7f && (pick < 0.35f || s->obstacle_count > 1))
    {
        for (t = 0; t < 10 && !ok; t++)
        {
            int which = (pick < 0.35f) ? 0 : 1 + rng_int(rng, s->obstacle_count - 1);
            const dog_obstacle* o = &s->obstacles[which];
            vec3 c = flat((o->a + o->b) * 0.5f);
            float ang = rng_range(rng, 0.0f, TWO_PI_F);
            vec3 dir = v3(cosf(ang), 0.0f, sinf(ang));
            // The ring from the dog's own side of it; a prop on that side.
            bool mine = (which == 0) ? dir.x * side > 0.35f : c.x * side > 0.8f;
            vec3 edge;
            vec3 at;
            seg_dist_flat(o->a, o->b, c + dir * 3.0f, &edge);
            at = edge + dir * (o->r + nose_reach(&d->look) + 0.02f);
            if (mine && in_bounds(on_ground(at)) && fabsf(at.x) < close_edge(s, at.z) - 0.4f &&
                clearance(s, at, nullptr) > d->look.width + 0.05f)
            {
                spot = on_ground(at);
                nose = on_ground(edge + dir * (o->r - 0.01f)) + v3(0.0f, 0.03f, 0.0f);
                ok = true;
            }
        }
    }
    for (t = 0; t < 40 && !ok; t++)
    {
        float z = rng_range(rng, -1.35f, 0.1f);
        float x = side * rng_range(rng, 1.4f, fmaxf(close_edge(s, z) - 0.6f, 1.6f));
        vec3 p = on_ground(v3(x, 0.0f, z));
        if (in_bounds(p) && clearance(s, p, nullptr) > nose_reach(&d->look) + 0.05f)
        {
            spot = p;
            nose = v3(0.0f, -1.0f, 0.0f);   // on the ground ahead, wherever it stops facing
            ok = true;
        }
    }
    if (ok && n < 4)
    {
        s->spots[i][n] = spot;
        s->spot_nose[i][n] = nose;
        s->spot_count[i] = n + 1;
    }
}

/* Off the shore on that side, past the edge of even the wide view. */
static vec3 exit_point(const dog_scene* s, float side, float z)
{
    float zz = clampf(z, shore_line(6.0f) + 0.25f, 0.2f);

    return on_ground(v3(side * (wide_edge(s, zz) + 1.0f), 0.0f, zz));
}

// ------------------------------------------------------------------ scene

static void begin_stage(dog_scene* s, int stage)
{
    int i;

    s->stage = stage;
    s->stage_time = 0.0f;
    // A walk finished in an earlier stage does not count in this one.
    for (i = 0; i < DOG_COUNT; i++)
    {
        s->dogs[i].arrived = false;
    }
}

static void place_dog(dog* d)
{
    int i;

    for (i = 0; i < 4; i++)
    {
        d->legs[i].paw = leg_home_at(d, i, d->pos, d->yaw);
        d->legs[i].swing = -1.0f;
        d->legs[i].last_psi = 0.0f;
    }
    d->neck_pitch = 0.85f;
    d->head_pitch = -0.15f;
    pose_dog(d, nullptr);
    d->last_head = v3(0.0f, 0.0f, 0.0f);
}

void dog_scene_start(dog_scene* s, int breed_a, int breed_b, bool cheeky, float view_slope, rng_state* rng)
{
    dog_obstacle keep[DOG_MAX_OBSTACLES];
    int keep_count = s->obstacle_count;
    float side0 = (rng_float(rng) < 0.5f) ? -1.0f : 1.0f;
    float side1 = (rng_float(rng) < 0.7f) ? -side0 : side0;
    int breeds[DOG_COUNT];
    int i;
    int j;

    memcpy(keep, s->obstacles, sizeof(keep));
    memset(s, 0, sizeof(*s));
    memcpy(s->obstacles, keep, sizeof(keep));
    s->obstacle_count = keep_count;
    if (s->obstacle_count == 0)
    {
        dog_scene_obstacles(s, nullptr, 0);
    }
    s->active = true;
    s->cheeky = cheeky;
    s->view_slope = view_slope;
    s->stage = DS_WANDER;
    breeds[0] = (breed_a >= 0 && breed_a < BREED_COUNT) ? breed_a : rng_int(rng, BREED_COUNT);
    breeds[1] = (breed_b >= 0 && breed_b < BREED_COUNT) ? breed_b : rng_int(rng, BREED_COUNT - 1);
    if (breed_b < 0 && breeds[1] >= breeds[0])
    {
        breeds[1]++;
    }
    for (i = 0; i < DOG_COUNT; i++)
    {
        dog* d = &s->dogs[i];
        float side = (i == 0) ? side0 : side1;
        float z = rng_range(rng, -1.25f, -0.45f);
        make_look(&d->look, breeds[i], rng);
        d->pos = on_ground(v3(side * (wide_edge(s, z) + 0.6f), 0.0f, z));
        d->yaw = (side > 0.0f) ? -0.5f * PI_F : 0.5f * PI_F;
        d->drive = DRIVE_STAND;
        d->start_delay = (i == 0) ? 0.0f : rng_range(rng, 2.0f, 8.0f);
        d->ear_perk = 1.0f;
        d->tail_raise = 0.4f;
        d->tail_wag = 0.2f;
        d->tail_rate = 2.5f;
        d->partner = 1 - i;
        place_dog(d);
        for (j = 0; j < 3; j++)
        {
            choose_spot(s, i, side, rng);
        }
        s->exit_side[i] = (side > 0.0f) ? 1 : -1;
    }
}

void dog_scene_obstacles(dog_scene* s, const dog_obstacle* obs, int count)
{
    int i;

    // The fire's ring first, always.
    s->obstacles[0].a = v3(PIT_X, 0.0f, PIT_Z);
    s->obstacles[0].b = v3(PIT_X, 0.0f, PIT_Z);
    s->obstacles[0].r = RING_R_OUT + RING_KEEP;
    s->obstacle_count = 1;
    for (i = 0; i < count && s->obstacle_count < DOG_MAX_OBSTACLES; i++)
    {
        s->obstacles[s->obstacle_count] = obs[i];
        s->obstacle_count++;
    }
}

/* Head for the next sniffing spot, at a walk with the nose low (or trotting in from off-screen, head up). */
static void next_spot(dog_scene* s, int i, rng_state* rng)
{
    dog* d = &s->dogs[i];
    float sf = sqrtf(d->look.elbow / 0.15f);
    bool off_screen = fabsf(d->pos.x) > close_edge(s, d->pos.z) - 0.2f;
    vec3 target;
    float yaw;
    bool turn = false;

    if (s->spot_next[i] >= s->spot_count[i])
    {
        choose_spot(s, i, (d->pos.x > 0.0f) ? 1.0f : -1.0f, rng);
    }
    if (s->spot_next[i] < s->spot_count[i])
    {
        int k = s->spot_next[i];
        target = s->spots[i][k];
        yaw = 0.0f;
        if (s->spot_nose[i][k].y > -0.5f)
        {
            yaw = yaw_of(flat(s->spot_nose[i][k] - target));
            turn = true;
        }
        go_to(s, d, nullptr, target, off_screen ? 0.95f * sf : 0.42f * sf, turn, yaw);
        d->sniff_want = off_screen ? 0.0f : 0.55f;
        s->spot_next[i] = k + 1;
    }
}

/* Walking with its nose down: a hand's breadth ahead along the ground, once it is in view. */
static void sniff_ahead(const dog_scene* s, dog* d)
{
    bool in_view = fabsf(d->pos.x) < close_edge(s, d->pos.z) - 0.25f;

    d->sniff_want = in_view ? 0.55f : 0.0f;
    d->sniff_at = on_ground(d->pos + heading(d->yaw) * (0.5f * d->look.length + 0.1f * d->look.neck + 0.1f)) +
                  v3(0.0f, 0.02f, 0.0f);
}

static void wander(dog_scene* s, float dt, rng_state* rng)
{
    bool both_in = true;
    int i;

    for (i = 0; i < DOG_COUNT; i++)
    {
        dog* d = &s->dogs[i];
        if (!d->active)
        {
            d->start_delay -= dt;
            if (d->start_delay <= 0.0f)
            {
                d->active = true;
                next_spot(s, i, rng);
            }
            both_in = false;
        }
        else
        {
            bool in_view = fabsf(d->pos.x) < close_edge(s, d->pos.z) - 0.25f;
            both_in = both_in && in_view;
            d->looking = false;
            if (d->drive == DRIVE_PATH)
            {
                sniff_ahead(s, d);
            }
            else if (settled(d))
            {
                int k = s->spot_next[i] - 1;
                if (s->spot_timer[i] <= 0.0f)
                {
                    s->spot_timer[i] = rng_range(rng, 1.6f, 3.4f);
                    d->sniff_want = 1.0f;
                    if (k >= 0 && s->spot_nose[i][k].y > -0.5f)
                    {
                        d->sniff_at = s->spot_nose[i][k];
                    }
                    else
                    {
                        d->sniff_at = on_ground(d->pos + heading(d->yaw) * (0.5f * d->look.length + 0.35f * d->look.neck + 0.05f));
                    }
                }
                else
                {
                    s->spot_timer[i] -= dt;
                    if (s->spot_timer[i] <= 0.0f)
                    {
                        s->spots_done[i]++;
                        s->spot_timer[i] = 0.0f;
                        next_spot(s, i, rng);
                    }
                }
            }
        }
    }
    if (both_in && ((s->stage_time > 7.0f && s->spots_done[0] >= 1 && s->spots_done[1] >= 1) || s->stage_time > 30.0f))
    {
        s->noticer = rng_int(rng, DOG_COUNT);
        begin_stage(s, DS_NOTICE);
    }
}

/*
 * The two stand nose to nose at the meeting place: beside the fire, a
 * little behind it, on their side of it, so that its light falls on the
 * side they show and the lake is behind them; room enough round it to
 * circle and line up. At night anywhere much further out is too dark to see.
 */
static void plan_meeting(dog_scene* s)
{
    dog* a = &s->dogs[s->noticer];
    dog* b = &s->dogs[1 - s->noticer];
    float side = (a->pos.x + 0.6f * (b->pos.x - a->pos.x) > PIT_X) ? 1.0f : -1.0f;
    vec3 m = clear_spot(s, v3(PIT_X + side * 1.6f, 0.0f, PIT_Z - 0.25f), 0.5f, 0.45f, 0.45f);
    vec3 dir = flat(b->pos - a->pos);

    dir = (length(dir) > 1e-3f) ? normalize(dir) : heading(a->yaw);
    s->meet = m;
    go_to(s, a, nullptr, m - dir * (nose_reach(&a->look) + 0.012f), 0.45f * sqrtf(a->look.elbow / 0.15f), true, yaw_of(dir));
    go_to(s, b, nullptr, m + dir * (nose_reach(&b->look) + 0.012f), 1.1f * sqrtf(b->look.elbow / 0.15f), true,
          yaw_of(dir * -1.0f));
}

/* Where each dog stands in the circle at angle theta (dog 0's heading). */
static void circle_place(const dog_scene* s, float theta, vec3* p0, vec3* p1)
{
    const dog_look* k0 = &s->dogs[0].look;
    const dog_look* k1 = &s->dogs[1].look;
    float sep = k0->width + k1->width + 0.05f;
    float o = 0.5f * ((rear_reach(k0) + rear_reach(k1)) - (nose_reach(k0) + nose_reach(k1)));
    vec3 u = heading(theta);
    vec3 l = left_of(theta);

    *p0 = on_ground(s->meet + l * (s->circle_dir * 0.5f * sep) + u * (0.5f * o));
    *p1 = on_ground(s->meet - l * (s->circle_dir * 0.5f * sep) - u * (0.5f * o));
}

/* A dog's body as something to walk round: nose to tail, keep beyond its flank. */
static dog_obstacle body_of(const dog* d, float keep)
{
    vec3 fwd = heading(d->yaw);
    dog_obstacle body;

    body.a = d->pos + fwd * nose_reach(&d->look);
    body.b = d->pos - fwd * rear_reach(&d->look);
    body.r = d->look.width + keep;
    return body;
}

/* The way round and behind the other one, which stands still for it. */
static void line_up(dog_scene* s)
{
    dog* m = &s->dogs[s->mounter];
    dog* p = &s->dogs[1 - s->mounter];
    vec3 fwd = heading(p->yaw);
    dog_obstacle body = body_of(p, 0.08f);
    vec3 behind = p->pos - fwd * (rear_reach(&p->look) + nose_reach(&m->look) - 0.04f);

    go_to(s, m, &body, behind, 0.45f * sqrtf(m->look.elbow / 0.15f), true, p->yaw);
}

/* Where the mounting dog's middle goes, so its hips are just behind the other's rump. */
static vec3 mount_place(const dog_scene* s)
{
    const dog* m = &s->dogs[s->mounter];
    const dog* p = &s->dogs[1 - s->mounter];
    vec3 fwd = heading(p->yaw);

    return on_ground(p->pos - fwd * (rear_reach(&p->look) + 0.25f * m->look.depth - 0.5f * m->look.length));
}

/*
 * The freest way for the one being mounted to face: room behind it, and a
 * short way there for the other (not round the far side of the fire).
 */
static float roomy_heading(const dog_scene* s, const dog* d, const dog* m)
{
    float best_yaw = d->yaw;
    float best = -1e9f;
    int a;
    int k;

    for (a = 0; a < 12; a++)
    {
        float yaw = d->yaw + (float)a * (TWO_PI_F / 12.0f);
        vec3 back = heading(yaw) * -1.0f;
        vec3 behind = on_ground(d->pos + back * (rear_reach(&d->look) + nose_reach(&m->look) - 0.04f));
        dog_obstacle body;
        vec3 pts[DOG_MAX_PATH];
        vec3 at = m->pos;
        float way = 0.0f;
        float room = 1e9f;
        float score;
        int n;
        body.a = d->pos - back * nose_reach(&d->look);
        body.b = d->pos + back * rear_reach(&d->look);
        body.r = d->look.width + 0.08f;
        n = plan_route(s, &body, m->pos, behind, m->look.width + OBSTACLE_KEEP, pts, DOG_MAX_PATH);
        for (k = 0; k < n; k++)
        {
            way += flat_dist(at, pts[k]);
            at = pts[k];
        }
        // Along where the other will stand behind it, nose to its tail.
        for (k = 0; k <= 4; k++)
        {
            float along = rear_reach(&d->look) + (nose_reach(&m->look) + rear_reach(&m->look)) * (float)k / 4.0f;
            vec3 p = d->pos + back * along;
            room = fminf(room, room_at(s, p, nullptr) - m->look.width);
            if (!in_bounds(p))
            {
                room -= 1.0f;
            }
        }
        // Facing out of view is no use: keep the show sideways on, and turn no more than it needs to.
        score = fminf(room, 0.3f) - 0.4f * fabsf(heading(yaw).z) - 0.08f * fabsf(wrap_angle(yaw - d->yaw)) -
                0.15f * fmaxf(way - flat_dist(m->pos, behind) - 0.4f, 0.0f);
        if (score > best)
        {
            best = score;
            best_yaw = yaw;
        }
    }
    return wrap_angle(best_yaw);
}

/*
 * The lane for d to run off along, to that side: the nearest to want_z
 * whose run out is straight and clear (at a run a dog cannot hold the
 * corners of a way round), else want_z.
 */
static float exit_lane(const dog_scene* s, const dog* d, float side, float want_z)
{
    float lane = want_z;
    bool found = false;
    int k;

    // want_z, then 0.15 m either side of it, then 0.3, and so on.
    for (k = 0; k < 17 && !found; k++)
    {
        float z = want_z + 0.15f * (float)((k + 1) / 2) * ((k % 2 == 0) ? 1.0f : -1.0f);
        if (z >= shore_line(6.0f) + 0.25f && z <= 0.2f &&
            walk_clear(s, nullptr, d->pos, exit_point(s, side, z), d->look.width + OBSTACLE_KEEP + 0.1f, true, false))
        {
            lane = z;
            found = true;
        }
    }
    return lane;
}

static void start_leaving(dog_scene* s, rng_state* rng, int first, bool together)
{
    const dog* f = &s->dogs[first];
    const dog* o = &s->dogs[1 - first];
    float first_side = (f->pos.x + 0.4f * heading(f->yaw).x > 0.0f) ? 1.0f : -1.0f;
    float sides[DOG_COUNT];
    int i;

    if (!together)
    {
        first_side = (f->pos.x > 0.0f) ? 1.0f : -1.0f;
    }
    for (i = 0; i < DOG_COUNT; i++)
    {
        dog* d = &s->dogs[i];
        float side = first_side;
        if (!together && i != first)
        {
            // Apart: each its own nearer way, but not both the same way.
            side = (d->pos.x > 0.0f) ? 1.0f : -1.0f;
            if (side == first_side)
            {
                side = -side;
            }
        }
        sides[i] = side;
        s->exit_side[i] = (side > 0.0f) ? 1 : -1;
        s->bolt_delay[i] = (i == first) ? 0.0f : rng_range(rng, 0.25f, 0.6f);
        if (!d->active)
        {
            d->gone = true;
        }
    }

    // Each its own lane out, so the one behind does not run through the one ahead.
    s->exit_z[first] = exit_lane(s, f, sides[first], f->pos.z);
    s->exit_z[1 - first] = exit_lane(s, o, sides[1 - first], o->pos.z);
    if (together)
    {
        float want = s->exit_z[first] + ((o->pos.z > s->exit_z[first]) ? 0.4f : -0.4f);
        float lane;
        if (want < shore_line(6.0f) + 0.3f || want > 0.2f)
        {
            want = s->exit_z[first] - (want - s->exit_z[first]);
        }
        lane = exit_lane(s, o, sides[1 - first], want);
        s->exit_z[1 - first] = (fabsf(lane - s->exit_z[first]) >= 0.3f) ? lane : want;
    }
    begin_stage(s, DS_LEAVE);
}

void dog_scene_flee(dog_scene* s, rng_state* rng)
{
    if (s->active && s->stage != DS_LEAVE && s->stage != DS_DONE)
    {
        start_leaving(s, rng, rng_int(rng, DOG_COUNT), false);
    }
}

/* The moods: ears, tail, how it holds itself, by what is going on. */
static void set_mood(dog* d, float perk, float raise, float wag, float rate, float dt)
{
    d->ear_perk = approach(d->ear_perk, perk, 4.0f, dt);
    d->tail_raise = approach(d->tail_raise, raise, 4.0f, dt);
    d->tail_wag = approach(d->tail_wag, wag, 4.0f, dt);
    d->tail_rate = approach(d->tail_rate, rate, 4.0f, dt);
}

static void direct(dog_scene* s, float dt, rng_state* rng)
{
    dog* d0 = &s->dogs[0];
    dog* d1 = &s->dogs[1];
    float t = s->stage_time;
    int i;

    if (s->stage == DS_WANDER)
    {
        wander(s, dt, rng);
        for (i = 0; i < DOG_COUNT; i++)
        {
            set_mood(&s->dogs[i], 0.75f, 0.3f, 0.15f, 2.5f, dt);
        }
    }
    else if (s->stage == DS_NOTICE)
    {
        dog* a = &s->dogs[s->noticer];
        dog* b = &s->dogs[1 - s->noticer];
        if (a->drive == DRIVE_PATH)
        {
            stand(a);
        }
        a->sniff_want = 0.0f;
        a->looking = true;
        a->look_at = b->sk.head;
        set_mood(a, 1.0f, 0.8f, 0.05f, 3.0f, dt);
        if (t <= 0.7f && b->drive == DRIVE_PATH)
        {
            sniff_ahead(s, b);
        }
        if (t > 0.7f)
        {
            if (b->drive == DRIVE_PATH)
            {
                stand(b);
            }
            b->sniff_want = 0.0f;
            b->looking = true;
            b->look_at = a->sk.head;
            set_mood(b, 1.0f, 0.8f, 0.05f, 3.0f, dt);
        }
        if (t > 1.8f)
        {
            plan_meeting(s);
            begin_stage(s, DS_MEET);
        }
    }
    else if (s->stage == DS_MEET)
    {
        d0->look_at = d1->sk.head;
        d1->look_at = d0->sk.head;
        for (i = 0; i < DOG_COUNT; i++)
        {
            s->dogs[i].looking = true;
            s->dogs[i].sniff_want = 0.0f;
            set_mood(&s->dogs[i], 1.0f, 0.6f, 0.35f, 3.5f, dt);
        }
        if ((settled(d0) && settled(d1)) || t > 20.0f)
        {
            s->stage_len = rng_range(rng, 1.3f, 2.2f);
            begin_stage(s, DS_GREET);
        }
    }
    else if (s->stage == DS_GREET)
    {
        d0->look_at = d1->nose_now;
        d1->look_at = d0->nose_now;
        for (i = 0; i < DOG_COUNT; i++)
        {
            set_mood(&s->dogs[i], 1.0f, 0.6f, 0.5f, 4.0f, dt);
        }
        if (t > s->stage_len)
        {
            s->meet = (d0->nose_now + d1->nose_now) * 0.5f;
            s->meet.y = 0.0f;
            // Dog 0 faces dog 1; it passes on one side to put its nose to the other's rear.
            s->circle_angle = d0->yaw;
            s->circle_dir = (rng_float(rng) < 0.5f) ? -1.0f : 1.0f;
            s->stage_len = rng_range(rng, 2.8f, 4.5f);
            d0->hold_pos = d0->pos;
            d1->hold_pos = d1->pos;
            s->circle_from[0] = d0->pos;
            s->circle_from[1] = d1->pos;
            begin_stage(s, DS_CIRCLE);
        }
    }
    else if (s->stage == DS_CIRCLE)
    {
        // Slide past each other (sideways first, so the heads clear), then turn round together.
        float lam = saturatef(t / 1.6f);
        float e_side = smoothstepf(0.0f, 0.6f, lam);
        float e_along = smoothstepf(0.25f, 1.0f, lam);
        float theta = s->circle_angle - s->circle_dir * 0.5f * fmaxf(t - 1.2f, 0.0f);
        vec3 p0;
        vec3 p1;
        vec3 u = heading(s->circle_angle);
        vec3 l = left_of(s->circle_angle);
        circle_place(s, theta, &p0, &p1);
        if (lam < 1.0f)
        {
            // Morph from where each stood: across the heading by e_side, along it by e_along.
            vec3 c0 = flat(p0 - s->circle_from[0]);
            vec3 c1 = flat(p1 - s->circle_from[1]);
            p0 = on_ground(s->circle_from[0] + l * (dot(c0, l) * e_side) + u * (dot(c0, u) * e_along));
            p1 = on_ground(s->circle_from[1] + l * (dot(c1, l) * e_side) + u * (dot(c1, u) * e_along));
        }
        hold(d0, p0, theta, 0.5f);
        hold(d1, p1, theta + PI_F, 0.5f);
        for (i = 0; i < DOG_COUNT; i++)
        {
            dog* d = &s->dogs[i];
            d->looking = false;
            d->sniff_want = (t > 0.4f) ? 1.0f : 0.3f;
            d->sniff_at = tail_root(&s->dogs[1 - i]) + v3(0.0f, -0.01f, 0.0f);
            set_mood(d, 0.9f, 0.6f, 0.55f, 4.5f, dt);
        }
        if (t > 1.6f + s->stage_len)
        {
            stand(d0);
            stand(d1);
            if (s->cheeky)
            {
                // The smaller one tries it on, more often than not.
                bool small0 = d0->look.height < d1->look.height;
                s->mounter = (rng_float(rng) < 0.65f) ? (small0 ? 0 : 1) : (small0 ? 1 : 0);
                face(&s->dogs[1 - s->mounter], roomy_heading(s, &s->dogs[1 - s->mounter], &s->dogs[s->mounter]));
                begin_stage(s, DS_LINE_UP);
            }
            else
            {
                s->bower = rng_int(rng, DOG_COUNT);
                s->bow_at[0] = v3(0.0f, -1.0f, 0.0f);
                begin_stage(s, DS_BOW);
            }
        }
    }
    else if (s->stage == DS_LINE_UP)
    {
        dog* m = &s->dogs[s->mounter];
        dog* p = &s->dogs[1 - s->mounter];
        if (t > 0.5f && m->drive == DRIVE_STAND && !m->arrived && settled(p))
        {
            line_up(s);
        }
        m->sniff_want = 0.6f;
        m->sniff_at = tail_root(p);
        m->looking = false;
        p->sniff_want = 0.0f;
        p->looking = true;
        p->look_at = p->pos + heading(p->yaw) * 2.0f + v3(0.0f, 0.2f, 0.0f);
        set_mood(m, 1.0f, 0.7f, 0.6f, 5.0f, dt);
        set_mood(p, 0.7f, 0.2f, 0.2f, 3.0f, dt);
        if (m->arrived && settled(m))
        {
            m->partner = 1 - s->mounter;
            m->hump_rate = rng_range(rng, 3.4f, 4.6f) * sqrtf(m->look.pace);
            s->approach_len = fmaxf(flat_dist(m->pos, mount_place(s)), 0.05f);
            begin_stage(s, DS_MOUNT);
        }
        else if (t > 10.0f)
        {
            start_leaving(s, rng, 1 - s->mounter, true);
        }
    }
    else if (s->stage == DS_MOUNT || s->stage == DS_HUMP)
    {
        dog* m = &s->dogs[s->mounter];
        dog* p = &s->dogs[1 - s->mounter];
        float amp = 0.0f;
        vec3 place = mount_place(s);
        hold(m, place, p->yaw, 0.3f);
        m->sniff_want = 0.0f;
        m->looking = true;
        m->look_at = p->sk.head + heading(p->yaw) * 1.5f + v3(0.0f, 0.25f, 0.0f);
        set_mood(m, 0.8f, 0.3f, 0.0f, 3.0f, dt);
        if (s->stage == DS_MOUNT)
        {
            // Up as it comes forward, so the chest rises over the rump rather than through it.
            float delta = flat_dist(m->pos, place) / s->approach_len;
            m->mount = fmaxf(m->mount, saturatef(1.0f - delta * delta));
            if (t > 2.5f)
            {
                m->mount = fminf(m->mount + dt / 0.5f, 1.0f);
            }
            if (m->mount > 0.995f && (delta * s->approach_len < 0.015f || t > 3.5f))
            {
                m->mount = 1.0f;
                s->stage_len = rng_range(rng, 4.5f, 7.0f);
                s->look_back_at = rng_range(rng, 0.8f, 1.6f);
                s->look_out_at = s->look_back_at + rng_range(rng, 1.0f, 1.8f);
                s->pause_at = rng_range(rng, 0.35f, 0.65f) * s->stage_len;
                m->shuffle_timer = 0.4f;
                begin_stage(s, DS_HUMP);
            }
        }
        else
        {
            // In bursts, with a pause for breath part way.
            float pause = s->pause_at;
            float env = smoothstepf(0.0f, 0.5f, t) * (1.0f - smoothstepf(s->stage_len - 0.4f, s->stage_len, t));
            env *= 1.0f - (smoothstepf(pause, pause + 0.1f, t) - smoothstepf(pause + 0.45f, pause + 0.6f, t));
            amp = env * (0.09f * m->look.length + 0.004f);
            m->hump_phase = fmodf(m->hump_phase + m->hump_rate * dt * ((env > 0.05f) ? 1.0f : 0.0f), 1.0f);
            m->shuffle_timer -= dt;
            if (m->shuffle_timer <= 0.0f)
            {
                // A little shuffle of the hind feet to keep up.
                int leg = (m->legs[LEG_LH].swing < 0.0f && m->legs[LEG_RH].swing < 0.0f) ? (LEG_LH + rng_int(rng, 2)) : -1;
                if (leg >= 0)
                {
                    start_swing(m, leg, 0.16f);
                }
                m->shuffle_timer = rng_range(rng, 0.45f, 0.9f);
            }
            // The one underneath: looks round at it, then out at you.
            if (t > s->look_back_at && t < s->look_out_at)
            {
                p->looking = true;
                p->look_at = m->sk.head;
                set_mood(p, 0.3f, -0.3f, 0.0f, 2.0f, dt);
            }
            else if (t >= s->look_out_at && t < s->look_out_at + 1.8f)
            {
                p->looking = true;
                p->look_at = v3(CAM_X, CAM_Y, CAM_Z);
                set_mood(p, 0.5f, -0.3f, 0.0f, 2.0f, dt);
            }
            else
            {
                p->looking = true;
                p->look_at = p->pos + heading(p->yaw) * 2.0f;
                set_mood(p, 0.4f, -0.3f, 0.0f, 2.0f, dt);
            }
            if (t > s->stage_len)
            {
                s->get_off = on_ground(m->pos - heading(m->yaw) * (0.4f * m->look.length + 0.05f));
                begin_stage(s, DS_PART);
            }
        }
        m->hump_amp = approach(m->hump_amp, amp, 12.0f, dt);
        p->jostle = 0.3f * m->hump_amp * sinf(TWO_PI_F * m->hump_phase - 0.4f);
    }
    else if (s->stage == DS_PART)
    {
        dog* m = &s->dogs[s->mounter];
        dog* p = &s->dogs[1 - s->mounter];
        m->hump_amp = approach(m->hump_amp, 0.0f, 12.0f, dt);
        m->mount = fmaxf(m->mount - dt / 0.45f, 0.0f);
        p->jostle = approach(p->jostle, 0.0f, 10.0f, dt);
        // It slides back off, and the other walks out from under it.
        if (m->mount > 0.0f)
        {
            hold(m, s->get_off, m->yaw, 0.3f);
        }
        else if (m->drive == DRIVE_HOLD)
        {
            stand(m);
        }
        if (t > 0.1f && p->drive == DRIVE_STAND && !p->arrived)
        {
            go_to(s, p, nullptr, p->pos + heading(p->yaw) * 0.45f, 0.6f * sqrtf(p->look.elbow / 0.15f), false, 0.0f);
        }
        if (t > 0.6f && m->mount <= 0.0f)
        {
            start_leaving(s, rng, 1 - s->mounter, rng_float(rng) < 0.5f);
        }
    }
    else if (s->stage == DS_BOW)
    {
        dog* b = &s->dogs[s->bower];
        dog* p = &s->dogs[1 - s->bower];
        if (s->bow_at[0].y < -0.5f)
        {
            // Apart first, to face each other a little way off (from head to tail, turning
            // where they stand, they would swing into each other).
            vec3 u0 = flat(p->pos - b->pos);
            vec3 c = (b->pos + p->pos) * 0.5f;
            float yaw0 = (length(u0) > 1e-3f) ? yaw_of(u0) : b->yaw;
            bool ok = false;
            int k;
            // Along the line between them, or turned from it until both spots have room.
            for (k = 0; k < 13 && !ok; k++)
            {
                float turn = (float)((k + 1) / 2) * ((k % 2 == 1) ? 0.26f : -0.26f);
                vec3 u = heading(yaw0 + turn);
                vec3 pb = on_ground(c - u * (nose_reach(&b->look) + 0.15f));
                vec3 pp = on_ground(c + u * (nose_reach(&p->look) + 0.15f));
                ok = in_bounds(pb) && in_bounds(pp) && room_at(s, pb, nullptr) > b->look.width + 0.15f &&
                     room_at(s, pp, nullptr) > p->look.width + 0.15f;
                if (ok || k == 0)
                {
                    s->bow_at[s->bower] = pb;
                    s->bow_at[1 - s->bower] = pp;
                    s->bow_yaw = wrap_angle(yaw0 + turn);
                }
            }
        }
        hold(b, s->bow_at[s->bower], s->bow_yaw, 0.6f);
        hold(p, s->bow_at[1 - s->bower], wrap_angle(s->bow_yaw + PI_F), 0.6f);
        b->sniff_want = 0.0f;
        p->sniff_want = 0.0f;
        b->looking = true;
        p->looking = true;
        b->look_at = p->sk.head;
        p->look_at = b->sk.head;
        if (t > 1.5f && t < 3.3f)
        {
            b->bow = approach(b->bow, 0.85f + 0.15f * sinf(TWO_PI_F * 2.2f * t), 8.0f, dt);
        }
        else
        {
            b->bow = approach(b->bow, 0.0f, 8.0f, dt);
        }
        set_mood(b, 1.0f, 0.9f, 0.8f, 6.0f, dt);
        set_mood(p, 1.0f, 0.7f, 0.6f, 5.0f, dt);
        if (t > 3.6f)
        {
            start_leaving(s, rng, s->bower, true);
        }
    }
    else if (s->stage == DS_LEAVE)
    {
        bool all_gone = true;
        for (i = 0; i < DOG_COUNT; i++)
        {
            dog* d = &s->dogs[i];
            float sf = sqrtf(d->look.elbow / 0.15f);
            d->mount = fmaxf(d->mount - dt / 0.3f, 0.0f);
            d->hump_amp = approach(d->hump_amp, 0.0f, 12.0f, dt);
            d->jostle = approach(d->jostle, 0.0f, 10.0f, dt);
            d->bow = approach(d->bow, 0.0f, 8.0f, dt);
            if (d->active && !d->gone)
            {
                s->bolt_delay[i] -= dt;
                if (s->bolt_delay[i] <= 0.0f && d->drive != DRIVE_PATH && d->mount <= 0.0f)
                {
                    // Round the other, if it is still about.
                    const dog* o = &s->dogs[1 - i];
                    dog_obstacle body = body_of(o, 0.05f);
                    go_to(s, d, (o->active && !o->gone) ? &body : nullptr, exit_point(s, (float)s->exit_side[i], s->exit_z[i]),
                          2.4f * sf, false, 0.0f);
                }
                d->sniff_want = 0.0f;
                d->looking = false;
                set_mood(d, 0.15f, (i == s->mounter && s->cheeky) ? 0.5f : -0.2f, 0.25f, 4.0f, dt);
                if (fabsf(d->pos.x) > wide_edge(s, d->pos.z) + 0.6f && s->bolt_delay[i] < -0.5f)
                {
                    d->active = false;
                    d->gone = true;
                }
            }
            all_gone = all_gone && (d->gone || !d->active);
        }
        if (all_gone)
        {
            begin_stage(s, DS_DONE);
            s->active = false;
        }
    }
}

void dog_scene_step(dog_scene* s, float dt, rng_state* rng)
{
    int order[DOG_COUNT];
    int i;

    if (s->active)
    {
        s->time += dt;
        s->stage_time += dt;
        direct(s, dt, rng);
        // The one being mounted is posed first: the other rests on it.
        order[0] = (s->dogs[0].mount > 0.0f) ? 1 : 0;
        order[1] = 1 - order[0];
        for (i = 0; i < DOG_COUNT; i++)
        {
            dog* d = &s->dogs[order[i]];
            if (d->active)
            {
                const dog* partner = &s->dogs[1 - order[i]];
                drive_step(d, dt);
                steer_head(d, dt, s->time);
                d->drop_front = approach(d->drop_front, 0.18f * d->look.elbow * d->sniff, 6.0f, dt);
                d->drop_hind = approach(d->drop_hind, 0.12f * d->look.hip_y * d->mount, 6.0f, dt);
                legs_step(d, dt);
                pose_dog(d, partner);
                step_extras(d, dt);
            }
        }
        if (s->time > 240.0f)
        {
            // Never stay all night, whatever happened.
            s->active = false;
        }
    }
}

// ------------------------------------------------------------------ prims

struct dog_builder
{
    gpu_prim* prims;
    int max;
    int count;
};

static void set4(float* d, vec3 v, float w)
{
    d[0] = v.x;
    d[1] = v.y;
    d[2] = v.z;
    d[3] = w;
}

static gpu_prim* add_prim(dog_builder* b)
{
    gpu_prim* q = nullptr;

    if (b->count < b->max)
    {
        q = &b->prims[b->count];
        memset(q, 0, sizeof(*q));
        b->count++;
    }
    return q;
}

static void cone(dog_builder* b, vec3 a, float ra, vec3 e, float re, float blend, int mat, vec3 color)
{
    gpu_prim* q = add_prim(b);

    if (q != nullptr)
    {
        set4(q->a, a, ra);
        set4(q->b, e, re);
        set4(q->ax, any_perp(normalize(e - a + v3(0.0f, 1e-6f, 0.0f))), blend);
        set4(q->ay, v3(0.0f, 1.0f, 0.0f), (float)T_CONE);
        set4(q->az, v3(0.0f, 0.0f, 1.0f), (float)mat);
        set4(q->color, color, 0.0f);
        set4(q->color2, color, 0.0f);
    }
}

static void ellipsoid(dog_builder* b, vec3 c, vec3 x, vec3 y, vec3 z, vec3 radii, float blend, int mat, vec3 color)
{
    gpu_prim* q = add_prim(b);

    if (q != nullptr)
    {
        set4(q->a, c, 0.0f);
        set4(q->b, radii, 0.0f);
        set4(q->ax, x, blend);
        set4(q->ay, y, (float)T_ELLIPSOID);
        set4(q->az, z, (float)mat);
        set4(q->color, color, 0.0f);
        set4(q->color2, color, 0.0f);
    }
}

/* A sphere round prims[first..count): centre and radius. */
static void prims_sphere(const gpu_prim* prims, int first, int count, float out[4])
{
    vec3 lo = v3(1e9f, 1e9f, 1e9f);
    vec3 hi = v3(-1e9f, -1e9f, -1e9f);
    vec3 c = v3(0.0f, 0.0f, 0.0f);
    float r = 0.0f;
    int pass;
    int i;

    for (pass = 0; pass < 2; pass++)
    {
        for (i = first; i < first + count; i++)
        {
            const gpu_prim* q = &prims[i];
            bool ell = (int)q->ay[3] == T_ELLIPSOID;
            vec3 a = v3(q->a[0], q->a[1], q->a[2]);
            vec3 e = ell ? a : v3(q->b[0], q->b[1], q->b[2]);
            float ra = (ell ? fmaxf(q->b[0], fmaxf(q->b[1], q->b[2])) : q->a[3]) + q->ax[3];
            float re = (ell ? ra : q->b[3] + q->ax[3]);
            if (pass == 0)
            {
                lo = v3(fminf(lo.x, fminf(a.x - ra, e.x - re)), fminf(lo.y, fminf(a.y - ra, e.y - re)),
                        fminf(lo.z, fminf(a.z - ra, e.z - re)));
                hi = v3(fmaxf(hi.x, fmaxf(a.x + ra, e.x + re)), fmaxf(hi.y, fmaxf(a.y + ra, e.y + re)),
                        fmaxf(hi.z, fmaxf(a.z + ra, e.z + re)));
            }
            else
            {
                r = fmaxf(r, fmaxf(length(a - c) + ra, length(e - c) + re));
            }
        }
        c = (lo + hi) * 0.5f;
    }
    set4(out, c, r + 0.005f);
}

static void build_dog(dog_builder* b, const dog* d, float groups[MAX_GROUPS][4], float ranges[MAX_GROUPS][4], int* group)
{
    const dog_look* k = &d->look;
    const dog_skeleton* sk = &d->sk;
    vec3 x = sk->spine;
    vec3 y = sk->up;
    vec3 z = normalize(cross(x, y));
    vec3 hf = sk->head_fwd;
    vec3 hu = sk->head_up;
    vec3 hl = sk->head_left;
    float bl = 0.06f * k->height;
    float w = k->width;
    float pr = paw_r(k);
    vec3 chest = sk->shoulder - x * (0.18f * k->length) + y * (0.2f * k->depth);
    vec3 mid = (sk->shoulder + sk->hip) * 0.5f;
    vec3 rump = sk->hip - x * (0.04f * k->length) + y * (0.12f * k->depth);
    vec3 cranium = sk->head + hf * (0.35f * k->head) + hu * (0.3f * k->head);
    vec3 muzzle0 = cranium + hf * (0.75f * k->head) - hu * (0.3f * k->head);
    vec3 muzzle1 = muzzle0 + hf * k->snout - hu * (0.15f * k->snout);
    int first;
    int g = *group;
    int i;
    int side;

    // The body: ribcage, loin, rump, neck and tail.
    first = b->count;
    ellipsoid(b, chest, x, y, z, v3(0.28f * k->length + 0.15f * k->depth, 0.5f * k->depth, w), bl, MAT_FUR, k->fur);
    ellipsoid(b, mid - x * (0.05f * k->length) + y * (0.28f * k->depth), x, y, z,
              v3(0.3f * k->length, 0.33f * k->depth, 0.85f * w), bl, MAT_FUR, k->fur);
    ellipsoid(b, rump, x, y, z, v3(0.2f * k->length + 0.17f * k->depth, 0.42f * k->depth, 0.95f * w), bl, MAT_FUR, k->fur);
    // The back, withers to croup, so the line between the three does not dip.
    cone(b, sk->shoulder - x * (0.1f * k->length) + y * (0.42f * k->depth), 0.3f * k->depth,
         sk->hip + y * (0.26f * k->depth), 0.28f * k->depth, bl, MAT_FUR, k->fur);
    cone(b, sk->neck_base, 0.75f * w, sk->head, 0.55f * w, bl, MAT_FUR, k->fur);
    for (i = 0; i < 3; i++)
    {
        float t0 = (float)i / 3.0f;
        float t1 = (float)(i + 1) / 3.0f;
        float r0 = w * lerpf(0.3f, 0.1f, t0);
        float r1 = w * lerpf(0.3f, 0.1f, t1);
        if (k->tail != TAIL_STUB || i == 0)
        {
            cone(b, sk->tail[i], r0, sk->tail[i + 1], r1, 0.3f * bl, MAT_FUR, k->fur);
        }
    }
    prims_sphere(b->prims, first, b->count - first, groups[g]);
    ranges[g][0] = (float)first;
    ranges[g][1] = (float)(b->count - first);
    g++;

    // The head: skull, muzzle, nose, eyes and ears.
    first = b->count;
    ellipsoid(b, cranium, hf, hu, hl, v3(1.05f * k->head, 0.85f * k->head, 0.85f * k->head), 0.5f * bl, MAT_FUR, k->fur);
    cone(b, muzzle0, k->snout_r, muzzle1, 0.7f * k->snout_r, 0.4f * bl, MAT_FUR, k->fur2);
    ellipsoid(b, muzzle1 + hf * (0.3f * k->snout_r) + hu * (0.1f * k->snout_r), hf, hu, hl, v3(0.45f, 0.4f, 0.5f) * k->snout_r,
              0.004f, MAT_LEATHER, v3(0.01f, 0.009f, 0.009f));
    for (side = -1; side <= 1; side += 2)
    {
        float sd = (float)side;
        ellipsoid(b, cranium + hf * (0.8f * k->head) + hu * (0.2f * k->head) + hl * (sd * 0.45f * k->head), hf, hu, hl,
                  v3(0.15f, 0.15f, 0.15f) * k->head, 0.0f, MAT_EYE, v3(0.02f, 0.016f, 0.012f));
    }
    for (side = 0; side < 2; side++)
    {
        float sd = (side == 0) ? 1.0f : -1.0f;
        if (k->ears == EARS_PRICKED)
        {
            float splay = clampf(0.25f + 6.0f * (k->ear - 0.045f), 0.25f, 0.6f);
            vec3 base = cranium + hu * (0.6f * k->head) + hl * (sd * 0.5f * k->head) - hf * (0.1f * k->head);
            vec3 up_dir = hu * 0.95f + hl * (sd * splay) + hf * 0.1f;
            vec3 back_dir = hf * -0.75f + hu * 0.45f + hl * (sd * 0.3f);
            vec3 dir = normalize(lerp3(back_dir, up_dir, d->ear_perk));
            cone(b, base, 0.28f * k->ear, base + dir * k->ear, 0.03f * k->ear, 0.25f * bl, MAT_FUR, k->fur);
        }
        else
        {
            vec3 base = cranium + hu * (0.45f * k->head) + hl * (sd * 0.62f * k->head) - hf * (0.15f * k->head);
            vec3 hang = normalize(v3(0.0f, -0.75f, 0.0f) - hu * 0.3f + hl * (sd * 0.25f));
            vec3 along = rotate_axis(hang, hl, d->ear_swing[side]);
            vec3 flat_ax = normalize(hl - along * dot(hl, along));
            vec3 wide_ax = cross(along, flat_ax);
            ellipsoid(b, base + along * (0.5f * k->ear) + hl * (sd * 0.01f), along, wide_ax, flat_ax,
                      v3(0.55f * k->ear, 0.32f * k->ear, 0.012f + 0.03f * k->ear), 0.3f * bl, MAT_FUR, k->fur);
        }
    }
    prims_sphere(b->prims, first, b->count - first, groups[g]);
    ranges[g][0] = (float)first;
    ranges[g][1] = (float)(b->count - first);
    g++;

    // The legs: front pair, then hind pair.
    for (side = 0; side < 2; side++)
    {
        first = b->count;
        for (i = side * 2; i < side * 2 + 2; i++)
        {
            const dog_leg* l = &d->legs[i];
            bool front = i < 2;
            vec3 toe = sk->fwd;
            if (front)
            {
                cone(b, l->top, 0.45f * w, l->mid, 0.27f * w, 0.5f * bl, MAT_FUR, k->fur);
                cone(b, l->mid, 0.2f * w, l->low, 0.15f * w, 0.3f * bl, MAT_FUR, k->fur);
            }
            else
            {
                cone(b, l->top - y * (0.1f * k->depth), 0.62f * w, l->mid, 0.32f * w, 0.5f * bl, MAT_FUR, k->fur);
                cone(b, l->mid, 0.22f * w, l->low, 0.14f * w, 0.3f * bl, MAT_FUR, k->fur);
            }
            // The pastern or hock down to the paw, which points ahead (or hangs, holding on).
            if (leg_clasping(d, i))
            {
                toe = normalize(lerp3(sk->fwd, normalize(l->pad - l->low), smoothstepf(0.15f, 0.8f, d->mount)));
            }
            cone(b, l->low, 0.14f * w, l->pad, 0.13f * w, 0.3f * bl, MAT_FUR, k->fur2);
            {
                vec3 tz = cross(toe, v3(0.0f, 1.0f, 0.0f));
                vec3 ty;
                if (length(tz) < 1e-3f)
                {
                    tz = sk->left;
                }
                tz = normalize(tz);
                ty = cross(tz, toe);
                ellipsoid(b, l->pad + toe * (0.3f * pr), toe, ty, tz, v3(1.2f * pr, 0.6f * pr, 0.85f * pr), 0.3f * bl, MAT_FUR,
                          k->fur2);
            }
        }
        prims_sphere(b->prims, first, b->count - first, groups[g]);
        ranges[g][0] = (float)first;
        ranges[g][1] = (float)(b->count - first);
        g++;
    }
    *group = g;
}

int dog_build_prims(const dog* d, gpu_prim* prims, int first, int max_prims, float groups[MAX_GROUPS][4],
                    float ranges[MAX_GROUPS][4], int* group_count, float bound[4])
{
    dog_builder b;
    vec3 lo = v3(1e9f, 1e9f, 1e9f);
    vec3 hi = v3(-1e9f, -1e9f, -1e9f);
    vec3 c;
    float r = 0.0f;
    int g = 0;
    int i;

    b.prims = prims;
    b.max = max_prims;
    b.count = first;
    if (d->active && first + DOG_PRIMS <= max_prims)
    {
        build_dog(&b, d, groups, ranges, &g);
    }
    for (i = 0; i < g; i++)
    {
        vec3 gc = v3(groups[i][0], groups[i][1], groups[i][2]);
        lo = v3(fminf(lo.x, gc.x - groups[i][3]), fminf(lo.y, gc.y - groups[i][3]), fminf(lo.z, gc.z - groups[i][3]));
        hi = v3(fmaxf(hi.x, gc.x + groups[i][3]), fmaxf(hi.y, gc.y + groups[i][3]), fmaxf(hi.z, gc.z + groups[i][3]));
    }
    c = (lo + hi) * 0.5f;
    for (i = 0; i < g; i++)
    {
        vec3 gc = v3(groups[i][0], groups[i][1], groups[i][2]);
        r = fmaxf(r, length(gc - c) + groups[i][3]);
    }
    set4(bound, c, r);
    *group_count = g;
    return b.count - first;
}

int dog_shadow_caps(const dog* d, float caps[][4])
{
    const dog_look* k = &d->look;
    const dog_skeleton* sk = &d->sk;
    int n = 0;
    int i;

    set4(caps[0], sk->hip - sk->spine * (0.15f * k->length) + sk->up * (0.15f * k->depth), 0.42f * k->depth);
    set4(caps[1], sk->shoulder + sk->up * (0.2f * k->depth), 0.45f * k->depth);
    set4(caps[2], sk->neck_base, 0.8f * k->head);
    set4(caps[3], sk->nose, 0.45f * k->head);
    n = 2;
    for (i = 0; i < 4; i++)
    {
        set4(caps[n * 2], d->legs[i].top, 0.3f * k->width + 0.003f);
        set4(caps[n * 2 + 1], d->legs[i].low, 0.2f * k->width + 0.003f);
        n++;
    }
    return n;
}
