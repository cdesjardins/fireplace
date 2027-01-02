/*
 * Lakeshore, fire pit and simulation dimensions, shared by the C++ code and
 * the HLSL shaders (both include this file), so the physics, the fire
 * simulation and the renderer agree on where everything is.
 *
 * Units are metres. x points right (north), y up, z towards the camera
 * (east): the camera looks west, across the lake, into the sunset. The
 * ground round the fire pit is the plane y = 0.
 */
#ifndef WORLD_DIMS_H
#define WORLD_DIMS_H

/*
 * Camera: a seated eye height, looking level (-z), no tilt, so trees stay
 * upright. The VIEW_SLOPEs are the wide view, shown while someone visits;
 * the rest of the time the lens is zoomed in on the fire by CLOSE_ZOOM, its
 * centre moved by CLOSE_SHIFT (a tan, like the slopes). The horizon is the
 * slope 0: the wide view gives the sky half its height, the close view a
 * band over the far shore.
 */
#define CAM_X 0.0f
#define CAM_Y 1.05f
#define CAM_Z 5.2f
#define VIEW_SLOPE_TOP 0.42f        /* tan of the angle up to the top screen edge */
#define VIEW_SLOPE_BOTTOM -0.30f    /* tan of the angle down to the bottom edge */
#define CLOSE_ZOOM 1.655f           /* from just in front of the ring to a band of sky */
#define CLOSE_SHIFT -0.0875f

/*
 * The fire pit: a ring of RING_STONES field stones round a shallow bowl of
 * ash. The stones' inner faces stand on RING_R_IN, their outer on
 * RING_R_OUT, and they are up to RING_H tall. The ash bed is BED_Y deep at
 * the middle and rises to the ground at the stones.
 */
#define PIT_X 0.0f
#define PIT_Z -0.2f
#define RING_R_IN 0.50f
#define RING_R_OUT 0.80f
#define RING_H 0.27f
#define RING_STONES 11
#define BED_Y -0.03f

/*
 * The shore: flat round the pit, then a bank falling at SHORE_SLOPE from
 * SHORE_Z (further back at the sides, by SHORE_BEND x^2) into the water at
 * WATER_Y, and on under it to the lake bed. The far shore is a circle of
 * LAKE_R round (0, LAKE_CZ) in x and z, about 440 m away straight ahead.
 * Behind the camp and off to the sides, beyond what the camera sees, the
 * forest's edge is FOREST_BACK away: the morning sun comes up over it.
 */
#define SHORE_Z -1.55f
#define SHORE_BEND 0.006f
#define SHORE_SLOPE 0.22f
#define WATER_Y -0.32f
#define LAKE_BED_MAX -2.2f          /* the lake bed levels off here, deep enough to look black */
#define LAKE_CZ -215.0f
#define LAKE_R 222.0f
#define FOREST_BACK 180.0f

/*
 * Where the sun and the stars are: the latitude of the lake and the sun's
 * declination (one season, late summer).
 */
#define SKY_LATITUDE 50.0f          /* degrees north */
#define SUN_DECLINATION 10.0f       /* degrees */

/* Fire simulation: a 2D grid on a vertical plane through the pit, facing the camera. */
#define FIRE_Z PIT_Z
#define FIRE_X0 -0.80f
#define FIRE_X1 0.80f
#define FIRE_Y0 -0.05f
#define FIRE_Y1 1.39f
#define SIM_NX 320
#define SIM_NY 288
#define SIM_CELL 0.005f             /* metres per cell, (FIRE_X1 - FIRE_X0) / SIM_NX */

/*
 * Fire light probes: the flames, summed into grids of lights. The fine
 * grid lights the pit itself (the ash, the logs, the stones' inner faces),
 * the wide one everything further away.
 */
#define LIGHT_ROWS 288              /* sim rows the probes sum: all of them, out of doors */
#define FINE_LIGHTS_X 8
#define FINE_LIGHTS_Y 4
#define WIDE_LIGHTS_X 4
#define WIDE_LIGHTS_Y 2

/* The sky table (shaders/sky.hlsl): azimuth across, elevation down. */
#define SKY_LUT_W 384
#define SKY_LUT_H 192
#define SKY_AUX_COUNT 8

/*
 * How a log was cut (log_body.cut, carried_log.cut). The physics sees every
 * log as a capsule; the renderers draw a round as that capsule's cylinder,
 * and a quarter as a quarter split from a round twice as thick, lying on
 * one split face with the other face upright, in the capsule's square
 * footprint, so it rests where the capsule rests (and has its cross
 * section). A has the upright face on the left looking from end a to end
 * b, B on the right. The shaders get the cut packed with the species.
 */
#define LOG_ROUND 0
#define LOG_QUARTER_A 1
#define LOG_QUARTER_B 2

/* Limits shared with the shaders' constant buffers. */
#define MAX_LOGS 16
#define MAX_CAPS 26                /* the figures' shadow proxies: the visitor's 14, two dogs' 6 each */
#define MAX_CAP_GROUPS 3           /* the figures casting them: the visitor and two dogs */
#define MAX_OCCLUDERS 40           /* the props' shadow proxies */
#define MAX_METEORS 2
#define MAX_EMITTERS 32
#define MAX_PRIMS 160              /* a visitor's 80 and the dogs' 2 x 32 */
#define MAX_GROUPS 8
#define MAX_PARTICLES 1024
#define AVATAR_MAX_BONES 96

#endif
