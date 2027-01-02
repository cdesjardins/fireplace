/*
 * Fireplace - a campfire screensaver for Windows, with visitors. Silent:
 * music is meant to play behind it.
 *
 * One binary, two names: Fireplace.scr is the screensaver and Fireplace.exe
 * runs the same scene as a full-screen app.
 *
 * Arguments Windows passes to a screensaver:
 *   /s            run full screen on every monitor
 *   /p <hwnd>     draw into the preview box of the Screen Saver Settings dialog
 *   /c[:<hwnd>]   show the settings dialog
 *   (none)        settings dialog for the .scr, full-screen app for the .exe
 *
 * Extra arguments:
 *   /w            full-screen app: Esc quits, F11 toggles a window, Space calls a visitor,
 *                 D the dogs (at night)
 *   /render <file.png> <w> <h> <seconds> [key=value ...]
 *                 simulate from a fixed seed and write the frame at <seconds> to a PNG
 *   /sheet <file.png> <w> <h> <t0> <step> <cols> <rows> [key=value ...]
 *                 a contact sheet of frames t0, t0 + step, ... (each w x h)
 *   /bench <file.txt> <w> <h> <frames> [key=value ...]
 *                 time the renderer off screen
 *
 * Keys for /render, /sheet and /bench:
 *   seed=N stage=0..1 interval=minutes visit=seconds who=name gag=name side=0|1
 *   due=seconds (a scheduled visit instead: the world picks who, early, and preloads them)
 *   tod=hours (time of day, by the sun) day=minutes (how long a day and a night take)
 *   moon=0..1 (its phase: 0 new, 0.5 full) meteor=seconds (a shooting star then)
 *   stray=x,z[,yaw] (a cold log lying there for the visitor to fetch; up to 3)
 *   dogs=seconds (call the dogs then, whatever the time of day) breeds=a,b (terrier,
 *   dachshund, chihuahua, corgi, pug, beagle)
 *   scale=0.25..1 cheeky=0|1 props=0|1 (0: leave out the props, to time them)
 *   and fire tuning: buoy vort turb burn heat smoke cool rad jet emit thick sdecay fdecay damp
 */
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#include "renderer.h"
#include "resource.h"
#include "settings.h"
#include "world.h"

#define MAX_OUTPUTS 8
#define MOUSE_QUIT_DISTANCE 12
#define CURSOR_HIDE_SECONDS 2.0
#define PREVIEW_INTERVAL 4
#define FADE_IN_DELAY 0.2
#define FADE_IN_SECONDS 2.0
#define MAX_STEPS_PER_FRAME 12
#define WARMUP_SECONDS 5.0f
#define RENDER_GPU_SECONDS 8.0f
#define MEDIA_GRACE_SECONDS 3.0
#define MAX_KEYS_ARGS 32

enum run_mode
{
    MODE_CONFIG,
    MODE_SAVER,
    MODE_PREVIEW,
    MODE_APP,
    MODE_RENDER,
    MODE_SHEET,
    MODE_BENCH
};

struct launch_args
{
    run_mode mode;
    HWND parent;
    const wchar_t* path;
    UINT width;
    UINT height;
    double seconds;
    double step;
    int cols;
    int rows;
    int frames;
    const wchar_t* keys[MAX_KEYS_ARGS];
    int key_count;
};

/* What /render, /sheet and /bench were asked for. */
struct render_options
{
    uint64_t seed;
    float stage;
    float interval;
    double visit;
    double due;
    int who;
    int gag;
    int side;
    float tod;          // time of day, hours
    float day;          // minutes a day and a night take
    float moon;         // the moon's phase, 0 new .. 0.5 full .. 1
    double meteor;      // when to start a shooting star, or < 0
    bool props;         // draw the props
    float scale;
    bool cheeky;
    bool dump;
    int view;           // -1 = follow the visits, 0 = always close, 1 = always wide
    float strays[3][3]; // logs dropped on the ground at the start: x, z, yaw
    int stray_count;
    double dogs;        // when to call the dogs, or < 0
    int breeds[2];      // theirs, or -1 for any
};

/* What has happened yet in an off-screen run. */
struct offline_flags
{
    bool visited;
    bool dogs_called;
};

struct monitor_info
{
    RECT rect;
    UINT refresh;
};

struct monitor_list
{
    monitor_info items[MAX_OUTPUTS];
    int count;
};

struct app_state
{
    run_mode mode;
    settings cfg;
    renderer gfx;
    render_output outputs[MAX_OUTPUTS];
    int output_count;
    world sim;
    double start_time;
    double last_time;
    double accum;
    bool quit;
    POINT start_cursor;
    HWND preview_parent;
    bool windowed;
    bool cursor_hidden;
    double last_mouse_move;
    POINT last_cursor;
    double last_media_key;
};

struct combo_item
{
    const wchar_t* label;
    int value;
};

static const wchar_t* const WINDOW_CLASS = L"FireplaceWindow";
static const wchar_t* const APP_TITLE = L"Fireplace";

static const combo_item QUALITY_ITEMS[] =
{
    { L"Full resolution", 100 },
    { L"High (75%)", 75 },
    { L"Medium (60%)", 60 },
    { L"Low (50%)", 50 }
};

static const combo_item FPS_ITEMS[] =
{
    { L"60 fps", 60 },
    { L"120 fps", 120 },
    { L"Monitor refresh rate", 0 }
};

static const combo_item VISIT_ITEMS[] =
{
    { L"About every hour", 60 },
    { L"About every 30 minutes", 30 },
    { L"About every 15 minutes", 15 },
    { L"About every 5 minutes", 5 },
    { L"About every 2 minutes", 2 }
};

static const combo_item DAY_ITEMS[] =
{
    { L"10 minutes", 10 },
    { L"30 minutes", 30 },
    { L"1 hour", 60 },
    { L"2 hours", 120 },
    { L"24 hours, with the clock", 0 }
};

static app_state g_app;
static gpu_prim g_prims[MAX_PRIMS];
static gpu_particle g_particles[MAX_PARTICLES];

// ------------------------------------------------------------------ helpers

static double now_seconds(void)
{
    static LARGE_INTEGER freq = {};
    LARGE_INTEGER counter;

    if (freq.QuadPart == 0)
    {
        QueryPerformanceFrequency(&freq);
    }
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)freq.QuadPart;
}

/* Run as Fireplace.exe (rather than .scr) means "be an app" when no arguments are given. */
static bool module_is_exe(void)
{
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    bool is_exe = false;

    if (len > 4 && len < MAX_PATH)
    {
        is_exe = (_wcsicmp(path + len - 4, L".exe") == 0);
    }
    return is_exe;
}

static HWND parse_hwnd(const wchar_t* text)
{
    HWND hwnd = nullptr;

    if (text != nullptr)
    {
        while (*text == L':' || *text == L' ')
        {
            text++;
        }
        hwnd = (HWND)(UINT_PTR)_wcstoui64(text, nullptr, 10);
    }
    return hwnd;
}

static const wchar_t* arg_at(int argc, wchar_t** argv, int index)
{
    const wchar_t* arg = nullptr;

    if (index < argc)
    {
        arg = argv[index];
    }
    return arg;
}

static void collect_keys(int argc, wchar_t** argv, int first, launch_args* a)
{
    int i;

    for (i = first; i < argc && a->key_count < MAX_KEYS_ARGS; i++)
    {
        a->keys[a->key_count] = argv[i];
        a->key_count++;
    }
}

static void parse_args(int argc, wchar_t** argv, launch_args* a)
{
    const wchar_t* arg;
    const wchar_t* rest;
    wchar_t letter;

    memset(a, 0, sizeof(*a));
    a->mode = module_is_exe() ? MODE_APP : MODE_CONFIG;
    a->width = 5120;
    a->height = 1440;
    a->frames = 300;
    a->cols = 4;
    a->rows = 4;
    a->step = 0.5;

    if (argc > 1)
    {
        arg = argv[1];
        if (arg[0] == L'/' || arg[0] == L'-')
        {
            arg++;
        }
        letter = (wchar_t)towlower(arg[0]);
        rest = (arg[0] != 0) ? arg + 1 : arg;

        if (_wcsicmp(arg, L"render") == 0 && argc >= 6)
        {
            a->mode = MODE_RENDER;
            a->path = argv[2];
            a->width = (UINT)_wtoi(argv[3]);
            a->height = (UINT)_wtoi(argv[4]);
            a->seconds = _wtof(argv[5]);
            collect_keys(argc, argv, 6, a);
        }
        else if (_wcsicmp(arg, L"sheet") == 0 && argc >= 9)
        {
            a->mode = MODE_SHEET;
            a->path = argv[2];
            a->width = (UINT)_wtoi(argv[3]);
            a->height = (UINT)_wtoi(argv[4]);
            a->seconds = _wtof(argv[5]);
            a->step = _wtof(argv[6]);
            a->cols = _wtoi(argv[7]);
            a->rows = _wtoi(argv[8]);
            collect_keys(argc, argv, 9, a);
        }
        else if (_wcsicmp(arg, L"bench") == 0 && argc >= 6)
        {
            a->mode = MODE_BENCH;
            a->path = argv[2];
            a->width = (UINT)_wtoi(argv[3]);
            a->height = (UINT)_wtoi(argv[4]);
            a->frames = _wtoi(argv[5]);
            collect_keys(argc, argv, 6, a);
        }
        else if (letter == L's')
        {
            a->mode = MODE_SAVER;
        }
        else if (letter == L'p' || letter == L'l')
        {
            a->mode = MODE_PREVIEW;
            a->parent = parse_hwnd((*rest != 0) ? rest : arg_at(argc, argv, 2));
        }
        else if (letter == L'c')
        {
            a->mode = MODE_CONFIG;
            a->parent = parse_hwnd((*rest != 0) ? rest : arg_at(argc, argv, 2));
        }
        else if (letter == L'w' || letter == L'a')
        {
            a->mode = MODE_APP;
        }
    }

    if (a->width < 16 || a->width > 16384)
    {
        a->width = 5120;
    }
    if (a->height < 16 || a->height > 16384)
    {
        a->height = 1440;
    }
    if (a->frames < 1)
    {
        a->frames = 300;
    }
    if (a->cols < 1 || a->cols > 16)
    {
        a->cols = 4;
    }
    if (a->rows < 1 || a->rows > 16)
    {
        a->rows = 4;
    }
}

/* Parse key=value options into the render options and the fire tuning. */
static void parse_keys(const launch_args* a, render_options* ro, fire_tuning* tune)
{
    int i;

    for (i = 0; i < a->key_count; i++)
    {
        char key[64];
        char text[64];
        const wchar_t* k = a->keys[i];
        const wchar_t* eq = wcschr(k, L'=');
        if (eq != nullptr && eq - k < 63)
        {
            float v;
            size_t n = (size_t)(eq - k);
            size_t j;
            for (j = 0; j < n; j++)
            {
                key[j] = (char)k[j];
            }
            key[n] = 0;
            for (j = 0; j < 63 && eq[1 + j] != 0; j++)
            {
                text[j] = (char)eq[1 + j];
            }
            text[j] = 0;
            v = (float)atof(text);
            if (strcmp(key, "seed") == 0)
            {
                ro->seed = (uint64_t)_atoi64(text);
            }
            else if (strcmp(key, "stage") == 0)
            {
                ro->stage = v;
            }
            else if (strcmp(key, "interval") == 0)
            {
                ro->interval = v;
            }
            else if (strcmp(key, "visit") == 0)
            {
                ro->visit = v;
            }
            else if (strcmp(key, "due") == 0)
            {
                ro->due = v;
            }
            else if (strcmp(key, "who") == 0)
            {
                ro->who = who_from_name(text);
            }
            else if (strcmp(key, "gag") == 0)
            {
                ro->gag = gag_from_name(text);
            }
            else if (strcmp(key, "side") == 0)
            {
                ro->side = (int)v;
            }
            else if (strcmp(key, "tod") == 0)
            {
                ro->tod = v;
            }
            else if (strcmp(key, "day") == 0)
            {
                ro->day = v;
            }
            else if (strcmp(key, "moon") == 0)
            {
                ro->moon = v;
            }
            else if (strcmp(key, "meteor") == 0)
            {
                ro->meteor = v;
            }
            else if (strcmp(key, "props") == 0)
            {
                ro->props = (v > 0.5f);
            }
            else if (strcmp(key, "scale") == 0)
            {
                ro->scale = v;
            }
            else if (strcmp(key, "cheeky") == 0)
            {
                ro->cheeky = (v > 0.5f);
            }
            else if (strcmp(key, "view") == 0)
            {
                ro->view = (strcmp(text, "close") == 0) ? 0 : ((strcmp(text, "wide") == 0) ? 1 : -1);
            }
            else if (strcmp(key, "dump") == 0)
            {
                ro->dump = (v > 0.5f);
            }
            else if (strcmp(key, "dogs") == 0)
            {
                ro->dogs = v;
            }
            else if (strcmp(key, "breeds") == 0)
            {
                char first[32];
                const char* comma = strchr(text, ',');
                size_t len = (comma != nullptr) ? (size_t)(comma - text) : strlen(text);
                if (len >= sizeof(first))
                {
                    len = sizeof(first) - 1;
                }
                memcpy(first, text, len);
                first[len] = '\0';
                ro->breeds[0] = dog_breed_from_name(first);
                ro->breeds[1] = (comma != nullptr) ? dog_breed_from_name(comma + 1) : -1;
            }
            else if (strcmp(key, "stray") == 0 && ro->stray_count < 3)
            {
                char* end = nullptr;
                float sx = strtof(text, &end);
                if (end != text && *end == ',')
                {
                    char* zs = end + 1;
                    float sz = strtof(zs, &end);
                    if (end != zs)
                    {
                        ro->strays[ro->stray_count][0] = sx;
                        ro->strays[ro->stray_count][1] = sz;
                        ro->strays[ro->stray_count][2] = (*end == ',') ? strtof(end + 1, nullptr) : 0.0f;
                        ro->stray_count++;
                    }
                }
            }
            else if (strcmp(key, "buoy") == 0)
            {
                tune->buoyancy = v;
            }
            else if (strcmp(key, "vort") == 0)
            {
                tune->vorticity = v;
            }
            else if (strcmp(key, "turb") == 0)
            {
                tune->turbulence = v;
            }
            else if (strcmp(key, "burn") == 0)
            {
                tune->burn_rate = v;
            }
            else if (strcmp(key, "heat") == 0)
            {
                tune->heat_per_fuel = v;
            }
            else if (strcmp(key, "smoke") == 0)
            {
                tune->smoke_per_fuel = v;
            }
            else if (strcmp(key, "cool") == 0)
            {
                tune->cooling = v;
            }
            else if (strcmp(key, "rad") == 0)
            {
                tune->radiative = v;
            }
            else if (strcmp(key, "jet") == 0)
            {
                tune->jet = v;
            }
            else if (strcmp(key, "emit") == 0)
            {
                tune->emit = v;
            }
            else if (strcmp(key, "thick") == 0)
            {
                tune->thickness = v;
            }
            else if (strcmp(key, "sdecay") == 0)
            {
                tune->smoke_decay = v;
            }
            else if (strcmp(key, "fdecay") == 0)
            {
                tune->fuel_decay = v;
            }
            else if (strcmp(key, "damp") == 0)
            {
                tune->damping = v;
            }
            else if (strcmp(key, "sweight") == 0)
            {
                tune->smoke_weight = v;
            }
        }
    }
}

static BOOL CALLBACK monitor_enum_proc(HMONITOR monitor, HDC, LPRECT, LPARAM lp)
{
    monitor_list* list = (monitor_list*)lp;
    MONITORINFOEXW mi = {};
    DEVMODEW dm = {};

    if (list->count < MAX_OUTPUTS)
    {
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(monitor, &mi))
        {
            list->items[list->count].rect = mi.rcMonitor;
            list->items[list->count].refresh = 60;
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
            {
                list->items[list->count].refresh = dm.dmDisplayFrequency;
            }
            list->count++;
        }
    }
    return TRUE;
}

static UINT refresh_of_monitor(HMONITOR monitor)
{
    MONITORINFOEXW mi = {};
    DEVMODEW dm = {};
    UINT refresh = 60;

    mi.cbSize = sizeof(mi);
    dm.dmSize = sizeof(dm);
    if (GetMonitorInfoW(monitor, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
        dm.dmDisplayFrequency > 1)
    {
        refresh = dm.dmDisplayFrequency;
    }
    return refresh;
}

/* Present every Nth vblank so a 239 Hz panel runs a 60 fps cap with even pacing. */
static UINT present_interval_for(UINT refresh, int fps_cap)
{
    UINT interval = 1;

    if (fps_cap > 0)
    {
        interval = (refresh + (UINT)fps_cap / 2) / (UINT)fps_cap;
        if (interval < 1)
        {
            interval = 1;
        }
        if (interval > 4)
        {
            interval = 4;
        }
    }
    return interval;
}

static float render_scale(void)
{
    return (float)g_app.cfg.quality / 100.0f;
}

/*
 * The time of day by the sun (0..1 from midnight: the clock, an hour back
 * in summer time) and the days since 1 January 2000, for the moon's phase.
 */
static void local_day(double* day_time, double* day_number)
{
    SYSTEMTIME st;
    SYSTEMTIME epoch = {};
    FILETIME ft;
    FILETIME fe;
    TIME_ZONE_INFORMATION tz;
    ULARGE_INTEGER a;
    ULARGE_INTEGER b;
    double days;

    GetLocalTime(&st);
    epoch.wYear = 2000;
    epoch.wMonth = 1;
    epoch.wDay = 1;
    SystemTimeToFileTime(&st, &ft);
    SystemTimeToFileTime(&epoch, &fe);
    a.LowPart = ft.dwLowDateTime;
    a.HighPart = ft.dwHighDateTime;
    b.LowPart = fe.dwLowDateTime;
    b.HighPart = fe.dwHighDateTime;
    days = (double)(int64_t)(a.QuadPart - b.QuadPart) / 864000000000.0;
    if (GetTimeZoneInformation(&tz) == TIME_ZONE_ID_DAYLIGHT)
    {
        days += (double)tz.DaylightBias / 1440.0;
    }
    *day_number = floor(days);
    *day_time = days - *day_number;
}

static world_config config_from_settings(const settings* s)
{
    world_config wc;

    wc.visit_minutes = (float)s->visit_minutes;
    wc.cheeky = (s->cheeky != 0);
    wc.day_minutes = (float)s->day_minutes;
    return wc;
}

/* The widest output decides where "off-screen" is for visitors walking in. */
static void update_view(void)
{
    float best = 0.0f;
    int i;

    for (i = 0; i < g_app.output_count; i++)
    {
        const render_output* o = &g_app.outputs[i];
        if (o->height > 0)
        {
            float slope = (VIEW_SLOPE_TOP - VIEW_SLOPE_BOTTOM) * 0.5f * (float)o->width / (float)o->height;
            if (slope > best)
            {
                best = slope;
            }
        }
    }
    if (best > 0.0f)
    {
        world_set_view(&g_app.sim, best);
    }
}

/* Step the world and the fire simulation once. */
static void tick(bool gpu)
{
    sim_constants sc;

    world_step(&g_app.sim);
    if (gpu)
    {
        world_sim_constants(&g_app.sim, &sc);
        renderer_fire_step(&g_app.gfx, &sc);
    }
}

/* Tell the world where the props stand (none if they are left out), for the dogs to walk round. */
static void share_props(void)
{
    float feet[PROP_MAX_PLACES][5];
    int n = props_footprints(&g_app.gfx, feet, PROP_MAX_PLACES);

    world_set_props(&g_app.sim, feet, g_app.gfx.props_hidden ? 0 : n);
}

static void start_world(void)
{
    world_config wc = config_from_settings(&g_app.cfg);
    uint64_t seed = (uint64_t)GetTickCount64() ^ ((uint64_t)GetCurrentProcessId() * 2654435761ull);
    double day_time;
    double day_number;
    rng_state r;
    float stage;
    int steps = (int)(WARMUP_SECONDS / WORLD_DT);
    int i;

    // The day starts at the hour on the clock, and from there turns at the
    // pace set (or keeps to the clock).
    local_day(&day_time, &day_number);
    rng_seed(&r, seed);
    stage = rng_float(&r);
    world_init(&g_app.sim, &wc, seed, stage, day_time, day_number);
    // The shore's trees, rocks and ferns, the far shore and the stars are
    // laid out from the same seed, so every start looks a little different.
    props_lay_out(&g_app.gfx, seed);
    share_props();
    update_view();

    // Let the flames build up before the picture fades in.
    renderer_fire_reset(&g_app.gfx);
    for (i = 0; i < steps; i++)
    {
        tick(true);
        if ((i % 120) == 119)
        {
            renderer_wait_idle(&g_app.gfx);
        }
    }
    g_app.start_time = now_seconds();
    g_app.last_time = g_app.start_time;
    g_app.accum = 0.0;
}

// ------------------------------------------------------------------- drawing

static void shimmer_rect(float width, float height, float out[4])
{
    float z = CAM_Z - FIRE_Z;
    float f;
    float cx;
    float cy;

    world_lens(&g_app.sim, width, height, &f, &cx, &cy);
    out[0] = (cx + f * (-0.9f - CAM_X) / z) / width;
    out[2] = (cx + f * (0.9f - CAM_X) / z) / width;
    out[1] = (cy - f * (FIRE_Y1 + 0.3f - CAM_Y) / z) / height;
    out[3] = (cy - f * (BED_Y - CAM_Y) / z) / height;
}

static void draw_output(render_output* o, float fade)
{
    frame_constants fc;
    char_draw cd;
    post_params pp;
    float w = (float)o->scene.width;
    float h = (float)o->scene.height;
    int count;

    world_frame_constants(&g_app.sim, &fc, w, h);
    world_char_draw(&g_app.sim, &cd, g_prims, w, h);
    count = world_particles(&g_app.sim, g_particles, MAX_PARTICLES);
    pp.exposure = world_exposure(&g_app.sim);
    pp.fade = fade;
    pp.time = (float)fmod(g_app.sim.time, 4096.0);
    shimmer_rect(w, h, pp.shimmer_rect);
    renderer_draw(&g_app.gfx, o, &fc, &cd, g_particles, count, &pp);
}

// ------------------------------------------------------------------- window

static void request_quit(void)
{
    g_app.quit = true;
}

static void set_app_fullscreen(HWND hwnd, bool fullscreen)
{
    MONITORINFO mi = {};
    int w;
    int h;

    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    if (fullscreen)
    {
        SetWindowLongPtrW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    else
    {
        w = (mi.rcWork.right - mi.rcWork.left) * 2 / 3;
        h = (mi.rcWork.bottom - mi.rcWork.top) * 2 / 3;
        SetWindowLongPtrW(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(hwnd, HWND_TOP, mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2,
                     mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2, w, h,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    g_app.windowed = !fullscreen;
}

static void on_mouse_move(void)
{
    POINT p;

    GetCursorPos(&p);
    if (g_app.mode == MODE_SAVER)
    {
        if (abs(p.x - g_app.start_cursor.x) > MOUSE_QUIT_DISTANCE ||
            abs(p.y - g_app.start_cursor.y) > MOUSE_QUIT_DISTANCE)
        {
            request_quit();
        }
    }
    else if (g_app.mode == MODE_APP)
    {
        // Windows sends WM_MOUSEMOVE without real movement too; only react to a real move.
        if (p.x != g_app.last_cursor.x || p.y != g_app.last_cursor.y)
        {
            g_app.last_cursor = p;
            g_app.last_mouse_move = now_seconds();
            if (g_app.cursor_hidden)
            {
                g_app.cursor_hidden = false;
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            }
        }
    }
}

/*
 * Volume and media keys must not end the screensaver: they go on to
 * DefWindowProc, which turns them into WM_APPCOMMAND for the shell, so the
 * keyboard's volume knob can turn the music up or down while the fire burns.
 */
static bool is_media_key(WPARAM vk)
{
    return vk == VK_VOLUME_MUTE || vk == VK_VOLUME_DOWN || vk == VK_VOLUME_UP || vk == VK_MEDIA_NEXT_TRACK ||
           vk == VK_MEDIA_PREV_TRACK || vk == VK_MEDIA_STOP || vk == VK_MEDIA_PLAY_PAUSE;
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT result = 0;
    bool handled = true;

    switch (msg)
    {
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && (g_app.mode == MODE_SAVER || g_app.cursor_hidden))
            {
                SetCursor(nullptr);
                result = TRUE;
            }
            else
            {
                handled = false;
            }
            break;

        case WM_MOUSEMOVE:
            on_mouse_move();
            break;

        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (is_media_key(wp))
            {
                g_app.last_media_key = now_seconds();
                handled = false;
            }
            else if (g_app.mode == MODE_SAVER)
            {
                request_quit();
            }
            else if (g_app.mode == MODE_APP && wp == VK_ESCAPE)
            {
                request_quit();
            }
            else if (g_app.mode == MODE_APP && wp == VK_F11)
            {
                set_app_fullscreen(hwnd, g_app.windowed);
            }
            else if (g_app.mode == MODE_APP && wp == VK_SPACE)
            {
                world_summon(&g_app.sim, -1, -1, -1);
            }
            else if (g_app.mode == MODE_APP && wp == 'D')
            {
                // The dogs come only after dark.
                if (world_dark(&g_app.sim))
                {
                    world_call_dogs(&g_app.sim, -1, -1);
                }
            }
            else
            {
                handled = false;
            }
            break;

        case WM_APPCOMMAND:
            g_app.last_media_key = now_seconds();
            handled = false;
            break;

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            if (g_app.mode == MODE_SAVER)
            {
                request_quit();
            }
            else
            {
                handled = false;
            }
            break;

        case WM_ACTIVATEAPP:
            if (g_app.mode == MODE_SAVER && wp == FALSE)
            {
                if (now_seconds() - g_app.last_media_key < MEDIA_GRACE_SECONDS)
                {
                    // The volume pop-up may take the focus for a moment: take it back.
                    SetForegroundWindow(hwnd);
                }
                else
                {
                    request_quit();
                }
            }
            break;

        case WM_SYSCOMMAND:
            // Do not let a second screensaver or monitor power-off start over this one.
            if (g_app.mode == MODE_SAVER && ((wp & 0xFFF0) == SC_SCREENSAVE || (wp & 0xFFF0) == SC_CLOSE))
            {
                result = 0;
            }
            else
            {
                handled = false;
            }
            break;

        case WM_CLOSE:
            request_quit();
            break;

        case WM_DESTROY:
            if (g_app.mode == MODE_PREVIEW)
            {
                request_quit();
            }
            break;

        default:
            handled = false;
            break;
    }

    if (!handled)
    {
        result = DefWindowProcW(hwnd, msg, wp, lp);
    }
    return result;
}

static bool register_window_class(HINSTANCE instance)
{
    WNDCLASSEXW wc = {};

    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = WINDOW_CLASS;
    return RegisterClassExW(&wc) != 0;
}

// --------------------------------------------------------------- main loop

static void advance(void)
{
    double now = now_seconds();
    int steps = 0;

    g_app.accum += now - g_app.last_time;
    g_app.last_time = now;
    if (g_app.accum > 0.25)
    {
        g_app.accum = 0.25;
    }
    while (g_app.accum >= WORLD_DT && steps < MAX_STEPS_PER_FRAME)
    {
        tick(true);
        g_app.accum -= WORLD_DT;
        steps++;
    }
    if (steps > 0)
    {
        renderer_fire_lights(&g_app.gfx);
    }
    if (g_app.sim.cfg.day_minutes <= 0.0f)
    {
        double day_time;
        double day_number;
        local_day(&day_time, &day_number);
        world_set_day(&g_app.sim, day_time, day_number);
    }
}

static void render_frame(void)
{
    double t = now_seconds() - g_app.start_time;
    float fade = (float)((t - FADE_IN_DELAY) / FADE_IN_SECONDS);
    render_output* o;
    RECT rc;
    int i;
    bool shown = false;

    // Fade in from black: also hides the first frames, which can stutter
    // while the driver finishes compiling the shaders.
    if (fade < 0.0f)
    {
        fade = 0.0f;
    }
    if (fade > 1.0f)
    {
        fade = 1.0f;
    }
    fade = fade * fade * (3.0f - 2.0f * fade);

    advance();
    for (i = 0; i < g_app.output_count; i++)
    {
        o = &g_app.outputs[i];
        if ((g_app.mode == MODE_APP || g_app.mode == MODE_PREVIEW) && GetClientRect(o->hwnd, &rc))
        {
            output_resize(&g_app.gfx, o, (UINT)(rc.right - rc.left), (UINT)(rc.bottom - rc.top));
            update_view();
        }
        if (o->swap_chain && !IsIconic(o->hwnd))
        {
            draw_output(o, fade);
            // Only the first output waits for vblank; the others follow its pace.
            if (output_present(o, (i == 0) ? o->present_interval : 0))
            {
                shown = true;
            }
        }
    }

    if (g_app.mode == MODE_APP && !g_app.cursor_hidden && now_seconds() - g_app.last_mouse_move > CURSOR_HIDE_SECONDS)
    {
        g_app.cursor_hidden = true;
        SetCursor(nullptr);
    }

    // Nothing visible (minimised, covered by the lock screen, ...): Present
    // did not wait for vblank, so idle instead of spinning the GPU.
    if (!shown)
    {
        Sleep(50);
    }
}

static void run_loop(void)
{
    MSG msg;

    while (!g_app.quit)
    {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                g_app.quit = true;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (g_app.mode == MODE_PREVIEW && !IsWindow(g_app.preview_parent))
        {
            g_app.quit = true;
        }
        if (!g_app.quit)
        {
            render_frame();
        }
    }
}

static void destroy_outputs(void)
{
    HWND hwnd;
    int i;

    avatar_renderer_wait(&g_app.gfx);
    if (g_app.gfx.context)
    {
        g_app.gfx.context->ClearState();
        g_app.gfx.context->Flush();
    }
    for (i = 0; i < g_app.output_count; i++)
    {
        hwnd = g_app.outputs[i].hwnd;
        output_release(&g_app.outputs[i]);
        if (hwnd != nullptr && IsWindow(hwnd))
        {
            DestroyWindow(hwnd);
        }
    }
    g_app.output_count = 0;
}

static void show_error(const wchar_t* text)
{
    MessageBoxW(nullptr, text, APP_TITLE, MB_OK | MB_ICONERROR);
}

// -------------------------------------------------------------------- modes

static int run_saver(HINSTANCE instance)
{
    monitor_list monitors = {};
    monitor_info* m;
    render_output* o;
    HWND hwnd;
    int i;
    int exit_code = 0;
    bool ok;

    ok = register_window_class(instance) && renderer_init(&g_app.gfx);
    if (ok)
    {
        GetCursorPos(&g_app.start_cursor);
        EnumDisplayMonitors(nullptr, nullptr, monitor_enum_proc, (LPARAM)&monitors);

        for (i = 0; ok && i < monitors.count; i++)
        {
            m = &monitors.items[i];
            hwnd = CreateWindowExW(WS_EX_TOPMOST, WINDOW_CLASS, APP_TITLE, WS_POPUP | WS_VISIBLE,
                                   m->rect.left, m->rect.top, m->rect.right - m->rect.left, m->rect.bottom - m->rect.top,
                                   nullptr, nullptr, instance, nullptr);
            ok = (hwnd != nullptr);
            if (ok)
            {
                o = &g_app.outputs[g_app.output_count];
                ok = output_init_window(&g_app.gfx, o, hwnd, (UINT)(m->rect.right - m->rect.left),
                                        (UINT)(m->rect.bottom - m->rect.top), render_scale());
                o->present_interval = present_interval_for(m->refresh, g_app.cfg.fps_cap);
                g_app.output_count++;
            }
        }
        if (ok && g_app.output_count > 0)
        {
            SetForegroundWindow(g_app.outputs[0].hwnd);
            ShowCursor(FALSE);
            start_world();
            run_loop();
            ShowCursor(TRUE);
        }
    }

    if (!ok)
    {
        show_error(L"Could not start Direct3D 11 rendering.");
        exit_code = 1;
    }
    destroy_outputs();
    return exit_code;
}

static int run_preview(HINSTANCE instance, HWND parent)
{
    render_output* o;
    RECT rc;
    HWND hwnd;
    int exit_code = 1;

    g_app.preview_parent = parent;
    if (parent != nullptr && IsWindow(parent) && GetClientRect(parent, &rc) &&
        register_window_class(instance) && renderer_init(&g_app.gfx))
    {
        hwnd = CreateWindowExW(0, WINDOW_CLASS, APP_TITLE, WS_CHILD | WS_VISIBLE, 0, 0,
                               rc.right - rc.left, rc.bottom - rc.top, parent, nullptr, instance, nullptr);
        if (hwnd != nullptr)
        {
            o = &g_app.outputs[0];
            if (output_init_window(&g_app.gfx, o, hwnd, (UINT)(rc.right - rc.left), (UINT)(rc.bottom - rc.top), 1.0f))
            {
                o->present_interval = PREVIEW_INTERVAL;
                g_app.output_count = 1;
                start_world();
                run_loop();
                exit_code = 0;
            }
            else
            {
                DestroyWindow(hwnd);
            }
        }
    }
    destroy_outputs();
    return exit_code;
}

static int run_app(HINSTANCE instance)
{
    POINT cursor;
    HMONITOR monitor;
    MONITORINFO mi = {};
    render_output* o;
    HWND hwnd;
    int exit_code = 1;

    GetCursorPos(&cursor);
    monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(monitor, &mi) && register_window_class(instance) && renderer_init(&g_app.gfx))
    {
        hwnd = CreateWindowExW(0, WINDOW_CLASS, APP_TITLE, WS_POPUP | WS_VISIBLE,
                               mi.rcMonitor.left, mi.rcMonitor.top,
                               mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                               nullptr, nullptr, instance, nullptr);
        if (hwnd != nullptr)
        {
            o = &g_app.outputs[0];
            if (output_init_window(&g_app.gfx, o, hwnd, (UINT)(mi.rcMonitor.right - mi.rcMonitor.left),
                                   (UINT)(mi.rcMonitor.bottom - mi.rcMonitor.top), render_scale()))
            {
                o->present_interval = present_interval_for(refresh_of_monitor(monitor), g_app.cfg.fps_cap);
                g_app.output_count = 1;
                g_app.last_cursor = cursor;
                g_app.last_mouse_move = now_seconds();
                // An ambient app should keep the display awake.
                SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED);
                start_world();
                run_loop();
                SetThreadExecutionState(ES_CONTINUOUS);
                exit_code = 0;
            }
            else
            {
                DestroyWindow(hwnd);
            }
        }
    }

    if (exit_code != 0)
    {
        show_error(L"Could not start Direct3D 11 rendering.");
    }
    destroy_outputs();
    return exit_code;
}

// ------------------------------------------------------ off-screen modes

static void default_render_options(render_options* ro)
{
    memset(ro, 0, sizeof(*ro));
    ro->seed = 1;
    ro->stage = 0.4f;
    ro->interval = 60.0f;
    ro->visit = -1.0;
    ro->due = -1.0;
    ro->who = -1;
    ro->gag = -1;
    ro->side = -1;
    ro->tod = 22.0f;
    ro->day = 60.0f;
    ro->moon = 0.38f;
    ro->meteor = -1.0;
    ro->scale = 1.0f;
    ro->cheeky = true;
    ro->view = -1;
    ro->props = true;
    ro->dogs = -1.0;
    ro->breeds[0] = -1;
    ro->breeds[1] = -1;
}

/* Set up a deterministic world for the off-screen modes. */
static void start_offline(const launch_args* a, render_options* ro)
{
    world_config wc;
    fire_tuning tune;
    double day_time;
    int i;

    default_render_options(ro);
    fire_tuning_defaults(&tune);
    parse_keys(a, ro, &tune);
    g_app.gfx.props_hidden = !ro->props;
    wc.visit_minutes = ro->interval;
    wc.cheeky = ro->cheeky;
    wc.day_minutes = ro->day;
    day_time = fmod(ro->tod / 24.0, 1.0);
    world_init(&g_app.sim, &wc, ro->seed, ro->stage, day_time, world_moon_day(ro->moon, day_time));
    props_lay_out(&g_app.gfx, ro->seed);
    share_props();
    for (i = 0; i < ro->stray_count; i++)
    {
        world_drop_log(&g_app.sim, ro->strays[i][0], ro->strays[i][1], ro->strays[i][2]);
    }
    g_app.sim.tune = tune;
    g_app.sim.view_force = ro->view;
    // No scheduled visits unless asked for with due=<seconds>, and the dogs only with dogs=<seconds>.
    g_app.sim.next_visit = (ro->due >= 0.0) ? ro->due : 1e12;
    g_app.sim.next_dogs = 1e12;
    update_view();
    renderer_fire_reset(&g_app.gfx);
}

/* Advance the offline world to time t, running the fire simulation for the last stretch. */
static void offline_advance_to(const render_options* ro, double t, offline_flags* done)
{
    double gpu_from = t - RENDER_GPU_SECONDS;
    int count = 0;

    while (g_app.sim.time + 0.5 * WORLD_DT < t)
    {
        if (!done->visited && ro->visit >= 0.0 && g_app.sim.time >= ro->visit)
        {
            world_summon(&g_app.sim, ro->who, ro->gag, ro->side);
            done->visited = true;
        }
        if (!done->dogs_called && ro->dogs >= 0.0 && g_app.sim.time >= ro->dogs)
        {
            world_call_dogs(&g_app.sim, ro->breeds[0], ro->breeds[1]);
            done->dogs_called = true;
        }
        if (ro->meteor >= 0.0 && g_app.sim.time <= ro->meteor && g_app.sim.time + WORLD_DT > ro->meteor)
        {
            world_shooting_star(&g_app.sim);
        }
        tick(g_app.sim.time >= gpu_from);
        count++;
        if ((count % 240) == 0)
        {
            renderer_wait_idle(&g_app.gfx);
        }
    }
    renderer_fire_lights(&g_app.gfx);
}

static int run_render(const launch_args* a)
{
    render_output* o = &g_app.outputs[0];
    render_options ro;
    unsigned char* pixels = nullptr;
    offline_flags done = {};
    int exit_code = 1;

    if (renderer_init(&g_app.gfx))
    {
        // A still must show the visitor on the frame asked for.
        g_app.gfx.avatar_blocking = true;
        default_render_options(&ro);
        {
            fire_tuning tune;
            fire_tuning_defaults(&tune);
            parse_keys(a, &ro, &tune);
        }
        if (output_init_offscreen(&g_app.gfx, o, a->width, a->height, ro.scale))
        {
            g_app.output_count = 1;
            start_offline(a, &ro);
            offline_advance_to(&ro, a->seconds, &done);
            if (ro.dump)
            {
                wchar_t raw[MAX_PATH];
                swprintf_s(raw, L"%s.fire", a->path);
                renderer_fire_dump(&g_app.gfx, raw);
            }
            draw_output(o, 1.0f);
            renderer_wait_idle(&g_app.gfx);
            pixels = (unsigned char*)malloc((size_t)a->width * a->height * 4);
            if (pixels != nullptr && output_read_pixels(&g_app.gfx, o, pixels) &&
                write_png(a->path, a->width, a->height, pixels, a->width * 4))
            {
                exit_code = 0;
            }
            free(pixels);
        }
    }
    destroy_outputs();
    return exit_code;
}

static int run_sheet(const launch_args* a)
{
    render_output* o = &g_app.outputs[0];
    render_options ro;
    unsigned char* tile = nullptr;
    unsigned char* sheet = nullptr;
    UINT sw = a->width * (UINT)a->cols;
    UINT sh = a->height * (UINT)a->rows;
    offline_flags done = {};
    bool ok = true;
    int exit_code = 1;
    int k;
    UINT y;

    if (renderer_init(&g_app.gfx))
    {
        g_app.gfx.avatar_blocking = true;
        default_render_options(&ro);
        {
            fire_tuning tune;
            fire_tuning_defaults(&tune);
            parse_keys(a, &ro, &tune);
        }
        tile = (unsigned char*)malloc((size_t)a->width * a->height * 4);
        sheet = (unsigned char*)calloc((size_t)sw * sh, 4);
        if (tile != nullptr && sheet != nullptr && output_init_offscreen(&g_app.gfx, o, a->width, a->height, ro.scale))
        {
            g_app.output_count = 1;
            start_offline(a, &ro);
            for (k = 0; ok && k < a->cols * a->rows; k++)
            {
                int cx = k % a->cols;
                int cy = k / a->cols;
                offline_advance_to(&ro, a->seconds + a->step * k, &done);
                draw_output(o, 1.0f);
                renderer_wait_idle(&g_app.gfx);
                ok = output_read_pixels(&g_app.gfx, o, tile);
                for (y = 0; ok && y < a->height; y++)
                {
                    memcpy(sheet + (((size_t)cy * a->height + y) * sw + (size_t)cx * a->width) * 4,
                           tile + (size_t)y * a->width * 4, (size_t)a->width * 4);
                }
            }
            if (ok && write_png(a->path, sw, sh, sheet, sw * 4))
            {
                exit_code = 0;
            }
        }
        free(tile);
        free(sheet);
    }
    destroy_outputs();
    return exit_code;
}

static int run_bench(const launch_args* a)
{
    render_output* o = &g_app.outputs[0];
    render_options ro;
    FILE* f = nullptr;
    double begin;
    double total;
    double worst = 0.0;
    int worst_at = 0;
    offline_flags done = {};
    int i;
    int exit_code = 1;

    if (renderer_init(&g_app.gfx))
    {
        default_render_options(&ro);
        {
            fire_tuning tune;
            fire_tuning_defaults(&tune);
            parse_keys(a, &ro, &tune);
        }
        if (output_init_offscreen(&g_app.gfx, o, a->width, a->height, ro.scale))
        {
            g_app.output_count = 1;
            start_offline(a, &ro);
            // A visit by default (after start_offline, which re-reads the
            // keys), unless the dogs were asked for: a visitor sends them off.
            if (ro.visit < 0.0 && ro.due < 0.0 && ro.dogs < 0.0)
            {
                ro.visit = 0.0;
            }
            // Bring a visitor into view, then time whole frames: two world
            // ticks and fire steps (60 fps) plus the drawing.
            offline_advance_to(&ro, (ro.dogs >= 0.0) ? ro.dogs + 25.0 : 7.0, &done);
            // The visitor's model loads in the background meanwhile: the
            // slowest of these frames shows whether that stalls anything.
            // Frame 0 is left out: the first frame drawn at all warms up
            // the whole scene, visitor or not.
            for (i = 0; i < 60; i++)
            {
                begin = now_seconds();
                tick(true);
                tick(true);
                renderer_fire_lights(&g_app.gfx);
                draw_output(o, 1.0f);
                renderer_wait_idle(&g_app.gfx);
                if (i > 0 && now_seconds() - begin > worst)
                {
                    worst = now_seconds() - begin;
                    worst_at = i;
                }
            }
            // Time with the visitor drawn, however long the load took.
            avatar_renderer_wait(&g_app.gfx);
            for (i = 0; i < 5; i++)
            {
                tick(true);
                tick(true);
                renderer_fire_lights(&g_app.gfx);
                draw_output(o, 1.0f);
                renderer_wait_idle(&g_app.gfx);
            }
            begin = now_seconds();
            for (i = 0; i < a->frames; i++)
            {
                tick(true);
                tick(true);
                renderer_fire_lights(&g_app.gfx);
                draw_output(o, 1.0f);
                if ((i % 30) == 29)
                {
                    renderer_wait_idle(&g_app.gfx);
                }
            }
            renderer_wait_idle(&g_app.gfx);
            total = now_seconds() - begin;

            // Then a shorter run with timestamps around each pass, kept
            // apart so the queries cannot slow the figure above.
            if (renderer_timing_start(&g_app.gfx))
            {
                for (i = 0; i < 120; i++)
                {
                    renderer_timing_frame_begin(&g_app.gfx);
                    tick(true);
                    tick(true);
                    renderer_fire_lights(&g_app.gfx);
                    draw_output(o, 1.0f);
                    renderer_timing_frame_end(&g_app.gfx);
                }
                renderer_timing_finish(&g_app.gfx);
            }

            if (_wfopen_s(&f, a->path, L"w") == 0 && f != nullptr)
            {
                fprintf(f, "output %ux%u, scene %ux%u, %d frames, %.3f ms/frame, %.1f fps, worst of frames 1-59 %.1f ms (frame %d), visitor %s, room loaded in %.0f ms (%d missing), props in %.0f ms (%d missing)\n",
                        o->width, o->height, o->scene.width, o->scene.height, a->frames,
                        total * 1000.0 / a->frames, a->frames / total, worst * 1000.0, worst_at,
                        g_app.sim.vis.active ? "in view" : "gone",
                        g_app.gfx.room_load_ms, g_app.gfx.room_missing, g_app.gfx.props_load_ms,
                        g_app.gfx.props_missing);
                if (g_app.gfx.timing.samples > 0)
                {
                    const double* ms = g_app.gfx.timing.sum_ms;
                    double n = (double)g_app.gfx.timing.samples;
                    fprintf(f, "GPU per frame over %d frames: fire, and any wait for the CPU %.3f, scene %.3f, props %.3f, visitor and sparks %.3f, bloom and composite %.3f ms\n",
                            g_app.gfx.timing.samples, ms[0] / n, ms[1] / n, ms[2] / n, ms[3] / n, ms[4] / n);
                }
                fclose(f);
                exit_code = 0;
            }
        }
    }
    destroy_outputs();
    return exit_code;
}

// ------------------------------------------------------------- settings UI

static void combo_fill(HWND dlg, int id, const combo_item* items, int count, int current)
{
    HWND combo = GetDlgItem(dlg, id);
    int selected = 0;
    int i;

    for (i = 0; i < count; i++)
    {
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)items[i].label);
        if (items[i].value == current)
        {
            selected = i;
        }
    }
    SendMessageW(combo, CB_SETCURSEL, (WPARAM)selected, 0);
}

static int combo_value(HWND dlg, int id, const combo_item* items, int count, int fallback)
{
    LRESULT sel = SendDlgItemMessageW(dlg, id, CB_GETCURSEL, 0, 0);
    int value = fallback;

    if (sel >= 0 && sel < count)
    {
        value = items[sel].value;
    }
    return value;
}

static INT_PTR CALLBACK config_dialog_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM)
{
    settings* s = &g_app.cfg;
    INT_PTR handled = FALSE;

    switch (msg)
    {
        case WM_INITDIALOG:
            combo_fill(dlg, IDC_QUALITY, QUALITY_ITEMS, ARRAYSIZE(QUALITY_ITEMS), s->quality);
            combo_fill(dlg, IDC_FPS, FPS_ITEMS, ARRAYSIZE(FPS_ITEMS), s->fps_cap);
            combo_fill(dlg, IDC_VISITS, VISIT_ITEMS, ARRAYSIZE(VISIT_ITEMS), s->visit_minutes);
            combo_fill(dlg, IDC_DAY, DAY_ITEMS, ARRAYSIZE(DAY_ITEMS), s->day_minutes);
            CheckDlgButton(dlg, IDC_CHEEKY, s->cheeky ? BST_CHECKED : BST_UNCHECKED);
            handled = TRUE;
            break;

        case WM_COMMAND:
            if (LOWORD(wp) == IDOK)
            {
                s->quality = combo_value(dlg, IDC_QUALITY, QUALITY_ITEMS, ARRAYSIZE(QUALITY_ITEMS), s->quality);
                s->fps_cap = combo_value(dlg, IDC_FPS, FPS_ITEMS, ARRAYSIZE(FPS_ITEMS), s->fps_cap);
                s->visit_minutes = combo_value(dlg, IDC_VISITS, VISIT_ITEMS, ARRAYSIZE(VISIT_ITEMS), s->visit_minutes);
                s->day_minutes = combo_value(dlg, IDC_DAY, DAY_ITEMS, ARRAYSIZE(DAY_ITEMS), s->day_minutes);
                s->cheeky = (IsDlgButtonChecked(dlg, IDC_CHEEKY) == BST_CHECKED) ? 1 : 0;
                settings_save(s);
                EndDialog(dlg, IDOK);
                handled = TRUE;
            }
            else if (LOWORD(wp) == IDCANCEL)
            {
                EndDialog(dlg, IDCANCEL);
                handled = TRUE;
            }
            break;

        default:
            break;
    }
    return handled;
}

static int run_config(HINSTANCE instance, HWND parent)
{
    INITCOMMONCONTROLSEX icc = {};

    // The standard controls in their themed (comctl32 v6) versions.
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);
    DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_CONFIG), parent, config_dialog_proc, 0);
    return 0;
}

// --------------------------------------------------------------------- entry

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    static launch_args args;
    wchar_t** argv;
    int argc = 0;
    int exit_code = 0;

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    parse_args((argv != nullptr) ? argc : 0, argv, &args);
    settings_load(&g_app.cfg);
    g_app.mode = args.mode;

    switch (args.mode)
    {
        case MODE_SAVER:
            exit_code = run_saver(instance);
            break;

        case MODE_PREVIEW:
            exit_code = run_preview(instance, args.parent);
            break;

        case MODE_APP:
            exit_code = run_app(instance);
            break;

        case MODE_RENDER:
            exit_code = run_render(&args);
            break;

        case MODE_SHEET:
            exit_code = run_sheet(&args);
            break;

        case MODE_BENCH:
            exit_code = run_bench(&args);
            break;

        case MODE_CONFIG:
        default:
            exit_code = run_config(instance, args.parent);
            break;
    }

    if (argv != nullptr)
    {
        LocalFree(argv);
    }
    return exit_code;
}
