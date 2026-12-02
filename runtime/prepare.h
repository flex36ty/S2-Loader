// SPDX-License-Identifier: MIT
// A game prepared before it is played (the launcher's "Prepare game" of the game; part of nvn2.c): its files are looked through for compiled
// shaders (shaderscan.h), each is translated and kept, and each pair of them is built once, so that the host's OpenGL has it in its cache.
// Done as the game starts, before its first picture, with the drawing's context. What is done is kept as it goes: closed in the middle, the
// next start goes on from there. The setting is turned off when all of it is done.
#ifdef NX2_TRANSLATOR
#include "shaderscan.h"
#include <zstd.h>
enum { PREPARE_PAIRS = 65536, PREPARE_SEEN = 1 << 18 };
static struct {
    ScanFile *files;
    u32 count, at, worth_first;
    u64 bytes, all_bytes, begun, shown;
    u32 ready, made, failed, other, oldkind;  // shaders translated before, now, not to be; of a stage that isn't translated; of no kind known
    u64 (*pairs)[2];
    u32 npairs, lost, built, unbuilt;
    u64 *seen;  // (numbers met: shaders, and pairs)
    u32 nseen;
    int building;
} prep;
static int prepare_seen(u64 v) {
    if (!v) v = 1;
    u32 k = (u32)(v * 0x9E3779B97F4A7C15ull >> 46) & (PREPARE_SEEN - 1);
    while (prep.seen[k]) {
        if (prep.seen[k] == v) return 1;
        k = (k + 1) & (PREPARE_SEEN - 1);
    }
    if (prep.nseen < PREPARE_SEEN - 1024) prep.seen[k] = v, prep.nseen++;
    return 0;
}
static void prepare_screen(int now) {
    static u32 *px;
    static char line[4][128];
    const char *lines[4] = {line[0], line[1], line[2], line[3]};
    const u64 t = armGetSystemTick();
    if (!now && prep.shown && armTicksToNs(t - prep.shown) < 300000000ull) return;
    prep.shown = t;
    if (!px) px = malloc((size_t)PROGRESS_W * PROGRESS_H * 4);
    if (!px) return;
    const u32 seconds = (u32)(armTicksToNs(t - prep.begun) / 1000000000ull);
    if (prep.building) snprintf(line[0], sizeof line[0], "Step 2 of 2: building programs, %u of %u", prep.built + prep.unbuilt, prep.npairs);
    else snprintf(line[0], sizeof line[0], "Step 1 of 2: looking through the game's files, %u of %u", prep.at, prep.count);
    snprintf(line[1], sizeof line[1], "Shaders: %u translated now, %u ready from before, %u not possible", prep.made, prep.ready, prep.failed);
    snprintf(line[2], sizeof line[2], "Time: %u min %u s", seconds / 60, seconds % 60);
    snprintf(line[3], sizeof line[3], "To stop, close the game. The next start goes on from here.");
    progress_message(px, nx2_font, "Preparing the game", lines, 4);
    screen_show(px);
}
static size_t prepare_unpack(const uint8_t *d, size_t n, uint8_t **out, size_t limit) {
    const unsigned long long whole = ZSTD_getFrameContentSize(d, n);
    if (whole == ZSTD_CONTENTSIZE_ERROR || whole == ZSTD_CONTENTSIZE_UNKNOWN || !whole || whole > limit) return 0;
    *out = malloc((size_t)whole);
    if (!*out) return 0;
    const size_t got = ZSTD_decompress(*out, (size_t)whole, d, n);
    return ZSTD_isError(got) ? 0 : got;
}
// one shader: its number when it has a translation, made now or before (0: it can't be had)
static u64 prepare_shader(const ScanStage *s, int compute) {
    u32 magic = 0, size = 0, constants = 0;
    const u8 *d = s->data;
    if (s->control_size < 0x708 || scan32(s->control) != 0x98761234) return prep.oldkind++, 0;
    magic = scan32(d), size = scan32(s->control + 0x704), constants = scan32(s->control + 0x700);
    if (magic != (compute ? 0x12345679u : 0x12345678u) || size < 0x88 || size > s->data_size || size > 4u << 20) return prep.oldkind++, 0;
    if (!compute) {
        const u32 stage = scan32(d + 0x30) >> 10 & 15;
        if (stage != 1 && stage != 5) return prep.other++, 0;
    }
    if (added_count >= ADDED - 16) return prep.lost++, 0;
    const u64 key = shader_key(d, size);
    if (!prepare_seen(key)) {
        prepare_screen(0);
        const int fragment = !compute && (scan32(d + 0x30) >> 10 & 15) == 5;
        if (compute ? compute_text(key) != NULL : pack_find(fragment ? 0 : key, fragment ? key : 0) != NULL) prep.ready++;
        else {
            int made;
            if (compute) {
                u32 five[5] = {1, 1, 1, 0, 0};
                if (s->control_size >= 0x764) memcpy(five, s->control + 0x748, 12), memcpy(five + 3, s->control + 0x710, 4), memcpy(five + 4, s->control + 0x754, 4);
                made = added_translate(key, d, size, constants < size ? constants : 0, five);
            } else made = added_translate(key, d, size, constants >= 0x80 && constants < size ? constants : 0, NULL);
            if (made) prep.made++;
            else prep.failed++;
        }
    }
    return key;
}
static int prepare_found(void *arg, const ScanStage stage[6]) {
    (void)arg;
    u64 key[6] = {0};
    for (int k = 0; k < 6; k++)
        if (stage[k].data) {
            if (k == 1 || k == 2 || k == 3) prep.other++;
            else key[k] = prepare_shader(&stage[k], k == 5);
        }
    if (!key[0] || !key[4] || stage[1].data || stage[2].data || stage[3].data || prepare_seen((key[0] * 31) ^ key[4])) return 1;
    if (!pack_find(key[0], key[4]) && (!pack_find(key[0], 0) || !pack_find(0, key[4]))) return 1;
    if (prep.npairs < PREPARE_PAIRS) prep.pairs[prep.npairs][0] = key[0], prep.pairs[prep.npairs][1] = key[4], prep.npairs++;
    else prep.lost++;
    return 1;
}
static void prepare_here(const u64 *c, u32 count) {
    (void)c, (void)count;
    extern int nx2_rom_host_read(u64 at, void *to, u64 size);
    Scan scan = {prepare_found, prepare_unpack, NULL, 0, 0, 0, 0, 0};
    prep.begun = armGetSystemTick();
    prep.pairs = malloc(sizeof *prep.pairs * PREPARE_PAIRS), prep.seen = calloc(PREPARE_SEEN, 8);
    pack_open();
    prepare_screen(1);
    prep.count = prep.pairs && prep.seen ? scan_files(nx2_rom_host_read, &prep.files) : 0;
    u32 read_failed = 0;
    for (int worth = 1; worth <= 2; worth++)
        for (u32 k = 0; k < prep.count; k++) {
            const ScanFile *f = &prep.files[k];
            if (f->worth != worth) continue;
            prep.at++;
            prep.worth_first += worth == 1;
            prepare_screen(0);
            u8 first[16];
            if (worth == 2) {  // (of what isn't named for shaders, only what may hold them is read whole)
                if (!nx2_rom_host_read(f->at, first, sizeof first)) { read_failed++; continue; }
                const u32 magic = scan32(first);
                if (magic != 0xFD2FB528 && magic != 0x307A6159 && memcmp(first, "SARC", 4) && memcmp(first, "BNSH", 4) && memcmp(first, "FSHA", 4) && memcmp(first, "FRES", 4) && memcmp(first, "VFXB", 4) &&
                    memcmp(first, "EFTB", 4) && memcmp(first, "grsc", 4))
                    continue;
            }
            u8 *d = malloc(f->size);
            if (d && nx2_rom_host_read(f->at, d, f->size)) scan_data(&scan, d, f->size, 0), prep.bytes += f->size;
            else read_failed++;
            free(d);
        }
    if (added_file) fflush(added_file), fsync(fileno(added_file));
    nx2_log("[prepare] the game's files: %u looked through (%u named for shaders), %u MB, %u couldn't be read; %u containers, %u variations, %u unpacked, %u parts not to be read\n", (u64)prep.at, (u64)prep.worth_first,
            prep.bytes >> 20, (u64)read_failed, (u64)scan.containers, (u64)scan.variations, (u64)scan.packed, (u64)scan.unreadable);
    nx2_log("[prepare] shaders: %u translated now, %u had one, %u couldn't be, %u of stages that aren't, %u of no kind known; %u pairs (%u more than there is room for); %u s\n", (u64)prep.made, (u64)prep.ready,
            (u64)prep.failed, (u64)prep.other, (u64)prep.oldkind, (u64)prep.npairs, (u64)prep.lost, armTicksToNs(armGetSystemTick() - prep.begun) / 1000000000ull);
    prep.building = 1;
    u64 slow = 0, quick = 0, worst = 0;
    static Program one;
    // (those that build beside: each is given as many as it can, some ahead, and they are gathered as they come)
    enum { AHEAD = 96 };
    static Later *ahead[AHEAD];
    u32 put = 0, got = 0;
    if (later_on == 1) later_cores(1);
#define PREPARE_GATHER(room) \
    while (put - got > (room)) { \
        Later *const j_ = ahead[got % AHEAD]; \
        if (!__atomic_load_n(&j_->done, __ATOMIC_ACQUIRE)) { \
            prepare_screen(0); \
            svcSleepThread(1000000); \
            continue; \
        } \
        got++; \
        if (j_->ms >= 25) slow++; \
        else quick++; \
        if (j_->ms > worst) worst = j_->ms; \
        if (j_->ok) prep.built++; \
        else prep.unbuilt++; \
        if (j_->gl) glDeleteProgram(j_->gl); \
        free(j_); \
    }
    const u32 many = later_threads * 3 < AHEAD ? later_threads * 3 : AHEAD;
    for (u32 k = 0; k < prep.npairs; k++) {
        prepare_screen(0);
        memset(&one, 0, sizeof one), memset(build_whole, 0, sizeof build_whole);
        one.key[0] = prep.pairs[k][0], one.key[1] = prep.pairs[k][1], one.state = -1;
        const u64 t = armGetSystemTick();
        if (later_on == 1) {
            PREPARE_GATHER(many - 1)
            build_later = 1;
        }
        const int made = build_translated(&one, PROGRAMS + (int)k);
        build_later = 0;
        if (one.state == 2 && one.later) {
            ahead[put++ % AHEAD] = one.later;
            continue;
        }
        const u64 ms = armTicksToNs(armGetSystemTick() - t) / 1000000;
        if (ms >= 25) slow++;
        else quick++;
        if (ms > worst) worst = ms;
        if (made) prep.built++;
        else prep.unbuilt++;
        glUseProgram(0);
        if (one.gl) glDeleteProgram(one.gl);
        if (!(k & 31)) glFinish();
    }
    PREPARE_GATHER(0)
#undef PREPARE_GATHER
    if (later_on == 1) later_cores(0);
    glUseProgram(0);
    const u32 seconds = (u32)(armTicksToNs(armGetSystemTick() - prep.begun) / 1000000000ull);
    nx2_log("[prepare] done: %u programs built (%u new to the host, %u it had; the longest %u ms), %u not; %u s in all\n", (u64)prep.built, slow, quick, worst, (u64)prep.unbuilt, (u64)seconds);
    prepare_screen(1);
    free(prep.pairs), free(prep.seen), free(prep.files);
    if (prep.count) {  // (done: the setting is turned off)
        char path[96];
        snprintf(path, sizeof path, NX2_SETTINGS "/prepare-game.%016llx", (unsigned long long)nx2_built_config.title_id);
        if (remove(path)) nx2_log("[prepare] the setting couldn't be turned off\n");
    }
}
static void prepare_game(void) {
    extern bool nup_diag_load(uint64_t title_id, int which);
    enum { ROOM = 8 << 20 };
    if (!NX2_SWITCH1_CODE || nx2_vulkan || !nup_diag_load(nx2_built_config.title_id, 13)) return;
    u8 *stack = malloc(ROOM);
    if (!stack) return;
    nx2_log("[prepare] the game is prepared before it is run\n");
    preparing = 1;
    nx2_on_stack(NULL, 0, prepare_here, stack + ROOM - 64);
    preparing = 0;
    free(stack);
}
// What the game was drawn with in the runs before (drawn.bin, nvn2.c), built before its first picture. The host has nearly all of it in its
// cache: some seconds in all, and none of it as the game is played.
static Drawn *drawn_list;
static u32 drawn_count;
static int drawn_open(void) {
    static Thread thread;
    FILE *f = fopen(nx2_at("drawn.bin"), "rb");
    u8 head[8] = {0};
    long size = 0;
    if (f && fread(head, 1, 8, f) == 8) fseek(f, 0, SEEK_END), size = ftell(f), fseek(f, 8, SEEK_SET);
    drawn_count = drawn_whole(head, size);
    if (drawn_count > DRAWN_MOST) drawn_count = DRAWN_MOST;
    drawn_list = drawn_count ? malloc(drawn_count * sizeof *drawn_list) : NULL;
    drawn_count = drawn_list ? (u32)fread(drawn_list, sizeof *drawn_list, drawn_count, f) : 0;
    if (f) fclose(f);
    drawn_held = drawn_count;
    if (R_SUCCEEDED(threadCreate(&thread, drawn_thread, NULL, NULL, 0x10000, 0x2E, 4))) threadStart(&thread);
    return drawn_count != 0;
}
static void drawn_screen(u32 at) {
    static u32 *px;
    static u64 shown;
    static char line[2][96];
    const char *lines[2] = {line[0], line[1]};
    const u64 t = armGetSystemTick();
    if (shown && armTicksToNs(t - shown) < 200000000ull) return;
    shown = t;
    if (!px) px = malloc((size_t)PROGRESS_W * PROGRESS_H * 4);
    if (!px) return;
    snprintf(line[0], sizeof line[0], "Shaders from the runs before: %u of %u", (unsigned)at, (unsigned)drawn_count);
    snprintf(line[1], sizeof line[1], "Built now, so that the game sticks less.");
    progress_message(px, nx2_font, "Getting ready", lines, 2);
    screen_show(px);
}
static void drawn_here(const u64 *c, u32 count) {
    (void)c, (void)count;
    enum { AHEAD = 48, MOST_S = 40 };
    static Program ahead[AHEAD];
    u32 put = 0, got = 0, made = 0, none = 0, steps = 0;
    const u64 begun = armGetSystemTick();
    const int zero_was = depth_zero, upper_was = origin_upper;
    pack_open();
    drawn_off = 1;
    if (later_on == 1) later_cores(1);
#define DRAWN_GATHER(room) \
    while (put - got > (room)) { \
        Program *const p_ = &ahead[got % AHEAD]; \
        if (!later_ready(p_, PROGRAMS + (int)got)) { \
            later_skips--; \
            drawn_screen(made + none); \
            svcSleepThread(500000); \
            continue; \
        } \
        got++; \
        if (p_->state == 1) made++; \
        else none++; \
    }
    for (u32 k = 0; k < drawn_count; k++) {
        const Drawn *d = &drawn_list[k];
        drawn_screen(k);
        if (armTicksToNs(armGetSystemTick() - begun) > MOST_S * 1000000000ull) {
            nx2_log("[drawn] more than %u s: the rest (%u) is left for when it is drawn\n", (u64)MOST_S, (u64)(drawn_count - k));
            break;
        }
        if (d->ways & 256) {
            Program *p = calloc(1, sizeof *p);
            if (p) p->lone_key = d->key[0], compute_build(p, PROGRAMS), steps += p->cstate == 1, free(p);
            continue;
        }
        if (!d->key[0] || !(pack_find(d->key[0], d->key[1]) || (pack_find(d->key[0], 0) && pack_find(0, d->key[1])))) {
            none++;
            continue;
        }
        if ((d->ways & 3) != known_ways()) {
            DRAWN_GATHER(0)
            depth_zero = d->ways & 1, origin_upper = d->ways >> 1 & 1;
        }
        const u32 many = later_threads * 2 < AHEAD ? later_threads * 2 : AHEAD;
        if (later_on == 1) {
            DRAWN_GATHER(many - 1)
        }
        Program *p = &ahead[put % AHEAD];
        memset(p, 0, sizeof *p);
        p->key[0] = d->key[0], p->key[1] = d->key[1], p->state = -1;
        memcpy(build_whole, d->whole, 16), build_packed = d->packed;
        build_later = later_on == 1;
        const int ok = build_translated(p, PROGRAMS + (int)k);
        build_later = 0;
        if (p->state == 2 && p->later) {
            put++;
            continue;
        }
        if (ok) made++;
        else none++;
    }
    DRAWN_GATHER(0)
#undef DRAWN_GATHER
    if (later_on == 1) later_cores(0);
    memset(build_whole, 0, sizeof build_whole), build_packed = 0;
    depth_zero = zero_was, origin_upper = upper_was;
    glUseProgram(0);
    glFinish();
    while (glGetError()) {
    }
    drawn_off = 0;
    known_used = 0;
    nx2_log("[drawn] of the runs before: %u programs built and %u compute shaders, %u couldn't be; %u ms, on %u threads\n", (u64)made, (u64)steps, (u64)none, armTicksToNs(armGetSystemTick() - begun) / 1000000, (u64)later_threads);
    free(drawn_list), drawn_list = NULL;
}
static void drawn_again(void) {
    enum { ROOM = 8 << 20 };
    u8 *stack = malloc(ROOM);
    if (!stack) return;
    nx2_on_stack(NULL, 0, drawn_here, stack + ROOM - 64);
    free(stack);
}
#else
static void prepare_game(void) {}
#endif
