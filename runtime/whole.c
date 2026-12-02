// The modules kept whole (tools/relink.py --whole), put in memory as the console's loader puts them: each one's code, read-only
// data, data and bss in one stretch, at the distances they were built with, and each part with the access it has on the console
// (code that runs, data that is read, data that is written).
//
// Why: with a module's data kept apart from its code (the other way, relink.py's first), every place in the code that reaches the
// data has to be found and rewritten at build time, and one the relinker doesn't know (a compiler's newer forms: tables of
// distances to data) reads or writes somewhere else, now and then. A Switch 2 game's SDK also looks for its own modules in the
// memory map, by where a stretch of code begins. Whole, a module is as it was built, and is found.
//
// How, on a Switch 2 (kaiHEN): a homebrew program may not map code itself (the kernel's calls for it are not this process's to
// make: tried, and the program was ended at once, 2026-11-24). kaiHEN's own loader service does it for the programs it starts, and
// hands each one its session (the service "ldr:ro", as an override): the same request that loaded this program loads an image of
// the game's module. The image is an NRO: a page of this port's first (an NRO's header is at bytes 0x10 to 0x80 of its code, and a
// game's module has code of its own there), then the module. So a module's first byte is one page after where the image is mapped.
// That first page has, besides the header:
//   - at its start, what the SDK reads at the start of a stretch of code to find the module's own header (three words: the module's
//     first, and where its two headers are, from here);
//   - thunks that call nx2_svc_entry (svc_entry.s) with the system call number in w16, then return to the original code.
//     A call too far from this page uses a thunk in the padding at the end of the executable segment.
#ifdef __SWITCH2__
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "nx2.h"
#ifdef NX2_BUILT_NUP
#include "nupbuilt.h"
#include "zelda_probe.h"
#endif
void nx2_log(const char *fmt, ...);
void nx2_log_flush(void);
extern char nx2_svc_entry[];

static bool encode_branch(u64 from, u64 to, u32 *instruction) {
    const s64 offset = (s64)to - (s64)from;
    const s64 range = 1ll << 27;
    if (offset < -range || offset >= range || offset % 4) return false;
    *instruction = 0x14000000 | ((u32)(offset / 4) & 0x03FFFFFF);
    return true;
}

#ifdef NX2_BUILT_NUP
extern char nx2_probe_entry[];

static void patch_zelda_probes(u8 *nro, const Nx2Module *m, const Nx2Image *im, u64 shift, u64 head) {
    if (nx2_built_config.title_id != 0x0400486024dec000ull) return;
    // (only with the long log, <folder>/debug: the checks sit in the stage dispatch the game runs through as it plays, and
    // each one asks the kernel about the memory it is to read. They were for a fault at the game's start, found 2026-11-26.)
    if (!nx2_debug) return;
    const bool sdk = !strcmp(m->name, "sdk");
    if (!sdk && strcmp(m->name, "main")) return;
    const u32 count = sizeof zelda_probes / sizeof *zelda_probes;
    const u32 thunk_size = 40;
    u32 sites = 0;
    for (u32 i = 0; i < count; i++) {
        if (!!(zelda_probes[i].flags & PROBE_SDK) != sdk) continue;
        const u32 pc = zelda_probes[i].pc;
        if ((u64)pc + 4 > im->text_size || *(const u32 *)(nro + shift + pc) != zelda_probes[i].instruction) return;
        sites++;
    }
    if (head + sites * thunk_size > shift - sizeof(u64)) return;
    for (u32 i = 0; i < count; i++) {
        if (!!(zelda_probes[i].flags & PROBE_SDK) != sdk) continue;
        const u64 site = shift + zelda_probes[i].pc;
        u32 jump, resume;
        if (!encode_branch(site, head, &jump) || !encode_branch(head + 24, site + 4, &resume)) return;
        u32 *thunk = (u32 *)(nro + head);
        thunk[0] = 0xa9bf7bf0;  // save x16 and lr
        thunk[1] = 0x52800010 | i << 5;
        thunk[2] = 0x580000de;  // load probe entry from thunk + 32
        thunk[3] = 0xd63f03c0;  // call probe entry
        thunk[4] = 0xa8c17bf0;  // restore x16 and lr
        thunk[5] = zelda_probes[i].instruction;
        thunk[6] = resume;
        *(u64 *)(nro + head + 32) = (u64)nx2_probe_entry;
        *(u32 *)(nro + site) = jump;
        head += thunk_size;
    }
    nx2_log("[effect] installed %u instruction checks in %s\n", (u64)sites, m->name);
}
#endif

#ifdef NX2_BUILT_NUP
// --- wonder begin
// Super Mario Bros. Wonder's world map: the heap its screen is built in ("GrandWorldMap", a heap that only grows, of what its parent had
// left, 0xC2F0 bytes) is full before the screen is whole, and the game goes on with what it didn't get: it ended with a fault each time the
// map was come to (main+152448, log, 2026-11-30). Why it takes more here than on its console isn't known. What such a heap has no room for
// is given from memory of the port's. (A heap of this kind, sead's FrameHeap, frees nothing until it is done with: its own free does nothing,
// so what is given so is never given back to it. It is for the code that builds screens alone: the game's other heaps are as they were, and
// where a game is told there is no more, it may let something go.)
typedef void *(*WonderAlloc)(void *heap, u64 size, s32 align);
static u64 wonder_shift, wonder_offset[2];
enum { WONDER_ROOM = 48 << 20 };
static u8 wonder_room[WONDER_ROOM] __attribute__((aligned(4096)));
static u64 wonder_used;
static u32 wonder_count;
static void *wonder_give(u64 size, s32 align) {
    const u64 by = align < 0 ? (u64)-(s64)align : align ? (u64)align : 8;
    if (!size || size > WONDER_ROOM / 16 || by > 4096 || (by & (by - 1))) return NULL;
    u64 was = __atomic_load_n(&wonder_used, __ATOMIC_RELAXED), at;
    do {
        at = (was + by - 1) & ~(by - 1);
        if (at + size > WONDER_ROOM) return NULL;
    } while (!__atomic_compare_exchange_n(&wonder_used, &was, at + size, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    return wonder_room + at;
}
// (a heap that has had to be helped: asked straight, by its table, it is helped as well)
static const void *wonder_heaps[64];
static u32 wonder_heaps_count;
static WonderAlloc wonder_own;
static int wonder_helped(const void *heap) {
    const u32 n = __atomic_load_n(&wonder_heaps_count, __ATOMIC_ACQUIRE);
    for (u32 k = 0; k < n && k < 64; k++)
        if (wonder_heaps[k] == heap) return 1;
    return 0;
}
static void *wonder_try(void *heap, u64 size, s32 align) {
    void *const p = wonder_own(heap, size, align);
    if (p || !wonder_helped(heap)) return p;
    const u32 n = __atomic_add_fetch(&wonder_count, 1, __ATOMIC_RELAXED);
    void *const q = wonder_give(size, align);
    if (n <= 24 || !(n & 255) || !q) nx2_log("[heap] %s asked straight for %u bytes: %s (the %uth time, %u bytes so far)\n", ((const char *const *)heap)[4], size, q ? "given the port's" : "and the port has none", (u64)n, wonder_used);
    return q;
}
static void wonder_help(void *heap, u64 base) {
    if (wonder_helped(heap)) return;
    const u32 at = __atomic_fetch_add(&wonder_heaps_count, 1, __ATOMIC_ACQ_REL);
    if (at < 64) wonder_heaps[at] = heap;
    // (the heaps above it: which is short, for whoever looks into why)
    const u64 *up = heap;
    for (int k = 0; k < 6 && up; k++) {
        nx2_log("[heap] %s: %u bytes, from %p; its table main+%x; its words from b0: %x %x %x %x\n", ((const char *const *)up)[4], up[6], up[5], up[0] - base, up[22], up[23], up[24], up[25]);
        up = (const u64 *)up[7];
    }
    WonderAlloc *const slot = (WonderAlloc *)(base + 0x34fb3c0 + 48);
    MemoryInfo mi;
    u32 pi;
    if (!wonder_own && R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)slot)) && (mi.perm & Perm_W)) {
        wonder_own = *slot;
        __atomic_store_n(slot, wonder_try, __ATOMIC_RELEASE);
        nx2_log("[heap] the table's own way to ask is the port's now\n");
    } else if (!wonder_own) nx2_log("[heap] the table can't be written to (%x)\n", (u64)mi.perm);
}
static void *wonder_alloc(void *heap, u64 size, s32 align, WonderAlloc alloc, u64 base, int screens_own) {
    void *const p = alloc(heap, size, align);
    if (p || !heap) return p;
    // (the heap of the kind that only grows, by its table; asked by the screens' allocator, or of the heap that allocator has now)
    if (*(const u64 *)heap != base + 0x34fb3c0 || (!screens_own && *(void *const *)(base + 0x35ae0a0) != heap)) return p;
    wonder_help(heap, base);
    void *const q = wonder_give(size, align);
    const u32 n = __atomic_add_fetch(&wonder_count, 1, __ATOMIC_RELAXED);
    if (n <= 16 || !(n & 255)) nx2_log("[heap] a screen's heap (%s, of %u bytes) has no room for %u bytes: %s (the %uth time, %u bytes so far)\n", ((const char *const *)heap)[4], ((const u64 *)heap)[6], size, q ? "given the port's" : "and the port has none", (u64)n, wonder_used);
    return q;
}
// --- wonder end
static void *wonder_screens(void *heap, u64 size, s32 align, WonderAlloc alloc, u64 at) { return wonder_alloc(heap, size, align, alloc, at - wonder_offset[0] + wonder_shift, 1); }
static void *wonder_new(void *heap, u64 size, s32 align, WonderAlloc alloc, u64 at) { return wonder_alloc(heap, size, align, alloc, at - wonder_offset[1] + wonder_shift, 0); }
static void patch_wonder_heap(u8 *nro, const Nx2Module *m, const Nx2Image *im, u64 shift, u64 *head, u64 head_end) {
    static const u32 sites[2][3] = {{0x1de3094, 0xf9401923, 0x2a0803e2}, {0x27218, 0xa8c37bfd, 0xf9401903}};  // (br x3, with what is before it)
    void *const to[2] = {(void *)wonder_screens, (void *)wonder_new};
    if (nx2_built_config.title_id != 0x010015100b514000ull || strcmp(m->name, "main")) return;
    u32 made = 0;
    for (u32 k = 0; k < 2; k++) {
        const u64 site = shift + sites[k][0];
        u32 jump;
        if ((u64)sites[k][0] + 4 > im->text_size || *(const u32 *)(nro + site) != 0xd61f0060 || *(const u32 *)(nro + site - 4) != sites[k][1] || *(const u32 *)(nro + site - 8) != sites[k][2]) continue;
        if (*head + 32 > head_end || !encode_branch(site, *head, &jump)) continue;
        u32 *thunk = (u32 *)(nro + *head);
        thunk[0] = 0x10000004;  // adr x4, here
        thunk[1] = 0x58000070;  // ldr x16, <the port's>
        thunk[2] = 0xD61F0200;  // br x16
        thunk[3] = 0xD503201F;  // nop
        *(u64 *)(nro + *head + 16) = (u64)to[k];
        *(u64 *)(nro + *head + 24) = 0;
        wonder_shift = shift, wonder_offset[k] = *head;
        *(u32 *)(nro + site) = jump;
        *head += 32;
        made++;
    }
    nx2_log("[load] what the screens' heaps have no room for is given from the port's memory: %u of 2 places%s\n", (u64)made, made == 2 ? "" : " (another version of the game?)");
}
// Tears of the Kingdom, of the same engine: it ends with a fault as a screen is built of its parts (the thread that builds them, at
// main+fac384, the last one that went on; log, 2026-12-01). Where its screens' allocator has no room (main+29f648c, and two of the same code),
// it is said, with the heap's name, and given from the same memory of the port's. What is so given is kept from being let go as the heap's:
// the code beside each, that lets go, is gone through as well, so that this holds for a heap of any kind.
// --- layouts begin
static u32 layouts_none;
static int layouts_text(const void *p, char *out, u32 room) {  // (a name, as far as it is one)
    MemoryInfo mi;
    u32 pi, n = 0;
    out[0] = 0;
    if (!p || R_FAILED(svcQueryMemory(&mi, &pi, (u64)p)) || !(mi.perm & Perm_R)) return 0;
    const char *c = p;
    while (n + 1 < room && (u64)c + n < mi.addr + mi.size && c[n] >= 32 && c[n] < 127) out[n] = c[n], n++;
    out[n] = 0;
    return (int)n;
}
// (A heap that has had to be helped is asked by others of the game's as well, not through the screens' allocator: its own way to ask, and to
// let go, are the port's from then on, for that heap alone. The tables they are in are the game's, one for each kind of heap.)
typedef void (*LayoutsFree)(void *heap, void *p);
enum { LAYOUTS_KINDS = 4, LAYOUTS_HEAPS = 64 };
static struct { u64 table; WonderAlloc alloc; LayoutsFree free; } layouts_kinds[LAYOUTS_KINDS];
static const void *layouts_heaps[LAYOUTS_HEAPS];
static u32 layouts_kinds_count, layouts_heaps_count, layouts_lock;
static int layouts_helped(const void *heap) {
    const u32 n = __atomic_load_n(&layouts_heaps_count, __ATOMIC_ACQUIRE);
    for (u32 k = 0; k < n; k++)
        if (layouts_heaps[k] == heap) return 1;
    return 0;
}
static int layouts_kind(const void *heap) {
    const u32 n = __atomic_load_n(&layouts_kinds_count, __ATOMIC_ACQUIRE);
    for (u32 k = 0; k < n; k++)
        if (layouts_kinds[k].table == *(const u64 *)heap) return (int)k;
    return -1;
}
static void *layouts_try(void *heap, u64 size, s32 align) {
    const int k = layouts_kind(heap);
    void *const p = k < 0 ? NULL : layouts_kinds[k].alloc(heap, size, align);
    return p || !size || !layouts_helped(heap) ? p : wonder_give(size, align);
}
static void layouts_let(void *heap, void *p) {
    const int k = layouts_kind(heap);
    if ((u64)p >= (u64)wonder_room && (u64)p < (u64)wonder_room + WONDER_ROOM) return;
    if (k >= 0) layouts_kinds[k].free(heap, p);
}
static void layouts_help(void *heap) {
    if (layouts_helped(heap)) return;
    while (__atomic_exchange_n(&layouts_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);
    if (!layouts_helped(heap) && layouts_heaps_count < LAYOUTS_HEAPS) {
        u64 *const table = (u64 *)*(const u64 *)heap;
        MemoryInfo mi;
        u32 pi;
        if (layouts_kind(heap) < 0 && layouts_kinds_count < LAYOUTS_KINDS) {
            if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)(table + 6))) && (mi.perm & Perm_W)) {
                const u32 k = layouts_kinds_count;
                layouts_kinds[k].table = (u64)table, layouts_kinds[k].alloc = (WonderAlloc)table[6], layouts_kinds[k].free = (LayoutsFree)table[7];
                __atomic_store_n(&layouts_kinds_count, k + 1, __ATOMIC_RELEASE);
                __atomic_store_n(&table[7], (u64)layouts_let, __ATOMIC_RELEASE);
                __atomic_store_n(&table[6], (u64)layouts_try, __ATOMIC_RELEASE);
                nx2_log("[heap] the way to ask that kind of heap (its table at %p) is the port's now\n", (u64)table);
            } else nx2_log("[heap] that kind of heap's table (%p) can't be written to\n", (u64)table);
        }
        layouts_heaps[layouts_heaps_count] = heap;
        __atomic_store_n(&layouts_heaps_count, layouts_heaps_count + 1, __ATOMIC_RELEASE);
        // (and the heaps it is of)
        const u64 *up = heap;
        for (int k = 0; k < 6 && up; k++) {
            char name[48];
            if (R_FAILED(svcQueryMemory(&mi, &pi, (u64)up)) || !(mi.perm & Perm_R) || (u64)up + 256 > mi.addr + mi.size) break;
            layouts_text((const void *)up[4], name, sizeof name);
            nx2_log("[heap]   %s: %u bytes, from %p; its table %p; its words from b0: %x %x %x %x\n", name, up[6], up[5], up[0], up[22], up[23], up[24], up[25]);
            up = (const u64 *)up[7];
        }
    }
    __atomic_store_n(&layouts_lock, 0, __ATOMIC_RELEASE);
}
static void *layouts_alloc(void *heap, u64 size, s32 align, WonderAlloc alloc) {
    void *const p = alloc(heap, size, align);
    if (p || !heap || !size) return p;
    layouts_help(heap);
    void *const q = wonder_give(size, align);
    const u32 n = __atomic_add_fetch(&layouts_none, 1, __ATOMIC_RELAXED);
    if (n <= 24 || !(n & 255) || !q) {
        char name[48];
        layouts_text(((const void *const *)heap)[4], name, sizeof name);
        nx2_log("[heap] the screens' heap %s (%u bytes, at %p) has no room for %u bytes: %s (the %uth time, %u KB so far)\n", name, ((const u64 *)heap)[6], (u64)heap, size, q ? "given the port's" : "and the port has none", (u64)n, wonder_used >> 10);
    }
    return q;
}
static void layouts_free(void *heap, void *p, void (*own)(void *heap, void *p)) {
    if ((u64)p >= (u64)wonder_room && (u64)p < (u64)wonder_room + WONDER_ROOM) return;
    own(heap, p);
}
// --- layouts end
static void patch_layouts(u8 *nro, const Nx2Module *m, const Nx2Image *im, u64 shift, u64 *head, u64 head_end) {
    static const struct { u32 at, before, word; void *to; } sites[6] = {{0x2a79110, 0xf9401d22, 0xd61f0040, (void *)layouts_free},
        {0x29f648c, 0xf9401923, 0xd61f0060, (void *)layouts_alloc}, {0x29f64a4, 0xf9401d22, 0xd61f0040, (void *)layouts_free}, {0x2a790ec, 0xf9401923, 0xd61f0060, (void *)layouts_alloc},
        {0x2a7ff98, 0xf9401923, 0xd61f0060, (void *)layouts_alloc}, {0x2a7ffb4, 0xf9401d22, 0xd61f0040, (void *)layouts_free}};
    if (nx2_built_config.title_id != 0x0100f2c0115b6000ull || strcmp(m->name, "main")) return;
    u32 made = 0;
    for (u32 k = 0; k < 6; k++)
        if ((u64)sites[k].at + 4 > im->text_size || *(const u32 *)(nro + shift + sites[k].at) != sites[k].word || *(const u32 *)(nro + shift + sites[k].at - 4) != sites[k].before) made = 99;
    // (all of them or none: what is given where it isn't known again as it is let go would be the heap's to fall over)
    for (u32 k = 0; k < 6 && made < 99; k++) {
        const u64 site = shift + sites[k].at;
        u32 jump;
        if (*head + 24 > head_end || !encode_branch(site, *head, &jump)) { made = 99; break; }
        u32 *thunk = (u32 *)(nro + *head);
        thunk[0] = 0x58000050;  // ldr x16, <the port's>
        thunk[1] = 0xD61F0200;  // br x16
        *(u64 *)(nro + *head + 8) = (u64)sites[k].to;
        *(u32 *)(nro + site) = jump;
        *head += 16, made++;
    }
    nx2_log("[load] what the screens' heaps have no room for is given from the port's memory: %s\n", made == 6 ? "yes" : "NO (another version of the game, or no room)");
}
// Tears of the Kingdom's frame rate let go (the launcher's "60 fps" setting; this version of the game's code alone). The game chooses for each
// picture how many sixtieths of a second it stays, by how long the last took, between a least (2) and a most; and how far it moves on is half
// of that, a float. Here the least is 1: 60 where the pictures are quick enough, 30 or 20 where not, as it does between those two. (That it can
// step so is known from nxnative (MIT) and FPSLocker of a later version; the places are this version's own, 2026-12-01.)
enum { PACE_FRAME = 0x8f6bec, PACE_CALL = 0x8f68b4 };
// --- sixty begin
// Whether to go to a sixtieth now: pictures have taken little enough for long enough. The game asks others of its own first whether it may be
// quicker, and one of them seems to say no for as long as the title is shown: that isn't asked. Where it couldn't be kept to, it isn't tried
// again for a while, twice as long each time (a second, at thirty, to half a minute).
static u32 sixty_good, sixty_rest, sixty_was, sixty_next = 30, sixty_held;
static int sixty_now(int now, u32 us) {
    if (sixty_was == 1 && now > 1) sixty_rest = sixty_next, sixty_next = sixty_next < 480 ? sixty_next * 2 : 960, sixty_good = 0;
    if (now == 1 && ++sixty_held >= 300) sixty_next = 30, sixty_held = 0;  // (five seconds of it: it can be kept to)
    if (now != 1) sixty_held = 0;
    sixty_was = (u32)now;
    if (sixty_rest) return sixty_rest--, 0;
    if (now != 2 || !us || us > 15000) return sixty_good = 0, 0;
    if (++sixty_good < 10) return 0;
    sixty_good = 0, sixty_was = 1;
    return 1;
}
// What drawing a picture takes, where nothing measures it (the graphics are Eden's, which draws beside the game): by how the pictures come. At a
// thirtieth it is taken to have time for a sixtieth while each comes in its time, and at a sixtieth for as long as eight of them do; where they
// don't, it goes back (and sixty_now waits before it is tried again).
static u32 steady_dt[8], steady_n;
static u64 steady_last;
static u32 steady_us(int now, u64 at_us) {
    const u64 went = steady_last ? at_us - steady_last : 33333;
    static int was;
    steady_last = at_us;
    if (now != was) was = now, steady_n = 0;
    steady_dt[steady_n++ & 7] = went < 1000000 ? (u32)went : 1000000;
    if (steady_n < 8) return now == 1 ? 14000 : 20000;  // (it has only just gone to this rate)
    u32 sum = 0;
    for (u32 k = 0; k < 8; k++) sum += steady_dt[k];
    return sum / 8 <= (now == 1 ? 18600u : 34200u) ? 14000 : 20000;
}
// --- sixty end
static u32 pace_seen;
static void zelda_frame(s32 *timing, u8 *frame) {
    const u64 base = (u64)__builtin_return_address(0) - (PACE_CALL + 4);
    if (timing[0] == 2 && timing[1] >= 2 && timing[1] <= 8) timing[0] = 1;
    // What it goes by is how long it worked itself, and what it takes for the GPU's time, neither of which is the GPU's here: it is told the
    // port's drawing's, with what that waits for the GPU. (It went by its own 2 ms; at a sixtieth, with pictures that take the GPU two, it would
    // have run at half its speed.)
    {
        extern u32 nx2_gpu_us(void) __attribute__((weak));
        extern int nx2_eden_on __attribute__((weak));
        u32 us = &nx2_eden_on && nx2_eden_on ? steady_us(timing[5], armTicksToNs(armGetSystemTick()) / 1000) : nx2_gpu_us ? nx2_gpu_us() : 0;
        // (with Eden it is known what a picture takes, at a thirtieth as well: sixty is gone to when there is the time for it, and not before)
        {
            extern unsigned nx2_eden_load_us(unsigned *cpu, unsigned *gpu) __attribute__((weak));
            unsigned cpu = 0, gpu = 0;
            const unsigned load = &nx2_eden_on && nx2_eden_on && nx2_eden_load_us ? nx2_eden_load_us(&cpu, &gpu) : 0;
            if (load) {
                if (timing[5] != 1) us = load <= 15300 ? 14000 : 20000;
                else if (load > 16400) us = 20000;
                if (sixty_rest > 60) sixty_rest = 60;
                if (pace_seen % 600 == 599) nx2_log("[pace] a picture takes %u us of Eden's thread and %u of the GPU\n", (u64)cpu, (u64)gpu);
            }
        }
        if (timing[5] == 1 && us > 15000 && us < 17300) us = 15000;  // (at sixty it is busy waiting for the screen)
        const int resting_ = sixty_rest != 0 && timing[5] == 2;
        if (resting_ && us < 20000) us = 20000;  // (it isn't to be tried by the game's own count either, while it rests)
        const s64 *const a_second = *(const s64 *const *)(base + 0x4557000 + 1968);
        const s64 ticks = us && a_second && *a_second > 1000000 && *a_second < 100000000 ? (s64)us * *a_second / 1000000 : 0;
        if (timing[0] == 1 && sixty_now(timing[5], us)) {
            static u32 said;
            if (said++ < 24) nx2_log("[pace] to sixty a second: drawing a picture took %u us of late (picture %u)\n", (u64)us, (u64)pace_seen);
            timing[5] = timing[6] = 1, timing[7] = 0;
        }
        // (not known yet: as if a thirtieth were needed)
        // (and never so much that it would go to three sixtieths: that is its own to choose, by its own time, as it was)
        const s64 most = a_second ? *a_second / 33 : 0;
        const s64 least = !us ? (a_second ? *a_second / 40 : 0) : ticks < most ? ticks : most;
        if (*(s64 *)(frame + 280) < least) *(s64 *)(frame + 280) = least;
        static u32 rates[4];
        rates[timing[5] & 3]++;
        if (pace_seen % 600 == 599) nx2_log("[pace] drawing a picture took %u us of late; of the pictures so far %u stayed a sixtieth, %u two, %u three\n", (u64)us, (u64)rates[1], (u64)rates[2], (u64)rates[3]);
    }
    if (pace_seen < 6 || (pace_seen < 20000 && pace_seen % 600 == 0))
        nx2_log("[pace] the game's timing: least %d, most %d, bias %d thousandths, waits %d and %d, now %d; the last picture took %d of its ticks; it is %s\n", (s64)timing[0], (s64)timing[1], (s64)(s32)(*(float *)&timing[2] * 1000.0f), (s64)timing[3],
                (s64)timing[4], (s64)timing[5], *(s64 *)(frame + 280), ((u8 *)timing)[36] ? "held" : "free");
    pace_seen++;
    ((void (*)(s32 *, u8 *))(base + PACE_FRAME))(timing, frame);
}
static void patch_pace(u8 *nro, const Nx2Module *m, const Nx2Image *im, u64 shift, u64 *head, u64 head_end) {
    static const struct { u32 at, word, to_at; void *to; } sites[1] = {{PACE_CALL, 0x940000ce, PACE_FRAME, (void *)zelda_frame}};
    extern bool nup_diag_load(u64 title_id, int which);
    if (nx2_built_config.title_id != 0x0100f2c0115b6000ull || strcmp(m->name, "main") || !nup_diag_load(nx2_built_config.title_id, 7)) return;
    const u32 *const code = (const u32 *)(nro + shift);
    u32 made = 0;
    if (im->text_size < 0x900000 || code[sites[0].at / 4] != sites[0].word || code[0x8f68b8 / 4] != 0xbd425e60 || code[0x8f68cc / 4] != 0x5e21d800 || code[0x8f68d4 / 4] != 0xbd000100 ||
        code[0x8f6c48 / 4] != 0x29402e88 || code[0x8f68c0 / 4] != 0x9001e388 || code[0x8f68c4 / 4] != 0xf9435108)
        made = 99;
    for (u32 k = 0; k < 1 && made < 99; k++) {
        const u64 site = shift + sites[k].at;
        u32 jump;
        if (*head + 24 > head_end || !encode_branch(site, *head, &jump)) { made = 99; break; }
        u32 *thunk = (u32 *)(nro + *head);
        thunk[0] = 0x58000050;  // ldr x16, <the port's>
        thunk[1] = 0xD61F0200;  // br x16
        *(u64 *)(nro + *head + 8) = (u64)sites[k].to;
        *(u32 *)(nro + site) = jump | 0x80000000;  // (a call, as it was)
        *head += 16, made++;
    }
    nx2_log("[pace] 60 fps is chosen: the game's frame rate is let go, at its own speed: %s\n", made == 1 ? "yes" : "NO (another version of the game, or no room)");
}
// The 3D views of Tears of the Kingdom smaller (the launcher's "Low 3D resolution"; this version of the game alone): where it works out how
// large a view is drawn, beside its own resolution that changes with the load, both its scales are multiplied. Where that is was found by
// nxnative's notes of a later version (MIT).
// How much is worked out from how long pictures take of late (nvn2.c: busy_picture), as the game does by itself on a Switch: by the GPU's own
// times, which aren't told it here, so that it always took the GPU to have time.
volatile float nx2_view_scale = 1.0f;
enum { VIEW_AT = 0xbf766c };
static void patch_view(u8 *nro, const Nx2Module *m, const Nx2Image *im, u64 shift, u64 *head, u64 head_end) {
    extern bool nup_diag_load(u64 title_id, int which);
    if (nx2_built_config.title_id != 0x0100f2c0115b6000ull || strcmp(m->name, "main") || !nup_diag_load(nx2_built_config.title_id, 16)) return;
    const u32 *const code = (const u32 *)(nro + shift);
    const u64 site = shift + VIEW_AT;
    u32 jump = 0, back = 0;
    const int good = im->text_size > 0xbf9000 && code[0xbf7668 / 4] == 0xb5004f92 && code[VIEW_AT / 4] == 0x1e210800 && code[0xbf7670 / 4] == 0x1e2701c2 && code[0xbf7680 / 4] == 0x1e210803 && code[0xbf7704 / 4] == 0x1e220922 &&
                     code[0xbf8080 / 4] == 0xbd402a02 && *head + 56 <= head_end && encode_branch(site, *head, &jump) && encode_branch(*head + 36, site + 4, &back);
    if (good) {
        u32 *t = (u32 *)(nro + *head);
        t[0] = 0x1e210800;  // fmul s0, s0, s1 (its own)
        t[1] = 0x58000170;  // ldr x16, <where it is said how much>
        t[2] = 0x1e2701c1;  // fmov s1, w14
        t[3] = 0xbd400202;  // ldr s2, [x16]
        t[4] = 0x1e220821;  // fmul s1, s1, s2
        t[5] = 0x1e26002e;  // fmov w14, s1
        t[6] = 0x1e2701e1;  // fmov s1, w15
        t[7] = 0x1e220821;  // fmul s1, s1, s2
        t[8] = 0x1e26002f;  // fmov w15, s1
        t[9] = back;
        t[10] = t[11] = 0xd503201f;
        *(u64 *)&t[12] = (u64)&nx2_view_scale;
        *head += 56;
        *(u32 *)(nro + site) = jump;
    }
    nx2_log("[view] dynamic resolution is chosen: the game's 3D views are drawn smaller while it is too slow, down to seven tenths: %s\n", good ? "yes" : "NO (another version of the game, or no room)");
}
// Checks put on a stretch of a game's code, by themselves (<folder>/checks: lines of "module from to", the two in hex, counted
// from the module's start). A Switch 2 hands no fault to the program and its own reports hold no registers, so a game that
// faults in its own code leaves nothing: here every instruction of the stretch that reads or writes memory through a register
// (not the stack's), and every call, is made a branch to a thunk that asks nx2_probe_log (svc.c) first. That says, once the
// checks are armed, each call made, and an access to memory that isn't there, with the registers, before the instruction is
// run and the system ends the program. The thunks are the ones the hand-made checks use (above); the room for them is taken
// before the module, which is put that much further into its image. 2026-11-28.
typedef struct {
    u32 pc, instruction;
    u8 module, kind;  // (kind 1: an access; 2: a call)
} Nx2Check;
Nx2Check *nx2_checks;
u32 nx2_checks_count;
static struct {
    char module[12];
    u32 from, to;
} check_ranges[48];
static u32 check_range_count;
static void checks_read(void) {
    static int read;
    if (read++) return;
    FILE *f = fopen(nx2_at("checks"), "rb");
    if (!f) return;
    char line[96];
    while (check_range_count < 48 && fgets(line, sizeof line, f)) {
        char name[12] = {0};
        unsigned from = 0, to = 0;
        if (sscanf(line, "%11s %x %x", name, &from, &to) != 3 || to <= from || (from & 3)) continue;
        memcpy(check_ranges[check_range_count].module, name, 12);
        check_ranges[check_range_count].from = from, check_ranges[check_range_count].to = to & ~3u;
        check_range_count++;
    }
    fclose(f);
    nx2_log("[check] <folder>/checks is there: %u stretches of code are to be checked\n", (u64)check_range_count);
}
// how many bytes of thunks a module's stretches may need: one for each instruction in them
static u64 checks_room(const char *name) {
    u64 instructions = 0;
    checks_read();
    for (u32 r = 0; r < check_range_count; r++)
        if (!strcmp(check_ranges[r].module, name)) instructions += (check_ranges[r].to - check_ranges[r].from) / 4;
    return instructions * 40;
}
// which instructions are checked: 1 an access through a register, 2 a call, 0 neither (or one that can't be run from elsewhere)
static int check_kind(u32 w) {
    if ((w & 0xFC000000) == 0x94000000 || (w & 0xFFFFFC1F) == 0xD63F0000) return 2;  // bl, blr
    if ((w & 0x0A000000) != 0x08000000) return 0;                                   // (not a load or a store)
    if (((w >> 5) & 31) == 31) return 0;                                            // (through the stack pointer: always there)
    if ((w & 0x3E000000) == 0x08000000) return 0;                                   // (exclusive ones: a pair must stay together)
    if ((w & 0x3B000000) == 0x18000000) return 0;                                   // (from an address beside the instruction)
    if ((w & 0xBE000000) == 0x0C000000) return 1;                                   // (vectors' structures)
    if ((w & 0x3A000000) == 0x28000000) return 1;                                   // (pairs)
    if ((w & 0x3A000000) != 0x38000000) return 0;
    if (w & 0x01000000) return (w & 0xFFC00000) == 0xF9800000 ? 0 : 1;              // (a number added; not a prefetch)
    if (!(w & 0x00200000)) return (w & 0xFFE00C00) == 0xF8800000 ? 0 : 1;           // (a small number added, before or after)
    if ((w & 0x00000C00) == 0x00000800) return (w & 0xFFE00C00) == 0xF8A00800 ? 0 : 1;  // (a register added)
    return 0;
}
static void patch_checks(u8 *nro, const Nx2Module *m, const Nx2Image *im, u64 shift, u64 head, u64 head_end, u32 module) {
    u32 accesses = 0, calls = 0, left = 0;
    for (u32 r = 0; r < check_range_count; r++) {
        if (strcmp(check_ranges[r].module, m->name)) continue;
        for (u64 pc = check_ranges[r].from; pc < check_ranges[r].to && pc + 4 <= im->text_size; pc += 4) {
            const u32 w = *(const u32 *)(nro + shift + pc);
            const int kind = check_kind(w);
            if (!kind) continue;
            const u64 site = shift + pc;
            u32 jump, resume, moved = w;
            if (nx2_checks_count >= 0xFFFF || head + 40 > head_end || !encode_branch(site, head, &jump) || !encode_branch(head + 24, site + 4, &resume)) {
                left++;
                continue;
            }
            if ((w & 0xFC000000) == 0x94000000) {  // (a call by distance: the distance is from the thunk now)
                s64 off = (s64)(w & 0x03FFFFFF);
                if (off & 0x02000000) off -= 0x04000000;
                u32 b;
                if (!encode_branch(head + 20, (u64)((s64)site + off * 4), &b)) {
                    left++;
                    continue;
                }
                moved = b | 0x80000000;
            }
            Nx2Check *more = realloc(nx2_checks, ((size_t)nx2_checks_count + 1) * sizeof *more);
            if (!more) {
                left++;
                continue;
            }
            nx2_checks = more;
            nx2_checks[nx2_checks_count] = (Nx2Check){(u32)pc, w, (u8)module, (u8)kind};
            u32 *thunk = (u32 *)(nro + head);
            thunk[0] = 0xa9bf7bf0;                             // save x16 and lr
            thunk[1] = 0x52800010 | nx2_checks_count << 5;      // which check
            thunk[2] = 0x580000de;                             // the entry, from thunk + 32
            thunk[3] = 0xd63f03c0;                             // call it
            thunk[4] = 0xa8c17bf0;                             // restore x16 and lr
            thunk[5] = moved;                                  // the instruction itself
            thunk[6] = resume;
            *(u64 *)(nro + head + 32) = (u64)nx2_probe_entry;
            *(u32 *)(nro + site) = jump;
            head += 40, nx2_checks_count++;
            if (kind == 1) accesses++;
            else calls++;
        }
    }
    if (accesses || calls || left)
        nx2_log("[check] %s: %u accesses and %u calls are checked; %u couldn't be (no room, or too far)\n", m->name, (u64)accesses, (u64)calls, (u64)left);
}

#endif

#ifdef NX2_BUILT_NUP
// A Switch game's clock. The console's timer counts 31,250,000 a second on a Switch 2 and 19,200,000 on a Switch, and a Switch
// game's SDK reads it straight (the instruction mrs xN, cntpct_el0, inlined where the game asks the time) and turns it into
// time with the Switch's rate, never asking the console's: so its time ran 1.63 times too fast, and a game played at that speed
// with its pictures at 60 a second (log, 2026-11-27). Each such instruction is made a branch to a thunk that reads the timer
// and scales it to the Switch's rate: ticks * num / den, the two rates' ratio in its lowest terms (384 / 625).
//   stp xa, xb, [sp, #-16]! / mrs xa, cntpct_el0 / mov xb, #num / mul xa, xa, xb / mov xb, #den / udiv xt, xa, xb
//   ldp xa, xb, [sp], #16 / b <after the original>
// (xa and xb: two of x9 to x11 that aren't the one read into.) The thunks go where the system-call thunks do, after them.
static u64 gcd_of(u64 a, u64 b) {
    while (b) {
        const u64 t = a % b;
        a = b, b = t;
    }
    return a;
}
// (which version of the SDK the game was made with, of its own words in the SDK's module: "nnSdk-16_2_0")
u32 nx2_sdk_major;
static void sdk_version(const u8 *nro, const Nx2Module *m, const Nx2Image *im, u64 shift) {
    static const char mark[] = "NintendoSdk_nnSdk-";
    const u64 n = sizeof mark - 1;
    for (u64 at = im->ro_off; !nx2_sdk_major && at + n + 4 < m->data_off; at++) {
        const u8 *p = nro + shift + at;
        if (*p != 'N' || memcmp(p, mark, n)) continue;
        u32 v = 0;
        for (const u8 *d = p + n; *d >= '0' && *d <= '9' && v < 1000; d++) v = v * 10 + (u32)(*d - '0');
        nx2_sdk_major = v;
        nx2_log("[load] %s: the game's SDK is of version %u\n", m->name, (u64)v);
    }
}
static void patch_module_ticks(u8 *nro, const Nx2Module *m, const Nx2Image *im, u64 shift, u64 *head, u64 head_end, u64 *tail, u64 tail_end) {
    if (!NX2_SWITCH1_CODE) return;
    if (m->name[0] == 's' && m->name[1] == 'd' && m->name[2] == 'k') sdk_version(nro, m, im, shift);
    const u64 host = armGetSystemTickFreq(), want = 19200000, g = host ? gcd_of(want, host) : 1;
    const u64 num = want / g, den = host / g;
    if (!host || host == want) return;
    if (num > 0xFFFF || den > 0xFFFF) {
        nx2_log("[load] %s: the console's timer counts %u a second, a ratio to a Switch's this can't put in an instruction: the game's clock is left as it is\n", m->name, host);
        return;
    }
    u32 made = 0, missed = 0;
    for (u64 pc = 0; pc + 4 <= im->text_size; pc += 4) {
        const u32 instruction = *(const u32 *)(nro + shift + pc);
        if ((instruction & 0xFFFFFFE0) != 0xD53BE020) continue;  // mrs xt, cntpct_el0
        const u32 t = instruction & 31;
        if (t == 31) continue;
        const u32 a = t == 9 ? 10 : 9, b = t == 11 || a == 11 ? (t == 10 || a == 10 ? 12 : 10) : 11;
        const u64 site = shift + pc;
        u64 *next = head;
        u32 jump, resume;
        if (*head + 32 > head_end || !encode_branch(site, *head, &jump) || !encode_branch(*head + 28, site + 4, &resume)) {
            next = tail;
            if (*tail + 32 > tail_end || !encode_branch(site, *tail, &jump) || !encode_branch(*tail + 28, site + 4, &resume)) {
                missed++;
                continue;
            }
        }
        u32 *thunk = (u32 *)(nro + *next);
        thunk[0] = 0xA9BF0000 | b << 10 | 31 << 5 | a;        // stp xa, xb, [sp, #-16]!
        thunk[1] = 0xD53BE020 | a;                             // mrs xa, cntpct_el0
        thunk[2] = 0xD2800000 | (u32)num << 5 | b;             // mov xb, #num
        thunk[3] = 0x9B007C00 | b << 16 | a << 5 | a;          // mul xa, xa, xb
        thunk[4] = 0xD2800000 | (u32)den << 5 | b;             // mov xb, #den
        thunk[5] = 0x9AC00800 | b << 16 | a << 5 | t;          // udiv xt, xa, xb
        thunk[6] = 0xA8C10000 | b << 10 | 31 << 5 | a;        // ldp xa, xb, [sp], #16
        thunk[7] = resume;                                     // b <after the original>
        *(u32 *)(nro + site) = jump;
        *next += 32;
        made++;
    }
    if (made || missed)
        nx2_log("[load] %s: %u reads of the console's timer scaled to a Switch's rate (%u/%u)%s%u\n", m->name, (u64)made, num, den,
                missed ? "; NOT scaled, for want of room: " : "", (u64)missed);
}
#endif

// (A game whose code is 32-bit: this port runs a game's code as its own, which is 64-bit. Nearly every 32-bit instruction
// begins with the nibble E, few 64-bit ones do. A game prepared before the launcher looked for this was started and ended
// at once; 2026-11-27.)
static bool code_is_32_bit(const u8 *text, u64 size) {
    u32 looked = 0, old = 0;
    for (u64 at = 0x40; at + 4 <= size && at < 0x10040; at += 4, looked++)
        if (*(const u32 *)(text + at) >> 28 == 0xE) old++;
    return looked >= 256 && old * 10 > looked * 7;
}

static bool patch_module_svcs(u8 *nro, const Nx2Module *m, const Nx2Image *im, u64 shift, u32 module) {
    (void)module;
    if (code_is_32_bit(nro + shift, im->text_size)) {
        nx2_log("[load] %s: this is a 32-bit game, which this port can't run (only 64-bit games): it isn't started\n", m->name);
        return false;
    }
    const u64 head_literal = shift - sizeof(u64);
    const u64 tail_literal = shift + im->ro_off - sizeof(u64);
    u64 head = 0x80, tail = shift + ((im->text_size + 7) & ~7ull);
    u32 tail_count = 0;
    for (u32 i = 0; i < im->nsvcs; i++) {
        const u32 pc = im->svcs[2 * i], number = im->svcs[2 * i + 1];
        if (number == 0x36) continue;  // SynchronizePreemptionState must run without any intervening calls.
        if (pc & 3 || (u64)pc + 4 > im->text_size || number > 0xFFFF) return false;

        const u64 site = shift + pc;
        u32 jump, resume;
        u64 *next = &head, literal = head_literal;
        if (head > head_literal || head_literal - head < 24 ||
            !encode_branch(site, head, &jump) || !encode_branch(head + 20, site + 4, &resume)) {
            next = &tail;
            literal = tail_literal;
            if (tail > tail_literal || tail_literal - tail < 24 ||
                !encode_branch(site, tail, &jump) || !encode_branch(tail + 20, site + 4, &resume)) {
                nx2_log("[load] %s+%x: no room for a system-call thunk in branch range\n", m->name, (u64)pc);
                return false;
            }
            tail_count++;
        }

        u32 *thunk = (u32 *)(nro + *next);
        thunk[0] = 0xA9BF7BF0;                                              // stp x16, x30, [sp, #-16]!
        thunk[1] = 0x52800010 | number << 5;                                 // mov w16, #number
        thunk[2] = 0x5800001E | (u32)((literal - (*next + 8)) / 4) << 5;      // ldr x30, <nx2_svc_entry>
        thunk[3] = 0xD63F03C0;                                              // blr x30
        thunk[4] = 0xA8C17BF0;                                              // ldp x16, x30, [sp], #16
        thunk[5] = resume;                                                  // b <after the original svc>
        *(u64 *)(nro + literal) = (u64)nx2_svc_entry;
        *(u32 *)(nro + site) = jump;
        *next += 24;
    }
    if (tail_count) nx2_log("[load] %s: placed %u system-call thunks at the end of its code\n", m->name, (u64)tail_count);
#ifdef NX2_BUILT_NUP
    // (the timer's thunks after the system calls', each place's literal kept clear)
    patch_module_ticks(nro, m, im, shift, &head, head_literal, &tail, tail_literal);
    head = (head + 7) & ~7ull;
    patch_wonder_heap(nro, m, im, shift, &head, head_literal);
    patch_layouts(nro, m, im, shift, &head, head_literal);
    patch_pace(nro, m, im, shift, &head, head_literal);
    patch_view(nro, m, im, shift, &head, head_literal);
    if (checks_room(m->name)) patch_checks(nro, m, im, shift, (head + 7) & ~7ull, head_literal, module);
    else patch_zelda_probes(nro, m, im, shift, head);
#endif
    return true;
}

int nx2_map_modules(void) {
    const u64 page = 0x1000;
    const Handle session = smGetServiceOverride(smEncodeName("ldr:ro"));
    if (session == INVALID_HANDLE) {
        nx2_log("[load] the loader service's session (ldr:ro) wasn't handed to this program: the modules can't be mapped whole\n");
        return -1;
    }
    Service ro;
    serviceCreate(&ro, session);
    ro.own_handle = 0;
    for (unsigned k = 0; k < nx2_module_count; k++) {
        Nx2Module *m = &nx2_modules[k];
        const Nx2Image *im = &nx2_images[k];
#ifndef NX2_BUILT_NUP
        if (!im->image) continue;  // (a module that was relinked: it is in the program's own code and data)
#endif
        // (the port's own part before the module: a page, and with <folder>/checks the room its thunks need)
        u64 shift = page;
#ifdef NX2_BUILT_NUP
        {
            const u64 room = checks_room(m->name);
            if (room && room < 0x70000) shift = page + ((room + 0x400 + page - 1) & ~(page - 1));
            else if (room) nx2_log("[check] %s: the stretches asked for are too long to be checked (%u KB of thunks): none is\n", m->name, room >> 10);
        }
#endif
        const u64 rw_end = (im->image_size + page - 1) & ~(page - 1);  // (where the data ends and the bss begins, in the module)
        const u64 nro_size = shift + rw_end;
        const u64 bss_size = (m->end > rw_end ? m->end - rw_end : 0) + page;  // (and a page of zeros: the program's arguments' place)
        if (im->text_size > im->ro_off || (im->ro_off & (page - 1)) || (m->data_off & (page - 1))) {
            nx2_log("[load] %s: not of a shape this maps (%u system calls, read-only data at %x, data at %x)\n", m->name, (u64)im->nsvcs, im->ro_off, m->data_off);
            return -1;
        }
        u8 *nro = aligned_alloc(page, nro_size), *bss = aligned_alloc(page, bss_size);
        if (!nro || !bss) {
            nx2_log("[load] %s: no memory for its %u KB\n", m->name, (nro_size + bss_size) >> 10);
            return -1;
        }
        memset(nro, 0, shift);
#ifdef NX2_BUILT_NUP
        if (!nx2_read_built_image(k, nro + shift, im->image_size)) {
            nx2_log("[load] %s: modules.bin stopped before the end of the image\n", m->name);
            free(nro);
            free(bss);
            return -1;
        }
#else
        memcpy(nro + shift, im->image, im->image_size);
#endif
        memset(nro + shift + im->image_size, 0, rw_end - im->image_size);
        memset(bss, 0, bss_size);
        // the first page: what the SDK reads to find the module's headers, the NRO's header, the thunks
        u32 *w = (u32 *)nro;
        const u32 *first = (const u32 *)(nro + shift);
        w[0] = first[0];
        w[1] = (u32)(shift + first[1]);  // (the module's header, MOD0)
        w[2] = first[2] ? (u32)(shift + first[2]) : 0;  // (a later SDK's second header)
        w[4] = 0x304F524E;  // "NRO0"
        w[6] = (u32)nro_size;
        w[8] = 0, w[9] = (u32)(shift + im->ro_off);                          // the code
        w[10] = (u32)(shift + im->ro_off), w[11] = (u32)(m->data_off - im->ro_off);  // the read-only data
        w[12] = (u32)(shift + m->data_off), w[13] = (u32)(rw_end - m->data_off);     // the data
        w[14] = (u32)bss_size;
        memcpy(nro + 0x40, "nx2-recomp:", 11), strncpy((char *)nro + 0x40 + 11, m->name, 20);  // (a name of its own where an NRO has its number)
        if (!patch_module_svcs(nro, m, im, shift, k)) {
            free(nro);
            free(bss);
            return -1;
        }
        nx2_log("[load] %s: to be mapped whole by the loader service: an image of %u KB at %p, %u KB of bss at %p\n", m->name, nro_size >> 10, (u64)nro, bss_size >> 10,
                (u64)bss);
        nx2_log_flush();
        const struct {
            u64 pid, nro_address, nro_size, bss_address, bss_size;
        } in = {0, (u64)nro, nro_size, (u64)bss, bss_size};
        u64 at = 0;
        const Result rc = serviceDispatchInOut(&ro, 0, in, at, .in_send_pid = true);
        if (R_FAILED(rc) || !at) {
            nx2_log("[load] %s: the loader service refused it (%x)\n", m->name, (u64)rc);
            nx2_log_flush();
            return -1;
        }
        m->text = (u8 *)at + shift, m->data = m->text + m->data_off;
        nx2_log("[load] %s: whole, at %p (its image at %p): code %x bytes, read-only data from %x, data from %x, bss from %x, ends at %x; %u system calls\n", m->name,
                (u64)m->text, at, im->ro_off, im->ro_off, m->data_off, rw_end, m->end, (u64)im->nsvcs);
        nx2_log_flush();
    }
    {
        // <folder>/rocount: how many images the loader service takes for one program, measured: three-page images of nothing are
        // asked for until one is refused, and all of them are taken away again.
        FILE *probe = fopen(nx2_at("rocount"), "rb");
        if (probe) {
            fclose(probe);
            static u64 put_at[64];
            unsigned taken = 0;
            Result last = 0;
            for (; taken < 64; taken++) {
                u8 *nro = aligned_alloc(page, 3 * page);
                if (!nro) break;
                memset(nro, 0, 3 * page);
                u32 *w = (u32 *)nro;
                w[4] = 0x304F524E, w[6] = (u32)(3 * page);
                w[8] = 0, w[9] = (u32)page, w[10] = (u32)page, w[11] = (u32)page, w[12] = (u32)(2 * page), w[13] = (u32)page;
                memcpy(nro + 0x40, &taken, sizeof taken);  // (a number of its own each: a module is known by this)
                const struct {
                    u64 pid, nro_address, nro_size, bss_address, bss_size;
                } in = {0, (u64)nro, 3 * page, 0, 0};
                u64 at = 0;
                last = serviceDispatchInOut(&ro, 0, in, at, .in_send_pid = true);
                if (R_FAILED(last)) break;
                put_at[taken] = at;
            }
            nx2_log("[load] the loader service took %u more images after the game's %u, and refused the next with %x\n", (u64)taken, (u64)nx2_module_count, (u64)last);
            for (unsigned k = 0; k < taken; k++) {
                const struct {
                    u64 pid, address;
                } in = {0, put_at[k]};
                const Result rc = serviceDispatchIn(&ro, 1, in, .in_send_pid = true);
                if (R_FAILED(rc)) nx2_log("[load]   image %u not taken away again: %x\n", (u64)k, (u64)rc);
            }
            nx2_log_flush();
        }
    }
    return 0;
}
#else
int nx2_map_modules(void) { return -1; }
#endif
