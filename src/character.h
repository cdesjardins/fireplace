/*
 * The visitors: who they are, how they move, and what they get up to.
 *
 * A visit is a script of keyframed animation tracks (root position, facing,
 * spine, head, hand targets, facial expression, ...) plus timed events
 * (drop the logs, fart, tap the glass, ...). Every tick the tracks are
 * evaluated into a pose, a procedural walk cycle and two-bone IK turn that
 * into a skeleton, and the skeleton plus the visitor's looks become the
 * signed-distance primitives the character shader draws.
 */
#pragma once

#include "avatar.h"
#include "mathx.h"
#include "renderer.h"

enum who_id
{
    WHO_HANK,          // pot belly, vest and boxers
    WHO_DAVE,          // bathrobe and bed hair
    WHO_LUMBERJACK,    // flannel, beard and beanie
    WHO_GRANDPA,       // cardigan and slippers
    WHO_LADY_RED,      // red underwear
    WHO_LADY_BLONDE,   // black underwear
    WHO_LADY_PJ,       // flannel pyjamas (the tame option)
    WHO_COUNT
};

enum gag_id
{
    GAG_NONE,          // just tends the fire, wipes brow
    GAG_FART,
    GAG_SCRATCH,
    GAG_STARE,         // walks up to the screen and taps on the glass
    GAG_WARM_BUTT,
    GAG_STRETCH,
    GAG_KISS,
    GAG_COUNT
};

enum param_id
{
    P_X,
    P_Z,
    P_DROP,            // pelvis lowered (m)
    P_YAW,             // 0 = facing the camera, pi = facing the fire, +pi/2 = walking right
    P_SPINE_PITCH,     // forward bend (rad)
    P_SPINE_ROLL,
    P_HEAD_PITCH,      // nod down (rad)
    P_HEAD_YAW,
    P_HEAD_ROLL,
    P_LOOK_CAM,        // 0..1 head turned to look out of the screen
    P_PUPIL_CAM,       // 0..1 eyes on the viewer
    P_HAND_R_X,        // hand targets in the body frame (x = the figure's left, y up, z forward)
    P_HAND_R_Y,
    P_HAND_R_Z,
    P_HAND_R_W,        // 0 = hanging/swinging arm, 1 = at the target
    P_HAND_L_X,
    P_HAND_L_Y,
    P_HAND_L_Z,
    P_HAND_L_W,
    P_BROW_L,          // -1 frown .. +1 raised
    P_BROW_R,
    P_EYE_L,           // openness 0..1.3
    P_EYE_R,
    P_SMILE,           // -1 .. 1
    P_MOUTH_O,         // 0..1
    P_SCRATCH,         // oscillate the right hand
    P_FAN,             // oscillate the left hand side to side
    P_WAVE,            // oscillate the left hand like a wave
    P_PAT,             // both hands patting the backside
    P_SHRUG,
    P_HIP_SWAY,
    P_TIPTOE,
    P_BLUSH,
    P_HOLD,            // 1 while the logs are carried
    P_SPEED,           // walk cycle stride scale (running)
    P_BELLY_LAUGH,
    P_PUCKER,          // lips pursed for a kiss
    P_FIST_R,          // -1 = fingers straight, 0 = relaxed, 1 = a fist
    P_FIST_L,
    P_ELBOW_UP_R,      // -1 = tucked in front of the chest, 0 = natural, 1 = raised out to the side
    P_PALM_R,          // forearm roll: -1 = palm down, 0 = palm in (thumb up), 1 = palm up
    P_PALM_L,
    P_WRIST_R,         // wrist bend (rad): + towards the palm, - back
    P_WRIST_L,
    P_GRIP,            // 0 = carried logs rest on the forearms, 1 = held in the hands (picking one up)
    P_COUNT
};

enum ease_id
{
    EASE_SMOOTH,
    EASE_LINEAR,
    EASE_WALK,         // constant speed, slowing to a stop
    EASE_WALK_START,   // speeding up from a stop, constant after
    EASE_SNAP,         // fast in, settles
    EASE_WALK_BOTH     // speeding up from a stop, constant, slowing to a stop
};

enum event_id
{
    EV_RELEASE_LOGS,
    EV_FART,
    EV_FLARE,
    EV_CLAP,
    EV_KISS,
    EV_SMOKE_BUTT,
    EV_PICK_UP,        // takes the log with id arg off the ground (a stray, outside the ring)
    EV_COUNT
};

// Room for a gag plus fetching stray logs back into the pit.
#define MAX_KEYS 96
#define MAX_EVENTS 24
#define MAX_CARRIED 3
#define MAX_STRAYS 3

/* How one visitor moves, drawn once per visit (character.cpp). */
enum quirk_id
{
    Q_SEED,            // offsets the idle noise
    Q_ARM_SWING,       // how far the arms swing when walking (1 = typical)
    Q_ARM_ASYM,        // one arm swings more than the other
    Q_BREATH,          // seconds per breath
    Q_SHIFT,           // seconds per weight shift from foot to foot
    Q_ELBOW,           // relaxed elbow bend (rad)
    Q_HAND_LAG,        // seconds the second hand trails the first in two-handed moves
    Q_LEAD_HAND,       // 0 = the right hand leads, 1 = the left
    Q_COUNT
};

struct anim_key
{
    float t0;
    float dur;
    float value;
    int ease;
};

struct anim_track
{
    float init;
    anim_key keys[MAX_KEYS];
    int count;
};

struct script_event
{
    float t;
    int type;
    int arg;               // EV_PICK_UP: the log's id
};

struct appearance
{
    const avatar_model* model;   // the 3D person, or nullptr to draw the stand-in figure
    const char* variant;         // texture variant baked for the model (other underwear), or nullptr
    avatar_dims dims;            // body measurements the walk and the reach use
    float scale;          // 1 = a 1.75 m man
    bool female;
    float shoulder_w;     // half widths (m, before scale)
    float hip_w;
    float chest_r;        // chest ellipsoid half width
    float belly;          // forward bulge of the belly
    float bust;           // 0 = none
    float butt;
    float limb_r;         // arm thickness
    float leg_r;
    float head_r;
    float walk_speed;     // m/s
    float hunch;          // resting forward bend
    float sway;           // hip sway when walking
    vec3 skin;
    vec3 hair;
    vec3 iris;
    vec3 top;
    vec3 top2;
    vec3 bottom;
    vec3 bottom2;
    vec3 shoes;
    vec3 lips;
    int hair_style;       // 0 bald, 1 short, 2 long, 3 bald with fringe, 4 messy, 5 ponytail
    int beard;            // 0 none, 1 stubble, 2 full, 3 moustache
    int top_style;        // 0 bare, 1 vest, 2 t-shirt, 3 long sleeves, 4 bra, 5 robe, 6 cardigan
    int top_pattern;      // 0 solid, 2 plaid, 3 stripes, 6 dots
    int bottom_style;     // 0 boxers, 1 briefs/panties, 2 long trousers, 3 pyjama bottoms
    int bottom_pattern;
    int feet;             // 0 bare, 1 socks, 2 slippers, 3 boots
    int hat;              // 0 none, 1 beanie
    bool glasses;
};

struct carried_log
{
    float radius;
    float length;
    float seed;
    int species;
    int cut;              // LOG_ROUND, LOG_QUARTER_A or LOG_QUARTER_B (world_dims.h)
    // A log picked up off the ground keeps how far it had burnt.
    float radius0;
    float length0;
    float mass;           // 1 = fresh
    float heat;
    float charring;
    // Picked up: its axis as it lay, in the body frame (x left, y up, z
    // forward), held so until it is lifted (P_GRIP); zero for the visitor's own.
    vec3 lie;
};

/* A log lying outside the ring that a visitor could put back (the world finds them). */
struct stray_log
{
    vec3 a;               // end centres
    vec3 b;
    float radius;
    int id;               // log_body.id
};

/* The posed skeleton in world space. x axes point to the figure's left. */
struct skeleton
{
    vec3 root;
    vec3 fwd;
    vec3 left;
    vec3 pelvis;
    vec3 px;
    vec3 py;
    vec3 pz;
    vec3 chest;
    vec3 cx;
    vec3 cy;
    vec3 cz;
    vec3 neck;
    vec3 head;
    vec3 hx;
    vec3 hy;
    vec3 hz;
    vec3 shoulder[2];      // [0] = right, [1] = left
    vec3 elbow[2];
    vec3 wrist[2];
    vec3 hand_dir[2];
    vec3 goal[2];          // where the script wants the palm, even out of reach
    vec3 hip[2];
    vec3 knee[2];
    vec3 ankle[2];
    vec3 toe[2];
    vec3 look;             // where the eyes look (world point)
    float breath;          // -1 breathed out .. 1 breathed in
};

struct visitor
{
    bool active;
    float t;
    float end_time;
    int who;
    int gag;
    float side;            // -1 entered from the left, +1 from the right
    appearance look;
    anim_track tracks[P_COUNT];
    script_event events[MAX_EVENTS];
    int event_count;
    int next_event;
    carried_log carried[MAX_CARRIED];
    int carried_count;
    bool released;
    float glass_z;         // where the screen "glass" is for the stare gag
    float view_half;       // the horizontal tan(half field of view) they were sent in with
    float stand_x;         // where they stand to tend the fire (z = STAND_Z)
    bool tidy_due;         // scripted up to tidy_time; the world then says which logs to pick up
    float tidy_time;

    float quirk[Q_COUNT];

    // State carried between ticks.
    float params[P_COUNT];
    float dt;              // the last tick's length (s)
    float spine_pitch;     // the bend as the body carries it out, lagging and settling (rad)
    float spine_rate;
    float wrist_lag[2][2]; // [hand][flex, side bend]: how far each hand trails its forearm (rad)
    float wrist_rate[2][2];
    vec3 fore_prev[2];     // last tick's forearm directions
    bool settled;          // the lagging state above has been started
    float gaze_yaw;        // the eyes' small darting look about (rad)
    float gaze_pitch;
    float saccade_timer;
    float walk_phase;
    float walk_amount;
    vec3 walk_dir;         // the way the root last moved (kept through a stop)
    float prev_x;
    float prev_z;
    float prev_yaw;
    float turn_phase;
    float blink_timer;
    float blink;
    skeleton sk;
    avatar_pose pose;      // the model posed (when look.model is set)
};

/* Something the world should react to this tick. */
struct visit_event
{
    int type;
    vec3 pos;
    int arg;
};

const char* who_name(int who);
const char* gag_name(int gag);
int who_from_name(const char* name);
int gag_from_name(const char* name);

/*
 * Start a visit. view_half_slope is the horizontal tan(half field of view),
 * which says where off-screen is. The visitor walks round the strays (logs
 * lying outside the ring) on the way in. The script runs as far as putting
 * their own logs on the fire; then visitor_tidy_due() turns true.
 */
void visitor_begin(visitor* v, int who, int gag, float side, int log_count, float view_half_slope, const stray_log* strays,
                   int stray_count, rng_state* rng);

/* The visitor has seen to the fire and the rest of the visit can be scripted. */
bool visitor_tidy_due(const visitor* v);

/*
 * Script the rest of the visit: pick up each of the strays (nearest first,
 * up to MAX_STRAYS) and put it on the fire, then the gag, then leave. The
 * world gives the visitor each log as the EV_PICK_UP for it fires.
 */
void visitor_tidy(visitor* v, const stray_log* strays, int stray_count, rng_state* rng);

/* Advance by dt. Writes the events that fired into out (up to max) and returns how many. */
int visitor_update(visitor* v, float dt, rng_state* rng, visit_event* out, int max);

/*
 * A cut for a new log of this species: most firewood is split, but birch is
 * often burnt in thin rounds.
 */
int log_pick_cut(rng_state* rng, int species);

/*
 * Where a log of this cut lies across its capsule (a to b, radius r): the
 * pith line (pa to pb), the radius round it, and the split faces' inward
 * normals (zero for a round). The fire and figure shaders repeat this.
 */
void log_quarter_frame(vec3 a, vec3 b, float r, int cut, vec3* pa, vec3* pb, float* radius, vec3* n_up, vec3* n_side);

/* World transforms of the carried logs (end centres) while they are held. */
void visitor_carried_logs(const visitor* v, vec3* a, vec3* b, int max);

/* Distance primitives for the shader, grouped, with each group's bounding sphere. */
int visitor_build_prims(const visitor* v, gpu_prim* prims, int max_prims, float groups[MAX_GROUPS][4],
                        float ranges[MAX_GROUPS][4], int* group_count, float bound[4]);

/* Capsules standing in for the body in the floor shadow. Returns the count. */
int visitor_shadow_caps(const visitor* v, float caps[MAX_CAPS * 2][4]);

/* Pick a gag that suits the visitor (and the cheeky setting). */
int visitor_pick_gag(int who, bool cheeky, int last_gag, rng_state* rng);

/* The 3D model (and texture variant, or nullptr) a visitor wears; model is nullptr if it is missing. */
void visitor_model_for(int who, const avatar_model** model, const char** variant);
