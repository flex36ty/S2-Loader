// SPDX-License-Identifier: MIT
#if defined(NX2_LAUNCHER) || defined(NX2_BUILT_NUP) || defined(NX2_PORT_TITLE_ID)
#include <errno.h>
#include <stdio.h>
#include "nupbuilt.h"
#include "nupsettings.h"

#define SETTINGS_DIR NX2_SETTINGS
#define PARALLEL_KEY "parallel-loading"
#define AUDIO_KEY "audio-output"
enum { SETTING_PATH_SIZE = sizeof(SETTINGS_DIR "/" PARALLEL_KEY ".0123456789abcdef") };

static FILE *open_setting(const char *key, uint64_t title_id, const char *mode) {
    char path[SETTING_PATH_SIZE];
    snprintf(path, sizeof path, SETTINGS_DIR "/%s.%016llx", key, (unsigned long long)title_id);
    return fopen(path, mode);
}

static int read_value(FILE *f, int minimum, int maximum, int fallback) {
    if (!f) return fallback;
    const int value = fgetc(f) - '0';
    const bool valid = value >= minimum && value <= maximum && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    return valid ? value : fallback;
}

unsigned nup_parallel_load(uint64_t title_id) {
    if (!title_id) return NUP_PARALLEL_DEFAULT;
    FILE *f = open_setting(PARALLEL_KEY, title_id, "rb");
    // The previous setting applied only to Mario Kart, so it can seed only that title.
    if (!f && errno == ENOENT && title_id == NX2_MKW_TITLE_ID) f = fopen(SETTINGS_DIR "/" PARALLEL_KEY, "rb");
    return (unsigned)read_value(f, NUP_PARALLEL_MIN, NUP_PARALLEL_MAX, NUP_PARALLEL_DEFAULT);
}

NupAudioMode nup_audio_load(uint64_t title_id) {
    if (!title_id) return NUP_AUDIO_AUTO;
    return (NupAudioMode)read_value(open_setting(AUDIO_KEY, title_id, "rb"), 0, NUP_AUDIO_MODE_COUNT - 1, NUP_AUDIO_AUTO);
}

unsigned nup_parallel_next(unsigned limit, int by) {
    static const unsigned choices[4] = {2, 4, 6, 16};
    if (by > 0) {
        for (int k = 0; k < 4; k++)
            if (choices[k] > limit) return choices[k];
    } else
        for (int k = 3; k >= 0; k--)
            if (choices[k] < limit) return choices[k];
    return limit;
}
NupGraphicsMode nup_graphics_load(uint64_t title_id) {
    if (!title_id) return NUP_GRAPHICS_AUTO;
    return (NupGraphicsMode)read_value(open_setting("graphics", title_id, "rb"), 0, NUP_GRAPHICS_MODE_COUNT - 1, NUP_GRAPHICS_AUTO);
}
const char *nup_graphics_name(NupGraphicsMode mode) {
    static const char *const names[NUP_GRAPHICS_MODE_COUNT] = {"Auto", "Eden", "Native"};
    return names[mode];
}
static const char *const diag_keys[NUP_DIAG_COUNT] = {"frame-capture", "screenshots", "target-dumps", "freeze-report", "crash-log", "gl-shader-cache", "draw-thread", "fps-60", "plain-buffers", "auto-recovery", "res-720", "high-clocks", "late-builds", "prepare-game", "early-textures", "api-report", "dynamic-res"};
bool nup_diag_load(uint64_t title_id, int which) {
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    // (the way this run is started, after a crash: recover.h)
    extern uint32_t nx2_recover_way(void);
    const uint32_t way = nx2_recover_way();
    if (way == 1 && which == NUP_DIAG_DRAWTHREAD) return false;
    if (way == 2 && which == NUP_DIAG_PLAIN) return true;
#endif
    return title_id && which >= 0 && which < NUP_DIAG_COUNT && read_value(open_setting(diag_keys[which], title_id, "rb"), 0, 1, which == NUP_DIAG_AUTO) == 1;
}
const char *nup_diag_name(int which) {
    static const char *const names[NUP_DIAG_COUNT] = {"Frame capture", "Screenshots", "Target dumps", "Freeze report", "Crash log", "Shader cache", "Drawing thread", "60 fps", "Plain buffers", "Auto recovery", "Console profile", "High clocks", "Background builds", "Prepare game", "Textures ahead", "API report", "Dynamic resolution"};
    return which >= 0 && which < NUP_DIAG_COUNT ? names[which] : "";
}

bool nup_audio_native(uint64_t title_id, NupAudioMode mode) {
    // (a Switch game, whose number begins 01: native AudioOut unless "Compatibility" is chosen. Left to compatibility, one
    // that plays through an audio output was silent until its setting was changed by hand; asked for, 2026-11-28)
    return mode == NUP_AUDIO_NATIVE || (mode == NUP_AUDIO_AUTO && (title_id == NX2_POKOPIA_TITLE_ID || (title_id >> 56) == 0x01));
}

const char *nup_audio_name(NupAudioMode mode) {
    static const char *const names[NUP_AUDIO_MODE_COUNT] = {"Auto", "Native AudioOut", "Compatibility"};
    return names[mode];
}

#ifdef NX2_LAUNCHER
#include <sys/stat.h>

static bool save_value(const char *key, uint64_t title_id, int value) {
    mkdir(SETTINGS_DIR, 0777);
    FILE *f = open_setting(key, title_id, "wb");
    if (!f) return false;
    const bool written = fputc('0' + value, f) != EOF;
    return fclose(f) == 0 && written;
}

bool nup_parallel_save(uint64_t title_id, unsigned limit) {
    return title_id && limit >= NUP_PARALLEL_MIN && limit <= NUP_PARALLEL_MAX &&
           save_value(PARALLEL_KEY, title_id, (int)limit);
}

bool nup_graphics_save(uint64_t title_id, NupGraphicsMode mode) {
    return title_id && (unsigned)mode < NUP_GRAPHICS_MODE_COUNT && save_value("graphics", title_id, mode);
}
bool nup_diag_save(uint64_t title_id, int which, bool on) {
    return title_id && which >= 0 && which < NUP_DIAG_COUNT && save_value(diag_keys[which], title_id, on ? 1 : 0);
}

bool nup_audio_save(uint64_t title_id, NupAudioMode mode) {
    return title_id && (unsigned)mode < NUP_AUDIO_MODE_COUNT && save_value(AUDIO_KEY, title_id, mode);
}
#endif
#endif
