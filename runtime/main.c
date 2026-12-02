// nx2-recomp: the port's own start. The game's modules are in this program already (tools/relink.py); this sets the log up, gives the
// game a heap, does the loader's work and hands over to the game, for good: the main thread is the game's from then on.
#include <switch.h>

#include <malloc.h>
#include <stdio.h>
#include <string.h>

#include "nx2.h"
#if defined(NX2_BUILT_NUP) || defined(NX2_PORT_TITLE_ID)
#include "nupsettings.h"
#endif
#ifdef NX2_BUILT_NUP
#include "nupbuilt.h"
#include "nuprom.h"
#define GAME_MB (nx2_built_config.game_mb)
#else
#define GAME_MB ((u64)NX2_GAME_MB)
#endif

// The host library's heap is the memory the homebrew loader hands over, nearly all a game may have. The game's own heap is taken off
// its top before the C library has any of it: asked of malloc afterwards, a block of 2 GB or more was refused on a Switch with
// 2.9 GB free (1792 MB was the most given; log, 2026-11-22), and a game needs 1.92 GB in one piece.
static u8 *early_block;
static u64 early_size, early_all;
// (a Switch 2 game's: the part of the heap given back to the kernel, below)
static u64 heap_was, heap_given, heap_at, heap_host;
static u32 heap_given_rc;
void __libnx_initheap(void) {
    extern char *fake_heap_start, *fake_heap_end;
    u8 *addr = NULL;
    u64 size = 0;
    if (envHasHeapOverride()) {
        addr = envGetHeapOverrideAddr(), size = envGetHeapOverrideSize();
    } else {
        u64 total = 0, used = 0;
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
        if (total > used + 0x200000) size = (total - used - 0x200000) & ~0x1FFFFFull;
        if (!size) size = 0x2000000 * 16;
        if (R_FAILED(svcSetHeapSize((void **)&addr, size))) addr = NULL, size = 0;
    }
    early_all = size;
#ifdef NX2_GAME_MB
    // A Switch 2 game's SDK takes memory of its own from the kernel as it runs (MapPhysicalMemory, which gives what the process
    // has not yet taken), and the loader this is started by has taken all there is for the heap it hands over: 4 MB were left,
    // A game asked for 5 at its start, was refused (10801) and ended itself; with 256 MB given back to the
    // kernel it went on to ask for all the memory it had been told of that same way, 7748 MB in one piece, where a game asks for its own as a heap (SetHeapSize) and for 4 KB that way (logs, 2026-11-25). A game's memory is its SDK's to
    // take either way, so none is set aside here: the heap is made as small as the host's own part, 256 MB, before anything is
    // put in it, and the rest is the kernel's again, to give the game as it asks (svc.c: its SetHeapSize makes the kernel's heap
    // larger, after the host's part; its MapPhysicalMemory is the kernel's own).
    {
        u64 host = 256ull << 20;
#ifdef NX2_BUILT_NUP
        if (nx2_built_config.reserve >= (32ull << 20) && nx2_built_config.reserve <= (8192ull << 20))
            host = nx2_built_config.reserve;
#endif
#if defined(NX2_STARTUP_HEAP_MB) || defined(NX2_POKOPIA_DIAGNOSTICS)
        // These native ports need more room for the game's heap and physical mappings.
        // Leave space for the runtime here and add the module images separately below.
        host = 32ull << 20;
#endif
        // (with the modules kept whole, whole.c, each one's image and bss are put together in the host's heap before the loader
        // service maps them: that much more is the host's. A game's seven are 190 MB, and with 256 MB in all the sixth had
        // none; log, 2026-11-25.)
        for (unsigned k = 0; nx2_whole && k < nx2_module_count; k++)
            if (nx2_images[k].image) host += (nx2_modules[k].end + 0x2FFFFF) & ~0x1FFFFFull;
#ifdef NX2_BUILT_NUP
        // Fund the larger RomFS cache only when the original heap offer and its 64 MiB margin still fit.
        unsigned stream_limit = 1;
        if (nx2_built_config.title_id) {
            const u64 game_and_margin = (GAME_MB + 66ull) << 20;
            const u64 max_cache_host = host + NX2_ROM_MAX_CACHE_EXTRA;
            const u64 large_cache_host = host + NX2_ROM_LARGE_CACHE_EXTRA;
            if (size > 4 * max_cache_host && size >= max_cache_host + game_and_margin) {
                host = max_cache_host;
                stream_limit = NUP_STREAMS_MAX;
            } else if (size > 4 * large_cache_host && size >= large_cache_host + game_and_margin) {
                host = large_cache_host;
                stream_limit = NX2_ROM_LARGE_STREAMS;
            }
        }
#endif
        u64 base = 0, end = 0;
        // (the host's part is a quarter of the memory at most, or, larger than that, leaves the game all it is to be told of:
        // an NSP port's renderer keeps some 3.3 GB, and its game is told of 3200 MB of the 9 GB)
        if (addr && (size > 4 * host || size >= host + ((GAME_MB + 66ull) << 20)) && R_SUCCEEDED(svcGetInfo(&base, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0))) {
            for (end = base;;) {  // where the heap ends now
                MemoryInfo mi;
                u32 pi;
                if (R_FAILED(svcQueryMemory(&mi, &pi, end)) || (mi.type & 0xFF) != MemType_Heap) break;
                end = mi.addr + mi.size;
            }
            const u64 new_size = ((u64)addr + host - base + 0x1FFFFF) & ~0x1FFFFFull, new_end = base + new_size;
            // (as much again as the host's part is left for the game, or 2 GB where the host's part is larger than that)
            // (or what the game is to be told of, where that is less: a game with a bss of gigabytes, which is the host's)
            u64 left = host < (2048ull << 20) ? host : (2048ull << 20);
            if (left > ((GAME_MB + 66ull) << 20)) left = (GAME_MB + 66ull) << 20;
            if ((u64)addr >= base && end > new_end + left && (u64)addr + size <= end) {
                void *at = NULL;
                heap_was = end - base;
                heap_given_rc = svcSetHeapSize(&at, new_size);
                if (R_SUCCEEDED(heap_given_rc)) {
                    heap_given = end - new_end, heap_at = base, heap_host = new_size;
                    size = new_end - (u64)addr;
#ifdef NX2_BUILT_NUP
                    nx2_nup_stream_limit = stream_limit;
#endif
                }
            }
        }
    }
#endif
    // The host's own (the log, the table of symbols, two threads' stacks) is a few MB, and it keeps 12: a game
    // stops at its start, in a loop of one instruction, unless its heap is over 3136 MB (main+5499f4; log, 2026-11-22), and the
    // loader hands over 3153.
    // (12 was still too much: with 3140 MB the last of the game's four heaps, which are 3136 MB together, had a null; crash report,
    // 2026-11-22. The table of symbols is 1 MB of the 4.)
#ifdef __SWITCH2__
    // A Switch 2 hands over some 9 GB. The game has what a Switch would give it, 3200 MB, and no more (its sums were made for that
    // much); the rest is the host's, whose OpenGL the game draws with.
    // (A Switch 2 game's own asks for far more: a game's heaps are some 7.5 GB together, its HeapDef file says, and it
    // ended itself at its start with 3200 MB; log, 2026-11-24. Such a port is built with the size, tools/build.py --heap, and the
    // host keeps less: the game's graphics are its own SDK's.)
#ifdef NX2_GAME_MB
    // (with the heap made the host's part alone, above, all that is left here is the host's: no block for the game)
    const u64 keep = heap_given ? size : 512ull << 20, most = GAME_MB << 20;
#else
    const u64 keep = 1024ull << 20, most = 3200ull << 20;
#endif
    u64 game = size > keep ? (size - keep) & ~0x1FFFFFull : 0;
    if (game > most) game = most;
#else
    const u64 keep = 4ull << 20;
    u64 game = size > keep ? (size - keep) & ~0x1FFFFFull : 0;
#endif
    u8 *top = (u8 *)(((u64)addr + size) & ~0x1FFFFFull);
    if (game >= (256ull << 20) && top - game >= addr + keep / 2) {
        early_block = top - game, early_size = game;
        size = (u64)(early_block - addr);
    }
    fake_heap_start = (char *)addr, fake_heap_end = (char *)addr + size;
}

// Before this program goes back to the loader that started it (not when the system closes it): the loader hands the next program
// the heap as it was, so the part given back to the kernel is asked for again. If it can't be had, the process is ended here: a
// program started on a heap with its top missing would end worse.
static void heap_back(void) {
    if (!heap_given) return;
    void *at = NULL;
    const Result rc = svcSetHeapSize(&at, heap_was);
    nx2_log("[nx2] the %u MB of the heap given back to the kernel are taken again: %x\n", heap_given >> 20, (u64)rc);
    nx2_log_flush();
    if (R_FAILED(rc)) nx2_exit();
    heap_given = 0;
}

#ifdef NX2_GAME_MB
// What is in the part of the kernel's heap that isn't given back for the game: the loader's own, this program's code and
// bss (mapped away by the loader: access 0, attribute 1) and the host's heap. It was 880 MB of 9090 on a Switch 2, 580 of
// them this program's bss, 504 of those three arrays of nvn2.c no Switch 2 game uses (log, 2026-11-26). Said once, at the start: the
// kernel's regions there, how many of its pages hold anything, and where the first runs of them are. Only read.
static void loader_part_report(u64 base, u64 end) {
    if (!base || end <= base || end - base > (2048ull << 20)) return;
    nx2_log("[nx2] the heap's first part, not given back for the game: %x to %x (%u MB)\n", base, end, (end - base) >> 20);
    u64 used_pages = 0, pages = 0, run_start = 0, run_end = 0, last_used = 0;
    u32 runs = 0, regions = 0;
    for (u64 at = base; at < end;) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, at)) || mi.addr + mi.size <= at) break;
        const u64 stop = mi.addr + mi.size < end ? mi.addr + mi.size : end;
        if (regions++ < 12)
            nx2_log("[nx2]   region %x to %x: type %x, access %u, attribute %x\n", at, stop, (u64)mi.type, (u64)mi.perm, (u64)mi.attr);
        if (mi.perm & Perm_R) {
            for (u64 p = at & ~0xFFFull; p < stop; p += 0x1000) {
                const u64 *w = (const u64 *)p;
                bool any = false;
                for (u32 k = 0; k < 512 && !any; k++) any = w[k] != 0;
                pages++;
                if (!any) continue;
                used_pages++, last_used = p;
                if (run_end == p) {
                    run_end = p + 0x1000;
                    continue;
                }
                if (run_end && runs++ < 16) nx2_log("[nx2]   pages in use: %x to %x (%u KB)\n", run_start, run_end, (run_end - run_start) >> 10);
                run_start = p, run_end = p + 0x1000;
            }
        }
        at = stop;
    }
    if (run_end && runs++ < 16) nx2_log("[nx2]   pages in use: %x to %x (%u KB)\n", run_start, run_end, (run_end - run_start) >> 10);
    nx2_log("[nx2] that part: %u MB of the %u MB that can be read hold anything, in %u runs; the last page in use is %u MB from its start (access 0, attribute 1 is memory mapped elsewhere, as this program's code and bss are)\n",
            used_pages >> 8, pages >> 8, (u64)runs, last_used ? (last_used - base) >> 20 : 0);
}
#endif

#if defined(NX2_LAUNCHER)
// The launcher has its own display and starts the log before scanning the card.
// A line in <folder>/step.txt, written with nothing but the C library (no log, no picture: it works even if the port's
// machinery is what is broken). Its last line says how far the launcher got.
void nx2_step(const char *what) {   // (the launcher says each stage this way: a black screen leaves the last line)
    FILE *f = fopen(nx2_log_at("step.txt"), "a");
    if (f) {
        fprintf(f, "%s\n", what);
        fclose(f);
    }
}

void nx2_boot_up(void) {
    nx2_log_start();
    nx2_step("1: the launcher started its log");
    nx2_log("[nx2] " NX2_NAME ": starting the launcher\n");
}

int nx2_launcher_main(int argc, char **argv);   // launcher.c: the list, and the loader is told to load what it picks
int main(int argc, char **argv) { return nx2_launcher_main(argc, argv); }
#else
int main(int argc, char **argv) {
#endif
#ifdef NX2_LAUNCHER
static int port_start(int argc, char **argv) {
#endif
    (void)argc, (void)argv;
    nx2_log_start();
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const u32 hos = hosversionGet();
    nx2_log("[nx2] nx2-recomp, built for %s; Horizon %u.%u.%u; applet type %u; memory %u MB, %u MB used\n",
#ifdef __SWITCH2__
            "Switch 2",
#else
            "Switch",
#endif
            (u64)HOSVER_MAJOR(hos), (u64)HOSVER_MINOR(hos), (u64)HOSVER_MICRO(hos), (u64)appletGetAppletType(), total >> 20, used >> 20);

    // the game's heap: half of what's free, 1 GB at most, in 2 MB steps as the kernel gives it
    // (asked of malloc, not worked out from the kernel's count of free memory: the host library has taken all of it for its own heap
    // by now, and on a Switch 2 that count said 4 MB free of 9120, which left the game none; log, 2026-11-22)
    // Each step said and written to the card before the next: with 1 GB asked of memalign in one go, a Switch 2 closed the program
    // before the log's first write.
    nx2_log_flush();
    // 2.5 GB first, then less by 256 MB at a time: a game asks its allocator for 1.92 GB in one piece at its start, and with
    // 1 GB had a null for it, which it used (crash report, 2026-11-22). A Switch has 3.2 GB for a game in all.
    u64 heap = 2560ull << 20;
    u8 *block = NULL;
    nx2_log("[nx2] the memory handed to this program: %u MB; %u MB of it set aside for the game's heap\n", early_all >> 20, early_size >> 20);
    int live = 0;  // (a Switch 2 game's: its memory is the kernel's to give as the game asks, none set aside)
    if (heap_was) {
        nx2_log("[nx2] of the loader's heap of %u MB, %u MB given back to the kernel for the game's SDK to take as it asks (%x); the host keeps %u MB\n",
                heap_was >> 20, heap_given >> 20, (u64)heap_given_rc, heap_host >> 20);
#ifdef NX2_GAME_MB
        {
            extern char *fake_heap_start;
            loader_part_report(heap_at, (u64)fake_heap_start);
        }
        if (heap_given) {
            // What the game is told it has: what it was built to be given, and not quite all that the kernel has (64 MB are left
            // for what its SDK takes besides: its threads' stacks). Not more than that: with 512 MB left, a game was
            // told of 7554 MB where it had had 7748, and ended as it loaded its world (its heaps are some 7.5 GB together; log,
            // 2026-11-25). A game, which asks the kernel for everything it is told of in one piece, only tries that: it gives
            // it back at once and takes what it needs as it goes.
            // what the kernel has for the game is what was given back here and what the process never holds (above the heap:
            // the SDK's image and stacks, the loader). With the given-back part alone this told of 7736 MB where 63 MB were
            // held; the SDK asked for the whole of it, was refused, and ended at its first AllocateEmm (log, 2026-11-25).
            const u64 slack = 64ull << 20;
            const u64 room = heap_given + (total - used);
            u64 most = GAME_MB << 20;
            const u64 held = room > slack ? (room - slack) & ~0x1FFFFFull : 0;
            if (most > held) most = held;
            nx2_log("[nx2] the game could be given %u MB (%u given back + %u let free); told of %u, built for %u MB\n",
                    room >> 20, heap_given >> 20, (total - used) >> 20, most >> 20, GAME_MB);
            if (most < (1ull << 30)) most = 0;
            if (most) nx2_heap_live(heap_at, heap_host, most);
            if (most) {
                nx2_log("[nx2] the game is told of %u MB: its heap, when it asks for one, is the kernel's own, after the host's part\n", most >> 20);
                live = 1;
            }
        }
#endif
    }
    if (early_block) block = early_block, heap = early_size;
    for (; !live && !block && heap >= (64u << 20); heap = heap > (1ull << 30) ? heap - (256u << 20) : heap >> 1) {
        nx2_log("[nx2] asking for %u MB for the game's heap\n", heap >> 20);
        nx2_log_flush();
        u8 *raw = malloc(heap + 0x200000);
        if (raw) {
            block = (u8 *)(((u64)raw + 0x1FFFFF) & ~0x1FFFFFull);
            break;
        }
    }
    if (!block) heap = 0;
    if (!live) {
        nx2_log("[nx2] %u MB at %p; clearing it\n", heap >> 20, (u64)block);
        nx2_log_flush();
        for (u64 at = 0; at < heap; at += 64u << 20) memset(block + at, 0, heap - at < (64u << 20) ? heap - at : 64u << 20);
        nx2_heap_set(block, heap);
    }
    nx2_log("[nx2] the game's heap is ready\n");
    nx2_log_flush();

    {
        FILE *f = fopen(nx2_at("debug"), "rb");
        if (f) fclose(f), nx2_debug = 1;
        nx2_log("[nx2] the long log is %s (<folder>/debug %s)\n", nx2_debug ? "on" : "off", nx2_debug ? "is there" : "isn't there");
        {  // (<folder>/onecore: the game's threads are left on the core the system gives them, not spread over three; svc.c)
            FILE *one = fopen(nx2_at("onecore"), "rb");
            nx2_onecore = one != NULL;
            if (one) fclose(one);
            FILE *ipc = fopen(nx2_at("ipclog"), "rb");
            nx2_ipclog = ipc != NULL;
            if (ipc) fclose(ipc);
            FILE *pin = fopen(nx2_at("pin"), "rb");
            nx2_pin = pin != NULL;
            if (pin) fclose(pin);
            FILE *nl = fopen(nx2_at("nvnlock"), "rb");
            nx2_nvnlock = nl != NULL;
            if (nl) fclose(nl);
            FILE *bo = fopen(nx2_at("bounce"), "rb");
            nx2_bounce = bo != NULL;
            if (bo) fclose(bo);
            FILE *sw = fopen(nx2_at("stackwatch"), "rb");
            nx2_stackwatch = sw != NULL;
            if (sw) fclose(sw);
            FILE *noplt = fopen(nx2_at("noplt"), "rb");
            nx2_noplt = noplt != NULL;
            if (noplt) fclose(noplt);
            FILE *own = fopen(nx2_at("ownapplet"), "rb");
            nx2_ownapplet = own != NULL;
            if (own) fclose(own);
            // (<folder>/erpt: the console's error reports are looked at and copied to <folder>/reports/, and that is all this run
            // does; erpt.c)
            // (<folder>/control: the game's name, version and icon are asked of the console and written to the card, and that is
            // all this run does; control.c, tools/control.py)
            FILE *co = fopen(nx2_at("control"), "rb");
            if (co) {
                void nx2_control_look(void);
                fclose(co);
                nx2_control_look();
                nx2_log_end();
                heap_back();
                return 0;
            }
            FILE *er = fopen(nx2_at("erpt"), "rb");
            if (er) {
                void nx2_erpt_look(void);
                fclose(er);
                nx2_erpt_look();
                nx2_log_flush();
                nx2_log_end();
                heap_back();
                return 0;
            }
        }
        // <folder>/trace: every call between modules is logged (not just each one's first), from the first call of a function
        // whose name has the file's text in it (an empty file: from the start). For finding where a game ends without a word.
        extern char nx2_trace[96];
        extern int nx2_trace_on;
        {
            extern char nx2_slow[64];
            FILE *slow = fopen(nx2_at("slow"), "rb");
            if (slow) {
                size_t n = fread(nx2_slow, 1, sizeof nx2_slow - 1, slow);
                while (n && (nx2_slow[n - 1] == 10 || nx2_slow[n - 1] == 13 || nx2_slow[n - 1] == ' ')) n--;
                nx2_slow[n] = 0;
                fclose(slow);
            }
        }
        f = fopen(nx2_at("trace"), "rb");
        if (f) {
            size_t n = fread(nx2_trace, 1, sizeof nx2_trace - 1, f);
            while (n && (nx2_trace[n - 1] == '\n' || nx2_trace[n - 1] == '\r' || nx2_trace[n - 1] == ' ')) n--;
            nx2_trace[n] = 0;
            fclose(f);
            nx2_trace_on = n ? 1 : 2;
            nx2_log("[nx2] every call between modules is logged, from %s%s\n", n ? "the first call of a function named like " : "the start", nx2_trace);
        }
        // Calls between modules go straight to the function unless something here wants them: the long log, a trace, <folder>/slow,
        // <folder>/netwatch, or <folder>/plt (the slots alone, for each function's first call in an ordinary log). Through the slots
        // every call of the game's into its SDK saves two dozen registers, takes one of the port's own stacks from a table all the
        // threads share, and calls into the port: a game drew 32 to 47 pictures a second in play, in slow motion, and its 60 with
        // <folder>/noplt there (2026-11-26).
        extern char nx2_slow[64];
        if (!nx2_noplt && !nx2_debug && !nx2_trace_on && !nx2_slow[0]) {
            FILE *plt = fopen(nx2_at("plt"), "rb"), *net = plt ? NULL : fopen(nx2_at("netwatch"), "rb");
            if (plt) fclose(plt);
            if (net) fclose(net);
            if (!plt && !net) nx2_noplt = 1;
        }
        nx2_log("[nx2] calls between modules %s\n", nx2_noplt ? "go straight to the function: none is logged (<folder>/plt, or the long log, has each one's first logged)"
                                                             : "go through the port, which logs each function's first call");
    }
    if (nx2_rom_open()) {
        nx2_crash("the game's RomFS could not be opened");
        nx2_log_end();
        heap_back();
        return 1;
    }
    nx2_save_open();
#ifdef __SWITCH2__
    {  // the game's sound (audio2.c), and the picture's size (gl2.c): both decided before the game's imports are bound
#if defined(NX2_BUILT_NUP) || defined(NX2_PORT_TITLE_ID)
#ifdef NX2_BUILT_NUP
        const u64 audio_title = nx2_built_config.title_id;
#else
        const u64 audio_title = NX2_PORT_TITLE_ID;
#endif
        // (the launcher's "Crash log" setting of the game: each line on the card before the game goes on, from here)
        if (nup_diag_load(audio_title, NUP_DIAG_CRASHLOG)) {
            nx2_log("[nx2] the crash log is on (the launcher's setting of the game): its lines go to <folder>/fast.bin as they come, and aren't waited for\n");
            {
                extern void nx2_log_crash(int on);
                nx2_log_crash(1);
                // (and the checks on stretches of the game's own code, <folder>/checks, are armed from the start: whole.c, svc.c)
                extern volatile int nx2_checks_armed;
                nx2_checks_armed = 1;
            }
        }
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
        {
            extern int nx2_sixty;
            nx2_sixty = nup_diag_load(audio_title, NUP_DIAG_FPS60);
        }
        if (0 && nup_diag_load(audio_title, NUP_DIAG_LOW3D)) {
            extern volatile int nx2_gpu_map_way;
            nx2_gpu_map_way = 1;
            nx2_log("[gpu] the GPU's memory is mapped with its cache (the launcher's setting of the game)\n");
        }
        if (nup_diag_load(audio_title, NUP_DIAG_API)) {
            extern void nx2_api_start(void);
            nx2_api_start();
        }
#endif
        const NupAudioMode mode = nup_audio_load(audio_title);
        const bool use_audio_out = nup_audio_native(audio_title, mode);
        nx2_log("[audio] Audio output setting: %s (%s)\n", nup_audio_name(mode),
                use_audio_out ? "requesting native AudioOut" : "using compatibility behavior");
#elif defined(NX2_GAME_MB)
        const bool use_audio_out = false;
#else
        const bool use_audio_out = true;
#endif
        if (use_audio_out) {
            static Service audio;
            const Result rc = auduOpenAudioOutManager(&audio);
            if (R_SUCCEEDED(rc) && !audio.object_id) nx2_audio_master = audio.session;
            else if (R_SUCCEEDED(rc)) serviceClose(&audio);
            nx2_log("[audio] the Switch 2's audio output manager (aud:u): %x, session %x%s\n", (u64)rc, (u64)audio.session,
                    nx2_audio_master ? ": the game's sound goes to it" : ": not usable, the AudioOut fallback is silent");
        }
#if !defined(NX2_GAME_MB) || defined(NX2_BUILT_NUP)
        // (A port made on the console: only for a Switch game's code, whose SDK asks sm: for audren:u and ends the game when it
        // is refused; a game, a Switch 2, 2026-11-26. A Switch 2 game's SDK has its own way.)
        static Service renderer;
#ifdef NX2_BUILT_NUP
        const Result rc2 = NX2_SWITCH1_CODE ? auduOpenAudioRendererManager(&renderer) : 0xFFFF;
#else
        const Result rc2 = auduOpenAudioRendererManager(&renderer);
#endif
        if (R_SUCCEEDED(rc2) && !renderer.object_id) nx2_audren_master = renderer.session;
        nx2_log("[audio] the Switch 2's audio renderer manager (aud:u): %x, session %x%s\n", (u64)rc2, (u64)renderer.session,
                nx2_audren_master ? ": a game's audio renderer goes to it" : ": not usable");
#endif
        nx2_gl_config();
    }
#endif
    if (nx2_load()) {  // (the modules couldn't be put in memory: said in the log, and back to where this was started from)
        nx2_log_flush();
        nx2_crash("the game's modules could not be put in memory (the log's lines that begin \"[load]\" say which and why)");
        nx2_log_end();
        heap_back();
        return 1;
    }
    // The system gives a program one applet session (appletOE), and the host library opened it at start; the SDK asks for its own
    // (nn::oe::Initialize) and was refused: result 3e880, then Break (log, 2026-11-22). So the host's is closed first, as one
    // homebrew program does before the next is loaded into the same process.
    // Not on a Switch 2: there the SDK's request after this close ended in a fatal error of the system's applet manager (2128-0007,
    // the console had to be forced off; log, 2026-11-22). Left open there, the request is refused and the game stops cleanly.
#ifdef __SWITCH2__
    // (<folder>/ownapplet: a try of the Switch's way for a Switch 2 game's own SDK, which registers by a command of its own kind.)
    if (nx2_ownapplet) {
        nx2_log("[nx2] the host library's applet session is closed (<folder>/ownapplet): the SDK opens and registers its own\n");
        nx2_log_flush();
        appletExit();
        nx2_log("[nx2] closed\n");
        nx2_log_flush();
    }
#endif
#ifndef __SWITCH2__
    appletExit();
    nx2_log("[nx2] the host library's applet session is closed: the SDK opens its own\n");
#endif
    nx2_log_flush();
#ifdef __SWITCH2__
    // The controllers: the host library has its own use of the hid service from its start, and the SDK's was then refused
    // (CreateAppletResource: 82cca; log, 2026-11-22). The host has no use for its own, so it is given up before the game asks.
    nx2_log("[nx2] the host library's hid session: %s\n", serviceIsActive(hidGetServiceSession()) ? "open; closed now" : "not open");
    if (serviceIsActive(hidGetServiceSession())) hidExit();
    nx2_log_flush();
    {
        // A Switch 2 game that draws through its own SDK (<folder>/native): the host library made a window of its own at
        // its start, on the layer the system gives the program, and the SDK then opens that layer too. On a Switch the host's
        // side of all this is closed before the game starts (appletExit, above); here the window and the host's display session
        // are, so that the layer is the SDK's alone, as it is the game's on its console.
        FILE *native = fopen(nx2_at("native"), "rb");
        int is_native = native != NULL;
        if (native) fclose(native);
#ifdef NX2_BUILT_NUP
        if (!NX2_SWITCH1_CODE) is_native = 1;
#elif defined(NX2_GAME_MB)
        is_native = 1;  // (built as a Switch 2 game, tools/build.py: the file is for a try with any other)
#endif
        if (is_native) {
            extern void __nx_win_exit(void);
            __nx_win_exit();
            nx2_log("[nx2] the host library's window and display session are closed: the game's SDK opens its own\n");
            nx2_log_flush();
        }
    }
    nx2_host_capture();
#endif
    nx2_start(envGetMainThreadHandle());
    nx2_log_end();
    heap_back();
    return 0;
}
