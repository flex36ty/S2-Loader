// Whether a game is about to run the console out of graphics memory (nvn2.c asks once a picture): what can be let go is, and if
// that isn't enough the port closes the game, its log written and a word on the screen, before the console goes down with it.
// Two signs: how much the driver says is left, where it says so, and OpenGL's own "out of memory". One refusal alone closes
// nothing: a game may ask for something large once and go on without. Nothing of the system's is used here (build/memguard_test.c).
#pragma once
#include <stdint.h>
enum { MEM_FINE = 0, MEM_FREE = 1, MEM_CLOSE = 2 };
enum { MEM_LOW_MB = 450, MEM_LAST_MB = 160, MEM_WINDOW = 600, MEM_PICTURES = 6 };
typedef struct {
    uint32_t start_mb;    // what the driver said was left at the first look; 0: it says nothing that can be gone by
    uint32_t looked;      // looks so far
    uint32_t first, hits; // refusals: the picture of the first in the window, in how many pictures there was one
    uint32_t last_free;   // the picture things were last let go in
    uint32_t low;         // looks in a row with almost nothing left
    int why;              // (of MEM_CLOSE: 1 almost nothing left, 2 refused again and again)
} MemGuard;
// `picture`: its number. `left_mb`: what the driver says is left (0: it doesn't). `refused`: how often OpenGL said "out of memory" since the last look.
static int memguard_look(MemGuard *g, uint32_t picture, uint32_t left_mb, uint32_t refused) {
    if (!g->looked++) g->start_mb = left_mb > 2 * MEM_LOW_MB ? left_mb : 0;  // (one that begins so low isn't telling what is meant)
    int want = MEM_FINE;
    if (refused) {
        if (!g->hits || picture - g->first > MEM_WINDOW) g->first = picture, g->hits = 0;
        g->hits++;
        want = MEM_FREE;
        if (g->hits >= MEM_PICTURES) {
            g->why = 2;
            return MEM_CLOSE;
        }
    }
    if (g->start_mb && left_mb) {
        g->low = left_mb < MEM_LAST_MB ? g->low + 1 : 0;
        if (g->low >= 3) {
            g->why = 1;
            return MEM_CLOSE;
        }
        if (left_mb < MEM_LOW_MB) want = MEM_FREE;
    }
    if (want == MEM_FREE && g->last_free && picture - g->last_free < 10) want = MEM_FINE;  // (not at every picture)
    if (want == MEM_FREE) g->last_free = picture ? picture : 1;
    return want;
}
