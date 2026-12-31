/*
 * The visitors' 3D models: reading assets/people.pak, and posing.
 *
 * Posing starts from the skeleton the scripts produce (character.cpp).
 * The trunk bones take its pelvis, chest and head frames. Arms and legs are
 * solved again with the model's own bone lengths, from where its shoulders
 * and hips really are, bending the way the scripted skeleton bends. The
 * eyes aim at the look target and the face is a mix of blend shapes.
 *
 * Every bone ends up as a rotation D away from its bind orientation and a
 * joint position J. A bind-space vertex v then lands at D (v - bind) + J,
 * which is the 3x4 skinning matrix handed to the shader.
 */
#include "avatar.h"

#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "character.h"
#include "pak.h"
#include "resource.h"

#define MAX_MODELS 12

/* The joints posing drives. Index [0] of a pair is the right side. */
enum bone_role
{
    R_PELVIS,
    R_SPINE,
    R_SPINE1,
    R_SPINE2,
    R_NECK,
    R_HEAD,
    R_EYE_R,
    R_EYE_L,
    R_CLAV_R,
    R_CLAV_L,
    R_UPPER_R,
    R_UPPER_L,
    R_FORE_R,
    R_FORE_L,
    R_HAND_R,
    R_HAND_L,
    R_FINGER_R,
    R_FINGER_L,
    R_THIGH_R,
    R_THIGH_L,
    R_CALF_R,
    R_CALF_L,
    R_FOOT_R,
    R_FOOT_L,
    R_TOE_R,
    R_TOE_L,
    R_COUNT
};

static const char* const ROLE_NAMES[R_COUNT] =
{
    "Bip01 Pelvis", "Bip01 Spine", "Bip01 Spine1", "Bip01 Spine2", "Bip01 Neck", "Bip01 Head",
    "Bip01 REye", "Bip01 LEye", "Bip01 R Clavicle", "Bip01 L Clavicle",
    "Bip01 R UpperArm", "Bip01 L UpperArm", "Bip01 R Forearm", "Bip01 L Forearm",
    "Bip01 R Hand", "Bip01 L Hand", "Bip01 R Finger2", "Bip01 L Finger2",
    "Bip01 R Thigh", "Bip01 L Thigh", "Bip01 R Calf", "Bip01 L Calf",
    "Bip01 R Foot", "Bip01 L Foot", "Bip01 R Toe0", "Bip01 L Toe0"
};

static const char* const SHAPE_NAMES[SH_COUNT] =
{
    "BrowDownLeft", "BrowDownRight", "BrowInnerUp", "BrowOuterUpLeft", "BrowOuterUpRight",
    "CheekPuff", "CheekSquintLeft", "CheekSquintRight",
    "EyeBlinkLeft", "EyeBlinkRight", "EyeSquintLeft", "EyeSquintRight", "EyeWideLeft", "EyeWideRight",
    "JawOpen", "MouthFrownLeft", "MouthFrownRight", "MouthFunnel", "MouthPressLeft", "MouthPressRight",
    "MouthPucker", "MouthShrugLower", "MouthSmileLeft", "MouthSmileRight",
    "MouthStretchLeft", "MouthStretchRight", "NoseSneerLeft", "NoseSneerRight", "TongueOut"
};

static avatar_model g_models[MAX_MODELS];
static int g_model_count = 0;
static char g_failed[MAX_MODELS][48];
static int g_failed_count = 0;

// ------------------------------------------------------------- the model

struct reader
{
    const uint8_t* p;
    size_t left;
    bool ok;
};

static const void* take(reader* r, size_t n)
{
    const void* out = nullptr;

    if (r->ok && n <= r->left)
    {
        out = r->p;
        r->p += n;
        r->left -= n;
    }
    else
    {
        r->ok = false;
    }
    return out;
}

static int bone_named(const avatar_model* m, const char* name)
{
    int found = -1;
    int i;

    for (i = 0; i < m->bone_count; i++)
    {
        if (found < 0 && strcmp(m->bone_names[i], name) == 0)
        {
            found = i;
        }
    }
    return found;
}

static float dist(vec3 a, vec3 b)
{
    return length(b - a);
}

static void measure(avatar_model* m)
{
    const int* r = m->role;
    avatar_dims* d = &m->dims;
    float top = 0.0f;
    int i;

    for (i = 0; i < m->vertex_count; i++)
    {
        top = fmaxf(top, m->verts[i].pos[1]);
    }
    d->height = top;
    d->hip_height = m->bind[r[R_PELVIS]].y - 0.01f;
    d->hip_drop = m->bind[r[R_PELVIS]].y - 0.5f * (m->bind[r[R_THIGH_R]].y + m->bind[r[R_THIGH_L]].y);
    d->hip_w = 0.5f * fabsf(m->bind[r[R_THIGH_L]].x - m->bind[r[R_THIGH_R]].x);
    d->thigh = 0.5f * (dist(m->bind[r[R_THIGH_R]], m->bind[r[R_CALF_R]]) + dist(m->bind[r[R_THIGH_L]], m->bind[r[R_CALF_L]]));
    d->shin = 0.5f * (dist(m->bind[r[R_CALF_R]], m->bind[r[R_FOOT_R]]) + dist(m->bind[r[R_CALF_L]], m->bind[r[R_FOOT_L]]));
    d->ankle_h = 0.5f * (m->bind[r[R_FOOT_R]].y + m->bind[r[R_FOOT_L]].y);
    d->toe_fwd = m->bind[r[R_TOE_L]].z - m->bind[r[R_FOOT_L]].z;
    d->toe_out = m->bind[r[R_TOE_L]].x - m->bind[r[R_FOOT_L]].x;
    d->toe_up = m->bind[r[R_TOE_L]].y;
    d->chest_up = m->bind[r[R_SPINE2]].y - m->bind[r[R_PELVIS]].y;
    d->shoulder_up = 0.5f * (m->bind[r[R_UPPER_R]].y + m->bind[r[R_UPPER_L]].y) - m->bind[r[R_SPINE2]].y;
    d->shoulder_w = 0.5f * fabsf(m->bind[r[R_UPPER_L]].x - m->bind[r[R_UPPER_R]].x);
    d->neck_len = m->bind[r[R_NECK]].y - m->bind[r[R_SPINE2]].y;
    d->head_up = 0.5f * (m->bind[r[R_EYE_R]].y + m->bind[r[R_EYE_L]].y) - m->bind[r[R_NECK]].y - 0.02f;
    d->upper_arm = 0.5f * (dist(m->bind[r[R_UPPER_R]], m->bind[r[R_FORE_R]]) + dist(m->bind[r[R_UPPER_L]], m->bind[r[R_FORE_L]]));
    d->forearm = 0.5f * (dist(m->bind[r[R_FORE_R]], m->bind[r[R_HAND_R]]) + dist(m->bind[r[R_FORE_L]], m->bind[r[R_HAND_L]]));
}

/*
 * The finger joints and how they bend. Biped names them "Bip01 L Finger<f><s>"
 * (f = 0 thumb .. 4 little finger, s = segment, none for the first). The
 * palm faces the thigh in the bind pose, so its normal comes from the finger
 * direction and the line across the knuckles. The hand's own frame (palm,
 * fingers, thumb side) is kept for turning and bending it at the wrist.
 */
static void find_fingers(avatar_model* m)
{
    static const float BEND[2][3] =
    {
        { 0.45f, 0.65f, 0.55f },     // thumb
        { 1.45f, 1.70f, 1.05f }      // fingers: knuckle, middle and end joints of a fist
    };
    // How far each finger fans out from the middle one in an open hand (rad).
    static const float SPREAD[5] = { 0.0f, 0.13f, 0.0f, 0.10f, 0.22f };
    int side;
    int b;

    for (b = 0; b < AVATAR_MAX_BONES; b++)
    {
        m->finger_of[b] = -1;
    }
    for (side = 0; side < 2; side++)
    {
        char prefix[24];
        char name[32];
        int f1;
        int f2;
        int f4;
        int f21;
        vec3 palm = v3(0.0f, 0.0f, 0.0f);
        snprintf(prefix, sizeof(prefix), "Bip01 %c Finger", (side == 0) ? 'R' : 'L');
        snprintf(name, sizeof(name), "%s1", prefix);
        f1 = bone_named(m, name);
        snprintf(name, sizeof(name), "%s2", prefix);
        f2 = bone_named(m, name);
        snprintf(name, sizeof(name), "%s4", prefix);
        f4 = bone_named(m, name);
        snprintf(name, sizeof(name), "%s21", prefix);
        f21 = bone_named(m, name);
        if (f1 >= 0 && f2 >= 0 && f4 >= 0 && f21 >= 0)
        {
            int hand = m->role[R_HAND_R + side];
            vec3 fwd = normalize(m->bind[f2] - m->bind[hand]);
            vec3 across = m->bind[f1] - m->bind[f4];
            palm = normalize(cross(m->bind[f21] - m->bind[f2], across));
            if (side == 0)
            {
                palm = -palm;
            }
            m->palm[side] = palm;
            m->hand_fwd[side] = fwd;
            m->radial[side] = normalize(across - fwd * dot(across, fwd) - palm * dot(across, palm));
        }
        for (b = 0; b < m->bone_count && length(palm) > 0.5f; b++)
        {
            const char* n = m->bone_names[b];
            size_t len = strlen(prefix);
            if (strncmp(n, prefix, len) == 0 && n[len] >= '0' && n[len] <= '4')
            {
                int finger = n[len] - '0';
                int seg = (n[len + 1] >= '1' && n[len + 1] <= '2') ? n[len + 1] - '0' : 0;
                int base = b;
                int next = -1;
                int c;
                // The finger's direction: from its first joint to its second.
                if (seg > 0)
                {
                    base = m->parent[b];
                    if (seg > 1 && base >= 0)
                    {
                        base = m->parent[base];
                    }
                }
                for (c = 0; c < m->bone_count && base >= 0; c++)
                {
                    if (next < 0 && m->parent[c] == base)
                    {
                        next = c;
                    }
                }
                if (base >= 0 && next >= 0)
                {
                    vec3 dir = normalize(m->bind[next] - m->bind[base]);
                    m->curl[b] = BEND[(finger == 0) ? 0 : 1][seg];
                    m->curl_axis[b] = normalize(cross(dir, palm));
                    m->curl_side[b] = side;
                    m->finger_of[b] = finger;
                    if (seg == 0 && finger > 0 && f2 >= 0)
                    {
                        // Fan out: away from the middle finger, about the palm normal.
                        vec3 off = m->bind[b] - m->bind[f2];
                        m->spread[b] = (dot(cross(palm, dir), off) >= 0.0f) ? SPREAD[finger] : -SPREAD[finger];
                    }
                }
            }
        }
    }
}

/* Read a baked mesh blob (layout written by mesh_blob() in tools/people.py). */
static bool parse_model(avatar_model* m, const uint8_t* data, size_t size)
{
    reader rd = { data, size, true };
    const uint8_t* magic = (const uint8_t*)take(&rd, 4);
    const uint32_t* hdr = (const uint32_t*)take(&rd, 24);
    uint32_t shape_total = 0;
    bool ok = rd.ok && memcmp(magic, "AVM1", 4) == 0;
    uint32_t i;

    if (ok)
    {
        m->vertex_count = (int)hdr[0];
        m->index_count = (int)hdr[1];
        m->submesh_count = (int)hdr[2];
        m->bone_count = (int)hdr[3];
        shape_total = hdr[4];
        ok = hdr[0] > 0 && hdr[0] <= 65535 && hdr[2] <= AVATAR_MAX_SUBMESHES && hdr[3] <= AVATAR_MAX_BONES &&
             hdr[1] % 3 == 0;
    }
    if (ok)
    {
        m->verts = (const avatar_vertex*)take(&rd, sizeof(avatar_vertex) * (size_t)m->vertex_count);
        m->indices = (const uint16_t*)take(&rd, 2 * (size_t)m->index_count);
        if (m->index_count % 2 != 0)
        {
            take(&rd, 2);
        }
        for (i = 0; rd.ok && i < (uint32_t)m->submesh_count; i++)
        {
            const void* s = take(&rd, sizeof(avatar_submesh));
            if (s != nullptr)
            {
                memcpy(&m->submeshes[i], s, sizeof(avatar_submesh));
                m->submeshes[i].set[15] = 0;
                ok = ok && m->submeshes[i].first + m->submeshes[i].count <= (uint32_t)m->index_count;
            }
        }
        for (i = 0; rd.ok && i < (uint32_t)m->bone_count; i++)
        {
            const uint8_t* b = (const uint8_t*)take(&rd, 48);
            if (b != nullptr)
            {
                float pos[3];
                memcpy(m->bone_names[i], b, 32);
                m->bone_names[i][31] = 0;
                memcpy(&m->parent[i], b + 32, 4);
                memcpy(pos, b + 36, 12);
                m->bind[i] = v3(pos[0], pos[1], pos[2]);
                ok = ok && m->parent[i] < (int)i;
            }
        }
        for (i = 0; rd.ok && i < shape_total; i++)
        {
            const uint8_t* h = (const uint8_t*)take(&rd, 36);
            if (h != nullptr)
            {
                char name[33];
                uint32_t count;
                const avatar_shape_entry* e;
                int s;
                memcpy(name, h, 32);
                name[32] = 0;
                memcpy(&count, h + 32, 4);
                e = (const avatar_shape_entry*)take(&rd, sizeof(avatar_shape_entry) * (size_t)count);
                for (s = 0; e != nullptr && s < SH_COUNT; s++)
                {
                    if (strcmp(name, SHAPE_NAMES[s]) == 0)
                    {
                        m->shapes[s] = e;
                        m->shape_count[s] = (int)count;
                    }
                }
            }
        }
        ok = ok && rd.ok;
    }

    // Everything the GPU and the posing will index must be in range.
    for (i = 0; ok && i < (uint32_t)m->index_count; i++)
    {
        ok = m->indices[i] < (uint32_t)m->vertex_count;
    }
    for (i = 0; ok && i < (uint32_t)m->vertex_count; i++)
    {
        int j;
        for (j = 0; j < 4; j++)
        {
            ok = ok && m->verts[i].bone[j] < m->bone_count;
        }
    }
    for (i = 0; ok && i < SH_COUNT; i++)
    {
        int j;
        for (j = 0; j < m->shape_count[i]; j++)
        {
            ok = ok && m->shapes[i][j].vertex < (uint32_t)m->vertex_count;
        }
    }
    for (i = 0; ok && i < R_COUNT; i++)
    {
        m->role[i] = bone_named(m, ROLE_NAMES[i]);
        ok = m->role[i] >= 0;
    }
    if (ok)
    {
        int b;
        for (b = 0; b < AVATAR_MAX_BONES; b++)
        {
            m->bone_role[b] = -1;
        }
        for (i = 0; i < R_COUNT; i++)
        {
            m->bone_role[m->role[i]] = (int)i;
        }
        measure(m);
        find_fingers(m);
    }
    return ok;
}

const avatar_model* avatar_get(const char* name)
{
    const avatar_model* found = nullptr;
    bool failed = false;
    int i;

    for (i = 0; i < g_model_count; i++)
    {
        if (found == nullptr && strcmp(g_models[i].name, name) == 0)
        {
            found = &g_models[i];
        }
    }
    for (i = 0; i < g_failed_count; i++)
    {
        failed = failed || strcmp(g_failed[i], name) == 0;
    }
    if (found == nullptr && !failed && g_model_count < MAX_MODELS)
    {
        char blob[64];
        const void* data = nullptr;
        size_t size = 0;
        avatar_model* m = &g_models[g_model_count];

        memset(m, 0, sizeof(*m));
        strncpy_s(m->name, sizeof(m->name), name, _TRUNCATE);
        strcpy_s(blob, sizeof(blob), m->name);
        strcat_s(blob, sizeof(blob), "/mesh");
        if (pak_find(IDR_PEOPLE, blob, &data, &size) && parse_model(m, (const uint8_t*)data, size))
        {
            found = m;
            g_model_count++;
        }
        else if (g_failed_count < MAX_MODELS)
        {
            strncpy_s(g_failed[g_failed_count], sizeof(g_failed[0]), name, _TRUNCATE);
            g_failed_count++;
        }
    }
    return found;
}

void avatar_apply_shapes(const avatar_model* m, const float* weights, float* out)
{
    int i;
    int s;

    for (i = 0; i < m->vertex_count; i++)
    {
        const avatar_vertex* v = &m->verts[i];
        float* o = out + (size_t)i * 6;
        o[0] = v->pos[0];
        o[1] = v->pos[1];
        o[2] = v->pos[2];
        o[3] = v->nrm[0];
        o[4] = v->nrm[1];
        o[5] = v->nrm[2];
    }
    for (s = 0; s < SH_COUNT; s++)
    {
        float w = weights[s];
        if (w > 0.002f && m->shapes[s] != nullptr)
        {
            for (i = 0; i < m->shape_count[s]; i++)
            {
                const avatar_shape_entry* e = &m->shapes[s][i];
                float* o = out + (size_t)e->vertex * 6;
                o[0] += e->dp[0] * w;
                o[1] += e->dp[1] * w;
                o[2] += e->dp[2] * w;
                o[3] += e->dn[0] * w;
                o[4] += e->dn[1] * w;
                o[5] += e->dn[2] * w;
            }
        }
    }
}

// ---------------------------------------------------------------- rotations

/* A rotation as its three columns: where x, y and z go. */
struct mat3
{
    vec3 x;
    vec3 y;
    vec3 z;
};

struct quat
{
    float x;
    float y;
    float z;
    float w;
};

static mat3 frame(vec3 x, vec3 y, vec3 z)
{
    mat3 m = { x, y, z };
    return m;
}

static vec3 mul(const mat3& m, vec3 v)
{
    return m.x * v.x + m.y * v.y + m.z * v.z;
}

static mat3 mul(const mat3& a, const mat3& b)
{
    mat3 m = { mul(a, b.x), mul(a, b.y), mul(a, b.z) };
    return m;
}

static mat3 transpose(const mat3& m)
{
    mat3 t = { v3(m.x.x, m.y.x, m.z.x), v3(m.x.y, m.y.y, m.z.y), v3(m.x.z, m.y.z, m.z.z) };
    return t;
}

/* Orthonormal frame with x along dir and y towards ref. */
static mat3 basis(vec3 dir, vec3 ref)
{
    vec3 u0 = normalize(dir);
    vec3 u1 = ref - u0 * dot(ref, u0);
    mat3 m;

    if (length(u1) < 1e-6f)
    {
        u1 = cross(u0, (fabsf(u0.y) < 0.9f) ? v3(0.0f, 1.0f, 0.0f) : v3(1.0f, 0.0f, 0.0f));
    }
    u1 = normalize(u1);
    m.x = u0;
    m.y = u1;
    m.z = cross(u0, u1);
    return m;
}

/* The rotation taking (bind_dir, bind_ref) onto (dir, ref). */
static mat3 aim(vec3 bind_dir, vec3 bind_ref, vec3 dir, vec3 ref)
{
    return mul(basis(dir, ref), transpose(basis(bind_dir, bind_ref)));
}

/* The smallest rotation taking unit vector a onto unit vector b. */
static mat3 rot_between(vec3 a, vec3 b)
{
    vec3 axis = cross(a, b);
    float s = length(axis);
    float c = dot(a, b);
    mat3 m = frame(v3(1.0f, 0.0f, 0.0f), v3(0.0f, 1.0f, 0.0f), v3(0.0f, 0.0f, 1.0f));

    if (s > 1e-6f)
    {
        vec3 k = axis * (1.0f / s);
        float angle = atan2f(s, c);
        m.x = rotate_axis(m.x, k, angle);
        m.y = rotate_axis(m.y, k, angle);
        m.z = rotate_axis(m.z, k, angle);
    }
    return m;
}

static mat3 rot_axis(vec3 axis, float angle)
{
    mat3 m = frame(v3(1.0f, 0.0f, 0.0f), v3(0.0f, 1.0f, 0.0f), v3(0.0f, 0.0f, 1.0f));

    m.x = rotate_axis(m.x, axis, angle);
    m.y = rotate_axis(m.y, axis, angle);
    m.z = rotate_axis(m.z, axis, angle);
    return m;
}

static quat to_quat(const mat3& m)
{
    float m00 = m.x.x;
    float m11 = m.y.y;
    float m22 = m.z.z;
    float trace = m00 + m11 + m22;
    quat q;

    if (trace > 0.0f)
    {
        float s = sqrtf(trace + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (m.y.z - m.z.y) / s;
        q.y = (m.z.x - m.x.z) / s;
        q.z = (m.x.y - m.y.x) / s;
    }
    else if (m00 > m11 && m00 > m22)
    {
        float s = sqrtf(1.0f + m00 - m11 - m22) * 2.0f;
        q.w = (m.y.z - m.z.y) / s;
        q.x = 0.25f * s;
        q.y = (m.y.x + m.x.y) / s;
        q.z = (m.z.x + m.x.z) / s;
    }
    else if (m11 > m22)
    {
        float s = sqrtf(1.0f + m11 - m00 - m22) * 2.0f;
        q.w = (m.z.x - m.x.z) / s;
        q.x = (m.y.x + m.x.y) / s;
        q.y = 0.25f * s;
        q.z = (m.z.y + m.y.z) / s;
    }
    else
    {
        float s = sqrtf(1.0f + m22 - m00 - m11) * 2.0f;
        q.w = (m.x.y - m.y.x) / s;
        q.x = (m.z.x + m.x.z) / s;
        q.y = (m.z.y + m.y.z) / s;
        q.z = 0.25f * s;
    }
    return q;
}

static mat3 from_quat(quat q)
{
    float xx = q.x * q.x;
    float yy = q.y * q.y;
    float zz = q.z * q.z;
    float xy = q.x * q.y;
    float xz = q.x * q.z;
    float yz = q.y * q.z;
    float wx = q.w * q.x;
    float wy = q.w * q.y;
    float wz = q.w * q.z;
    mat3 m;

    m.x = v3(1.0f - 2.0f * (yy + zz), 2.0f * (xy + wz), 2.0f * (xz - wy));
    m.y = v3(2.0f * (xy - wz), 1.0f - 2.0f * (xx + zz), 2.0f * (yz + wx));
    m.z = v3(2.0f * (xz + wy), 2.0f * (yz - wx), 1.0f - 2.0f * (xx + yy));
    return m;
}

/* Part way from rotation a to rotation b. */
static mat3 blend(const mat3& a, const mat3& b, float t)
{
    quat qa = to_quat(a);
    quat qb = to_quat(b);
    quat q;
    float sign = (qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w < 0.0f) ? -1.0f : 1.0f;
    float n;

    q.x = qa.x + (qb.x * sign - qa.x) * t;
    q.y = qa.y + (qb.y * sign - qa.y) * t;
    q.z = qa.z + (qb.z * sign - qa.z) * t;
    q.w = qa.w + (qb.w * sign - qa.w) * t;
    n = 1.0f / sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    q.x *= n;
    q.y *= n;
    q.z *= n;
    q.w *= n;
    return from_quat(q);
}

// ------------------------------------------------------------------- posing

static void solve_two_bone(vec3 root, vec3 target, float l1, float l2, vec3 pole, vec3* mid, vec3* end)
{
    vec3 d = target - root;
    float dl = length(d);
    float dc = clampf(dl, fabsf(l1 - l2) + 1e-3f, (l1 + l2) * 0.999f);
    vec3 dir = (dl > 1e-5f) ? d * (1.0f / dl) : v3(0.0f, -1.0f, 0.0f);
    float cos_a = (l1 * l1 + dc * dc - l2 * l2) / (2.0f * l1 * dc);
    float sin_a = sqrtf(fmaxf(0.0f, 1.0f - cos_a * cos_a));
    vec3 perp = pole - dir * dot(pole, dir);

    if (length(perp) < 1e-5f)
    {
        perp = cross(dir, v3(1.0f, 0.0f, 0.0f));
    }
    perp = normalize(perp);
    *mid = root + dir * (l1 * cos_a) + perp * (l1 * sin_a);
    *end = root + dir * dc;
}

/* The way a scripted limb bends: from the middle of the chain to its middle joint. */
static vec3 bend_of(vec3 root, vec3 mid, vec3 end, vec3 fallback)
{
    vec3 b = mid - (root + end) * 0.5f;
    vec3 result = fallback;

    if (length(b) > 1e-4f)
    {
        result = b;
    }
    return result;
}

static void face_weights(const float* p, float blink, float* w)
{
    // The scanned heads' shapes are subtle at screen size: push them a little.
    float brow_l = p[P_BROW_L] * 1.3f;
    float brow_r = p[P_BROW_R] * 1.3f;
    float brow = 0.5f * (brow_l + brow_r);
    float smile = p[P_SMILE] * 1.25f;
    float o = saturatef(p[P_MOUTH_O]);
    float open_l = p[P_EYE_L];
    float open_r = p[P_EYE_R];
    float strain = saturatef((-brow - 0.4f) * 2.0f) * saturatef(-smile * 2.0f);
    int i;

    for (i = 0; i < SH_COUNT; i++)
    {
        w[i] = 0.0f;
    }
    w[SH_BROW_OUTER_UP_L] = saturatef(brow_l);
    w[SH_BROW_OUTER_UP_R] = saturatef(brow_r);
    w[SH_BROW_INNER_UP] = saturatef(brow * 0.8f + fabsf(brow_l - brow_r) * 0.3f);
    w[SH_BROW_DOWN_L] = saturatef(-brow_l);
    w[SH_BROW_DOWN_R] = saturatef(-brow_r);
    w[SH_EYE_BLINK_L] = 1.0f - saturatef(open_l) * (1.0f - blink);
    w[SH_EYE_BLINK_R] = 1.0f - saturatef(open_r) * (1.0f - blink);
    w[SH_EYE_WIDE_L] = saturatef((open_l - 1.0f) / 0.3f) * (1.0f - blink);
    w[SH_EYE_WIDE_R] = saturatef((open_r - 1.0f) / 0.3f) * (1.0f - blink);
    w[SH_EYE_SQUINT_L] = saturatef(smile) * 0.4f + strain * 0.5f;
    w[SH_EYE_SQUINT_R] = w[SH_EYE_SQUINT_L];
    w[SH_CHEEK_SQUINT_L] = saturatef(smile) * 0.6f;
    w[SH_CHEEK_SQUINT_R] = w[SH_CHEEK_SQUINT_L];
    w[SH_MOUTH_SMILE_L] = saturatef(smile);
    w[SH_MOUTH_SMILE_R] = saturatef(smile);
    w[SH_MOUTH_FROWN_L] = saturatef(-smile) * 0.9f;
    w[SH_MOUTH_FROWN_R] = w[SH_MOUTH_FROWN_L];
    w[SH_MOUTH_STRETCH_L] = saturatef(-smile - 0.3f) * 0.8f;
    w[SH_MOUTH_STRETCH_R] = w[SH_MOUTH_STRETCH_L];
    w[SH_MOUTH_PRESS_L] = saturatef(-smile) * 0.4f * (1.0f - o);
    w[SH_MOUTH_PRESS_R] = w[SH_MOUTH_PRESS_L];
    w[SH_JAW_OPEN] = o * 0.9f;
    w[SH_MOUTH_FUNNEL] = o * 0.6f * (1.0f - saturatef(smile)) * (1.0f - saturatef(p[P_PUCKER]));
    w[SH_MOUTH_PUCKER] = saturatef(p[P_PUCKER]);
    w[SH_CHEEK_PUFF] = strain * 0.6f;
    w[SH_NOSE_SNEER_L] = saturatef(-brow - 0.3f) * 0.8f;
    w[SH_NOSE_SNEER_R] = w[SH_NOSE_SNEER_L];
}

static void write_bone(float* out, const mat3& d, vec3 joint, vec3 bind)
{
    vec3 t = joint - mul(d, bind);

    out[0] = d.x.x;
    out[1] = d.y.x;
    out[2] = d.z.x;
    out[3] = t.x;
    out[4] = d.x.y;
    out[5] = d.y.y;
    out[6] = d.z.y;
    out[7] = t.y;
    out[8] = d.x.z;
    out[9] = d.y.z;
    out[10] = d.z.z;
    out[11] = t.z;
}

/* A damped spring pulling x towards target (omega in rad/s), stepped finely enough to stay stable. */
static void spring(float* x, float* rate, float target, float omega, float zeta, float dt)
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

/*
 * A hand's rotation, from its forearm's (fore, turned too) and the forearm's
 * direction. The palm turns as the script says (-1 down, 0 in, 1 up); half
 * of that turn runs down the forearm, so neither the elbow nor the wrist
 * twists the whole way. A relaxed wrist bends a little towards the palm and
 * the little finger. And the hand trails its forearm: swung one way it bends
 * back the other, and flops a little past straight as the forearm stops.
 * Gestures (fanning, waving, scratching) work the wrist.
 */
static mat3 pose_hand(visitor* v, const avatar_model* m, int side, vec3 fore_dir, mat3* fore)
{
    const float* p = v->params;
    const float lag_time = 0.06f;
    vec3 f = normalize(fore_dir);
    mat3 h = *fore;
    vec3 palm_w = mul(h, m->palm[side]);
    vec3 radial_w = mul(h, m->radial[side]);
    vec3 fwd_w;
    vec3 flex_axis;
    vec3 omega = v3(0.0f, 0.0f, 0.0f);
    float sup = (dot(cross(f, palm_w), radial_w) >= 0.0f) ? 1.0f : -1.0f;
    float turn = sup * clampf(p[P_PALM_R + side], -1.3f, 1.3f) * (0.5f * PI_F);
    float to_thumb;
    float flex = 0.12f + p[P_WRIST_R + side];
    float tilt = -0.06f;
    float dt = fmaxf(v->dt, 1e-4f);
    int j;

    *fore = mul(rot_axis(f, 0.5f * turn), h);
    h = mul(rot_axis(f, turn), h);
    palm_w = mul(h, m->palm[side]);
    radial_w = mul(h, m->radial[side]);
    fwd_w = mul(h, m->hand_fwd[side]);
    flex_axis = normalize(cross(fwd_w, palm_w));
    to_thumb = (dot(cross(palm_w, fwd_w), radial_w) >= 0.0f) ? 1.0f : -1.0f;

    if (side == 1 && p[P_FAN] > 0.0f)
    {
        flex += 0.60f * sinf(v->t * 13.0f + 1.3f) * p[P_FAN];
    }
    if (side == 1 && p[P_WAVE] > 0.0f)
    {
        tilt += 0.25f * sinf(v->t * 10.0f - 1.0f) * p[P_WAVE];
    }
    if (side == 0 && p[P_SCRATCH] > 0.0f)
    {
        flex += 0.15f * sinf(v->t * 27.0f) * p[P_SCRATCH];
    }

    // Trailing: driven by how fast the forearm turns about each wrist axis.
    if (v->settled)
    {
        omega = cross(v->fore_prev[side], f) * (1.0f / dt);
    }
    else
    {
        for (j = 0; j < 2; j++)
        {
            v->wrist_lag[side][j] = 0.0f;
            v->wrist_rate[side][j] = 0.0f;
        }
    }
    spring(&v->wrist_lag[side][0], &v->wrist_rate[side][0], -dot(omega, flex_axis) * lag_time, TWO_PI_F * 4.0f, 0.55f, dt);
    spring(&v->wrist_lag[side][1], &v->wrist_rate[side][1], -dot(omega, palm_w) * to_thumb * lag_time, TWO_PI_F * 4.0f, 0.55f, dt);
    for (j = 0; j < 2; j++)
    {
        v->wrist_lag[side][j] = clampf(v->wrist_lag[side][j], -0.45f, 0.45f);
    }
    v->fore_prev[side] = f;

    h = mul(rot_axis(flex_axis, flex + v->wrist_lag[side][0]), h);
    palm_w = mul(h, m->palm[side]);
    h = mul(rot_axis(palm_w, to_thumb * (tilt + v->wrist_lag[side][1])), h);
    return h;
}

void avatar_pose_visitor(visitor* v)
{
    const avatar_model* m = v->look.model;
    skeleton* k = &v->sk;
    mat3 D[AVATAR_MAX_BONES];
    vec3 J[AVATAR_MAX_BONES];
    mat3 fore_rot[2];
    mat3 calf_rot[2];
    mat3 hand_rot[2];
    vec3 hand_bind[2];
    const vec3 up = v3(0.0f, 1.0f, 0.0f);
    const mat3 identity = frame(v3(1.0f, 0.0f, 0.0f), up, v3(0.0f, 0.0f, 1.0f));
    int b;

    for (b = 0; b < 2; b++)
    {
        fore_rot[b] = identity;
        calf_rot[b] = identity;
        hand_rot[b] = identity;
        hand_bind[b] = v3(1.0f, 0.0f, 0.0f);
    }
    if (m != nullptr)
    {
        const int* r = m->role;
        mat3 P = frame(k->px, k->py, k->pz);
        mat3 C = frame(k->cx, k->cy, k->cz);
        mat3 H = frame(k->hx, k->hy, k->hz);

        for (b = 0; b < m->bone_count; b++)
        {
            int par = m->parent[b];
            int role = m->bone_role[b];
            int side = 0;

            // By default a bone rides along with its parent.
            if (par >= 0)
            {
                D[b] = D[par];
                J[b] = J[par] + mul(D[par], m->bind[b] - m->bind[par]);
            }
            else
            {
                D[b] = P;
                J[b] = k->pelvis + mul(P, m->bind[b] - m->bind[r[R_PELVIS]]);
            }
            if (role >= R_EYE_R)
            {
                side = (role - R_EYE_R) & 1;
            }

            switch (role)
            {
                case R_PELVIS:
                    D[b] = P;
                    J[b] = k->pelvis;
                    break;

                case R_SPINE:
                    D[b] = blend(P, C, 0.3f);
                    break;

                case R_SPINE1:
                    D[b] = blend(P, C, 0.65f);
                    break;

                case R_SPINE2:
                    D[b] = C;
                    break;

                case R_NECK:
                    D[b] = blend(C, H, 0.4f);
                    break;

                case R_HEAD:
                    D[b] = H;
                    break;

                case R_EYE_R:
                case R_EYE_L:
                {
                    // Both eyes on the look target, within what eyes can turn.
                    const float max_turn = 0.5f;
                    vec3 ahead = normalize(mul(D[b], v3(0.0f, 0.0f, 1.0f)));
                    vec3 want = normalize(k->look - J[b]);
                    float c = dot(ahead, want);
                    if (c < cosf(max_turn))
                    {
                        vec3 side_dir = want - ahead * c;
                        if (length(side_dir) > 1e-5f)
                        {
                            want = ahead * cosf(max_turn) + normalize(side_dir) * sinf(max_turn);
                        }
                        else
                        {
                            want = ahead;
                        }
                    }
                    D[b] = mul(rot_between(ahead, normalize(want)), D[b]);
                    break;
                }

                case R_CLAV_R:
                case R_CLAV_L:
                {
                    // Biped hangs the collarbones off the neck; keep them on the chest
                    // so a nod does not move the shoulders. Shrugging and breathing in
                    // lift the outer end. So does raising the arm: past about 30
                    // degrees the shoulder blade turns and the collarbone rises with
                    // it, 40 degrees with the arm overhead, and reaching forward draws
                    // the shoulder forward. Without that the arm swung up from a
                    // shoulder that stayed put, and the skin there folded into a
                    // corner, as if the arm were stuck on.
                    float sgn = (side == 0) ? -1.0f : 1.0f;
                    vec3 arm = normalize(k->elbow[side] - k->shoulder[side]);
                    float raise = acosf(clampf(-dot(arm, k->cy), -1.0f, 1.0f));
                    float ahead = dot(arm, k->cz) * sinf(raise);
                    float lift = v->params[P_SHRUG] * 0.35f + k->breath * 0.012f + 0.70f * smoothstepf(0.5f, 3.0f, raise);
                    float reach = (ahead > 0.0f) ? 0.30f * ahead : 0.15f * ahead;
                    J[b] = J[r[R_SPINE2]] + mul(C, m->bind[b] - m->bind[r[R_SPINE2]]);
                    D[b] = mul(rot_axis(k->cz, sgn * lift), mul(rot_axis(k->cy, -sgn * reach), C));
                    break;
                }

                case R_UPPER_R:
                case R_UPPER_L:
                {
                    int fore = r[R_FORE_R + side];
                    int hand = r[R_HAND_R + side];
                    vec3 bu = m->bind[fore] - m->bind[b];
                    vec3 bf = m->bind[hand] - m->bind[fore];
                    vec3 hinge_bind = cross(bu, bf);
                    vec3 fallback = k->cx * ((side == 0) ? -0.3f : 0.3f) - k->fwd;
                    vec3 pole = bend_of(k->shoulder[side], k->elbow[side], k->wrist[side], fallback);
                    float reach = saturatef(v->params[(side == 0) ? P_HAND_R_W : P_HAND_L_W]);
                    vec3 elbow;
                    vec3 wrist;
                    vec3 hinge;
                    // The scripts place the hand; a real hand is long, so put
                    // the palm on the target rather than the wrist. Aim at the
                    // unclamped goal: the script's own solve stops the wrist at
                    // arm's length, which would leave the palm a hand short.
                    vec3 palm_goal = k->goal[side] - normalize(k->hand_dir[side]) * (0.07f * v->look.scale);
                    vec3 target = lerp3(k->wrist[side], palm_goal, reach);
                    solve_two_bone(J[b], target, length(bu), length(bf), pole, &elbow, &wrist);
                    hinge = cross(elbow - J[b], wrist - elbow);
                    D[b] = aim(bu, hinge_bind, elbow - J[b], hinge);
                    fore_rot[side] = aim(bf, hinge_bind, wrist - elbow, hinge);

                    hand_bind[side] = normalize(m->bind[r[R_FINGER_R + side]] - m->bind[hand]);
                    hand_rot[side] = pose_hand(v, m, side, wrist - elbow, &fore_rot[side]);
                    break;
                }

                case R_FORE_R:
                case R_FORE_L:
                    D[b] = fore_rot[side];
                    break;

                case R_HAND_R:
                case R_HAND_L:
                    D[b] = hand_rot[side];
                    break;

                case R_THIGH_R:
                case R_THIGH_L:
                {
                    // Biped hangs the thighs off the spine; keep them on the pelvis.
                    int calf = r[R_CALF_R + side];
                    int foot = r[R_FOOT_R + side];
                    vec3 bt = m->bind[calf] - m->bind[b];
                    vec3 bs = m->bind[foot] - m->bind[calf];
                    vec3 hinge_bind = cross(bt, bs);
                    vec3 pole = bend_of(k->hip[side], k->knee[side], k->ankle[side], k->fwd);
                    vec3 knee;
                    vec3 ankle;
                    vec3 hinge;
                    J[b] = k->pelvis + mul(P, m->bind[b] - m->bind[r[R_PELVIS]]);
                    solve_two_bone(J[b], k->ankle[side], length(bt), length(bs), pole, &knee, &ankle);
                    hinge = cross(knee - J[b], ankle - knee);
                    D[b] = aim(bt, hinge_bind, knee - J[b], hinge);
                    calf_rot[side] = aim(bs, hinge_bind, ankle - knee, hinge);
                    break;
                }

                case R_CALF_R:
                case R_CALF_L:
                    D[b] = calf_rot[side];
                    break;

                case R_FOOT_R:
                case R_FOOT_L:
                {
                    // Point the foot at the scripted toe, sole level across.
                    int toe = r[R_TOE_R + side];
                    vec3 bft = m->bind[toe] - m->bind[b];
                    D[b] = aim(bft, up, k->toe[side] - J[b], up);
                    break;
                }

                case R_TOE_R:
                case R_TOE_L:
                {
                    // The toes bend at the ball of the foot: with the heel up
                    // they stay flat on the ground instead of digging into it.
                    vec3 ahead = mul(D[b], v3(0.0f, 0.0f, 1.0f));
                    if (ahead.y < 0.0f)
                    {
                        D[b] = aim(v3(0.0f, 0.0f, 1.0f), up, normalize(v3(ahead.x, 0.0f, ahead.z)), up);
                    }
                    break;
                }

                default:
                    break;
            }

            // Fingers: relaxed, gripping the logs, or a fist. A relaxed hand is
            // never flat or evenly curled: each finger towards the little one
            // curls a little more, and the fingers fan out as the hand opens.
            // Scratching works the fingers, not the whole hand.
            if (m->curl[b] > 0.0f && par >= 0)
            {
                static const float CASCADE[5] = { 0.8f, 0.72f, 0.95f, 1.12f, 1.3f };
                int hs = m->curl_side[b];
                int finger = (m->finger_of[b] >= 0 && m->finger_of[b] < 5) ? m->finger_of[b] : 2;
                float fist = clampf(v->params[(hs == 0) ? P_FIST_R : P_FIST_L], -1.0f, 1.0f);
                float grip = (0.26f + 0.22f * saturatef(v->params[P_HOLD])) * CASCADE[finger];
                float amount = (fist >= 0.0f) ? (grip + (1.0f - grip) * fist) : (grip * (1.0f + fist));
                mat3 base = D[par];
                if (hs == 0 && finger > 0 && v->params[P_SCRATCH] > 0.0f)
                {
                    amount += v->params[P_SCRATCH] * (0.25f + 0.25f * sinf(v->t * 27.0f - (float)finger * 0.7f));
                }
                if (m->spread[b] != 0.0f)
                {
                    float open = 0.3f + 0.7f * saturatef(-fist);
                    base = mul(rot_axis(normalize(mul(D[par], m->palm[hs])), m->spread[b] * open), D[par]);
                }
                D[b] = mul(rot_axis(normalize(mul(base, m->curl_axis[b])), m->curl[b] * amount), base);
            }
        }

        for (b = 0; b < m->bone_count; b++)
        {
            write_bone(v->pose.bones[b], D[b], J[b], m->bind[b]);
        }
        face_weights(v->params, v->blink, v->pose.shapes);

        // The skeleton follows the model, so the logs, the shadow and the
        // events line up with what is drawn.
        for (b = 0; b < 2; b++)
        {
            k->shoulder[b] = J[r[R_UPPER_R + b]];
            k->elbow[b] = J[r[R_FORE_R + b]];
            k->wrist[b] = J[r[R_HAND_R + b]];
            k->hand_dir[b] = normalize(mul(D[r[R_HAND_R + b]], hand_bind[b]));
            k->hip[b] = J[r[R_THIGH_R + b]];
            k->knee[b] = J[r[R_CALF_R + b]];
            k->ankle[b] = J[r[R_FOOT_R + b]];
            k->toe[b] = J[r[R_TOE_R + b]];
        }
        k->neck = J[r[R_NECK]];
        k->head = J[r[R_HEAD]] + k->hy * 0.08f + k->hz * 0.02f;
    }
}
