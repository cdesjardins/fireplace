/*
 * User settings, stored under HKEY_CURRENT_USER\Software\Fireplace.
 */
#pragma once

struct settings
{
    int quality;        // render scale in percent of the screen resolution
    int fps_cap;        // 0 = run at the monitor refresh rate
    int visit_minutes;  // mean time between visitors
    int cheeky;         // 0 = family friendly, 1 = rude gags and underwear allowed
    int day_minutes;    // length of a day and its night; 0 = 24 hours, with the clock
};

void settings_defaults(settings* s);
void settings_load(settings* s);
void settings_save(const settings* s);
