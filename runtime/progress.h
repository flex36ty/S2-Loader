// The screen shown while a game's shaders are translated (nvn2.c): what is being done, how many, for how long and how fast, and a
// band that moves at each picture, so that it is seen to go on. How many there are in all isn't known (a game hands them over as
// it goes), so no part of a whole is shown. Drawn into plain memory, with the port's font; nothing of the system's is used, so
// that it can be looked at on a computer (build/progress_test.c). The C library's printing isn't either: this may run as the game.
#pragma once
#include <stdint.h>
#include <string.h>
enum { PROGRESS_W = 1280, PROGRESS_H = 720 };
typedef struct {
    uint32_t made, saved, failed;  // translated in this run; kept from earlier runs; not to be translated
    uint32_t seconds, rate;        // since the first; how many a second lately
    uint32_t step;                 // how many times it has been shown
} ProgressState;
static uint32_t progress_rgb(int r, int g, int b) { return 0xFF000000u | (uint32_t)b << 16 | (uint32_t)g << 8 | (uint32_t)r; }
static void progress_rect(uint32_t *px, int x, int y, int w, int h, uint32_t c) {
    for (int j = y < 0 ? 0 : y; j < y + h && j < PROGRESS_H; j++)
        for (int i = x < 0 ? 0 : x; i < x + w && i < PROGRESS_W; i++) px[j * PROGRESS_W + i] = c;
}
static int progress_width(const uint8_t *font, int scale, const char *t) {
    int w = 0;
    for (; *t; t++)
        if ((uint8_t)*t >= 32 && (uint8_t)*t < 127) w += font[8 + (uint8_t)*t - 32] * scale;
    return w;
}
static void progress_text(uint32_t *px, const uint8_t *font, int y, int scale, uint32_t color, const char *t) {  // (in the middle)
    uint16_t m[4];
    memcpy(m, font, sizeof m);
    int x = (PROGRESS_W - progress_width(font, scale, t)) / 2;
    for (; *t; t++) {
        if ((uint8_t)*t < 32 || (uint8_t)*t >= 127) continue;
        const int g = (uint8_t)*t - 32;
        const uint8_t *mask = font + 8 + 224 + (g / 16 * m[3]) * m[0] + g % 16 * m[2];
        for (int j = 0; j < m[3] * scale; j++)
            for (int i = 0; i < m[2] * scale; i++) {
                const uint32_t a = mask[j / scale * m[0] + i / scale];
                const int at_x = x + i, at_y = y + j;
                if (!a || at_x < 0 || at_x >= PROGRESS_W || at_y < 0 || at_y >= PROGRESS_H) continue;
                uint32_t *to = &px[at_y * PROGRESS_W + at_x], out = 0xFF000000u;
                for (int k = 0; k < 24; k += 8) out |= (((color >> k & 255) * a + (*to >> k & 255) * (255 - a)) / 255) << k;
                *to = out;
            }
        x += font[8 + g] * scale;
    }
}
static char *progress_put(char *at, const char *t) {
    while (*t) *at++ = *t++;
    *at = 0;
    return at;
}
static char *progress_number(char *at, uint32_t v) {
    char d[16];
    int n = 0;
    do {
        if (n == 3 || n == 7 || n == 11) d[n++] = ',';
        d[n++] = (char)('0' + v % 10), v /= 10;
    } while (v);
    while (n) *at++ = d[--n];
    *at = 0;
    return at;
}
static void progress_draw(uint32_t *px, const uint8_t *font, const ProgressState *s) {
    const uint32_t back = progress_rgb(10, 18, 41), ink = progress_rgb(236, 240, 250), quiet = progress_rgb(150, 164, 196), track = progress_rgb(41, 56, 92), blue = progress_rgb(64, 140, 242);
    char t[160], *e;
    progress_rect(px, 0, 0, PROGRESS_W, PROGRESS_H, back);
    progress_text(px, font, 120, 2, ink, "Translating shaders");
    e = progress_number(t, s->made), progress_put(e, s->made == 1 ? " done so far" : " done so far");
    progress_text(px, font, 240, 2, blue, t);
    // the band: it moves a step at each showing
    enum { BAR_W = 720, BAR_H = 12, PART = 160 };
    const int bx = (PROGRESS_W - BAR_W) / 2, by = 344, way = BAR_W - PART, at = (int)(s->step * 40 % (uint32_t)(2 * way));
    progress_rect(px, bx, by, BAR_W, BAR_H, track);
    progress_rect(px, bx + (at < way ? at : 2 * way - at), by, PART, BAR_H, blue);
    e = t;
    if (s->seconds >= 60) e = progress_number(e, s->seconds / 60), e = progress_put(e, " min ");
    e = progress_number(e, s->seconds % 60), e = progress_put(e, " s");
    if (s->rate) e = progress_put(e, "   -   "), e = progress_number(e, s->rate), e = progress_put(e, " a second");
    progress_text(px, font, 380, 1, quiet, t);
    progress_text(px, font, 470, 1, ink, "This is needed once for each shader. Finished ones are saved to the SD card,");
    progress_text(px, font, 506, 1, ink, "so the next start is faster. It is still working while the bar moves.");
    e = t, *e = 0;
    if (s->saved) e = progress_number(e, s->saved), e = progress_put(e, " ready from before");
    if (s->failed) {
        if (s->saved) e = progress_put(e, "   -   ");
        e = progress_number(e, s->failed), e = progress_put(e, " could not be translated");
    }
    progress_text(px, font, 590, 1, quiet, t);
}
// The screen until a game's first pictures: what it has loaded so far, for how long, and whether anything moves. How much there is in all
// isn't known: the game doesn't say. (A black screen for minutes, and no telling slow from stuck: asked for, 2026-12-01.)
typedef struct {
    uint32_t shaders, translated, megabytes, seconds, still, step;  // (still: for how many seconds nothing has moved)
    int slow;  // (the crash log is on: each of its lines is waited for)
    char files[5][80];  // (the files read last, the newest first)
    uint32_t sizes[5];  // (in KB)
    int nfiles;
} LoadingState;
static char *progress_time(char *e, uint32_t seconds) {
    if (seconds >= 60) e = progress_number(e, seconds / 60), e = progress_put(e, " min ");
    e = progress_number(e, seconds % 60);
    return progress_put(e, " s");
}
static void loading_draw(uint32_t *px, const uint8_t *font, const LoadingState *s) {
    const uint32_t ink = progress_rgb(236, 240, 250), quiet = progress_rgb(150, 164, 196), track = progress_rgb(41, 56, 92), blue = progress_rgb(64, 140, 242), amber = progress_rgb(240, 170, 70);
    char t[160], *e;
    progress_rect(px, 0, 0, PROGRESS_W, PROGRESS_H, progress_rgb(10, 18, 41));
    progress_text(px, font, 120, 2, ink, "Loading the game");
    e = progress_number(t, s->shaders), progress_put(e, s->shaders == 1 ? " shader" : " shaders");
    progress_text(px, font, 240, 2, blue, t);
    enum { BAR_W = 720, BAR_H = 12, PART = 160 };
    const int bx = (PROGRESS_W - BAR_W) / 2, by = 344, way = BAR_W - PART, at = (int)(s->step * 40 % (uint32_t)(2 * way)), stuck = s->still >= 20;
    progress_rect(px, bx, by, BAR_W, BAR_H, track);
    if (!stuck) progress_rect(px, bx + (at < way ? at : 2 * way - at), by, PART, BAR_H, blue);
    e = progress_time(t, s->seconds);
    if (s->megabytes) e = progress_put(e, "   -   "), e = progress_number(e, s->megabytes), e = progress_put(e, " MB read");
    if (s->translated) e = progress_put(e, "   -   "), e = progress_number(e, s->translated), e = progress_put(e, " translated");
    progress_text(px, font, 380, 1, quiet, t);
    if (stuck) {
        e = progress_put(t, "Nothing has moved for "), e = progress_time(e, s->still), progress_put(e, ". It may be stuck: wait, or close the game.");
        progress_text(px, font, 418, 1, amber, t);
    } else progress_text(px, font, 418, 1, ink, "It is still working while the bar moves.");
    if (s->nfiles) progress_text(px, font, 462, 1, blue, "Files read last");
    for (int k = 0; k < s->nfiles; k++) {
        e = progress_put(t, s->files[k]), e = progress_put(e, "   ");
        if (s->sizes[k] >= 10240) e = progress_number(e, s->sizes[k] / 1024), progress_put(e, " MB");
        else e = progress_number(e, s->sizes[k] ? s->sizes[k] : 1), progress_put(e, " KB");
        progress_text(px, font, 496 + 32 * k, 1, k ? quiet : ink, t);
    }
}
// a word to whoever plays, in the middle of the screen: a heading, then up to four lines
static void progress_message(uint32_t *px, const uint8_t *font, const char *heading, const char *const *lines, int count) {
    progress_rect(px, 0, 0, PROGRESS_W, PROGRESS_H, progress_rgb(10, 18, 41));
    progress_text(px, font, 200, 2, progress_rgb(236, 240, 250), heading);
    for (int k = 0; k < count; k++) progress_text(px, font, 320 + 42 * k, 1, progress_rgb(150, 164, 196), lines[k]);
}
