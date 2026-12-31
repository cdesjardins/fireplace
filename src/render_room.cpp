/*
 * The shore's photo materials, and the image helpers the 3D people share.
 *
 * Each scanned material in assets/room.pak is three JPEGs (see
 * tools/room.py): the albedo, its roughness, and the normal map with ambient
 * occlusion. They become two textures, colour with roughness in alpha and
 * normal with occlusion, each with a full mip chain. A material may have a
 * fourth, its relief, which goes into the normal texture's alpha (1, flat,
 * for the others). A photograph (scanned = false) is colour only; its
 * normal is a flat 1x1. The first frame needs all of them, so they are
 * decoded at start-up, one thread per material.
 */
#include "renderer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wincodec.h>

#include "pak.h"
#include "resource.h"

struct room_material
{
    const char* name;
    bool scanned;        // has .rough and .nrm maps; photographs have colour only
};

/* In the order of the shader's registers (see ROOM_FIRST_SLOT). */
static const room_material ROOM_LIST[ROOM_MATERIALS] =
{
    { "grass", true }, { "earth", true }, { "burnt", true }, { "pebbles", true },
    { "rock_dark", true }, { "rock_pale", true }, { "oak_bark", true }, { "pine_bark", true }
};

// Stand-ins: a flat normal with no occlusion, and for a material that will
// not load, dark grey and matt.
static const unsigned char FLAT[4] = { 128, 128, 255, 255 };
static const unsigned char GREY[4] = { 90, 90, 90, 200 };

/* One material, loaded on its own thread. */
struct room_job
{
    ID3D11Device* device;
    const room_material* mat;
    HANDLE thread;
    bool ok;
    ComPtr<ID3D11ShaderResourceView> color;
    ComPtr<ID3D11ShaderResourceView> normal;
};

// ------------------------------------------------------------------ images

bool image_decode(IWICImagingFactory* f, const void* data, size_t size, UINT* w, UINT* h, unsigned char** pixels)
{
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    bool ok;

    *pixels = nullptr;
    ok = SUCCEEDED(f->CreateStream(&stream));
    ok = ok && SUCCEEDED(stream->InitializeFromMemory((BYTE*)data, (DWORD)size));
    ok = ok && SUCCEEDED(f->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder));
    ok = ok && SUCCEEDED(decoder->GetFrame(0, &frame));
    ok = ok && SUCCEEDED(f->CreateFormatConverter(&conv));
    ok = ok && SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                          WICBitmapPaletteTypeCustom));
    ok = ok && SUCCEEDED(conv->GetSize(w, h));
    ok = ok && *w > 0 && *h > 0 && *w <= 8192 && *h <= 8192;
    if (ok)
    {
        *pixels = (unsigned char*)malloc((size_t)*w * *h * 4);
        ok = *pixels != nullptr;
    }
    ok = ok && SUCCEEDED(conv->CopyPixels(nullptr, *w * 4, *w * *h * 4, *pixels));
    if (!ok && *pixels != nullptr)
    {
        free(*pixels);
        *pixels = nullptr;
    }
    return ok;
}

bool texture_create(ID3D11Device* d, const unsigned char* pixels, UINT w, UINT h, DXGI_FORMAT format,
                    ComPtr<ID3D11ShaderResourceView>* srv)
{
    D3D11_SUBRESOURCE_DATA init[16] = {};
    unsigned char* levels[16] = {};
    D3D11_TEXTURE2D_DESC td = {};
    ComPtr<ID3D11Texture2D> tex;
    UINT count = 1;
    UINT lw = w;
    UINT lh = h;
    bool ok = true;
    UINT i;

    init[0].pSysMem = pixels;
    init[0].SysMemPitch = w * 4;
    while (ok && (lw > 1 || lh > 1) && count < 16)
    {
        UINT nw = (lw > 1) ? lw / 2 : 1;
        UINT nh = (lh > 1) ? lh / 2 : 1;
        const unsigned char* src = (const unsigned char*)init[count - 1].pSysMem;
        unsigned char* dst = (unsigned char*)malloc((size_t)nw * nh * 4);
        ok = dst != nullptr;
        if (ok)
        {
            UINT x;
            UINT y;
            for (y = 0; y < nh; y++)
            {
                UINT y0 = (lh > 1) ? y * 2 : 0;
                UINT y1 = (lh > 1) ? y * 2 + 1 : 0;
                for (x = 0; x < nw; x++)
                {
                    UINT x0 = (lw > 1) ? x * 2 : 0;
                    UINT x1 = (lw > 1) ? x * 2 + 1 : 0;
                    int c;
                    for (c = 0; c < 4; c++)
                    {
                        UINT sum = src[((size_t)y0 * lw + x0) * 4 + c] + src[((size_t)y0 * lw + x1) * 4 + c] +
                                   src[((size_t)y1 * lw + x0) * 4 + c] + src[((size_t)y1 * lw + x1) * 4 + c];
                        dst[((size_t)y * nw + x) * 4 + c] = (unsigned char)((sum + 2) / 4);
                    }
                }
            }
            levels[count] = dst;
            init[count].pSysMem = dst;
            init[count].SysMemPitch = nw * 4;
            count++;
            lw = nw;
            lh = nh;
        }
    }

    td.Width = w;
    td.Height = h;
    td.MipLevels = count;
    td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ok = ok && SUCCEEDED(d->CreateTexture2D(&td, init, &tex));
    ok = ok && SUCCEEDED(d->CreateShaderResourceView(tex.Get(), nullptr, srv->ReleaseAndGetAddressOf()));
    for (i = 1; i < count; i++)
    {
        free(levels[i]);
    }
    return ok;
}

// ----------------------------------------------------------------- the room

/* Decode "<material>.<kind>" from the room pak. */
static bool decode_blob(IWICImagingFactory* f, const char* material, const char* kind, UINT* w, UINT* h,
                        unsigned char** pixels)
{
    char name[64];
    const void* data = nullptr;
    size_t size = 0;
    bool ok;

    *pixels = nullptr;
    snprintf(name, sizeof(name), "%s.%s", material, kind);
    ok = pak_find(IDR_ROOM, name, &data, &size);
    ok = ok && image_decode(f, data, size, w, h, pixels);
    return ok;
}

/* Decode a material and make its two textures. Runs on a loader thread: it only creates resources. */
static bool load_material(room_job* job)
{
    ComPtr<IWICImagingFactory> factory;
    unsigned char* color = nullptr;
    unsigned char* rough = nullptr;
    unsigned char* nrm = nullptr;
    unsigned char* height = nullptr;
    UINT cw = 0;
    UINT ch = 0;
    UINT rw = 0;
    UINT rh = 0;
    UINT nw = 0;
    UINT nh = 0;
    bool com_ready;
    bool ok;

    com_ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    ok = ok && decode_blob(factory.Get(), job->mat->name, "color", &cw, &ch, &color);
    if (job->mat->scanned)
    {
        ok = ok && decode_blob(factory.Get(), job->mat->name, "rough", &rw, &rh, &rough);
        ok = ok && decode_blob(factory.Get(), job->mat->name, "nrm", &nw, &nh, &nrm);
        ok = ok && rw == cw && rh == ch;
        if (ok)
        {
            // Optional: only the materials the shader marches have relief.
            UINT hw = 0;
            UINT hh = 0;
            if (decode_blob(factory.Get(), job->mat->name, "height", &hw, &hh, &height) && (hw != nw || hh != nh))
            {
                free(height);
                height = nullptr;
            }
        }
    }
    if (ok && height != nullptr)
    {
        size_t count = (size_t)nw * nh;
        size_t i;
        for (i = 0; i < count; i++)
        {
            nrm[i * 4 + 3] = height[i * 4];
        }
    }
    if (ok && rough != nullptr)
    {
        size_t count = (size_t)cw * ch;
        size_t i;
        // The roughness map decodes as grey RGBA: its red goes into the colour's alpha.
        for (i = 0; i < count; i++)
        {
            color[i * 4 + 3] = rough[i * 4];
        }
    }
    ok = ok && texture_create(job->device, color, cw, ch, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, &job->color);
    if (job->mat->scanned)
    {
        ok = ok && texture_create(job->device, nrm, nw, nh, DXGI_FORMAT_R8G8B8A8_UNORM, &job->normal);
    }
    else
    {
        ok = ok && texture_create(job->device, FLAT, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, &job->normal);
    }
    free(color);
    free(rough);
    free(nrm);
    free(height);
    factory.Reset();
    if (com_ready)
    {
        CoUninitialize();
    }
    return ok;
}

static DWORD WINAPI room_thread(void* arg)
{
    room_job* job = (room_job*)arg;
    job->ok = load_material(job);
    return 0;
}

bool room_textures_init(renderer* r)
{
    room_job jobs[ROOM_MATERIALS];
    LARGE_INTEGER freq;
    LARGE_INTEGER t0;
    LARGE_INTEGER t1;
    char msg[96];
    bool ok = true;
    int i;

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (i = 0; i < ROOM_MATERIALS; i++)
    {
        jobs[i].device = r->device.Get();
        jobs[i].mat = &ROOM_LIST[i];
        jobs[i].ok = false;
        jobs[i].thread = CreateThread(nullptr, 0, room_thread, &jobs[i], 0, nullptr);
        if (jobs[i].thread == nullptr)
        {
            jobs[i].ok = load_material(&jobs[i]);
        }
    }

    r->room_missing = 0;
    for (i = 0; i < ROOM_MATERIALS; i++)
    {
        if (jobs[i].thread != nullptr)
        {
            WaitForSingleObject(jobs[i].thread, INFINITE);
            CloseHandle(jobs[i].thread);
        }
        if (jobs[i].ok)
        {
            r->room_srv[i * 2] = jobs[i].color;
            r->room_srv[i * 2 + 1] = jobs[i].normal;
        }
        else
        {
            r->room_missing++;
            ok = ok && texture_create(r->device.Get(), GREY, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, &r->room_srv[i * 2]);
            ok = ok && texture_create(r->device.Get(), FLAT, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, &r->room_srv[i * 2 + 1]);
        }
    }

    QueryPerformanceCounter(&t1);
    r->room_load_ms = (float)((double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart);
    snprintf(msg, sizeof(msg), "Fireplace: room materials loaded in %.0f ms, %d missing\n", r->room_load_ms, r->room_missing);
    OutputDebugStringA(msg);
    return ok;
}
