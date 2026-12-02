// SPDX-License-Identifier: MIT
// See recover.h: how a game's last run ended, and how the next one is started.
#if defined(__SWITCH2__) && (defined(NX2_LAUNCHER) || defined(NX2_BUILT_NUP))
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>
#include "recover.h"
#include "nx2.h"

#define RECOVER_PATH NX2_SETTINGS "/recover.%016llx"
enum { RECOVER_WORDS = sizeof(Recover) / 4, RECOVER_MAGIC = 0x3152584E };
static u32 sum_of_words(const u32 *w, u32 n) {
    u32 h = 0x811C9DC5;
    for (u32 k = 0; k < n; k++) h = (h ^ w[k]) * 0x01000193;
    return h;
}
bool recover_load(uint64_t title_id, Recover *r) {
    memset(r, 0, sizeof *r);
    char path[96];
    snprintf(path, sizeof path, RECOVER_PATH, (unsigned long long)title_id);
    FILE *f = title_id ? fopen(path, "rb") : NULL;
    if (!f) return false;
    u32 w[2 + RECOVER_WORDS];
    const bool whole = fread(w, 4, 2 + RECOVER_WORDS, f) == 2 + RECOVER_WORDS && w[0] == RECOVER_MAGIC && w[1] == sum_of_words(w + 2, RECOVER_WORDS);
    fclose(f);
    if (whole) memcpy(r, w + 2, sizeof *r);
    return whole;
}
const char *recover_way_name(uint32_t way) {
    static const char *const names[WAY_COUNT] = {"your own settings", "the drawing thread off", "plain buffers", "another NVN version", "more memory said to be in use", "the other graphics"};
    return way < WAY_COUNT ? names[way] : "";
}
#endif

#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
#include <errno.h>
#include "nupbuilt.h"
#include "nupsettings.h"
void nx2_log(const char *fmt, ...);
extern u32 nx2_nvn_pictures(void) __attribute__((weak));

static Recover now;
static int on;        // (the setting of the game)
static u32 way;       // the way this run is started
static volatile u32 abort_reason, abort_where, abort_said, missing, stop;
static Thread beat;
static Mutex writing;

static void recover_save(void) {
    char path[96];
    snprintf(path, sizeof path, RECOVER_PATH, (unsigned long long)nx2_built_config.title_id);
    u32 w[2 + RECOVER_WORDS];
    mutexLock(&writing);
    memcpy(w + 2, &now, sizeof now);
    w[0] = RECOVER_MAGIC, w[1] = sum_of_words(w + 2, RECOVER_WORDS);
    FILE *f = fopen(path, "wb");
    if (f) fwrite(w, 4, 2 + RECOVER_WORDS, f), fclose(f);
    mutexUnlock(&writing);
}
u32 nx2_recover_way(void) { return way; }
void nx2_recover_missing(void) { __atomic_fetch_add(&missing, 1, __ATOMIC_RELAXED); }
// (called by a thread of the game's as its SDK ends it: only system calls here. What is written, the thread below writes.)
void nx2_recover_abort(u32 reason, u64 where) {
    abort_reason = reason, abort_where = (u32)where;
    __atomic_store_n(&abort_said, 1, __ATOMIC_RELEASE);
    for (int k = 0; k < 40 && __atomic_load_n(&abort_said, __ATOMIC_ACQUIRE) == 1; k++) svcSleepThread(20000000);
}
// (the log and crash.txt are written: the program may be closed. Back when it was asked for, or in two seconds.)
void nx2_recover_close(void) {
    u32 saved = 2;
    if (!__atomic_compare_exchange_n(&abort_said, &saved, 3, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    for (int k = 0; k < 100 && __atomic_load_n(&abort_said, __ATOMIC_ACQUIRE) != 4; k++) svcSleepThread(20000000);
}
static void beat_main(void *unused) {
    (void)unused;
    const u64 began = armGetSystemTick();
    u32 said = 0, pictures = 0;
    u64 moved = began;
    for (;;) {
        svcSleepThread(100000000);
        const u64 tick = armGetSystemTick();
        const u32 secs = (u32)(armTicksToNs(tick - began) / 1000000000ull), shown = nx2_nvn_pictures ? nx2_nvn_pictures() : 0;
        if (shown != pictures) pictures = shown, moved = tick;
        now.secs = secs, now.pictures = shown, now.missing = missing;
        if (stop) return;
        if (__atomic_load_n(&abort_said, __ATOMIC_ACQUIRE) == 1) {
            now.end = END_ABORT, now.reason = abort_reason, now.where = abort_where, now.running = 0;
            recover_save();
            __atomic_store_n(&abort_said, 2, __ATOMIC_RELEASE);
            // (The system is asked to close the program, as from the HOME menu, once the log and crash.txt are written: ended by itself it
            // is shown as an error. By this thread, one of the host's: the game's is in the middle of ending.)
            for (int k = 0; k < 400 && __atomic_load_n(&abort_said, __ATOMIC_ACQUIRE) != 3; k++) svcSleepThread(10000000);
            extern void nx2_menu_quit(void);
            nx2_menu_quit();
            __atomic_store_n(&abort_said, 4, __ATOMIC_RELEASE);
            return;
        }
        // (No picture for a minute, after some: it stands still. Taken back if it goes on.)
        const u32 froze = shown && armTicksToNs(tick - moved) > 60000000000ull ? END_FROZE : END_NONE;
        // (written at 2, 5, 10, 20, 40, 60 seconds and each minute: that is what is known of how far it got when it crashes)
        static const u32 at[] = {2, 5, 10, 20, 40, 60};
        const u32 step = secs >= 60 ? 5 + secs / 60 : secs >= 40 ? 5 : secs >= 20 ? 4 : secs >= 10 ? 3 : secs >= at[1] ? 2 : secs >= at[0] ? 1 : 0;
        if ((step != said && secs <= 600) || froze != now.end || (shown && !(said >> 16 & 1))) {
            said = step | (shown ? 1u << 16 : 0), now.end = froze;
            recover_save();
        }
        if (secs <= 600 && (said & 0xFFFF) != step) said = step | (said & 1u << 16);
    }
}
// Before anything else is asked of the settings. `ended`: how the run before this one ended, as the log's start found it.
void nx2_recover_start(u32 ended) {
    const u64 title = nx2_built_config.title_id;
    if (!title || !NX2_SWITCH1_CODE) return;
    const bool thread = nup_diag_load(title, NUP_DIAG_DRAWTHREAD), plain = nup_diag_load(title, NUP_DIAG_PLAIN);
    const NupGraphicsMode graphics = nup_graphics_load(title);
    FILE *noeden = graphics == NUP_GRAPHICS_AUTO ? fopen(nx2_at("noeden"), "rb") : NULL;
    const bool native = graphics == NUP_GRAPHICS_NATIVE || noeden;
    if (noeden) fclose(noeden);
    on = nup_diag_load(title, NUP_DIAG_AUTO);
    mkdir(NX2_SETTINGS, 0777);
    const bool had = recover_load(title, &now);
    const u32 settings = 0x100u | (u32)thread | (u32)plain << 1 | (u32)graphics << 2 | (u32)native << 5;  // (not whether it is on: turning it on or off leaves the count)
    // (what the run itself left says more than what the log's start found: an abort, and a standstill the player closed)
    if (had && now.running) now.end = now.end == END_FROZE && ended != END_FAULT && ended != END_WELL ? END_FROZE : ended;
    const u32 before = now.way, end = now.end, secs = now.secs;
    const RecoverCan can = {.thread = thread, .native = native, .switch1 = true, .plain = plain};
    way = on ? recover_next(&now, can, settings) : WAY_OWN;
    if (!on) recover_count(&now, settings);
    static const char *const ends[END_COUNT] = {"no run before", "well", "closed", "not known", "a fault", "the game ended itself", "it stood still"};
    nx2_log("[recover] the run before: %s, after %u s (%s); this one is started with %s%s\n", ends[end < END_COUNT ? end : 0], (u64)secs, recover_way_name(before), recover_way_name(way),
            on ? "" : " (Auto recovery is off)");
    now.way = way, now.running = 1, now.end = END_NONE, now.secs = now.pictures = now.reason = now.where = now.missing = 0;
    recover_save();
    if (R_SUCCEEDED(threadCreate(&beat, beat_main, NULL, NULL, 0x8000, 0x2D, 4)) || R_SUCCEEDED(threadCreate(&beat, beat_main, NULL, NULL, 0x8000, 0x2D, -2))) threadStart(&beat);
}
// (the program goes back to where it was started from, or the player closes it: it ended well)
void nx2_recover_end(u32 how) {
    if (!now.running || now.end == END_ABORT) return;
    stop = 1;
    if (now.end != END_FROZE) now.end = how;
    now.running = 0;
    recover_save();
}
#endif
