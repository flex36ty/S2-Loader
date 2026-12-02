// SPDX-License-Identifier: MIT
// A game that crashes as it starts is started another way the next time, one change at a time, and the way that gets furthest is
// kept (the launcher's "Auto recovery" setting of the game; on unless turned off). What happened is kept in a file of the game's,
// which the launcher's page of the game shows in words. recover.c does the reading and writing; what is decided is here, and is
// tried on a PC (build/mk180test.py).
#pragma once
#include <stdbool.h>
#include <stdint.h>

// The ways. None of them is written into the player's own settings: they hold for the run only.
typedef enum { WAY_OWN, WAY_NO_THREAD, WAY_PLAIN, WAY_NVN, WAY_MEMORY, WAY_GRAPHICS, WAY_COUNT } RecoverWay;
// How a run ended. (Unknown: the console couldn't be asked. Closed: by the player, or the console was turned off.)
typedef enum { END_NONE, END_WELL, END_CLOSED, END_UNKNOWN, END_FAULT, END_ABORT, END_FROZE, END_COUNT } RecoverEnd;
enum { RECOVER_HEALTHY = 300, RECOVER_OWN_TRIES = 2 };  // (seconds after which a crash says nothing of how it was started)

typedef struct {
    uint32_t settings;            // the player's own settings, as a number: when they change, all this begins anew
    uint32_t way, crashes;        // the way the last run was started, and how many crashes in a row it had
    uint32_t tried;               // a bit for each way that crashed
    uint32_t far_way, far_secs;   // the way that went on for longest before it crashed, and for how long
    uint32_t settled;             // every way was tried, or one held: it stays
    uint32_t end, secs, pictures, reason, where, missing, running;  // the last run's
} Recover;
// what there is to change: whether the drawing thread is on, whether the graphics are the port's own, whether it is a Switch game's
typedef struct {
    bool thread, native, switch1, plain;
} RecoverCan;

static inline bool recover_can(uint32_t way, RecoverCan can) {
    switch (way) {
    case WAY_OWN: return true;
    case WAY_NO_THREAD: return can.native && can.thread;
    case WAY_PLAIN: return can.native && can.switch1 && !can.plain;
    case WAY_NVN: return can.native && can.switch1;
    case WAY_MEMORY: return can.switch1;
    case WAY_GRAPHICS: return can.switch1;
    default: return false;
    }
}
// The way the next run is started, from how the last one ended (r has it: end, secs, pictures).
static inline uint32_t recover_next(Recover *r, RecoverCan can, uint32_t settings) {
    if (r->settings != settings) {
        const Recover none = {.settings = settings};
        *r = none;
        return WAY_OWN;
    }
    if (r->way >= WAY_COUNT || !recover_can(r->way, can)) r->way = WAY_OWN;
    const bool crashed = r->end == END_FAULT || r->end == END_ABORT || r->end == END_FROZE;
    if (r->secs >= RECOVER_HEALTHY) {  // (it got well under way: however it ended, this way of starting it works)
        r->crashes = 0, r->settled = 1;
        return r->way;
    }
    if (!crashed) return r->way;  // (closed, or not known: nothing is learned)
    if (r->secs >= r->far_secs || !r->tried) r->far_secs = r->secs, r->far_way = r->way;
    r->crashes++;
    if (r->settled) return r->way;
    if (r->way == WAY_OWN && r->crashes < RECOVER_OWN_TRIES) return WAY_OWN;  // (once may be chance)
    r->tried |= 1u << r->way;
    // (A game that ended itself, or drew nothing, stopped at something it asked as it started; another stopped in the drawing.)
    // (The other graphics first: Eden's answer the game's own driver, and that is the likeliest to get a game going at all.)
    static const uint8_t asked[] = {WAY_GRAPHICS, WAY_MEMORY, WAY_NO_THREAD, WAY_PLAIN, WAY_NVN}, drawn[] = {WAY_GRAPHICS, WAY_NO_THREAD, WAY_PLAIN, WAY_MEMORY, WAY_NVN};
    const uint8_t *order = r->end == END_ABORT || !r->pictures ? asked : drawn;
    for (unsigned k = 0; k < sizeof asked; k++)
        if (!(r->tried >> order[k] & 1) && recover_can(order[k], can)) {
            r->way = order[k], r->crashes = 0;
            return r->way;
        }
    r->settled = 1, r->way = r->far_way, r->crashes = 0;  // (all tried: the one that went furthest)
    if (!recover_can(r->way, can)) r->way = WAY_OWN;
    return r->way;
}
// With the setting off nothing is tried, but the crashes are counted all the same: the launcher asks before a game that keeps crashing.
static inline void recover_count(Recover *r, uint32_t settings) {
    const bool crashed = r->end == END_FAULT || r->end == END_ABORT || r->end == END_FROZE;
    if (r->settings != settings) {
        const Recover none = {.settings = settings};
        *r = none;
    } else if (r->secs >= RECOVER_HEALTHY) r->crashes = 0;
    else if (crashed) r->crashes++;
    r->way = WAY_OWN;
}
// Whether to ask before starting: it crashed twice or more as it was started (the last time may have been closed: what is known of it is
// that it left no word), and nothing else is going to be tried by itself.
static inline bool recover_ask(const Recover *r, bool on) {
    const bool again = r->secs < RECOVER_HEALTHY && (r->running || r->end == END_ABORT || r->end == END_FROZE || r->end == END_FAULT);
    return again && r->crashes + 1 >= 2 && (!on || r->settled);
}
const char *recover_way_name(uint32_t way);
bool recover_load(uint64_t title_id, Recover *r);
