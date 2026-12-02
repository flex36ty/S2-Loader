// A Switch 2 game's own NVN, watched: the game draws through its SDK's driver (<folder>/native), and what it asks of the
// graphics processor goes by where this port can't see. A game was closed by the system between its twelfth second and
// its eighteenth with a black screen and no word (2026-11-24): to tell whether that follows its first work for the graphics
// processor, the driver's functions that hand work over (a queue's) and show a picture (a window's) are counted here as the game
// calls them, and with <folder>/nogpu there the lists of commands are never handed over and no picture is shown.
#ifdef __SWITCH2__
#include <stdio.h>
#include <string.h>

#include <switch.h>

#include "nx2.h"
void nx2_log(const char *fmt, ...);

typedef u64 (*Fn4)(u64, u64, u64, u64);
typedef void *(*Loader)(const char *);
typedef void *(*GetProc)(void *, const char *);

static GetProc real_get;
static int nogpu;
enum { WATCHED = 24 };
static struct {
    char name[56];
    Fn4 real;
    u32 calls;
    int held;  // (not done with <folder>/nogpu there)
} watched[WATCHED];
static u32 watched_count;

// Each watched call, as it begins and as it ends, kept in a ring that netwatch.c sends to a computer: the call a thread was in when
// the game ended is the one with a beginning and no end.
struct nx2_nvn_mark nx2_nvn_ring[NX2_NVN_RING];
u32 nx2_nvn_ring_in;
static void mark(u32 k, u32 n, u32 phase, u64 a, u64 b, u64 r) {
    const u32 at = __atomic_fetch_add(&nx2_nvn_ring_in, 1, __ATOMIC_RELAXED) % NX2_NVN_RING;
    u64 tls;
    __asm__("mrs %0, tpidrro_el0" : "=r"(tls));
    nx2_nvn_ring[at] = (struct nx2_nvn_mark){.thread = tls, .a = a, .b = b, .r = r, .call = n, .what = (u16)k, .phase = (u16)phase};
}

// How long the game takes between two pictures, by the console's clock: the log has no time in it, and a game in slow motion
// leaves nothing else to tell how slow (2026-11-26). Every 256 pictures: the mean, the shortest and the longest of them.
static int present_k = -1, interval_k = -1, builder_interval_k = -1;
static void present_time(u32 n) {
    static u64 last, from, shortest = ~0ull, longest;
    const u64 now = armGetSystemTick();
    if (last) {
        const u64 took = now - last;
        if (took < shortest) shortest = took;
        if (took > longest) longest = took;
    }
    if (!from) from = now;
    last = now;
    if (n % 256) return;
    const u64 mean = armTicksToNs(now - from) / 256000;
    nx2_log("[time] pictures %u to %u: %u.%u ms each (%u a second); the shortest %u us, the longest %u us\n", (u64)(n - 255), (u64)n, mean / 1000, mean % 1000 / 100,
            mean ? 1000000 / mean : 0, armTicksToNs(shortest) / 1000, armTicksToNs(longest) / 1000);
    from = now, shortest = ~0ull, longest = 0;
}

static u64 called(u32 k, u64 a, u64 b, u64 c, u64 d) {
    const u32 n = __atomic_add_fetch(&watched[k].calls, 1, __ATOMIC_RELAXED);
    if ((int)k == present_k) present_time(n);
    if ((int)k == interval_k || (int)k == builder_interval_k)
        nx2_log("[time] %s: the game asks for a picture every %d refreshes of the screen\n", watched[k].name, (s64)(s32)b);
    mark(k, n, 0, a, b, 0);
    if (n <= 6 || (n & (n - 1)) == 0)
        nx2_log("[nvn] %s, call %u (%x, %x, %x, %x)%s\n", watched[k].name, (u64)n, a, b, c, d, watched[k].held ? ": not done (<folder>/nogpu)" : "");
    if (!strcmp(watched[k].name, "nvnMemoryPoolInitialize") && nx2_ipclog) {
        const u64 *w = (const u64 *)b;
        nx2_log("[nvn] pool %u: builder %x %x %x %x %x %x\n", (u64)n, w[0], w[1], w[2], w[3], w[4], w[5]);
    }
    if (watched[k].held) return 0;
    // (<folder>/nvnlock: one watched call at a time, whichever thread makes it. A try: the game ended with two of them under way.)
    static u64 owner;
    static u32 depth;
    u64 me;
    __asm__("mrs %0, tpidrro_el0" : "=r"(me));
    if (nx2_nvnlock && __atomic_load_n(&owner, __ATOMIC_ACQUIRE) != me) {
        u64 none = 0;
        while (!__atomic_compare_exchange_n(&owner, &none, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) none = 0, svcSleepThread(0);
    }
    if (nx2_nvnlock) depth++;
    const u64 r = watched[k].real(a, b, c, d);
    if (nx2_nvnlock && !--depth) __atomic_store_n(&owner, 0, __ATOMIC_RELEASE);
    mark(k, n, 1, a, b, r);
    if (n <= 6) nx2_log("[nvn] %s, call %u: back (%x)\n", watched[k].name, (u64)n, r);
    // (the functions that make something answer whether they could: one that couldn't is always said, with what it was asked)
    if (!(r & 0xFF) && strstr(watched[k].name, "Initialize"))
        nx2_log("[nvn] %s, call %u, COULD NOT: (%x, %x, %x, %x) gave %x\n", watched[k].name, (u64)n, a, b, c, d, r);
    return r;
}
#define ENTRY(k) \
    static u64 entry##k(u64 a, u64 b, u64 c, u64 d) { return called(k, a, b, c, d); }
ENTRY(0) ENTRY(1) ENTRY(2) ENTRY(3) ENTRY(4) ENTRY(5) ENTRY(6) ENTRY(7) ENTRY(8) ENTRY(9) ENTRY(10) ENTRY(11)
ENTRY(12) ENTRY(13) ENTRY(14) ENTRY(15) ENTRY(16) ENTRY(17) ENTRY(18) ENTRY(19) ENTRY(20) ENTRY(21) ENTRY(22) ENTRY(23)
static const Fn4 entries[WATCHED] = {entry0,  entry1,  entry2,  entry3,  entry4,  entry5,  entry6,  entry7,  entry8,  entry9,  entry10, entry11,
                                     entry12, entry13, entry14, entry15, entry16, entry17, entry18, entry19, entry20, entry21, entry22, entry23};

static void *get_watched(void *device, const char *name) {
    void *p = real_get(device, name);
    // the queue's and the window's functions that take a few whole numbers or pointers, and nothing by value in a vector register
    const int queue = !strncmp(name, "nvnQueue", 8), window = !strncmp(name, "nvnWindow", 9);
    // (and what is made of the game's own memory and data: a pool of memory, a texture, a buffer, a program of shaders)
    const int made = !strcmp(name, "nvnMemoryPoolInitialize") || !strcmp(name, "nvnTextureInitialize") || !strcmp(name, "nvnBufferInitialize") ||
                     !strcmp(name, "nvnProgramInitialize") || !strcmp(name, "nvnProgramSetShaders") || !strcmp(name, "nvnSamplerInitialize") ||
                     !strcmp(name, "nvnCommandBufferInitialize") || !strcmp(name, "nvnTextureFinalize") || !strcmp(name, "nvnMemoryPoolFinalize");
    if (!p || !(queue || window || made)) return p;
    const int work = !strcmp(name, "nvnQueueSubmitCommands") || !strcmp(name, "nvnQueuePresentTexture") || !strcmp(name, "nvnQueuePresentTextureSync") ||
                     !strcmp(name, "nvnQueueFlush") || !strcmp(name, "nvnQueueFinish") || !strcmp(name, "nvnQueueFenceSync") ||
                     !strcmp(name, "nvnQueueInitialize") || !strcmp(name, "nvnWindowInitialize") || !strcmp(name, "nvnWindowAcquireTexture") ||
                     !strcmp(name, "nvnWindowSetPresentInterval") || !strcmp(name, "nvnWindowBuilderSetPresentInterval") || made;
    static u32 said;
    if (!work) {
        if (said++ < 80) nx2_log("[nvn] the game asks for %s\n", name);
        return p;
    }
    for (u32 k = 0; k < watched_count; k++)
        if (!strcmp(watched[k].name, name)) return (void *)entries[k];
    if (watched_count >= WATCHED) return p;
    const u32 k = watched_count++;
    strncpy(watched[k].name, name, sizeof watched[k].name - 1);
    watched[k].real = (Fn4)p;
    watched[k].held = ((nogpu & 1) && !strcmp(name, "nvnQueueSubmitCommands")) || ((nogpu & 2) && !strncmp(name, "nvnQueuePresentTexture", 22));
    if (!strcmp(name, "nvnQueuePresentTexture")) present_k = (int)k;
    if (!strcmp(name, "nvnWindowSetPresentInterval")) interval_k = (int)k;
    if (!strcmp(name, "nvnWindowBuilderSetPresentInterval")) builder_interval_k = (int)k;
    nx2_log("[nvn] the game asks for %s: watched%s\n", name, watched[k].held ? ", and not done (<folder>/nogpu)" : "");
    return (void *)entries[k];
}

static void *loader_watched(const char *name) {
    static Loader real;
    if (!real) real = (Loader)nx2_symbol("nvnBootstrapLoader");
    void *p = real ? real(name) : NULL;
    nx2_log("[nvn] the game's own driver is asked for %s: %p\n", name, (u64)p);
    if (p && !strcmp(name, "nvnDeviceGetProcAddress")) {
        real_get = (GetProc)p;
        return (void *)get_watched;
    }
    return p;
}

// What the system tells the game of the screen and of how the console is being used: said, the first times, as the game
// asks. The answers are the system's own, unchanged.
#define REFRESH_NAME "_ZN2nn2vi30QueryDisplayCurrentRefreshRateEPNS0_11RefreshRateEPbPKNS0_7DisplayE"
static u64 refresh_said(u64 a, u64 b, u64 c, u64 d) {
    static Fn4 real;
    static u32 said;
    if (!real) real = (Fn4)nx2_symbol(REFRESH_NAME);
    const u64 r = real(a, b, c, d);
    if (said++ < 8) {
        const u32 *rate = (const u32 *)a;
        nx2_log("[time] the screen's refresh rate, as the system says it (result %x): words %x %x, the flag %u\n", r & 0xFFFFFFFF, rate ? (u64)rate[0] : 0,
                rate ? (u64)rate[1] : 0, b ? (u64) * (const u8 *)b : 0);
    }
    return r;
}
static const char *const mode_names[] = {"_ZN2nn2oe16GetOperationModeEv", "_ZN2nn2oe18GetPerformanceModeEv", "_ZN2nn2oe23GetCurrentGraphicsScaleEv"};
static u64 mode_said(u32 k) {
    static Fn4 real[3];
    static u32 said[3];
    if (!real[k]) real[k] = (Fn4)nx2_symbol(mode_names[k]);
    const u64 r = real[k](0, 0, 0, 0);
    if (said[k]++ < 4) nx2_log("[time] %s: the system answers %x\n", mode_names[k], r & 0xFFFFFFFF);
    return r;
}
static u64 mode0(void) { return mode_said(0); }
static u64 mode1(void) { return mode_said(1); }
static u64 mode2(void) { return mode_said(2); }

// (gl2.c asks, for a game whose graphics are its own SDK's)
void *nx2_nvn_watch(const char *name) {
    if (!strcmp(name, REFRESH_NAME) && nx2_symbol(name)) return (void *)refresh_said;
    if (!strcmp(name, mode_names[0]) && nx2_symbol(name)) return (void *)mode0;
    if (!strcmp(name, mode_names[1]) && nx2_symbol(name)) return (void *)mode1;
    if (!strcmp(name, mode_names[2]) && nx2_symbol(name)) return (void *)mode2;
    if (strcmp(name, "nvnBootstrapLoader")) return NULL;
    FILE *f = fopen(nx2_at("nogpu"), "rb");
    // (the file says which: "submit", "present", or anything else for both)
    if (f) {
        char what[16] = {0};
        fread(what, 1, sizeof what - 1, f);
        fclose(f);
        nogpu = !strncmp(what, "submit", 6) ? 1 : !strncmp(what, "present", 7) ? 2 : 3;
    }
    return (void *)loader_watched;
}
#endif
