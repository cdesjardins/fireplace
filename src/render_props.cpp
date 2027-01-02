/*
 * Props: the spruces, the stump, the fallen trunk, the rocks, the ferns and
 * the dry branches on the shore, from assets/props.pak (tools/props.py),
 * drawn after the ray-traced scene into the same HDR target and depth
 * buffer and lit like it (shaders/prop.hlsl). Every model is drawn
 * instanced, from a list of placements made when the world starts
 * (props_lay_out), a layout of its own for each run's seed. Each
 * placement's shadow proxies, capsules standing in for it, go to the scene
 * pass in the frame's constants, so the ground, the stones, the visitor and
 * the other props are shaded by it. The props are drawn twice: depth alone
 * first, then lit where they are in front, as the crowns' cards overlap
 * many deep and their lighting is the ray-traced scene's. The first frame
 * needs the models, so they are loaded at start-up, one thread per model.
 */
#include "renderer.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wincodec.h>

#include "mathx.h"
#include "pak.h"
#include "resource.h"
#include "vs_prop.h"
#include "ps_prop.h"
#include "ps_prop_depth.h"

/* Bytes in the mesh blob (see mesh_blob in tools/props.py). */
#define MESH_HEADER 24
#define MESH_VERTEX 48
#define MESH_PART 40
#define MESH_NAME 32
#define MESH_PROXY 36

/* Instances the per-frame buffer holds: a placement is drawn once per part of its group. */
#define PROP_MAX_INSTANCES 256

/* The models, in the order of renderer::props. */
#define PROP_SPRUCE 0
#define PROP_STUMP 1
#define PROP_TRUNK 2
#define PROP_ROCKS 3
#define PROP_FERNS 4
#define PROP_BRANCHES 5

static const char* const PROP_NAMES[PROP_COUNT] = { "spruce", "stump", "trunk", "rocks", "ferns", "branches" };

/* The spruces' groups (tools/props.py, SPRUCES): two big, two young. */
#define SPRUCE_BIG 0
#define SPRUCE_TALL 1
#define SPRUCE_YOUNG 2
#define SPRUCE_YOUNG_TALL 3

/* Mirrors the per-instance input of vs_prop in shaders/prop.hlsl. */
struct prop_instance
{
    float world[3][4];
    float params[4];                     // sway, height, part flags, phase
    float own[4];                        // the first of its shadow proxies, how many
};

/* One model, loaded on its own thread. */
struct prop_job
{
    ID3D11Device* device;
    const char* name;
    HANDLE thread;
    bool ok;
    prop_gpu result;
};

/*
 * Where a prop stands: a group of a model at (x, z) on the ground, turned
 * yaw degrees about y (positive turns +z towards +x), scaled, sunk this far
 * into the ground, its top swaying this many metres in a full breeze.
 */
struct prop_spot
{
    int prop;
    int group;
    float x;
    float z;
    float yaw;
    float scale;
    float sink;
    float sway;
};

/*
 * The rules of the shore's layout, which props_lay_out draws afresh for
 * each run. Visitors walk in along z = 1.14 from either side to stand at
 * z = 0.98 in front of the ring (character.cpp), so nothing stands in front
 * of PATH_BACK, and nothing in the strip FIRE_CLEAR either side of the
 * fire, which keeps the fire and the lake behind it in plain view. The
 * bank falls from the shore line (shore_line) to the water about 1.45 m
 * further on. The big spruces stand down the bank at either side, their
 * crowns well above a visitor's head; the young ones nearer in, at the
 * edges of the close view. The trunk, the stump and the branches lie on
 * the level ground; the rocks and the ferns may stand on the top of the
 * bank too.
 */
#define PATH_BACK 0.35f
#define FIRE_CLEAR 1.1f
/* How far down the bank (below the shore line) the rocks and ferns may stand. */
#define BANK_REACH 0.35f
/* Placements tried for each prop before it is left out. */
#define LAYOUT_TRIES 80

/* The ground a prop needs: level ground all under it, or the bank's top will do. */
#define FOOT_LEVEL 0
#define FOOT_BANK 1
#define FOOT_TREE 2

/* A prop's footprint on the ground: a capsule from (ax, az) to (bx, bz), of radius r. */
struct footprint
{
    float ax;
    float az;
    float bx;
    float bz;
    float r;
};

/* The layout as it is drawn: the spots chosen so far and the ground they take. */
struct layout_plan
{
    prop_spot spots[PROP_MAX_PLACES];
    footprint feet[PROP_MAX_PLACES];
    int count;
};

static void write_cb(ID3D11DeviceContext* ctx, ID3D11Buffer* buffer, const void* data, size_t size)
{
    D3D11_MAPPED_SUBRESOURCE mapped;

    if (SUCCEEDED(ctx->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        memcpy(mapped.pData, data, size);
        ctx->Unmap(buffer, 0);
    }
}

static uint32_t read_u32(const unsigned char* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float read_f32(const unsigned char* p)
{
    uint32_t u = read_u32(p);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

/* Where the level ground ends and the bank begins, at x. */
static float shore_line(float x)
{
    return SHORE_Z - SHORE_BEND * x * x;
}

/* The shore's height at (x, z): flat, then the bank down to the water (as in world.cpp). */
static float ground_height(float x, float z)
{
    float shore = shore_line(x);
    float y = 0.0f;

    if (z < shore)
    {
        y = fmaxf(-SHORE_SLOPE * (shore - z), WATER_Y);
    }
    return y;
}

// ------------------------------------------------------------------- load

/* Decode "<prop>/<material>.<kind>" from the props pak. */
static bool decode_prop_blob(IWICImagingFactory* f, const char* prop, int material, const char* kind, UINT* w, UINT* h,
                             unsigned char** pixels)
{
    char name[64];
    const void* data = nullptr;
    size_t size = 0;
    bool ok;

    *pixels = nullptr;
    snprintf(name, sizeof(name), "%s/%d.%s", prop, material, kind);
    ok = pak_find(IDR_PROPS, name, &data, &size);
    ok = ok && image_decode(f, data, size, w, h, pixels);
    return ok;
}

/*
 * A material's two textures: colour with metalness in alpha (or, for a
 * cut-out material, which has no metal, its coverage from "<i>.alpha"), and
 * the normal with occlusion in blue and roughness in alpha.
 */
static bool load_prop_material(prop_job* job, IWICImagingFactory* f, int material)
{
    unsigned char* color = nullptr;
    unsigned char* nrm = nullptr;
    unsigned char* rm = nullptr;
    unsigned char* alpha = nullptr;
    char name[64];
    const void* data = nullptr;
    size_t size = 0;
    UINT cw = 0;
    UINT ch = 0;
    UINT nw = 0;
    UINT nh = 0;
    UINT rw = 0;
    UINT rh = 0;
    UINT aw = 0;
    UINT ah = 0;
    bool ok;

    ok = decode_prop_blob(f, job->name, material, "color", &cw, &ch, &color);
    ok = ok && decode_prop_blob(f, job->name, material, "nrm", &nw, &nh, &nrm);
    ok = ok && decode_prop_blob(f, job->name, material, "rm", &rw, &rh, &rm);
    ok = ok && nw == cw && nh == ch && rw == cw && rh == ch;
    snprintf(name, sizeof(name), "%s/%d.alpha", job->name, material);
    if (ok && pak_find(IDR_PROPS, name, &data, &size))
    {
        ok = image_decode(f, data, size, &aw, &ah, &alpha) && aw == cw && ah == ch;
    }
    if (ok)
    {
        size_t count = (size_t)cw * ch;
        size_t i;
        for (i = 0; i < count; i++)
        {
            color[i * 4 + 3] = (alpha != nullptr) ? alpha[i * 4] : rm[i * 4 + 1];
            nrm[i * 4 + 3] = rm[i * 4];
        }
    }
    ok = ok && texture_create(job->device, color, cw, ch, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, &job->result.color[material]);
    ok = ok && texture_create(job->device, nrm, nw, nh, DXGI_FORMAT_R8G8B8A8_UNORM, &job->result.normal[material]);
    free(color);
    free(nrm);
    free(rm);
    free(alpha);
    return ok;
}

/*
 * Each group's highest point, what its sway is measured against, and its
 * extent on the ground, what the layout keeps clear for it: from the
 * vertices its parts use.
 */
static void measure_groups(prop_gpu* g, const unsigned char* vertices, const unsigned char* indices)
{
    int i;

    for (i = 0; i < PROP_MAX_GROUPS; i++)
    {
        g->group_top[i] = 0.0f;
        g->group_box[i][0] = 1e9f;
        g->group_box[i][1] = 1e9f;
        g->group_box[i][2] = -1e9f;
        g->group_box[i][3] = -1e9f;
    }
    for (i = 0; i < g->part_count; i++)
    {
        const prop_part* part = &g->parts[i];
        float* box = g->group_box[part->group];
        UINT j;
        for (j = 0; j < part->count; j++)
        {
            const unsigned char* v = vertices + (size_t)read_u32(indices + ((size_t)part->first + j) * 4) * MESH_VERTEX;
            float x = read_f32(v);
            float y = read_f32(v + 4);
            float z = read_f32(v + 8);
            g->group_top[part->group] = (y > g->group_top[part->group]) ? y : g->group_top[part->group];
            box[0] = fminf(box[0], x);
            box[1] = fminf(box[1], z);
            box[2] = fmaxf(box[2], x);
            box[3] = fmaxf(box[3], z);
        }
    }
    for (i = 0; i < PROP_MAX_GROUPS; i++)
    {
        if (g->group_box[i][0] > g->group_box[i][2])
        {
            // A group with no parts takes no ground.
            g->group_box[i][0] = 0.0f;
            g->group_box[i][1] = 0.0f;
            g->group_box[i][2] = 0.0f;
            g->group_box[i][3] = 0.0f;
        }
    }
}

/*
 * Check the mesh blob and make its buffers. Every count and offset is
 * checked against the blob's size, and every index against the vertices.
 */
static bool load_prop_mesh(prop_job* job, const unsigned char* blob, size_t size)
{
    prop_gpu* g = &job->result;
    D3D11_BUFFER_DESC bd = {};
    D3D11_SUBRESOURCE_DATA init = {};
    uint32_t vertex_count = 0;
    uint32_t index_count = 0;
    uint32_t part_count = 0;
    uint32_t material_count = 0;
    uint32_t proxy_count = 0;
    const unsigned char* vertices = nullptr;
    const unsigned char* indices = nullptr;
    const unsigned char* parts = nullptr;
    const unsigned char* proxies = nullptr;
    bool ok;
    uint32_t i;

    ok = size >= MESH_HEADER && memcmp(blob, "PRP3", 4) == 0;
    if (ok)
    {
        vertex_count = read_u32(blob + 4);
        index_count = read_u32(blob + 8);
        part_count = read_u32(blob + 12);
        material_count = read_u32(blob + 16);
        proxy_count = read_u32(blob + 20);
        ok = vertex_count > 0 && vertex_count < (1u << 24) && index_count > 0 && index_count < (1u << 26) &&
             (index_count % 3) == 0 && part_count > 0 && part_count <= PROP_MAX_PARTS && material_count > 0 &&
             material_count <= PROP_MAX_MATERIALS && proxy_count <= PROP_MAX_PROXIES;
    }
    if (ok)
    {
        size_t need = MESH_HEADER + (size_t)vertex_count * MESH_VERTEX + (size_t)index_count * 4 +
                      (size_t)part_count * MESH_PART + (size_t)material_count * MESH_NAME +
                      (size_t)proxy_count * MESH_PROXY;
        ok = need <= size;
        vertices = blob + MESH_HEADER;
        indices = vertices + (size_t)vertex_count * MESH_VERTEX;
        parts = indices + (size_t)index_count * 4;
        proxies = parts + (size_t)part_count * MESH_PART + (size_t)material_count * MESH_NAME;
    }
    for (i = 0; ok && i < index_count; i++)
    {
        ok = read_u32(indices + (size_t)i * 4) < vertex_count;
    }
    g->group_count = 0;
    for (i = 0; ok && i < part_count; i++)
    {
        const unsigned char* p = parts + (size_t)i * MESH_PART;
        prop_part* part = &g->parts[i];
        part->first = read_u32(p);
        part->count = read_u32(p + 4);
        part->material = read_u32(p + 8);
        part->group = read_u32(p + 16);
        part->flags = read_u32(p + 20);
        // p + 12 is a kind of part, kept from the indoor format: only fixed parts (0) are left.
        ok = part->first <= index_count && part->count <= index_count - part->first && part->material < material_count &&
             read_u32(p + 12) == 0 && part->group < PROP_MAX_GROUPS;
        if (ok && (int)part->group >= g->group_count)
        {
            g->group_count = (int)part->group + 1;
        }
    }
    for (i = 0; ok && i < proxy_count; i++)
    {
        const unsigned char* p = proxies + (size_t)i * MESH_PROXY;
        prop_proxy* x = &g->proxies[i];
        int k;
        x->group = read_u32(p);
        for (k = 0; k < 3; k++)
        {
            x->a[k] = read_f32(p + 4 + k * 4);
            x->b[k] = read_f32(p + 16 + k * 4);
        }
        x->radius = read_f32(p + 28);
        x->opacity = read_f32(p + 32);
        ok = x->group < PROP_MAX_GROUPS && x->radius > 0.0f && x->radius < 20.0f;
    }
    if (ok)
    {
        g->part_count = (int)part_count;
        g->material_count = (int)material_count;
        g->proxy_count = (int)proxy_count;
        measure_groups(g, vertices, indices);
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.ByteWidth = vertex_count * MESH_VERTEX;
        init.pSysMem = vertices;
        ok = SUCCEEDED(job->device->CreateBuffer(&bd, &init, &g->vb));
    }
    if (ok)
    {
        bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        bd.ByteWidth = index_count * 4;
        init.pSysMem = indices;
        ok = SUCCEEDED(job->device->CreateBuffer(&bd, &init, &g->ib));
    }
    return ok;
}

/* Load one model. Runs on a loader thread: it only creates resources. */
static bool load_prop(prop_job* job)
{
    ComPtr<IWICImagingFactory> factory;
    char name[64];
    const void* data = nullptr;
    size_t size = 0;
    bool com_ready;
    bool ok;
    int i;

    com_ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    snprintf(name, sizeof(name), "%s/mesh", job->name);
    ok = pak_find(IDR_PROPS, name, &data, &size);
    ok = ok && load_prop_mesh(job, (const unsigned char*)data, size);
    ok = ok && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    for (i = 0; ok && i < job->result.material_count; i++)
    {
        ok = load_prop_material(job, factory.Get(), i);
    }
    factory.Reset();
    if (com_ready)
    {
        CoUninitialize();
    }
    return ok;
}

static DWORD WINAPI prop_thread(void* arg)
{
    prop_job* job = (prop_job*)arg;
    job->ok = load_prop(job);
    return 0;
}

// ------------------------------------------------------------- placements

/* p through the placement's transform. */
static void place_point(const prop_placement* pl, const float* p, float* out)
{
    int k;

    for (k = 0; k < 3; k++)
    {
        out[k] = pl->world[k][0] * p[0] + pl->world[k][1] * p[1] + pl->world[k][2] * p[2] + pl->world[k][3];
    }
}

/* Add the proxies of the placement's group, in the world, to the renderer's occluders. */
static void add_proxies(renderer* r, prop_placement* pl, const prop_gpu* g, float scale)
{
    int i;

    pl->occ_first = r->prop_occ_count;
    pl->occ_count = 0;
    for (i = 0; i < g->proxy_count && r->prop_occ_count < MAX_OCCLUDERS; i++)
    {
        const prop_proxy* x = &g->proxies[i];
        if ((int)x->group == pl->group)
        {
            float* a = r->prop_occ[r->prop_occ_count * 2];
            float* b = r->prop_occ[r->prop_occ_count * 2 + 1];
            place_point(pl, x->a, a);
            place_point(pl, x->b, b);
            a[3] = x->radius * scale;
            b[3] = x->opacity;
            r->prop_occ_count++;
            pl->occ_count++;
        }
    }
}

/* Stand a spot's prop on the ground: its placement, and its proxies among the occluders. */
static void place_spot(renderer* r, const prop_spot* s, int index)
{
    const prop_gpu* g = &r->props[s->prop];

    if (g->ok && s->group < g->group_count && r->prop_place_count < PROP_MAX_PLACES)
    {
        prop_placement* pl = &r->prop_places[r->prop_place_count];
        float a = s->yaw * (3.14159265f / 180.0f);
        float c = cosf(a) * s->scale;
        float sn = sinf(a) * s->scale;
        memset(pl, 0, sizeof(*pl));
        pl->prop = s->prop;
        pl->group = s->group;
        // Scaled, then turned about y (as m34_turn_y did), then moved to its spot on the ground.
        pl->world[0][0] = c;
        pl->world[0][2] = sn;
        pl->world[0][3] = s->x;
        pl->world[1][1] = s->scale;
        pl->world[1][3] = ground_height(s->x, s->z) - s->sink;
        pl->world[2][0] = -sn;
        pl->world[2][2] = c;
        pl->world[2][3] = s->z;
        pl->sway = s->sway;
        pl->height = (g->group_top[s->group] > 0.1f) ? g->group_top[s->group] : 0.1f;
        pl->phase = (float)index * 2.39996f;
        add_proxies(r, pl, g, s->scale);
        r->prop_place_count++;
    }
}

/*
 * The ground a spot takes. A spruce: its trunk's foot, or a young one's low
 * branches. The rest: a capsule along the longer side of its group's
 * extent, turned and scaled as the spot is.
 */
static footprint spot_footprint(const renderer* r, const prop_spot* s)
{
    footprint f;

    if (s->prop == PROP_SPRUCE)
    {
        bool young = s->group == SPRUCE_YOUNG || s->group == SPRUCE_YOUNG_TALL;
        f.ax = s->x;
        f.az = s->z;
        f.bx = s->x;
        f.bz = s->z;
        f.r = (young ? 0.9f : 0.6f) * s->scale;
    }
    else
    {
        const float* box = r->props[s->prop].group_box[s->group];
        float a = s->yaw * (3.14159265f / 180.0f);
        float c = cosf(a);
        float sn = sinf(a);
        float cx = 0.5f * (box[0] + box[2]);
        float cz = 0.5f * (box[1] + box[3]);
        float hx = 0.5f * (box[2] - box[0]);
        float hz = 0.5f * (box[3] - box[1]);
        // Half the capsule's segment, in the model: along whichever side is longer.
        float ux = (hx >= hz) ? hx - hz : 0.0f;
        float uz = (hx >= hz) ? 0.0f : hz - hx;
        // Into the world as the placement's matrix takes it: x' = c x + s z, z' = -s x + c z.
        float mx = s->x + s->scale * (c * cx + sn * cz);
        float mz = s->z + s->scale * (c * cz - sn * cx);
        float dx = s->scale * (c * ux + sn * uz);
        float dz = s->scale * (c * uz - sn * ux);
        f.ax = mx - dx;
        f.az = mz - dz;
        f.bx = mx + dx;
        f.bz = mz + dz;
        f.r = fminf(hx, hz) * s->scale;
    }
    return f;
}

/* Distance from the point (px, pz) to the segment from (ax, az) to (bx, bz). */
static float point_segment(float px, float pz, float ax, float az, float bx, float bz)
{
    float dx = bx - ax;
    float dz = bz - az;
    float len2 = dx * dx + dz * dz;
    float t = 0.0f;

    if (len2 > 1e-12f)
    {
        t = clampf(((px - ax) * dx + (pz - az) * dz) / len2, 0.0f, 1.0f);
    }
    return hypotf(px - ax - t * dx, pz - az - t * dz);
}

/* Which side of the line from a to b the point p lies (the sign), and how far out times the line's length. */
static float side_of(float ax, float az, float bx, float bz, float px, float pz)
{
    return (bx - ax) * (pz - az) - (bz - az) * (px - ax);
}

/* The gap between two footprints, edge to edge: negative where they overlap. */
static float footprint_gap(const footprint* f, const footprint* g)
{
    float d = fminf(fminf(point_segment(f->ax, f->az, g->ax, g->az, g->bx, g->bz),
                          point_segment(f->bx, f->bz, g->ax, g->az, g->bx, g->bz)),
                    fminf(point_segment(g->ax, g->az, f->ax, f->az, f->bx, f->bz),
                          point_segment(g->bx, g->bz, f->ax, f->az, f->bx, f->bz)));
    float s1 = side_of(f->ax, f->az, f->bx, f->bz, g->ax, g->az);
    float s2 = side_of(f->ax, f->az, f->bx, f->bz, g->bx, g->bz);
    float s3 = side_of(g->ax, g->az, g->bx, g->bz, f->ax, f->az);
    float s4 = side_of(g->ax, g->az, g->bx, g->bz, f->bx, f->bz);

    // Segments that cross are no distance apart.
    if (s1 * s2 < 0.0f && s3 * s4 < 0.0f)
    {
        d = 0.0f;
    }
    return d - f->r - g->r;
}

/*
 * Whether a footprint keeps the layout's rules: behind the path, out of the
 * fire's strip, on the ground its kind needs, and gap clear of what is
 * placed already. Ferns may tuck in among the rest.
 */
static bool footprint_fits(const layout_plan* plan, const footprint* f, int foot, float gap, bool tucks)
{
    float x0 = fminf(f->ax, f->bx) - f->r;
    float x1 = fmaxf(f->ax, f->bx) + f->r;
    float front = fmaxf(f->az, f->bz) + f->r;
    float mx = 0.5f * (f->ax + f->bx);
    float mz = 0.5f * (f->az + f->bz);
    bool ok = front <= PATH_BACK && (x1 <= -FIRE_CLEAR || x0 >= FIRE_CLEAR);
    int i;

    if (ok && foot == FOOT_LEVEL)
    {
        // All of it on the level: both ends and the middle back from the shore line.
        ok = f->az - f->r >= shore_line(f->ax) + 0.05f && f->bz - f->r >= shore_line(f->bx) + 0.05f &&
             mz - f->r >= shore_line(mx) + 0.05f;
    }
    else if (ok && foot == FOOT_BANK)
    {
        ok = mz >= shore_line(mx) - BANK_REACH;
    }
    for (i = 0; ok && i < plan->count; i++)
    {
        float need = (tucks || plan->spots[i].prop == PROP_FERNS) ? -0.25f : gap;
        ok = footprint_gap(f, &plan->feet[i]) >= need;
    }
    return ok;
}

/* Add the spot to the plan if its model loaded and its footprint fits; true if it was added. */
static bool plan_try(layout_plan* plan, const renderer* r, const prop_spot* s, int foot, float gap)
{
    const prop_gpu* g = &r->props[s->prop];
    bool ok = plan->count < PROP_MAX_PLACES && g->ok && s->group >= 0 && s->group < g->group_count;
    footprint f = {};

    if (ok)
    {
        f = spot_footprint(r, s);
        ok = footprint_fits(plan, &f, foot, gap, s->prop == PROP_FERNS);
    }
    if (ok)
    {
        plan->spots[plan->count] = *s;
        plan->feet[plan->count] = f;
        plan->count++;
    }
    return ok;
}

/* Where a spruce may stand on its side: x from x0 to x1 out, d0 to d1 down the bank below the shore line. */
struct spruce_range
{
    int group;
    float x0;
    float x1;
    float d0;
    float d1;
    float scale0;
    float scale1;
    float sink;
    float sway;
};

/*
 * The big spruces stand down the bank, short of the water (about 1.45 m
 * below the shore line), at the edges of the wide view; the young ones
 * nearer in, at the edges of the close view.
 */
static const spruce_range SPRUCE_RANGES[4] =
{
    { SPRUCE_BIG, 5.5f, 6.7f, 0.75f, 1.1f, 0.92f, 1.08f, 0.05f, 0.30f },
    { SPRUCE_TALL, 6.3f, 7.5f, 0.85f, 1.2f, 0.92f, 1.08f, 0.05f, 0.35f },
    { SPRUCE_YOUNG, 3.4f, 4.6f, 0.2f, 0.5f, 0.85f, 1.15f, 0.02f, 0.08f },
    { SPRUCE_YOUNG_TALL, 4.0f, 5.3f, 0.3f, 0.65f, 0.85f, 1.15f, 0.02f, 0.10f },
};

static void plan_spruce(layout_plan* plan, const renderer* r, rng_state* rng, const spruce_range* range, float side)
{
    bool placed = false;
    int t;

    for (t = 0; !placed && t < LAYOUT_TRIES; t++)
    {
        prop_spot s;
        s.prop = PROP_SPRUCE;
        s.group = range->group;
        s.x = side * rng_range(rng, range->x0, range->x1);
        s.z = shore_line(s.x) - rng_range(rng, range->d0, range->d1);
        s.yaw = rng_range(rng, 0.0f, 360.0f);
        s.scale = rng_range(rng, range->scale0, range->scale1);
        s.sink = range->sink;
        s.sway = range->sway;
        placed = plan_try(plan, r, &s, FOOT_TREE, 0.3f);
    }
}

/* The fallen trunk on one side of the fire, a seat by it, lying more or less along the shore. */
static void plan_trunk(layout_plan* plan, const renderer* r, rng_state* rng, float side)
{
    const float* box = r->props[PROP_TRUNK].group_box[0];
    // The model's length along z instead of x: a quarter turn more.
    float turn = (box[3] - box[1] > box[2] - box[0]) ? 90.0f : 0.0f;
    bool placed = false;
    int t;

    for (t = 0; !placed && t < LAYOUT_TRIES; t++)
    {
        prop_spot s;
        s.prop = PROP_TRUNK;
        s.group = 0;
        s.x = side * rng_range(rng, 1.8f, 4.2f);
        s.z = rng_range(rng, -1.2f, -0.2f);
        s.yaw = turn + rng_range(rng, -35.0f, 35.0f) + ((rng_float(rng) < 0.5f) ? 180.0f : 0.0f);
        s.scale = rng_range(rng, 0.9f, 1.1f);
        s.sink = 0.03f;
        s.sway = 0.0f;
        placed = plan_try(plan, r, &s, FOOT_LEVEL, 0.15f);
    }
}

/* The stump on the other side of the fire. */
static void plan_stump(layout_plan* plan, const renderer* r, rng_state* rng, float side)
{
    bool placed = false;
    int t;

    for (t = 0; !placed && t < LAYOUT_TRIES; t++)
    {
        prop_spot s;
        s.prop = PROP_STUMP;
        s.group = 0;
        s.x = side * rng_range(rng, 1.8f, 4.5f);
        s.z = rng_range(rng, -1.3f, -0.2f);
        s.yaw = rng_range(rng, 0.0f, 360.0f);
        s.scale = rng_range(rng, 0.85f, 1.05f);
        s.sink = 0.02f;
        s.sway = 0.0f;
        placed = plan_try(plan, r, &s, FOOT_LEVEL, 0.15f);
    }
}

/*
 * One of a model's groups, chosen at random, scattered on the shore. On
 * the bank a prop sinks by half the fall of the ground under it, so its
 * downhill edge does not stand clear of it. A fern mostly grows at the
 * foot of a tree, a stump or a rock; a rock mostly lies near the bank's
 * top.
 */
static void plan_scatter(layout_plan* plan, const renderer* r, rng_state* rng, int prop, float scale0, float scale1,
                         float sink, float sway, int foot)
{
    bool placed = false;
    int t;

    for (t = 0; !placed && t < LAYOUT_TRIES; t++)
    {
        prop_spot s;
        float side = (rng_float(rng) < 0.5f) ? -1.0f : 1.0f;
        int anchor = rng_int(rng, plan->count);
        s.prop = prop;
        s.group = rng_int(rng, r->props[prop].group_count);
        s.x = side * rng_range(rng, FIRE_CLEAR, 6.2f);
        s.z = rng_range(rng, shore_line(s.x) - ((foot == FOOT_BANK) ? BANK_REACH : 0.0f), PATH_BACK);
        s.yaw = rng_range(rng, 0.0f, 360.0f);
        s.scale = rng_range(rng, scale0, scale1);
        s.sway = sway;
        if (prop == PROP_FERNS && plan->count > 0 && rng_float(rng) < 0.7f &&
            (plan->spots[anchor].prop == PROP_SPRUCE || plan->spots[anchor].prop == PROP_STUMP ||
             plan->spots[anchor].prop == PROP_ROCKS))
        {
            const footprint* a = &plan->feet[anchor];
            float ang = rng_range(rng, 0.0f, 6.2831853f);
            float dist = a->r + rng_range(rng, 0.1f, 0.6f);
            s.x = 0.5f * (a->ax + a->bx) + dist * cosf(ang);
            s.z = 0.5f * (a->az + a->bz) + dist * sinf(ang);
        }
        else if (prop == PROP_ROCKS && rng_float(rng) < 0.5f)
        {
            s.z = shore_line(s.x) + rng_range(rng, -BANK_REACH, 0.2f);
        }
        float reach = spot_footprint(r, &s).r;
        s.sink = sink * s.scale + 0.5f * (ground_height(s.x, s.z) - ground_height(s.x, s.z - reach));
        placed = plan_try(plan, r, &s, foot, 0.15f);
    }
}

void props_lay_out(renderer* r, uint64_t seed)
{
    layout_plan plan;
    rng_state rng;
    float big_side;
    float young_side;
    float trunk_side;
    int count;
    int i;
    char msg[96];

    rng_seed(&rng, seed ^ 0x5a0e5e7ull);
    plan.count = 0;
    // The spruces first, as they frame the view: the big ones on opposite
    // sides, and the young ones, each pair either way round.
    big_side = (rng_float(&rng) < 0.5f) ? -1.0f : 1.0f;
    young_side = (rng_float(&rng) < 0.5f) ? -1.0f : 1.0f;
    plan_spruce(&plan, r, &rng, &SPRUCE_RANGES[0], big_side);
    plan_spruce(&plan, r, &rng, &SPRUCE_RANGES[1], -big_side);
    plan_spruce(&plan, r, &rng, &SPRUCE_RANGES[2], young_side);
    plan_spruce(&plan, r, &rng, &SPRUCE_RANGES[3], -young_side);
    // The trunk and the stump across the fire from each other.
    trunk_side = (rng_float(&rng) < 0.5f) ? -1.0f : 1.0f;
    plan_trunk(&plan, r, &rng, trunk_side);
    plan_stump(&plan, r, &rng, -trunk_side);
    // The small things, as many as the shadow proxies left allow: one each.
    count = 3 + rng_int(&rng, 2);
    for (i = 0; i < count; i++)
    {
        plan_scatter(&plan, r, &rng, PROP_ROCKS, 0.22f, 0.42f, 0.12f, 0.0f, FOOT_BANK);
    }
    count = 2 + rng_int(&rng, 2);
    for (i = 0; i < count; i++)
    {
        plan_scatter(&plan, r, &rng, PROP_BRANCHES, 0.9f, 1.1f, 0.0f, 0.0f, FOOT_LEVEL);
    }
    count = 4 + rng_int(&rng, 3);
    for (i = 0; i < count; i++)
    {
        plan_scatter(&plan, r, &rng, PROP_FERNS, 0.8f, 1.15f, 0.0f, 0.03f, FOOT_BANK);
    }

    r->prop_place_count = 0;
    r->prop_occ_count = 0;
    r->prop_foot_count = 0;
    for (i = 0; i < plan.count; i++)
    {
        const prop_spot* s = &plan.spots[i];
        place_spot(r, s, i);
        if (s->prop != PROP_FERNS && s->prop != PROP_BRANCHES)
        {
            const footprint* f = &plan.feet[i];
            float* out = r->prop_feet[r->prop_foot_count];
            out[0] = f->ax;
            out[1] = f->az;
            out[2] = f->bx;
            out[3] = f->bz;
            // A spruce's footprint is its low branches' reach: the trunk is much less.
            out[4] = (s->prop == PROP_SPRUCE) ? 0.5f * f->r : f->r;
            r->prop_foot_count++;
        }
    }
    snprintf(msg, sizeof(msg), "Fireplace: props laid out: %d placed, %d shadow proxies\n", r->prop_place_count,
             r->prop_occ_count);
    OutputDebugStringA(msg);
}

int props_footprints(const renderer* r, float out[][5], int max)
{
    int n = (r->prop_foot_count < max) ? r->prop_foot_count : max;

    memcpy(out, r->prop_feet, sizeof(float) * 5 * (size_t)n);
    return n;
}

void props_occluders(const renderer* r, frame_constants* fc)
{
    memcpy(fc->occ, r->prop_occ, sizeof(float) * 8 * (size_t)r->prop_occ_count);
    fc->counts[3] = (float)r->prop_occ_count;
}

// ------------------------------------------------------------------- init

bool props_init(renderer* r)
{
    static const D3D11_INPUT_ELEMENT_DESC layout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "WORLD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "WORLD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "WORLD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "PARAMS", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "OWN", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 64, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
    };
    prop_job jobs[PROP_COUNT];
    ID3D11Device* d = r->device.Get();
    D3D11_BUFFER_DESC bd = {};
    D3D11_RASTERIZER_DESC rd = {};
    LARGE_INTEGER freq;
    LARGE_INTEGER t0;
    LARGE_INTEGER t1;
    char msg[112];
    bool ok = true;
    int i;

    ok = ok && SUCCEEDED(d->CreateVertexShader(g_vs_prop, sizeof(g_vs_prop), nullptr, &r->vs_prop));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_prop, sizeof(g_ps_prop), nullptr, &r->ps_prop));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_prop_depth, sizeof(g_ps_prop_depth), nullptr, &r->ps_prop_depth));
    ok = ok && SUCCEEDED(d->CreateInputLayout(layout, ARRAYSIZE(layout), g_vs_prop, sizeof(g_vs_prop), &r->il_prop));
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    bd.ByteWidth = sizeof(prop_instance) * PROP_MAX_INSTANCES;
    ok = ok && SUCCEEDED(d->CreateBuffer(&bd, nullptr, &r->prop_instances));
    // Both sides: the spruces' sprays and the ferns' fronds are single
    // cards. Counter-clockwise faces the camera, as for the people.
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.FrontCounterClockwise = TRUE;
    rd.DepthClipEnable = FALSE;
    ok = ok && SUCCEEDED(d->CreateRasterizerState(&rd, &r->raster_both));

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (i = 0; i < PROP_COUNT; i++)
    {
        jobs[i].device = d;
        jobs[i].name = PROP_NAMES[i];
        jobs[i].ok = false;
        jobs[i].thread = CreateThread(nullptr, 0, prop_thread, &jobs[i], 0, nullptr);
        if (jobs[i].thread == nullptr)
        {
            jobs[i].ok = load_prop(&jobs[i]);
        }
    }
    r->props_missing = 0;
    for (i = 0; i < PROP_COUNT; i++)
    {
        if (jobs[i].thread != nullptr)
        {
            WaitForSingleObject(jobs[i].thread, INFINITE);
            CloseHandle(jobs[i].thread);
        }
        // A model that will not load is left out; the shore is fine without it.
        jobs[i].result.ok = jobs[i].ok;
        r->props[i] = jobs[i].result;
        if (!jobs[i].ok)
        {
            r->props_missing++;
        }
    }
    // Nothing stands on the shore until the world starts and props_lay_out places it.
    r->prop_place_count = 0;
    r->prop_occ_count = 0;

    QueryPerformanceCounter(&t1);
    r->props_load_ms = (float)((double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart);
    snprintf(msg, sizeof(msg), "Fireplace: props loaded in %.0f ms, %d missing\n", r->props_load_ms,
             r->props_missing);
    OutputDebugStringA(msg);
    return ok;
}

// ------------------------------------------------------------------- draw

/* One instanced draw: a part of a model, at instances [first, first + count). */
struct prop_batch
{
    int prop;
    int part;
    UINT first;
    UINT count;
};

/* Draw the batches, for depth alone or lit. The instances are in the buffer already. */
static void draw_batches(renderer* r, const prop_batch* batches, int batch_count, bool depth_only)
{
    ID3D11DeviceContext* ctx = r->context.Get();
    ID3D11Buffer* vbs[2] = { nullptr, r->prop_instances.Get() };
    UINT strides[2] = { MESH_VERTEX, sizeof(prop_instance) };
    UINT offsets[2] = { 0, 0 };
    int i;

    for (i = 0; i < batch_count; i++)
    {
        const prop_gpu* g = &r->props[batches[i].prop];
        const prop_part* part = &g->parts[batches[i].part];
        ID3D11ShaderResourceView* tex[2] = { g->color[part->material].Get(), g->normal[part->material].Get() };
        if (!depth_only)
        {
            ctx->PSSetShader(r->ps_prop.Get(), nullptr, 0);
        }
        else if ((part->flags & PROP_CUTOUT) != 0)
        {
            ctx->PSSetShader(r->ps_prop_depth.Get(), nullptr, 0);
        }
        else
        {
            ctx->PSSetShader(nullptr, nullptr, 0);
        }
        vbs[0] = g->vb.Get();
        ctx->IASetVertexBuffers(0, 2, vbs, strides, offsets);
        ctx->IASetIndexBuffer(g->ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        ctx->PSSetShaderResources(5, 2, tex);
        ctx->DrawIndexedInstanced(part->count, batches[i].count, part->first, 0, batches[i].first);
    }
}

void props_draw(renderer* r, ID3D11ShaderResourceView* const* lights)
{
    static prop_instance instances[PROP_MAX_INSTANCES];
    static prop_batch batches[PROP_COUNT * PROP_MAX_PARTS];
    ID3D11DeviceContext* ctx = r->context.Get();
    UINT n = 0;
    int batch_count = 0;
    int i;
    int k;
    int j;

    // Every placement of a model's group, once for each of the group's parts.
    for (i = 0; i < PROP_COUNT; i++)
    {
        const prop_gpu* g = &r->props[i];
        for (k = 0; g->ok && k < g->part_count; k++)
        {
            const prop_part* part = &g->parts[k];
            UINT first = n;
            for (j = 0; j < r->prop_place_count && n < PROP_MAX_INSTANCES; j++)
            {
                const prop_placement* pl = &r->prop_places[j];
                if (pl->prop == i && pl->group == (int)part->group)
                {
                    memcpy(instances[n].world, pl->world, sizeof(instances[n].world));
                    instances[n].params[0] = pl->sway;
                    instances[n].params[1] = pl->height;
                    instances[n].params[2] = (float)part->flags;
                    instances[n].params[3] = pl->phase;
                    instances[n].own[0] = (float)pl->occ_first;
                    instances[n].own[1] = (float)pl->occ_count;
                    instances[n].own[2] = 0.0f;
                    instances[n].own[3] = 0.0f;
                    n++;
                }
            }
            if (n > first)
            {
                batches[batch_count].prop = i;
                batches[batch_count].part = k;
                batches[batch_count].first = first;
                batches[batch_count].count = n - first;
                batch_count++;
            }
        }
    }

    if (batch_count > 0)
    {
        ID3D11RenderTargetView* rtv = nullptr;
        ID3D11DepthStencilView* dsv = nullptr;

        write_cb(ctx, r->prop_instances.Get(), instances, sizeof(prop_instance) * n);
        ctx->IASetInputLayout(r->il_prop.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(r->vs_prop.Get(), nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, r->cb_frame.GetAddressOf());
        ctx->PSSetConstantBuffers(0, 1, r->cb_frame.GetAddressOf());
        ctx->PSSetSamplers(1, 1, r->aniso_wrap.GetAddressOf());
        ctx->PSSetShaderResources(0, 3, lights);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        ctx->RSSetState(r->raster_both.Get());

        // Depth alone: the solid parts need no pixel shader, the cut-outs
        // only their coverage.
        ctx->OMGetRenderTargets(1, &rtv, &dsv);
        ctx->OMSetRenderTargets(0, nullptr, dsv);
        ctx->OMSetDepthStencilState(r->depth_less.Get(), 0);
        draw_batches(r, batches, batch_count, true);

        // Lit, where the depth is the props' own: the same vertex shader
        // gives the same depth, so the test passes only for the nearest.
        ctx->OMSetRenderTargets(1, &rtv, dsv);
        ctx->OMSetDepthStencilState(r->depth_test_only.Get(), 0);
        draw_batches(r, batches, batch_count, false);

        if (rtv != nullptr)
        {
            rtv->Release();
        }
        if (dsv != nullptr)
        {
            dsv->Release();
        }
        ctx->RSSetState(r->raster.Get());
        ctx->IASetInputLayout(nullptr);
    }
}
