// The pictures (or pieces of sound) of a movie::Decoder stand-in that wait for the game, and the numbers of those it holds (gl2.c).
// Nothing of the system's is used, so that it can be tried on a computer (build/mvqueue_test.c).
//
// What is left is said as 0 whenever nothing can be given: a game's player asks, with its lock held, for as long as it is told
// that some remain, whatever the answer was. Told "none, 1 remains" while it held all four, Silksong's asked 160 million
// times in five seconds and never let the lock go (its code at main+1a77000; 2026-11-29).
// A video whose pictures are sent out of their order (H.264 with B pictures) is given in the order of its times, as a decoder
// gives it: `window` is how many are to wait before the earliest is given; 0: as they come. A piece with the flag of the
// video's end (4) is given last, and with it there the rest no longer wait.
#pragma once
#include <stdint.h>
#include <string.h>
enum { MVQ_ROOM = 16, MVQ_HELD = 64, MVQ_HELD_FEW = 4, MVQ_END = 4 };
typedef struct {
    int count, window;
    int held;  // how many the game may hold at once (0: four). What it holds is how far ahead of what it shows it can read: with few, the
               // sound that lies in the file behind the next picture ran dry, and nothing was shown (Animal Crossing's first video).
    int64_t time[MVQ_ROOM];
    uint32_t flags[MVQ_ROOM];
    uint8_t out[MVQ_HELD];
    int64_t out_time[MVQ_HELD];
} MvQueue;
static int mvq_limit(const MvQueue *q) { return q->window ? q->window + 3 : 3; }
static int mvq_full(const MvQueue *q) { return q->count >= mvq_limit(q); }
static void mvq_clear(MvQueue *q) {
    q->count = 0;
    memset(q->out, 0, sizeof q->out);
}
static void mvq_put(MvQueue *q, int64_t time, uint32_t flags) {
    if (q->count < MVQ_ROOM) q->time[q->count] = time, q->flags[q->count] = flags, q->count++;
}
static int mvq_ready(const MvQueue *q) {
    for (int k = 0; k < q->count; k++)
        if (q->flags[k] & MVQ_END) return q->count;
    return q->window ? (q->count >= q->window ? q->count - q->window + 1 : 0) : q->count;
}
// the number given, or -1: none is ready, -2: the game holds all there are
static int mvq_take(MvQueue *q, int64_t *time, uint32_t *flags, int *remaining) {
    int number = -1, at = 0;
    if (remaining) *remaining = 0;
    if (!mvq_ready(q)) return -1;
    for (int k = 0; k < (q->held > 0 && q->held <= MVQ_HELD ? q->held : MVQ_HELD_FEW) && number < 0; k++)
        if (!q->out[k]) number = k;
    if (number < 0) return -2;
    for (int k = 1; k < q->count && q->window; k++) {
        const int end_k = (q->flags[k] & MVQ_END) != 0, end_at = (q->flags[at] & MVQ_END) != 0;
        if (end_k != end_at ? end_at : q->time[k] < q->time[at]) at = k;
    }
    q->out[number] = 1, q->out_time[number] = q->time[at];
    if (time) *time = q->time[at];
    if (flags) *flags = q->flags[at];
    q->count--;
    memmove(q->time + at, q->time + at + 1, sizeof q->time[0] * (size_t)(q->count - at));
    memmove(q->flags + at, q->flags + at + 1, sizeof q->flags[0] * (size_t)(q->count - at));
    if (remaining) *remaining = mvq_ready(q);
    return number;
}
static void mvq_release(MvQueue *q, int number) {
    if (number >= 0 && number < MVQ_HELD) q->out[number] = 0;
}
