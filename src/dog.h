/*
 * Fireplace - little dogs that come by at night.
 *
 * Now and then after dark two small dogs come in from the sides of the
 * shore. They nose about the ground and the props, notice each other, touch
 * noses and circle to sniff each other's rear. Then one mounts the other and
 * humps away, and they scurry off. Without the cheeky gags they play
 * instead: a play bow and a chase.
 *
 * Each dog is a few dozen distance primitives (character.hlsl) in dark fur,
 * so against the night they show mostly as a silhouette, rimmed by the
 * firelight. The legs step for real: a paw stays where it was put down
 * until its turn in the gait (walk, trot or gallop) comes round, and the
 * legs reach it by inverse kinematics.
 *
 * Like the rest of the world this runs at a fixed step, from its own random
 * stream, so /render replays it exactly.
 */
#pragma once

#include "mathx.h"
#include "renderer.h"

#define DOG_COUNT 2
#define DOG_MAX_PATH 10
#define DOG_MAX_OBSTACLES 32
#define DOG_PRIMS 32           /* primitives a dog is drawn with, at most */
#define DOG_CAPS 6             /* shadow capsules a dog casts */

/* dog_look::ears */
#define EARS_PRICKED 0
#define EARS_FLOPPY 1

/* dog_look::tail */
#define TAIL_UP 0              /* carried up and over a little */
#define TAIL_CURL 1            /* curled over the back */
#define TAIL_STUB 2
#define TAIL_LOW 3             /* carried low, as a dachshund's */

enum dog_breed
{
    BREED_TERRIER,
    BREED_DACHSHUND,
    BREED_CHIHUAHUA,
    BREED_CORGI,
    BREED_PUG,
    BREED_BEAGLE,
    BREED_COUNT
};

/* Something on the ground to keep clear of: a capsule from a to b (y ignored) of radius r. */
struct dog_obstacle
{
    vec3 a;
    vec3 b;
    float r;
};

/* A dog's build, all in metres, from its breed with a little variation. */
struct dog_look
{
    int breed;
    float height;             // at the withers
    float length;             // shoulder joint to hip joint
    float depth;              // the chest, withers to brisket
    float width;              // half the body's width
    float elbow;              // height of the elbow off the ground (standing)
    float head;               // the cranium's radius
    float snout;              // the muzzle's length
    float snout_r;            // the muzzle's radius at its base
    float neck;               // the neck's length
    int ears;                 // EARS_*
    float ear;                // the ear's length
    int tail;                 // TAIL_*
    float tail_len;
    float upper[2];           // front: upper arm, forearm; the pastern is below
    float lower[2];           // hind: thigh, shank; the hock is below
    float pastern;            // front: wrist to paw
    float hock;               // hind: hock to paw
    float shoulder_y;         // height of the shoulder joint, standing
    float hip_y;              // height of the hip joint, standing
    float pace;               // how fast its legs cycle for a given speed (small dogs patter)
    vec3 fur;
    vec3 fur2;                // the chest, muzzle and paws
};

/* One leg: where its paw is and whether it is stepping. Legs are LF, RF, LH, RH. */
struct dog_leg
{
    vec3 paw;                 // the paw now
    vec3 lift;                // where it left the ground
    vec3 land;                // where it will come down
    float swing;              // 0..1 through a step, or -1 planted
    float swing_time;         // seconds the step takes
    float last_psi;           // its place in the gait last step, to see the swing window open
    bool due;                 // its turn to step has come and it has not gone yet
    bool locked;              // this step keeps time with the gait (else it takes swing_time)
    int lift_gait;            // the gait it lifted in
    vec3 top;                 // shoulder or hip joint (world), from the last pose
    vec3 mid;                 // elbow or stifle
    vec3 low;                 // wrist or hock
    vec3 pad;                 // the middle of the paw as drawn (on the ground, or holding on)
};

/* The body as it is drawn this step (world coordinates). */
struct dog_skeleton
{
    vec3 fwd;                 // the body's heading on the ground
    vec3 left;
    vec3 shoulder;            // between the shoulder joints
    vec3 hip;                 // between the hip joints
    vec3 spine;               // from the hips to the shoulders, unit
    vec3 up;                  // the body's up, square to the spine
    vec3 neck_base;
    vec3 head;                // the head's pivot (top of the neck)
    vec3 head_fwd;            // the head's own axes
    vec3 head_up;
    vec3 head_left;
    vec3 nose;
    vec3 tail[4];             // base to tip
};

struct dog
{
    dog_look look;
    bool active;              // on the shore (or coming or going)
    bool gone;                // has left for good
    float start_delay;        // seconds before it comes in

    // Where it is and how it moves.
    vec3 pos;                 // on the ground under the middle of the body
    float yaw;                // heading: atan2(dx, dz), 0 = towards the camera
    vec3 vel;                 // over the ground
    float speed;              // along its heading, when it walks a path or stands
    float yaw_rate;
    int drive;                // DRIVE_*
    vec3 path[DOG_MAX_PATH];
    int path_count;
    int path_next;
    float cruise;             // speed for this walk
    float final_yaw;          // turn to this on arrival, if has_final_yaw
    bool has_final_yaw;
    vec3 hold_pos;            // DRIVE_HOLD: where to be, and facing
    float hold_yaw;
    float hold_speed;         // how fast it may move to get there
    bool arrived;

    // The legs.
    int gait;                 // GAIT_*
    float phase;              // 0..1 round the gait cycle
    float freq;               // cycles a second now
    dog_leg legs[4];

    // The body.
    float drop_front;         // how far the chest is lowered (m)
    float drop_hind;
    float bow;                // play bow, 0..1
    float bob;                // the gait's rise and fall (m)
    float pitch_bob;          // and its rocking (radians)
    float flex;               // galloping spine flex, -1..1

    // The head: sniffing the ground, or looking at something.
    float sniff;              // 0 head up .. 1 nose to the ground (eased)
    float sniff_want;
    vec3 sniff_at;            // where the nose goes
    vec3 sniff_now;           // and where it is going now, following that
    vec3 look_at;
    bool looking;
    float head_yaw;           // relative to the body, smoothed
    float head_pitch;
    float neck_pitch;
    float twitch;             // sniffing jitter (m)
    vec3 nose_now;            // where the nose is, after the pose
    float ear_perk;           // 1 pricked and forward, 0 laid back
    float ear_swing[2];       // floppy ears' swing (radians) and its speed
    float ear_vel[2];
    vec3 last_head;           // to swing the ears from the head's movement
    vec3 last_head_vel;
    float tail_wag;           // amplitude, radians
    float tail_raise;         // -1 tucked .. 1 up
    float tail_phase;
    float tail_rate;          // wags a second

    // Mounting another dog (the one in front, the other index).
    float mount;              // 0..1
    int partner;
    float hump_phase;
    float hump_rate;
    float hump_amp;
    float shuffle_timer;
    float jostle;             // the one mounted is pushed about (m along its heading)

    dog_skeleton sk;
};

/* What the pair is up to. */
enum dog_stage
{
    DS_WANDER,
    DS_NOTICE,
    DS_MEET,
    DS_GREET,
    DS_CIRCLE,
    DS_LINE_UP,
    DS_MOUNT,
    DS_HUMP,
    DS_PART,
    DS_BOW,
    DS_LEAVE,
    DS_DONE
};

struct dog_scene
{
    bool active;
    bool cheeky;
    dog dogs[DOG_COUNT];
    int stage;
    float stage_time;         // seconds in this stage
    float time;               // seconds since it began
    float view_slope;         // tan of half the wide view's width (the close view is CLOSE_ZOOM narrower)

    // Wandering: the spots each dog sniffs at.
    vec3 spots[DOG_COUNT][4];
    vec3 spot_nose[DOG_COUNT][4];
    int spot_count[DOG_COUNT];
    int spot_next[DOG_COUNT];
    float spot_timer[DOG_COUNT];
    int spots_done[DOG_COUNT];
    int noticer;              // the one that noticed first

    // Meeting, circling and the rest.
    vec3 meet;
    vec3 circle_from[DOG_COUNT];  // where each stood when they began to circle
    float circle_angle;
    float circle_dir;
    float approach_len;       // how far the mounting one had to come up behind
    float pause_at;           // the pause for breath part way through
    vec3 get_off;             // where the mounting one backs off to
    int mounter;
    float stage_len;          // how long this stage lasts, where it is timed
    float look_back_at;       // when the one mounted looks round, and out at the camera
    float look_out_at;
    int exit_side[DOG_COUNT];
    float exit_z[DOG_COUNT];  // the lane each runs off along
    float bolt_delay[DOG_COUNT];
    int bower;
    vec3 bow_at[DOG_COUNT];   // where each stands for the play bow (y < 0 until chosen)
    float bow_yaw;            // the bower's heading then

    dog_obstacle obstacles[DOG_MAX_OBSTACLES];
    int obstacle_count;
};

/*
 * Start the pair now. breed < 0 picks at random (the two differ). view_slope
 * is the wide view's tan(half width), so they come in from out of sight.
 * cheeky: one mounts the other; otherwise they play.
 */
void dog_scene_start(dog_scene* s, int breed_a, int breed_b, bool cheeky, float view_slope, rng_state* rng);

/* Set what they walk round: the fire's ring is always added; props and stray logs come from the world. */
void dog_scene_obstacles(dog_scene* s, const dog_obstacle* obs, int count);

/* Advance by dt. */
void dog_scene_step(dog_scene* s, float dt, rng_state* rng);

/* Send them off now, at a run (a visitor is coming). */
void dog_scene_flee(dog_scene* s, rng_state* rng);

/*
 * One dog's primitives, a figure of its own: after prims[0..first) (its
 * ranges count from the start of the shared buffer), in its groups (four),
 * and the bounding sphere round them all. Returns how many primitives it
 * added: none for a dog not on the shore.
 */
int dog_build_prims(const dog* d, gpu_prim* prims, int first, int max_prims, float groups[MAX_GROUPS][4],
                    float ranges[MAX_GROUPS][4], int* group_count, float bound[4]);

/* One dog's shadow capsules ([2i] = a, radius; [2i + 1] = b, radius); returns how many (up to DOG_CAPS). */
int dog_shadow_caps(const dog* d, float caps[][4]);

/* A breed by name (as for /render's breeds=), or -1. */
int dog_breed_from_name(const char* name);
