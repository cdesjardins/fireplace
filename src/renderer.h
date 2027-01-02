/*
 * Direct3D 11 renderer: one device shared by every output.
 *
 * Each frame the fire simulation (compute shaders) steps once per fixed
 * tick and sums its flames into light grids, and the sky table is
 * computed for the sun and the moon of the moment. Then, per output: the
 * scene pass ray-traces the pit, the shore, the lake and the far shore
 * into an HDR target and a depth buffer, any props and the visitor are
 * drawn on top as meshes, sparks and puffs are blended in, and a bloom
 * chain plus a tone-mapping composite produce the final image.
 */
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include "avatar.h"
#include "world_dims.h"

using Microsoft::WRL::ComPtr;

#define BLOOM_MAX_LEVELS 7
#define JACOBI_ITERATIONS 40

/*
 * The shore's photo materials (tools/room.py, assets/room.pak), in the order
 * shaders/scene.hlsl expects them: material i's colour (albedo, roughness in
 * alpha) is at t[ROOM_FIRST_SLOT + 2i], its normal (xy, occlusion in z) next.
 * The sky table and its light are at t7 and t8, below them.
 */
#define ROOM_MATERIALS 8
#define ROOM_FIRST_SLOT 10
#define SKY_SLOT 7

struct IWICImagingFactory;

/* Mirrors cbuffer frame_constants in shaders/common.hlsli. */
struct frame_constants
{
    float res[4];
    float proj[4];
    float cam[4];
    float coal[4];
    float counts[4];
    float light[4];
    float sun[4];
    float moon[4];
    float sky[4];
    float cel[3][4];
    float meteors[MAX_METEORS * 2][4];
    float stones[RING_STONES * 3][4];
    float logs[MAX_LOGS * 3][4];
    float caps[MAX_CAPS * 2][4];
    float cap_groups[MAX_CAP_GROUPS * 2][4];
    float occ[MAX_OCCLUDERS * 2][4];
};

/* Mirrors cbuffer sim_constants in shaders/fluid.hlsl. */
struct sim_constants
{
    float step[4];
    float flow[4];
    float burn[4];
    float decay[4];
    float emit[MAX_EMITTERS * 2][4];
};

/* Mirrors struct prim in shaders/character.hlsl. */
struct gpu_prim
{
    float a[4];
    float b[4];
    float ax[4];
    float ay[4];
    float az[4];
    float color[4];
    float color2[4];
    float cut[4];
};

/* Mirrors cbuffer char_constants in shaders/character.hlsl. */
struct char_constants
{
    float box[4];
    float info[4];
    float bound[4];
    float groups[MAX_GROUPS][4];
    float ranges[MAX_GROUPS][4];
};

/* Mirrors struct particle in shaders/particles.hlsl. */
struct gpu_particle
{
    float pos[4];
    float vel[4];
    float color[4];
    float extra[4];
};

/* Mirrors cbuffer avatar_bones in shaders/avatar.hlsl. */
struct avatar_constants
{
    float bones[AVATAR_MAX_BONES * 3][4];
};

/* A 3D person to draw this frame. */
struct avatar_draw
{
    bool visible;
    const avatar_model* model;
    const char* variant;         // texture variant, or nullptr
    const avatar_pose* pose;
};

#define DRAW_MAX_DOGS 2

struct char_draw
{
    bool visible;                // the distance-primitive pass (stand-in figure, carried logs, hats)
    char_constants cc;
    const gpu_prim* prims;
    int prim_count;              // all of them: the visitor's, then the dogs'
    int dog_count;               // the dogs on screen, each its own figure in prims
    char_constants dog_cc[DRAW_MAX_DOGS];
    avatar_draw avatar;
    const avatar_model* preload_model;   // the next visitor, to load before they arrive
    const char* preload_variant;
};

#define MAX_AVATAR_GPU 2

/* GPU copy of a model and its textures (see render_avatar.cpp). */
struct avatar_gpu
{
    const avatar_model* model;
    char variant[48];
    unsigned last_used;
    ComPtr<ID3D11Buffer> vb_static;      // tangent, uv, bone indices and weights
    ComPtr<ID3D11Buffer> vb_shaped;      // position and normal with the blend shapes applied
    ComPtr<ID3D11Buffer> ib;
    ComPtr<ID3D11ShaderResourceView> color[AVATAR_MAX_SUBMESHES];
    ComPtr<ID3D11ShaderResourceView> normal[AVATAR_MAX_SUBMESHES];
    float shapes[SH_COUNT];
    bool shapes_valid;
};

/*
 * A model being made on a worker thread. Decoding its textures takes about
 * a tenth of a second, which would stall the fire if done between frames.
 */
struct avatar_loader
{
    HANDLE thread;                       // nullptr when idle
    volatile LONG done;                  // set by the worker when it has finished
    bool ok;
    const avatar_model* model;
    char variant[48];
    ComPtr<ID3D11Device> device;         // held so the worker can finish during shutdown
    ComPtr<ID3D11ShaderResourceView> flat_normal;
    avatar_gpu result;
};

/*
 * The props' models (render_props.cpp, assets/props.pak): the spruces, the
 * stump, the fallen trunk, the rocks, the ferns and the dry branches.
 */
#define PROP_COUNT 6
#define PROP_MAX_PARTS 16
#define PROP_MAX_MATERIALS 2
#define PROP_MAX_GROUPS 8
#define PROP_MAX_PROXIES 32
#define PROP_MAX_PLACES 48

/* Part flags: coverage in the colour's alpha (cut out below a half), lit as leaves. */
#define PROP_CUTOUT 2
#define PROP_FOLIAGE 4

/* A run of a model's indices drawn with one material. */
struct prop_part
{
    UINT first;
    UINT count;
    UINT material;
    UINT group;                          // which of the model's objects (a rock of the set) it belongs to
    UINT flags;                          // PROP_CUTOUT, PROP_FOLIAGE
};

/* A capsule standing in for a group in the ray-traced scene's shadows, in model space. */
struct prop_proxy
{
    UINT group;
    float a[3];
    float b[3];
    float radius;
    float opacity;                       // 1 = solid; a crown lets some light through
};

/* Where a copy of one of a model's groups stands, and how it moves in the breeze. */
struct prop_placement
{
    int prop;
    int group;
    float world[3][4];
    float sway;                          // metres its top leans at full breeze
    float height;                        // of the group, in model space, for the sway
    float phase;                         // of its sway, so no two move together
    int occ_first;                       // its proxies in renderer::prop_occ
    int occ_count;
};

/* GPU copy of a prop model. */
struct prop_gpu
{
    bool ok;                             // false: it would not load and is left out
    ComPtr<ID3D11Buffer> vb;             // position, normal, tangent, uv (48 bytes)
    ComPtr<ID3D11Buffer> ib;             // 32-bit indices
    prop_part parts[PROP_MAX_PARTS];
    int part_count;
    int material_count;
    int group_count;
    float group_top[PROP_MAX_GROUPS];    // each group's highest point
    float group_box[PROP_MAX_GROUPS][4]; // each group's extent on the ground: min x, min z, max x, max z
    prop_proxy proxies[PROP_MAX_PROXIES];
    int proxy_count;
    ComPtr<ID3D11ShaderResourceView> color[PROP_MAX_MATERIALS];    // albedo, metalness or coverage in alpha
    ComPtr<ID3D11ShaderResourceView> normal[PROP_MAX_MATERIALS];   // normal xy, occlusion, roughness
};

/*
 * GPU time per stage of a frame, for the bench: the fire simulation and its
 * lights, the scene pass, the props, the visitor and sparks, and bloom
 * with the composite. Timestamp queries, read GPU_TIMING_LAG frames later.
 * The first stage starts at the frame's first stamp, so it also holds any
 * time the GPU waited for the CPU to simulate.
 */
#define GPU_STAGES 5
#define GPU_TIMING_LAG 4

struct gpu_timing
{
    bool enabled;
    int frame;                           // frames begun
    ComPtr<ID3D11Query> disjoint[GPU_TIMING_LAG];
    ComPtr<ID3D11Query> stamps[GPU_TIMING_LAG][GPU_STAGES + 1];
    double sum_ms[GPU_STAGES];
    int samples;
};

struct render_target
{
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11ShaderResourceView> srv;
    UINT width;
    UINT height;
};

/* A texture the fire simulation reads and writes. */
struct sim_texture
{
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
};

/* Something we draw into: a window's swap chain, or an off-screen texture. */
struct render_output
{
    HWND hwnd;
    ComPtr<IDXGISwapChain1> swap_chain;
    render_target final_target;
    render_target scene;
    ComPtr<ID3D11Texture2D> depth;
    ComPtr<ID3D11DepthStencilView> dsv;
    render_target bloom[BLOOM_MAX_LEVELS];
    int bloom_levels;
    render_target ldr;                   // tone mapped, at the output's size, before the anti-aliasing
    UINT width;
    UINT height;
    float render_scale;
    UINT present_interval;
};

struct renderer
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIFactory2> factory;

    ComPtr<ID3D11VertexShader> vs_fullscreen;
    ComPtr<ID3D11PixelShader> ps_scene;
    ComPtr<ID3D11PixelShader> ps_downsample;
    ComPtr<ID3D11PixelShader> ps_upsample;
    ComPtr<ID3D11PixelShader> ps_composite;
    ComPtr<ID3D11PixelShader> ps_fxaa;
    ComPtr<ID3D11VertexShader> vs_char;
    ComPtr<ID3D11PixelShader> ps_char;
    ComPtr<ID3D11VertexShader> vs_particle;
    ComPtr<ID3D11PixelShader> ps_particle;
    ComPtr<ID3D11ComputeShader> cs_advect;
    ComPtr<ID3D11ComputeShader> cs_advect_back;
    ComPtr<ID3D11ComputeShader> cs_forces;
    ComPtr<ID3D11ComputeShader> cs_curl;
    ComPtr<ID3D11ComputeShader> cs_vorticity;
    ComPtr<ID3D11ComputeShader> cs_divergence;
    ComPtr<ID3D11ComputeShader> cs_jacobi;
    ComPtr<ID3D11ComputeShader> cs_project;
    ComPtr<ID3D11ComputeShader> cs_lights_fine;
    ComPtr<ID3D11ComputeShader> cs_lights_wide;
    ComPtr<ID3D11ComputeShader> cs_sky_lut;
    ComPtr<ID3D11ComputeShader> cs_sky_aux;

    ComPtr<ID3D11Buffer> cb_frame;
    ComPtr<ID3D11Buffer> cb_sim;
    ComPtr<ID3D11Buffer> cb_char;
    ComPtr<ID3D11Buffer> cb_particle;
    ComPtr<ID3D11Buffer> cb_post;
    ComPtr<ID3D11Buffer> prims;
    ComPtr<ID3D11ShaderResourceView> prims_srv;
    ComPtr<ID3D11Buffer> particles;
    ComPtr<ID3D11ShaderResourceView> particles_srv;

    // Fire simulation state. Velocity and scalars rotate through these
    // textures every step (see renderer_fire_step).
    sim_texture vel[3];
    sim_texture scal[4];
    sim_texture pressure[2];
    sim_texture divergence;
    sim_texture curl;
    sim_texture fine_lights;
    sim_texture wide_lights;
    sim_texture sky_lut;                 // the sky's colour by direction, worked out each frame
    sim_texture sky_aux;                 // the sky's ambient light, and the sun's and moon's at the ground
    int scal_current;

    // The 3D people.
    ComPtr<ID3D11VertexShader> vs_avatar;
    ComPtr<ID3D11PixelShader> ps_avatar;
    ComPtr<ID3D11InputLayout> il_avatar;
    ComPtr<ID3D11Buffer> cb_avatar;
    ComPtr<ID3D11Buffer> cb_avatar_draw;
    ComPtr<ID3D11SamplerState> aniso_wrap;
    ComPtr<ID3D11RasterizerState> raster_cull;
    ComPtr<ID3D11ShaderResourceView> flat_normal;
    avatar_gpu avatars[MAX_AVATAR_GPU];
    unsigned avatar_clock;
    avatar_loader avatar_load;
    const avatar_model* avatar_failed;   // the last model that would not load, not retried
    char avatar_failed_variant[48];
    bool avatar_blocking;                // wait for loads (offline renders must show every frame)

    // The props (render_props.cpp).
    ComPtr<ID3D11VertexShader> vs_prop;
    ComPtr<ID3D11PixelShader> ps_prop;
    ComPtr<ID3D11PixelShader> ps_prop_depth;        // the depth pre-pass: cut-outs only
    ComPtr<ID3D11InputLayout> il_prop;
    ComPtr<ID3D11Buffer> prop_instances;         // per-frame instance data (dynamic vertex buffer)
    ComPtr<ID3D11RasterizerState> raster_both;   // no culling, counter-clockwise in front
    prop_gpu props[PROP_COUNT];
    prop_placement prop_places[PROP_MAX_PLACES];
    int prop_place_count;
    float prop_occ[MAX_OCCLUDERS * 2][4];   // the placed props' shadow proxies, in the world
    int prop_occ_count;
    float prop_feet[PROP_MAX_PLACES][5];    // the solid props' footprints: x0, z0, x1, z1, radius
    int prop_foot_count;
    float props_load_ms;
    int props_missing;
    bool props_hidden;                   // leave them out (the bench's props=0)

    // The shore's photo materials (render_room.cpp).
    ComPtr<ID3D11ShaderResourceView> room_srv[ROOM_MATERIALS * 2];
    float room_load_ms;                  // how long loading them took, for the bench
    int room_missing;                    // materials that would not load (drawn flat grey)

    ComPtr<ID3D11SamplerState> linear_clamp;
    ComPtr<ID3D11BlendState> blend_add;
    ComPtr<ID3D11BlendState> blend_premul;
    ComPtr<ID3D11DepthStencilState> depth_always;
    ComPtr<ID3D11DepthStencilState> depth_less;
    ComPtr<ID3D11DepthStencilState> depth_test_only;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11Query> frame_done;
    gpu_timing timing;
};

/* Per-frame inputs of the post pass. */
struct post_params
{
    float exposure;
    float fade;
    float time;
    float shimmer_rect[4];   // uv rectangle of the heat shimmer
};

bool renderer_init(renderer* r);
bool output_init_window(renderer* r, render_output* o, HWND hwnd, UINT width, UINT height, float render_scale);
bool output_init_offscreen(renderer* r, render_output* o, UINT width, UINT height, float render_scale);
bool output_resize(renderer* r, render_output* o, UINT width, UINT height);
void output_release(render_output* o);

/* Clear the fire simulation to still, cold air. */
void renderer_fire_reset(renderer* r);
/* Advance the fire simulation by one step. */
void renderer_fire_step(renderer* r, const sim_constants* sc);
/* Sum the flames into the light grids the scene and visitors are lit by. */
void renderer_fire_lights(renderer* r);
/* Debugging: write the scalar and velocity fields and the light grids to a raw file. */
bool renderer_fire_dump(renderer* r, const wchar_t* path);

/* Decode a JPEG or PNG from memory into 8-bit RGBA; free *pixels with free(). */
bool image_decode(IWICImagingFactory* f, const void* data, size_t size, UINT* w, UINT* h, unsigned char** pixels);
/* An immutable 8-bit RGBA texture with a full box-filtered mip chain. */
bool texture_create(ID3D11Device* d, const unsigned char* pixels, UINT w, UINT h, DXGI_FORMAT format,
                    ComPtr<ID3D11ShaderResourceView>* srv);
/* Load the shore's photo materials; a material that will not load is drawn flat grey. */
bool room_textures_init(renderer* r);

/* Load the props; one that will not load is left out. False only if the shaders fail. */
bool props_init(renderer* r);
/* Lay the loaded props out on the shore, a layout of their own for each seed. */
void props_lay_out(renderer* r, uint64_t seed);
/*
 * Where the solid props stand on the ground, for the dogs to walk round:
 * each a capsule {x0, z0, x1, z1, radius}, up to max. Ferns and dry
 * branches are walked through. Returns how many.
 */
int props_footprints(const renderer* r, float out[][5], int max);
/* Add the placed props' shadow proxies to the frame's constants. */
void props_occluders(const renderer* r, frame_constants* fc);
/* Draw the props into the bound HDR target and depth buffer. lights are the scene's SRVs 0..2. */
void props_draw(renderer* r, ID3D11ShaderResourceView* const* lights);

/* Shaders and states for the 3D people (render_avatar.cpp). */
bool avatar_renderer_init(renderer* r);
/* Draw a 3D person into the bound HDR target and depth buffer. lights are the scene's SRVs 0..2.
   Draws nothing while the model is still loading, unless r->avatar_blocking is set. */
void avatar_renderer_draw(renderer* r, const avatar_draw* ad, ID3D11ShaderResourceView* const* lights);
/* Start loading a model that will be drawn soon (no-op if it is loaded or loading). */
void avatar_renderer_preload(renderer* r, const avatar_model* m, const char* variant);
/* Wait for a model load in progress, before shutting down. */
void avatar_renderer_wait(renderer* r);

void renderer_draw(renderer* r, render_output* o, const frame_constants* fc, const char_draw* cd,
                   const gpu_particle* particles, int particle_count, const post_params* pp);
/* Returns false when nothing reached the screen (error, or the window is occluded). */
bool output_present(render_output* o, UINT sync_interval);
void renderer_wait_idle(renderer* r);
/* GPU timing for the bench: start, then frame_begin before each frame's
   simulation and frame_end after its draw; finish reads the last frames.
   The averages are in r->timing (sum_ms / samples). */
bool renderer_timing_start(renderer* r);
void renderer_timing_frame_begin(renderer* r);
void renderer_timing_frame_end(renderer* r);
void renderer_timing_finish(renderer* r);
/* Read the output back as 32-bit BGRA (pitch = width * 4). */
bool output_read_pixels(renderer* r, render_output* o, unsigned char* pixels);
bool write_png(const wchar_t* path, UINT width, UINT height, const unsigned char* pixels, UINT pitch);
