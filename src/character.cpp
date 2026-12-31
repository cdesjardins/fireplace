/*
 * The visitors: looks, scripts, posing and the primitives they are drawn with.
 *
 * Body frame: origin on the floor under the pelvis, x towards the figure's
 * left, y up, z forward (the way they face). Facing yaw 0 is towards the
 * camera (+z), pi towards the fire.
 */
#include "character.h"

#include <string.h>

#include "world_dims.h"

static const float HIP_HEIGHT = 0.95f;      // pelvis centre above the floor, standing
static const float SPINE_LEN = 0.30f;
static const float NECK_LEN = 0.17f;
static const float HEAD_UP = 0.16f;
static const float UPPER_ARM = 0.29f;
static const float FOREARM = 0.26f;
static const float THIGH = 0.44f;
static const float SHIN = 0.43f;
static const float ANKLE_H = 0.075f;
static const float STRIDE = 1.25f;          // both steps of one walk cycle (m)
static const float HEEL_STRIKE = 0.30f;     // toes up as a heel comes down (radians)
static const float TOE_OFF = 0.55f;         // heel up as the toes leave the ground (radians)
static const float SWING_CLEAR = 0.035f;    // the sole's lowest point over the ground mid-swing (m)
static const float HEEL_BACK = 0.05f;       // back of the heel behind the ankle (m)
static const float LEG_REACH = 0.995f;      // how straight a leg may get reaching for its foot (standing: 0.989)
static const float PATH_Z = 1.14f;          // where visitors walk along the shore
static const float STAND_Z = 0.98f;         // where they stand to tend the fire
static const float STARE_Z = 3.72f;         // how close they come to peer out of the screen
static const float GLASS_Z = 4.42f;         // where the screen "glass" is for the tap

static const char* const WHO_NAMES[WHO_COUNT] =
{
    "hank", "dave", "lumberjack", "grandpa", "lady_red", "lady_blonde", "lady_pj"
};

static const char* const GAG_NAMES[GAG_COUNT] =
{
    "none", "fart", "scratch", "stare", "warm_butt", "stretch", "kiss"
};

const char* who_name(int who)
{
    const char* name = "?";

    if (who >= 0 && who < WHO_COUNT)
    {
        name = WHO_NAMES[who];
    }
    return name;
}

const char* gag_name(int gag)
{
    const char* name = "?";

    if (gag >= 0 && gag < GAG_COUNT)
    {
        name = GAG_NAMES[gag];
    }
    return name;
}

int who_from_name(const char* name)
{
    int found = -1;
    int i;

    for (i = 0; i < WHO_COUNT && found < 0; i++)
    {
        if (strcmp(name, WHO_NAMES[i]) == 0)
        {
            found = i;
        }
    }
    return found;
}

int gag_from_name(const char* name)
{
    int found = -1;
    int i;

    for (i = 0; i < GAG_COUNT && found < 0; i++)
    {
        if (strcmp(name, GAG_NAMES[i]) == 0)
        {
            found = i;
        }
    }
    return found;
}

// ------------------------------------------------------------------- looks

static vec3 rgb(float r, float g, float b)
{
    return v3(r, g, b);
}

static appearance base_look(rng_state* rng)
{
    static const vec3 SKINS[6] =
    {
        { 0.80f, 0.58f, 0.46f }, { 0.72f, 0.50f, 0.38f }, { 0.58f, 0.40f, 0.29f },
        { 0.40f, 0.26f, 0.18f }, { 0.86f, 0.66f, 0.54f }, { 0.30f, 0.19f, 0.13f }
    };
    appearance a;

    memset(&a, 0, sizeof(a));
    a.scale = 1.0f;
    a.female = false;
    a.shoulder_w = 0.19f;
    a.hip_w = 0.095f;
    a.chest_r = 0.165f;
    a.belly = 0.0f;
    a.bust = 0.0f;
    a.butt = 1.0f;
    a.limb_r = 1.0f;
    a.leg_r = 1.0f;
    a.head_r = 1.0f;
    a.walk_speed = 1.0f;
    a.hunch = 0.0f;
    a.sway = 0.0f;
    a.skin = SKINS[rng_int(rng, 6)];
    a.hair = rgb(0.18f, 0.11f, 0.06f);
    a.iris = rgb(0.16f, 0.10f, 0.05f);
    a.lips = a.skin * 0.8f;
    return a;
}

/* Measurements of the stand-in figure (drawn with distance primitives). */
static void stand_in_dims(appearance* a)
{
    float s = a->scale;
    avatar_dims* d = &a->dims;

    d->height = 1.75f * s;
    d->hip_height = HIP_HEIGHT * s;
    d->hip_drop = 0.045f * s;
    d->hip_w = a->hip_w * s;
    d->thigh = THIGH * s;
    d->shin = SHIN * s;
    d->ankle_h = ANKLE_H * s;
    d->toe_fwd = 0.17f * s;
    d->toe_out = 0.0f;
    d->toe_up = 0.01f * s;
    d->chest_up = SPINE_LEN * s;
    d->shoulder_up = 0.115f * s;
    d->shoulder_w = a->shoulder_w * s;
    d->neck_len = NECK_LEN * s;
    d->head_up = HEAD_UP * s * a->head_r;
    d->upper_arm = UPPER_ARM * s;
    d->forearm = FOREARM * s;
}

/*
 * Who is played by which 3D person (tools/people.py fetches and bakes the
 * cast). Without the model the stand-in figure is drawn instead.
 */
void visitor_model_for(int who, const avatar_model** model, const char** variant)
{
    static const char* const MODELS[WHO_COUNT] =
    {
        "Sports_Male_01",          // Hank: in his briefs
        "Sports_Male_04",          // Dave: vest and shorts
        "Construction_Male_01",    // the lumberjack: flannel shirt and tool belt
        "Male_Adult_03",           // grandpa: tweed jacket
        "Sports_Female_01",        // red underwear
        "Sports_Female_01",        // black underwear
        "Female_Party_01"          // vest top and shorts
    };

    *model = nullptr;
    *variant = nullptr;
    if (who >= 0 && who < WHO_COUNT)
    {
        *model = avatar_get(MODELS[who]);
        if (who == WHO_LADY_RED)
        {
            *variant = "Lingerie_Red";
        }
        else if (who == WHO_LADY_BLONDE)
        {
            *variant = "Lingerie_Black";
        }
    }
}

static void cast_model(appearance* a, int who)
{
    visitor_model_for(who, &a->model, &a->variant);
    if (a->model != nullptr)
    {
        a->dims = a->model->dims;
        a->scale = a->dims.height / 1.78f;
        if (a->hat == 1)
        {
            // A beanie would fight with the model's own hair.
            a->hat = 0;
        }
    }
    else
    {
        stand_in_dims(a);
    }
}

static appearance make_look(int who, rng_state* rng)
{
    appearance a = base_look(rng);
    static const vec3 HAIRS[4] =
    {
        { 0.06f, 0.04f, 0.03f }, { 0.22f, 0.12f, 0.06f }, { 0.40f, 0.16f, 0.06f }, { 0.12f, 0.08f, 0.05f }
    };

    switch (who)
    {
        case WHO_HANK:
            a.scale = 0.98f;
            a.belly = 0.11f;
            a.chest_r = 0.172f;
            a.top_style = 1;
            a.top = rgb(0.80f, 0.78f, 0.72f);
            a.bottom_style = 0;
            a.bottom = rgb(0.55f, 0.08f, 0.10f);
            a.bottom2 = rgb(0.85f, 0.82f, 0.75f);
            a.bottom_pattern = 6;
            a.feet = 1;
            a.shoes = rgb(0.06f, 0.06f, 0.07f);
            a.hair_style = 3;
            a.hair = (rng_float(rng) < 0.5f) ? rgb(0.30f, 0.22f, 0.15f) : rgb(0.45f, 0.43f, 0.40f);
            a.beard = 1;
            a.walk_speed = 0.95f;
            break;

        case WHO_DAVE:
            a.shoulder_w = 0.18f;
            a.chest_r = 0.15f;
            a.top_style = 5;
            a.top = (rng_float(rng) < 0.5f) ? rgb(0.10f, 0.14f, 0.32f) : rgb(0.30f, 0.30f, 0.33f);
            a.top2 = rgb(0.60f, 0.55f, 0.45f);
            a.bottom_style = 0;
            a.bottom = rgb(0.3f, 0.4f, 0.6f);
            a.feet = 2;
            a.shoes = rgb(0.45f, 0.30f, 0.20f);
            a.hair_style = 4;
            a.hair = HAIRS[rng_int(rng, 4)];
            a.beard = 1;
            a.walk_speed = 1.0f;
            break;

        case WHO_LUMBERJACK:
            a.scale = 1.04f;
            a.shoulder_w = 0.21f;
            a.chest_r = 0.18f;
            a.limb_r = 1.12f;
            a.leg_r = 1.08f;
            a.top_style = 3;
            a.top_pattern = 2;
            a.top = (rng_float(rng) < 0.6f) ? rgb(0.55f, 0.07f, 0.05f) : rgb(0.10f, 0.30f, 0.15f);
            a.top2 = rgb(0.05f, 0.04f, 0.04f);
            a.bottom_style = 2;
            a.bottom = rgb(0.14f, 0.20f, 0.36f);
            a.feet = 3;
            a.shoes = rgb(0.24f, 0.15f, 0.08f);
            a.hat = 1;
            a.hair_style = 1;
            a.hair = (rng_float(rng) < 0.5f) ? rgb(0.42f, 0.22f, 0.09f) : rgb(0.16f, 0.10f, 0.06f);
            a.beard = 2;
            a.walk_speed = 1.15f;
            break;

        case WHO_GRANDPA:
            a.scale = 0.95f;
            a.hunch = 0.2f;
            a.belly = 0.05f;
            a.top_style = 6;
            a.top = rgb(0.42f, 0.34f, 0.24f);
            a.top2 = rgb(0.30f, 0.24f, 0.17f);
            a.top_pattern = 3;
            a.bottom_style = 2;
            a.bottom = rgb(0.30f, 0.30f, 0.32f);
            a.feet = 2;
            a.shoes = rgb(0.38f, 0.10f, 0.08f);
            a.hair_style = 3;
            a.hair = rgb(0.86f, 0.85f, 0.82f);
            a.beard = 3;
            a.walk_speed = 0.7f;
            break;

        case WHO_LADY_RED:
        case WHO_LADY_BLONDE:
            a.female = true;
            a.scale = 0.96f;
            a.shoulder_w = 0.165f;
            a.hip_w = 0.112f;
            a.chest_r = 0.135f;
            a.bust = 1.0f;
            a.butt = 1.15f;
            a.limb_r = 0.84f;
            a.leg_r = 0.95f;
            a.head_r = 0.95f;
            a.sway = 1.0f;
            a.walk_speed = 0.95f;
            a.top_style = 4;
            a.bottom_style = 1;
            a.feet = 0;
            a.hair_style = 2;
            if (who == WHO_LADY_RED)
            {
                a.top = rgb(0.62f, 0.03f, 0.06f);
                a.hair = (rng_float(rng) < 0.5f) ? rgb(0.05f, 0.03f, 0.025f) : rgb(0.32f, 0.10f, 0.04f);
                a.lips = rgb(0.62f, 0.07f, 0.10f);
            }
            else
            {
                a.top = rgb(0.025f, 0.025f, 0.03f);
                a.hair = rgb(0.86f, 0.70f, 0.42f);
                a.lips = rgb(0.72f, 0.30f, 0.33f);
                a.iris = rgb(0.10f, 0.22f, 0.35f);
            }
            a.bottom = a.top;
            break;

        case WHO_LADY_PJ:
        default:
            a.female = true;
            a.scale = 0.95f;
            a.shoulder_w = 0.165f;
            a.hip_w = 0.11f;
            a.chest_r = 0.14f;
            a.bust = 0.7f;
            a.butt = 1.05f;
            a.limb_r = 0.86f;
            a.leg_r = 0.95f;
            a.head_r = 0.95f;
            a.sway = 0.4f;
            a.top_style = 3;
            a.top_pattern = 6;
            a.top = rgb(0.40f, 0.55f, 0.78f);
            a.top2 = rgb(0.85f, 0.85f, 0.88f);
            a.bottom_style = 3;
            a.bottom_pattern = 6;
            a.bottom = a.top;
            a.bottom2 = a.top2;
            a.feet = 2;
            a.shoes = rgb(0.85f, 0.55f, 0.65f);
            a.hair_style = 5;
            a.hair = HAIRS[rng_int(rng, 4)];
            a.lips = rgb(0.62f, 0.32f, 0.32f);
            break;
    }
    cast_model(&a, who);
    return a;
}

// ------------------------------------------------------------------ tracks

static float ease(int type, float u)
{
    float t = saturatef(u);
    float r;

    if (type == EASE_LINEAR)
    {
        r = t;
    }
    else if (type == EASE_WALK)
    {
        // Constant speed, then a linear slow-down over the last 18%.
        const float b = 0.18f;
        const float c = 1.0f / (1.0f - 0.5f * b);
        if (t < 1.0f - b)
        {
            r = c * t;
        }
        else
        {
            float s = t - (1.0f - b);
            r = c * (1.0f - b) + c * s - c * s * s / (2.0f * b);
        }
    }
    else if (type == EASE_WALK_START)
    {
        // Speeding up over the first 15%, then constant.
        const float b = 0.15f;
        const float c = 1.0f / (1.0f - 0.5f * b);
        if (t < b)
        {
            r = c * t * t / (2.0f * b);
        }
        else
        {
            r = c * (0.5f * b) + c * (t - b);
        }
    }
    else if (type == EASE_SNAP)
    {
        r = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
    }
    else if (type == EASE_WALK_BOTH)
    {
        // Speeding up over the first 15%, constant, slowing over the last 18%.
        const float a = 0.15f;
        const float b = 0.18f;
        const float c = 1.0f / (1.0f - 0.5f * a - 0.5f * b);
        if (t < a)
        {
            r = c * t * t / (2.0f * a);
        }
        else if (t < 1.0f - b)
        {
            r = c * (0.5f * a + (t - a));
        }
        else
        {
            float s = t - (1.0f - b);
            r = c * (0.5f * a + (1.0f - b - a) + s - s * s / (2.0f * b));
        }
    }
    else
    {
        // Minimum jerk: the way people move a limb from rest to rest. The
        // smoothstep this used to be starts and stops with a jolt.
        r = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    }
    return r;
}

static float track_eval(const anim_track* tr, float t)
{
    float v = tr->init;
    int i;

    for (i = 0; i < tr->count; i++)
    {
        const anim_key* k = &tr->keys[i];
        if (t >= k->t0 + k->dur)
        {
            v = k->value;
        }
        else if (t > k->t0)
        {
            v = lerpf(v, k->value, ease(k->ease, (t - k->t0) / k->dur));
        }
    }
    return v;
}

static void key(visitor* v, int p, float t0, float dur, float value, int ease_type)
{
    anim_track* tr = &v->tracks[p];

    if (tr->count < MAX_KEYS)
    {
        tr->keys[tr->count].t0 = t0;
        tr->keys[tr->count].dur = (dur > 1e-3f) ? dur : 1e-3f;
        tr->keys[tr->count].value = value;
        tr->keys[tr->count].ease = ease_type;
        tr->count++;
    }
}

static void keys(visitor* v, int p, float t0, float dur, float value)
{
    key(v, p, t0, dur, value, EASE_SMOOTH);
}

static void event_arg(visitor* v, float t, int type, int arg)
{
    int i;

    if (v->event_count < MAX_EVENTS)
    {
        // Keep the list sorted by time.
        i = v->event_count;
        while (i > 0 && v->events[i - 1].t > t)
        {
            v->events[i] = v->events[i - 1];
            i--;
        }
        v->events[i].t = t;
        v->events[i].type = type;
        v->events[i].arg = arg;
        v->event_count++;
    }
}

static void event_at(visitor* v, float t, int type)
{
    event_arg(v, t, type, 0);
}

static float value_at(const visitor* v, int p, float t)
{
    return track_eval(&v->tracks[p], t);
}

/*
 * When a slow move starts for the visitor's second hand: a moment after the
 * first. Two hands that set off together, mirrored, look mechanical. Quick
 * moves (claps, taps) keep their timing.
 */
static float hand_start(const visitor* v, int hand, float t0, float dur)
{
    float t = t0;

    if (dur >= 0.25f && hand != (int)v->quirk[Q_LEAD_HAND])
    {
        t += v->quirk[Q_HAND_LAG];
    }
    return t;
}

static void hand_to(visitor* v, int hand, float t0, float dur, vec3 pos, float weight, int ease_type)
{
    int base = (hand == 0) ? P_HAND_R_X : P_HAND_L_X;
    float s = v->look.scale;
    float t = hand_start(v, hand, t0, dur);
    // A hand hanging free comes straight from where it hangs: its old
    // target, wherever that was, plays no part (moving it at the same time
    // swung the arm the long way round).
    float move = (value_at(v, base + 3, t) < 0.02f) ? 0.001f : dur;

    key(v, base + 0, t, move, pos.x * s, ease_type);
    key(v, base + 1, t, move, pos.y * s, ease_type);
    key(v, base + 2, t, move, pos.z * s, ease_type);
    key(v, base + 3, t, dur, weight, ease_type);
}

static void hand_weight(visitor* v, int hand, float t0, float dur, float weight)
{
    keys(v, (hand == 0) ? P_HAND_R_W : P_HAND_L_W, hand_start(v, hand, t0, dur), dur, weight);
}

/* Turn a hand's palm (-1 down, 0 in, 1 up) and bend its wrist (rad, + towards the palm). */
static void palm(visitor* v, int hand, float t0, float dur, float roll, float bend)
{
    float t = hand_start(v, hand, t0, dur);

    keys(v, (hand == 0) ? P_PALM_R : P_PALM_L, t, dur, roll);
    keys(v, (hand == 0) ? P_WRIST_R : P_WRIST_L, t, dur, bend);
}

static void face(visitor* v, float t0, float dur, float brow_l, float brow_r, float eye_l, float eye_r, float smile, float mouth_o)
{
    keys(v, P_BROW_L, t0, dur, brow_l);
    keys(v, P_BROW_R, t0, dur, brow_r);
    keys(v, P_EYE_L, t0, dur, eye_l);
    keys(v, P_EYE_R, t0, dur, eye_r);
    keys(v, P_SMILE, t0, dur, smile);
    keys(v, P_MOUTH_O, t0, dur, mouth_o);
}

static float walk_to(visitor* v, float t, float x, float z, float speed, int ease_type)
{
    float x0 = value_at(v, P_X, t);
    float z0 = value_at(v, P_Z, t);
    float dist = sqrtf((x - x0) * (x - x0) + (z - z0) * (z - z0));
    float dur = dist / ((speed > 0.05f) ? speed : 0.05f);

    // Longer by the eases' top speed over their average, so the steady part
    // goes at the walking speed.
    if (ease_type == EASE_WALK || ease_type == EASE_WALK_START)
    {
        dur *= 1.1f;
    }
    else if (ease_type == EASE_WALK_BOTH)
    {
        dur *= 1.2f;
    }
    key(v, P_X, t, dur, x, ease_type);
    key(v, P_Z, t, dur, z, ease_type);
    return t + dur;
}

/*
 * Turn to a facing angle, picking the equivalent angle nearest the current
 * one. A big turn takes longer than dur: whipping half way round in 0.6 s
 * swung the feet round with it. Returns how long it takes.
 */
static float turn_to(visitor* v, float t, float dur, float yaw)
{
    float cur = value_at(v, P_YAW, t);
    float target = yaw;
    float d;

    while (target - cur > PI_F)
    {
        target -= TWO_PI_F;
    }
    while (target - cur < -PI_F)
    {
        target += TWO_PI_F;
    }
    d = fmaxf(dur, fabsf(target - cur) * 0.32f);
    keys(v, P_YAW, t, d, target);
    return d;
}

/* Turn from facing the fire to facing the camera, turning through the given side. */
static void turn_around(visitor* v, float t, float dur, float through_side)
{
    float cur = value_at(v, P_YAW, t);
    // Facing the fire is pi plus whole turns (walking round the fire to
    // fetch a log adds some). Turning through +x means passing yaw +pi/2.
    float turns = floorf((cur - PI_F) / TWO_PI_F + 0.5f);
    float target = turns * TWO_PI_F;

    if (through_side <= 0.0f)
    {
        target += TWO_PI_F;
    }
    keys(v, P_YAW, t, dur, target);
}

/* An angle brought into (-pi, pi]. */
static float wrap_angle(float a)
{
    float r = a;

    while (r > PI_F)
    {
        r -= TWO_PI_F;
    }
    while (r <= -PI_F)
    {
        r += TWO_PI_F;
    }
    return r;
}

/* The yaw (P_YAW) that faces along a direction on the ground. */
static float yaw_of(float dx, float dz)
{
    return atan2f(dx, dz);
}

/*
 * The ground under a point, as the world has it (world.cpp floor_height)
 * outside the ring: flat, then the bank falling to the water.
 */
static float ground_at(float x, float z)
{
    float shore = SHORE_Z - SHORE_BEND * x * x;
    float h = 0.0f;

    if (z < shore)
    {
        h = fmaxf(-SHORE_SLOPE * (shore - z), WATER_Y);
    }
    return h;
}

// ------------------------------------------------------------------ routes

/* Something to walk round: a circle on the ground. */
struct obstacle
{
    float x;
    float z;
    float r;
};

#define MAX_OBSTACLES (MAX_STRAYS + 1)
#define MAX_WAYPOINTS 20

static const float RING_CLEAR = RING_R_OUT + 0.25f;    // the ring's stones plus half a body
static const float PICK_CLEAR = RING_R_OUT + 0.17f;    // close enough to crouch by the stones

/* The ring, and each stray log but one (skip_id) as a circle with room for the feet round it. */
static int route_obstacles(const stray_log* strays, int count, int skip_id, obstacle* out)
{
    int n = 0;
    int i;

    out[n].x = PIT_X;
    out[n].z = PIT_Z;
    out[n].r = RING_CLEAR;
    n++;
    for (i = 0; i < count && n < MAX_OBSTACLES; i++)
    {
        if (strays[i].id != skip_id)
        {
            vec3 c = (strays[i].a + strays[i].b) * 0.5f;
            out[n].x = c.x;
            out[n].z = c.z;
            out[n].r = 0.5f * length(strays[i].b - strays[i].a) + strays[i].radius + 0.22f;
            n++;
        }
    }
    return n;
}

/* How far along the segment p-q it first enters the circle (0..1), or -1 if it does not. */
static float segment_enters(float px, float pz, float qx, float qz, const obstacle* o)
{
    float dx = qx - px;
    float dz = qz - pz;
    float fx = px - o->x;
    float fz = pz - o->z;
    float a = dx * dx + dz * dz;
    float b = 2.0f * (fx * dx + fz * dz);
    float c = fx * fx + fz * fz - o->r * o->r;
    float disc = b * b - 4.0f * a * c;
    float u = -1.0f;

    if (a > 1e-8f && disc > 0.0f)
    {
        float u0 = (-b - sqrtf(disc)) / (2.0f * a);
        if (u0 > 0.0f && u0 < 1.0f)
        {
            u = u0;
        }
    }
    return u;
}

/*
 * A way from (x0, z0) to (x1, z1) round the obstacles: waypoints into wx,
 * wz (the last is the goal) and their count. Each detour runs along tangents
 * to the circle, so no leg cuts into it. An obstacle that the start or the
 * goal is inside is ignored (a log being walked up to, say).
 */
static int plan_path(float x0, float z0, float x1, float z1, const obstacle* obs, int n, float* wx, float* wz, int max)
{
    float cx = x0;
    float cz = z0;
    int count = 0;
    int guard = 0;
    int last_hit = -1;
    bool done = false;
    int i;

    while (!done && guard < 4)
    {
        int hit = -1;
        float first = 2.0f;
        for (i = 0; i < n; i++)
        {
            const obstacle* o = &obs[i];
            float ds = (cx - o->x) * (cx - o->x) + (cz - o->z) * (cz - o->z);
            float dg = (x1 - o->x) * (x1 - o->x) + (z1 - o->z) * (z1 - o->z);
            if (i != last_hit && ds > o->r * o->r && dg > o->r * o->r)
            {
                float u = segment_enters(cx, cz, x1, z1, o);
                if (u >= 0.0f && u < first)
                {
                    first = u;
                    hit = i;
                }
            }
        }
        if (hit < 0)
        {
            done = true;
        }
        else
        {
            const obstacle* o = &obs[hit];
            float d0 = sqrtf((cx - o->x) * (cx - o->x) + (cz - o->z) * (cz - o->z));
            float d1 = sqrtf((x1 - o->x) * (x1 - o->x) + (z1 - o->z) * (z1 - o->z));
            float a0 = atan2f(cz - o->z, cx - o->x);
            float a1 = atan2f(z1 - o->z, x1 - o->x);
            float da = wrap_angle(a1 - a0);
            float dir = (da >= 0.0f) ? 1.0f : -1.0f;
            float t0;
            float t1;
            float span;
            int steps;
            int k;
            if (hit > 0 && fabsf(da) > 2.6f)
            {
                // Nearly straight through a log: go round it on the side away from the fire.
                float am = a0 + 0.5f * da;
                float near_x = o->x + cosf(am) - PIT_X;
                float near_z = o->z + sinf(am) - PIT_Z;
                float far_x = o->x - cosf(am) - PIT_X;
                float far_z = o->z - sinf(am) - PIT_Z;
                if (near_x * near_x + near_z * near_z < far_x * far_x + far_z * far_z)
                {
                    dir = -dir;
                }
            }
            // Where the tangents from the start and to the goal touch the circle.
            t0 = a0 + dir * acosf(clampf(o->r / d0, -1.0f, 1.0f));
            t1 = a1 - dir * acosf(clampf(o->r / d1, -1.0f, 1.0f));
            span = wrap_angle((t1 - t0) * dir);
            if (span < -0.5f)
            {
                span += TWO_PI_F;
            }
            // Corners where tangents a little way apart round the circle
            // meet: close enough together that walk_path can round them off.
            steps = (span > 0.0f) ? (int)ceilf(span / 0.45f) : 1;
            for (k = 0; k < steps && count < max - 1; k++)
            {
                float step = span / (float)steps;
                float am = t0 + dir * step * ((float)k + 0.5f);
                float r = o->r / cosf(fminf(0.5f * fabsf(step), 1.2f));
                wx[count] = o->x + r * cosf(am);
                wz[count] = o->z + r * sinf(am);
                count++;
            }
            cx = wx[count - 1];
            cz = wz[count - 1];
            last_hit = hit;
        }
        guard++;
    }
    wx[count] = x1;
    wz[count] = z1;
    count++;
    return count;
}

/*
 * Walk to (x, z) round the obstacles, turning into each leg: setting off
 * from a stop if from_rest, coming to a stop at the end if to_rest. Returns
 * the arrival time. Each leg sets off a moment before the last one ends, so
 * the way bends round a corner: turning on the spot there swung both feet
 * (the walk places them along the way the body moves) 15 cm in a frame.
 */
static float walk_path(visitor* v, float t, float x, float z, float speed, bool from_rest, bool to_rest, const obstacle* obs,
                       int n)
{
    float wx[MAX_WAYPOINTS];
    float wz[MAX_WAYPOINTS];
    float tt = t;
    int count = plan_path(value_at(v, P_X, t), value_at(v, P_Z, t), x, z, obs, n, wx, wz, MAX_WAYPOINTS);
    int i;

    for (i = 0; i < count; i++)
    {
        float dx = wx[i] - value_at(v, P_X, tt);
        float dz = wz[i] - value_at(v, P_Z, tt);
        bool first = (i == 0);
        bool last = (i == count - 1);
        int e;
        if (dx * dx + dz * dz > 1e-4f)
        {
            if (first && from_rest)
            {
                // Turn towards the way to go, then set off.
                e = (last && to_rest) ? EASE_WALK_BOTH : EASE_WALK_START;
                tt += fmaxf(0.2f, turn_to(v, tt, 0.45f, yaw_of(dx, dz)) - 0.35f);
            }
            else
            {
                e = (last && to_rest) ? EASE_WALK : EASE_LINEAR;
                turn_to(v, first ? tt : tt - 0.2f, 0.4f, yaw_of(dx, dz));
            }
            {
                float end = walk_to(v, tt, wx[i], wz[i], speed, e);
                tt = last ? end : end - fminf(0.3f, 0.35f * (end - tt));
            }
        }
    }
    return tt;
}

/* Clear of the stray logs (and their room for the feet). */
static bool clear_of_strays(float x, float z, const obstacle* obs, int n)
{
    bool clear = true;
    int i;

    // Obstacle 0 is the ring.
    for (i = 1; i < n; i++)
    {
        float dx = x - obs[i].x;
        float dz = z - obs[i].z;
        if (dx * dx + dz * dz < obs[i].r * obs[i].r)
        {
            clear = false;
        }
    }
    return clear;
}

/* Somewhere to stand by the ring, if that one has a log lying on it: the other side, or a little along. */
static float clear_stand_x(float x, const obstacle* obs, int n)
{
    const float cands[4] = { x, -x, 0.45f, -0.45f };
    float best = x;
    bool found = false;
    int i;

    for (i = 0; i < 4 && !found; i++)
    {
        if (clear_of_strays(cands[i], STAND_Z, obs, n))
        {
            best = cands[i];
            found = true;
        }
    }
    return best;
}

/* Somewhere to stand to pick a log up: outside the stones, on the shore and in view of the walk. */
static bool can_stand(vec3 p)
{
    float dx = p.x - PIT_X;
    float dz = p.z - PIT_Z;

    return dx * dx + dz * dz > PICK_CLEAR * PICK_CLEAR && ground_at(p.x, p.z) > -0.12f && fabsf(p.x) < 3.2f && p.z < 2.6f;
}

// ----------------------------------------------------------------- scripts

static float script_place_logs(visitor* v, float t)
{
    float s = v->look.scale;

    // Bend over and swing the logs in.
    keys(v, P_SPINE_PITCH, t, 1.0f, 1.12f);
    keys(v, P_DROP, t, 1.0f, 0.17f * s);
    keys(v, P_HEAD_PITCH, t, 1.0f, -0.15f);
    hand_to(v, 0, t, 1.0f, v3(-0.20f, 0.66f, 0.85f), 1.0f, EASE_SMOOTH);
    hand_to(v, 1, t, 1.0f, v3(0.20f, 0.66f, 0.85f), 1.0f, EASE_SMOOTH);
    face(v, t, 0.6f, -0.3f, -0.3f, 0.8f, 0.8f, -0.2f, 0.0f);
    t += 1.0f;
    event_at(v, t, EV_RELEASE_LOGS);
    keys(v, P_HOLD, t, 0.35f, 0.0f);
    hand_to(v, 0, t, 0.25f, v3(-0.22f, 0.72f, 0.95f), 1.0f, EASE_SNAP);
    hand_to(v, 1, t, 0.25f, v3(0.22f, 0.72f, 0.95f), 1.0f, EASE_SNAP);
    palm(v, 0, t, 0.5f, 0.0f, 0.0f);
    palm(v, 1, t, 0.5f, 0.0f, 0.0f);
    t += 0.45f;

    // Straighten up and dust off the hands.
    keys(v, P_SPINE_PITCH, t, 0.9f, v->look.hunch);
    keys(v, P_DROP, t, 0.9f, 0.0f);
    keys(v, P_HEAD_PITCH, t, 0.9f, 0.0f);
    face(v, t, 0.6f, 0.0f, 0.0f, 1.0f, 1.0f, 0.15f, 0.0f);
    hand_to(v, 0, t, 0.9f, v3(-0.10f, 1.12f, 0.30f), 1.0f, EASE_SMOOTH);
    hand_to(v, 1, t, 0.9f, v3(0.10f, 1.12f, 0.30f), 1.0f, EASE_SMOOTH);
    keys(v, P_FIST_R, t + 0.4f, 0.4f, -0.7f);
    keys(v, P_FIST_L, t + 0.4f, 0.4f, -0.7f);
    t += 0.95f;
    keys(v, P_HAND_R_X, t, 0.10f, -0.02f * s);
    keys(v, P_HAND_L_X, t, 0.10f, 0.02f * s);
    event_at(v, t + 0.09f, EV_CLAP);
    keys(v, P_HAND_R_X, t + 0.12f, 0.12f, -0.10f * s);
    keys(v, P_HAND_L_X, t + 0.12f, 0.12f, 0.10f * s);
    keys(v, P_HAND_R_X, t + 0.26f, 0.10f, -0.02f * s);
    keys(v, P_HAND_L_X, t + 0.26f, 0.10f, 0.02f * s);
    event_at(v, t + 0.35f, EV_CLAP);
    keys(v, P_HAND_R_X, t + 0.38f, 0.12f, -0.10f * s);
    keys(v, P_HAND_L_X, t + 0.38f, 0.12f, 0.10f * s);
    t += 0.55f;
    hand_weight(v, 0, t, 0.5f, 0.0f);
    hand_weight(v, 1, t, 0.5f, 0.0f);
    keys(v, P_FIST_R, t, 0.5f, 0.0f);
    keys(v, P_FIST_L, t, 0.5f, 0.0f);
    t += 0.4f;
    return t;
}

static float script_look_at_fire(visitor* v, float t)
{
    // No logs this time: hands on hips, a nod at the fire.
    hand_to(v, 0, t, 0.6f, v3(-0.21f, 0.98f, 0.02f), 1.0f, EASE_SMOOTH);
    hand_to(v, 1, t, 0.6f, v3(0.21f, 0.98f, 0.02f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 0.6f, -0.45f, -0.45f);
    palm(v, 1, t, 0.6f, -0.45f, -0.45f);
    keys(v, P_HEAD_PITCH, t + 0.4f, 0.3f, 0.25f);
    keys(v, P_HEAD_PITCH, t + 0.8f, 0.3f, 0.0f);
    t += 1.6f;
    hand_weight(v, 0, t, 0.5f, 0.0f);
    hand_weight(v, 1, t, 0.5f, 0.0f);
    palm(v, 0, t, 0.5f, 0.0f, 0.0f);
    palm(v, 1, t, 0.5f, 0.0f, 0.0f);
    return t + 0.3f;
}

/*
 * Fetch a log lying outside the ring: notice it, walk round to it, crouch
 * and take it by the ends, stand up with it on the forearms, carry it back
 * to the ring and toss it in. Returns when that is done, or t if there is
 * nowhere to stand to reach it.
 */
static float script_fetch(visitor* v, float t, const stray_log* sl, const obstacle* obs, int n_obs)
{
    float s = v->look.scale;
    float speed = v->look.walk_speed * 0.9f;
    vec3 c = (sl->a + sl->b) * 0.5f;
    vec3 along = v3(sl->b.x - sl->a.x, 0.0f, sl->b.z - sl->a.z);
    float half = 0.5f * length(sl->b - sl->a);
    vec3 facings[3];
    int n_facings = 2;
    vec3 facing = v3(0.0f, 0.0f, 1.0f);
    vec3 stand = c;
    float tt = t;
    bool ok = false;
    int f;

    along = (dot(along, along) > 1e-6f) ? normalize(along) : v3(1.0f, 0.0f, 0.0f);
    // Square on to it, on the far side from the fire if there is room there,
    // else the near side. A short piece against the stones, pointing at the
    // fire, leaves no room either side: face the fire over it.
    facings[0] = v3(-along.z, 0.0f, along.x);
    if (dot(facings[0], v3(PIT_X - c.x, 0.0f, PIT_Z - c.z)) < 0.0f)
    {
        facings[0] = -facings[0];
    }
    facings[1] = -facings[0];
    if (half < 0.18f)
    {
        vec3 in = v3(PIT_X - c.x, 0.0f, PIT_Z - c.z);
        if (dot(in, in) > 1e-6f)
        {
            facings[2] = normalize(in);
            n_facings = 3;
        }
    }
    for (f = 0; f < n_facings && !ok; f++)
    {
        facing = facings[f];
        stand = c - facing * (0.40f * s);
        ok = can_stand(stand);
    }
    if (ok)
    {
        float yaw = yaw_of(facing.x, facing.z);
        vec3 left = v3(cosf(yaw), 0.0f, -sinf(yaw));
        vec3 root = v3(stand.x, ground_at(stand.x, stand.z), stand.z);
        vec3 ends[2];
        vec3 grip[2];
        float inset = fminf(0.09f, 0.3f * half);
        // A hand's width apart at least: a short piece is held between the palms.
        float reach_out = fmaxf(half - inset, 0.07f);
        bool across = fabsf(dot(along, left)) > 0.7f;
        float low;
        vec3 out;
        vec3 toss;
        int h;

        // The right hand (on the figure's right, -left) takes the end on that side.
        if (dot(sl->a - root, left) < dot(sl->b - root, left))
        {
            ends[0] = sl->a;
            ends[1] = sl->b;
        }
        else
        {
            ends[0] = sl->b;
            ends[1] = sl->a;
        }
        // Hands on top of it, in from the ends (or either side of one lying
        // end on), as visitor_carried_logs holds it with P_GRIP.
        for (h = 0; h < 2; h++)
        {
            vec3 e = across ? c + normalize(ends[h] - c) * reach_out : c + left * ((h == 0) ? -reach_out : reach_out);
            vec3 wrist = e + v3(0.0f, 0.9f * sl->radius + 0.03f, 0.0f) - facing * (0.5f * sl->radius);
            vec3 rel = wrist - root;
            grip[h] = v3(dot(rel, left), rel.y, dot(rel, facing)) * (1.0f / s);
        }
        // Lower down, a deeper crouch.
        low = saturatef((0.52f - 0.5f * (grip[0].y + grip[1].y)) / 0.3f);

        // A look at it first.
        {
            float bearing = yaw_of(stand.x - value_at(v, P_X, tt), stand.z - value_at(v, P_Z, tt));
            float rel = clampf(wrap_angle(bearing - value_at(v, P_YAW, tt)), -0.9f, 0.9f);
            keys(v, P_HEAD_YAW, tt, 0.35f, rel);
            keys(v, P_HEAD_PITCH, tt, 0.35f, 0.2f);
            tt += 0.6f;
            keys(v, P_HEAD_YAW, tt, 0.5f, 0.0f);
            keys(v, P_HEAD_PITCH, tt, 0.5f, 0.0f);
        }
        tt = walk_path(v, tt, stand.x, stand.z, speed, true, true, obs, n_obs);
        tt += fmaxf(0.3f, turn_to(v, tt - 0.3f, 0.6f, yaw) - 0.45f);
        keys(v, P_HEAD_PITCH, tt - 0.6f, 0.6f, 0.3f);

        // Crouch and take hold of it. For one on the ground, a deep squat and
        // the back near level: the 3D figures bend the lower spine only part
        // of the way, and anything less left the hands 20-30 cm short.
        // Shorter arms for the height of the shoulders (the women's figure)
        // need lower still.
        {
            const avatar_dims* dm = &v->look.dims;
            float high = (dm->hip_height + dm->chest_up + dm->shoulder_up - dm->upper_arm - dm->forearm) / s;
            float extra = clampf((high - 0.85f) * 2.0f, 0.0f, 0.12f) * low;
            keys(v, P_DROP, tt, 0.9f, (0.20f + 0.36f * low + extra) * s);
        }
        keys(v, P_SPINE_PITCH, tt, 0.9f, 0.95f + 0.55f * low);
        keys(v, P_HEAD_PITCH, tt, 0.9f, 0.1f);
        hand_to(v, 0, tt + 0.1f, 0.8f, grip[0], 1.0f, EASE_SMOOTH);
        hand_to(v, 1, tt + 0.1f, 0.8f, grip[1], 1.0f, EASE_SMOOTH);
        palm(v, 0, tt + 0.1f, 0.8f, -0.7f, 0.25f);
        palm(v, 1, tt + 0.1f, 0.8f, -0.7f, 0.25f);
        keys(v, P_FIST_R, tt + 0.1f, 0.6f, -0.4f);
        keys(v, P_FIST_L, tt + 0.1f, 0.6f, -0.4f);
        face(v, tt, 0.6f, -0.2f, -0.2f, 0.9f, 0.9f, 0.0f, 0.0f);
        tt += 1.0f + v->quirk[Q_HAND_LAG];
        keys(v, P_FIST_R, tt, 0.15f, 0.55f);
        keys(v, P_FIST_L, tt, 0.15f, 0.55f);
        tt += 0.15f;
        // In the hands by the time the world hands it over.
        key(v, P_GRIP, tt - 0.02f, 0.001f, 1.0f, EASE_LINEAR);
        event_arg(v, tt, EV_PICK_UP, sl->id);
        tt += 0.1f;

        // Up, the log rolling onto the forearms.
        keys(v, P_DROP, tt, 1.0f, 0.0f);
        keys(v, P_SPINE_PITCH, tt, 1.0f, v->look.hunch);
        keys(v, P_HEAD_PITCH, tt, 1.0f, 0.0f);
        keys(v, P_HOLD, tt, 0.8f, 1.0f);
        keys(v, P_GRIP, tt + 0.2f, 0.8f, 0.0f);
        hand_to(v, 0, tt, 1.0f, v3(-0.21f, 1.0f, 0.30f), 1.0f, EASE_SMOOTH);
        hand_to(v, 1, tt, 1.0f, v3(0.21f, 1.0f, 0.30f), 1.0f, EASE_SMOOTH);
        palm(v, 0, tt, 1.0f, 0.85f, 0.0f);
        palm(v, 1, tt, 1.0f, 0.85f, 0.0f);
        keys(v, P_FIST_R, tt + 0.3f, 0.5f, 0.0f);
        keys(v, P_FIST_L, tt + 0.3f, 0.5f, 0.0f);
        face(v, tt + 0.5f, 0.6f, 0.0f, 0.0f, 1.0f, 1.0f, 0.1f, 0.0f);
        tt += 1.1f;

        // Back to the ring, the near side, and in it goes.
        out = normalize(v3(stand.x - PIT_X, 0.0f, stand.z - PIT_Z));
        toss = v3(PIT_X, 0.0f, PIT_Z) + out * (STAND_Z - PIT_Z);
        tt = walk_path(v, tt, toss.x, toss.z, speed, true, true, obs, n_obs);
        tt += fmaxf(0.3f, turn_to(v, tt - 0.3f, 0.6f, yaw_of(-out.x, -out.z)) - 0.45f);
        keys(v, P_SPINE_PITCH, tt, 0.7f, 0.75f);
        keys(v, P_DROP, tt, 0.7f, 0.08f * s);
        keys(v, P_HEAD_PITCH, tt, 0.7f, -0.1f);
        hand_to(v, 0, tt, 0.7f, v3(-0.19f, 0.80f, 0.72f), 1.0f, EASE_SMOOTH);
        hand_to(v, 1, tt, 0.7f, v3(0.19f, 0.80f, 0.72f), 1.0f, EASE_SMOOTH);
        tt += 0.7f;
        event_at(v, tt, EV_RELEASE_LOGS);
        keys(v, P_HOLD, tt, 0.35f, 0.0f);
        hand_to(v, 0, tt, 0.25f, v3(-0.21f, 0.86f, 0.86f), 1.0f, EASE_SNAP);
        hand_to(v, 1, tt, 0.25f, v3(0.21f, 0.86f, 0.86f), 1.0f, EASE_SNAP);
        palm(v, 0, tt, 0.4f, 0.0f, 0.0f);
        palm(v, 1, tt, 0.4f, 0.0f, 0.0f);
        tt += 0.4f;
        keys(v, P_SPINE_PITCH, tt, 0.8f, v->look.hunch);
        keys(v, P_DROP, tt, 0.8f, 0.0f);
        keys(v, P_HEAD_PITCH, tt, 0.8f, 0.0f);
        hand_weight(v, 0, tt, 0.6f, 0.0f);
        hand_weight(v, 1, tt, 0.6f, 0.0f);
        tt += 0.8f;
    }
    return tt;
}

static float gag_none(visitor* v, float t)
{
    turn_around(v, t, 0.8f, -v->side);
    t += 0.9f;
    // Wipe the brow: hot work. Elbow out, forearm across the forehead, the
    // hand following it over the far temple. (Higher up, the arm went over
    // the top of the head and the raised hand read as a wave.)
    hand_to(v, 0, t, 0.6f, v3(0.06f, 1.65f, 0.08f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 0.6f, -0.6f, -0.15f);
    keys(v, P_ELBOW_UP_R, t, 0.5f, 1.0f);
    face(v, t, 0.5f, 0.3f, 0.3f, 0.55f, 0.55f, 0.25f, 0.0f);
    t += 0.55f;
    keys(v, P_HAND_R_X, t, 0.45f, -0.10f * v->look.scale);
    keys(v, P_HEAD_PITCH, t, 0.45f, -0.1f);
    t += 0.5f;
    hand_weight(v, 0, t, 0.5f, 0.0f);
    palm(v, 0, t, 0.5f, 0.0f, 0.0f);
    keys(v, P_ELBOW_UP_R, t, 0.5f, 0.0f);
    keys(v, P_HEAD_PITCH, t, 0.4f, 0.0f);
    face(v, t, 0.5f, 0.0f, 0.0f, 1.0f, 1.0f, 0.4f, 0.0f);
    return t + 0.8f;
}

static float gag_fart(visitor* v, float t)
{
    float s = v->look.scale;

    turn_around(v, t, 0.8f, -v->side);
    t += 0.9f;
    // A small bend, hands braced on the thighs, and a strained face.
    keys(v, P_SPINE_PITCH, t, 0.4f, 0.32f);
    keys(v, P_DROP, t, 0.4f, 0.08f * s);
    hand_to(v, 0, t, 0.4f, v3(-0.15f, 0.72f, 0.20f), 1.0f, EASE_SMOOTH);
    hand_to(v, 1, t, 0.4f, v3(0.15f, 0.72f, 0.20f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 0.4f, -0.9f, -0.3f);
    palm(v, 1, t, 0.4f, -0.9f, -0.3f);
    face(v, t, 0.3f, -0.7f, -0.7f, 0.3f, 0.3f, -0.4f, 0.0f);
    t += 0.7f;
    event_at(v, t, EV_FART);
    t += 0.5f;
    // Relief.
    keys(v, P_SPINE_PITCH, t, 0.5f, v->look.hunch);
    keys(v, P_DROP, t, 0.5f, 0.0f);
    hand_weight(v, 0, t, 0.5f, 0.0f);
    hand_weight(v, 1, t, 0.5f, 0.0f);
    palm(v, 0, t, 0.5f, 0.0f, 0.0f);
    palm(v, 1, t, 0.5f, 0.0f, 0.0f);
    face(v, t, 0.4f, 0.3f, 0.3f, 0.15f, 0.15f, 0.7f, 0.0f);
    t += 1.0f;
    // The gas reaches the fire.
    event_at(v, t, EV_FLARE);
    keys(v, P_HEAD_YAW, t + 0.05f, 0.3f, 1.3f);
    keys(v, P_HEAD_PITCH, t + 0.05f, 0.3f, 0.1f);
    face(v, t + 0.05f, 0.15f, 1.0f, 1.0f, 1.3f, 1.3f, 0.0f, 0.8f);
    t += 1.1f;
    // Back to the viewer: perplexed shrug.
    keys(v, P_HEAD_YAW, t, 0.35f, 0.0f);
    keys(v, P_HEAD_PITCH, t, 0.35f, 0.0f);
    keys(v, P_LOOK_CAM, t, 0.4f, 1.0f);
    keys(v, P_PUPIL_CAM, t, 0.3f, 1.0f);
    keys(v, P_HEAD_ROLL, t, 0.5f, 0.18f);
    face(v, t, 0.4f, 1.0f, -0.3f, 1.1f, 0.8f, -0.2f, 0.0f);
    hand_to(v, 0, t, 0.5f, v3(-0.36f, 1.0f, 0.24f), 1.0f, EASE_SMOOTH);
    hand_to(v, 1, t, 0.5f, v3(0.36f, 1.0f, 0.24f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 0.5f, 1.0f, -0.2f);
    palm(v, 1, t, 0.5f, 1.0f, -0.2f);
    keys(v, P_FIST_R, t, 0.4f, -0.5f);
    keys(v, P_FIST_L, t, 0.4f, -0.5f);
    keys(v, P_SHRUG, t, 0.4f, 1.0f);
    t += 1.6f;
    // Fan the air.
    keys(v, P_SHRUG, t, 0.3f, 0.0f);
    hand_weight(v, 0, t, 0.4f, 0.0f);
    palm(v, 0, t, 0.4f, 0.0f, 0.0f);
    keys(v, P_FIST_R, t, 0.4f, 0.0f);
    hand_to(v, 1, t, 0.4f, v3(0.04f, 1.56f, 0.30f), 1.0f, EASE_SMOOTH);
    palm(v, 1, t, 0.4f, -0.4f, 0.0f);
    keys(v, P_FIST_L, t, 0.3f, -0.8f);
    keys(v, P_FAN, t + 0.3f, 0.2f, 1.0f);
    keys(v, P_BLUSH, t, 0.6f, 0.7f);
    face(v, t, 0.4f, 0.5f, 0.5f, 0.9f, 0.9f, 0.35f, 0.0f);
    t += 1.8f;
    keys(v, P_FAN, t, 0.2f, 0.0f);
    keys(v, P_FIST_L, t, 0.4f, 0.0f);
    hand_weight(v, 1, t, 0.4f, 0.0f);
    palm(v, 1, t, 0.4f, 0.0f, 0.0f);
    keys(v, P_LOOK_CAM, t, 0.6f, 0.0f);
    keys(v, P_HEAD_ROLL, t, 0.6f, 0.0f);
    return t + 0.4f;
}

static float gag_scratch(visitor* v, float t)
{
    turn_around(v, t, 0.8f, -v->side);
    t += 0.9f;
    // The crotch is at the end of a straight arm: hunch and drop the
    // shoulders to get there.
    hand_to(v, 0, t, 0.5f, v3(-0.04f, 0.78f, 0.12f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 0.5f, -0.5f, 0.2f);
    keys(v, P_SPINE_PITCH, t, 0.5f, 0.2f);
    keys(v, P_SHRUG, t, 0.5f, -0.6f);
    keys(v, P_HEAD_PITCH, t, 0.5f, -0.14f);
    keys(v, P_HEAD_ROLL, t, 0.5f, 0.1f);
    face(v, t, 0.5f, 0.2f, 0.2f, 0.4f, 0.4f, 0.35f, 0.0f);
    t += 0.5f;
    keys(v, P_SCRATCH, t, 0.15f, 1.0f);
    t += 2.3f;
    // Notices the viewer. Freezes.
    keys(v, P_SCRATCH, t, 0.1f, 0.0f);
    keys(v, P_LOOK_CAM, t, 0.25f, 1.0f);
    keys(v, P_PUPIL_CAM, t, 0.2f, 1.0f);
    keys(v, P_HEAD_PITCH, t, 0.25f, 0.0f);
    keys(v, P_HEAD_ROLL, t, 0.25f, 0.0f);
    face(v, t, 0.2f, 1.0f, 1.0f, 1.3f, 1.3f, 0.0f, 0.35f);
    keys(v, P_BLUSH, t, 0.8f, 1.0f);
    t += 1.3f;
    // Slowly takes the hand away, grins awkwardly, waves.
    hand_weight(v, 0, t, 1.2f, 0.0f);
    palm(v, 0, t, 1.2f, 0.0f, 0.0f);
    keys(v, P_SPINE_PITCH, t, 1.0f, v->look.hunch);
    keys(v, P_SHRUG, t, 1.0f, 0.0f);
    face(v, t, 0.8f, 0.7f, 0.7f, 1.1f, 1.1f, 0.55f, 0.0f);
    t += 1.1f;
    hand_to(v, 1, t, 0.4f, v3(0.33f, 1.46f, 0.14f), 1.0f, EASE_SMOOTH);
    palm(v, 1, t, 0.4f, 0.7f, -0.1f);
    keys(v, P_FIST_L, t, 0.4f, -0.8f);
    keys(v, P_WAVE, t + 0.3f, 0.2f, 1.0f);
    t += 1.5f;
    keys(v, P_WAVE, t, 0.2f, 0.0f);
    hand_weight(v, 1, t, 0.4f, 0.0f);
    palm(v, 1, t, 0.4f, 0.0f, 0.0f);
    keys(v, P_FIST_L, t, 0.4f, 0.0f);
    return t + 0.3f;
}

static float gag_stare(visitor* v, float t)
{
    const avatar_dims* d = &v->look.dims;
    float s = v->look.scale;
    // Low enough to get the whole face under the top of the screen.
    float eye_h = d->hip_height + d->chest_up + d->neck_len + d->head_up;
    float drop = 0.34f * s + fmaxf(0.0f, eye_h - 1.58f * s);

    turn_around(v, t, 0.8f, -v->side);
    keys(v, P_LOOK_CAM, t + 0.3f, 0.6f, 1.0f);
    keys(v, P_PUPIL_CAM, t + 0.3f, 0.4f, 1.0f);
    t += 0.9f;
    face(v, t, 0.4f, 1.0f, -0.4f, 1.15f, 0.7f, -0.1f, 0.0f);
    keys(v, P_HEAD_ROLL, t, 0.5f, 0.22f);
    t += 1.5f;

    // Walk right up to the screen.
    keys(v, P_HEAD_ROLL, t, 0.6f, 0.05f);
    face(v, t, 0.6f, 0.4f, 0.4f, 1.0f, 1.0f, 0.0f, 0.0f);
    t = walk_to(v, t, 0.0f, STARE_Z, 0.8f, EASE_WALK);

    // Crouch to peer in, squinting.
    keys(v, P_SPINE_PITCH, t - 0.3f, 0.8f, 0.45f);
    keys(v, P_DROP, t - 0.3f, 0.8f, drop);
    face(v, t, 0.7f, -0.5f, -0.5f, 0.55f, 0.55f, -0.1f, 0.0f);
    t += 1.3f;

    // Tap, tap on the glass.
    {
        float reach = (GLASS_Z - STARE_Z) / s;
        float y = 1.02f / s;
        hand_to(v, 0, t, 0.5f, v3(-0.07f, y, reach - 0.1f), 1.0f, EASE_SMOOTH);
        palm(v, 0, t, 0.5f, -0.9f, 0.0f);
        keys(v, P_FIST_R, t, 0.4f, 1.0f);
        t += 0.55f;
        keys(v, P_HAND_R_Z, t, 0.10f, reach * s);
        keys(v, P_HAND_R_Z, t + 0.12f, 0.14f, (reach - 0.09f) * s);
        keys(v, P_HAND_R_Z, t + 0.30f, 0.10f, reach * s);
        keys(v, P_HAND_R_Z, t + 0.42f, 0.16f, (reach - 0.1f) * s);
        t += 0.8f;
    }
    face(v, t, 0.3f, 1.0f, 0.6f, 1.0f, 1.0f, 0.0f, 0.3f);
    keys(v, P_HEAD_ROLL, t, 0.4f, -0.2f);
    hand_weight(v, 0, t, 0.5f, 0.0f);
    palm(v, 0, t, 0.5f, 0.0f, 0.0f);
    keys(v, P_FIST_R, t, 0.5f, 0.0f);
    t += 1.0f;

    // Shrug, stand up, give up.
    hand_to(v, 0, t, 0.3f, v3(-0.32f, 1.0f, 0.25f), 1.0f, EASE_SMOOTH);
    hand_to(v, 1, t, 0.3f, v3(0.32f, 1.0f, 0.25f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 0.3f, 1.0f, -0.2f);
    palm(v, 1, t, 0.3f, 1.0f, -0.2f);
    keys(v, P_FIST_R, t, 0.3f, -0.5f);
    keys(v, P_FIST_L, t, 0.3f, -0.5f);
    keys(v, P_SHRUG, t, 0.3f, 1.0f);
    keys(v, P_SHRUG, t + 0.6f, 0.3f, 0.0f);
    hand_weight(v, 0, t + 0.6f, 0.4f, 0.0f);
    hand_weight(v, 1, t + 0.6f, 0.4f, 0.0f);
    palm(v, 0, t + 0.6f, 0.4f, 0.0f, 0.0f);
    palm(v, 1, t + 0.6f, 0.4f, 0.0f, 0.0f);
    keys(v, P_FIST_R, t + 0.6f, 0.4f, 0.0f);
    keys(v, P_FIST_L, t + 0.6f, 0.4f, 0.0f);
    keys(v, P_SPINE_PITCH, t + 0.5f, 0.7f, v->look.hunch);
    keys(v, P_DROP, t + 0.5f, 0.7f, 0.0f);
    face(v, t + 0.5f, 0.5f, 0.3f, 0.3f, 1.0f, 1.0f, -0.2f, 0.0f);
    keys(v, P_HEAD_ROLL, t + 0.5f, 0.5f, 0.0f);
    keys(v, P_LOOK_CAM, t + 0.9f, 0.5f, 0.3f);
    return t + 1.3f;
}

static float gag_warm_butt(visitor* v, float t)
{
    float x = value_at(v, P_X, t);

    turn_around(v, t, 0.8f, -v->side);
    t += 0.9f;
    // Back up to the fire, hands on the backside.
    walk_to(v, t, x, 0.86f, 0.35f, EASE_SMOOTH);
    hand_to(v, 0, t, 0.6f, v3(-0.10f, 0.90f, -0.17f), 1.0f, EASE_SMOOTH);
    hand_to(v, 1, t, 0.6f, v3(0.10f, 0.90f, -0.17f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 0.6f, 0.8f, -0.3f);
    palm(v, 1, t, 0.6f, 0.8f, -0.3f);
    t += 0.7f;
    keys(v, P_TIPTOE, t, 0.5f, 1.0f);
    keys(v, P_HEAD_PITCH, t, 0.6f, -0.25f);
    face(v, t, 0.6f, 0.35f, 0.35f, 0.0f, 0.0f, 0.8f, 0.0f);
    t += 2.4f;
    event_at(v, t, EV_SMOKE_BUTT);
    t += 1.1f;
    // It's on fire!
    face(v, t, 0.12f, 1.0f, 1.0f, 1.3f, 1.3f, -0.2f, 1.0f);
    keys(v, P_HEAD_PITCH, t, 0.15f, 0.3f);
    keys(v, P_HEAD_YAW, t, 0.15f, 1.1f);
    keys(v, P_TIPTOE, t, 0.1f, 0.0f);
    key(v, P_DROP, t, 0.12f, -0.10f, EASE_SNAP);
    keys(v, P_DROP, t + 0.12f, 0.2f, 0.0f);
    keys(v, P_PAT, t + 0.1f, 0.1f, 1.0f);
    keys(v, P_HEAD_YAW, t + 0.35f, 0.2f, 0.0f);
    keys(v, P_HEAD_PITCH, t + 0.35f, 0.2f, 0.0f);
    keys(v, P_LOOK_CAM, t + 0.35f, 0.2f, 1.0f);
    t += 0.5f;
    keys(v, P_SPEED, t, 0.2f, 1.35f);
    return t;
}

static float gag_stretch(visitor* v, float t)
{
    turn_around(v, t, 0.8f, -v->side);
    t += 0.9f;
    // Arms up past the ears with the fingers spread, up on the toes, a
    // lean to one side and then the other.
    hand_to(v, 0, t, 1.0f, v3(-0.07f, 2.12f, 0.02f), 1.0f, EASE_SMOOTH);
    hand_to(v, 1, t, 1.0f, v3(0.07f, 2.12f, 0.02f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 1.0f, 0.5f, -0.35f);
    palm(v, 1, t, 1.0f, 0.5f, -0.35f);
    keys(v, P_FIST_R, t + 0.3f, 0.6f, -0.8f);
    keys(v, P_FIST_L, t + 0.3f, 0.6f, -0.8f);
    keys(v, P_SPINE_PITCH, t, 0.9f, -0.12f);
    keys(v, P_HEAD_PITCH, t, 0.9f, -0.22f);
    keys(v, P_TIPTOE, t + 0.4f, 0.6f, 0.35f);
    face(v, t, 0.9f, 0.6f, 0.6f, 0.08f, 0.08f, 0.0f, 1.0f);
    keys(v, P_SPINE_ROLL, t + 1.0f, 0.6f, 0.13f);
    keys(v, P_HEAD_ROLL, t + 1.0f, 0.6f, 0.08f);
    keys(v, P_SPINE_ROLL, t + 1.6f, 0.7f, -0.10f);
    keys(v, P_HEAD_ROLL, t + 1.6f, 0.7f, -0.06f);
    keys(v, P_SPINE_ROLL, t + 2.3f, 0.5f, 0.0f);
    keys(v, P_HEAD_ROLL, t + 2.3f, 0.5f, 0.0f);
    t += 2.6f;
    hand_weight(v, 0, t, 0.8f, 0.0f);
    hand_weight(v, 1, t, 0.8f, 0.0f);
    palm(v, 0, t, 0.8f, 0.0f, 0.0f);
    palm(v, 1, t, 0.8f, 0.0f, 0.0f);
    keys(v, P_FIST_R, t, 0.6f, 0.0f);
    keys(v, P_FIST_L, t, 0.6f, 0.0f);
    keys(v, P_TIPTOE, t, 0.5f, 0.0f);
    keys(v, P_SPINE_PITCH, t, 0.8f, v->look.hunch);
    keys(v, P_HEAD_PITCH, t, 0.8f, 0.0f);
    face(v, t, 0.6f, 0.0f, 0.0f, 0.7f, 0.7f, 0.2f, 0.0f);
    t += 0.9f;
    // Scratch the head.
    // Palm turned down onto the crown: turned the other way the hand stood
    // up above the head and the fingers curled at thin air.
    hand_to(v, 0, t, 0.7f, v3(-0.05f, 1.80f, -0.02f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 0.7f, 0.6f, 0.4f);
    keys(v, P_SCRATCH, t + 0.6f, 0.1f, 1.0f);
    t += 1.7f;
    keys(v, P_SCRATCH, t, 0.1f, 0.0f);
    hand_weight(v, 0, t, 0.5f, 0.0f);
    palm(v, 0, t, 0.5f, 0.0f, 0.0f);
    keys(v, P_LOOK_CAM, t, 0.5f, 1.0f);
    keys(v, P_PUPIL_CAM, t, 0.4f, 1.0f);
    face(v, t, 0.5f, 0.3f, 0.3f, 1.0f, 1.0f, 0.45f, 0.0f);
    keys(v, P_HEAD_PITCH, t + 0.5f, 0.25f, 0.18f);
    keys(v, P_HEAD_PITCH, t + 0.8f, 0.3f, 0.0f);
    t += 1.3f;
    keys(v, P_LOOK_CAM, t, 0.5f, 0.0f);
    return t + 0.2f;
}

static float gag_kiss(visitor* v, float t)
{
    turn_around(v, t, 0.8f, -v->side);
    keys(v, P_LOOK_CAM, t + 0.3f, 0.6f, 1.0f);
    keys(v, P_PUPIL_CAM, t + 0.3f, 0.4f, 1.0f);
    t += 0.9f;
    // Hand on the hip, hip out.
    hand_to(v, 1, t, 0.5f, v3(0.19f, 0.99f, 0.0f), 1.0f, EASE_SMOOTH);
    palm(v, 1, t, 0.5f, -0.45f, -0.45f);
    keys(v, P_HIP_SWAY, t, 0.6f, 1.0f);
    keys(v, P_HEAD_ROLL, t, 0.6f, 0.16f);
    face(v, t, 0.5f, 0.35f, 0.35f, 0.95f, 0.95f, 0.6f, 0.0f);
    t += 1.3f;
    // Wink.
    keys(v, P_EYE_R, t, 0.1f, 0.0f);
    keys(v, P_EYE_R, t + 0.4f, 0.12f, 0.95f);
    t += 0.8f;
    // Blow a kiss.
    // Fingertips on the lips, palm towards the face.
    hand_to(v, 0, t, 0.45f, v3(-0.01f, 1.50f, 0.12f), 1.0f, EASE_SMOOTH);
    palm(v, 0, t, 0.45f, 0.8f, 0.2f);
    keys(v, P_ELBOW_UP_R, t, 0.45f, -1.0f);
    face(v, t, 0.3f, 0.35f, 0.35f, 0.6f, 0.6f, 0.0f, 0.05f);
    keys(v, P_PUCKER, t, 0.3f, 1.0f);
    t += 0.6f;
    hand_to(v, 0, t, 0.35f, v3(-0.24f, 1.50f, 0.50f), 1.0f, EASE_SNAP);
    palm(v, 0, t, 0.35f, 0.9f, -0.25f);
    keys(v, P_ELBOW_UP_R, t, 0.3f, 0.0f);
    keys(v, P_FIST_R, t, 0.25f, -1.0f);
    event_at(v, t + 0.12f, EV_KISS);
    face(v, t + 0.1f, 0.3f, 0.35f, 0.35f, 1.0f, 1.0f, 0.85f, 0.0f);
    keys(v, P_PUCKER, t + 0.1f, 0.25f, 0.0f);
    t += 1.1f;
    hand_weight(v, 0, t, 0.6f, 0.0f);
    hand_weight(v, 1, t, 0.6f, 0.0f);
    palm(v, 0, t, 0.6f, 0.0f, 0.0f);
    palm(v, 1, t, 0.6f, 0.0f, 0.0f);
    keys(v, P_FIST_R, t, 0.5f, 0.0f);
    keys(v, P_HIP_SWAY, t, 0.6f, 0.0f);
    keys(v, P_HEAD_ROLL, t, 0.6f, 0.0f);
    t += 0.4f;
    keys(v, P_LOOK_CAM, t, 0.8f, 0.0f);
    return t + 0.3f;
}

int visitor_pick_gag(int who, bool cheeky, int last_gag, rng_state* rng)
{
    // Weights per gag: none, fart, scratch, stare, warm butt, stretch, kiss.
    static const int WEIGHTS[WHO_COUNT][GAG_COUNT] =
    {
        { 1, 4, 4, 2, 2, 1, 0 },   // hank
        { 1, 2, 1, 3, 2, 3, 0 },   // dave
        { 2, 3, 1, 2, 1, 2, 0 },   // lumberjack
        { 1, 2, 0, 2, 3, 2, 0 },   // grandpa
        { 0, 0, 0, 2, 1, 2, 5 },   // lady red
        { 0, 0, 0, 2, 1, 2, 5 },   // lady blonde
        { 1, 0, 0, 3, 2, 3, 1 },   // lady pj
    };
    int w[GAG_COUNT];
    int total = 0;
    int pick = GAG_NONE;
    int r;
    int i;

    for (i = 0; i < GAG_COUNT; i++)
    {
        w[i] = WEIGHTS[(who >= 0 && who < WHO_COUNT) ? who : 0][i];
        if (!cheeky && (i == GAG_FART || i == GAG_SCRATCH))
        {
            w[i] = 0;
        }
        if (i == last_gag && w[i] > 1)
        {
            w[i] = 1;
        }
        total += w[i];
    }
    if (total > 0)
    {
        r = rng_int(rng, total);
        for (i = 0; i < GAG_COUNT; i++)
        {
            if (r >= 0 && r < w[i])
            {
                pick = i;
            }
            r -= w[i];
        }
    }
    return pick;
}

/*
 * The gag and the way out, from t. Walks round the obstacles (strays left
 * where they lie) on the way. Returns the time the visitor is off-screen.
 */
static float script_rest(visitor* v, float t, rng_state* rng, const obstacle* obs, int n_obs)
{
    float speed = v->look.walk_speed;
    float exit_side;
    float exit_x;
    float z_now;
    float z_exit;

    switch (v->gag)
    {
        case GAG_FART:
            t = gag_fart(v, t);
            break;
        case GAG_SCRATCH:
            t = gag_scratch(v, t);
            break;
        case GAG_STARE:
            t = gag_stare(v, t);
            break;
        case GAG_WARM_BUTT:
            t = gag_warm_butt(v, t);
            break;
        case GAG_STRETCH:
            t = gag_stretch(v, t);
            break;
        case GAG_KISS:
            t = gag_kiss(v, t);
            break;
        case GAG_NONE:
        default:
            t = gag_none(v, t);
            break;
    }

    // Leave: carry on along the shore, or go back the way they came.
    exit_side = (rng_float(rng) < 0.55f) ? -v->side : v->side;
    if (v->gag == GAG_SCRATCH || v->gag == GAG_WARM_BUTT)
    {
        speed *= (v->gag == GAG_WARM_BUTT) ? 2.4f : 1.3f;
    }
    z_now = value_at(v, P_Z, t);
    z_exit = (z_now > 2.0f) ? z_now : PATH_Z;
    exit_x = exit_side * (v->view_half * (CAM_Z - z_exit) + 1.0f);
    keys(v, P_LOOK_CAM, t + 0.2f, 0.4f, 0.0f);
    keys(v, P_PUPIL_CAM, t + 0.2f, 0.4f, 0.0f);
    t = walk_path(v, t, exit_x, z_exit, speed, true, false, obs, n_obs);
    return t;
}

/* The fewest keys left free in any track: how much more the script can take. */
static int keys_free(const visitor* v)
{
    int least = MAX_KEYS;
    int i;

    for (i = 0; i < P_COUNT; i++)
    {
        if (MAX_KEYS - v->tracks[i].count < least)
        {
            least = MAX_KEYS - v->tracks[i].count;
        }
    }
    return least;
}

bool visitor_tidy_due(const visitor* v)
{
    return v->active && v->tidy_due;
}

void visitor_tidy(visitor* v, const stray_log* strays, int stray_count, rng_state* rng)
{
    stray_log pending[MAX_STRAYS];
    stray_log left[MAX_STRAYS];       // the ones there is no reaching: walked round
    stray_log others[MAX_STRAYS];
    obstacle obs[MAX_OBSTACLES];
    int n_pending = 0;
    int n_left = 0;
    int n_obs;
    int fetched = 0;
    // Scripted on from now if the world took a moment to say (a log still rolling).
    float t = fmaxf(v->tidy_time, v->t);
    int i;
    int j;

    v->tidy_due = false;
    for (i = 0; i < stray_count && n_pending < MAX_STRAYS; i++)
    {
        pending[n_pending] = strays[i];
        n_pending++;
    }

    // Nearest first, from wherever the last one left them. Each fetch takes
    // up to some 25 keys a track (a long way round); the gag and the way out
    // need about as many again.
    while (n_pending > 0 && keys_free(v) >= 50 && v->event_count + 4 <= MAX_EVENTS)
    {
        float x = value_at(v, P_X, t);
        float z = value_at(v, P_Z, t);
        float best = 1e9f;
        int pick = 0;
        int n_others = 0;
        float t_done;
        for (i = 0; i < n_pending; i++)
        {
            vec3 c = (pending[i].a + pending[i].b) * 0.5f;
            float d = (c.x - x) * (c.x - x) + (c.z - z) * (c.z - z);
            if (d < best)
            {
                best = d;
                pick = i;
            }
        }
        for (i = 0; i < n_pending; i++)
        {
            if (i != pick)
            {
                others[n_others] = pending[i];
                n_others++;
            }
        }
        for (i = 0; i < n_left && n_others < MAX_STRAYS; i++)
        {
            others[n_others] = left[i];
            n_others++;
        }
        n_obs = route_obstacles(others, n_others, -1, obs);
        t_done = script_fetch(v, t, &pending[pick], obs, n_obs);
        if (t_done > t)
        {
            fetched++;
            t = t_done;
        }
        else
        {
            left[n_left] = pending[pick];
            n_left++;
        }
        for (j = pick; j < n_pending - 1; j++)
        {
            pending[j] = pending[j + 1];
        }
        n_pending--;
    }
    // Any not got to (out of script) stay where they are, to walk round.
    for (i = 0; i < n_pending && n_left < MAX_STRAYS; i++)
    {
        left[n_left] = pending[i];
        n_left++;
    }
    n_obs = route_obstacles(left, n_left, -1, obs);

    if (fetched > 0)
    {
        // Back to their spot by the fire for the rest.
        float x = clear_stand_x(v->stand_x, obs, n_obs);
        t = walk_path(v, t, x, STAND_Z, v->look.walk_speed, true, true, obs, n_obs);
        turn_to(v, t - 0.35f, 0.7f, (v->side < 0.0f) ? PI_F : -PI_F);
        t += 0.45f;
    }
    v->end_time = script_rest(v, t, rng, obs, n_obs);
}

void visitor_begin(visitor* v, int who, int gag, float side, int log_count, float view_half_slope, const stray_log* strays,
                   int stray_count, rng_state* rng)
{
    obstacle obs[MAX_OBSTACLES];
    int n_obs;
    float s;
    float x_edge;
    float t;
    float yaw_in;
    float speed;
    float stand_x;
    int i;

    memset(v, 0, sizeof(*v));
    v->who = who;
    v->gag = gag;
    v->side = (side < 0.0f) ? -1.0f : 1.0f;
    v->look = make_look(who, rng);
    s = v->look.scale;
    speed = v->look.walk_speed;
    v->glass_z = GLASS_Z;
    v->view_half = view_half_slope;
    n_obs = route_obstacles(strays, stray_count, -1, obs);

    // No two people move quite alike.
    v->quirk[Q_SEED] = rng_range(rng, 0.0f, 1000.0f);
    v->quirk[Q_ARM_SWING] = rng_range(rng, 0.75f, 1.2f);
    v->quirk[Q_ARM_ASYM] = rng_range(rng, -0.15f, 0.15f);
    v->quirk[Q_BREATH] = rng_range(rng, 3.6f, 4.8f);
    v->quirk[Q_SHIFT] = rng_range(rng, 6.0f, 11.0f);
    v->quirk[Q_ELBOW] = rng_range(rng, 0.14f, 0.30f);
    v->quirk[Q_HAND_LAG] = rng_range(rng, 0.03f, 0.07f);
    v->quirk[Q_LEAD_HAND] = (rng_float(rng) < 0.75f) ? 0.0f : 1.0f;

    // Start off-screen, walking in towards the fireplace: far enough out
    // that the logs held out in front and the leading foot are hidden too.
    x_edge = view_half_slope * (CAM_Z - PATH_Z) + 1.1f;
    yaw_in = (v->side < 0.0f) ? 0.5f * PI_F : -0.5f * PI_F;
    for (i = 0; i < P_COUNT; i++)
    {
        v->tracks[i].init = 0.0f;
    }
    v->tracks[P_X].init = v->side * x_edge;
    v->tracks[P_Z].init = PATH_Z;
    v->tracks[P_YAW].init = yaw_in;
    v->tracks[P_SPINE_PITCH].init = v->look.hunch;
    v->tracks[P_EYE_L].init = 1.0f;
    v->tracks[P_EYE_R].init = 1.0f;
    v->tracks[P_SPEED].init = 1.0f;
    v->tracks[P_SMILE].init = 0.1f;

    v->carried_count = (log_count < MAX_CARRIED) ? log_count : MAX_CARRIED;
    for (i = 0; i < v->carried_count; i++)
    {
        v->carried[i].radius = rng_range(rng, 0.055f, 0.075f);
        v->carried[i].length = rng_range(rng, 0.48f, 0.62f);
        v->carried[i].seed = rng_range(rng, 0.0f, 100.0f);
        v->carried[i].species = rng_int(rng, 3);
        v->carried[i].cut = log_pick_cut(rng, v->carried[i].species);
        v->carried[i].radius0 = v->carried[i].radius;
        v->carried[i].length0 = v->carried[i].length;
        v->carried[i].mass = 1.0f;
    }
    if (v->carried_count > 0)
    {
        // Logs cradled across the forearms.
        v->tracks[P_HOLD].init = 1.0f;
        v->tracks[P_HAND_R_X].init = -0.21f * s;
        v->tracks[P_HAND_R_Y].init = 1.0f * s;
        v->tracks[P_HAND_R_Z].init = 0.30f * s;
        v->tracks[P_HAND_R_W].init = 1.0f;
        v->tracks[P_HAND_L_X].init = 0.21f * s;
        v->tracks[P_HAND_L_Y].init = 1.0f * s;
        v->tracks[P_HAND_L_Z].init = 0.30f * s;
        v->tracks[P_HAND_L_W].init = 1.0f;
        v->tracks[P_PALM_R].init = 0.85f;
        v->tracks[P_PALM_L].init = 0.85f;
    }

    // Walk up to the ring, round any log lying in the way, and face the fire.
    stand_x = v->side * 0.16f + rng_range(rng, -0.08f, 0.08f);
    if (gag == GAG_STARE)
    {
        stand_x *= 0.5f;
    }
    stand_x = clear_stand_x(stand_x, obs, n_obs);
    v->stand_x = stand_x;
    t = walk_path(v, 0.0f, stand_x, STAND_Z, speed, false, true, obs, n_obs);
    turn_to(v, t - 0.35f, 0.7f, (v->side < 0.0f) ? PI_F : -PI_F);
    t += 0.45f;

    if (v->carried_count > 0)
    {
        t = script_place_logs(v, t);
    }
    else
    {
        t = script_look_at_fire(v, t);
    }

    // The rest waits for visitor_tidy(), once the world has seen where
    // everything landed.
    v->tidy_due = true;
    v->tidy_time = t;
    v->end_time = t + 3600.0f;

    v->active = true;
    v->prev_x = v->tracks[P_X].init;
    v->prev_z = v->tracks[P_Z].init;
    v->prev_yaw = yaw_in;
    v->walk_amount = 1.0f;
    v->walk_dir = v3(sinf(yaw_in), 0.0f, cosf(yaw_in));
    v->blink_timer = rng_range(rng, 1.0f, 4.0f);
    for (i = 0; i < P_COUNT; i++)
    {
        v->params[i] = v->tracks[i].init;
    }
}

// ------------------------------------------------------------------ posing

/* Two-bone IK: places the middle joint given the root, the target, the bone lengths and a pole direction. */
static void two_bone(vec3 root, vec3 target, float l1, float l2, vec3 pole, vec3* mid, vec3* end)
{
    vec3 d = target - root;
    float dist = length(d);
    float reach = l1 + l2;
    float dc = clampf(dist, fabsf(l1 - l2) + 1e-3f, reach * 0.999f);
    vec3 dir = (dist > 1e-5f) ? d * (1.0f / dist) : v3(0.0f, -1.0f, 0.0f);
    float cos_a = (l1 * l1 + dc * dc - l2 * l2) / (2.0f * l1 * dc);
    float sin_a = sqrtf(fmaxf(0.0f, 1.0f - cos_a * cos_a));
    vec3 perp = pole - dir * dot(pole, dir);

    perp = normalize(perp);
    *mid = root + dir * (l1 * cos_a) + perp * (l1 * sin_a);
    *end = root + dir * dc;
}

static void frame_rotate(vec3* x, vec3* y, vec3* z, vec3 axis, float angle)
{
    *x = rotate_axis(*x, axis, angle);
    *y = rotate_axis(*y, axis, angle);
    *z = rotate_axis(*z, axis, angle);
}

/*
 * A foot as a rigid piece, pitched heel up (positive, radians) or toes up.
 * It rolls about the ball of the foot or about the back of the heel,
 * whichever then touches the floor, so that point stays put; the toes
 * themselves stay flat (avatar.cpp). base is the floor under the ankle
 * with the foot flat, side the toe joint's offset out to the side, heel
 * how far the back of the heel lies behind the ankle. Gives the ankle and
 * the toe joint.
 */
static void roll_foot(vec3 base, vec3 fwd, vec3 side, float pitch, const avatar_dims* dm, float heel, vec3* ankle,
                      vec3* toe)
{
    vec3 up = v3(0.0f, 1.0f, 0.0f);
    float pivot = (pitch > 0.0f) ? dm->toe_fwd : -heel;
    float c = cosf(pitch);
    float sn = sinf(pitch);
    float ax = -pivot;
    float ay = dm->ankle_h;
    float tx = dm->toe_fwd - pivot;
    float ty = dm->toe_up;

    // Heel up lifts what lies behind the pivot and tips it forward.
    *ankle = base + fwd * (pivot + ax * c + ay * sn) + up * (ay * c - ax * sn);
    *toe = base + fwd * (pivot + tx * c + ty * sn) + up * (ty * c - tx * sn) + side;
}

/* min(a, b), rounded off over about k: never more than either. */
static float smooth_min(float a, float b, float k)
{
    float m = fminf(a, b);
    return m - k * logf(expf((m - a) / k) + expf((m - b) / k));
}

/* Smooth noise in -1..1 along x, a different curve for each seed. */
static float hash_signed(int i, int seed)
{
    uint32_t h = (uint32_t)i * 374761393u + (uint32_t)seed * 668265263u;

    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h & 0xffffffu) * (2.0f / 16777215.0f) - 1.0f;
}

static float noise1(float x, int seed)
{
    float fl = floorf(x);
    float f = x - fl;
    float u = f * f * (3.0f - 2.0f * f);
    int i = (int)fl;

    return lerpf(hash_signed(i, seed), hash_signed(i + 1, seed), u);
}

/* A slow drift for one channel of a visitor's idle motion, wandering about once per period (s). */
static float wander(const visitor* v, int channel, float time, float period)
{
    int seed = (int)v->quirk[Q_SEED] + channel * 7919;
    float x = time / period;

    return 0.7f * noise1(x, seed) + 0.3f * noise1(x * 2.3f + 17.0f, seed + 1);
}

/* A damped spring pulling x towards target (omega in rad/s), stepped finely enough to stay stable. */
static void spring_step(float* x, float* rate, float target, float omega, float zeta, float dt)
{
    int n = (int)ceilf(dt * 240.0f);
    float h;
    int i;

    n = (n < 1) ? 1 : ((n > 64) ? 64 : n);
    h = dt / (float)n;
    for (i = 0; i < n; i++)
    {
        *rate += (omega * omega * (target - *x) - 2.0f * zeta * omega * *rate) * h;
        *x += *rate * h;
    }
}

/* How fast the visitor is going, along the way they face (m/s; backwards is negative). */
static float speed_along(const visitor* v, float t, vec3 fwd)
{
    const float h = 0.08f;
    float dx = value_at(v, P_X, t + h) - value_at(v, P_X, t - h);
    float dz = value_at(v, P_Z, t + h) - value_at(v, P_Z, t - h);

    return (dx * fwd.x + dz * fwd.z) / (2.0f * h);
}

/* How far the facing will have turned in `ahead` seconds (rad), within +-limit. */
static float turn_ahead(const visitor* v, float t, float ahead, float limit)
{
    return clampf(value_at(v, P_YAW, t + ahead) - value_at(v, P_YAW, t), -limit, limit);
}

/*
 * Part way (u) from where a hand hangs to where the script wants it, along
 * an arc about the shoulder that bows out towards `bow`: arms swing up and
 * round. Moved in a straight line, a hand rising past the shoulder folded
 * the arm up against it on the way.
 */
static vec3 arc_blend(vec3 shoulder, vec3 from, vec3 to, float u, vec3 bow, float arm)
{
    vec3 a = from - shoulder;
    vec3 b = to - shoulder;
    vec3 da = normalize(a);
    vec3 db = normalize(b);
    float apart = 0.5f * (1.0f - dot(da, db));
    vec3 mid = normalize(da + db + bow * (2.0f * apart));
    float c0 = (1.0f - u) * (1.0f - u);
    float c1 = 2.0f * u * (1.0f - u);
    float c2 = u * u;
    vec3 dir = normalize(da * c0 + mid * c1 + db * c2);
    float len = lerpf(length(a), length(b), u);

    // Keep the arm long through a big sweep; it bends at the end.
    len += c1 * apart * fmaxf(0.0f, 0.92f * arm - len);
    return shoulder + dir * len;
}

static void pose_skeleton(visitor* v, vec3 move_dir, float time)
{
    const float* p = v->params;
    const appearance* a = &v->look;
    const avatar_dims* dm = &v->look.dims;
    skeleton* k = &v->sk;
    float s = a->scale;
    float yaw = p[P_YAW];
    float w = v->walk_amount;
    float still = saturatef(1.0f - 1.5f * w);
    float ph = v->walk_phase;
    float gait = TWO_PI_F * ph;
    float breath = sinf(TWO_PI_F * time / fmaxf(v->quirk[Q_BREATH], 1.0f));
    float head_free = 1.0f - 0.6f * saturatef(p[P_LOOK_CAM]);
    vec3 up = v3(0.0f, 1.0f, 0.0f);
    vec3 cam = v3(CAM_X, CAM_Y, CAM_Z);
    float speed_scale = p[P_SPEED];
    float pitch;
    float bob;
    float shift;
    float weight;
    float pelvis_roll;
    float chest_lead;
    int i;

    // On the ground, which falls away down the bank behind the fire (where a
    // stray log can lie).
    k->root = v3(p[P_X], ground_at(p[P_X], p[P_Z]), p[P_Z]);
    k->fwd = v3(sinf(yaw), 0.0f, cosf(yaw));
    k->left = v3(cosf(yaw), 0.0f, -sinf(yaw));
    k->breath = breath;

    // Feet: a walk cycle along the direction of travel, and small steps while
    // turning. A foot strikes heel first, toes up, lies flat, peels off
    // about the ball of the foot and swings through low, the lowest point of
    // its sole SWING_CLEAR over the ground. (It used to swing up flat, 8.5 cm
    // high, which looked like floating.) The right foot strikes as the walk
    // phase passes a whole number.
    {
        const float stance = 0.6f;
        float stride = STRIDE * s * (0.85f + 0.15f * speed_scale);
        float travel = stance * stride;
        float turn_rate = fabsf(yaw - v->prev_yaw);
        for (i = 0; i < 2; i++)
        {
            float side = (i == 0) ? -1.0f : 1.0f;
            float f = ph + ((i == 0) ? 0.0f : 0.5f);
            float u = f - floorf(f);
            float along;
            float lift;
            float roll;
            float tp = v->turn_phase + ((i == 0) ? 0.0f : 0.5f);
            float turn_lift;
            vec3 foot;
            if (u < stance)
            {
                along = 0.5f * travel - travel * (u / stance);
                lift = 0.0f;
                roll = -HEEL_STRIKE * (1.0f - smoothstepf(0.0f, 0.12f, u))
                     + TOE_OFF * smoothstepf(stance - 0.22f, stance, u);
            }
            else
            {
                float q = (u - stance) / (1.0f - stance);
                along = -0.5f * travel + travel * ease_in_out(q);
                lift = sinf(PI_F * q) * SWING_CLEAR * s * (0.7f + 0.3f * speed_scale);
                roll = TOE_OFF - (TOE_OFF + HEEL_STRIKE) * smoothstepf(0.0f, 1.0f, q);
            }
            turn_lift = fmaxf(0.0f, sinf(TWO_PI_F * tp)) * 0.05f * s * clampf(turn_rate * 60.0f, 0.0f, 1.0f);
            foot = k->root + k->left * (side * dm->hip_w * 0.95f) + k->fwd * (0.03f * s);
            foot += move_dir * (along * w) + up * (lift * w + turn_lift);
            foot.y += ground_at(foot.x, foot.z) - k->root.y;
            roll_foot(foot, k->fwd, k->left * (side * dm->toe_out), roll * w, dm, HEEL_BACK * s, &k->ankle[i],
                      &k->toe[i]);
            k->ankle[i] += up * (p[P_TIPTOE] * 0.07f * s);
        }
    }

    // Pelvis: lowered when crouching, shifted back when bending. Walking, it
    // bobs (lowest as the weight passes from foot to foot), shifts over the
    // foot that carries the weight, drops a little on the side of the
    // swinging leg and turns with the stride, the leading leg's hip forward.
    // (The shift and the drop used to go towards the swinging leg.) Standing,
    // the weight drifts from foot to foot every few seconds, the free hip
    // sinking, and the body sways a little over the ankles: nobody stands
    // dead still.
    pitch = v->spine_pitch;
    weight = wander(v, 1, time, v->quirk[Q_SHIFT]) * still;
    bob = -0.022f * s * w * cosf(2.0f * gait);
    shift = -sinf(gait) * 0.018f * s * w * (1.0f + a->sway) + weight * 0.022f * s + p[P_HIP_SWAY] * 0.05f * s;
    k->pelvis = k->root + up * (dm->hip_height - p[P_DROP] + bob + p[P_TIPTOE] * 0.06f * s);
    k->pelvis += k->fwd * (-0.11f * s * sinf(fmaxf(pitch, 0.0f)) + wander(v, 2, time, 3.1f) * 0.006f * s * still);
    k->pelvis += k->left * shift;
    k->px = k->left;
    k->py = up;
    k->pz = k->fwd;
    pelvis_roll = -sinf(gait) * 0.09f * a->sway * w + weight * 0.035f;
    frame_rotate(&k->px, &k->py, &k->pz, up, cosf(gait) * 0.07f * w);
    frame_rotate(&k->px, &k->py, &k->pz, k->pz, pelvis_roll + p[P_HIP_SWAY] * 0.12f);

    // A leg only reaches so far: lower the pelvis until each hip reaches its
    // ankle with the knee still a little bent. Without this, a long step
    // left the leading and the trailing foot hanging up to 10 cm in the air
    // for most of the time they should have stood on the ground.
    {
        float reach = (dm->thigh + dm->shin) * LEG_REACH;
        float top = k->pelvis.y;
        for (i = 0; i < 2; i++)
        {
            float side = (i == 0) ? -1.0f : 1.0f;
            vec3 hip = k->pelvis + k->px * (side * dm->hip_w) - k->py * dm->hip_drop;
            vec3 d = k->ankle[i] - hip;
            float high = sqrtf(fmaxf(reach * reach - (d.x * d.x + d.z * d.z), 0.0f));
            top = smooth_min(top, k->pelvis.y + (k->ankle[i].y + high - hip.y), 0.008f * s);
        }
        k->pelvis.y = top;
    }

    // Spine: the bend, carried out a moment late (visitor_update). Against
    // the pelvis the shoulders turn the other way with the stride and stay
    // level while the hips rock. The body leans into the walk, further while
    // speeding up and back while stopping, turns ahead of the hips into a
    // turn, rises with each breath, and never quite settles standing.
    k->cx = k->px;
    k->cy = k->py;
    k->cz = k->pz;
    chest_lead = turn_ahead(v, time, 0.12f, 0.35f) * 0.5f;
    {
        float twist = -cosf(gait) * 0.14f * w + chest_lead;
        float laugh = p[P_BELLY_LAUGH] * 0.035f * sinf(time * 22.0f);
        float go = speed_along(v, time, k->fwd);
        float accel = (speed_along(v, time + 0.1f, k->fwd) - speed_along(v, time - 0.1f, k->fwd)) / 0.2f;
        float lean = 0.035f * clampf(go, -1.0f, 1.5f) + clampf(accel * 0.05f, -0.10f, 0.10f);
        float sway = wander(v, 3, time, 2.7f) * 0.010f * still;
        float roll = p[P_SPINE_ROLL] - (p[P_HIP_SWAY] * 0.20f) - pelvis_roll * 0.85f + wander(v, 7, time, 3.4f) * 0.008f * still;
        frame_rotate(&k->cx, &k->cy, &k->cz, k->cy, twist);
        frame_rotate(&k->cx, &k->cy, &k->cz, k->cx, pitch + laugh + lean + sway - 0.012f * breath);
        frame_rotate(&k->cx, &k->cy, &k->cz, k->cz, roll);
    }
    k->chest = k->pelvis + k->cy * dm->chest_up;
    k->neck = k->chest + k->cy * dm->neck_len + k->cz * (0.01f * s);

    // Head: its own angles, turned towards the camera when looking out of the
    // screen. It turns into a turn before the body does, holds steady while
    // the shoulders swing with the stride, and drifts a little.
    k->hx = k->cx;
    k->hy = k->cy;
    k->hz = k->cz;
    {
        float hy = p[P_HEAD_YAW] + turn_ahead(v, time, 0.25f, 0.9f) * 0.85f - chest_lead + cosf(gait) * 0.06f * w
                 + wander(v, 4, time, 1.7f) * 0.05f * head_free;
        float hp = p[P_HEAD_PITCH] - 0.6f * pitch * (1.0f - fminf(1.0f, p[P_LOOK_CAM]))
                 + wander(v, 5, time, 2.1f) * 0.035f * head_free;
        float hr = p[P_HEAD_ROLL] + wander(v, 6, time, 2.6f) * 0.025f * head_free;
        if (p[P_LOOK_CAM] > 0.0f)
        {
            // Angles that point the face at the camera, in the chest frame.
            vec3 to_cam = normalize(cam - (k->neck + k->cy * dm->head_up));
            float lx = dot(to_cam, k->cx);
            float ly = dot(to_cam, k->cy);
            float lz = dot(to_cam, k->cz);
            float cyaw = clampf(atan2f(lx, lz), -1.3f, 1.3f);
            float cpitch = clampf(-atan2f(ly, sqrtf(lx * lx + lz * lz)), -0.7f, 0.8f);
            hy = lerpf(hy, cyaw, p[P_LOOK_CAM]);
            hp = lerpf(hp, cpitch + p[P_HEAD_PITCH] * 0.3f, p[P_LOOK_CAM]);
        }
        frame_rotate(&k->hx, &k->hy, &k->hz, k->hy, hy);
        frame_rotate(&k->hx, &k->hy, &k->hz, k->hx, hp);
        frame_rotate(&k->hx, &k->hy, &k->hz, k->hz, hr);
    }
    k->head = k->neck + k->hy * dm->head_up;

    // Where the eyes look: ahead, darting about a little (less when they
    // look at the viewer), and further into a turn than the head.
    {
        float dart = 1.0f - 0.8f * saturatef(p[P_PUPIL_CAM]);
        vec3 ahead = rotate_axis(k->hz, k->hy, v->gaze_yaw * dart + turn_ahead(v, time, 0.3f, 0.6f) * 0.4f);
        ahead = rotate_axis(ahead, k->hx, v->gaze_pitch * dart);
        k->look = lerp3(k->head + ahead * 2.0f, cam, saturatef(p[P_PUPIL_CAM]));
    }

    // Arms. A relaxed arm hangs from the shoulder with the elbow a little
    // bent, and walking it swings like a pendulum against the legs: back as
    // the foot on its side comes down, forward as the other one does,
    // bending more at the elbow and swinging in a little in front. (It used
    // to swing a quarter of a stride late.) A scripted hand goes to its
    // target along an arc about the shoulder.
    for (i = 0; i < 2; i++)
    {
        float side = (i == 0) ? -1.0f : 1.0f;
        int base = (i == 0) ? P_HAND_R_X : P_HAND_L_X;
        float shrug = p[P_SHRUG] + 0.08f * breath;
        vec3 shoulder = k->chest + k->cy * (dm->shoulder_up + shrug * 0.05f * s) + k->cx * (side * dm->shoulder_w);
        vec3 out = k->left * side;
        float amp = 0.30f * w * v->quirk[Q_ARM_SWING] * (1.0f + side * v->quirk[Q_ARM_ASYM]) * (1.0f - saturatef(p[P_HOLD]));
        float swing = side * amp * cosf(gait - 0.25f);
        float bend = v->quirk[Q_ELBOW] + 0.6f * fmaxf(swing, 0.0f);
        vec3 upper_dir = normalize(-up * cosf(swing) + k->fwd * sinf(swing) + out * 0.10f);
        vec3 fore_dir = normalize(-up * cosf(swing + bend) + k->fwd * sinf(swing + bend) + out * (0.06f - 0.5f * fmaxf(swing, 0.0f)));
        vec3 hang = shoulder + upper_dir * dm->upper_arm + fore_dir * dm->forearm;
        vec3 target = k->root + k->left * p[base] + up * p[base + 1] + k->fwd * p[base + 2];
        float wgt = saturatef(p[base + 3]);
        vec3 pole;
        // Up in front, or out to the side for a hand going above the head
        // (which keeps the elbow out to the side the whole way).
        float high = saturatef((target.y - shoulder.y - 0.1f * s) / (0.3f * s));
        vec3 hand_target = arc_blend(shoulder, hang, target, wgt, normalize(k->fwd * (1.0f - 0.7f * high) + out * (0.5f + 0.7f * high)),
                                     dm->upper_arm + dm->forearm);
        if (i == 0 && p[P_SCRATCH] > 0.0f)
        {
            // The fingers do the scratching (avatar.cpp); the hand only jiggles.
            hand_target += up * (0.008f * s * sinf(time * 31.0f) * p[P_SCRATCH]);
            hand_target += k->left * (0.006f * s * sinf(time * 17.0f) * p[P_SCRATCH]);
        }
        if (i == 1 && p[P_FAN] > 0.0f)
        {
            // Fanning flaps the hand at the wrist (avatar.cpp) and swings the forearm a little.
            hand_target += k->left * (0.035f * s * sinf(time * 13.0f) * p[P_FAN]);
        }
        if (i == 1 && p[P_WAVE] > 0.0f)
        {
            // A wave swings the forearm from side to side about the elbow.
            float sw = sinf(time * 10.0f) * 0.40f * p[P_WAVE];
            float r = dm->forearm + 0.07f * s;
            hand_target += k->left * (r * sinf(sw)) - up * (r * (1.0f - cosf(sw)));
        }
        if (p[P_PAT] > 0.0f)
        {
            // Patting out a smouldering backside while running.
            vec3 butt = k->pelvis - k->pz * (0.20f * s) + k->px * (side * 0.08f * s);
            hand_target = lerp3(hand_target, butt + k->pz * (0.05f * s * fmaxf(0.0f, sinf(time * 15.0f + i * 1.7f))), p[P_PAT]);
        }
        // Elbows point out and back, and down under a hand held up in front
        // (fanning, clapping, waving), not out at shoulder height. Not under
        // a hand above the head: with the arm pointing up, "down" lies along
        // it, and the elbow flipped from back to front as the hand came down.
        // Over the head the elbow goes out to the side: pointing back, it
        // ended up a hand's length behind the head for a head scratch.
        {
            float ahead = saturatef(dot(hand_target - shoulder, k->fwd) / (0.3f * s))
                        * saturatef((shoulder.y + 0.35f * s - hand_target.y) / (0.3f * s));
            float over = saturatef((hand_target.y - shoulder.y - 0.1f * s) / (0.25f * s));
            pole = k->cx * (side * (0.6f - 0.2f * ahead + 0.3f * over)) - k->fwd * (0.6f * (1.0f - ahead) * (1.0f - 0.8f * over))
                 - up * ((0.4f + 0.5f * ahead) * (1.0f - 0.5f * over));
        }
        // Elbows tucked in under a load (blended, as the load is taken up or let go).
        pole = lerp3(pole, k->cx * (side * 0.2f) - up * 0.9f, saturatef(p[P_HOLD]));
        if (i == 1 && p[P_WAVE] > 0.0f)
        {
            // Waving, the elbow stays down and out: the hand swinging in
            // towards the face left the pole nearly along the arm, and the
            // elbow flipped over the top and back.
            pole = lerp3(pole, k->cx * 0.6f - up * 0.8f, saturatef(p[P_WAVE] * 2.0f));
        }
        if (i == 0 && p[P_ELBOW_UP_R] > 0.0f)
        {
            pole = lerp3(pole, k->cx * (side * 1.0f) + up * 0.45f - k->fwd * 0.15f, saturatef(p[P_ELBOW_UP_R]));
        }
        else if (i == 0 && p[P_ELBOW_UP_R] < 0.0f)
        {
            // Hand at the mouth: elbow down, forearm pointing up.
            pole = lerp3(pole, k->cx * (side * 0.25f) - up * 0.9f + k->fwd * 0.15f, saturatef(-p[P_ELBOW_UP_R]));
        }
        k->shoulder[i] = shoulder;
        k->goal[i] = hand_target;
        two_bone(shoulder, hand_target, dm->upper_arm, dm->forearm, pole, &k->elbow[i], &k->wrist[i]);
        k->hand_dir[i] = normalize(normalize(k->wrist[i] - k->elbow[i]) - up * 0.15f);
    }

    // Legs.
    for (i = 0; i < 2; i++)
    {
        float side = (i == 0) ? -1.0f : 1.0f;
        vec3 hip = k->pelvis + k->px * (side * dm->hip_w) - k->py * dm->hip_drop;
        vec3 pole = k->fwd + k->left * (side * 0.15f);
        k->hip[i] = hip;
        two_bone(hip, k->ankle[i], dm->thigh, dm->shin, pole, &k->knee[i], &k->ankle[i]);
    }
}

int visitor_update(visitor* v, float dt, rng_state* rng, visit_event* out, int max)
{
    int count = 0;
    float dx;
    float dz;
    float dist;
    float target;
    vec3 move_dir;
    int i;

    if (v->active)
    {
        v->t += dt;
        v->dt = dt;
        for (i = 0; i < P_COUNT; i++)
        {
            v->params[i] = track_eval(&v->tracks[i], v->t);
        }

        // How far the root moved drives the walk cycle, so feet never slide.
        dx = v->params[P_X] - v->prev_x;
        dz = v->params[P_Z] - v->prev_z;
        dist = sqrtf(dx * dx + dz * dz);
        // The way it last moved, kept through a stop: switching to the
        // facing as it stopped (turning to the fire, say) swung both feet.
        // The steps die away as it stops, so the old way does no harm.
        if (dist > 0.02f * dt)
        {
            v->walk_dir = v3(dx / dist, 0.0f, dz / dist);
        }
        move_dir = v->walk_dir;
        target = clampf(dist / fmaxf(dt, 1e-4f) / 0.55f, 0.0f, 1.0f);
        v->walk_amount += (target - v->walk_amount) * fminf(1.0f, dt * 8.0f);
        v->walk_phase += dist / (STRIDE * v->look.scale * (0.85f + 0.15f * v->params[P_SPEED]));
        v->turn_phase += fabsf(v->params[P_YAW] - v->prev_yaw) / 0.9f;

        // The trunk carries out a bend a moment late, and settles into it
        // (overshooting a little) rather than stopping dead.
        if (!v->settled)
        {
            v->spine_pitch = v->params[P_SPINE_PITCH];
            v->spine_rate = 0.0f;
        }
        else
        {
            spring_step(&v->spine_pitch, &v->spine_rate, v->params[P_SPINE_PITCH], TWO_PI_F * 2.2f, 0.7f, dt);
        }

        // Blinking.
        v->blink_timer -= dt;
        if (v->blink_timer <= 0.0f)
        {
            v->blink = 1.0f;
            v->blink_timer = rng_range(rng, 2.0f, 6.0f);
        }
        v->blink = fmaxf(0.0f, v->blink - dt * 7.0f);

        // The eyes dart to something new every second or two, sometimes with a blink.
        v->saccade_timer -= dt;
        if (v->saccade_timer <= 0.0f)
        {
            v->gaze_yaw = rng_range(rng, -0.22f, 0.22f);
            v->gaze_pitch = rng_range(rng, -0.10f, 0.05f);
            v->saccade_timer = rng_range(rng, 0.5f, 2.2f);
            if (rng_float(rng) < 0.2f && v->blink <= 0.0f)
            {
                v->blink = 1.0f;
            }
        }

        pose_skeleton(v, move_dir, v->t);
        avatar_pose_visitor(v);
        v->settled = true;
        v->prev_x = v->params[P_X];
        v->prev_z = v->params[P_Z];
        v->prev_yaw = v->params[P_YAW];

        while (v->next_event < v->event_count && v->events[v->next_event].t <= v->t)
        {
            if (count < max)
            {
                out[count].type = v->events[v->next_event].type;
                out[count].pos = v->sk.pelvis;
                out[count].arg = v->events[v->next_event].arg;
                count++;
            }
            if (v->events[v->next_event].type == EV_RELEASE_LOGS)
            {
                v->released = true;
            }
            v->next_event++;
        }

        // Left waiting with nobody saying what to tidy (a harness without a
        // world): carry on with the rest.
        if (v->tidy_due && v->t > v->tidy_time + 5.0f)
        {
            visitor_tidy(v, nullptr, 0, rng);
        }
        if (v->t >= v->end_time)
        {
            v->active = false;
        }
    }
    return count;
}

int log_pick_cut(rng_state* rng, int species)
{
    float split = (species == 1) ? 0.35f : 0.75f;
    int cut = LOG_ROUND;

    if (rng_float(rng) < split)
    {
        cut = (rng_float(rng) < 0.5f) ? LOG_QUARTER_A : LOG_QUARTER_B;
    }
    return cut;
}

void log_quarter_frame(vec3 a, vec3 b, float r, int cut, vec3* pa, vec3* pb, float* radius, vec3* n_up, vec3* n_side)
{
    vec3 ax = normalize(b - a);
    vec3 up = v3(0.0f, 1.0f, 0.0f) - ax * ax.y;
    vec3 side;
    float sigma = (cut == LOG_QUARTER_A) ? 1.0f : -1.0f;

    // A log stood on end has no up across it: any perpendicular will do, as
    // long as scene.hlsl and character.hlsl pick the same one.
    if (dot(up, up) < 1e-4f)
    {
        up = v3(1.0f, 0.0f, 0.0f) - ax * ax.x;
    }
    up = normalize(up);
    side = cross(ax, up);
    if (cut == LOG_ROUND)
    {
        *pa = a;
        *pb = b;
        *radius = r;
        *n_up = v3(0.0f, 0.0f, 0.0f);
        *n_side = v3(0.0f, 0.0f, 0.0f);
    }
    else
    {
        // The pith in the bottom corner of the capsule's square: on the left
        // for A (side points right, looking from a to b), on the right for B.
        vec3 off = side * (-sigma * r) - up * r;
        *pa = a + off;
        *pb = b + off;
        *radius = 2.0f * r;
        *n_up = up;
        *n_side = side * sigma;
    }
}

/*
 * Where a hand's palm is: on its target if that is within a hand's length
 * of the wrist (the 3D figure reaches the palm there), else that far
 * towards it.
 */
static vec3 palm_at(const visitor* v, int hand)
{
    const skeleton* k = &v->sk;
    vec3 d = k->goal[hand] - k->wrist[hand];
    float len = length(d);
    float m = 0.07f * v->look.scale;

    return (len > m) ? k->wrist[hand] + d * (m / len) : k->goal[hand];
}

void visitor_carried_logs(const visitor* v, vec3* a, vec3* b, int max)
{
    const skeleton* k = &v->sk;
    vec3 mid = (k->wrist[0] + k->wrist[1]) * 0.5f;
    vec3 axis = normalize(k->wrist[1] - k->wrist[0]);
    vec3 up = normalize(v3(0.0f, 1.0f, 0.0f) - axis * axis.y);
    vec3 out = normalize(cross(up, axis));
    int i;

    // Point "out" away from the body.
    if (dot(out, k->fwd) < 0.0f)
    {
        out = -out;
    }
    for (i = 0; i < v->carried_count && i < max; i++)
    {
        const carried_log* c = &v->carried[i];
        float row = (i < 2) ? 0.0f : 1.0f;
        float col = (i == 0) ? 1.0f : ((i == 1) ? -1.0f : 0.0f);
        float grip = saturatef(v->params[P_GRIP]);
        // Resting on the forearms, just behind the hands; or, being picked
        // up, under the palms (script_fetch puts the hands there, and the 3D
        // figure puts its palms on the hand targets).
        vec3 palms = (palm_at(v, 0) + palm_at(v, 1)) * 0.5f;
        vec3 rest = mid + up * (0.025f + c->radius + row * 0.11f) + out * (col * 0.07f - 0.04f);
        vec3 held = palms - up * (0.9f * c->radius + 0.03f) + out * (0.5f * c->radius);
        vec3 centre = lerp3(rest, held, grip);
        vec3 dir = axis;
        centre += axis * ((c->seed - 50.0f) * 0.0012f * (1.0f - grip));
        if (dot(c->lie, c->lie) > 0.5f && grip > 0.0f)
        {
            // Lying as it was until it is lifted, then turning to lie across the forearms.
            vec3 lie = k->left * c->lie.x + up * c->lie.y + k->fwd * c->lie.z;
            vec3 d = lerp3(axis, lie, grip);
            if (dot(d, d) > 1e-6f)
            {
                dir = normalize(d);
            }
        }
        a[i] = centre - dir * (0.5f * c->length);
        b[i] = centre + dir * (0.5f * c->length);
    }
}

// --------------------------------------------------------------- primitives

#define T_CONE 0
#define T_ELLIPSOID 1
#define T_CYLINDER 2
#define T_QUARTER 3     /* a split log: the cylinder a-b cut by two half-spaces (ay, az) through its axis */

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

#define G_TORSO 0
#define G_HEAD 1
#define G_ARM_R 2
#define G_ARM_L 3
#define G_LEG_R 4
#define G_LEG_L 5
#define G_LOGS 6
#define G_COUNT 7

struct prim_builder
{
    gpu_prim* prims;
    int max;
    int count;
    int group_first[G_COUNT];
    int group_count[G_COUNT];
    int group;
};

static void set4(float* d, vec3 v, float w)
{
    d[0] = v.x;
    d[1] = v.y;
    d[2] = v.z;
    d[3] = w;
}

static gpu_prim* add_prim(prim_builder* pb)
{
    gpu_prim* q = nullptr;

    if (pb->count < pb->max)
    {
        q = &pb->prims[pb->count];
        memset(q, 0, sizeof(*q));
        pb->count++;
        pb->group_count[pb->group]++;
    }
    return q;
}

static void begin_group(prim_builder* pb, int g)
{
    pb->group = g;
    pb->group_first[g] = pb->count;
    pb->group_count[g] = 0;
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

static gpu_prim* cone(prim_builder* pb, vec3 a, float ra, vec3 b, float rb, float blend, int mat, vec3 color)
{
    gpu_prim* q = add_prim(pb);

    if (q != nullptr)
    {
        set4(q->a, a, ra);
        set4(q->b, b, rb);
        set4(q->ax, any_perp(normalize(b - a)), blend);
        set4(q->ay, v3(0.0f, 1.0f, 0.0f), (float)T_CONE);
        set4(q->az, v3(0.0f, 0.0f, 1.0f), (float)mat);
        set4(q->color, color, 0.0f);
        set4(q->color2, color, 0.0f);
    }
    return q;
}

static gpu_prim* ellipsoid(prim_builder* pb, vec3 c, vec3 x, vec3 y, vec3 z, vec3 radii, float blend, int mat, vec3 color)
{
    gpu_prim* q = add_prim(pb);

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
    return q;
}

static void pattern(gpu_prim* q, int pat, vec3 color2, float param)
{
    if (q != nullptr)
    {
        q->color[3] = (float)pat;
        set4(q->color2, color2, param);
    }
}

/* Keep only the part of q where dot(p, n) <= dot(at, n). */
static void cut(gpu_prim* q, vec3 n, vec3 at)
{
    if (q != nullptr)
    {
        set4(q->cut, n, dot(at, n));
    }
}

static bool covers_torso(int top)
{
    return top == 1 || top == 2 || top == 3 || top == 5 || top == 6 || top == 7;
}

static void build_torso(prim_builder* pb, const visitor* v)
{
    const skeleton* k = &v->sk;
    const appearance* a = &v->look;
    float s = a->scale;
    vec3 top_col = covers_torso(a->top_style) ? a->top : a->skin;
    vec3 bottom_col = a->bottom;
    gpu_prim* q;
    int top_pat = a->top_pattern;
    float pat_scale = (top_pat == 2) ? 0.075f : 0.05f;

    if (a->top_style == 6)
    {
        // Cardigan knit: fine ribs.
        top_pat = 3;
        pat_scale = 22.0f;
    }

    begin_group(pb, G_TORSO);

    // Pelvis and backside.
    q = ellipsoid(pb, k->pelvis - k->py * (0.01f * s), k->px, k->py, k->pz,
                  v3((a->hip_w + 0.07f) * s, 0.12f * s, 0.115f * s), 0.04f * s, MAT_CLOTH, bottom_col);
    if (a->bottom_style == 1)
    {
        // Panties: skin above a low waistline.
        q->color[0] = a->skin.x;
        q->color[1] = a->skin.y;
        q->color[2] = a->skin.z;
        q->az[3] = (float)MAT_SATIN;
        pattern(q, 5, a->bottom, 0.05f);
    }
    else if (a->bottom_pattern != 0)
    {
        pattern(q, a->bottom_pattern, a->bottom2, 0.05f);
    }
    {
        int i;
        for (i = 0; i < 2; i++)
        {
            float side = (i == 0) ? -1.0f : 1.0f;
            vec3 c = k->pelvis - k->pz * (0.065f * s) + k->px * (side * 0.065f * s) - k->py * (0.035f * s);
            vec3 r = v3(0.085f, 0.09f, 0.075f) * (s * a->butt);
            q = ellipsoid(pb, c, k->px, k->py, k->pz, r, 0.03f * s, (a->bottom_style == 1) ? MAT_SATIN : MAT_CLOTH, bottom_col);
            if (a->bottom_pattern != 0 && a->bottom_style != 1)
            {
                pattern(q, a->bottom_pattern, a->bottom2, 0.05f);
            }
        }
    }

    // Belly and chest.
    {
        vec3 mid = lerp3(k->pelvis, k->chest, 0.5f) + k->cz * ((0.015f + a->belly * 0.40f) * s);
        vec3 r = a->female ? v3(0.118f, 0.13f, 0.09f) : v3(0.145f + a->belly * 0.15f, 0.14f, 0.105f + a->belly * 0.40f);
        q = ellipsoid(pb, mid, k->cx, k->cy, k->cz, r * s, 0.05f * s, MAT_CLOTH, top_col);
        if (covers_torso(a->top_style) && top_pat != 0)
        {
            pattern(q, top_pat, a->top2, pat_scale);
        }
        if (!covers_torso(a->top_style) || a->top_style == 1)
        {
            q->az[3] = (float)MAT_SKIN;
        }
        if (a->bottom_style == 2 || a->bottom_style == 3)
        {
            // Trousers come up to the waist: a thin shell over the bottom of
            // the belly, so the shirt above keeps its own pattern.
            q = ellipsoid(pb, mid, k->cx, k->cy, k->cz, r * s + v3(0.006f, 0.006f, 0.006f) * s, 0.0f, MAT_CLOTH, a->bottom);
            cut(q, k->cy, mid - k->cy * (0.55f * r.y * s));
            if (a->bottom_pattern != 0)
            {
                pattern(q, a->bottom_pattern, a->bottom2, 0.05f);
            }
        }
    }
    q = ellipsoid(pb, k->chest, k->cx, k->cy, k->cz, v3(a->chest_r, 0.165f, 0.11f) * s, 0.05f * s, MAT_CLOTH, top_col);
    if (covers_torso(a->top_style) && top_pat != 0)
    {
        pattern(q, top_pat, a->top2, pat_scale);
    }
    if (!covers_torso(a->top_style))
    {
        q->az[3] = (float)MAT_SKIN;
    }
    if (a->top_style == 4)
    {
        // Bra band under the bust.
        pattern(q, 4, a->top, -0.30f);
    }
    if (a->top_style == 1)
    {
        // A vest leaves the shoulders bare: skin above the top of the chest.
        // Shaded as skin, so the bare part matches the shoulders and neck.
        q->color[0] = a->skin.x;
        q->color[1] = a->skin.y;
        q->color[2] = a->skin.z;
        q->az[3] = (float)MAT_SKIN;
        pattern(q, 5, a->top, 0.40f);
    }

    // Shoulders: a slope from the base of the neck out to each arm, so the
    // upper arms do not sit on the chest like knobs.
    {
        int i;
        bool sleeved = (a->top_style == 2 || a->top_style == 3 || a->top_style == 5 || a->top_style == 6);
        for (i = 0; i < 2; i++)
        {
            float side = (i == 0) ? -1.0f : 1.0f;
            vec3 inner = k->chest + k->cy * (0.10f * s) + k->cx * (side * 0.045f * s) - k->cz * (0.01f * s);
            q = cone(pb, inner, 0.062f * s, k->shoulder[i], 0.056f * s * a->limb_r, 0.045f * s,
                     sleeved ? MAT_CLOTH : MAT_SKIN, sleeved ? a->top : a->skin);
            if (sleeved && top_pat != 0)
            {
                pattern(q, top_pat, a->top2, pat_scale);
            }
            if (a->top_style == 1)
            {
                // Vest straps over the shoulders, front to back, through
                // points on the surface of the chest and shoulder slope.
                static const float STRAP[5][3] =
                {
                    { 0.075f, 0.055f, 0.090f }, { 0.088f, 0.130f, 0.050f }, { 0.095f, 0.163f, -0.005f },
                    { 0.088f, 0.130f, -0.064f }, { 0.075f, 0.055f, -0.098f }
                };
                vec3 pts[5];
                int j;
                for (j = 0; j < 5; j++)
                {
                    pts[j] = k->chest + k->cx * (side * STRAP[j][0] * s) + k->cy * (STRAP[j][1] * s) + k->cz * (STRAP[j][2] * s);
                }
                for (j = 0; j < 4; j++)
                {
                    cone(pb, pts[j], 0.011f * s, pts[j + 1], 0.011f * s, 0.006f * s, MAT_CLOTH, a->top);
                }
            }
        }
    }

    // Bust, with bra cups and straps.
    if (a->bust > 0.0f)
    {
        int i;
        for (i = 0; i < 2; i++)
        {
            float side = (i == 0) ? -1.0f : 1.0f;
            vec3 c = k->chest + k->cz * (0.075f * s) - k->cy * (0.015f * s) + k->cx * (side * 0.062f * s);
            vec3 r = v3(0.066f, 0.062f, 0.060f) * (s * (0.75f + 0.25f * a->bust));
            vec3 cup_col = (a->top_style == 4) ? a->top : top_col;
            q = ellipsoid(pb, c, k->cx, k->cy, k->cz, r, 0.025f * s, (a->top_style == 4) ? MAT_SKIN : MAT_CLOTH, (a->top_style == 4) ? a->skin : top_col);
            if (a->top_style == 4)
            {
                vec3 n = normalize(k->cy * 0.85f + k->cz * 0.35f);
                q = ellipsoid(pb, c + k->cz * (0.004f * s), k->cx, k->cy, k->cz, r + v3(0.005f, 0.005f, 0.005f) * s, 0.0f,
                              MAT_SATIN, cup_col);
                cut(q, n, c + k->cy * (0.012f * s));
                cone(pb, c + k->cy * (0.04f * s) + k->cz * (0.035f * s), 0.005f * s,
                     k->chest + k->cy * (0.13f * s) + k->cx * (side * 0.10f * s), 0.005f * s, 0.0f, MAT_SATIN, cup_col);
            }
            else if (covers_torso(a->top_style) && top_pat != 0)
            {
                pattern(q, top_pat, a->top2, pat_scale);
            }
        }
    }

    // Neck.
    cone(pb, k->chest + k->cy * (0.10f * s), 0.056f * s, k->head - k->hy * (0.07f * s), 0.05f * s, 0.03f * s, MAT_SKIN, a->skin);

    // A robe: a skirt from the waist down.
    if (a->top_style == 5)
    {
        // The skirt hangs from the waist (the chest and belly above are
        // already in the top's colour) and is cut flat at the hem: the round
        // end of the cone would make a ball, like a nappy.
        vec3 top = k->pelvis + k->py * (0.02f * s) + k->pz * (a->belly * 0.2f * s);
        vec3 bottom = k->pelvis - k->py * (0.50f * s) + k->pz * (a->belly * 0.15f * s);
        q = cone(pb, top, (0.17f + a->belly * 0.1f) * s, bottom, (0.21f + a->belly * 0.2f) * s, 0.04f * s, MAT_CLOTH, a->top);
        cut(q, normalize(bottom - top), bottom);
        // Belt of the robe at the waist.
        pattern(q, 4, a->top2, 0.02f);
    }
}

/* A beanie on the head (also worn by the 3D people). */
static void build_hat(prim_builder* pb, const visitor* v)
{
    const skeleton* k = &v->sk;
    const appearance* a = &v->look;
    float s = a->scale * a->head_r;
    vec3 h = k->head;
    vec3 hx = k->hx;
    vec3 hy = k->hy;
    vec3 hz = k->hz;
    gpu_prim* q;

    if (a->hat == 1)
    {
        vec3 c = h + hy * (0.035f * s) - hz * (0.01f * s);
        q = ellipsoid(pb, c, hx, hy, hz, v3(0.114f, 0.122f, 0.120f) * s, 0.01f * s, MAT_CLOTH, v3(0.30f, 0.30f, 0.30f));
        cut(q, -hy, h + hy * (0.045f * s));
        pattern(q, 3, v3(0.22f, 0.22f, 0.22f), 14.0f);
        q = ellipsoid(pb, c - hy * (0.012f * s), hx, hy, hz, v3(0.121f, 0.03f, 0.127f) * s, 0.0f, MAT_CLOTH, v3(0.26f, 0.26f, 0.26f));
    }
}

static void build_head(prim_builder* pb, const visitor* v)
{
    const skeleton* k = &v->sk;
    const appearance* a = &v->look;
    const float* p = v->params;
    float s = a->scale * a->head_r;
    vec3 h = k->head;
    vec3 hx = k->hx;
    vec3 hy = k->hy;
    vec3 hz = k->hz;
    vec3 jaw_col = (a->beard == 1) ? lerp3(a->skin, a->hair * 0.6f, 0.35f) : a->skin;
    gpu_prim* q;
    float open[2];
    int i;

    begin_group(pb, G_HEAD);

    // Skull, jaw, nose, ears.
    ellipsoid(pb, h, hx, hy, hz, v3(0.100f, 0.118f, 0.108f) * s, 0.02f * s, MAT_SKIN, a->skin);
    q = ellipsoid(pb, h - hy * (0.045f * s) + hz * (0.022f * s), hx, hy, hz,
                  (a->female ? v3(0.078f, 0.068f, 0.080f) : v3(0.086f, 0.072f, 0.086f)) * s, 0.035f * s, MAT_SKIN, jaw_col);
    if (a->beard == 1)
    {
        pattern(q, 5, jaw_col, 0.1f);
        q->color[0] = a->skin.x;
        q->color[1] = a->skin.y;
        q->color[2] = a->skin.z;
    }
    {
        vec3 nose_r = a->female ? v3(0.015f, 0.020f, 0.019f) : v3(0.020f, 0.026f, 0.024f);
        vec3 nose_col = a->skin;
        if (v->who == WHO_GRANDPA)
        {
            nose_r = v3(0.023f, 0.03f, 0.027f);
        }
        ellipsoid(pb, h + hz * (0.106f * s) - hy * (0.012f * s), hx, hy, hz, nose_r * s, 0.012f * s, MAT_SKIN, nose_col);
    }
    for (i = 0; i < 2; i++)
    {
        float side = (i == 0) ? -1.0f : 1.0f;
        ellipsoid(pb, h + hx * (side * 0.098f * s) - hy * (0.008f * s) - hz * (0.008f * s), hx, hy, hz,
                  v3(0.016f, 0.032f, 0.022f) * s, 0.01f * s, MAT_SKIN, a->skin);
        // Cheeks, which colour up with embarrassment (and rouge).
        {
            float blush = saturatef(p[P_BLUSH] * 0.75f + (a->female ? 0.18f : 0.0f));
            vec3 cheek = lerp3(a->skin, v3(0.85f, 0.30f, 0.30f), blush * 0.6f);
            ellipsoid(pb, h + hz * (0.078f * s) - hy * (0.030f * s) + hx * (side * 0.055f * s), hx, hy, hz,
                      v3(0.026f, 0.02f, 0.014f) * s, 0.02f * s, MAT_SKIN, cheek);
        }
    }

    // Eyes: whites, irises that follow the look target, lids that blink.
    open[0] = saturatef(p[P_EYE_R]) * (1.0f - v->blink);
    open[1] = saturatef(p[P_EYE_L]) * (1.0f - v->blink);
    if (p[P_EYE_R] > 1.0f)
    {
        open[0] *= p[P_EYE_R];
    }
    if (p[P_EYE_L] > 1.0f)
    {
        open[1] *= p[P_EYE_L];
    }
    for (i = 0; i < 2; i++)
    {
        float side = (i == 0) ? -1.0f : 1.0f;
        vec3 ec = h + hz * (0.084f * s) + hy * (0.020f * s) + hx * (side * 0.039f * s);
        float o = open[i];
        if (o > 0.12f)
        {
            vec3 look = normalize(k->look - ec);
            vec3 r = v3(0.021f, 0.024f * fminf(o, 1.3f), 0.016f) * s;
            ellipsoid(pb, ec, hx, hy, hz, r, 0.0f, MAT_EYE, v3(0.88f, 0.86f, 0.82f));
            // Keep the iris on the front of the eye whatever the look direction.
            look = normalize(look * 0.6f + hz * 0.4f);
            if (o > 0.3f)
            {
                vec3 ic = ec + look * (0.0125f * s);
                vec3 iy = normalize(hy - look * dot(hy, look));
                vec3 ix = cross(iy, look);
                float ir = 0.0105f * s;
                ellipsoid(pb, ic, ix, iy, look, v3(ir, ir * fminf(1.0f, o), 0.0045f * s), 0.0f, MAT_PUPIL, a->iris);
            }
            if (a->female)
            {
                // Lashes along the upper lid.
                vec3 top = ec + hy * (r.y * 0.95f) + hz * (0.006f * s);
                cone(pb, top - hx * (0.020f * s), 0.0035f * s, top + hx * (side * 0.0f) + hx * (0.020f * s) + hy * (0.003f * s),
                     0.0035f * s, 0.002f * s, MAT_HAIR, v3(0.02f, 0.015f, 0.015f));
            }
        }
        else
        {
            // Closed: a lid line, curving down (contented) or flat.
            vec3 c = ec + hz * (0.010f * s) - hy * (0.004f * s);
            cone(pb, c - hx * (0.021f * s) + hy * (0.004f * s), 0.0032f * s, c, 0.0032f * s, 0.002f * s, MAT_HAIR, a->skin * 0.35f);
            cone(pb, c, 0.0032f * s, c + hx * (0.021f * s) + hy * (0.004f * s), 0.0032f * s, 0.002f * s, MAT_HAIR, a->skin * 0.35f);
        }
    }

    // Brows: raised, or frowning with the inner ends down.
    for (i = 0; i < 2; i++)
    {
        float side = (i == 0) ? -1.0f : 1.0f;
        float b = (i == 0) ? p[P_BROW_R] : p[P_BROW_L];
        float raise = fmaxf(b, 0.0f) * 0.014f;
        float frown = fmaxf(-b, 0.0f) * 0.010f;
        vec3 base = h + hz * (0.094f * s) + hy * (0.052f * s + raise * s);
        vec3 inner = base + hx * (side * 0.017f * s) - hy * (frown * s);
        vec3 outer = base + hx * (side * 0.060f * s) - hz * (0.012f * s) + hy * (frown * 0.4f * s - 0.004f * s);
        float r = ((v->who == WHO_GRANDPA || v->who == WHO_LUMBERJACK) ? 0.0075f : 0.0055f) * s;
        vec3 col = (v->who == WHO_GRANDPA) ? a->hair : a->hair * 0.8f;
        if (a->female)
        {
            r *= 0.75f;
            col = a->hair * 0.6f;
        }
        cone(pb, inner, r, outer, r * 0.7f, 0.003f * s, MAT_HAIR, col);
    }

    // Mouth: a smile line, or an open "O" with teeth.
    {
        vec3 mc = h + hz * (0.096f * s) - hy * (0.054f * s);
        float smile = p[P_SMILE];
        float o = p[P_MOUTH_O];
        float wdt = (0.022f + 0.006f * fmaxf(smile, 0.0f)) * s;
        vec3 corner_r = mc - hx * wdt + hy * (0.008f * smile * s) - hz * (0.006f * s);
        vec3 corner_l = mc + hx * wdt + hy * (0.008f * smile * s) - hz * (0.006f * s);
        vec3 centre = mc - hy * (0.003f * fmaxf(smile, 0.0f) * s);
        vec3 mouth_col = v3(0.20f, 0.05f, 0.05f);
        if (o > 0.15f)
        {
            vec3 r = v3(0.012f + 0.008f * o, 0.006f + 0.016f * o, 0.012f) * s;
            ellipsoid(pb, mc - hy * (0.004f * o * s), hx, hy, hz, r, 0.0f, MAT_MOUTH, v3(0.12f, 0.02f, 0.02f));
            if (o > 0.4f)
            {
                ellipsoid(pb, mc + hy * ((0.010f * o - 0.002f) * s) + hz * (0.002f * s), hx, hy, hz,
                          v3(r.x * 0.75f, 0.004f * s, 0.009f * s), 0.0f, MAT_EYE, v3(0.85f, 0.83f, 0.78f));
            }
        }
        else
        {
            cone(pb, corner_r, 0.0042f * s, centre, 0.0048f * s, 0.002f * s, MAT_MOUTH, mouth_col);
            cone(pb, centre, 0.0048f * s, corner_l, 0.0042f * s, 0.002f * s, MAT_MOUTH, mouth_col);
        }
        if (a->female)
        {
            // Lips around the mouth.
            float lo = fmaxf(o, 0.0f);
            vec3 r = v3(0.024f + 0.004f * lo, 0.008f, 0.010f) * s;
            ellipsoid(pb, mc + hy * ((0.007f + 0.012f * lo) * s), hx, hy, hz, r, 0.006f * s, MAT_LIPS, a->lips);
            ellipsoid(pb, mc - hy * ((0.008f + 0.016f * lo) * s), hx, hy, hz, r * 1.08f, 0.006f * s, MAT_LIPS, a->lips);
        }
    }

    // Hair.
    {
        vec3 front = h + hy * (0.056f * s) + hz * (0.10f * s);
        vec3 back = h - hy * (0.07f * s) - hz * (0.10f * s);
        vec3 dir = normalize(front - back);
        vec3 n = normalize(cross(hx, dir));
        if (dot(n, hy) > 0.0f)
        {
            n = -n;
        }
        if (a->hair_style == 1 || a->hair_style == 2 || a->hair_style == 4 || a->hair_style == 5)
        {
            // A cap of hair down to a hairline across the forehead and the nape.
            q = ellipsoid(pb, h + hy * (0.014f * s) - hz * (0.008f * s), hx, hy, hz, v3(0.108f, 0.122f, 0.116f) * s,
                          0.008f * s, MAT_HAIR, a->hair);
            cut(q, n, back);
        }
        if (a->hair_style == 3)
        {
            // Bald on top, a fringe round the back and sides. The hair is a
            // shell a little bigger than the skull and set back, so it sinks
            // into the face; a skin dome over the crown pokes through it, and
            // where the two cross is the hairline: over the ears at the sides,
            // higher at the back.
            q = ellipsoid(pb, h - hz * (0.010f * s), hx, hy, hz, v3(0.106f, 0.122f, 0.114f) * s, 0.004f * s, MAT_HAIR, a->hair);
            cut(q, hz, h + hz * (0.05f * s));
            ellipsoid(pb, h + hy * (0.025f * s) - hz * (0.005f * s), hx, hy, hz, v3(0.101f, 0.100f, 0.108f) * s, 0.01f * s,
                      MAT_SKIN, a->skin);
        }
        if (a->hair_style == 2)
        {
            // Long hair falling down the back, with volume at the sides.
            ellipsoid(pb, h - hz * (0.035f * s) - hy * (0.03f * s), hx, hy, hz, v3(0.125f, 0.14f, 0.11f) * s, 0.03f * s, MAT_HAIR, a->hair);
            cone(pb, h - hz * (0.07f * s) - hy * (0.06f * s), 0.10f * s, k->chest - k->cz * (0.085f * s) + k->cy * (0.02f * s), 0.085f * s,
                 0.04f * s, MAT_HAIR, a->hair);
            // A side-swept fringe.
            ellipsoid(pb, h + hz * (0.075f * s) + hy * (0.075f * s) + hx * (0.03f * s), hx, hy, hz, v3(0.07f, 0.03f, 0.04f) * s, 0.02f * s,
                      MAT_HAIR, a->hair);
        }
        if (a->hair_style == 4)
        {
            // Bed hair: tufts sticking out.
            ellipsoid(pb, h + hy * (0.11f * s) + hx * (0.03f * s), hx, hy, hz, v3(0.04f, 0.035f, 0.03f) * s, 0.015f * s, MAT_HAIR, a->hair);
            ellipsoid(pb, h + hy * (0.10f * s) - hx * (0.05f * s) - hz * (0.03f * s), hx, hy, hz, v3(0.035f, 0.04f, 0.03f) * s, 0.015f * s,
                      MAT_HAIR, a->hair);
            ellipsoid(pb, h + hy * (0.06f * s) + hx * (0.10f * s) - hz * (0.02f * s), hx, hy, hz, v3(0.03f, 0.025f, 0.035f) * s, 0.015f * s,
                      MAT_HAIR, a->hair);
        }
        if (a->hair_style == 5)
        {
            // Ponytail.
            vec3 tie = h - hz * (0.11f * s) + hy * (0.04f * s);
            cone(pb, tie, 0.035f * s, tie - hz * (0.06f * s) - hy * (0.20f * s), 0.022f * s, 0.02f * s, MAT_HAIR, a->hair);
        }
    }

    // Beards.
    if (a->beard == 2)
    {
        vec3 c = h - hy * (0.068f * s) + hz * (0.035f * s);
        q = ellipsoid(pb, c, hx, hy, hz, v3(0.092f, 0.082f, 0.086f) * s, 0.02f * s, MAT_HAIR, a->hair);
        cut(q, normalize(hy * 1.0f - hz * 0.15f), h - hy * (0.035f * s));
        // Moustache.
        cone(pb, h + hz * (0.103f * s) - hy * (0.036f * s) - hx * (0.035f * s), 0.010f * s,
             h + hz * (0.110f * s) - hy * (0.030f * s), 0.012f * s, 0.01f * s, MAT_HAIR, a->hair);
        cone(pb, h + hz * (0.110f * s) - hy * (0.030f * s), 0.012f * s,
             h + hz * (0.103f * s) - hy * (0.036f * s) + hx * (0.035f * s), 0.010f * s, 0.01f * s, MAT_HAIR, a->hair);
    }
    if (a->beard == 3)
    {
        cone(pb, h + hz * (0.098f * s) - hy * (0.050f * s) - hx * (0.034f * s), 0.008f * s,
             h + hz * (0.109f * s) - hy * (0.036f * s), 0.011f * s, 0.008f * s, MAT_HAIR, a->hair);
        cone(pb, h + hz * (0.109f * s) - hy * (0.036f * s), 0.011f * s,
             h + hz * (0.098f * s) - hy * (0.050f * s) + hx * (0.034f * s), 0.008f * s, 0.008f * s, MAT_HAIR, a->hair);
    }

    build_hat(pb, v);
}

static void build_arm(prim_builder* pb, const visitor* v, int i)
{
    const skeleton* k = &v->sk;
    const appearance* a = &v->look;
    float s = a->scale;
    float r = a->limb_r;
    float side = (i == 0) ? -1.0f : 1.0f;
    vec3 upper_col = a->skin;
    vec3 fore_col = a->skin;
    int upper_pat = 0;
    float upper_param = 0.0f;
    gpu_prim* q;

    begin_group(pb, (i == 0) ? G_ARM_R : G_ARM_L);

    if (a->top_style == 2)
    {
        upper_col = a->top;
        upper_pat = 1;
        upper_param = 0.45f;
    }
    else if (a->top_style == 3 || a->top_style == 5 || a->top_style == 6)
    {
        upper_col = a->top;
        fore_col = a->top;
    }

    q = cone(pb, k->shoulder[i], 0.057f * s * r, k->elbow[i], 0.043f * s * r, 0.035f * s, MAT_CLOTH, upper_col);
    if (upper_pat == 1)
    {
        pattern(q, 1, a->skin, upper_param);
    }
    else if (a->top_style == 3 && a->top_pattern != 0)
    {
        pattern(q, a->top_pattern, a->top2, (a->top_pattern == 2) ? 0.075f : 0.05f);
    }
    if (upper_col.x == a->skin.x && upper_col.y == a->skin.y && upper_col.z == a->skin.z)
    {
        q->az[3] = (float)MAT_SKIN;
    }
    q = cone(pb, k->elbow[i], 0.042f * s * r, k->wrist[i], 0.031f * s * r, 0.025f * s, MAT_CLOTH, fore_col);
    if (a->top_style == 3 && a->top_pattern != 0)
    {
        pattern(q, a->top_pattern, a->top2, (a->top_pattern == 2) ? 0.075f : 0.05f);
    }
    if (fore_col.x == a->skin.x && fore_col.y == a->skin.y && fore_col.z == a->skin.z)
    {
        q->az[3] = (float)MAT_SKIN;
    }

    // A mitten-like hand with a thumb.
    {
        vec3 d = k->hand_dir[i];
        vec3 flat = normalize(cross(d, v3(0.0f, 1.0f, 0.0f)) + k->left * 0.001f);
        vec3 palm = normalize(cross(flat, d));
        vec3 c = k->wrist[i] + d * (0.048f * s * r);
        vec3 thumb_dir = flat * side;
        ellipsoid(pb, c, flat, palm, d, v3(0.038f, 0.018f, 0.052f) * (s * r), 0.014f * s, MAT_SKIN, a->skin);
        cone(pb, k->wrist[i] + d * (0.015f * s) + thumb_dir * (0.022f * s), 0.011f * s * r,
             k->wrist[i] + d * (0.055f * s) + thumb_dir * (0.04f * s) + palm * (0.01f * s), 0.010f * s * r, 0.01f * s, MAT_SKIN, a->skin);
    }
}

static void build_leg(prim_builder* pb, const visitor* v, int i)
{
    const skeleton* k = &v->sk;
    const appearance* a = &v->look;
    float s = a->scale;
    float r = a->leg_r;
    vec3 thigh_col = a->skin;
    vec3 shin_col = a->skin;
    gpu_prim* q;
    int mat_thigh = MAT_SKIN;
    int mat_shin = MAT_SKIN;

    begin_group(pb, (i == 0) ? G_LEG_R : G_LEG_L);

    if (a->bottom_style == 2 || a->bottom_style == 3)
    {
        thigh_col = a->bottom;
        shin_col = a->bottom;
        mat_thigh = MAT_CLOTH;
        mat_shin = MAT_CLOTH;
    }
    q = cone(pb, k->hip[i], 0.076f * s * r, k->knee[i], 0.052f * s * r, 0.04f * s, mat_thigh, thigh_col);
    if (a->bottom_style == 0)
    {
        // Boxer shorts down to mid-thigh.
        set4(q->color, a->bottom, 1.0f);
        set4(q->color2, a->skin, 0.42f);
        q->az[3] = (float)MAT_CLOTH;
        if (a->bottom_pattern == 6)
        {
            // Dots on boxers need the dotted colour too; keep it simple: plain leg ends.
            q->color[3] = 1.0f;
        }
    }
    else if (a->bottom_pattern != 0 && mat_thigh == MAT_CLOTH)
    {
        pattern(q, a->bottom_pattern, a->bottom2, 0.05f);
    }
    q = cone(pb, k->knee[i], 0.050f * s * r, k->ankle[i], 0.034f * s * r, 0.03f * s, mat_shin, shin_col);
    if (a->feet == 1 && mat_shin == MAT_SKIN)
    {
        // Socks pulled up the calf.
        pattern(q, 1, a->shoes, 0.70f);
    }
    else if (a->feet == 3)
    {
        pattern(q, 1, a->shoes, 0.62f);
    }
    else if (a->bottom_pattern != 0 && mat_shin == MAT_CLOTH)
    {
        pattern(q, a->bottom_pattern, a->bottom2, 0.05f);
    }

    // Foot: bare, socked, a fluffy slipper or a boot. Flat underneath.
    {
        vec3 fwd = normalize(k->toe[i] - k->ankle[i] + v3(0.0f, 0.04f, 0.0f));
        vec3 up = normalize(v3(0.0f, 1.0f, 0.0f) - fwd * fwd.y);
        vec3 side = cross(up, fwd);
        vec3 r3 = v3(0.044f, 0.036f, 0.118f);
        vec3 col = a->skin;
        int mat = MAT_SKIN;
        vec3 c;
        if (a->feet == 1)
        {
            col = a->shoes;
            mat = MAT_CLOTH;
        }
        else if (a->feet == 2)
        {
            col = a->shoes;
            mat = MAT_CLOTH;
            r3 = v3(0.055f, 0.045f, 0.13f);
        }
        else if (a->feet == 3)
        {
            col = a->shoes;
            mat = MAT_LEATHER;
            r3 = v3(0.054f, 0.05f, 0.135f);
        }
        c = k->ankle[i] + fwd * (0.065f * s) - up * (0.035f * s);
        q = ellipsoid(pb, c, side, up, fwd, r3 * s, 0.02f * s, mat, col);
        cut(q, -up, k->ankle[i] - up * (ANKLE_H * s + 0.002f));
    }
}

static void build_logs(prim_builder* pb, const visitor* v)
{
    vec3 a[MAX_CARRIED];
    vec3 b[MAX_CARRIED];
    int i;

    begin_group(pb, G_LOGS);
    // Held from the moment it is picked up (P_HOLD rises after) until it is let go.
    if (v->carried_count > 0 && !v->released)
    {
        visitor_carried_logs(v, a, b, MAX_CARRIED);
        for (i = 0; i < v->carried_count; i++)
        {
            const carried_log* c = &v->carried[i];
            gpu_prim* q = add_prim(pb);
            vec3 bark = (c->species == 1) ? v3(0.60f, 0.58f, 0.52f) : ((c->species == 2) ? v3(0.34f, 0.20f, 0.12f) : v3(0.26f, 0.21f, 0.16f));
            vec3 wood = (c->species == 1) ? v3(0.62f, 0.52f, 0.37f) : ((c->species == 2) ? v3(0.60f, 0.42f, 0.22f) : v3(0.46f, 0.33f, 0.19f));
            // One that had been in the fire before it rolled out is blackened.
            bark = lerp3(bark, v3(0.05f, 0.045f, 0.04f), saturatef(c->charring));
            wood = lerp3(wood, v3(0.07f, 0.055f, 0.045f), saturatef(c->charring));
            if (q != nullptr)
            {
                vec3 pith_a;
                vec3 pith_b;
                float radius;
                vec3 n_up;
                vec3 n_side;
                log_quarter_frame(a[i], b[i], c->radius, c->cut, &pith_a, &pith_b, &radius, &n_up, &n_side);
                set4(q->a, pith_a, radius);
                set4(q->b, pith_b, radius);
                set4(q->ax, any_perp(normalize(b[i] - a[i])), 0.0f);
                if (c->cut == LOG_ROUND)
                {
                    set4(q->ay, v3(0.0f, 1.0f, 0.0f), (float)T_CYLINDER);
                    set4(q->az, v3(0.0f, 0.0f, 1.0f), (float)MAT_WOOD);
                }
                else
                {
                    // The split faces' inward normals ride in ay and az.
                    set4(q->ay, n_up, (float)T_QUARTER);
                    set4(q->az, n_side, (float)MAT_WOOD);
                }
                set4(q->color, bark, 7.0f);
                set4(q->color2, wood, 0.0f);
            }
        }
    }
}

static void group_bound(const gpu_prim* prims, int first, int count, float out[4])
{
    vec3 lo = v3(1e9f, 1e9f, 1e9f);
    vec3 hi = v3(-1e9f, -1e9f, -1e9f);
    float blend = 0.0f;
    int i;

    for (i = first; i < first + count; i++)
    {
        const gpu_prim* q = &prims[i];
        int type = (int)q->ay[3];
        vec3 pts[2];
        float rad[2];
        int n = 2;
        int j;
        blend = fmaxf(blend, q->ax[3]);
        if (type == T_ELLIPSOID)
        {
            float r = fmaxf(q->b[0], fmaxf(q->b[1], q->b[2]));
            pts[0] = v3(q->a[0], q->a[1], q->a[2]);
            rad[0] = r;
            n = 1;
        }
        else
        {
            pts[0] = v3(q->a[0], q->a[1], q->a[2]);
            pts[1] = v3(q->b[0], q->b[1], q->b[2]);
            rad[0] = q->a[3];
            rad[1] = q->b[3];
        }
        for (j = 0; j < n; j++)
        {
            lo.x = fminf(lo.x, pts[j].x - rad[j]);
            lo.y = fminf(lo.y, pts[j].y - rad[j]);
            lo.z = fminf(lo.z, pts[j].z - rad[j]);
            hi.x = fmaxf(hi.x, pts[j].x + rad[j]);
            hi.y = fmaxf(hi.y, pts[j].y + rad[j]);
            hi.z = fmaxf(hi.z, pts[j].z + rad[j]);
        }
    }
    {
        // Padded by the group's widest blend: the shader skips groups whose
        // sphere a ray misses, which is only exact if nothing outside the
        // sphere is close enough to blend with a neighbouring group.
        vec3 c = (lo + hi) * 0.5f;
        float r = length(hi - lo) * 0.5f + blend + 0.01f;
        set4(out, c, r);
    }
}

int visitor_build_prims(const visitor* v, gpu_prim* prims, int max_prims, float groups[MAX_GROUPS][4],
                        float ranges[MAX_GROUPS][4], int* group_count, float bound[4])
{
    prim_builder pb;
    int g;
    int n = 0;
    vec3 lo = v3(1e9f, 1e9f, 1e9f);
    vec3 hi = v3(-1e9f, -1e9f, -1e9f);

    memset(&pb, 0, sizeof(pb));
    pb.prims = prims;
    pb.max = max_prims;
    if (v->look.model == nullptr)
    {
        build_torso(&pb, v);
        build_head(&pb, v);
        build_arm(&pb, v, 0);
        build_arm(&pb, v, 1);
        build_leg(&pb, v, 0);
        build_leg(&pb, v, 1);
    }
    else if (v->look.hat != 0)
    {
        // The 3D person is drawn by the renderer; only a hat is added here.
        begin_group(&pb, G_HEAD);
        build_hat(&pb, v);
    }
    build_logs(&pb, v);

    for (g = 0; g < G_COUNT; g++)
    {
        if (pb.group_count[g] > 0)
        {
            group_bound(prims, pb.group_first[g], pb.group_count[g], groups[n]);
            ranges[n][0] = (float)pb.group_first[g];
            ranges[n][1] = (float)pb.group_count[g];
            ranges[n][2] = 0.0f;
            ranges[n][3] = 0.0f;
            lo.x = fminf(lo.x, groups[n][0] - groups[n][3]);
            lo.y = fminf(lo.y, groups[n][1] - groups[n][3]);
            lo.z = fminf(lo.z, groups[n][2] - groups[n][3]);
            hi.x = fmaxf(hi.x, groups[n][0] + groups[n][3]);
            hi.y = fmaxf(hi.y, groups[n][1] + groups[n][3]);
            hi.z = fmaxf(hi.z, groups[n][2] + groups[n][3]);
            n++;
        }
    }
    *group_count = n;
    {
        vec3 c = (lo + hi) * 0.5f;
        set4(bound, c, length(hi - lo) * 0.5f + 0.02f);
    }
    return pb.count;
}

/*
 * The capsule standing in for a foot in the shadows: from the back of the
 * heel to just past the ball of the foot, along the sole, as the foot is
 * posed. The foot's pitch (it rolls heel first, then up onto its ball)
 * comes from the ankle and the toe joint, compared with where they lie
 * on a flat foot.
 */
static void foot_capsule(vec3 ankle, vec3 toe, const avatar_dims* dm, float s, float a[4], float b[4])
{
    // The flat foot in its own plane, from the floor under the ankle: x forward, y up.
    float fx = dm->toe_fwd;
    float fy = dm->toe_up - dm->ankle_h;
    float fl = sqrtf(fx * fx + fy * fy);
    float l1x = fx / fl;
    float l1y = fy / fl;
    float rh = 0.035f * s;
    float rt = 0.03f * s;
    float hx = -HEEL_BACK * s + rh;
    float hy = rh - dm->ankle_h;
    float tx = dm->toe_fwd + 0.02f * s;
    float ty = rt - dm->ankle_h;
    // The same plane as posed: e1 along ankle to toe, e2 across it, upwards.
    vec3 e1 = normalize(toe - ankle);
    vec3 e2 = normalize(cross(e1, cross(v3(0.0f, 1.0f, 0.0f), e1)));
    vec3 heel = ankle + e1 * (hx * l1x + hy * l1y) + e2 * (hy * l1x - hx * l1y);
    vec3 tip = ankle + e1 * (tx * l1x + ty * l1y) + e2 * (ty * l1x - tx * l1y);

    set4(a, heel, rh);
    set4(b, tip, rt);
}

int visitor_shadow_caps(const visitor* v, float caps[MAX_CAPS * 2][4])
{
    const skeleton* k = &v->sk;
    float s = v->look.scale;
    int n = 0;
    int i;

    set4(caps[n * 2], k->pelvis, 0.15f * s + v->look.belly * 0.5f);
    set4(caps[n * 2 + 1], k->neck, 0.15f * s);
    n++;
    set4(caps[n * 2], k->head, 0.11f * s);
    set4(caps[n * 2 + 1], k->head + k->hy * 0.02f, 0.11f * s);
    n++;
    for (i = 0; i < 2; i++)
    {
        set4(caps[n * 2], k->shoulder[i], 0.05f * s);
        set4(caps[n * 2 + 1], k->elbow[i], 0.04f * s);
        n++;
        set4(caps[n * 2], k->elbow[i], 0.04f * s);
        set4(caps[n * 2 + 1], k->wrist[i], 0.035f * s);
        n++;
        set4(caps[n * 2], k->hip[i], 0.07f * s);
        set4(caps[n * 2 + 1], k->knee[i], 0.05f * s);
        n++;
        set4(caps[n * 2], k->knee[i], 0.05f * s);
        set4(caps[n * 2 + 1], k->ankle[i], 0.04f * s);
        n++;
        // The feet: without them the shadow began at the ankles, well off
        // the ground, and in a low light it fell short of the feet.
        foot_capsule(k->ankle[i], k->toe[i], &v->look.dims, s, caps[n * 2], caps[n * 2 + 1]);
        n++;
    }
    if (!v->released && v->carried_count > 0)
    {
        vec3 a[MAX_CARRIED];
        vec3 b[MAX_CARRIED];
        visitor_carried_logs(v, a, b, MAX_CARRIED);
        set4(caps[n * 2], a[0], 0.09f);
        set4(caps[n * 2 + 1], b[0], 0.09f);
        n++;
    }
    return n;
}
