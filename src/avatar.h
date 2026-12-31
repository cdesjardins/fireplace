/*
 * The visitors' 3D models: rigged, textured people (Microsoft Rocketbox
 * avatars) baked by tools/people.py into assets/people.pak, which is linked
 * into the program as a resource.
 *
 * This part is CPU only: reading the pak, and turning the scripted skeleton
 * and face into bone matrices and blend-shape weights. The renderer owns
 * the GPU copies.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "mathx.h"
#include "world_dims.h"
#define AVATAR_MAX_SUBMESHES 6

/* Submesh flags, as baked. */
#define SUBMESH_ALPHA 1      // the colour texture's alpha cuts the surface (hair, lashes)
#define SUBMESH_HEAD 2       // the head: face, eyes and teeth

/* The facial blend shapes the face is made of (ARKit names, as baked). */
enum shape_id
{
    SH_BROW_DOWN_L,
    SH_BROW_DOWN_R,
    SH_BROW_INNER_UP,
    SH_BROW_OUTER_UP_L,
    SH_BROW_OUTER_UP_R,
    SH_CHEEK_PUFF,
    SH_CHEEK_SQUINT_L,
    SH_CHEEK_SQUINT_R,
    SH_EYE_BLINK_L,
    SH_EYE_BLINK_R,
    SH_EYE_SQUINT_L,
    SH_EYE_SQUINT_R,
    SH_EYE_WIDE_L,
    SH_EYE_WIDE_R,
    SH_JAW_OPEN,
    SH_MOUTH_FROWN_L,
    SH_MOUTH_FROWN_R,
    SH_MOUTH_FUNNEL,
    SH_MOUTH_PRESS_L,
    SH_MOUTH_PRESS_R,
    SH_MOUTH_PUCKER,
    SH_MOUTH_SHRUG_LOWER,
    SH_MOUTH_SMILE_L,
    SH_MOUTH_SMILE_R,
    SH_MOUTH_STRETCH_L,
    SH_MOUTH_STRETCH_R,
    SH_NOSE_SNEER_L,
    SH_NOSE_SNEER_R,
    SH_TONGUE_OUT,
    SH_COUNT
};

/* One vertex as baked (56 bytes): bind pose, model space, metres. */
struct avatar_vertex
{
    float pos[3];
    float nrm[3];
    float tan[4];            // w = bitangent sign
    float uv[2];
    uint8_t bone[4];
    uint8_t weight[4];       // sum to 255
};

struct avatar_shape_entry
{
    uint32_t vertex;
    float dp[3];
    float dn[3];
};

struct avatar_submesh
{
    uint32_t first;
    uint32_t count;
    char set[16];            // texture set: "body", "head", "opacity", ...
    uint32_t flags;
};

/* Body measurements from the bind pose, for the walk and the reach (metres). */
struct avatar_dims
{
    float height;            // top of the head
    float hip_height;        // pelvis above the floor, standing
    float hip_drop;          // hip joints below the pelvis
    float hip_w;             // half the distance between the hip joints
    float thigh;
    float shin;
    float ankle_h;           // ankle joint above the floor
    float toe_fwd;           // toe joint ahead of the ankle
    float toe_out;           // ... and out to the side
    float toe_up;            // ... and above the floor
    float chest_up;          // chest (top of the spine) above the pelvis
    float shoulder_up;       // shoulder joints above the chest
    float shoulder_w;        // half the distance between the shoulder joints
    float neck_len;          // neck joint above the chest
    float head_up;           // eye level above the neck joint
    float upper_arm;
    float forearm;
};

struct avatar_model
{
    char name[48];
    int vertex_count;
    int index_count;
    int submesh_count;
    int bone_count;
    const avatar_vertex* verts;          // in the pak (read-only resource memory)
    const uint16_t* indices;
    avatar_submesh submeshes[AVATAR_MAX_SUBMESHES];
    char bone_names[AVATAR_MAX_BONES][32];
    int parent[AVATAR_MAX_BONES];
    vec3 bind[AVATAR_MAX_BONES];         // joint positions in the bind pose
    const avatar_shape_entry* shapes[SH_COUNT];
    int shape_count[SH_COUNT];
    int role[32];                        // bone index of each posed joint (see avatar.cpp)
    int bone_role[AVATAR_MAX_BONES];     // and the other way round, -1 for the rest
    float curl[AVATAR_MAX_BONES];        // finger joints: how far this one bends in a fist (rad); 0 for the rest
    vec3 curl_axis[AVATAR_MAX_BONES];    // ... and about which axis, in the bind pose
    int curl_side[AVATAR_MAX_BONES];     // ... and on which hand (0 right, 1 left)
    int finger_of[AVATAR_MAX_BONES];     // ... and which finger: 0 thumb .. 4 little finger, -1 for the rest
    float spread[AVATAR_MAX_BONES];      // knuckles: how far they fan out about the palm normal as the hand opens (rad, signed)
    vec3 palm[2];                        // bind pose, per hand (0 right, 1 left): the way the palm faces
    vec3 hand_fwd[2];                    // ... the way the fingers point
    vec3 radial[2];                      // ... and the thumb side, across the knuckles
    avatar_dims dims;
};

/* A posed avatar: skinning matrices and blend-shape weights. */
struct avatar_pose
{
    float bones[AVATAR_MAX_BONES][12];   // 3x4, row-major: world = M * (bind position, 1)
    float shapes[SH_COUNT];
};

struct visitor;

/* A model from the pak, read on first use; nullptr if missing or unusable. */
const avatar_model* avatar_get(const char* name);

/*
 * Positions and normals with the blend shapes applied: 6 floats per vertex
 * (position, normal), in the bind pose.
 */
void avatar_apply_shapes(const avatar_model* m, const float* weights, float* out);

/*
 * Pose v's model from its scripted skeleton and face (v->pose), then move
 * the skeleton's limb joints to where the model's really are.
 */
void avatar_pose_visitor(visitor* v);
