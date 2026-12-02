// The ways this program's own side can end it, said before they do: the host library ends the program (a "break" to the kernel) when
// something of its own fails, and the C library's abort does the same. To the console that is the game closed "because of an
// error", and to the log it was nothing: only the game's own system calls are watched (svc.c). Each of these is reached through
// the linker's --wrap (tools/build.py), says who called and with what, and goes on to the real one.
#include <string.h>
#include <stdlib.h>
#include <switch.h>

#include "nx2.h"
#ifdef NX2_LAUNCHER
// (no game is linked into the launcher: what nx2.h's where/through need, empty)
Nx2Module nx2_modules[1];
const u32 nx2_module_count = 0;

#endif
void nx2_log(const char *fmt, ...);
void nx2_log_flush(void);

// (build/eden-glue/trail.cpp, in a runtime with Eden: which GPU work was under way, said before the program ends)
__attribute__((weak)) void nx2_eden_trail_said(void);

static void said(const char *what, u64 a, u64 b, u64 c, void *from) {
    static u32 threads;  // (a thread of the port's that ends: each shader translated has one)
    if (what && what[0] == 's' && what[3] == 'E' && what[7] == 'T' && ++threads > 3) return;
    const char *m = "?";
    u64 o = (u64)from;
#ifdef NX2_LAUNCHER
    m = NX2_NAME, o = (u64)from - (u64)&said;   // (no game is in this program to say where from)
#else
    nx2_where((u64)from, &m, &o);
#endif
    nx2_log("[host] the port's own side ends the program: %s (%x, %x, %x), called from %s+%x (address %p)\n", what, a, b, c, m, o, (u64)from);
#ifndef NX2_LAUNCHER
    const u64 *frame = __builtin_frame_address(1);
    for (int k = 0; k < 10 && frame && !((u64)frame & 15) && (u64)frame > 0x10000; k++) {
        const char *fm = "?";
        u64 fo = frame[1];
        nx2_where(frame[1], &fm, &fo);
        nx2_log("[host]   called from %s+%x (address %p)\n", fm, fo, frame[1]);
        if (frame[0] <= (u64)frame) break;
        frame = (const u64 *)frame[0];
    }
#endif
}

// (the threads the port's own side and its libraries make, for the watcher: loader.c's flight_loop. The game's are in svc.c.)
u32 nx2_host_threads[64];
volatile int nx2_host_thread_core = -1;  // (a video decoder's helpers, made by its library: gl2.c)
Result __real_svcCreateThread(Handle *out, void *entry, void *arg, void *stack_top, int prio, int cpuid);
Result __wrap_svcCreateThread(Handle *out, void *entry, void *arg, void *stack_top, int prio, int cpuid) {
    static u32 next;
    extern volatile int nx2_host_thread_core;
    const int core = __atomic_load_n(&nx2_host_thread_core, __ATOMIC_RELAXED);
    Result rc = core >= 0 && cpuid == -2 ? __real_svcCreateThread(out, entry, arg, stack_top, prio, core) : 1;
    if (R_FAILED(rc)) rc = __real_svcCreateThread(out, entry, arg, stack_top, prio, cpuid);
    if (R_SUCCEEDED(rc) && out) {
        // (in the place of one that has ended: each shader translated has a thread, and they pushed out all that stay)
        u32 k = 0;
        for (s32 prio_ = 0; k < 64 && nx2_host_threads[k] && R_SUCCEEDED(svcGetThreadPriority((u32 *)&prio_, nx2_host_threads[k])) && nx2_host_threads[k] != *out; k++) {}
        nx2_host_threads[k < 64 ? k : __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED) % 64] = *out;
    }
    return rc;
}
Result __real_svcBreak(u32 reason, uintptr_t address, uintptr_t size);
Result __wrap_svcBreak(u32 reason, uintptr_t address, uintptr_t size) {
    if (nx2_eden_trail_said) nx2_eden_trail_said();  // (not for a thread's end: one of the port's ends as it starts)
    said("svcBreak", reason, size == 4 && address ? *(const u32 *)address : address, size, __builtin_return_address(0));
    return __real_svcBreak(reason, address, size);
}

void __real_svcExitProcess(void);
void __wrap_svcExitProcess(void) {
    said("svcExitProcess", 0, 0, 0, __builtin_return_address(0));
    __real_svcExitProcess();
    for (;;) {}
}

void __real_svcReturnFromException(Result res);
void __wrap_svcReturnFromException(Result res) {
    said("svcReturnFromException", res, 0, 0, __builtin_return_address(0));
    __real_svcReturnFromException(res);
    for (;;) {}
}

void __real_abort(void);
void __wrap_abort(void) {
    if (nx2_eden_trail_said) nx2_eden_trail_said();
    said("abort", 0, 0, 0, __builtin_return_address(0));
    __real_abort();
    for (;;) {}
}

void __real_svcExitThread(void);
void __wrap_svcExitThread(void) {
    // (a thread of the port's own that ends: said, since none is meant to while the game runs)
    said("svcExitThread (a thread of the port's ends)", 0, 0, 0, __builtin_return_address(0));
    __real_svcExitThread();
    for (;;) {}
}

// pthread_once: the C library's takes one lock for all of them and, when it has run one, wakes whoever waits by asking the kernel.
// The host's driver runs one for each lock it makes, several to a buffer: a sixth of the time of drawing Hades 2 was that
// (the profiler, 2026-11-30). The states are the library's own: 0 not done, 1 being done, 2 done.
int __real_pthread_once(void *once, void (*fn)(void));
// The stack of a thread the host's libraries make for themselves: the C library gives one 128 KB where none is asked for, as these don't. The
// graphics driver compiles shaders on such threads, and goes down as far as a shader's code is nested: Tears of the Kingdom's second compute
// shader ended the program there (its last record: such a thread in nak_nir_lower_cf; log, 2026-12-01). The same compiler on the drawing's
// thread has 4 MB.
#ifdef __SWITCH2__
// How the driver maps memory for the GPU: counted, and for a probe's own buffer told otherwise (nvn2.c: gpu_memory).
#include <switch2/services/gsv.h>
volatile int nx2_gpu_map_way;  // (0: as the driver says; 1: with the GPU's cache; 2: without)
u32 nx2_gpu_maps[2];
u64 nx2_gpu_mapped[2];
Result __real_gsvGpuMap(GsvGpu *g, const GsvGpuMapping *mapping, u32 slot, u8 *out_kind);
Result __wrap_gsvGpuMap(GsvGpu *g, const GsvGpuMapping *mapping, u32 slot, u8 *out_kind) {
    GsvGpuMapping m = *mapping;
    if (nx2_gpu_map_way) m.gpu_cacheable = nx2_gpu_map_way == 1;
    __atomic_add_fetch(&nx2_gpu_maps[m.gpu_cacheable], 1, __ATOMIC_RELAXED), __atomic_add_fetch(&nx2_gpu_mapped[m.gpu_cacheable], m.size, __ATOMIC_RELAXED);
    return __real_gsvGpuMap(g, &m, slot, out_kind);
}
#else
volatile int nx2_gpu_map_way;
u32 nx2_gpu_maps[2];
u64 nx2_gpu_mapped[2];
#endif
int __real___syscall_thread_create(void *thread, void *(*fn)(void *), void *arg, void *stack, size_t size);
int __wrap___syscall_thread_create(void *thread, void *(*fn)(void *), void *arg, void *stack, size_t size) {
    return __real___syscall_thread_create(thread, fn, arg, stack, !stack && size < (8u << 20) ? 8u << 20 : size);
}
// The threads the host's OpenGL makes are known by the names of the queues they work for: the one that does a context's work beside the one that
// asks for it ("gdrv"), and the one that hands it to the GPU ("zfq"). Like every thread of the C library's they have priority 3B, the lowest there
// is, and were put aside for each of the game's: the drawing waited for them. (Those that build shaders stay as they are, below all else.)
// What Mesa is asked to run is two steps in (its own start, of a thread of its own, of a queue's: {queue, number}, and a queue begins with its
// name); each step is looked at only where there is memory to be read.
int __real_pthread_create(void *thread, const void *attr, void *(*fn)(void *), void *arg);
static int host_readable(u64 at) {
    MemoryInfo mi;
    u32 pi;
    return at && !(at & 7) && R_SUCCEEDED(svcQueryMemory(&mi, &pi, at)) && (mi.perm & Perm_R) && mi.addr + mi.size >= at + 16;
}
typedef struct {
    void *(*fn)(void *);
    void *arg;
    char name[16];
} HostStart;
static void *host_start(void *given) {
    HostStart s = *(HostStart *)given;
    free(given);
    const int work = strstr(s.name, "gdrv") != NULL, hands = strstr(s.name, "zfq") != NULL;
    Result a = 0, b = 0;
#ifdef __SWITCH2__
    if (work || hands) {
        a = svcSetThreadCoreMask(CUR_THREAD_HANDLE, work ? 4 : 3, 0x38);
        b = svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2B);
    }
#endif
    static u32 said;
    if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 24) nx2_log("[host] a thread of the host's OpenGL: %s%s (%x, %x)\n", s.name, work ? ", which does the drawing's work: core 4 preferred, priority 2B" : hands ? ", which hands it to the GPU: core 3 preferred, priority 2B" : "", (u64)a, (u64)b);
    return s.fn(s.arg);
}
int __wrap_pthread_create(void *thread, const void *attr, void *(*fn)(void *), void *arg) {
    const u64 *one = arg, *two, *three;
    const char *name;
    HostStart *s;
    if (host_readable((u64)one) && host_readable((u64)(two = (const u64 *)one[1])) && host_readable((u64)(three = (const u64 *)two[1])) && host_readable((u64)(name = (const char *)three[0]))) {
        u32 n = 0;
        while (n < 14 && name[n] > 32 && name[n] < 127) n++;
        if (n >= 2 && n < 14 && !name[n] && (s = malloc(sizeof *s))) {
            s->fn = fn, s->arg = arg;
            memcpy(s->name, name, n), s->name[n] = 0;
            const int rc = __real_pthread_create(thread, attr, host_start, s);
            if (rc) free(s);
            return rc;
        }
    }
    return __real_pthread_create(thread, attr, fn, arg);
}
int __wrap_pthread_once(void *once, void (*fn)(void)) {
    if (!once || !fn) return __real_pthread_once(once, fn);
    volatile u32 *state = once;
    for (;;) {
        u32 was = __atomic_load_n(state, __ATOMIC_ACQUIRE);
        if (was >= 2) return 0;
        if (!was && __atomic_compare_exchange_n(state, &was, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
            fn();
            __atomic_store_n(state, 2, __ATOMIC_RELEASE);
            return 0;
        }
        if (was == 1) svcSleepThread(20000);
    }
}
