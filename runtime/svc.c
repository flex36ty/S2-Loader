// The game's system calls. Both consoles run Horizon, so most of them are the host's own and go through as they are: threads, locks,
// events, time, and the messages to the system's services. Answered here are the ones where this program stands between the game and
// the system: the heap (the host's is this program's own), the ends (exit, break), and the debug string. Every number is counted, and
// its first uses logged with where in the game they came from, which is the map of what a game needs.
// Runs on the game's threads: no C library, no thread-local storage (see log.c).
#include <switch.h>

#include "nx2.h"
#ifdef NX2_BUILT_NUP
#include "nupbuilt.h"
#include "zelda_probe.h"
#endif

static u8 *heap_base;
static u64 heap_max, heap_now;
void nx2_heap_set(void *base, u64 size) { heap_base = base, heap_max = size; }
// A Switch 2 game's (main.c): no block is set aside. The kernel's heap is the host's part alone, `host` bytes from `base`, and the
// game's SetHeapSize makes it larger by what the game asks: the game's heap is what comes after the host's part. `most` is what
// the game is told it has, and the most it may ask as a heap.
static u64 live_base, live_host;
void nx2_heap_live(u64 base, u64 host, u64 most) { live_base = base, live_host = host, heap_max = most; }
// (where the game's heap begins, as the game is told: eden.c)
u64 nx2_game_heap(void) { return live_base ? live_base + live_host : (u64)heap_base; }

#if defined(NX2_LAUNCHER) || defined(NX2_NUP)
// (no game is linked into the launcher, and a --nup port's game is in the container: nothing is in the program's own domain)
#endif
static u32 counts[0xC0];

static const char *name_of(u32 n) {
    switch (n) {
    case 0x01: return "SetHeapSize";
    case 0x02: return "SetMemoryPermission";
    case 0x03: return "SetMemoryAttribute";
    case 0x04: return "MapMemory";
    case 0x05: return "UnmapMemory";
    case 0x06: return "QueryMemory";
    case 0x07: return "ExitProcess";
    case 0x08: return "CreateThread";
    case 0x09: return "StartThread";
    case 0x0A: return "ExitThread";
    case 0x0B: return "SleepThread";
    case 0x0C: return "GetThreadPriority";
    case 0x0D: return "SetThreadPriority";
    case 0x0E: return "GetThreadCoreMask";
    case 0x0F: return "SetThreadCoreMask";
    case 0x10: return "GetCurrentProcessorNumber";
    case 0x11: return "SignalEvent";
    case 0x12: return "ClearEvent";
    case 0x13: return "MapSharedMemory";
    case 0x14: return "UnmapSharedMemory";
    case 0x15: return "CreateTransferMemory";
    case 0x16: return "CloseHandle";
    case 0x17: return "ResetSignal";
    case 0x18: return "WaitSynchronization";
    case 0x19: return "CancelSynchronization";
    case 0x1A: return "ArbitrateLock";
    case 0x1B: return "ArbitrateUnlock";
    case 0x1C: return "WaitProcessWideKeyAtomic";
    case 0x1D: return "SignalProcessWideKey";
    case 0x1E: return "GetSystemTick";
    case 0x1F: return "ConnectToNamedPort";
    case 0x21: return "SendSyncRequest";
    case 0x22: return "SendSyncRequestWithUserBuffer";
    case 0x24: return "GetProcessId";
    case 0x25: return "GetThreadId";
    case 0x26: return "Break";
    case 0x27: return "OutputDebugString";
    case 0x28: return "ReturnFromException";
    case 0x29: return "GetInfo";
    case 0x2C: return "MapPhysicalMemory";
    case 0x2D: return "UnmapPhysicalMemory";
    case 0x32: return "SetThreadActivity";
    case 0x33: return "GetThreadContext3";
    case 0x34: return "WaitForAddress";
    case 0x35: return "SignalToAddress";
    default: return "?";
    }
}

// where in the game the call is: the thunk that brought it ends in a branch back to the instruction after it (tools/relink.py)
static void site_of(const u64 *regs, const char **module, u64 *offset) {
    *module = "?", *offset = 0;
    const u32 *back = (const u32 *)(regs[19] + 4);  // x30 as nx2_svc_entry was called: in the thunk, before its ldp and its b
    if ((*back & 0xFC000000u) != 0x14000000u) return;
    s64 d = (s64)(*back & 0x03FFFFFFu);
    if (d & 0x02000000) d -= 0x04000000;
    nx2_where((u64)back + (u64)(d * 4) - 4, module, offset);
}

// ---------------------------------------------------------------- the messages to the system's services
// Which service a handle is a session of, as far as the game's own messages say: sm:'s GetService names one, and a session a service
// hands back is named after the one that gave it and the command that asked.
// The table is what the port's own answers go by (the file system's sessions get the game's files and saved data from the card), so a
// name must hold for as long as its handle does. It didn't: with 96 places filled in turn, the 97th session a game opened took the
// place of the oldest, and a game, which opens that many, had its file system session forgotten. Its
// next read of the game's files went to the system as it was, which closed the session, and the SDK ended the game (25a0b; log,
// 2026-11-23). Worse could have followed: a request about saved data sent on without its folder acts on the card's root. So: a
// place is freed when its handle is closed, there are many more of them, and the ones the port answers for are never given up.
#define SESSIONS 1024
static struct {
    u32 handle;
    char name[28];
} sessions[SESSIONS];
static u32 session_next, session_lock;
u32 nx2_threads[96];  // the game's threads' handles, in the order they were made (0: not made, or more than these)
static int verbose;        // every call logged (from nnMain on), while the budget lasts
static int budget = 1500;
void nx2_svc_verbose(int on) { verbose = on; }

static void sessions_take(void) {
    while (__atomic_exchange_n(&session_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);
}
static void sessions_give(void) { __atomic_store_n(&session_lock, 0, __ATOMIC_RELEASE); }
static const char *session_name(u32 h) {
    for (u32 k = 0; h && k < SESSIONS; k++)
        if (sessions[k].handle == h) return sessions[k].name;
    return "?";
}
// (the sessions the port answers for: the file system's, the applet's, add-on content's, and sm: itself)
static int session_kept(const char *n) {
    return (n[0] == 'f' && n[1] == 's' && n[2] == 'p') || (n[0] == 'a' && n[1] == 'p' && n[2] == 'p') || (n[0] == 'a' && n[1] == 'o' && n[2] == 'c') ||
           (n[0] == 's' && n[1] == 'm' && n[2] == ':');
}
static void session_forget(u32 h) {  // the handle is being closed: its number may be another session's next
    sessions_take();
    for (u32 k = 0; h && k < SESSIONS; k++)
        if (sessions[k].handle == h) sessions[k].handle = 0, sessions[k].name[0] = 0;
    sessions_give();
}
static void session_set(u32 h, const char *a, const char *b, u32 cmd) {
    char name[28];
    u32 n = 0;
    for (; a && *a && n < 20; a++) name[n++] = *a;
    for (; b && *b && n < 20; b++) name[n++] = *b;
    if (cmd != ~0u) {
        name[n++] = '.';
        if (cmd >= 100) name[n++] = (char)('0' + cmd / 100 % 10);
        if (cmd >= 10) name[n++] = (char)('0' + cmd / 10 % 10);
        name[n++] = (char)('0' + cmd % 10);
    }
    name[n] = 0;
    sessions_take();
    u32 at = SESSIONS;
    for (u32 k = 0; k < SESSIONS && at == SESSIONS; k++)
        if (sessions[k].handle == h) at = k;  // (the same handle again: its new name)
    for (u32 k = 0; k < SESSIONS && at == SESSIONS; k++)
        if (!sessions[k].handle) at = k;
    for (u32 tries = 0; tries < SESSIONS && at == SESSIONS; tries++) {  // full: the oldest that isn't one the port answers for
        const u32 k = session_next++ % SESSIONS;
        if (!session_kept(sessions[k].name)) at = k;
    }
    if (at < SESSIONS) {
        sessions[at].handle = h;
        for (u32 k = 0; k <= n; k++) sessions[at].name[k] = name[k];
    }
    sessions_give();
    if (at == SESSIONS) nx2_log("[ipc] no place left to remember the session %s (handle %x)\n", name, (u64)h);
}
static u8 *tls(void) {
    u8 *p;
    __asm__("mrs %0, tpidrro_el0" : "=r"(p));
    return p;
}

#ifdef NX2_BUILT_NUP
static void log_wait_caller(u64 pc) {
    const char *module = "?";
    u64 offset = pc & ((1ull << 39) - 1);
    nx2_where(pc, &module, &offset);
    nx2_log("[wait]   called from %s+%x\n", module, offset);
}

static void trace_address_wait(const u64 *r, u32 number) {
    static u64 main_wait_address, last_caller;
    static u32 waits, signals;
    const u64 address = __atomic_load_n(&main_wait_address, __ATOMIC_ACQUIRE);
    // nx2_svc_entry saves x29 at r[18]. The thunk just above its frame saves
    // the original guest LR at r[23].
    if (number == 0x35) {
        if (address && r[0] == address && __atomic_fetch_add(&signals, 1, __ATOMIC_RELAXED) < 24) {
            nx2_log("[wait] signal for main's address %p: type %u, value %x, count %x\n", r[0], r[1], r[2], r[3]);
            log_wait_caller(r[23]);
        }
        return;
    }
    const u8 *thread = tls();
    if (!nx2_trace_main_wait(thread) || (s64)r[3] != -1 || waits >= 24 ||
        (r[0] == address && r[23] == last_caller)) return;

    waits++;
    last_caller = r[23];
    __atomic_store_n(&main_wait_address, r[0], __ATOMIC_RELEASE);
    nx2_log("[wait] main WaitForAddress(%p, %u, %x, infinite)\n", r[0], r[1], r[2]);
    log_wait_caller(r[23]);

    if (*(const volatile u16 *)(thread + 0x100)) return;
    const u64 sp = (u64)(r + 24);
    MemoryInfo stack;
    u32 pageinfo;
    if (R_FAILED(svcQueryMemory(&stack, &pageinfo, sp)) || !(stack.perm & Perm_R)) return;
    const u64 end = stack.addr + stack.size;
    u64 fp = r[18];
    for (u32 depth = 0; depth < 6 && fp >= sp && fp - sp < 0x100000 &&
                        fp <= end - 2 * sizeof(u64) && !(fp & 15); depth++) {
        const u64 *frame = (const u64 *)fp;
        log_wait_caller(frame[1]);
        if (frame[0] <= fp) break;
        fp = frame[0];
    }
}
#endif

static u32 rd32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
// the data of a message: after "SFCI" (a request: the command) or "SFCO" (an answer: the result). Null: none (a control message, a close)
static const u8 *payload(const u8 *m, const char *magic) {
    for (u32 o = 8; o < 0xF0; o += 4)
        if (m[o] == magic[0] && m[o + 1] == magic[1] && m[o + 2] == magic[2] && m[o + 3] == magic[3]) return m + o;
    return NULL;
}
// the first handle an answer carries (a new session), or 0
// The audio output's counts (buffers appended; released and handed to the game; asks for a released one answered "none"; waits
// for its event ended by the port; buffers found released with no event; requests refused), the times of the last append and
// the last release, and the event a wait on which the port ended (its next ResetSignal is answered "it was signalled").
static volatile u32 audout_n[6], audout_unsaid, audout_ended;
static volatile u64 audout_tick[2];
static u32 answer_handle(const u8 *m) {
    if (!(rd32(m + 4) >> 31)) return 0;
    const u32 d = rd32(m + 8), count = (d >> 1 & 15) + (d >> 5 & 15);
    return count ? rd32(m + 12 + ((d & 1) ? 8 : 0)) : 0;
}

#ifdef __SWITCH2__
static u32 tipc_result(u8 *message) {
    const HipcResponse reply = hipcParseResponse(message);
    const u64 offset = (u64)reply.data_words - (u64)message;
    return reply.num_data_words && offset <= 0x100 - sizeof(u32) ? rd32(message + offset) : 0;
}

static u64 graphics_thread;
static u32 graphics_ipc_left;

void nx2_graphics_trace(bool enable) {
    if (enable) __atomic_store_n(&graphics_ipc_left, 32, __ATOMIC_RELAXED);
    __atomic_store_n(&graphics_thread, enable ? (u64)tls() : 0, __ATOMIC_RELEASE);
}

// The applet session, on a Switch 2. The system gives a program one registration as an application (appletOE's OpenApplicationProxy),
// and the host library made it at start: the SDK's own was refused (3e880), and after the host's was closed it ended in a fatal error
// of the system's (2128-0007; logs, 2026-11-22). So the SDK shares the host's: its messages to the session it opened go to the
// host's instead, and the two steps that can't be repeated there are answered here: making the session a domain (it is one), and
// the registration (the host's proxy object is handed over). Everything else is the system's own answer.
static u32 applet_sdk, applet_host, applet_proxy;
#define APPLET_ROOT 1u  // the session's own object, as the SDK is told
static u32 applet_receive;  // the message being sent asks for the system's next message to the program
static u32 applet_state, applet_event;  // ICommonStateGetter's object, and the handle of its event (a message is waiting)
static u32 applet_asked;                // the object the request being sent asks command 0 of
static int applet_message = 1;          // the first message is still to be given (below)
static int applet_gpu_asked;            // the request being sent asks for the event of a GPU error (below)
static u32 applet_self;                 // ISelfController's object (it makes the layer a game's window is of)
static int applet_self_asked;           // the request being sent asks the proxy for it (command 1)

// the answer to a request sent on: which object is the state getter, and which handle its event
static void applet_answered(const u8 *m, u32 handle) {
    // IApplicationFunctions' GetGpuErrorDetectedSystemEvent (command 130): the SDK starts a thread that waits on the event and ends
    // the game when it is signalled (nn::oe::SetupGpuErrorHandler). The system's is signalled for what the port's own OpenGL does
    // on the GPU, which isn't the game's doing and may be nothing the picture shows: a game ended so as its first pictures were
    // drawn (result 2a2; log, 2026-11-26). The SDK is given something else to wait on, which nothing signals: the handle of the
    // port's own log writer thread (a thread's is signalled when it ends, and that one doesn't). Not an event made for it: the
    // console ended the program at svcCreateEvent, two games alike (2168-0002; logs, 20:53 the same day).
    if (applet_gpu_asked) {
        applet_gpu_asked = 0;
        const u32 words[4] = {rd32(m), rd32(m + 4), rd32(m + 8), rd32(m + 12)};
        const Handle rd = nx2_log_writer_handle();
        if ((words[1] >> 31) && words[2] == 2 && rd) {
            u8 *at = (u8 *)(uintptr_t)m + 12;
            for (u32 k = 0; k < 4; k++) at[k] = (u8)(rd >> (8 * k));
            nx2_log("[applet] the event of a GPU error: the SDK is given one of the port's (%x) in place of the system's (%x)\n", (u64)rd, (u64)words[3]);
        } else {
            nx2_log("[applet] the event of a GPU error: the system's answer is left as it is (%x %x %x)\n", (u64)words[1], (u64)words[2], (u64)words[3]);
        }
    }
    if (applet_self_asked && m[0x10] == 1) {  // GetSelfController
        applet_self = (u32)m[0x30] | (u32)m[0x31] << 8 | (u32)m[0x32] << 16 | (u32)m[0x33] << 24;
        nx2_log("[applet] the self controller is object %u\n", (u64)applet_self);
    }
    applet_self_asked = 0;
    if (applet_asked == applet_proxy && !applet_state && m[0x10] == 1) {  // GetCommonStateGetter
        applet_state = (u32)m[0x30] | (u32)m[0x31] << 8 | (u32)m[0x32] << 16 | (u32)m[0x33] << 24;
        nx2_log("[applet] the state getter is object %u\n", (u64)applet_state);
    } else if (applet_state && applet_asked == applet_state && handle && !applet_event) {  // GetEventHandle
        applet_event = handle;
    }
    applet_asked = 0;
}

static void applet_named(u32 sdk_handle) {
    if (nx2_ownapplet) return;  // (the SDK's session is its own)
    Service *p = appletGetServiceSession_Proxy();
    if (!serviceIsActive(p) || !p->object_id) return;
    applet_host = p->session, applet_proxy = p->object_id, applet_sdk = sdk_handle;
    nx2_log("[applet] the SDK's applet session (%x) goes to the host library's (%x, proxy object %u)\n", (u64)sdk_handle, (u64)applet_host,
            (u64)applet_proxy);
}
// (for a game whose start ends at the applet session with no word: a message's first bytes, and who sent it, a few frames up)
static void bytes_said(const char *what, const u8 *m) {
    static const char hex[] = "0123456789abcdef";
    char line[3 * 0x50 + 1];
    u32 at = 0;
    for (u32 k = 0; k < 0x50; k++) {
        line[at++] = hex[m[k] >> 4], line[at++] = hex[m[k] & 15];
        if ((k & 3) == 3) line[at++] = ' ';
    }
    line[at] = 0;
    nx2_log("[applet]   %s: %s\n", what, line);
}
static void callers_said(void) {
    const u64 *fp = __builtin_frame_address(0);
    const u64 here = (u64)fp;
    for (int k = 0; k < 24 && fp && !((u64)fp & 7) && (u64)fp >= here && (u64)fp - here < 0x200000; k++) {
        const char *module = "?";
        const u64 from = fp[1] & ((1ull << 39) - 1);  // (a Switch 2 game signs its return addresses: the high bits are the signature)
        u64 off = from;
        nx2_where(from, &module, &off);
        nx2_log("[from]   called from %s+%x\n", module, off);
        if (fp[0] <= (u64)fp) break;
        fp = (const u64 *)fp[0];
    }
}
#ifdef NX2_BUILT_NUP
static bool trace_zelda_worker(void) {
    return nx2_debug && nx2_built_config.title_id == 0x0400486024dec000ull;  // (with the instruction checks, whole.c: the long log only)
}

static bool guest_word(u64 address, u64 *out) {
    MemoryInfo region;
    u32 page;
    if ((address & 7) || R_FAILED(svcQueryMemory(&region, &page, address)) ||
        !(region.perm & Perm_R) || address < region.addr || address - region.addr > region.size ||
        region.size - (address - region.addr) < sizeof(*out)) return false;
    *out = *(const u64 *)address;
    return true;
}

static u32 effect_worker;
static u64 effect_worker_record;
static u32 effect_caller;
static bool trace_next_initializer;
static u8 effect_checkpoints[sizeof zelda_probes / sizeof *zelda_probes];

static bool probe_memory_permitted(u64 address, u32 size, u32 perm) {
    while (size) {
        MemoryInfo region;
        u32 page;
        if (R_FAILED(svcQueryMemory(&region, &page, address)) || !(region.perm & perm) ||
            address < region.addr || address - region.addr >= region.size) return false;
        const u64 available = region.size - (address - region.addr);
        if (available >= size) return true;
        if (address > UINT64_MAX - available) return false;
        address += available;
        size -= (u32)available;
    }
    return true;
}
#endif

// The checks whole.c puts on stretches of a game's code by itself (<folder>/checks): once armed (nvn2.c arms them), each call
// made from those stretches is said, and each access to memory is asked of the kernel before it is made: one to memory that
// isn't there is said with the registers and the callers, which is all a fault on a Switch 2 would otherwise leave unsaid.
volatile int nx2_checks_armed;
#ifdef NX2_BUILT_NUP
typedef struct {
    u32 pc, instruction;
    u8 module, kind;
} Nx2Check;
extern Nx2Check *nx2_checks;
extern u32 nx2_checks_count;
static void check_said_registers(const u64 *regs) {
    nx2_log("[check]   x0 %x, x1 %x, x2 %x, x3 %x, x4 %x, x5 %x, x6 %x, x7 %x\n", regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], regs[6], regs[7]);
    nx2_log("[check]   x8 %x, x9 %x, x10 %x, x11 %x, x12 %x, x13 %x, x14 %x, x15 %x\n", regs[8], regs[9], regs[10], regs[11], regs[12], regs[13], regs[14], regs[15]);
    nx2_log("[check]   x16 %x, x17 %x, x18 %x, x19 %x, x20 %x, x21 %x, x22 %x, x23 %x\n", regs[16], regs[17], regs[18], regs[19], regs[20], regs[21], regs[22], regs[23]);
    nx2_log("[check]   x24 %x, x25 %x, x26 %x, x27 %x, x28 %x, x29 %x, lr %x, sp %x\n", regs[24], regs[25], regs[26], regs[27], regs[28], regs[29], regs[30], regs[31]);
    const u64 *frame = (const u64 *)regs[29];
    for (int k = 0; k < 12 && frame && !((u64)frame & 15) && (u64)frame >= regs[31] && (u64)frame - regs[31] < 0x100000; k++) {
        if (!probe_memory_permitted((u64)frame, 16, Perm_R)) break;
        const char *fm = "?";
        u64 fo = frame[1];
        nx2_where(frame[1], &fm, &fo);
        nx2_log("[check]   called from %s+%x\n", fm, fo);
        if (frame[0] <= (u64)frame) break;
        frame = (const u64 *)frame[0];
    }
}
static void check_hit(const u64 *regs, u32 i) {
    if (!nx2_checks_armed || i >= nx2_checks_count) return;
    const Nx2Check *c = &nx2_checks[i];
    const u32 w = c->instruction;
    const char *name = nx2_modules[c->module].name;
    const u64 thread = (u64)armGetTls() >> 12 & 0xFFFF;
    if (c->kind == 2) {
        static volatile int calls_left = 25000;
        const int by_register = (w & 0xFFFFFC1F) == 0xD63F0000;
        u64 target = 0;
        const char *tm = name;
        if (by_register) {
            target = regs[(w >> 5) & 31];
            const u64 host = target;
            tm = "?";
            nx2_where(host, &tm, &target);
            if (!probe_memory_permitted(host, 4, Perm_R)) {
                nx2_log("[check] BAD CALL at %s+%x (instruction %x), thread %x: to %x, where there is no memory\n", name, (u64)c->pc, (u64)w, thread, host);
                check_said_registers(regs);
                return;
            }
        } else {
            s64 off = (s64)(w & 0x03FFFFFF);
            if (off & 0x02000000) off -= 0x04000000;
            target = (u64)((s64)c->pc + off * 4);
        }
        if (__atomic_fetch_sub(&calls_left, 1, __ATOMIC_RELAXED) > 0)
            nx2_log("[check] %s+%x calls %s+%x (%x, %x, %x, %x), thread %x\n", name, (u64)c->pc, tm, target, regs[0], regs[1], regs[2], regs[3], thread);
        return;
    }
    // (where the instruction reads or writes, how much, and which)
    const u64 base = regs[(w >> 5) & 31];
    u64 address = base;
    u32 size = 1;
    int write = 0;
    if ((w & 0xBE000000) == 0x0C000000) write = !(w >> 22 & 1);  // (vectors' structures: the first byte is asked)
    else if ((w & 0x3A000000) == 0x28000000) {                    // (pairs)
        const u32 opc = w >> 30, vector = w >> 26 & 1;
        size = vector ? 4u << opc : opc == 2 ? 8 : 4;
        s64 imm = (s64)(w >> 15 & 0x7F);
        if (imm & 0x40) imm -= 0x80;
        if ((w >> 23 & 3) != 1) address = (u64)((s64)base + imm * (s64)size);
        write = !(w >> 22 & 1), size *= 2;
    } else {
        const u32 opc = w >> 22 & 3, vector = w >> 26 & 1;
        u32 log = w >> 30;
        if (vector && (opc & 2)) log = 4;
        size = 1u << log;
        write = opc == 0 || (vector && opc == 2);
        if (w & 0x01000000) address = base + ((u64)(w >> 10 & 0xFFF) << log);
        else if (!(w & 0x00200000)) {
            s64 imm = (s64)(w >> 12 & 0x1FF);
            if (imm & 0x100) imm -= 0x200;
            if ((w >> 10 & 3) != 1) address = (u64)((s64)base + imm);
        } else {
            const u32 option = w >> 13 & 7;
            u64 index = regs[(w >> 16) & 31];
            if (((w >> 16) & 31) == 31) index = 0;
            if (option == 2) index = (u32)index;
            else if (option == 6) index = (u64)(s64)(s32)index;
            address = base + (index << ((w >> 12 & 1) ? log : 0));
        }
    }
    if (probe_memory_permitted(address, size, write ? Perm_W : Perm_R)) return;
    static volatile int bad_left = 12;
    if (__atomic_fetch_sub(&bad_left, 1, __ATOMIC_RELAXED) <= 0) return;
    nx2_log("[check] BAD ACCESS at %s+%x (instruction %x), thread %x: %u bytes to be %s at %x, where there is no such memory\n", name, (u64)c->pc, (u64)w, thread,
            (u64)size, write ? "written" : "read", address);
    check_said_registers(regs);
}
#endif

void nx2_probe_log(const u64 *regs, u32 i) {
#ifdef NX2_BUILT_NUP
    if (nx2_checks_count) {
        check_hit(regs, i);
        return;
    }
    if (i >= sizeof zelda_probes / sizeof *zelda_probes) return;
    const u32 pc = zelda_probes[i].pc, flags = zelda_probes[i].flags;
    const u8 *tls = armGetTls();
    const u32 tid = *(const u32 *)(tls + 0x110);
    if ((flags & PROBE_CALLER) && (!tid || tid != __atomic_load_n(&effect_caller, __ATOMIC_ACQUIRE))) return;
    if ((flags & PROBE_NEXT) && !trace_next_initializer) return;
    if (flags & PROBE_WORKER) {
        const u32 handle = __atomic_load_n(&effect_worker, __ATOMIC_ACQUIRE);
        if (!handle) return;
        // The SDK has not installed its TLS record at the first entry
        // instructions. x0 still holds the record passed to CreateThread.
        const u64 record = __atomic_load_n(&effect_worker_record, __ATOMIC_RELAXED);
        if (tid != handle && (!record || (*(const u64 *)(tls + 0x1f8) != record &&
            (!(flags & PROBE_SDK) || regs[0] != record)))) return;
    }
    const char *module = flags & PROBE_SDK ? "sdk" : "main";
    const u32 size = zelda_probes[i].size;
    u64 address = regs[zelda_probes[i].base] + zelda_probes[i].displacement;
    if (flags & (PROBE_SCALED | PROBE_INDEX)) {
        const u64 index = regs[(zelda_probes[i].instruction >> 16) & 31];
        address += flags & PROBE_SCALED ? index << 3 : index;
    }
    if (size && !probe_memory_permitted(address, size, flags & PROBE_WRITE ? Perm_W : Perm_R)) {
        nx2_log("[effect] INVALID ACCESS at %s+%x instruction %x: thread %x tried to %s %u bytes at %x (sp %x, lr %x)\n",
                module, (u64)pc, (u64)zelda_probes[i].instruction, (u64)tid,
                flags & PROBE_WRITE ? "write" : "read", (u64)size, address, regs[31], regs[30]);
        return;
    }
    // The stage's temporary heap: the size asked of the parent heap (x23), and whether the parent had it.
    if (pc == 0x3afddc0) {
        u64 asked = 0, parent_vtable = 0;
        guest_word(address, &asked);
        guest_word(regs[23], &parent_vtable);
        nx2_log("[effect] stage %x asks its parent heap %x (vtable %x) for a heap of %x bytes (%u MB); the game's own heap is %u MB of the %u it was told of\n",
                regs[8], regs[23], parent_vtable, asked, asked >> 20, heap_now >> 20, heap_max >> 20);
    }
    // How far into the game's own heap the stages' heaps reach: each is asked for whole, after the ones before it, so the
    // farthest end of one is the least the game's heap can be. Said each time it grows by 16 MB or more.
    {
        static u64 stage_asked, stage_number, reach, reach_said;
        if (pc == 0x3afddc0) {
            stage_asked = 0, stage_number = regs[8];
            guest_word(address, &stage_asked);
        }
        const u64 heap_start = live_base + live_host;
        if (pc == 0x3afddf0 && regs[0] > heap_start && regs[0] - heap_start < heap_now) {
            const u64 end = regs[0] - heap_start + stage_asked;
            if (end > reach) reach = end;
            if (reach >= reach_said + (16ull << 20)) {
                reach_said = reach;
                nx2_log("[effect] heap reach: stage %x's heap of %u MB ends %u MB into the game's own heap of %u MB (it starts at %x)\n",
                        stage_number, stage_asked >> 20, reach >> 20, heap_now >> 20, heap_start);
            }
        }
    }
    if (pc == 0x3afddf0 && !regs[0])
        nx2_log("[effect] stage heap: %s (x0 0 at main+3afddf0, lr %x)\n",
                (regs[30] & 0xFFF) == 0xdf0 ? "THE PARENT HEAP HAD NO ROOM FOR IT, and the stage's initializer is given a null" : "none asked for this stage",
                regs[30] & ((1ull << 39) - 1));
    if (pc == 0x3aca90c) __atomic_store_n(&effect_caller, tid, __ATOMIC_RELEASE);
    if (pc == 0x3afd55c && regs[19] == 39) {
        const u64 entry = regs[25] + sizeof(u64);
        u64 object = 0, vtable = 0;
        const bool have_next = entry < regs[24];
        if (have_next && guest_word(entry, &object)) guest_word(object, &vtable);
        trace_next_initializer = true;
        nx2_log("[effect] dispatch after index 39: %s, slot %x, end %x, object %x, vtable %x\n",
                have_next ? "next entry" : "loop exit", entry, regs[24], object, vtable);
    }
    if (pc == 0x3afde24) {
        const char *callee = "?";
        u64 target = regs[8];
        nx2_where(target, &callee, &target);
        const bool executable = probe_memory_permitted(regs[8], sizeof(u32), Perm_X);
        nx2_log("[effect] %s at main+3afde28 (instruction d63f0100): %s+%x (address %x), object %x\n",
                executable ? "initializer call" : "INVALID CALL", callee, target, regs[8], regs[0]);
    }
    if (flags & PROBE_CHECKPOINT) {
        u64 value = 0;
        if (size == 8 && !(flags & PROBE_WRITE)) guest_word(address, &value);
        if (pc == 0x3afd498 && value) {
            const char *name = "?";
            u64 target = value;
            nx2_where(value, &name, &target);
            const bool in_main = name[0] == 'm' && name[1] == 'a' && name[2] == 'i' && name[3] == 'n' && !name[4];
            if (target == 0x2b3adc0 && in_main) return;  // a callback consisting of RET
        }
        if ((flags & PROBE_CALLER) && effect_checkpoints[i] >= 10) return;
        if (flags & PROBE_CALLER) effect_checkpoints[i]++;
        const char *from = "?";
        u64 lr = regs[30] & ((1ull << 39) - 1);
        nx2_where(lr, &from, &lr);
        nx2_log("[effect] %s+%x thread %x x0 %x x8 %x x19 %x sp %x lr %s+%x operand %x value %x\n",
                module, (u64)pc, (u64)tid, regs[0], regs[8], regs[19], regs[31], from, lr, size ? address : 0, value);
    }
#else
    (void)regs;
    (void)i;
#endif
}

#ifdef NX2_BUILT_NUP
static void trace_created_thread(const u64 *regs, Handle handle, u32 count) {
    const char *module = "?", *caller = "?";
    u64 entry = regs[1], from = regs[23] & ((1ull << 39) - 1);
    nx2_where(regs[1], &module, &entry);
    nx2_where(from, &caller, &from);
    nx2_log("[thread-start] #%u handle=%x entry=%s+%x from=%s+%x arg=%x stack=%x\n",
            (u64)count, (u64)handle, module, entry, caller, from, regs[2], regs[3]);
    if (entry != 0x16eb00 || module[0] != 's' || module[1] != 'd' || module[2] != 'k' || module[3]) return;

    // The matching SDK thread-entry routine loads its callback from the
    // thread record's stack base plus size, minus 32 bytes.
    u64 size, base, callback;
    if (!regs[2] || !guest_word(regs[2] + 0x50, &base) || !guest_word(regs[2] + 0x58, &size) ||
        size < 32 || base > UINT64_MAX - size) return;
    const u64 slot = base + size - 32;
    if (!guest_word(slot, &callback)) {
        nx2_log("[thread-start] #%u callback slot %x is unreadable (stack base %x, size %x)\n",
                (u64)count, slot, base, size);
        return;
    }
    const char *target = "?";
    u64 offset = callback;
    nx2_where(callback, &target, &offset);
    nx2_log("[thread-start] #%u callback=%s+%x slot=%x (stack base %x, size %x)\n",
            (u64)count, target, offset, slot, base, size);
    if (offset == 0x167360 && target[0] == 's' && target[1] == 'd' && target[2] == 'k' && !target[3]) {
        u64 argument, body;
        if (guest_word(regs[2] + 0x60, &argument) && guest_word(regs[2] + 0x68, &body)) {
            target = "?";
            offset = body;
            nx2_where(body, &target, &offset);
            nx2_log("[thread-start] #%u body=%s+%x arg=%x\n", (u64)count, target, offset, argument);
        }
    }
}

static void guest_abort_callers(const u64 *regs) {
    MemoryInfo stack;
    u32 page;
    const u64 start = (u64)regs;
    if (R_FAILED(svcQueryMemory(&stack, &page, start)) || !(stack.perm & Perm_R) ||
        start < stack.addr || start - stack.addr > stack.size ||
        stack.size - (start - stack.addr) < 24 * sizeof(*regs)) return;

    // The whole-module SVC thunk saves the game's LR just above the entry
    // veneer frame. x29 in the veneer frame still points at the game's stack.
    u64 address = regs[23];
    u64 frame = regs[18];
    const u64 end = stack.addr + stack.size;
    for (unsigned depth = 0; address && depth < 20; ++depth) {
        const u64 pc = address & ((1ull << 39) - 1);
        const char *module = "?";
        u64 offset = pc;
        nx2_where(pc, &module, &offset);
        nx2_log("[abort] guest frame %u: %s+%x\n", (u64)depth, module, offset);
        if (frame < start || frame >= end || end - frame < 2 * sizeof(u64) || (frame & 7)) break;
        const u64 *pair = (const u64 *)frame;
        address = pair[1];
        if (pair[0] <= frame) break;
        frame = pair[0];
    }
}
#endif

// 1: answered here. 0: to be sent, to *h
static int applet_ipc(u8 *m, u32 *h, u32 type, u32 cmd) {
    *h = applet_host;
    if (type == 5 || type == 7) {  // a control message
        if (cmd != 0) return 0;
        for (u32 k = 0; k < 0x100; k++) m[k] = 0;  // ConvertCurrentObjectToDomain: done already; the object's id
        m[4] = 8;
        m[0x10] = 'S', m[0x11] = 'F', m[0x12] = 'C', m[0x13] = 'O';
        m[0x20] = APPLET_ROOT;
        return 1;
    }
    u64 buf, size;
    const u8 *d = nx2_ipc_data(m, &buf, &size);
    const u32 kind = d[0], object = (u32)d[4] | (u32)d[5] << 8 | (u32)d[6] << 16 | (u32)d[7] << 24;
    if (kind == 2 && (object == APPLET_ROOT || object == applet_proxy)) {  // closed by the SDK: the host's stay
        nx2_ipc_answer(m, 0, NULL, 0, 0);
        return 1;
    }
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    // (SetCpuBoostMode: a game asks for a quicker processor, and gets a slower GPU with it, as it loads. Told of each, with the picture. With
    // "60 fps" chosen it isn't passed on as asked: the GPU is what there is too little of.)
    if (kind == 1 && object == applet_state && cmd == 66) {
        extern u32 nx2_nvn_pictures(void) __attribute__((weak));
        extern int nx2_sixty;  // (main.c)
        const int sixty = nx2_sixty;
        u8 *const mode = (u8 *)d + 16 + 16;
        static u32 said;
        if (said++ < 60) nx2_log("[boost] the game asks for boost mode %u at picture %u%s\n", (u64)mode[0], (u64)(nx2_nvn_pictures ? nx2_nvn_pictures() : 0), sixty && mode[0] ? ": asked for none" : "");
        if (sixty) mode[0] = 0;
    }
#endif
    applet_asked = kind == 1 && cmd == 0 ? object : 0;
    applet_self_asked = kind == 1 && object == applet_proxy && cmd == 1;
#ifdef NX2_EDEN
    // (A game whose graphics are Eden's makes its window of a layer the applet service makes for it: ISelfController's
    // CreateManagedDisplayLayer, 40, or the kind that has a second layer for recording, 44. The system refuses this program
    // one (result 7cc80) and the SDK ends the game; log, 2026-11-27. The layer is Eden's, and there is one: its number is 1,
    // which is what the display service on Eden's side opens whatever it is asked for; eden.c, build/eden-glue.)
    {
        extern int nx2_eden_on;
        if (nx2_eden_on && kind == 1 && applet_self && object == applet_self && (cmd == 40 || cmd == 44)) {
            static const u8 layers[16] = {1};  // (the layer, and for 44 a recording layer, none)
            nx2_log("[applet] the SDK asks for a layer for its window (command %u): told of Eden's\n", (u64)cmd);
            nx2_ipc_answer(m, 0, layers, cmd == 44 ? 16 : 8, 0);
            return 1;
        }
    }
#endif
    applet_gpu_asked = kind == 1 && cmd == 130 && object != applet_state && object != APPLET_ROOT && object != applet_proxy;
    applet_receive = kind == 1 && object == applet_state && cmd == 1;  // (ReceiveMessage: the system's messages to the program)
    // The SDK's start waits for the system's message that the program has the screen (15: the focus changed), and the host library
    // took that message at its own start: the SDK waited for good, a black screen (log, 2026-11-22). It is given once more, here.
    if (kind == 1 && object == applet_state && cmd == 1 && applet_message) {  // ICommonStateGetter's ReceiveMessage
        static const u8 focus[4] = {15, 0, 0, 0};
        applet_message = 0;
        nx2_log("[applet] the SDK is given the message that the program has the screen\n");
        nx2_ipc_answer(m, 0, focus, 4, 0);
        return 1;
    }
    // (A Switch 2 game's SDK registers with command 10, the process's number and handle and eight bytes more: sent on to the
    // system it was never answered, and the console stayed black until restarted, 2026-11-24. It is the same registration.)
    if (kind == 1 && object == APPLET_ROOT && (cmd == 0 || cmd == 10)) {  // OpenApplicationProxy
        nx2_log("[applet] the SDK's registration as an application (command %u): given the host library's\n", (u64)cmd);
        nx2_ipc_answer(m, 0, NULL, 0, applet_proxy);
        return 1;
    }
    if (kind == 1 && object == APPLET_ROOT) {  // nothing else of the session's own object is sent to the system
        nx2_log("[applet] command %u of the applet session itself isn't one this port knows: refused\n", (u64)cmd);
        nx2_ipc_answer(m, 0x3E880, NULL, 0, 0);
        return 1;
    }
    return 0;
}
#endif

// (The system's keyboard hands a game the text typed as UTF-16, and that is what a Switch game expects: given as UTF-8 here for
// a day, on a wrong reading of a log, a game read two letters as one of another script; 2026-11-27. It is left as it is. The
// game's "you can't use w" was its own check of each letter against its font, which had no letters.)
#ifdef NX2_EDEN
extern int nx2_eden_on;                              // (eden.c)
unsigned nx2_port_session(const char *name);
int nx2_eden_ipc(const char *name, u32 handle, u8 *m);
// (a service Eden answers: the graphics service's names, and the display service's)
static int eden_answers(const char *n) {
    return (n[0] == 'n' && n[1] == 'v' && n[2] == 'd' && n[3] == 'r' && n[4] == 'v') || (n[0] == 'v' && n[1] == 'i' && n[2] == ':');
}
int nx2_eden_svc(u64 *r, u32 n);
// (a handle of the port's own is a session of this name, as one sm: handed out would be)
void nx2_session_named(u32 handle, const char *name) { session_set(handle, name, NULL, ~0u); }
#endif
// SendSyncRequest: made here, so the answer is seen too
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
extern int nx2_api_on;
void nx2_api_svc(const u64 *r, u32 n);
void nx2_api_ipc(const char *name, u32 type, u32 cmd, u32 rc, u32 result, u64 ticks, const u8 *asked, const u8 *answer);
#endif
static void send_sync(u64 *r, const char *module, u64 off, int log) {
    u8 *m = tls();
    u32 h = (u32)r[0];
    const u8 *q = payload(m, "SFCI");
    const u32 type = rd32(m) & 0xFFFF;
    u32 cmd = q ? rd32(q + 8) : ~0u;
    char text[9] = {0};
    for (u32 k = 0; q && k < 8; k++) text[k] = (q[16 + k] >= 0x20 && q[16 + k] < 0x7F) ? (char)q[16 + k] : 0;
    const char *who = session_name(h);
    const int is_sm = who[0] == 's' && who[1] == 'm' && who[2] == ':';
    // A later SDK speaks to sm: in the system's newer, shorter form (TIPC: the command is in the message's type, 16 and up, and the
    // data follows the header at once, with no "SFCI"). Its request for a service is type 17, the name at the eighth byte. Not seen
    // as one, every service a game (SDK 16.2) opened was taken for sm: itself, the file system
    // service among them: its files and saved data were then the system's, of the program this was started over (log, 2026-11-22).
    const int short_ipc = !q && type >= 16;
    const int tipc = is_sm && short_ipc && type == 17;
#ifdef __SWITCH2__
    if (__atomic_load_n(&graphics_thread, __ATOMIC_ACQUIRE) == (u64)m) {
        const u32 remaining = __atomic_load_n(&graphics_ipc_left, __ATOMIC_RELAXED);
        if (remaining) {
            __atomic_store_n(&graphics_ipc_left, remaining - 1, __ATOMIC_RELAXED);
            log = 1;
        }
    }
#endif
#ifdef NX2_GAME_MB
    // (A Switch 2 SDK's messages in the shorter form to anything but sm:, its graphics driver's by the hundred for each picture:
    // none is this port's to answer or to learn a session from. Sent as they are.)
    if (!is_sm && short_ipc && !log) {
        r[0] = svcSendSyncRequest(h);
        return;
    }
#endif
    if (tipc) {
        cmd = 1;
        for (u32 k = 0; k < 8; k++) text[k] = (m[8 + k] >= 0x20 && m[8 + k] < 0x7F) ? (char)m[8 + k] : 0;
    } else if (short_ipc) cmd = type - 16;
#ifdef __SWITCH2__
    if (q && (type == 4 || type == 6) && who[0] == 'l' && who[1] == 'd' && who[2] == 'r' && who[3] == ':' && who[4] == 'r' && who[5] == 'o' && !who[6] &&
        nx2_ro_ipc(m, q, cmd, module, off)) {  // a module the game loads as it runs (ro.c)
        r[0] = nx2_ro_kernel;
        return;
    }
#endif
#ifdef NX2_EDEN
    // The graphics service, nvdrv, for a game whose graphics are Eden's (eden.c). A Switch 2 refuses it to a homebrew program:
    // the game's driver is given a session of the port's own instead, written here as sm: would have answered, in whichever
    // of its two forms it was asked; and what the driver then asks of that session is answered by Eden.
    if (nx2_eden_on && is_sm && cmd == 1 && eden_answers(text)) {
        const u32 made = nx2_port_session(text);
        if (made) {
            for (u32 k = 4; k < 0x40; k++) m[k] = 0;
            m[7] = 0x80;                 // (a handle follows the header)
            m[8] = 1u << 5;              // one handle, moved to the game
            m[12] = (u8)made, m[13] = (u8)(made >> 8), m[14] = (u8)(made >> 16), m[15] = (u8)(made >> 24);
            if (tipc) m[4] = 1;          // the newer form: one word of data, the result, which is 0
            else m[0] = m[1] = 0, m[4] = 4, m[0x10] = 'S', m[0x11] = 'F', m[0x12] = 'C', m[0x13] = 'O';
            nx2_log("[eden] the game's driver asks sm: for %s: given a session of the port's own (handle %x), which Eden answers\n", text, (u64)made);
            r[0] = 0;
            return;
        }
    }
    if (nx2_eden_on && eden_answers(who) && nx2_eden_ipc(who, h, m)) {
        r[0] = 0;
        return;
    }
#endif
    if (who[0] == 'f' && who[1] == 's' && who[2] == 'p' && nx2_rom_ipc(m)) {  // the game's files, from the card (rom.c)
        r[0] = 0;
        return;
    }
    if (who[0] == 'a' && who[1] == 'o' && who[2] == 'c' && nx2_aoc_ipc(m)) {  // its add-on content, likewise
        r[0] = 0;
        return;
    }
    // Before it aborts, the SDK tells the system why the application ends (the applet session's SetTerminateResult, command 22). The
    // application, to the system, is the installed game this was started over: when the reason was one of the file system's "data is
    // corrupted" results (217202, from a RomFS image this project's own tool had made wrongly), the system marked that game as
    // corrupted, twice, two games (2026-11-22). The report is the port's to keep: it is answered here and never sent.
    if (who[0] == 'a' && who[1] == 'p' && who[2] == 'p' && who[3] == 'l' && who[4] == 'e' && who[5] == 't' && q && cmd == 22 &&
        (type == 4 || type == 6)) {
        u64 b, bs;
        const u8 *d = nx2_ipc_data(m, &b, &bs);
        const u32 reason = d + 36 <= m + 0x100 ? rd32(d + 32) : 0;
        nx2_log("[applet] the SDK reports why the game ends (result %x): kept from the system\n", (u64)reason);
        nx2_ipc_answer(m, 0, NULL, 0, 0);
        r[0] = 0;
        return;
    }
#ifdef NX2_BUILT_NUP
    // Cache storage, which a game has the system make on its first start (the applet session's CreateCacheStorage, command 27): the
    // system makes none for this program (2f6a02), and Tears of the Kingdom ended there. It is told that it was made: what the game
    // keeps in it goes to its folder on the card, as its saved data does. (Told by its index, size and journal's size.) 2026-11-30.
    if (NX2_SWITCH1_CODE && who[0] == 'a' && who[1] == 'p' && who[2] == 'p' && who[3] == 'l' && who[4] == 'e' && who[5] == 't' && q && cmd == 27 &&
        (type == 4 || type == 6) && (rd32(m + 4) & 0x3FF) >= 0x12 && !(rd32(m) >> 16)) {
        static const u8 made[16] = {1};  // (on the console's own storage; nothing more is needed)
        nx2_log("[applet] the game has the system make cache storage (command 27): told it was made\n");
        nx2_ipc_answer(m, 0, made, 16, 0);
        r[0] = 0;
        return;
    }
#endif
    // How long the game has been played, asked of the system by application id (the applet session's QueryApplicationPlayStatistics,
    // commands 110 and 111). The system answers only an application allowed to ask about that id, and the application is the one
    // this was started over: under one installed game a game was answered, under another it was refused
    // (3e880) and the SDK ended it (log, 2026-11-23). So the answer is the port's: none played, whatever it was started over.
    // (Only a request with a buffer to be filled: another of the session's objects has a command 110 that sets something.)
    if (who[0] == 'a' && who[1] == 'p' && who[2] == 'p' && who[3] == 'l' && who[4] == 'e' && who[5] == 't' && q && (cmd == 110 || cmd == 111) &&
        (type == 4 || type == 6) && (rd32(m) >> 24 & 15)) {
        static const u8 none[4];
        nx2_log("[applet] the game asks how long it has been played (command %u): told of none\n", (u64)cmd);
        nx2_ipc_answer(m, 0, none, 4, 0);
        r[0] = 0;
        return;
    }
    char save_paths[2][0x301];
    u32 save_handle = 0;
    const int save = who[0] == 'f' && who[1] == 's' && who[2] == 'p' ? nx2_save_before(m, save_paths, &save_handle) : 0;  // saved data, on the card (rom.c)
    if (save == 5) h = save_handle;  // (through the host's own session of the file system service)
    if (save == 3) {
        r[0] = 0;
        return;
    }
#ifdef __SWITCH2__
    // The SDK asks sm: for audout:u, which a Switch 2 refuses this program: it is given a new session of the audio output manager
    // main.c opened through aud:u instead (the same object). The request sent is "clone this session", to that manager; its answer
    // has the shape of sm:'s (a result, and the session's handle).
    // (The same for audren:u, the audio renderer's manager, which most games use: a game, a game.)
    const int wants_out = text[0] == 'a' && text[1] == 'u' && text[2] == 'd' && text[3] == 'o' && text[4] == 'u' && text[5] == 't' &&
                          text[6] == ':' && text[7] == 'u';
    const int wants_ren = text[0] == 'a' && text[1] == 'u' && text[2] == 'd' && text[3] == 'r' && text[4] == 'e' && text[5] == 'n' &&
                          text[6] == ':' && text[7] == 'u';
    if (is_sm && cmd == 1 && ((wants_out && nx2_audio_master) || (wants_ren && nx2_audren_master))) {
        for (u32 k = 0; k < 0x40; k++) m[k] = 0;
        m[0] = 5, m[4] = 8;  // a control message, 8 words of data
        m[0x10] = 'S', m[0x11] = 'F', m[0x12] = 'C', m[0x13] = 'I';
        m[0x18] = 2;  // CloneCurrentObject
        h = wants_out ? nx2_audio_master : nx2_audren_master;
    }
    static u32 applet_said;
    int applet_watch = applet_sdk && h == applet_sdk && applet_said < 16;
    // (After the start's sixteen: the first three of each command of each object, 600 at most. What a game asks when it opens the
    // system's keyboard, or another of the system's own screens, is here: a game's name entry was never left, 2026-11-27.)
    if (!applet_watch && applet_sdk && h == applet_sdk && q && applet_said < 616) {
        static u32 seen[512];
        static u8 times[512];
        u64 b, bs;
        const u8 *d = nx2_ipc_data(m, &b, &bs);
        const u32 key = (((u32)d[4] | (u32)d[5] << 8) << 16 | (cmd & 0xFFFF)) + 1;
        u32 at = key * 2654435761u >> 23;
        for (u32 k = 0; k < 512 && seen[at] && seen[at] != key; k++) at = (at + 1) & 511;
        if (!seen[at] || seen[at] == key) {
            seen[at] = key;
            if (times[at] < 3) times[at]++, applet_watch = 1;
        }
    }
    if (applet_watch) {
        applet_said++;
        nx2_log("[applet] message %u to the applet session: type %u, command %d\n", (u64)applet_said, (u64)type, (s64)(s32)cmd);
        bytes_said("asked", m);
        callers_said();
    }
    if (applet_sdk && h == applet_sdk && applet_ipc(m, &h, type, cmd)) {
        if (log) nx2_log("[ipc] %s type %u command %d: answered here, from %s+%x\n", who, (u64)type, (s64)(s32)cmd, module, off);
        if (applet_watch) bytes_said("answered here", m);
        r[0] = 0;
        return;
    }
#endif
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    u8 api_asked[256];
    if (nx2_api_on) __builtin_memcpy(api_asked, m, 256);
    const u64 api_tick = armGetSystemTick();
#endif
    const u32 rc = svcSendSyncRequest(h);
#ifdef __SWITCH2__
    if (applet_watch) bytes_said("the system answered", m);
    // (the system's message that the program is to close, 4: the user closed the game. A run that ends after it is not one that
    // ended badly; log.c)
    if (applet_sdk && h == applet_sdk && applet_receive && !rc) {
        const u8 *o = payload(m, "SFCO");
        if (o && !rd32(o + 8) && rd32(o + 16) == 4) {
            nx2_log("[applet] the system tells the game to close\n");
            nx2_closing();
        }
    }
#endif
    if ((save == 1 || save == 5) && !rc) nx2_save_after(m, save);
#ifdef __SWITCH2__
    // (the answer to "clone this session", for an SDK that asked in the newer form: the result where that form has it, after the handle)
    if (tipc && h != (u32)r[0] && !rc) {
        const u8 *o = payload(m, "SFCO");
        const u32 res = o ? rd32(o + 8) : 0xE401;
        m[0x10] = (u8)res, m[0x11] = (u8)(res >> 8), m[0x12] = (u8)(res >> 16), m[0x13] = (u8)(res >> 24);
        m[4] = 1, m[5] = 0;  // one word of data (the handle's descriptor is kept)
    }
#endif
    const u8 *a = rc || short_ipc ? NULL : payload(m, "SFCO");
    u32 result = a ? rd32(a + 8) : 0;
#ifdef __SWITCH2__
    if (!rc && short_ipc) result = tipc_result(m);
#endif
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    if (nx2_api_on) nx2_api_ipc(who, type, cmd, rc, result, armGetSystemTick() - api_tick, api_asked, m);
#endif
    const u32 got = rc || result ? 0 : answer_handle(m);
#ifdef __SWITCH2__
    // (what the audio output is asked and answers, counted: a game's sound thread waited for a buffer's release that the
    // system never told it of, and the game stood still behind it; 2026-11-28)
    if (who[0] == 'a' && who[1] == 'u' && who[2] == 'd' && who[3] == 'o' && who[4] == 'u' && who[5] == 't' && q && (type == 4 || type == 6)) {
        if (cmd == 3 || cmd == 7) __atomic_add_fetch(&audout_n[0], 1, __ATOMIC_RELAXED), audout_tick[0] = armGetSystemTick();
        if (cmd == 5 || cmd == 8) {
            const u32 n_out = a && !result ? rd32(a + 16) : 0;
            __atomic_add_fetch(&audout_n[n_out ? 1 : 2], n_out ? n_out : 1, __ATOMIC_RELAXED);
            if (n_out) {
                audout_tick[1] = armGetSystemTick();
                if (__atomic_exchange_n(&audout_unsaid, 0, __ATOMIC_ACQ_REL)) {
                    static u32 said;
                    __atomic_add_fetch(&audout_n[4], 1, __ATOMIC_RELAXED);
                    if (said++ < 12) nx2_log("[audio] a buffer was released that the system raised no event for: the game is handed it all the same (%u so far)\n", (u64)audout_n[4]);
                }
            }
        }
        if (rc || result) __atomic_add_fetch(&audout_n[5], 1, __ATOMIC_RELAXED);
    }
    if (applet_sdk && (u32)r[0] == applet_sdk && !rc && !result) applet_answered(m, got);
#endif
    if (got && !result) {
        if (is_sm && cmd == 1) {
            session_set(got, text, NULL, ~0u);
#ifdef __SWITCH2__
            if (text[0] == 'a' && text[1] == 'p' && text[2] == 'p' && text[3] == 'l' && text[4] == 'e' && text[5] == 't') applet_named(got);
#endif
        }
        else session_set(got, who, NULL, cmd);
    }
    // (a request that failed is always said, a few hundred times at most: it is what a game is most often ended for, and the log's
    // budget of ordinary lines is long spent by then)
    static int failures = 300;
    const int failed = (rc && !(rc == 0xF601 && type == 2)) || result;
    if (log || (failed && __atomic_fetch_sub(&failures, 1, __ATOMIC_RELAXED) > 0))
        nx2_log("[ipc] %s (handle %x) type %u command %d%s%s: kernel %x, result %x%s%s, from %s+%x%s", who, (u64)h, (u64)type, (s64)(s32)cmd,
                is_sm && cmd == 1 ? " " : "", is_sm && cmd == 1 ? text : "", (u64)rc, (u64)result, got ? ", a session: " : "",
                got ? session_name(got) : "", module, off, "\n");
    r[0] = rc;
}

void nx2_vsync_tick(void);  // gl2.c (a Switch 2's)
// Each thread's last system call, noted as it is made, for a stall's report: a thread whose last is seconds old is waiting in it
// (or busy with no call at all). Said by nx2_svc_stall, which Eden's side calls when a game hands no picture over for five
// seconds (build/fix_wait.py).
static struct {
    u64 tls, tick, a[4], back;
    u32 n;
} svc_last[160];
static inline void svc_note(const u64 *r, u32 n) {
    const u64 tls = (u64)armGetTls();
    u32 k = (u32)((tls >> 8) * 2654435761u) % 160;
    for (u32 tries = 0; tries < 160; tries++, k = (k + 1) % 160) {
        u64 was = __atomic_load_n(&svc_last[k].tls, __ATOMIC_RELAXED);
        if (was != tls && (was || !__atomic_compare_exchange_n(&svc_last[k].tls, &was, tls, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))) continue;
        svc_last[k].n = n, svc_last[k].a[0] = r[0], svc_last[k].a[1] = r[1], svc_last[k].a[2] = r[2], svc_last[k].a[3] = r[3];
        svc_last[k].back = r[19], svc_last[k].tick = armGetSystemTick();
        return;
    }
}
int nx2_made_state(u64 handle, int *signalled, u64 *signalled_ms, u64 *cleared_ms);  // (eden.c)
static u32 stall_said;
#define said stall_said
void nx2_svc_stall(void) {
    if (said++ >= 4) return;
    const u64 now = armGetSystemTick();
    u32 lines = 0;
    for (u32 k = 0; k < 160 && lines < 40; k++) {
        if (!svc_last[k].tls || !svc_last[k].tick) continue;
        const u64 age = armTicksToNs(now - svc_last[k].tick) / 1000000;
        if (age < 3000) continue;
        const char *module = "?";
        u64 off = 0;
        const u32 *back = (const u32 *)(svc_last[k].back + 4);
        MemoryInfo mi;
        u32 pi;
        if (svc_last[k].back && R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)back)) && (mi.perm & Perm_R) && (*back & 0xFC000000u) == 0x14000000u) {
            s64 d = (s64)(*back & 0x03FFFFFFu);
            if (d & 0x02000000) d -= 0x04000000;
            nx2_where((u64)back + (u64)(d * 4) - 4, &module, &off);
        }
        lines++;
        nx2_log("[stall] a thread of the game's made its last system call %u ms ago: %x %s (%x, %x, %x, %x), from %s+%x\n", age, (u64)svc_last[k].n, name_of(svc_last[k].n),
                svc_last[k].a[0], svc_last[k].a[1], svc_last[k].a[2], svc_last[k].a[3], module, off);
        if (svc_last[k].n != 0x18) continue;
        const u32 *handles = (const u32 *)svc_last[k].a[1];
        const u32 count = (u32)svc_last[k].a[2];
        if (!handles || !count || count > 64 || R_FAILED(svcQueryMemory(&mi, &pi, (u64)handles)) || !(mi.perm & Perm_R)) continue;
        for (u32 h = 0; h < count && h < 8; h++) {
            int signalled = 0;
            u64 s_ms = 0, c_ms = 0;
            if (nx2_made_state(handles[h], &signalled, &s_ms, &c_ms))
                nx2_log("[stall]   waits on %x, an event of Eden's: %s; last signalled %d ms ago, last cleared %d ms ago (-1: never)\n", (u64)handles[h],
                        signalled < 0 ? "closed" : signalled ? "signalled" : "not signalled", (s64)s_ms, (s64)c_ms);
            else nx2_log("[stall]   waits on %x, one of the kernel's\n", (u64)handles[h]);
        }
    }
    if (!lines) nx2_log("[stall] no thread of the game's has a system call more than three seconds old: they are busy, or none is noted\n");
#ifdef __SWITCH2__
    nx2_log("[stall] the audio output: %u buffers appended (the last %d ms ago), %u released and handed over (the last %d ms ago), %u asks answered \"none\", "
            "%u waits for its event ended by the port, %u buffers found released with no event, %u requests refused\n", (u64)audout_n[0],
            audout_tick[0] ? (s64)(armTicksToNs(now - audout_tick[0]) / 1000000) : (s64)-1, (u64)audout_n[1],
            audout_tick[1] ? (s64)(armTicksToNs(now - audout_tick[1]) / 1000000) : (s64)-1, (u64)audout_n[2], (u64)audout_n[3], (u64)audout_n[4], (u64)audout_n[5]);
#endif
    // (and where each thread is: twice, so that a thread going round in the game's own code is told from one that waits)
    extern void nx2_threads_where(void);
    if (said <= 2) nx2_threads_where();
}

#undef said
// <folder>/where: the report of a stall is made 40, 45, 80 and 85 seconds in though pictures still come: for a game that stays
// on its loading screen (called every five seconds by Eden's side; 2026-11-28).
static int where_on;
void nx2_svc_where_set(int on) { where_on = on; }
void nx2_svc_where_tick(void) {
    static u32 n;
    if (!where_on) return;
    n++;
    if (n != 8 && n != 9 && n != 16 && n != 17) return;
    if (n == 8 || n == 16) stall_said = 0;
    nx2_log("[stall] a look asked for (<folder>/where), %u seconds in:\n", (u64)n * 5);
    nx2_svc_stall();
}

int nx2_svc(u64 *r, u32 n) {
    svc_note(r, n);
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    if (nx2_api_on) nx2_api_svc(r, n);
    {  // (memory the game takes away isn't to be looked at by Eden's threads any more: build/eden-glue/ahead.cpp)
        extern void nx2_ahead_unmap(u64 at, u64 size) __attribute__((weak));
        extern int nx2_eden_on;
        if (nx2_eden_on && nx2_ahead_unmap) {
            if (n == 0x2D) nx2_ahead_unmap(r[0], r[1]);                                  // UnmapPhysicalMemory
            else if (n == 0x04 || n == 0x05) nx2_ahead_unmap(r[0], r[2]), nx2_ahead_unmap(r[1], r[2]);  // MapMemory and UnmapMemory
            else if (n == 0x01) nx2_ahead_unmap(0, ~0ull);                               // SetHeapSize
        }
    }
#endif
#ifdef NX2_BUILT_NUP
    if (n == 0x34 || n == 0x35) trace_address_wait(r, n);
#endif
#ifdef __SWITCH2__
    if (n == 0x0b) nx2_vsync_tick();  // (SleepThread)
#endif
#ifdef NX2_GAME_MB
    // (How much of its stack a thread has left when it makes a system call: the call costs it nothing on its console, and here the
    // registers are kept on its stack, 192 bytes below where it was. A thread of 4 KB may not have them. Each new least is said.)
    if (nx2_stackwatch) {
        static u64 least = ~0ull;
        MemoryInfo mi;
        u32 pi;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)r))) {
            const u64 left = (u64)r - mi.addr, was = __atomic_load_n(&least, __ATOMIC_RELAXED);
            if (left < was && left < 0x1000) {
                __atomic_store_n(&least, left, __ATOMIC_RELAXED);
                const char *module;
                u64 off;
                site_of(r, &module, &off);
                nx2_log("[stack] system call %x from %s+%x: %u bytes of the thread's stack left below the port's 192 (the stack's memory: %x bytes at %x, kind %u)\n",
                        (u64)n, module, off, left, mi.size, mi.addr, (u64)mi.type);
            }
        }
    }
#endif
    const u32 seen = n < 0xC0 ? __atomic_fetch_add(&counts[n], 1, __ATOMIC_RELAXED) : 0;
#ifdef NX2_GAME_MB
    // (The first use of each system call, always said: one the kernel doesn't allow this process, which is an installed Switch
    // game's, ends the program at once and with no word, as a try of this port's own showed; 2026-11-24.)
    if (!seen) {
        const char *module;
        u64 off;
        site_of(r, &module, &off);
        nx2_log("[svc] the first use of system call %x %s (%x, %x, %x, %x), from %s+%x\n", (u64)n, name_of(n), r[0], r[1], r[2], r[3], module, off);
    }
#endif
    // (from nnMain on, every call but the locks' and the clock's, which come by the thousand)
    const int quiet = n == 0x1A || n == 0x1B || n == 0x1C || n == 0x1D || n == 0x1E || n == 0x10 || n == 0x34 || n == 0x35;
    const int more = verbose && nx2_debug && !quiet && __atomic_fetch_sub(&budget, 1, __ATOMIC_RELAXED) > 0;
#ifdef __SWITCH2__
    {  // (who asks what memory an address inside the program is in, or what is at the program's start: a few times)
        static u32 asked;
        if (n == 0x06 && verbose && ((r[2] & 0xFFF) || r[2] == 0x8000000) && r[2] < 0x10000000 && __atomic_fetch_add(&asked, 1, __ATOMIC_RELAXED) < 6) {
            nx2_log("[svc] QueryMemory of %x, asked by:\n", r[2]);
            callers_said();
        }
    }
#endif
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    // Code that isn't the game's, in the memory map a Switch game is told of: said to be memory with nothing in it. The process
    // holds more code than the game's modules: the port's own program, the homebrew loader that started it, what the
    // application it runs in left mapped. A game's SDK, asked for a trace of callers and a list of the modules loaded
    // (nn::diag::GetBacktrace, GetAllModuleInfo: an engine does so when it logs a message with a trace), goes through every
    // stretch of code and of read-only data in the map and reads each as a module of the game's kind, by a header at its
    // start; the loader's isn't one, and the game was closed for a fault inside nn::ro's FindModuleHeader, reading it (found
    // with the checks on the SDK's code, 2026-11-28). So such a stretch is said to be free unless one of the game's modules is
    // in it. Only the kinds code and read-only data have (3 and 8): memory that is written is left as it is, a thread's stack
    // may be in the loader's. The addresses and sizes are the kernel's, so that a walk of the whole map still steps as it would.
    if (n == 0x06 && NX2_SWITCH1_CODE) {
        MemoryInfo mi = {0};
        u32 page = 0;
        const Result rc = svcQueryMemory(&mi, &page, r[2]);
        if (R_SUCCEEDED(rc) && (mi.type == 3 || mi.type == 8)) {
            bool games = false;
            for (unsigned k = 0; k < nx2_module_count && !games; k++) {
                // (a module's image begins up to half a megabyte before its code: the port's page, and the checks' room; whole.c)
                const u64 from = (u64)nx2_modules[k].text - 0x80000, to = (u64)nx2_modules[k].text + nx2_modules[k].end;
                games = mi.addr < to && mi.addr + mi.size > from;
            }
            if (!games) {
                static u32 said;
                if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 16)
                    nx2_log("[svc] QueryMemory of %x: code that isn't the game's (%x bytes at %x, kind %x, access %x): the game is told there is nothing there\n", r[2], mi.size,
                            mi.addr, (u64)mi.type, (u64)mi.perm);
                mi.type = 0, mi.attr = 0, mi.perm = 0, mi.ipc_refcount = 0, mi.device_refcount = 0;
            }
        }
        if (R_SUCCEEDED(rc) && r[0]) *(MemoryInfo *)r[0] = mi;
        r[0] = rc, r[1] = page;
        return 1;
    }
#endif
#ifdef __SWITCH2__
    if (n == 0x80) {  // (a call a Switch 2's SDK makes on memory its graphics driver uses: made here, so that what the kernel says is seen)
        typedef struct {
            u64 x0, x1;
        } Two;
        extern const u32 nx2_svc_stubs[];  // (svc_entry.s: "svc n; ret", 8 bytes each)
        const u64 a = r[0], b = r[1], c = r[2], d = r[3];
        const Two out = ((Two (*)(u64, u64, u64, u64, u64, u64, u64, u64))(nx2_svc_stubs + 2 * 0x80))(a, b, c, d, r[4], r[5], r[6], r[7]);
        r[0] = out.x0, r[1] = out.x1;
        static u32 said;
        if (out.x0 || __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 12)
            nx2_log("[svc] 80 (%x, %x, %x, %x): the kernel says %x (then %x)\n", a, b, c, d, out.x0, out.x1);
        return 1;
    }
#endif
    if (n == 0x21) {
        const char *module;
        u64 off;
        site_of(r, &module, &off);
        send_sync(r, module, off, seen < 3 || more || nx2_ipclog);
        return 1;
    }
    if (n == 0x1F) {  // ConnectToNamedPort(out handle, name): sm: is where every service is asked for
        const char *name = (const char *)r[1];
        Handle h = 0;
        u32 rc = svcConnectToNamedPort(&h, name);
        nx2_log("[svc] 1f ConnectToNamedPort %s: %x, handle %x\n", name, (u64)rc, (u64)(rc ? 0 : h));
        // Refused on a Switch (10801: the process's limit of sessions reached; log, 2026-11-22), where the host library has one to
        // sm: already: the SDK is given that one.
        if (rc && name[0] == 's' && name[1] == 'm' && name[2] == ':' && !name[3] && serviceIsActive(smGetServiceSession())) {
            h = smGetServiceSession()->session, rc = 0;
            nx2_log("[svc] ... the SDK gets the host library's session to sm: (handle %x)\n", (u64)h);
        }
        if (!rc) session_set(h, name, NULL, ~0u);
        r[0] = rc, r[1] = h;
        return 1;
    }
    if (seen < 3 || more) {
        const char *module;
        u64 off;
        site_of(r, &module, &off);
        nx2_log("[svc] %2x %s (%x, %x, %x, %x) from %s+%x%s\n", (u64)n, name_of(n), r[0], r[1], r[2], r[3], module, off,
                seen == 2 && !verbose ? " (its later uses aren't logged)" : "");
    }
    if (n == 0x16) session_forget((u32)r[0]);  // CloseHandle
#ifdef NX2_EDEN
    // (a handle of the port's own making, which the kernel knows nothing of: waited on, signalled, cleared or closed; eden.c)
    if (nx2_eden_on && nx2_eden_svc(r, n)) return 1;
#endif
    switch (n) {
#ifdef __SWITCH2__
    case 0x18:  // WaitSynchronization(out index, handles, count, timeout): the applet's event, with the message above still to give
        if (applet_message && applet_event && r[2] == 1 && *(const u32 *)r[1] == applet_event) {
            r[0] = 0, r[1] = 0;
            return 1;
        }
        // The audio output's event, waited on alone and for ever: waited on here a twentieth of a second at a time, and after
        // each with no event the game is told there was one, so that it asks for a released buffer again. (A game's sound
        // thread waited so for good while the game's main thread waited for the sound chip it emulates on that thread;
        // stopping and starting the threads for a look set it going again. 2026-11-28.) The SDK's ResetSignal that follows is
        // answered "it was signalled", or the SDK would wait again without asking.
        if (r[2] == 1 && (s64)r[3] < 0 && r[1]) {
            const u32 h = *(const u32 *)r[1];
            const char *name = session_name(h);
            if (name[0] == 'a' && name[1] == 'u' && name[2] == 'd' && name[3] == 'o' && name[4] == 'u' && name[5] == 't') {
                s32 index = -1;
                const Result rc = svcWaitSynchronization(&index, &h, 1, 50000000);
                if (rc == 0xEA01) {
                    __atomic_store_n(&audout_ended, h, __ATOMIC_RELEASE);
                    __atomic_store_n(&audout_unsaid, 1, __ATOMIC_RELEASE);
                    const u32 ended = __atomic_add_fetch(&audout_n[3], 1, __ATOMIC_RELAXED);
                    if (ended <= 8 || !(ended & (ended - 1)))
                        nx2_log("[audio] no event from the audio output in a twentieth of a second (%u times so far): %u buffers appended, %u released and handed "
                                "over, %u found released with no event\n", (u64)ended, (u64)audout_n[0], (u64)audout_n[1], (u64)audout_n[4]);
                    r[0] = 0, r[1] = 0;
                    return 1;
                }
                r[0] = rc, r[1] = (u64)(u32)index;
                return 1;
            }
        }
        return 0;
    case 0x17:  // ResetSignal(handle): of the audio output's event, after a wait the port ended
        if (audout_ended && (u32)r[0] == audout_ended && __atomic_exchange_n(&audout_ended, 0, __ATOMIC_ACQ_REL)) {
            svcResetSignal((Handle)r[0]);
            r[0] = 0;
            return 1;
        }
        return 0;
#endif
#ifdef NX2_BUILT_NUP
    case 0x1E:  // GetSystemTick: for a Switch game, at a Switch's rate (whole.c says why)
        if (!NX2_SWITCH1_CODE) return 0;
        {
            const u64 freq = armGetSystemTickFreq();
            if (!freq || freq == 19200000) return 0;
            r[0] = (u64)((unsigned __int128)armGetSystemTick() * 19200000 / freq);
        }
        return 1;
#endif
    case 0x29: {  // GetInfo(out, type, handle, sub)
        // Memory in use (7, and 22 without the system's part): the host library has taken nearly all of it for its own heap, so a
        // game that sizes its heap by what is free (total - used) got 2 MB and its first large allocation failed (A game's nninitStartup; log, 2026-11-22). What's free, as the game is told, is the block set aside for its heap.
        const u32 type = (u32)r[1];
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
        // (Which cores the program may use, asked by a Switch game's code: three, as on its console. A Switch 2 allows six, and a
        // game told so put a thread on the fourth: it has one of the SDK's font engines for each of three cores, loads its fonts
        // into those, and takes the engine of the core a thread is on. The thread on the fourth took one with no font in it:
        // every letter it asked of was missing (the engine's errors 301 and 305), text drawn from it was blank, and the game
        // refused every name typed on the system's keyboard at its first letter; log, 2026-11-27.)
        if (type == 0 && NX2_SWITCH1_CODE) {
            static u32 said;
            if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 2) nx2_log("[svc] GetInfo 0: a Switch game is told it may use cores 0 to 2\n");
            r[0] = 0, r[1] = 7;
            return 1;
        }
#endif
#ifdef NX2_GAME_MB
        // (A Switch 2 game's own: a game ends itself at its start unless the memory in use is less than its "Program"
        // heap, 250 MB in its HeapDef file, which is the program alone on its console; main+5c9f58, log, 2026-11-24. Here the host's
        // share is in use as well. So the game is told of a console with its heap and a program of 128 MB, and nothing else.)
        if ((type == 6 || type == 7 || type == 21 || type == 22) && heap_max) {
            u64 used_told = 128ull << 20;
#ifdef NX2_BUILT_NUP
            // (Super Mario Bros. Wonder ends itself at its start as well, with a smaller "Program" heap: it is told of 64 MB in use, the rest
            // as before, so that its heap is the size it was. main+5a720c, log, 2026-11-30.)
            extern u32 nx2_recover_way(void);
            if (NX2_SWITCH1_CODE && nx2_recover_way() != 4) used_told = 64ull << 20;  // (and every Switch game since: as much as nxnative (MIT) tells all of its games)
#endif
            const u64 total_told = used_told + heap_max;
#ifdef NX2_BUILT_NUP
            // (Once the game has its heap, the memory in use is said as it is: what the kernel has left is what is free.
            // This title makes a second heap, of pages mapped as it goes, as large as what it is told is free just then
            // (main+9f91c0), and asks how much is free the same way while it plays (main+7a5600, main+7a56b8). Told of
            // 128 MB in use for good it took that heap to be all of the 8960 MB, never held back, and went on mapping
            // until the kernel refused: 2623 times in a run, the game in slow motion (log, 2026-11-26). Before its heap is
            // made the answer stays 128 MB, which is what the heap's size is worked out from.)
            if (nx2_built_config.title_id == 0x0400486024dec000ull && heap_now) {
                u64 total = 0, used = 0;
                svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
                svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
                const u64 left = total > used ? total - used : 0;
                if (total_told > left + used_told) used_told = total_told - left;
                static u32 said;
                if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 6)
                    nx2_log("[svc] GetInfo %u: the game is told of %u MB in use of %u (the kernel has %u MB left)\n", (u64)type, used_told >> 20,
                            total_told >> 20, left >> 20);
            }
#endif
            r[0] = 0, r[1] = type == 6 || type == 21 ? total_told : used_told;
            return 1;
        }
#endif
        if ((type == 7 || type == 22) && heap_max) {
            u64 total = 0;
            if (R_SUCCEEDED(svcGetInfo(&total, type == 7 ? 6 : 21, (Handle)r[2], 0)) && total > heap_max) {
                r[0] = 0, r[1] = total - heap_max;
                return 1;
            }
        }
        return 0;
    }
    case 0x04: {  // MapMemory(to, from, size): done here, so that a refusal is seen (a thread's stack is mapped so by the SDK)
        const u32 rc = svcMapMemory((void *)r[0], (void *)r[1], r[2]);
        static u32 maps;
        const u32 count = __atomic_add_fetch(&maps, 1, __ATOMIC_RELAXED);
        if (rc || (nx2_debug && r[2] > 0x100000)) nx2_log("[svc] MapMemory %u: %x bytes of %p to %p: %x%s\n", (u64)count, r[2], r[1], r[0], (u64)rc, rc ? " (REFUSED)" : "");
        r[0] = rc;
        return 1;
    }
    case 0x08: {  // CreateThread(out handle, entry, argument, stack top, priority, core): done here, so that what the kernel says is seen
        static u32 made;
        Handle h = 0;
        const u32 rc = svcCreateThread(&h, (ThreadFunc)r[1], (void *)r[2], (void *)r[3], (int)r[4], (int)r[5]);
        const u32 count = __atomic_add_fetch(&made, 1, __ATOMIC_RELAXED);
        // (the places are ninety-six; past those, a place whose thread has ended. A thread in none of them went by the main thread's handle.)
        if (!rc && count > sizeof nx2_threads / sizeof *nx2_threads) {
            for (u32 k = 0; k < sizeof nx2_threads / sizeof *nx2_threads; k++) {
                u64 id = 0;
                if (nx2_threads[k] && nx2_threads[k] != h && R_SUCCEEDED(svcGetThreadId(&id, nx2_threads[k]))) continue;
                nx2_threads[k] = h;
                break;
            }
        }
        if (!rc && count <= sizeof nx2_threads / sizeof *nx2_threads) nx2_threads[count - 1] = h;  // (for the watcher, loader.c)
#ifdef NX2_BUILT_NUP
        if (!rc && count >= 48 && trace_zelda_worker()) {
            if (count == 54) __atomic_store_n(&effect_worker_record, r[2], __ATOMIC_RELAXED);
            trace_created_thread(r, h, count);
        }
#endif
#ifdef __SWITCH2__
        // (A thread the game asks no core for, "the default one": the system here has that be core 0 alone for every such thread,
        // and a game whose threads were made to share three cores had them all take turns on one. A game makes 46
        // threads so; measured, 2026-11-24. Each is given the first three cores to move among, one of them to prefer, in turn.
        // (No file is looked for here to turn it off: this runs as the game, where the C library isn't to be used.)
        if (!rc && (s32)r[5] == -2) {
            static int asked, spread;
            if (!asked) {
                asked = 1;
                u64 allowed = 0;
                svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
                spread = (allowed & 7) == 7 && !nx2_onecore;
                nx2_log("[svc] the game's threads that ask for no core: %s (the system allows cores %x)\n", spread ? "given cores 0 to 2 to move among" : "left on the default core", allowed);
            }
            if (spread && !nx2_pin) svcSetThreadCoreMask(h, (s32)(count % 3), 7);
        }
        // (<folder>/pin: a thread never changes core. A try for a Switch 2 game's code, which signs its return addresses with a key
        // of the processor's: were the key not the same on every core for this process, a thread moved between a function's start
        // and its return would return to nowhere.)
        if (!rc && nx2_pin) {
            const s32 core = (s32)r[5] >= 0 ? (s32)r[5] : (s32)(count % 3);
            svcSetThreadCoreMask(h, core, 1u << core);
        }
#endif
#ifdef NX2_GAME_MB
        if (!rc) {
            s32 now = -9;
            u64 mask_now = 0;
            svcGetThreadCoreMask(&now, &mask_now, h);
            nx2_log("[svc] thread %u of the game's (handle %x): priority %d, core %d asked; it has core %d, cores %x\n", (u64)count, (u64)h, (s64)(s32)r[4],
                    (s64)(s32)r[5], (s64)now, mask_now);
        }
#endif
        if (rc || nx2_debug) nx2_log("[svc] thread %u of the game's: priority %d, core %d: %x%s\n", (u64)count, (s64)(s32)r[4], (s64)(s32)r[5], (u64)rc, rc ? " (REFUSED)" : "");
        r[0] = rc, r[1] = h;
        return 1;
    }
#ifdef NX2_BUILT_NUP
    case 0x09: {  // StartThread(handle)
        if (!trace_zelda_worker()) return 0;
        const Handle handle = (Handle)r[0];
        if (handle == INVALID_HANDLE) return 0;
        for (unsigned i = 47; i < sizeof nx2_threads / sizeof *nx2_threads; ++i) {
            if (nx2_threads[i] != handle) continue;
            if (i == 53) __atomic_store_n(&effect_worker, handle, __ATOMIC_RELEASE);
            nx2_log("[thread-start] Starting #%u, handle=%x\n", (u64)i + 1, (u64)handle);
            r[0] = svcStartThread(handle);
            nx2_log("[thread-start] Start #%u returned %x\n", (u64)i + 1, r[0]);
            return 1;
        }
        return 0;
    }
#endif
    case 0x2C:
    case 0x2D: {  // MapPhysicalMemory, UnmapPhysicalMemory(address, size): done here, so that what the kernel says is seen
        const u32 rc = n == 0x2C ? svcMapPhysicalMemory((void *)r[0], r[1]) : svcUnmapPhysicalMemory((void *)r[0], r[1]);
        static u64 mapped;
        static u32 said;
        const u64 now = n == 0x2C ? __atomic_add_fetch(&mapped, rc ? 0 : r[1], __ATOMIC_RELAXED) : __atomic_sub_fetch(&mapped, rc ? 0 : r[1], __ATOMIC_RELAXED);
        const u32 k = __atomic_add_fetch(&said, 1, __ATOMIC_RELAXED);
        if (rc || k <= 8 || (k & (k - 1)) == 0) {
            u64 total = 0, used = 0;
            svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
            svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
            nx2_log("[svc] %s of %x bytes at %x: %x%s (call %u; %u KB mapped so; the process has %u KB free)\n", n == 0x2C ? "MapPhysicalMemory" : "UnmapPhysicalMemory",
                    r[1], r[0], (u64)rc, rc ? " (REFUSED)" : "", (u64)k, now >> 10, (total - used) >> 10);
        }
        r[0] = rc;
        return 1;
    }
    case 0x45: {  // CreateEvent(out writable handle, out readable handle): done here, so that what the kernel says is seen
        Handle w = 0, rd = 0;
        const u32 rc = svcCreateEvent(&w, &rd);
        static u32 made;
        const u32 k = __atomic_add_fetch(&made, 1, __ATOMIC_RELAXED);
        if (rc || (k & (k - 1)) == 0) nx2_log("[svc] CreateEvent %u: %x%s (handles %x, %x)\n", (u64)k, (u64)rc, rc ? " (REFUSED)" : "", (u64)w, (u64)rd);
        r[0] = rc, r[1] = w, r[2] = rd;
        return 1;
    }
    case 0x15: {  // CreateTransferMemory(out handle, address, size, access): done here, so that what the kernel says is seen
        Handle h = 0;
        const u32 rc = svcCreateTransferMemory(&h, (void *)r[1], r[2], (u32)r[3]);
        static u32 said;
        if (rc || __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 16)
            nx2_log("[svc] CreateTransferMemory of %x bytes at %x, access %u: %x%s\n", r[2], r[1], r[3], (u64)rc, rc ? " (REFUSED)" : "");
        r[0] = rc, r[1] = h;
        return 1;
    }
    case 0x13: {  // MapSharedMemory(handle, address, size, access)
        const u32 rc = svcMapSharedMemory((Handle)r[0], (void *)r[1], r[2], (u32)r[3]);
        static u32 said;
        if (rc || __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 16)
            nx2_log("[svc] MapSharedMemory of %x bytes at %x, access %u: %x%s\n", r[2], r[1], r[3], (u64)rc, rc ? " (REFUSED)" : "");
        r[0] = rc;
        return 1;
    }
#ifdef __SWITCH2__
    case 0x0F: {  // SetThreadCoreMask(thread, core, mask)
        if (!nx2_pin) {
#ifdef NX2_GAME_MB
            // (a Switch 2 game's own: done here, so that what was asked and what the kernel said are seen, every time)
            // (said for the first 64, for every refusal, and for all of them with the long log: a game moves its threads
            // among the cores some 40 times a second as it plays, 3701 times in a run of a minute and a half; log, 2026-11-26)
            const u32 h = (u32)r[0], rc = svcSetThreadCoreMask((Handle)r[0], (s32)r[1], (u32)r[2]);
            static u32 said;
            if (rc || nx2_debug || __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 64) {
                s32 now = -9;
                u64 mask_now = 0;
                svcGetThreadCoreMask(&now, &mask_now, (Handle)h);
                nx2_log("[svc] SetThreadCoreMask of thread %x: core %d, cores %x asked: %x%s; it has core %d, cores %x now\n", (u64)h, (s64)(s32)r[1], r[2],
                        (u64)rc, rc ? " (REFUSED)" : "", (s64)now, mask_now);
            }
            r[0] = rc;
            return 1;
#else
            return 0;
#endif
        }
        const u64 mask = r[2] & 0x3F;
        s32 core = (s32)r[1];
        if (!mask) return 0;  // (no change of the mask asked: the kernel's own)
        if (core < 0 || !(mask >> core & 1)) core = __builtin_ctzll(mask);
        r[0] = svcSetThreadCoreMask((Handle)r[0], core, 1u << core);
        return 1;
    }
#endif
    case 0x03: {  // SetMemoryAttribute(address, size, mask, value)
        // A game's SDK makes the memory it shares with the GPU uncached (mask 8, value 8), which a Switch's GPU wants: it
        // reads that memory itself. With Eden's graphics core nothing but the CPU reads it, Eden for every buffer and texture
        // it takes from the game, and uncached memory was read at half a GB a second where the port's own is read at five
        // (a game of large textures skipped: its buffers' and textures' sums were a third of each frame; log, 2026-11-28).
        // So the game is told it is done, and the memory stays as it is.
        extern int nx2_eden_on;
        // (the same with the port's own graphics for a Switch game: its textures are copied from that memory, by the CPU)
#ifdef NX2_BUILT_NUP
        const int switch1 = NX2_SWITCH1_CODE;
#else
        const int switch1 = 0;
#endif
        if ((nx2_eden_on || switch1) && (r[2] & 8)) {
            static u32 said;
            if (said < 3) said++, nx2_log("[svc] SetMemoryAttribute (%x, %x, %x, %x): with Eden's graphics the memory is left cached, and the game told it is done\n", r[0], r[1], r[2], r[3]);
            r[0] = 0;
            return 1;
        }
        return 0;
    }
    case 0x01: {  // SetHeapSize(out address, size): the host's heap is this program's; the game's is a block of it
        const u64 size = r[1];
        if (live_base) {  // (a Switch 2 game's: the kernel's own heap, made larger after the host's part)
            void *at = NULL;
            const u32 rc = size > heap_max ? 0xD201 : svcSetHeapSize(&at, live_host + size);
            nx2_log("[svc] SetHeapSize %x (%u MB): the kernel's heap made the host's %u MB and that: %x%s\n", size, size >> 20, live_host >> 20, (u64)rc,
                    size > heap_max ? " (more than the game was told of)" : rc ? " (REFUSED)" : "");
            if (!rc) heap_now = size;
            r[0] = rc;
            r[1] = live_base + live_host;
            return 1;
        }
        if (!heap_base || size > heap_max) {
            nx2_log("[svc] SetHeapSize %x: more than the %x set aside\n", size, heap_max);
            r[0] = 0xD201;  // out of memory (kernel)
            return 1;
        }
        heap_now = size;
        r[0] = 0;
        r[1] = (u64)heap_base;
        return 1;
    }
    case 0x07:  // ExitProcess
        nx2_log("[svc] the game exits\n");
        for (u32 k = 0; k < 0xC0; k++)
            if (counts[k]) nx2_log("[svc] %2x %s: %u calls\n", (u64)k, name_of(k), (u64)counts[k]);
        nx2_exit();
    case 0x26: {  // Break(reason, address, size)
        const char *module;
        u64 off;
        site_of(r, &module, &off);
        nx2_log("[svc] Break: reason %x, %x, %x, from %s+%x\n", r[0], r[1], r[2], module, off);
#if defined(NX2_BUILT_NUP)
        if (!(r[0] & 0x80000000u)) guest_abort_callers(r);
#elif defined(__SWITCH2__)
        callers_said();
#endif
        if (r[1] && r[2] == 4) nx2_log("[svc] Break: the result given is %x\n", (u64) * (const u32 *)r[1]);
        if (r[0] & 0x80000000u) {  // a notification only: the game goes on
            r[0] = 0;
            return 1;
        }
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
        {
            extern void nx2_recover_abort(u32 reason, u64 where);
            nx2_recover_abort(r[1] && r[2] == 4 ? *(const u32 *)r[1] : 0, off);
        }
#endif
        nx2_crash("the game's SDK ended the program itself (an abort: the lines before \"Break\" at the log's end say what it had just asked for)");
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
        {
            extern void nx2_crash_now(const char *why);
            extern void nx2_recover_close(void);
            nx2_log("[svc] the program is closed, the game having ended itself\n");
            nx2_crash_now("the game's SDK ended the program itself (an abort: the lines before \"Break\" at the log's end say what it had just asked for)");
            nx2_recover_close();
        }
#endif
        nx2_exit();
    }
    case 0x27: {  // OutputDebugString(text, size)
        char text[200];
        const u64 len = r[1] < sizeof text - 1 ? r[1] : sizeof text - 1;
        for (u64 k = 0; k < len; k++) text[k] = ((const char *)r[0])[k];
        text[len] = 0;
        nx2_log("[game] %s%s", text, len && text[len - 1] == '\n' ? "" : "\n");
        r[0] = 0;
        return 1;
    }
    default: return 0;
    }
}
