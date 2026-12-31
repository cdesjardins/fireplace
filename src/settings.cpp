/*
 * User settings, stored under HKEY_CURRENT_USER\Software\Fireplace.
 */
#include "settings.h"

#include <windows.h>

static const wchar_t* const SETTINGS_KEY = L"Software\\Fireplace";

void settings_defaults(settings* s)
{
    s->quality = 100;
    s->fps_cap = 60;
    s->visit_minutes = 60;
    s->cheeky = 1;
    s->day_minutes = 60;
}

static int clamp_int(int v, int lo, int hi)
{
    int result = v;

    if (result < lo)
    {
        result = lo;
    }
    if (result > hi)
    {
        result = hi;
    }
    return result;
}

static void read_dword(HKEY key, const wchar_t* name, int* value)
{
    DWORD data = 0;
    DWORD size = sizeof(data);
    DWORD type = 0;

    if (RegQueryValueExW(key, name, nullptr, &type, (BYTE*)&data, &size) == ERROR_SUCCESS && type == REG_DWORD)
    {
        *value = (int)data;
    }
}

static void write_dword(HKEY key, const wchar_t* name, int value)
{
    DWORD data = (DWORD)value;

    RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE*)&data, sizeof(data));
}

void settings_load(settings* s)
{
    HKEY key;

    settings_defaults(s);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SETTINGS_KEY, 0, KEY_READ, &key) == ERROR_SUCCESS)
    {
        read_dword(key, L"Quality", &s->quality);
        read_dword(key, L"FpsCap", &s->fps_cap);
        read_dword(key, L"VisitMinutes", &s->visit_minutes);
        read_dword(key, L"Cheeky", &s->cheeky);
        read_dword(key, L"DayMinutes", &s->day_minutes);
        RegCloseKey(key);
    }

    s->quality = clamp_int(s->quality, 25, 100);
    s->fps_cap = clamp_int(s->fps_cap, 0, 1000);
    s->visit_minutes = clamp_int(s->visit_minutes, 1, 240);
    s->cheeky = clamp_int(s->cheeky, 0, 1);
    s->day_minutes = clamp_int(s->day_minutes, 0, 1440);
}

void settings_save(const settings* s)
{
    HKEY key;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, SETTINGS_KEY, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS)
    {
        write_dword(key, L"Quality", s->quality);
        write_dword(key, L"FpsCap", s->fps_cap);
        write_dword(key, L"VisitMinutes", s->visit_minutes);
        write_dword(key, L"Cheeky", s->cheeky);
        write_dword(key, L"DayMinutes", s->day_minutes);
        // A setting older versions had.
        RegDeleteValueW(key, L"Christmas");
        RegCloseKey(key);
    }
}
