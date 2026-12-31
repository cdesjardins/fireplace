/*
 * Drawing the 3D people.
 *
 * A model's GPU copy (vertex and index buffers, textures with their mip
 * chains) is made on a worker thread the first time it is asked for, and
 * kept for a couple of visits. Visitors walk in from off screen, so the
 * load is done before they show. The blend shapes are applied on the CPU whenever the face
 * changes and uploaded as a position/normal stream; skinning happens in
 * the vertex shader. The pixel shader lights the surface like the rest of
 * scene. Its depth is the rasterizer's, which matches what the ray-traced
 * scene writes, so the fire, the stones and the sparks sort against the
 * person correctly.
 */
#include "renderer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wincodec.h>

#include "pak.h"
#include "resource.h"
#include "vs_avatar.h"
#include "ps_avatar.h"

/* Mirrors cbuffer avatar_draw in shaders/avatar.hlsl. */
struct avatar_draw_constants
{
    float info[4];   // x = pass (0 opaque, 1 alpha-cut core, 2 soft alpha edge), y = submesh flags
};

/* Per-vertex data that never changes (second vertex stream, 32 bytes). */
struct static_vertex
{
    float tan[4];
    float uv[2];
    uint8_t bone[4];
    uint8_t weight[4];
};

static float g_shaped[65536 * 6];

// ---------------------------------------------------------------- textures

/* A texture blob of the pak ("<model>/<set>.color"), trying the variant first. */
static bool load_texture(ID3D11Device* d, IWICImagingFactory* f, const char* model, const char* variant, const char* set,
                         const char* kind, bool srgb, ComPtr<ID3D11ShaderResourceView>* srv)
{
    char name[96];
    const void* data = nullptr;
    size_t size = 0;
    bool found = false;
    bool ok = false;

    if (variant != nullptr && variant[0] != 0)
    {
        snprintf(name, sizeof(name), "%s/%s.%s", variant, set, kind);
        found = pak_find(IDR_PEOPLE, name, &data, &size);
    }
    if (!found)
    {
        snprintf(name, sizeof(name), "%s/%s.%s", model, set, kind);
        found = pak_find(IDR_PEOPLE, name, &data, &size);
    }
    if (found)
    {
        UINT w = 0;
        UINT h = 0;
        unsigned char* pixels = nullptr;
        ok = image_decode(f, data, size, &w, &h, &pixels);
        ok = ok && texture_create(d, pixels, w, h, srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM, srv);
        free(pixels);
    }
    return ok;
}

// ------------------------------------------------------------------ models

/* Make a model's buffers and textures. Runs on the loader thread: it only creates resources. */
static bool upload_model(ID3D11Device* d, ID3D11ShaderResourceView* flat_normal, avatar_gpu* g,
                         const avatar_model* m, const char* variant)
{
    ComPtr<IWICImagingFactory> factory;
    D3D11_BUFFER_DESC bd = {};
    D3D11_SUBRESOURCE_DATA init = {};
    static_vertex* sv;
    bool com_ready;
    bool ok;
    int i;

    g->vb_static.Reset();
    g->vb_shaped.Reset();
    g->ib.Reset();
    for (i = 0; i < AVATAR_MAX_SUBMESHES; i++)
    {
        g->color[i].Reset();
        g->normal[i].Reset();
    }
    g->model = nullptr;
    g->shapes_valid = false;

    sv = (static_vertex*)malloc(sizeof(static_vertex) * (size_t)m->vertex_count);
    ok = sv != nullptr;
    if (ok)
    {
        for (i = 0; i < m->vertex_count; i++)
        {
            const avatar_vertex* v = &m->verts[i];
            memcpy(sv[i].tan, v->tan, sizeof(sv[i].tan));
            memcpy(sv[i].uv, v->uv, sizeof(sv[i].uv));
            memcpy(sv[i].bone, v->bone, sizeof(sv[i].bone));
            memcpy(sv[i].weight, v->weight, sizeof(sv[i].weight));
        }
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.ByteWidth = (UINT)(sizeof(static_vertex) * (size_t)m->vertex_count);
        init.pSysMem = sv;
        ok = SUCCEEDED(d->CreateBuffer(&bd, &init, &g->vb_static));
        free(sv);
    }
    if (ok)
    {
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        bd.ByteWidth = (UINT)(sizeof(float) * 6 * (size_t)m->vertex_count);
        ok = SUCCEEDED(d->CreateBuffer(&bd, nullptr, &g->vb_shaped));
    }
    if (ok)
    {
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.CPUAccessFlags = 0;
        bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        bd.ByteWidth = (UINT)(sizeof(uint16_t) * (size_t)m->index_count);
        init.pSysMem = m->indices;
        ok = SUCCEEDED(d->CreateBuffer(&bd, &init, &g->ib));
    }

    com_ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    ok = ok && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    for (i = 0; ok && i < m->submesh_count; i++)
    {
        const char* set = m->submeshes[i].set;
        ok = load_texture(d, factory.Get(), m->name, variant, set, "color", true, &g->color[i]);
        if (ok && !load_texture(d, factory.Get(), m->name, variant, set, "nrm", false, &g->normal[i]))
        {
            // No normal map for this part: flat, with a little shine.
            g->normal[i] = flat_normal;
        }
    }
    factory.Reset();
    if (com_ready)
    {
        CoUninitialize();
    }

    if (ok)
    {
        g->model = m;
        strncpy_s(g->variant, sizeof(g->variant), (variant != nullptr) ? variant : "", _TRUNCATE);
    }
    return ok;
}

static void clear_gpu(avatar_gpu* g)
{
    int i;

    g->model = nullptr;
    g->variant[0] = 0;
    g->vb_static.Reset();
    g->vb_shaped.Reset();
    g->ib.Reset();
    for (i = 0; i < AVATAR_MAX_SUBMESHES; i++)
    {
        g->color[i].Reset();
        g->normal[i].Reset();
    }
    g->shapes_valid = false;
}

static DWORD WINAPI loader_main(void* arg)
{
    avatar_loader* ld = (avatar_loader*)arg;
    LARGE_INTEGER t0;
    LARGE_INTEGER t1;
    LARGE_INTEGER freq;
    char msg[160];

    QueryPerformanceCounter(&t0);
    ld->ok = upload_model(ld->device.Get(), ld->flat_normal.Get(), &ld->result, ld->model, ld->variant);
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&freq);
    snprintf(msg, sizeof(msg), "Fireplace: %s %s%s%s in %.1f ms\n", ld->ok ? "loaded" : "could not load",
             ld->model->name, ld->variant[0] ? "/" : "", ld->variant,
             1000.0 * (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart);
    OutputDebugStringA(msg);
    InterlockedExchange(&ld->done, 1);
    return 0;
}

static void loader_start(renderer* r, const avatar_model* m, const char* var)
{
    avatar_loader* ld = &r->avatar_load;

    ld->model = m;
    strncpy_s(ld->variant, sizeof(ld->variant), var, _TRUNCATE);
    ld->device = r->device;
    ld->flat_normal = r->flat_normal;
    ld->ok = false;
    ld->done = 0;
    clear_gpu(&ld->result);
    ld->thread = CreateThread(nullptr, 0, loader_main, ld, 0, nullptr);
    if (ld->thread == nullptr)
    {
        // No thread: load here instead, with the stall.
        loader_main(ld);
    }
}

/*
 * Collect the worker's model (waiting for it if it is not done yet) and put
 * it in place of the least recently used one. Returns its slot, or nullptr
 * if it would not load.
 */
static avatar_gpu* loader_finish(renderer* r)
{
    avatar_loader* ld = &r->avatar_load;
    avatar_gpu* slot = nullptr;
    int i;

    if (ld->thread != nullptr)
    {
        WaitForSingleObject(ld->thread, INFINITE);
        CloseHandle(ld->thread);
        ld->thread = nullptr;
    }
    if (ld->ok)
    {
        slot = &r->avatars[0];
        for (i = 1; i < MAX_AVATAR_GPU; i++)
        {
            if (r->avatars[i].last_used < slot->last_used)
            {
                slot = &r->avatars[i];
            }
        }
        clear_gpu(slot);
        *slot = ld->result;
        slot->last_used = r->avatar_clock;
    }
    else if (ld->model != nullptr)
    {
        r->avatar_failed = ld->model;
        strncpy_s(r->avatar_failed_variant, sizeof(r->avatar_failed_variant), ld->variant, _TRUNCATE);
    }
    clear_gpu(&ld->result);
    ld->device.Reset();
    ld->flat_normal.Reset();
    ld->model = nullptr;
    ld->ok = false;
    return slot;
}

static bool same_model(const avatar_gpu* g, const avatar_model* m, const char* var)
{
    return g != nullptr && g->model == m && strcmp(g->variant, var) == 0;
}

/*
 * The GPU copy of a model, or nullptr while it is still being made (or if it
 * cannot be made). Offline renders wait for it instead.
 */
static avatar_gpu* gpu_for(renderer* r, const avatar_model* m, const char* variant)
{
    const char* var = (variant != nullptr) ? variant : "";
    avatar_loader* ld = &r->avatar_load;
    avatar_gpu* found = nullptr;
    int i;

    r->avatar_clock++;
    for (i = 0; i < MAX_AVATAR_GPU; i++)
    {
        if (found == nullptr && same_model(&r->avatars[i], m, var))
        {
            found = &r->avatars[i];
        }
    }
    if (found == nullptr)
    {
        // Collect a finished load (whichever model it was: it was asked for recently).
        if (ld->thread != nullptr && (r->avatar_blocking || InterlockedCompareExchange(&ld->done, 0, 0) != 0))
        {
            avatar_gpu* slot = loader_finish(r);
            if (same_model(slot, m, var))
            {
                found = slot;
            }
        }
        // Start this one, unless it has failed before.
        if (found == nullptr && ld->thread == nullptr &&
            !(r->avatar_failed == m && strcmp(r->avatar_failed_variant, var) == 0))
        {
            loader_start(r, m, var);
            if (r->avatar_blocking)
            {
                avatar_gpu* slot = loader_finish(r);
                if (same_model(slot, m, var))
                {
                    found = slot;
                }
            }
        }
    }
    if (found != nullptr)
    {
        found->last_used = r->avatar_clock;
    }
    return found;
}

void avatar_renderer_preload(renderer* r, const avatar_model* m, const char* variant)
{
    gpu_for(r, m, variant);
}

void avatar_renderer_wait(renderer* r)
{
    if (r->avatar_load.thread != nullptr)
    {
        loader_finish(r);
    }
}

// ------------------------------------------------------------------- setup

bool avatar_renderer_init(renderer* r)
{
    ID3D11Device* d = r->device.Get();
    D3D11_INPUT_ELEMENT_DESC layout[6] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 1, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 1, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "BLENDWEIGHT", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 28, D3D11_INPUT_PER_VERTEX_DATA, 0 }
    };
    D3D11_BUFFER_DESC cb = {};
    D3D11_SAMPLER_DESC sd = {};
    D3D11_RASTERIZER_DESC rd = {};
    D3D11_TEXTURE2D_DESC td = {};
    D3D11_SUBRESOURCE_DATA init = {};
    ComPtr<ID3D11Texture2D> flat;
    const unsigned char flat_texel[4] = { 128, 128, 40, 255 };
    bool ok = true;

    ok = ok && SUCCEEDED(d->CreateVertexShader(g_vs_avatar, sizeof(g_vs_avatar), nullptr, &r->vs_avatar));
    ok = ok && SUCCEEDED(d->CreatePixelShader(g_ps_avatar, sizeof(g_ps_avatar), nullptr, &r->ps_avatar));
    ok = ok && SUCCEEDED(d->CreateInputLayout(layout, 6, g_vs_avatar, sizeof(g_vs_avatar), &r->il_avatar));

    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    cb.ByteWidth = sizeof(avatar_constants);
    ok = ok && SUCCEEDED(d->CreateBuffer(&cb, nullptr, &r->cb_avatar));
    cb.ByteWidth = sizeof(avatar_draw_constants);
    ok = ok && SUCCEEDED(d->CreateBuffer(&cb, nullptr, &r->cb_avatar_draw));

    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy = 8;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ok = ok && SUCCEEDED(d->CreateSamplerState(&sd, &r->aniso_wrap));

    // Counter-clockwise faces the camera: the models are right-handed, and so is the projection.
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_BACK;
    rd.FrontCounterClockwise = TRUE;
    rd.DepthClipEnable = FALSE;
    ok = ok && SUCCEEDED(d->CreateRasterizerState(&rd, &r->raster_cull));

    td.Width = 1;
    td.Height = 1;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    init.pSysMem = flat_texel;
    init.SysMemPitch = 4;
    ok = ok && SUCCEEDED(d->CreateTexture2D(&td, &init, &flat));
    ok = ok && SUCCEEDED(d->CreateShaderResourceView(flat.Get(), nullptr, &r->flat_normal));
    return ok;
}

// -------------------------------------------------------------------- draw

static void write_cb(ID3D11DeviceContext* ctx, ID3D11Buffer* buffer, const void* data, size_t size)
{
    D3D11_MAPPED_SUBRESOURCE mapped;

    if (SUCCEEDED(ctx->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        memcpy(mapped.pData, data, size);
        ctx->Unmap(buffer, 0);
    }
}

void avatar_renderer_draw(renderer* r, const avatar_draw* ad, ID3D11ShaderResourceView* const* lights)
{
    ID3D11DeviceContext* ctx = r->context.Get();
    const avatar_model* m = ad->model;
    avatar_gpu* g = (m != nullptr && ad->pose != nullptr) ? gpu_for(r, m, ad->variant) : nullptr;

    if (g != nullptr)
    {
        static avatar_constants ac;
        avatar_draw_constants dc = {};
        D3D11_MAPPED_SUBRESOURCE mapped;
        ID3D11Buffer* vbs[2] = { g->vb_shaped.Get(), g->vb_static.Get() };
        UINT strides[2] = { sizeof(float) * 6, sizeof(static_vertex) };
        UINT offsets[2] = { 0, 0 };
        ID3D11Buffer* cbs[3] = { r->cb_frame.Get(), r->cb_avatar.Get(), r->cb_avatar_draw.Get() };
        ID3D11Buffer* null_vbs[2] = { nullptr, nullptr };
        int pass;
        int i;

        // The face, when it changed.
        if (!g->shapes_valid || memcmp(g->shapes, ad->pose->shapes, sizeof(g->shapes)) != 0)
        {
            avatar_apply_shapes(m, ad->pose->shapes, g_shaped);
            if (SUCCEEDED(ctx->Map(g->vb_shaped.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            {
                memcpy(mapped.pData, g_shaped, sizeof(float) * 6 * (size_t)m->vertex_count);
                ctx->Unmap(g->vb_shaped.Get(), 0);
                memcpy(g->shapes, ad->pose->shapes, sizeof(g->shapes));
                g->shapes_valid = true;
            }
        }
        for (i = 0; i < m->bone_count; i++)
        {
            memcpy(ac.bones[i * 3], ad->pose->bones[i], sizeof(float) * 12);
        }
        write_cb(ctx, r->cb_avatar.Get(), &ac, sizeof(float) * 12 * (size_t)m->bone_count);

        ctx->IASetInputLayout(r->il_avatar.Get());
        ctx->IASetVertexBuffers(0, 2, vbs, strides, offsets);
        ctx->IASetIndexBuffer(g->ib.Get(), DXGI_FORMAT_R16_UINT, 0);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(r->vs_avatar.Get(), nullptr, 0);
        ctx->PSSetShader(r->ps_avatar.Get(), nullptr, 0);
        ctx->VSSetConstantBuffers(0, 3, cbs);
        ctx->PSSetConstantBuffers(0, 3, cbs);
        ctx->PSSetSamplers(1, 1, r->aniso_wrap.GetAddressOf());
        ctx->PSSetShaderResources(0, 3, lights);

        // Opaque parts first, then hair and lashes: their solid core with
        // depth, then their soft edges blended over it.
        for (pass = 0; pass < 3; pass++)
        {
            if (pass == 0)
            {
                ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
                ctx->OMSetDepthStencilState(r->depth_less.Get(), 0);
                ctx->RSSetState(r->raster_cull.Get());
            }
            else if (pass == 1)
            {
                ctx->RSSetState(r->raster.Get());
            }
            else
            {
                ctx->OMSetBlendState(r->blend_premul.Get(), nullptr, 0xffffffff);
                ctx->OMSetDepthStencilState(r->depth_test_only.Get(), 0);
            }
            for (i = 0; i < m->submesh_count; i++)
            {
                const avatar_submesh* sm = &m->submeshes[i];
                bool alpha = (sm->flags & SUBMESH_ALPHA) != 0;
                if ((pass == 0) != alpha)
                {
                    ID3D11ShaderResourceView* tex[2] = { g->color[i].Get(), g->normal[i].Get() };
                    dc.info[0] = (float)pass;
                    dc.info[1] = (float)sm->flags;
                    write_cb(ctx, r->cb_avatar_draw.Get(), &dc, sizeof(dc));
                    ctx->PSSetShaderResources(5, 2, tex);
                    ctx->DrawIndexed(sm->count, sm->first, 0);
                }
            }
        }

        ctx->IASetVertexBuffers(0, 2, null_vbs, strides, offsets);
        ctx->IASetInputLayout(nullptr);
        ctx->RSSetState(r->raster.Get());
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    }
}
