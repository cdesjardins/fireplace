/*
 * The asset paks linked into the program as RCDATA resources:
 * assets/people.pak (the visitors, tools/people.py), assets/room.pak (the
 * shore's photo materials, tools/room.py) and assets/props.pak (3D props,
 * tools/props.py).
 *
 * Layout: "FPPK", then u32 version, count and a spare word, then count
 * entries of (char name[48], u32 offset, u32 size), then the blobs.
 */
#pragma once

#include <stddef.h>

/* A blob of the pak in resource `resource` by name; false if it is not there. */
bool pak_find(int resource, const char* name, const void** data, size_t* size);
