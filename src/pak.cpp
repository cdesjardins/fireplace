/*
 * Reading the asset paks (see pak.h). A pak stays in the module's resource
 * memory; nothing is copied.
 */
#include "pak.h"

#include <windows.h>
#include <stdint.h>
#include <string.h>

#define MAX_PAKS 4

struct pak_entry
{
    char name[48];
    uint32_t offset;
    uint32_t size;
};

struct pak_view
{
    int resource;
    const uint8_t* data;
    size_t size;
};

static pak_view g_paks[MAX_PAKS];
static int g_pak_count = 0;
static SRWLOCK g_pak_lock = SRWLOCK_INIT;

/* The pak in a resource, opened on first use (loader threads may ask at the same time). */
static const pak_view* pak_open(int resource)
{
    const pak_view* found = nullptr;
    int i;

    AcquireSRWLockExclusive(&g_pak_lock);
    for (i = 0; found == nullptr && i < g_pak_count; i++)
    {
        if (g_paks[i].resource == resource)
        {
            found = &g_paks[i];
        }
    }
    if (found == nullptr && g_pak_count < MAX_PAKS)
    {
        pak_view* v = &g_paks[g_pak_count];
        HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), RT_RCDATA);

        // A missing or broken pak is remembered too, as empty, so it is looked up once.
        v->resource = resource;
        v->data = nullptr;
        v->size = 0;
        if (res != nullptr)
        {
            HGLOBAL h = LoadResource(nullptr, res);
            DWORD size = SizeofResource(nullptr, res);
            const uint8_t* p = (h != nullptr) ? (const uint8_t*)LockResource(h) : nullptr;
            if (p != nullptr && size >= 16 && memcmp(p, "FPPK", 4) == 0)
            {
                v->data = p;
                v->size = size;
            }
        }
        g_pak_count++;
        found = v;
    }
    ReleaseSRWLockExclusive(&g_pak_lock);
    return found;
}

bool pak_find(int resource, const char* name, const void** data, size_t* size)
{
    const pak_view* v = pak_open(resource);
    bool found = false;
    uint32_t count = 0;
    uint32_t i = 0;

    if (v != nullptr && v->data != nullptr)
    {
        memcpy(&count, v->data + 8, 4);
        while (!found && i < count && 16 + (size_t)(i + 1) * sizeof(pak_entry) <= v->size)
        {
            pak_entry e;
            memcpy(&e, v->data + 16 + (size_t)i * sizeof(pak_entry), sizeof(e));
            e.name[sizeof(e.name) - 1] = 0;
            if (strcmp(e.name, name) == 0 && (size_t)e.offset + e.size <= v->size)
            {
                *data = v->data + e.offset;
                *size = e.size;
                found = true;
            }
            i++;
        }
    }
    return found;
}
