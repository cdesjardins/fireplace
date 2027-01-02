/*
 * Direct3D 11 renderer.
 *
 * Per frame: the fire simulation steps in compute shaders and is summed
 * into two tiny light textures. Per output, the scene shader fills an FP16
 * target and a depth buffer (it writes SV_Depth), the visitor and the
 * particles are blended on top with depth testing, a bloom chain of
 * half-size R11G11B10 targets is built by downsampling and upsampled back
 * additively, the composite pass tone maps everything, and FXAA smooths
 * the near things' edges on the way into the swap chain's back buffer.
 */
#include "renderer.h"

#include <stdio.h>
#include <string.h>
#include <wincodec.h>

#include "vs_fullscreen.h"
#include "ps_scene.h"
#include "ps_downsample.h"
#include "ps_upsample.h"
#include "ps_composite.h"
#include "ps_fxaa.h"
#include "vs_char.h"
#include "ps_char.h"
#include "vs_particle.h"
#include "ps_particle.h"
#include "cs_advect.h"
#include "cs_advect_back.h"
#include "cs_forces.h"
#include "cs_curl.h"
#include "cs_vorticity.h"
#include "cs_divergence.h"
#include "cs_jacobi.h"
#include "cs_project.h"
#include "cs_lights_fine.h"
#include "cs_lights_wide.h"
#include "cs_sky_lut.h"
#include "cs_sky_aux.h"

/* Mirrors cbuffer post_constants in shaders/post.hlsl. */
struct post_constants
{
    float src_texel[2];
    float karis;
    float radius;
    float bloom_strength;
    float exposure;
    float time;
    float shimmer;
    float out_size[2];
    float pad[2];
    float shimmer_rect[4];
};

/*
 * The upsample chain sums every bloom level into the first one, so the
 * strength is divided by the level count to keep the glow independent of
 * resolution.
 */
static const float BLOOM_STRENGTH = 0.32f;
static const float SHIMMER = 0.0016f;
static const DXGI_FORMAT BACK_BUFFER_FORMAT = DXGI_FORMAT_B8G8R8A8_UNORM;
static const UINT SIM_GROUPS_X = (SIM_NX + 15) / 16;
static const UINT SIM_GROUPS_Y = (SIM_NY + 15) / 16;

static bool create_target(ID3D11Device* device, render_target* t, UINT width, UINT height, DXGI_FORMAT format)
{
    D3D11_TEXTURE2D_DESC desc = {};
    bool ok;

    *t = render_target{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    ok = SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &t->texture));
    ok = ok && SUCCEEDED(device->CreateRenderTargetView(t->texture.Get(), nullptr, &t->rtv));
    ok = ok && SUCCEEDED(device->CreateShaderResourceView(t->texture.Get(), nullptr, &t->srv));
    if (ok)
    {
        t->width = width;
        t->height = height;
    }
    return ok;
}

static bool create_sim_texture(ID3D11Device* device, sim_texture* t, UINT width, UINT height, DXGI_FORMAT format)
{
    D3D11_TEXTURE2D_DESC desc = {};
    bool ok;

    *t = sim_texture{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;

    ok = SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &t->texture));
    ok = ok && SUCCEEDED(device->CreateShaderResourceView(t->texture.Get(), nullptr, &t->srv));
    ok = ok && SUCCEEDED(device->CreateUnorderedAccessView(t->texture.Get(), nullptr, &t->uav));
    return ok;
}

static bool create_structured(ID3D11Device* device, UINT stride, UINT count, ComPtr<ID3D11Buffer>* buffer,
                              ComPtr<ID3D11ShaderResourceView>* srv)
{
    D3D11_BUFFER_DESC desc = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    bool ok;

    desc.ByteWidth = stride * count;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = stride;
    ok = SUCCEEDED(device->CreateBuffer(&desc, nullptr, buffer->GetAddressOf()));

    sd.Format = DXGI_FORMAT_UNKNOWN;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sd.Buffer.FirstElement = 0;
    sd.Buffer.NumElements = count;
    ok = ok && SUCCEEDED(device->CreateShaderResourceView(buffer->Get(), &sd, srv->GetAddressOf()));
    return ok;
}

/*
 * The scene target, its depth buffer and the bloom chain, sized from the
 * output and its render scale, and the tone mapped target at the output's
 * size (10 bits a channel, so it can be dithered to 8 at the end without
 * banding; its 2 bits of alpha carry the near mask).
 */
static bool create_chain(renderer* r, render_output* o)
{
    UINT sw = (UINT)((float)o->width * o->render_scale + 0.5f);
    UINT sh = (UINT)((float)o->height * o->render_scale + 0.5f);
    D3D11_TEXTURE2D_DESC dd = {};
    UINT bw;
    UINT bh;
    bool ok;

    if (sw < 1)
    {
        sw = 1;
    }
    if (sh < 1)
    {
        sh = 1;
    }

    ok = create_target(r->device.Get(), &o->scene, sw, sh, DXGI_FORMAT_R16G16B16A16_FLOAT);

    dd.Width = sw;
    dd.Height = sh;
    dd.MipLevels = 1;
    dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D32_FLOAT;
    dd.SampleDesc.Count = 1;
    dd.Usage = D3D11_USAGE_DEFAULT;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ok = ok && SUCCEEDED(r->device->CreateTexture2D(&dd, nullptr, &o->depth));
    ok = ok && SUCCEEDED(r->device->CreateDepthStencilView(o->depth.Get(), nullptr, &o->dsv));

    o->bloom_levels = 0;
    bw = sw / 2;
    bh = sh / 2;
    while (ok && o->bloom_levels < BLOOM_MAX_LEVELS && bw >= 4 && bh >= 4)
    {
        ok = create_target(r->device.Get(), &o->bloom[o->bloom_levels], bw, bh, DXGI_FORMAT_R11G11B10_FLOAT);
        if (ok)
        {
            o->bloom_levels++;
        }
        bw /= 2;
        bh /= 2;
    }
    ok = ok && create_target(r->device.Get(), &o->ldr, o->width, o->height, DXGI_FORMAT_R10G10B10A2_UNORM);
    return ok;
}

static void release_chain(render_output* o)
{
    int i;

    o->scene = render_target{};
    o->dsv.Reset();
    o->depth.Reset();
    for (i = 0; i < BLOOM_MAX_LEVELS; i++)
    {
        o->bloom[i] = render_target{};
    }
    o->bloom_levels = 0;
    o->ldr = render_target{};
}

static bool create_back_buffer_view(renderer* r, render_output* o)
{
    ComPtr<ID3D11Texture2D> back;
    bool ok;

    o->final_target = render_target{};
    ok = SUCCEEDED(o->swap_chain->GetBuffer(0, IID_PPV_ARGS(&back)));
    ok = ok && SUCCEEDED(r->device->CreateRenderTargetView(back.Get(), nullptr, &o->final_target.rtv));
    if (ok)
    {
        o->final_target.texture = back;
        o->final_target.width = o->width;
        o->final_target.height = o->height;
    }
    return ok;
}

static bool create_shaders(renderer* r)
{
    ID3D11Device* d = r->device.Get();
    bool ok = true;

    ok = ok && SUCCEEDED(d->CreateVertexShader(g_vs_fullscreen, sizeof(g_vs_fullscreen), nullptr, &r->vs_fullscreen));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_scene, sizeof(g_ps_scene), nullptr, &r->ps_scene));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_downsample, sizeof(g_ps_downsample), nullptr, &r->ps_downsample));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_upsample, sizeof(g_ps_upsample), nullptr, &r->ps_upsample));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_composite, sizeof(g_ps_composite), nullptr, &r->ps_composite));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_fxaa, sizeof(g_ps_fxaa), nullptr, &r->ps_fxaa));
    ok = ok && SUCCEEDED(d->CreateVertexShader(g_vs_char, sizeof(g_vs_char), nullptr, &r->vs_char));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_char, sizeof(g_ps_char), nullptr, &r->ps_char));
    ok = ok && SUCCEEDED(d->CreateVertexShader(g_vs_particle, sizeof(g_vs_particle), nullptr, &r->vs_particle));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_particle, sizeof(g_ps_particle), nullptr, &r->ps_particle));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_advect, sizeof(g_cs_advect), nullptr, &r->cs_advect));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_advect_back, sizeof(g_cs_advect_back), nullptr, &r->cs_advect_back));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_forces, sizeof(g_cs_forces), nullptr, &r->cs_forces));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_curl, sizeof(g_cs_curl), nullptr, &r->cs_curl));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_vorticity, sizeof(g_cs_vorticity), nullptr, &r->cs_vorticity));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_divergence, sizeof(g_cs_divergence), nullptr, &r->cs_divergence));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_jacobi, sizeof(g_cs_jacobi), nullptr, &r->cs_jacobi));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_project, sizeof(g_cs_project), nullptr, &r->cs_project));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_lights_fine, sizeof(g_cs_lights_fine), nullptr, &r->cs_lights_fine));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_lights_wide, sizeof(g_cs_lights_wide), nullptr, &r->cs_lights_wide));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_sky_lut, sizeof(g_cs_sky_lut), nullptr, &r->cs_sky_lut));
    ok = ok && SUCCEEDED(d->CreateComputeShader(g_cs_sky_aux, sizeof(g_cs_sky_aux), nullptr, &r->cs_sky_aux));
    return ok;
}

static bool create_states(renderer* r)
{
    ID3D11Device* d = r->device.Get();
    D3D11_SAMPLER_DESC sd = {};
    D3D11_BLEND_DESC bd = {};
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    D3D11_RASTERIZER_DESC rd = {};
    D3D11_QUERY_DESC qd = {};
    bool ok = true;

    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ok = ok && SUCCEEDED(d->CreateSamplerState(&sd, &r->linear_clamp));

    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ok = ok && SUCCEEDED(d->CreateBlendState(&bd, &r->blend_add));

    // Premultiplied alpha. A source alpha of 0 makes it additive, which the sparks use.
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    ok = ok && SUCCEEDED(d->CreateBlendState(&bd, &r->blend_premul));

    dsd.DepthEnable = TRUE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    ok = ok && SUCCEEDED(d->CreateDepthStencilState(&dsd, &r->depth_always));
    dsd.DepthFunc = D3D11_COMPARISON_LESS;
    ok = ok && SUCCEEDED(d->CreateDepthStencilState(&dsd, &r->depth_less));
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    ok = ok && SUCCEEDED(d->CreateDepthStencilState(&dsd, &r->depth_test_only));

    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = FALSE;
    ok = ok && SUCCEEDED(d->CreateRasterizerState(&rd, &r->raster));

    qd.Query = D3D11_QUERY_EVENT;
    ok = ok && SUCCEEDED(d->CreateQuery(&qd, &r->frame_done));
    return ok;
}

static bool create_buffers(renderer* r)
{
    ID3D11Device* d = r->device.Get();
    D3D11_BUFFER_DESC cb = {};
    bool ok = true;
    int i;

    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    cb.ByteWidth = sizeof(frame_constants);
    ok = ok && SUCCEEDED(d->CreateBuffer(&cb, nullptr, &r->cb_frame));
    cb.ByteWidth = sizeof(sim_constants);
    ok = ok && SUCCEEDED(d->CreateBuffer(&cb, nullptr, &r->cb_sim));
    cb.ByteWidth = sizeof(char_constants);
    ok = ok && SUCCEEDED(d->CreateBuffer(&cb, nullptr, &r->cb_char));
    cb.ByteWidth = 16;
    ok = ok && SUCCEEDED(d->CreateBuffer(&cb, nullptr, &r->cb_particle));
    cb.ByteWidth = sizeof(post_constants);
    ok = ok && SUCCEEDED(d->CreateBuffer(&cb, nullptr, &r->cb_post));

    ok = ok && create_structured(d, sizeof(gpu_prim), MAX_PRIMS, &r->prims, &r->prims_srv);
    ok = ok && create_structured(d, sizeof(gpu_particle), MAX_PARTICLES, &r->particles, &r->particles_srv);

    for (i = 0; ok && i < 3; i++)
    {
        ok = create_sim_texture(d, &r->vel[i], SIM_NX, SIM_NY, DXGI_FORMAT_R32G32_FLOAT);
    }
    for (i = 0; ok && i < 4; i++)
    {
        ok = create_sim_texture(d, &r->scal[i], SIM_NX, SIM_NY, DXGI_FORMAT_R16G16B16A16_FLOAT);
    }
    for (i = 0; ok && i < 2; i++)
    {
        ok = create_sim_texture(d, &r->pressure[i], SIM_NX, SIM_NY, DXGI_FORMAT_R32_FLOAT);
    }
    ok = ok && create_sim_texture(d, &r->divergence, SIM_NX, SIM_NY, DXGI_FORMAT_R32_FLOAT);
    ok = ok && create_sim_texture(d, &r->curl, SIM_NX, SIM_NY, DXGI_FORMAT_R32_FLOAT);
    ok = ok && create_sim_texture(d, &r->fine_lights, FINE_LIGHTS_X, FINE_LIGHTS_Y, DXGI_FORMAT_R16G16B16A16_FLOAT);
    ok = ok && create_sim_texture(d, &r->wide_lights, WIDE_LIGHTS_X, WIDE_LIGHTS_Y, DXGI_FORMAT_R16G16B16A16_FLOAT);
    ok = ok && create_sim_texture(d, &r->sky_lut, SKY_LUT_W, SKY_LUT_H, DXGI_FORMAT_R16G16B16A16_FLOAT);
    ok = ok && create_sim_texture(d, &r->sky_aux, SKY_AUX_COUNT, 1, DXGI_FORMAT_R32G32B32A32_FLOAT);
    return ok;
}

bool renderer_init(renderer* r)
{
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    HRESULT hr;
    bool ok;

#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels),
                           D3D11_SDK_VERSION, &r->device, nullptr, &r->context);
    if (hr == E_INVALIDARG)
    {
        // Runtimes without 11.1 reject the whole list; retry with 11.0 alone.
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, &levels[1], 1,
                               D3D11_SDK_VERSION, &r->device, nullptr, &r->context);
    }
    ok = SUCCEEDED(hr);

    ok = ok && SUCCEEDED(r->device.As(&dxgi_device));
    ok = ok && SUCCEEDED(dxgi_device->GetAdapter(&adapter));
    ok = ok && SUCCEEDED(adapter->GetParent(IID_PPV_ARGS(&r->factory)));
    ok = ok && create_shaders(r);
    ok = ok && create_states(r);
    ok = ok && create_buffers(r);
    ok = ok && avatar_renderer_init(r);
    ok = ok && room_textures_init(r);
    ok = ok && props_init(r);
    if (ok)
    {
        renderer_fire_reset(r);
    }
    return ok;
}

bool output_init_window(renderer* r, render_output* o, HWND hwnd, UINT width, UINT height, float render_scale)
{
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    bool ok;

    o->hwnd = hwnd;
    o->width = (width > 0) ? width : 1;
    o->height = (height > 0) ? height : 1;
    o->render_scale = render_scale;
    o->present_interval = 1;

    desc.Width = o->width;
    desc.Height = o->height;
    desc.Format = BACK_BUFFER_FORMAT;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    ok = SUCCEEDED(r->factory->CreateSwapChainForHwnd(r->device.Get(), hwnd, &desc, nullptr, nullptr, &o->swap_chain));
    if (ok)
    {
        // We handle full screen ourselves with a borderless window.
        r->factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    }
    ok = ok && create_back_buffer_view(r, o);
    ok = ok && create_chain(r, o);
    return ok;
}

bool output_init_offscreen(renderer* r, render_output* o, UINT width, UINT height, float render_scale)
{
    bool ok;

    o->hwnd = nullptr;
    o->width = width;
    o->height = height;
    o->render_scale = render_scale;
    o->present_interval = 0;
    ok = create_target(r->device.Get(), &o->final_target, width, height, BACK_BUFFER_FORMAT);
    ok = ok && create_chain(r, o);
    return ok;
}

bool output_resize(renderer* r, render_output* o, UINT width, UINT height)
{
    bool ok = true;

    if (width > 0 && height > 0 && o->swap_chain && (width != o->width || height != o->height))
    {
        // Nothing may still reference the back buffer when it is resized.
        r->context->OMSetRenderTargets(0, nullptr, nullptr);
        r->context->ClearState();
        o->final_target = render_target{};
        release_chain(o);
        r->context->Flush();

        o->width = width;
        o->height = height;
        ok = SUCCEEDED(o->swap_chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0));
        ok = ok && create_back_buffer_view(r, o);
        ok = ok && create_chain(r, o);
    }
    return ok;
}

void output_release(render_output* o)
{
    release_chain(o);
    o->final_target = render_target{};
    o->swap_chain.Reset();
    o->hwnd = nullptr;
}

static void write_buffer(ID3D11DeviceContext* ctx, ID3D11Buffer* buffer, const void* data, size_t size)
{
    D3D11_MAPPED_SUBRESOURCE mapped;

    if (SUCCEEDED(ctx->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        memcpy(mapped.pData, data, size);
        ctx->Unmap(buffer, 0);
    }
}

// ------------------------------------------------------------ fire simulation

void renderer_fire_reset(renderer* r)
{
    const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    int i;

    for (i = 0; i < 3; i++)
    {
        r->context->ClearUnorderedAccessViewFloat(r->vel[i].uav.Get(), zero);
    }
    for (i = 0; i < 4; i++)
    {
        r->context->ClearUnorderedAccessViewFloat(r->scal[i].uav.Get(), zero);
    }
    for (i = 0; i < 2; i++)
    {
        r->context->ClearUnorderedAccessViewFloat(r->pressure[i].uav.Get(), zero);
    }
    r->context->ClearUnorderedAccessViewFloat(r->fine_lights.uav.Get(), zero);
    r->context->ClearUnorderedAccessViewFloat(r->wide_lights.uav.Get(), zero);
    r->scal_current = 0;
}

/* Bind up to 7 SRVs (t0..t6) and 4 UAVs (u0..u3) and dispatch over the grid. */
static void sim_pass(renderer* r, ID3D11ComputeShader* cs, ID3D11ShaderResourceView* const* srvs, int srv_count,
                     ID3D11UnorderedAccessView* const* uavs, int uav_count, UINT gx, UINT gy)
{
    ID3D11DeviceContext* ctx = r->context.Get();
    ID3D11ShaderResourceView* s[7] = {};
    ID3D11UnorderedAccessView* u[4] = {};
    int i;

    for (i = 0; i < srv_count && i < 7; i++)
    {
        s[i] = srvs[i];
    }
    for (i = 0; i < uav_count && i < 4; i++)
    {
        u[i] = uavs[i];
    }
    // Every pass unbinds its views when it is done, so binding the outputs
    // first never finds them still bound as inputs.
    ctx->CSSetUnorderedAccessViews(0, 4, u, nullptr);
    ctx->CSSetShaderResources(0, 7, s);
    ctx->CSSetShader(cs, nullptr, 0);
    ctx->Dispatch(gx, gy, 1);
    ID3D11ShaderResourceView* null_srv[7] = {};
    ID3D11UnorderedAccessView* null_uav[4] = {};
    ctx->CSSetShaderResources(0, 7, null_srv);
    ctx->CSSetUnorderedAccessViews(0, 4, null_uav, nullptr);
}

/*
 * One step. Velocity goes vel[0] -> vel[1] (advect) -> vel[2] (forces)
 * -> vel[1] (vorticity) -> vel[0] (projection), so vel[0] always holds the
 * current field. The scalars use four textures: n, hat, back and the
 * result, which becomes the new n.
 */
void renderer_fire_step(renderer* r, const sim_constants* sc)
{
    ID3D11DeviceContext* ctx = r->context.Get();
    int n = r->scal_current;
    int hat = (n + 1) & 3;
    int back = (n + 2) & 3;
    int out = (n + 3) & 3;
    int i;

    write_buffer(ctx, r->cb_sim.Get(), sc, sizeof(*sc));
    ctx->CSSetConstantBuffers(1, 1, r->cb_sim.GetAddressOf());
    ctx->CSSetSamplers(0, 1, r->linear_clamp.GetAddressOf());

    {
        ID3D11ShaderResourceView* s[7] = { r->vel[0].srv.Get(), r->scal[n].srv.Get(), nullptr, nullptr, nullptr, nullptr, r->vel[0].srv.Get() };
        ID3D11UnorderedAccessView* u[2] = { r->vel[1].uav.Get(), r->scal[hat].uav.Get() };
        sim_pass(r, r->cs_advect.Get(), s, 7, u, 2, SIM_GROUPS_X, SIM_GROUPS_Y);
    }
    {
        ID3D11ShaderResourceView* s[7] = { nullptr, r->scal[hat].srv.Get(), nullptr, nullptr, nullptr, nullptr, r->vel[0].srv.Get() };
        ID3D11UnorderedAccessView* u[2] = { nullptr, r->scal[back].uav.Get() };
        sim_pass(r, r->cs_advect_back.Get(), s, 7, u, 2, SIM_GROUPS_X, SIM_GROUPS_Y);
    }
    {
        ID3D11ShaderResourceView* s[7] = { r->vel[1].srv.Get(), r->scal[hat].srv.Get(), nullptr, nullptr,
                                           r->scal[back].srv.Get(), r->scal[n].srv.Get(), r->vel[0].srv.Get() };
        ID3D11UnorderedAccessView* u[2] = { r->vel[2].uav.Get(), r->scal[out].uav.Get() };
        sim_pass(r, r->cs_forces.Get(), s, 7, u, 2, SIM_GROUPS_X, SIM_GROUPS_Y);
    }
    {
        ID3D11ShaderResourceView* s[1] = { r->vel[2].srv.Get() };
        ID3D11UnorderedAccessView* u[3] = { nullptr, nullptr, r->curl.uav.Get() };
        sim_pass(r, r->cs_curl.Get(), s, 1, u, 3, SIM_GROUPS_X, SIM_GROUPS_Y);
    }
    {
        ID3D11ShaderResourceView* s[4] = { r->vel[2].srv.Get(), nullptr, nullptr, r->curl.srv.Get() };
        ID3D11UnorderedAccessView* u[1] = { r->vel[1].uav.Get() };
        sim_pass(r, r->cs_vorticity.Get(), s, 4, u, 1, SIM_GROUPS_X, SIM_GROUPS_Y);
    }
    {
        ID3D11ShaderResourceView* s[1] = { r->vel[1].srv.Get() };
        ID3D11UnorderedAccessView* u[3] = { nullptr, nullptr, r->divergence.uav.Get() };
        sim_pass(r, r->cs_divergence.Get(), s, 1, u, 3, SIM_GROUPS_X, SIM_GROUPS_Y);
    }
    for (i = 0; i < JACOBI_ITERATIONS; i++)
    {
        int src = i & 1;
        ID3D11ShaderResourceView* s[4] = { nullptr, nullptr, r->pressure[src].srv.Get(), r->divergence.srv.Get() };
        ID3D11UnorderedAccessView* u[3] = { nullptr, nullptr, r->pressure[src ^ 1].uav.Get() };
        sim_pass(r, r->cs_jacobi.Get(), s, 4, u, 3, SIM_GROUPS_X, SIM_GROUPS_Y);
    }
    {
        // JACOBI_ITERATIONS is even, so the latest pressure is back in pressure[0].
        ID3D11ShaderResourceView* s[3] = { r->vel[1].srv.Get(), nullptr, r->pressure[0].srv.Get() };
        ID3D11UnorderedAccessView* u[1] = { r->vel[0].uav.Get() };
        sim_pass(r, r->cs_project.Get(), s, 3, u, 1, SIM_GROUPS_X, SIM_GROUPS_Y);
    }
    r->scal_current = out;
}

void renderer_fire_lights(renderer* r)
{
    ID3D11ShaderResourceView* s[2] = { nullptr, r->scal[r->scal_current].srv.Get() };
    ID3D11UnorderedAccessView* fine[4] = { nullptr, nullptr, nullptr, r->fine_lights.uav.Get() };
    ID3D11UnorderedAccessView* wide[4] = { nullptr, nullptr, nullptr, r->wide_lights.uav.Get() };

    sim_pass(r, r->cs_lights_fine.Get(), s, 2, fine, 4, FINE_LIGHTS_X, FINE_LIGHTS_Y);
    sim_pass(r, r->cs_lights_wide.Get(), s, 2, wide, 4, WIDE_LIGHTS_X, WIDE_LIGHTS_Y);
}

/* Copy a texture to the CPU and append its rows (tightly packed) to f. */
static bool dump_texture(renderer* r, ID3D11Texture2D* tex, UINT bytes_per_pixel, FILE* f)
{
    D3D11_TEXTURE2D_DESC desc;
    ComPtr<ID3D11Texture2D> staging;
    D3D11_MAPPED_SUBRESOURCE mapped;
    bool ok = false;
    UINT y;

    tex->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    if (SUCCEEDED(r->device->CreateTexture2D(&desc, nullptr, &staging)))
    {
        r->context->CopyResource(staging.Get(), tex);
        if (SUCCEEDED(r->context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        {
            for (y = 0; y < desc.Height; y++)
            {
                fwrite((const unsigned char*)mapped.pData + (size_t)y * mapped.RowPitch, bytes_per_pixel, desc.Width, f);
            }
            r->context->Unmap(staging.Get(), 0);
            ok = true;
        }
    }
    return ok;
}

bool renderer_fire_dump(renderer* r, const wchar_t* path)
{
    FILE* f = nullptr;
    bool ok = false;

    if (_wfopen_s(&f, path, L"wb") == 0 && f != nullptr)
    {
        ok = dump_texture(r, r->scal[r->scal_current].texture.Get(), 8, f) && dump_texture(r, r->vel[0].texture.Get(), 8, f) &&
             dump_texture(r, r->fine_lights.texture.Get(), 8, f) && dump_texture(r, r->wide_lights.texture.Get(), 8, f);
        fclose(f);
    }
    return ok;
}

// ------------------------------------------------------------------- frame

static void bind_target(ID3D11DeviceContext* ctx, const render_target* t, ID3D11DepthStencilView* dsv)
{
    D3D11_VIEWPORT vp = {};

    vp.Width = (float)t->width;
    vp.Height = (float)t->height;
    vp.MaxDepth = 1.0f;
    ctx->OMSetRenderTargets(1, t->rtv.GetAddressOf(), dsv);
    ctx->RSSetViewports(1, &vp);
}

static void timing_mark(renderer* r, int stage);

void renderer_draw(renderer* r, render_output* o, const frame_constants* fc, const char_draw* cd,
                   const gpu_particle* particles, int particle_count, const post_params* pp)
{
    ID3D11DeviceContext* ctx = r->context.Get();
    ID3D11ShaderResourceView* null_srv[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
    ID3D11ShaderResourceView* scene_srv[5];
    ID3D11ShaderResourceView* comp_srv[2];
    post_constants pc = {};
    const render_target* src;
    float draw_info[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    static frame_constants frame;
    int count;
    int i;

    // GPU timing: what came before this was the fire simulation and its lights.
    timing_mark(r, 1);
    // The world's constants, and the props' shadows the scene needs.
    frame = *fc;
    if (!r->props_hidden)
    {
        props_occluders(r, &frame);
    }
    write_buffer(ctx, r->cb_frame.Get(), &frame, sizeof(frame));

    // 0. The sky table for this frame's sun and moon, then its light. Every
    // pixel pass reads them, so they stay bound until the next frame's.
    {
        ID3D11ShaderResourceView* none[2] = { nullptr, nullptr };
        ID3D11ShaderResourceView* sky[2] = { r->sky_lut.srv.Get(), r->sky_aux.srv.Get() };
        ID3D11UnorderedAccessView* lut_out[1] = { r->sky_lut.uav.Get() };
        ID3D11UnorderedAccessView* aux_out[2] = { nullptr, r->sky_aux.uav.Get() };
        ID3D11ShaderResourceView* lut_in[1] = { r->sky_lut.srv.Get() };
        ctx->PSSetShaderResources(SKY_SLOT, 2, none);
        ctx->CSSetConstantBuffers(0, 1, r->cb_frame.GetAddressOf());
        ctx->CSSetSamplers(0, 1, r->linear_clamp.GetAddressOf());
        sim_pass(r, r->cs_sky_lut.Get(), nullptr, 0, lut_out, 1, (SKY_LUT_W + 7) / 8, (SKY_LUT_H + 7) / 8);
        sim_pass(r, r->cs_sky_aux.Get(), lut_in, 1, aux_out, 2, 1, 1);
        ctx->PSSetShaderResources(SKY_SLOT, 2, sky);
    }

    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetInputLayout(nullptr);
    ctx->RSSetState(r->raster.Get());
    ctx->PSSetSamplers(0, 1, r->linear_clamp.GetAddressOf());
    ctx->VSSetSamplers(0, 1, r->linear_clamp.GetAddressOf());
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);

    // 1. The room, the fire and the logs, in HDR, with depth.
    ctx->PSSetShaderResources(0, 5, null_srv);
    bind_target(ctx, &o->scene, o->dsv.Get());
    ctx->OMSetDepthStencilState(r->depth_always.Get(), 0);
    ctx->VSSetShader(r->vs_fullscreen.Get(), nullptr, 0);
    ctx->PSSetShader(r->ps_scene.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, r->cb_frame.GetAddressOf());
    ctx->VSSetConstantBuffers(0, 1, r->cb_frame.GetAddressOf());
    scene_srv[0] = r->scal[r->scal_current].srv.Get();
    scene_srv[1] = r->fine_lights.srv.Get();
    scene_srv[2] = r->wide_lights.srv.Get();
    scene_srv[3] = r->prims_srv.Get();
    scene_srv[4] = r->particles_srv.Get();
    ctx->PSSetShaderResources(0, 3, scene_srv);
    {
        ID3D11ShaderResourceView* room[ROOM_MATERIALS * 2];
        for (i = 0; i < ROOM_MATERIALS * 2; i++)
        {
            room[i] = r->room_srv[i].Get();
        }
        // The room's photo materials stay bound: no later pass writes to them.
        ctx->PSSetShaderResources(ROOM_FIRST_SLOT, ROOM_MATERIALS * 2, room);
        ctx->PSSetSamplers(1, 1, r->aniso_wrap.GetAddressOf());
    }
    ctx->Draw(3, 0);
    timing_mark(r, 2);

    // 2. The props.
    if (!r->props_hidden)
    {
        props_draw(r, scene_srv);
    }
    timing_mark(r, 3);
    ctx->VSSetConstantBuffers(0, 1, r->cb_frame.GetAddressOf());
    ctx->PSSetShaderResources(5, 2, null_srv);

    // 3. The visitor: the 3D person, then what is drawn with distance
    // primitives (the carried logs, a hat, or the stand-in figure). Then the
    // dogs, if any, each a figure of its own in the same primitives.
    if (cd != nullptr && cd->preload_model != nullptr)
    {
        avatar_renderer_preload(r, cd->preload_model, cd->preload_variant);
    }
    if (cd != nullptr && cd->avatar.visible)
    {
        avatar_renderer_draw(r, &cd->avatar, scene_srv);
        ctx->PSSetShaderResources(0, 5, null_srv);
        ctx->PSSetShaderResources(5, 2, null_srv);
    }
    if (cd != nullptr && (cd->visible || cd->dog_count > 0) && cd->prim_count > 0)
    {
        D3D11_MAPPED_SUBRESOURCE mapped;
        ID3D11Buffer* cbs[2] = { r->cb_frame.Get(), r->cb_char.Get() };
        count = (cd->prim_count < MAX_PRIMS) ? cd->prim_count : MAX_PRIMS;
        if (SUCCEEDED(ctx->Map(r->prims.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            memcpy(mapped.pData, cd->prims, sizeof(gpu_prim) * (size_t)count);
            ctx->Unmap(r->prims.Get(), 0);
        }
        ctx->OMSetBlendState(r->blend_premul.Get(), nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(r->depth_less.Get(), 0);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->VSSetShader(r->vs_char.Get(), nullptr, 0);
        ctx->PSSetShader(r->ps_char.Get(), nullptr, 0);
        ctx->VSSetConstantBuffers(0, 2, cbs);
        ctx->PSSetConstantBuffers(0, 2, cbs);
        ctx->PSSetShaderResources(0, 4, scene_srv);
        if (cd->visible)
        {
            write_buffer(ctx, r->cb_char.Get(), &cd->cc, sizeof(cd->cc));
            ctx->Draw(4, 0);
        }
        for (i = 0; i < cd->dog_count && i < DRAW_MAX_DOGS; i++)
        {
            write_buffer(ctx, r->cb_char.Get(), &cd->dog_cc[i], sizeof(cd->dog_cc[i]));
            ctx->Draw(4, 0);
        }
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }

    // 4. Sparks and puffs.
    if (particles != nullptr && particle_count > 0)
    {
        D3D11_MAPPED_SUBRESOURCE mapped;
        count = (particle_count < MAX_PARTICLES) ? particle_count : MAX_PARTICLES;
        if (SUCCEEDED(ctx->Map(r->particles.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            memcpy(mapped.pData, particles, sizeof(gpu_particle) * (size_t)count);
            ctx->Unmap(r->particles.Get(), 0);
        }
        write_buffer(ctx, r->cb_particle.Get(), draw_info, sizeof(draw_info));
        ctx->OMSetBlendState(r->blend_premul.Get(), nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(r->depth_test_only.Get(), 0);
        ctx->VSSetShader(r->vs_particle.Get(), nullptr, 0);
        ctx->PSSetShader(r->ps_particle.Get(), nullptr, 0);
        ID3D11Buffer* cbs[2] = { r->cb_frame.Get(), r->cb_particle.Get() };
        ctx->VSSetConstantBuffers(0, 2, cbs);
        ctx->PSSetConstantBuffers(0, 2, cbs);
        ctx->VSSetShaderResources(0, 5, scene_srv);
        ctx->Draw((UINT)count * 6u, 0);
        ctx->VSSetShaderResources(0, 5, null_srv);
    }
    ctx->OMSetDepthStencilState(nullptr, 0);
    ctx->VSSetShader(r->vs_fullscreen.Get(), nullptr, 0);

    timing_mark(r, 4);

    // 5. Bloom: downsample into the chain.
    pc.radius = 1.0f;
    pc.bloom_strength = (o->bloom_levels > 0) ? BLOOM_STRENGTH / (float)o->bloom_levels : 0.0f;
    pc.exposure = pp->exposure * pp->fade;
    pc.time = pp->time;
    pc.shimmer = SHIMMER;
    pc.out_size[0] = (float)o->width;
    pc.out_size[1] = (float)o->height;
    for (i = 0; i < 4; i++)
    {
        pc.shimmer_rect[i] = pp->shimmer_rect[i];
    }

    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->PSSetShader(r->ps_downsample.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, r->cb_post.GetAddressOf());
    for (i = 0; i < o->bloom_levels; i++)
    {
        src = (i == 0) ? &o->scene : &o->bloom[i - 1];
        pc.src_texel[0] = 1.0f / (float)src->width;
        pc.src_texel[1] = 1.0f / (float)src->height;
        pc.karis = (i == 0) ? 1.0f : 0.0f;
        write_buffer(ctx, r->cb_post.Get(), &pc, sizeof(pc));
        ctx->PSSetShaderResources(0, 5, null_srv);
        bind_target(ctx, &o->bloom[i], nullptr);
        ctx->PSSetShaderResources(0, 1, src->srv.GetAddressOf());
        ctx->Draw(3, 0);
    }

    // 6. Bloom: upsample back up, adding each level onto the next larger one.
    ctx->OMSetBlendState(r->blend_add.Get(), nullptr, 0xffffffff);
    ctx->PSSetShader(r->ps_upsample.Get(), nullptr, 0);
    pc.karis = 0.0f;
    for (i = o->bloom_levels - 1; i >= 1; i--)
    {
        src = &o->bloom[i];
        pc.src_texel[0] = 1.0f / (float)src->width;
        pc.src_texel[1] = 1.0f / (float)src->height;
        write_buffer(ctx, r->cb_post.Get(), &pc, sizeof(pc));
        ctx->PSSetShaderResources(0, 5, null_srv);
        bind_target(ctx, &o->bloom[i - 1], nullptr);
        ctx->PSSetShaderResources(0, 1, src->srv.GetAddressOf());
        ctx->Draw(3, 0);
    }

    // 7. Composite and tone map.
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx->PSSetShader(r->ps_composite.Get(), nullptr, 0);
    pc.src_texel[0] = 1.0f / (float)o->scene.width;
    pc.src_texel[1] = 1.0f / (float)o->scene.height;
    write_buffer(ctx, r->cb_post.Get(), &pc, sizeof(pc));
    ctx->PSSetShaderResources(0, 5, null_srv);
    bind_target(ctx, &o->ldr, nullptr);
    comp_srv[0] = o->scene.srv.Get();
    comp_srv[1] = (o->bloom_levels > 0) ? o->bloom[0].srv.Get() : nullptr;
    ctx->PSSetShaderResources(0, 2, comp_srv);
    ctx->Draw(3, 0);

    // 8. Anti-alias the near things' edges and dither into the output.
    ctx->PSSetShader(r->ps_fxaa.Get(), nullptr, 0);
    pc.src_texel[0] = 1.0f / (float)o->ldr.width;
    pc.src_texel[1] = 1.0f / (float)o->ldr.height;
    write_buffer(ctx, r->cb_post.Get(), &pc, sizeof(pc));
    ctx->PSSetShaderResources(0, 5, null_srv);
    bind_target(ctx, &o->final_target, nullptr);
    ctx->PSSetShaderResources(0, 1, o->ldr.srv.GetAddressOf());
    ctx->Draw(3, 0);
    timing_mark(r, 5);

    ctx->PSSetShaderResources(0, 5, null_srv);
}

bool output_present(render_output* o, UINT sync_interval)
{
    HRESULT hr = S_OK;

    if (o->swap_chain)
    {
        hr = o->swap_chain->Present(sync_interval, 0);
    }
    // An occluded window does not wait for vblank, so report it as "nothing shown".
    return SUCCEEDED(hr) && hr != DXGI_STATUS_OCCLUDED;
}

// ------------------------------------------------------------- GPU timing

bool renderer_timing_start(renderer* r)
{
    gpu_timing* t = &r->timing;
    D3D11_QUERY_DESC qd = {};
    bool ok = true;
    int i;
    int k;

    *t = gpu_timing();
    for (i = 0; ok && i < GPU_TIMING_LAG; i++)
    {
        qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
        ok = SUCCEEDED(r->device->CreateQuery(&qd, &t->disjoint[i]));
        qd.Query = D3D11_QUERY_TIMESTAMP;
        for (k = 0; ok && k <= GPU_STAGES; k++)
        {
            ok = SUCCEEDED(r->device->CreateQuery(&qd, &t->stamps[i][k]));
        }
    }
    t->enabled = ok;
    return ok;
}

/* Wait for a query's answer; false if the device will not give one. */
static bool query_wait(ID3D11DeviceContext* ctx, ID3D11Query* q, void* data, UINT size)
{
    HRESULT hr = ctx->GetData(q, data, size, 0);
    while (hr == S_FALSE)
    {
        YieldProcessor();
        hr = ctx->GetData(q, data, size, 0);
    }
    return hr == S_OK;
}

/* Add the frame in slot s to the sums. */
static void timing_collect(renderer* r, int s)
{
    gpu_timing* t = &r->timing;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
    UINT64 stamp[GPU_STAGES + 1] = {};
    bool ok;
    int k;

    ok = query_wait(r->context.Get(), t->disjoint[s].Get(), &dj, sizeof(dj)) && !dj.Disjoint && dj.Frequency > 0;
    for (k = 0; ok && k <= GPU_STAGES; k++)
    {
        ok = query_wait(r->context.Get(), t->stamps[s][k].Get(), &stamp[k], sizeof(stamp[k]));
    }
    if (ok)
    {
        for (k = 0; k < GPU_STAGES; k++)
        {
            t->sum_ms[k] += (double)(stamp[k + 1] - stamp[k]) * 1000.0 / (double)dj.Frequency;
        }
        t->samples++;
    }
}

/* Stamp the end of stage `stage` - 1 (stage 0 is the frame's start). */
static void timing_mark(renderer* r, int stage)
{
    gpu_timing* t = &r->timing;
    if (t->enabled)
    {
        r->context->End(t->stamps[t->frame % GPU_TIMING_LAG][stage].Get());
    }
}

void renderer_timing_frame_begin(renderer* r)
{
    gpu_timing* t = &r->timing;
    if (t->enabled)
    {
        int s = t->frame % GPU_TIMING_LAG;
        if (t->frame >= GPU_TIMING_LAG)
        {
            timing_collect(r, s);
        }
        r->context->Begin(t->disjoint[s].Get());
        timing_mark(r, 0);
    }
}

void renderer_timing_frame_end(renderer* r)
{
    gpu_timing* t = &r->timing;
    if (t->enabled)
    {
        r->context->End(t->disjoint[t->frame % GPU_TIMING_LAG].Get());
        t->frame++;
    }
}

void renderer_timing_finish(renderer* r)
{
    gpu_timing* t = &r->timing;
    int f;

    if (t->enabled)
    {
        for (f = (t->frame > GPU_TIMING_LAG) ? t->frame - GPU_TIMING_LAG : 0; f < t->frame; f++)
        {
            timing_collect(r, f % GPU_TIMING_LAG);
        }
        t->enabled = false;
    }
}

void renderer_wait_idle(renderer* r)
{
    BOOL done = FALSE;

    r->context->End(r->frame_done.Get());
    r->context->Flush();
    while (r->context->GetData(r->frame_done.Get(), &done, sizeof(done), 0) != S_OK || !done)
    {
        YieldProcessor();
    }
}

bool write_png(const wchar_t* path, UINT width, UINT height, const unsigned char* pixels, UINT pitch)
{
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    bool com_ready;
    bool ok;

    com_ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    ok = ok && SUCCEEDED(factory->CreateStream(&stream));
    ok = ok && SUCCEEDED(stream->InitializeFromFilename(path, GENERIC_WRITE));
    ok = ok && SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    ok = ok && SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ok = ok && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr));
    ok = ok && SUCCEEDED(frame->Initialize(nullptr));
    ok = ok && SUCCEEDED(frame->SetSize(width, height));
    ok = ok && SUCCEEDED(frame->SetPixelFormat(&format));
    ok = ok && IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA);
    ok = ok && SUCCEEDED(frame->WritePixels(height, pitch, pitch * height, (BYTE*)pixels));
    ok = ok && SUCCEEDED(frame->Commit());
    ok = ok && SUCCEEDED(encoder->Commit());

    frame.Reset();
    encoder.Reset();
    stream.Reset();
    factory.Reset();
    if (com_ready)
    {
        CoUninitialize();
    }
    return ok;
}

bool output_read_pixels(renderer* r, render_output* o, unsigned char* pixels)
{
    D3D11_TEXTURE2D_DESC desc;
    ComPtr<ID3D11Texture2D> staging;
    D3D11_MAPPED_SUBRESOURCE mapped;
    UINT y;
    bool ok;

    o->final_target.texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ok = SUCCEEDED(r->device->CreateTexture2D(&desc, nullptr, &staging));
    if (ok)
    {
        r->context->CopyResource(staging.Get(), o->final_target.texture.Get());
        ok = SUCCEEDED(r->context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
        if (ok)
        {
            for (y = 0; y < desc.Height; y++)
            {
                memcpy(pixels + (size_t)y * desc.Width * 4, (const unsigned char*)mapped.pData + (size_t)y * mapped.RowPitch,
                       (size_t)desc.Width * 4);
            }
            r->context->Unmap(staging.Get(), 0);
        }
    }
    return ok;
}
