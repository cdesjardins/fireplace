/*
 * The world: the logs and how they burn, settle and fall, the coal bed,
 * sparks and puffs, the visitors who come by to feed the fire, the little
 * dogs that come by at night, and the turning of the day and the night sky
 * (the sun, the moon, the stars and shooting stars).
 *
 * Everything here runs on the CPU at a fixed step (WORLD_DT), deterministic
 * for a given seed, so /render can replay a moment exactly. Each step it
 * also produces the line emitters that feed the GPU fire simulation.
 */
#pragma once

#include <stdint.h>

#include "character.h"
#include "dog.h"
#include "mathx.h"
#include "renderer.h"

#define WORLD_DT (1.0f / 120.0f)

struct world_config
{
    float visit_minutes;      // mean time between visits
    bool cheeky;              // allow the rude gags and the underwear
    float day_minutes;        // length of a day and its night; 0 = the real clock's 24 hours
};

/* Knobs of the fire simulation, exposed so /render can try values. */
struct fire_tuning
{
    float buoyancy;
    float smoke_weight;
    float vorticity;
    float turbulence;
    float burn_rate;
    float heat_per_fuel;
    float smoke_per_fuel;
    float cooling;
    float radiative;
    float jet;
    float emit;               // overall strength of the log emitters
    float thickness;          // emitter band thickness scale
    float smoke_decay;
    float fuel_decay;
    float damping;
};

struct log_body
{
    vec3 p[2];                // ends (centres of the end faces)
    vec3 prev[2];             // positions one step ago (the velocity, PBD style)
    float radius;
    float radius0;            // when it was put on the fire
    float length;
    float length0;
    float mass;               // fraction of the wood left, 1 = fresh
    float heat;               // 0 cold .. 1 burning hard
    float charring;           // 0 fresh bark .. 1 black
    float seed;
    int species;              // 0 oak, 1 birch, 2 pine
    int cut;                  // LOG_ROUND, LOG_QUARTER_A or LOG_QUARTER_B (world_dims.h)
    float fall_speed;        // fastest recent downward speed, for landing thuds
    float rest_time;          // how long it has been still (it sleeps after a while)
    bool sleeping;
    float pop_timer;          // pine and birch pop and spit
    int id;                   // stays with the log (and one half of it broken), so a visitor can name it
};

enum particle_kind
{
    PK_SPARK,
    PK_PUFF,
    PK_HEART
};

struct world_particle
{
    vec3 pos;
    vec3 vel;
    float size;
    float grow;               // size growth (m/s)
    int kind;
    vec3 color;
    float alpha;
    float age;                // seconds
    float life;               // seconds
    float heat;               // sparks: 1 = white hot
    float seed;
    float buoyancy;           // upward acceleration (m/s^2)
    float drag;
    bool bounce;              // sparks that may bounce on the ground
};

/* One of the ring's stones (the shaders get the same, frame_constants::stones). */
struct pit_stone
{
    vec3 c;                   // centre
    float top;                // height of its top
    vec3 tan;                 // along the ring
    vec3 rad;                 // out from the pit's centre
    vec3 r;                   // half-sizes: along, up, out
    float boxy;               // 0 = egg-shaped, 1 = blocky
};

/* A shooting star, between two directions in the sky. */
struct meteor
{
    vec3 a;
    vec3 b;
    float age;                // seconds
    float life;
    float brightness;         // above 1: a fireball
    bool active;
};

/* Fart gas on its way to the fire. */
struct gas_cloud
{
    bool active;
    vec3 pos;
    vec3 vel;
    float amount;
};

struct world
{
    world_config cfg;
    fire_tuning tune;
    rng_state rng;
    rng_state sky_rng;        // the sky's own, so the fire plays out the same at any time of day
    uint64_t seed;
    double time;              // seconds since start
    float burn_scale;         // 1 at a one-hour visit interval
    double day_time;          // time of day, 0..1 from midnight
    double day_number;        // days so far, for the moon's phase
    float wind;               // ripples on the lake, 0 = flat calm
    pit_stone stones[RING_STONES];
    meteor meteors[MAX_METEORS];
    float meteor_wait;        // seconds to the next shooting star
    float view_half_slope;    // tan of half the horizontal field of view, where off-screen begins
    float view_wide;          // 0 = zoomed in on the fire, 1 = the whole shore
    float view_hold;          // seconds to stay wide after a visitor has gone
    int view_force;           // -1 = follow the visits, 0 = always close, 1 = always wide

    log_body logs[MAX_LOGS];
    int log_count;
    int next_log_id;
    float coal;               // coal bed, 0 .. ~1.2
    float coal_glow;
    float fire_level;         // smoothed overall brightness 0 .. ~1.3
    float flare;              // a sudden flare-up, decaying

    visitor vis;
    double next_visit;
    int last_who;
    int last_gag;
    int next_who;            // chosen a few seconds before the visit so the model can load, or -1
    float butt_smoke;         // seconds of smoke left from a too-warm backside
    gas_cloud gas;

    world_particle parts[MAX_PARTICLES];
    int part_count;
    float spark_accum;

    dog_scene dogs;
    rng_state dog_rng;        // the dogs' own, so the rest plays out the same whether they come or not
    double next_dogs;         // when the dogs may next come, if it is dark and nobody is about
    dog_obstacle props[DOG_MAX_OBSTACLES];    // what stands on the shore, for the dogs to walk round
    int prop_count;
};

/* Default tuning of the fire. */
void fire_tuning_defaults(fire_tuning* t);

/*
 * Set up a fire part way through its burn: stage 0 = just fed, 1 = burnt
 * down and due for more wood, at day_time (0..1 from midnight) on day
 * day_number. The logs are settled before this returns.
 */
void world_init(world* w, const world_config* cfg, uint64_t seed, float stage, double day_time, double day_number);

/* Advance by WORLD_DT. */
void world_step(world* w);

/*
 * Start a visit now (if nobody is in the room). who / gag / side < 0 pick at
 * random; side 0 = from the left, 1 = from the right.
 */
bool world_summon(world* w, int who, int gag, int side);

/* The widest output's horizontal tan(half field of view), so visitors start off-screen. */
void world_set_view(world* w, float half_slope);

/*
 * The camera's lens right now, for an output of the given size: focal length
 * and principal point, in pixels.
 */
void world_lens(const world* w, float width, float height, float* f, float* cx, float* cy);

/* Change the visit interval; burning speeds up to match. */
void world_set_interval(world* w, float minutes);

/* Set the time of day (0..1 from midnight) and the day number, as on the real clock. */
void world_set_day(world* w, double day_time, double day_number);

/* A shooting star now, somewhere in view (for /render). */
void world_shooting_star(world* w);

/* A day number on which the moon is at phase (0 new, 0.5 full, 0..1) at day_time. */
double world_moon_day(double phase, double day_time);

/* The fire simulation's inputs for one step. */
void world_sim_constants(const world* w, sim_constants* sc);

/* Per-frame shader constants for an output of the given size. */
void world_frame_constants(const world* w, frame_constants* fc, float width, float height);

/*
 * The figures to draw: the visitor (cd->visible is false when nobody is in
 * view) and the dogs, each with its primitives and screen rectangle.
 */
void world_char_draw(const world* w, char_draw* cd, gpu_prim* prims, float width, float height);

/* Particles for the GPU, sparks first, then puffs and hearts far to near. */
int world_particles(const world* w, gpu_particle* out, int max);

/*
 * The shore's props, for the dogs to walk round: each a capsule on the
 * ground from (x0, z0) to (x1, z1) of radius r, as {x0, z0, x1, z1, r}.
 */
void world_set_props(world* w, const float feet[][5], int count);

/*
 * Call the dogs now, whatever the time of day, unless they are about
 * already or a visitor is. breed < 0 picks at random (dog_breed). True if
 * they are on their way.
 */
bool world_call_dogs(world* w, int breed_a, int breed_b);

/* Whether it is night: dark enough for the dogs. */
bool world_dark(const world* w);


/*
 * A cold log lying on the ground at (x, z), turned yaw (radians) from
 * across the view, for the next visitor to put on the fire (for /render).
 */
void world_drop_log(world* w, float x, float z, float yaw);

/* Overall total of wood left, in "standard logs". */
float world_fuel(const world* w);

/* Exposure the eye would adapt to for the current fire and daylight. */
float world_exposure(const world* w);
