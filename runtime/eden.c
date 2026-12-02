// A Switch game's graphics by Eden's graphics core (an emulator's: its emulation of the Switch's GPU, drawn with Vulkan), in place
// of the port's own answering of NVN (nvn2.c). Tried with a file named `eden` in the game's folder, in a port built with Eden's
// core linked in (NX2_EDEN: tools/edencore.py, build/eden-glue).
//
// How. The game's own graphics driver, in its SDK, is left to run. It asks the system for the graphics service, nvdrv, which a
// Switch 2 refuses a homebrew program: the port answers that with a session of its own (a handle of the console's that is only
// a name), and every request the driver then makes of that session is answered by Eden's service (build/eden-glue/port.cpp),
// which is what an emulator does for a game. Eden's GPU then draws what the driver tells the GPU to.
//
// This file is the port's side: what Eden's side asks of the console, kept apart from Eden's code because the console's header
// and Eden's name some of the same things differently.
//
// Where it stands: the first of it. The driver's requests to nvdrv are answered; what it asks of the display (vi and the
// buffers a picture is handed over in) is not Eden's yet, and how Eden learns that a game wrote to memory it has read isn't
// decided.
#ifdef __SWITCH2__
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "nx2.h"
#ifdef NX2_BUILT_NUP
#include "nupbuilt.h"  // (whether the game is a Switch's: NX2_SWITCH1_CODE)
#endif

int nx2_eden_on;  // the game's graphics are Eden's (<folder>/eden is there, and the port has Eden's core)

#ifdef NX2_EDEN
int nx2_eden_boot(unsigned long long heap);                  // (build/eden-glue/port.cpp)
int nx2_eden_request(const char *name, unsigned handle, unsigned char *m);  // (the same)
u64 nx2_game_heap(void);                                     // (svc.c)
#ifdef NX2_BUILT_NUP
#include "nupbuilt.h"
#endif
void nx2_eden_home(const char *folder);                      // (build/eden-glue/c_names.cpp)
void nx2_session_named(u32 handle, const char *name);        // (svc.c)
void nx2_on_stack(const u64 *c, u32 count, void (*fn)(const u64 *, u32), void *top);  // (nvn2.c)

// ---------------------------------------------------------------- what Eden's side asks of the console
unsigned long long nx2_eden_title;  // (the game's, for what is kept of its shaders)
void nx2_port_log(const char *text) { nx2_log("[eden] %s\n", text); }
void *nx2_port_window(unsigned width, unsigned height) {
    nwindowSetDimensions(nwindowGetDefault(), width, height);
    return nwindowGetDefault();
}
// Handles of the port's own making. A session Eden answers, and each event Eden hands the game, is a number the port makes up:
// one the kernel never gives out (its own are an index and a count in 30 bits; these have bit 30 set), so that it can't be
// taken for one of the kernel's. The kernel is never asked for an event: asked, by the port itself, the console ended the
// program at once, twice (svc.c's note of 2026-11-26), and again at this code's first try, when a session's handle was to be one
// end of an event (the log ended with the driver's memory made and no word after; 2026-11-27). So what a game does with such
// a handle is answered here (nx2_eden_svc, which svc.c asks first): waiting on it, signalling, clearing and closing it. A
// request sent to one never reaches the kernel either: svc.c gives it to Eden by the session's name.
enum { MADE = 512, MADE_FIRST = 0x7EDE0000 };
static struct {
    volatile u8 used, signalled;
    volatile u64 signalled_at, cleared_at;  // (ticks; for a stall's report)
} made[MADE];
// (changes at every signal and every close: what a wait on the port's handles alone sleeps on, by the kernel's wait on an
// address, so a signal wakes it at once; build/fix_wait.py)
static volatile s32 made_turn;
static void made_wake(void) {
    __atomic_add_fetch(&made_turn, 1, __ATOMIC_ACQ_REL);
    svcSignalToAddress((void *)&made_turn, SignalType_Signal, 0, -1);
}
// (how a handle of the port's stands, for a stall's report: 0 if it isn't one)
int nx2_made_state(u64 handle, int *signalled, u64 *signalled_ms, u64 *cleared_ms) {
    if (handle < MADE_FIRST || handle >= MADE_FIRST + MADE) return 0;
    const u64 now = armGetSystemTick();
    const u64 s = made[handle - MADE_FIRST].signalled_at, c = made[handle - MADE_FIRST].cleared_at;
    *signalled = made[handle - MADE_FIRST].used ? made[handle - MADE_FIRST].signalled : -1;
    *signalled_ms = s ? armTicksToNs(now - s) / 1000000 : ~0ull, *cleared_ms = c ? armTicksToNs(now - c) / 1000000 : ~0ull;
    return 1;
}
static int is_made(u64 handle) { return handle >= MADE_FIRST && handle < MADE_FIRST + MADE && made[handle - MADE_FIRST].used; }
static u32 make(void) {
    for (u32 k = 0; k < MADE; k++)
        if (!__atomic_exchange_n(&made[k].used, 1, __ATOMIC_ACQUIRE)) {
            made[k].signalled = 0;
            return MADE_FIRST + k;
        }
    nx2_log("[eden] no more handles of the port's own are to be had (%u in use)\n", (u64)MADE);
    return 0;
}
// (an event: one number is both its ends, the one Eden signals and the one a game waits on)
int nx2_port_event(unsigned *written, unsigned *waited) {
    const u32 h = make();
    *written = *waited = h;
    return h ? 0 : -1;
}
void nx2_port_signal(unsigned written) {
    if (!is_made(written)) return;
    made[written - MADE_FIRST].signalled_at = armGetSystemTick();
    __atomic_store_n(&made[written - MADE_FIRST].signalled, 1, __ATOMIC_RELEASE);
    made_wake();
}
// (the time, in nanoseconds since the console started: Eden's side counts pictures a second by it)
unsigned long long nx2_port_now(void) { return armTicksToNs(armGetSystemTick()); }
void nx2_port_clear(unsigned waited) {
    if (!is_made(waited)) return;
    made[waited - MADE_FIRST].cleared_at = armGetSystemTick();
    __atomic_store_n(&made[waited - MADE_FIRST].signalled, 0, __ATOMIC_RELEASE);
}
// (a session: only a name for svc.c to know the requests made of it by)
unsigned nx2_port_session(const char *name) {
    const u32 h = make();
    if (h) nx2_session_named(h, name);
    return h;
}
// A system call of the game's that names a handle of the port's own. 1: answered here (r is the call's registers, as svc.c has
// them: what the call is given in r[0] up, and what it gives back the same).
int nx2_eden_svc(u64 *r, u32 n) {
    switch (n) {
    case 0x16:  // CloseHandle
        if (!is_made(r[0])) return 0;
        __atomic_store_n(&made[r[0] - MADE_FIRST].used, 0, __ATOMIC_RELEASE);
        made_wake();  // (a wait on it is told it is gone)
        r[0] = 0;
        return 1;
    case 0x11:  // SignalEvent
        if (!is_made(r[0])) return 0;
        nx2_port_signal((u32)r[0]);
        r[0] = 0;
        return 1;
    case 0x12:  // ClearEvent
        if (!is_made(r[0])) return 0;
        nx2_port_clear((u32)r[0]);
        r[0] = 0;
        return 1;
    case 0x17:  // ResetSignal: cleared if it was signalled, refused if it wasn't
        if (!is_made(r[0])) return 0;
        r[0] = __atomic_exchange_n(&made[r[0] - MADE_FIRST].signalled, 0, __ATOMIC_ACQ_REL) ? 0 : 0xFA01;
        return 1;
    case 0x18: {  // WaitSynchronization(out index, handles, how many, how long): any of them the port's?
        const u32 *handles = (const u32 *)r[1];
        const u32 count = (u32)r[2];
        const s64 timeout = (s64)r[3];
        if (!handles || !count || count > 64) return 0;
        u32 real[64], place[64], nreal = 0, mine = 0;
        for (u32 k = 0; k < count; k++) {
            if (is_made(handles[k])) mine++;
            else real[nreal] = handles[k], place[nreal++] = k;
        }
        if (!mine) return 0;
        // The port's are looked at a thousand times a second; between looks the kernel's own, if any, are waited on. (A game
        // that cancels the wait from another thread is heard through the kernel's, where there are any.)
        const u64 began = armGetSystemTick();
        u64 mine_mask = 0;
        for (u32 k = 0; k < count; k++)
            if (is_made(handles[k])) mine_mask |= 1ull << k;
        static int address_wait = 1;  // (0 once the kernel has refused it: the looks a millisecond apart, as before)
        for (;;) {
            const s32 turn = __atomic_load_n(&made_turn, __ATOMIC_ACQUIRE);  // (read before the looks: a signal after them changes it)
            for (u32 k = 0; k < count; k++) {
                if (!(mine_mask >> k & 1)) continue;
                if (!is_made(handles[k])) {  // (closed under the wait: the game is told, as the kernel would tell it)
                    r[0] = 0xE401;
                    return 1;
                }
                if (__atomic_load_n(&made[handles[k] - MADE_FIRST].signalled, __ATOMIC_ACQUIRE)) {
                    r[0] = 0, r[1] = k;
                    return 1;
                }
            }
            const u64 gone = armTicksToNs(armGetSystemTick() - began);
            if (timeout >= 0 && gone >= (u64)timeout) {
                r[0] = 0xEA01;  // timed out
                return 1;
            }
            u64 slice = 1000000;
            if (timeout >= 0 && (u64)timeout - gone < slice) slice = (u64)timeout - gone;
            if (nreal) {
                s32 index = -1;
                const Result rc = svcWaitSynchronization(&index, real, (s32)nreal, slice);
                if (R_SUCCEEDED(rc) && index >= 0 && (u32)index < nreal) {
                    r[0] = 0, r[1] = place[index];
                    return 1;
                }
                if (rc != 0xEA01) {  // (cancelled, or a handle the kernel refuses: the game is told as it would have been)
                    r[0] = rc;
                    return 1;
                }
            } else if (address_wait) {
                // (asleep until a signal or a close, or the wait's own time; a tenth of a second at most, in case a wake is missed)
                s64 most = 100000000;
                if (timeout >= 0 && (u64)timeout - gone < (u64)most) most = (s64)((u64)timeout - gone);
                const Result rc = svcWaitForAddress((void *)&made_turn, ArbitrationType_WaitIfEqual, turn, most);
                if (rc && rc != 0xEA01 && rc != 0xFA01) {
                    address_wait = 0;
                    nx2_log("[eden] the kernel's wait on an address is refused (%x): the port's events are looked at a thousand times a second, as before\n", (u64)rc);
                }
            } else svcSleepThread((s64)slice);
        }
    }
    default: return 0;
    }
}

// ---------------------------------------------------------------- a request, given to Eden
// One at a time, and on a stack of the port's: a game's threads have little, and Eden goes deep. Eden is started with the first.
static volatile int busy;
static int state;  // 0: not started; 1: up; -1: it couldn't be started
static struct {
    const char *name;
    u32 handle;
    u8 *m;
    int answered;
} job;
static void on_stack(const u64 *c, u32 count) {
    (void)c, (void)count;
    if (!state) {
        const u64 heap = nx2_game_heap();
        nx2_log("[eden] Eden's graphics core is started, at the driver's first request (the game's heap begins at %x)\n", heap);
        nx2_log_flush();
        // (What Eden and the Vulkan driver under it say goes to the C library's error stream, which a port has nowhere for:
        // kept in <folder>/eden-stderr.txt, each line as it is said. A run ended when a wait on the GPU came back with an
        // error, and the driver's own word for why was lost; log, 2026-11-27.)
        remove(nx2_log_at("eden-stderr.prev.txt"));
        rename(nx2_log_at("eden-stderr.txt"), nx2_log_at("eden-stderr.prev.txt"));  // (the run before this one's is kept: why the GPU was lost is in it)
        if (freopen(nx2_log_at("eden-stderr.txt"), "w", stderr)) setvbuf(stderr, NULL, _IONBF, 0);
        // (Eden keeps a log of its own, in a folder under the one it takes for the user's: made here, each part of the way,
        // since Eden makes only the last. Without it Eden's log was never written, and what Eden itself made of a fault was
        // not to be read; 2026-11-27.)
        {
            static const char *const way[] = {"", "/.local", "/.local/share", "/.local/share/eden", "/.local/share/eden/log", "/.local/share/eden/dump",
                                              "/.cache", "/.cache/eden", "/.cache/eden/shader", "/.cache/eden/shader/0100f2c0115b6000", "/.config", "/.config/eden"};
            for (unsigned k = 0; k < sizeof way / sizeof *way; k++) {
                char path[300];
                snprintf(path, sizeof path, "%s%s", nx2_at("eden-data"), way[k]);  // (not <folder>/eden: that name is the file that turns Eden on)
                mkdir(path, 0777);
            }
            nx2_eden_home(nx2_at("eden-data"));  // (in the game's own folder: <folder>/eden-data/.local/share/eden/log/eden_log.txt is Eden's log)
        }
        nx2_log("[eden] the console's timer counts %u a second (a Switch's: 19200000)" "\n", (u64)armGetSystemTickFreq());
#ifdef NX2_BUILT_NUP
        nx2_eden_title = nx2_built_config.title_id;
#endif
        const int rc = nx2_eden_boot(heap);
        state = rc ? -1 : 1;
        nx2_log("[eden] its start: %s (%d)\n", rc ? "FAILED: the driver's requests go unanswered" : "done", (s64)rc);
        nx2_log_flush();
    }
    job.answered = state == 1 ? nx2_eden_request(job.name, job.handle, job.m) : 0;
}
// A request to a session of nvdrv's, in the message buffer m. 1: answered there.
// (As the host: Eden's code, and the C and C++ libraries under it, keep a thread's own data where a thread of the game's has
// the SDK's. Run on a game's thread as it was, Eden's start asked the C library for the folder it is in and the library, finding
// no record of the thread, ended the program: libnx's "bad reent", 1959; log, 2026-11-27. So it is run through nx2_host_call,
// as the port's own drawing was.)
static void run_as_host(void) {
    enum { ROOM = 8 << 20 };
    static u8 *stack;
    if (!stack) stack = malloc(ROOM);
    if (stack) nx2_on_stack(NULL, 0, on_stack, stack + ROOM - 64);
}
int nx2_eden_ipc(const char *name, u32 handle, u8 *m) {
    static void (*hosted)(void);
    while (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(50000);
    if (!hosted) hosted = (void (*)(void))nx2_through_host(run_as_host);
    // (Eden is given a copy of the request, and its answer is copied back. The request lies in the thread's message buffer,
    // which is also where anything the host's libraries ask of the system on this thread is written: Eden's start does
    // so, and the driver's first request was found written over when the start was done, and couldn't be taken apart;
    // log, 2026-11-27.)
    static u8 copy[0x100];
    memcpy(copy, m, sizeof copy);
    job.name = name, job.handle = handle, job.m = copy, job.answered = 0;
    if (hosted) hosted();
    const int answered = job.answered;
    if (answered) memcpy(m, copy, sizeof copy);
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
    return answered;
}
#endif

// Looked at once, before the game's graphics are bound: is this game's to be Eden's?
void nx2_eden_look(void) {
    static int looked;
    if (looked) return;
    looked = 1;
#ifdef NX2_EDEN
    {
        // (<folder>/trial: a run of experiments on the one draw the GPU gives up on; build/eden-glue/trail.cpp)
        extern void nx2_eden_trial_set(int on);
        FILE *trial = fopen(nx2_at("trial"), "rb");
        if (trial) {
            fclose(trial);
            nx2_eden_trial_set(1);
            nx2_log("[eden] <folder>/trial is there: the draws that have the textures in doubt are steps of a trial, each said before it is handed to the GPU\n");
        }
    }
    {
        // (<folder>/trail-each: every draw handed to the GPU by itself; build/eden-glue/trail.cpp)
        extern void nx2_eden_trail_set_each(int on);
        FILE *each = fopen(nx2_at("trail-each"), "rb");
        if (each) {
            fclose(each);
            nx2_eden_trail_set_each(1);
            nx2_log("[eden] <folder>/trail-each is there: every draw is handed to the GPU by itself and waited for (very slow)\n");
        }
    }
    {
        // (<folder>/fps: the pictures a second shown at the lower right. <folder>/gpuwait: each piece of the GPU's work waited
        // for, as before launcher 55. Each has its switch to tell which of the two made a game crawl; build/add_switches.py)
        extern void nx2_eden_fps_set(int on);
        extern void nx2_eden_gpuwait_set(int on);
        extern void nx2_eden_nocalm_set(int on);
        extern void nx2_eden_accurate_set(int on);
        FILE *nocalm = fopen(nx2_at("nocalm"), "rb"), *accurate = fopen(nx2_at("accurate"), "rb");
        if (nocalm) fclose(nocalm), nx2_eden_nocalm_set(1);
        if (accurate) fclose(accurate), nx2_eden_accurate_set(1);
        {
            extern void nx2_svc_where_set(int on);
            FILE *where = fopen(nx2_at("where"), "rb");
            if (where) fclose(where), nx2_svc_where_set(1);
        }
        nx2_log("[eden] what stays unchanged is %s (<folder>/nocalm); Eden's accuracy is %s (<folder>/accurate)\n", nocalm ? "looked at every time" : "skipped",
                accurate ? "High" : "Low");
        FILE *fps = fopen(nx2_at("fps"), "rb"), *wait = fopen(nx2_at("gpuwait"), "rb");
        if (fps) fclose(fps), nx2_eden_fps_set(1);
        if (wait) fclose(wait), nx2_eden_gpuwait_set(1);
        nx2_log("[eden] the pictures a second are %s (<folder>/fps); each piece of the GPU's work is %s (<folder>/gpuwait)\n", fps ? "shown" : "not shown",
                wait ? "waited for" : "not waited for");
    }
#endif
    FILE *file = fopen(nx2_at("eden"), "rb");
#if defined(NX2_EDEN) && defined(NX2_BUILT_NUP)
    // (Every Switch game is Eden's, in a port that has Eden's core: a game made for the Switch draws through the Switch's own
    // graphics driver, which is what Eden answers, whichever of NVN and OpenGL the game speaks to that driver. A file named
    // `noeden` in the game's folder leaves that game to the port's own graphics, as before.)
    if (!file && NX2_SWITCH1_CODE) {
        // (The launcher's "Graphics" setting of the game says which, when it isn't Auto: 1 Eden's, 2 the port's own. Auto goes
        // by the file, as before there was a setting.)
        extern int nup_graphics_load(uint64_t title_id);  // (nupsettings.h's NupGraphicsMode)
        int chosen = nup_graphics_load(nx2_built_config.title_id);
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
        extern u32 nx2_recover_way(void);
        if (nx2_recover_way() == 5) {  // (the other graphics, after crashes: recover.h)
            FILE *none = chosen ? NULL : fopen(nx2_at("noeden"), "rb");
            chosen = chosen == 2 || none ? 1 : 2;
            if (none) fclose(none);
            nx2_log("[recover] the graphics are the other ones for this run: %s\n", chosen == 1 ? "Eden" : "Native");
        }
#endif
        if (chosen == 2) {
            nx2_log("[eden] the launcher's Graphics setting of this game is Native: it is left to the port's own graphics\n");
            return;
        }
        FILE *not = chosen == 1 ? NULL : fopen(nx2_at("noeden"), "rb");
        if (chosen == 1) nx2_log("[eden] the launcher's Graphics setting of this game is Eden\n");
        if (not) {
            fclose(not);
            nx2_log("[eden] <folder>/noeden is there: this Switch game is left to the port's own graphics\n");
            return;
        }
        nx2_eden_on = 1;
        nx2_log("[eden] a Switch game: its own graphics driver is left to run, and what it asks of the graphics service is answered by Eden's graphics core (<folder>/noeden: the port's own graphics instead)\n");
        return;
    }
#endif
    if (!file) return;
    fclose(file);
#ifdef NX2_EDEN
    nx2_eden_on = 1;
    nx2_log("[eden] <folder>/eden is there: the game's own graphics driver is left to run, and what it asks of the graphics service is answered by Eden's graphics core\n");
#else
    nx2_log("[eden] <folder>/eden is there, but this port was built without Eden's graphics core: the port's own graphics, as ever\n");
#endif
}
#else
int nx2_eden_on;
void nx2_eden_look(void) {}
#endif
