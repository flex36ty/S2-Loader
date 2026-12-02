// A Switch 2's graphics for a Switch game that draws with OpenGL ES. The game's own driver (in its SDK modules) talks to the Switch's
// GPU through the nvdrv service, which a Switch 2 refuses a homebrew program (sm: result 1015; log, 2026-11-22), and whose GPU is
// another. But such a game reaches the driver through very little: EGL's entry points, imported by name, and every GL function
// asked of eglGetProcAddress. So those imports are bound to the host's EGL (ounce-devkit's, over Vulkan) instead of the SDK's, and
// the SDK functions that start the driver and make its window do nothing.
// The host's functions run with the host library's thread-local data in place of the SDK's (svc_entry.s, nx2_host_call).
#ifdef __SWITCH2__
#include <switch.h>

#include <EGL/egl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nx2.h"
#ifdef NX2_BUILT_NUP
#include <sys/stat.h>
#include "nupbuilt.h"
#endif

#ifndef NX2_NAME
#define NX2_NAME "game"
#endif
#define HOST_MAX 1024
extern const u32 nx2_host_pool[];
void *nx2_host_targets[HOST_MAX];
u64 nx2_tls_game[32], nx2_tls_host[32];
static u32 host_count;
static int res_w = 1920, res_h = 1080;  // the size of the picture: the window's, and what the game is told (the menu's setting)

static void font_load(void);
void nx2_gl_config(void) {
    res_h = nx2_menu_load(), res_w = res_h * 16 / 9;
#ifdef NX2_BUILT_NUP
    {
        extern bool nup_diag_load(uint64_t title_id, int which);
        if (nup_diag_load(nx2_built_config.title_id, 10)) res_h = 720, res_w = 1280;  // (the launcher's "Console profile" setting of the game)
        // (Higher clocks: asked of the system as a game asks for them, of the configurations a Switch game may have when it is held in
        // hand. The system takes one or refuses it; what it answers is said. What ours was started with is the slowest of them.)
        {
            ApmPerformanceMode mode = ApmPerformanceMode_Invalid;
            u32 was[2] = {0, 0};
            const Result ready = apmInitialize();
            if (R_SUCCEEDED(ready)) {
                apmGetPerformanceMode(&mode);
                for (int k = 0; k < 2; k++) apmGetPerformanceConfiguration((ApmPerformanceMode)k, &was[k]);
                nx2_log("[clocks] the console is %s; the configurations: handheld %x, docked %x\n", mode == ApmPerformanceMode_Boost ? "docked" : mode == ApmPerformanceMode_Normal ? "held in hand" : "in a mode that isn't known", (u64)was[0], (u64)was[1]);
                if (nup_diag_load(nx2_built_config.title_id, 11)) {
                    static const u32 wanted[3] = {0x92220008, 0x92220007, 0x00020004};
                    for (int k = 0; k < 3; k++) {
                        const Result rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, wanted[k]);
                        u32 now = 0;
                        apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &now);
                        nx2_log("[clocks] %x is asked for in handheld: %x; it is %x now\n", (u64)wanted[k], (u64)rc, (u64)now);
                        if (R_SUCCEEDED(rc) && now == wanted[k]) break;
                    }
                }
                // (the session is kept: what it set goes with it)
            } else nx2_log("[clocks] the service of performance isn't to be had (%x)\n", (u64)ready);
        }
    }
#endif
    font_load();
    if (nx2_debug) {
        // (What the host's OpenGL and its Vulkan driver say of their own troubles goes to a file, <folder>/stderr.txt: they say it
        // to the error stream, which a homebrew program has nowhere to show. Asked of a game, whose pictures stop
        // with the driver saying that its work for the GPU failed and nothing of why; 2026-11-23. loader.c's watcher has the file
        // put on the card every few seconds.)
        if (freopen(nx2_log_at("stderr.txt"), "w", stderr)) setvbuf(stderr, NULL, _IONBF, 0);
        setenv("MESA_DEBUG", "1", 1);
        setenv("MESA_LOG_LEVEL", "debug", 1);
        fprintf(stderr, "nx2: the host's own messages follow\n");
    }
    nx2_log("[gl] the picture: %ux%u (<folder>/settings.cfg, or the menu: Plus and Minus held five seconds)\n", (u64)res_w, (u64)res_h);
#ifdef NX2_BUILT_NUP
    {
        // (The host's OpenGL compiles a shader's last step when something is first drawn with it, and a game that draws with
        // OpenGL stuck for a moment each time something new came into view. With the launcher's "Shader cache" setting of the
        // game, the host is told to keep what it compiles in a file in the game's folder and take it from there at the next
        // run: its own cache, which it has but doesn't use with no place said for it. 2026-11-28.)
        extern bool nup_diag_load(uint64_t title_id, int which);
        // (Always, for a game drawn by the port's own graphics: a program's link alone takes a hundred milliseconds and more, at each start
        // again, and the game stuck for it each time something new came into view; 2026-11-30.)
        extern int nup_graphics_load(uint64_t title_id);
        if (nup_diag_load(nx2_built_config.title_id, 5) || nup_graphics_load(nx2_built_config.title_id) == 2 /* native */) {
            // How OpenGL's own driver tells Vulkan's what a draw reads. Left to itself it puts that in memory, and the GPU's own reader of commands
            // has then to fetch, for each uniform block of each draw, where that is, and waits: a microsecond of the GPU's for each block, two for
            // each texture, as measured (drawbench.h). "lazy": said in the commands themselves.
            if (nx2_built_config.title_id == 0x0100f2c0115b6000ull) {
                setenv("ZINK_DESCRIPTORS", "lazy", 1);
                nx2_log("[gl] what a draw reads is said in the commands (ZINK_DESCRIPTORS=lazy)\n");
            }
            mkdir(nx2_at("glcache"), 0777);
            setenv("MESA_SHADER_CACHE_DIR", nx2_at("glcache"), 1);
            // (Tears of the Kingdom, for a trial: three of its runs ended while a pipeline's kept part was being waited for. 2026-12-01)
            const int without = 0;
            setenv("MESA_SHADER_CACHE_DISABLE", without ? "true" : "false", 1);
            if (without) nx2_log("[gl] (and it is off for this run of this game: a trial, for how it ends)\n");
            setenv("MESA_DISK_CACHE_SINGLE_FILE", "1", 1);
            setenv("MESA_SHADER_CACHE_MAX_SIZE", "512M", 1);
            nx2_log("[gl] the host OpenGL's cache of compiled shaders is kept in <folder>/glcache (the launcher's setting of the game)\n");
        }
    }
#endif
}

// the upper half of the main thread's thread-local region, as the host library has it: taken before the SDK makes it its own
void nx2_host_capture(void) {
    u8 *tls;
    __asm__("mrs %0, tpidrro_el0" : "=r"(tls));
    memcpy(nx2_tls_host, tls + 0x100, sizeof nx2_tls_host);
}

// The kernel's handle of the thread that is running, for the host's half of its thread-local region (svc_entry.s), or 0 when it
// isn't known. The SDK keeps it in its record of the thread (nn::os::GetCurrentThread), where isn't looked up: the record is
// searched for one of the handles the kernel gave the game's threads (svc.c keeps them) or the main thread's, once per thread.
u32 nx2_main_handle;
// (With the crash log on, the launcher's setting: each call the game makes into the host's OpenGL is said before it is made, by
// the name the game asked for it with, the first 30000 of them. A game the console closed at its start, for a jump to no code,
// left nothing after the functions it had asked for; 2026-11-28.)
static const char *host_names[HOST_MAX];
static u32 host_calls;  // how many calls into the host's libraries the game has made (h_swap says how many a picture)
// What a picture that comes late was held by: the time its calls into the host's libraries took in all, and the longest of them;
// the time reading the game's data took (nspread.c). Counted from one picture shown to the next, and said of a picture that
// took more than 40 ms, the first sixty such. A game stuck for a twentieth of a second now and then, and the pictures' own
// timing says when, not why; 2026-11-28.
extern volatile u64 nx2_rom_ticks, nx2_rom_reads, nx2_rom_bytes;  // (nspread.c)
static u64 shown_at;  // when the last picture was shown (the host's swap returned)
void nx2_swap_shown(u64 at) { shown_at = at; }
static volatile u64 took_all, took_most;
static volatile u32 took_most_index, took_count;
// --- host lock begin
// One of the game's threads at a time is the host. What a thread borrows for a call is the main thread's own half of the thread-local
// region (nx2_tls_host), and with it the host's thread-local things, all threads the same: the memory allocator's heap of the thread, which
// has no lock because a thread is alone in it, and OpenGL's current context. A shader translated by one thread while a list was run
// by another had two threads in one heap (found reading the allocator, 2026-11-30; games that crashed at no one place). A thread that
// is the host already goes in again. Only where the graphics are the port's own NVN: nx2_host_locks.
int nx2_host_locks;
static volatile u64 host_owner;
static u32 host_depth;
static volatile u32 host_waited;
static void host_lock(u64 me) {
    if (__atomic_load_n(&host_owner, __ATOMIC_RELAXED) == me) {
        host_depth++;
        return;
    }
    for (u32 tries = 0;; tries++) {
        u64 none = 0;
        if (__atomic_compare_exchange_n(&host_owner, &none, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
        if (!tries) __atomic_fetch_add(&host_waited, 1, __ATOMIC_RELAXED);
        svcSleepThread(20000);  // (it sleeps: one above the owner on its core would keep it from ever going on)
    }
    host_depth = 1;
}
static void host_unlock(u64 me) {
    if (__atomic_load_n(&host_owner, __ATOMIC_RELAXED) != me) return;  // (its call began before there was a lock)
    if (!--host_depth) __atomic_store_n(&host_owner, 0, __ATOMIC_RELEASE);
}
// --- host lock end
static u64 host_me(void) {
    u64 tls;
    __asm__("mrs %0, tpidrro_el0" : "=r"(tls));
    return tls;
}
static u32 thread_handle(u32 index, u64 from);
u32 nx2_thread_handle(u32 index, u64 from) {
    const u32 handle = thread_handle(index, from);
    if (nx2_host_locks) host_lock(host_me());
    return handle;
}
void nx2_host_took(u32 index, u64 ticks) {
    host_unlock(host_me());
    __atomic_fetch_add(&took_all, ticks, __ATOMIC_RELAXED), __atomic_fetch_add(&took_count, 1, __ATOMIC_RELAXED);
    if (ticks > took_most) took_most = ticks, took_most_index = index;
}
static u32 thread_handle(u32 index, u64 from) {
    extern u32 nx2_threads[96];
    __atomic_fetch_add(&host_calls, 1, __ATOMIC_RELAXED);
    {
        extern int nx2_log_waits(void);
        extern volatile int nx2_loading __attribute__((weak));
        static int left = 30000;
        extern int nx2_log_slow(void);
        if (left > 0 && nx2_log_slow() && !(&nx2_loading && nx2_loading)) {
            left--;
            const void *to = index < HOST_MAX ? nx2_host_targets[index] : NULL;
            const char *fm = "?";
            u64 fo = from;
            nx2_where(from, &fm, &fo);
            nx2_log("[gl] call %u: %s (at %p), from %s+%x\n", (u64)index, index < HOST_MAX && host_names[index] ? host_names[index] : "one of the port's own", to, fm, fo);
        }
    }
    static void *(*current)(void);
    static struct {
        const void *record;
        u32 handle, at;  // (the handle, and where in the record it was found)
    } known[128];
    static u32 known_count;
    if (!nx2_threads[0]) return 0;  // (the game hasn't made a thread yet: the SDK may not be ready to be asked)
    if (!current) current = (void *(*)(void))nx2_symbol("_ZN2nn2os16GetCurrentThreadEv");
    const u32 *record = current ? current() : NULL;
    if (!record) return 0;
    const u32 count = __atomic_load_n(&known_count, __ATOMIC_ACQUIRE);
    for (u32 k = 0; k < count && k < 128; k++)
        if (known[k].record == record) {
            // (A thread that has ended leaves its record to another: what is in it now is that one's handle. The old one was gone by, and
            // the host's locks were marked with a thread that was no more, or with one that waited somewhere else; 2026-11-30.)
            if (known[k].handle && record[known[k].at] == known[k].handle) return known[k].handle;
            u32 now_ = 0, place = 0;
            for (u32 i = 0; i < 0x1C0 / 4 && !now_; i++) {
                const u32 v = record[i];
                if (!v) continue;
                if (v == nx2_main_handle) now_ = v, place = i;
                for (u32 j = 0; j < 96 && !now_; j++)
                    if (nx2_threads[j] == v) now_ = v, place = i;
            }
            static u32 said;
            if (said++ < 20) nx2_log("[gl] a thread's record (%p) was another's before: its handle is %x, and was %x\n", (u64)record, (u64)now_, (u64)known[k].handle);
            known[k].at = place, known[k].handle = now_;
            return now_;
        }
    u32 handle = 0, place = 0;
    for (u32 i = 0; i < 0x1C0 / 4 && !handle; i++) {
        place = i;
        const u32 v = record[i];
        if (!v) continue;
        if (v == nx2_main_handle) handle = v;
        for (u32 k = 0; k < 96 && !handle; k++)
            if (nx2_threads[k] == v) handle = v;
    }
    const u32 at = __atomic_fetch_add(&known_count, 1, __ATOMIC_ACQ_REL);
    if (at < 128) known[at].handle = handle, known[at].at = place, known[at].record = record;
    else __atomic_store_n(&known_count, 128, __ATOMIC_RELEASE);
    return handle;
}

// what the game calls to reach a host function
static void *through_host(void *target) {
    for (u32 k = 0; k < host_count; k++)
        if (nx2_host_targets[k] == target) return (void *)(nx2_host_pool + 2 * k);
    if (host_count >= HOST_MAX) return NULL;
    nx2_host_targets[host_count] = target;
    return (void *)(nx2_host_pool + 2 * host_count++);
}

// ---------------------------------------------------------------- EGL (these run as the host: called through nx2_host_call)
static u32 proc_logged;
// A function of OpenGL's the game asks for and can't be given (the host's OpenGL doesn't have it, or no room is left to reach
// it through): the game is handed one of these in its place, which says the function's name when called and answers 0. Handed
// nothing, a game that doesn't look at what it was given jumped to no code at all, and the console closed it with nothing in
// the log: the name was still in the log's memory (a game at its start, twice; 2026-11-28). The log is put on the card as soon
// as one is missing, for the same reason.
void nx2_log_flush(void);
enum { GL_MISSING = 64 };
static const char *gl_missing_name[GL_MISSING];
static u32 gl_missing_count, gl_missing_said[GL_MISSING];
static u64 gl_missing_called(u32 k) {
    if (gl_missing_said[k]++ < 3) nx2_log("[gl] %s is called, which the game couldn't be given: answered 0\n", gl_missing_name[k] ? gl_missing_name[k] : "?");
    return 0;
}
#define GLM(k) static u64 gl_missing_##k(void) { return gl_missing_called(k); }
#define GLM8(k) GLM(k##0) GLM(k##1) GLM(k##2) GLM(k##3) GLM(k##4) GLM(k##5) GLM(k##6) GLM(k##7)
GLM8(0) GLM8(1) GLM8(2) GLM8(3) GLM8(4) GLM8(5) GLM8(6) GLM8(7)
#undef GLM
#define GLM(k) gl_missing_##k,
static u64 (*const gl_missing_fn[GL_MISSING])(void) = {GLM8(0) GLM8(1) GLM8(2) GLM8(3) GLM8(4) GLM8(5) GLM8(6) GLM8(7)};
#undef GLM
#undef GLM8
// glCompileShader, as the game is given it: the host's, and then what came of it. A shader that didn't compile is said with the
// compiler's own words and its text (the first of them at any rate, and the first three shaders whether they compiled or not):
// a game that can't go on without a shader ends itself there, and its own words for it go nowhere (a game at its first
// shader; 2026-11-28).
void glCompileShader(unsigned shader);
void glGetShaderiv(unsigned shader, unsigned what, int *value);
void glGetShaderInfoLog(unsigned shader, int room, int *length, char *log);
void glGetShaderSource(unsigned shader, int room, int *length, char *text);
const unsigned char *glGetString(unsigned name);
// The game's own clocks, watched (the port's own graphics only): gettimeofday and nn::os::GetSystemTick as the game's main
// module is given them. What each said when it was last read is kept, and h_swap says how far each went over the pictures it
// reports beside how far the console's own timer went: a game shown sixty pictures a second, each one drawn in full, looked
// like thirty with skips, and a clock that steps unevenly or runs at another rate would do that (2026-11-28).
static int (*real_gettimeofday)(s64 *tv, void *zone);
static s64 (*real_system_tick)(void);
static volatile s64 clock_day_us, clock_tick;
static volatile u32 clock_day_reads, clock_tick_reads;
static int watch_gettimeofday(s64 *tv, void *zone) {
    const int r = real_gettimeofday(tv, zone);
    if (tv) clock_day_us = tv[0] * 1000000 + tv[1];
    clock_day_reads++;
    return r;
}
static s64 watch_system_tick(void) {
    const s64 t = real_system_tick();
    clock_tick = t, clock_tick_reads++;
    return t;
}
// The sizes a game that draws with OpenGL works at, said as it sets them (the first of each, and each new one, a few dozen in
// all): the viewports, the textures it makes with no texels given (what it draws into), its renderbuffers. And OpenGL's own
// errors, looked for once a picture. A game looked coarser than it does on a Switch, and the log had no size of anything
// it drew into; 2026-11-28.
void glViewport(int x, int y, int w, int h);
void glTexImage2D(unsigned target, int level, int inner, int w, int h, int border, unsigned format, unsigned type, const void *texels);
void glRenderbufferStorage(unsigned target, unsigned format, int w, int h);
unsigned glGetError(void);
static int size_new(u32 *seen, u32 *count, u32 room, u32 key) {
    for (u32 k = 0; k < *count; k++)
        if (seen[k] == key) return 0;
    if (*count >= room) return 0;
    seen[(*count)++] = key;
    return 1;
}
static void h_viewport(int x, int y, int w, int h) {
    static u32 seen[24], count;
    if (size_new(seen, &count, 24, (u32)w << 16 | (u32)(h & 0xFFFF))) nx2_log("[gl] a viewport of %dx%d (at %d, %d)\n", (s64)w, (s64)h, (s64)x, (s64)y);
    glViewport(x, y, w, h);
}
static void h_tex_image_2d(unsigned target, int level, int inner, int w, int h, int border, unsigned format, unsigned type, const void *texels) {
    static u32 seen[40], count;
    if (!texels && !level && size_new(seen, &count, 40, (u32)w << 16 | (u32)(h & 0xFFFF)))
        nx2_log("[gl] a texture to draw into: %dx%d, inner format %x (format %x, type %x)\n", (s64)w, (s64)h, (u64)(u32)inner, (u64)format, (u64)type);
    glTexImage2D(target, level, inner, w, h, border, format, type, texels);
}
static void h_renderbuffer_storage(unsigned target, unsigned format, int w, int h) {
    static u32 seen[24], count;
    if (size_new(seen, &count, 24, (u32)w << 16 | (u32)(h & 0xFFFF))) nx2_log("[gl] a renderbuffer of %dx%d, format %x\n", (s64)w, (s64)h, (u64)format);
    glRenderbufferStorage(target, format, w, h);
}
static void h_compile_shader(unsigned shader);
static void h_shader_source(unsigned shader, int count, const char *const *strings, const int *lengths);
// glBufferSubData, as the game is given it. The host's OpenGL, asked to write into a buffer the GPU still draws from, waited
// for the GPU to be done with it: sixty milliseconds and more at a time, four pictures' worth, where a Switch's own driver
// takes the bytes at once (a game's late pictures, each with one such call of 44 to 66 ms in it; log, 2026-11-28). So the
// write is asked for in the two ways that need no waiting: a write of the whole buffer is a new buffer of the same size and use
// with those bytes (glBufferData: the old one is left to the draws that still read it), and a write of a part goes through a
// mapping of that part alone that says its old bytes aren't wanted, which the host answers from memory of its own. What a
// call still takes when it is slow is said, with the buffer's size and use, the first thirty times.
void glBufferSubData(unsigned target, long offset, long size, const void *data);
void glBufferData(unsigned target, long size, const void *data, unsigned usage);
void glGetBufferParameteriv(unsigned target, unsigned what, int *value);
void *glMapBufferRange(unsigned target, long offset, long length, unsigned access);
unsigned char glUnmapBuffer(unsigned target);
// (A write of a part through a mapping waited all the same, 65 ms at a time: small buffers, their first bytes written, a few
// hundred of a kilobyte or so; log, 2026-11-28. So the port keeps a copy of its own of each buffer of up to 256 KB, as the
// game fills it: a write of a part goes into the copy, and the buffer is made anew from the whole copy, which waits for
// nothing. A buffer is known by OpenGL's number of it, asked at each write; one the port has no copy of, or a larger one, is
// written as before.)
void glGetIntegerv(unsigned what, int *value);
void glDeleteBuffers(int count, const unsigned *buffers);
enum { SHADOWS = 4096, SHADOW_MOST = 256 << 10 };
static struct {
    u32 id;
    int total;
    u8 *bytes;
} shadows[SHADOWS];
static u32 buffer_bound(unsigned target) {
    int id = 0;
    if (target == 0x8892 /* GL_ARRAY_BUFFER */) glGetIntegerv(0x8894, &id);
    else if (target == 0x8893 /* GL_ELEMENT_ARRAY_BUFFER */) glGetIntegerv(0x8895, &id);
    return (u32)id;
}
// the copy kept of a buffer (NULL: none); with `make`, a place for one is found if there is none
static int shadow_of(u32 id, int make) {
    if (!id) return -1;
    int empty = -1;
    for (u32 k = 0; k < 16; k++) {
        const u32 at = (id * 2654435761u + k) % SHADOWS;
        if (shadows[at].id == id) return (int)at;
        if (!shadows[at].id && empty < 0) empty = (int)at;
    }
    if (make && empty >= 0) shadows[empty].id = id, shadows[empty].total = 0, shadows[empty].bytes = NULL;
    return make ? empty : -1;
}
static void shadow_drop(u32 id) {
    const int at = shadow_of(id, 0);
    if (at >= 0) free(shadows[at].bytes), shadows[at].bytes = NULL, shadows[at].total = 0, shadows[at].id = 0;
}
// the buffer is filled anew: the copy is as it is filled (zeros where the game gives no bytes)
static void shadow_fill(unsigned target, long size, const void *data) {
    const u32 id = buffer_bound(target);
    if (!id) return;
    if (size <= 0 || size > SHADOW_MOST) {
        shadow_drop(id);
        return;
    }
    const int at = shadow_of(id, 1);
    if (at < 0) return;
    if (shadows[at].total != (int)size) {
        u8 *bytes = realloc(shadows[at].bytes, (size_t)size);
        if (!bytes) {
            shadow_drop(id);
            return;
        }
        shadows[at].bytes = bytes, shadows[at].total = (int)size;
    }
    if (data) memcpy(shadows[at].bytes, data, (size_t)size);
    else memset(shadows[at].bytes, 0, (size_t)size);
}
static void h_buffer_data(unsigned target, long size, const void *data, unsigned usage) {
    shadow_fill(target, size, data);
    glBufferData(target, size, data, usage);
}
static void h_delete_buffers(int count, const unsigned *buffers) {
    for (int k = 0; k < count && buffers; k++) shadow_drop(buffers[k]);
    glDeleteBuffers(count, buffers);
}
static void h_buffer_sub_data(unsigned target, long offset, long size, const void *data) {
    static u32 said, whole, parts, plain, copies;
    const u64 began = armGetSystemTick();
    int total = 0, usage = 0, how = 0;
    glGetBufferParameteriv(target, 0x8764 /* GL_BUFFER_SIZE */, &total);
    glGetBufferParameteriv(target, 0x8765 /* GL_BUFFER_USAGE */, &usage);
    const int kept = size > 0 && data && usage && offset >= 0 && offset + size <= total && total <= SHADOW_MOST ? shadow_of(buffer_bound(target), 0) : -1;
    if (size > 0 && data && offset == 0 && size == total && usage) {
        shadow_fill(target, size, data);
        glBufferData(target, size, data, (unsigned)usage);
        how = 1, whole++;
    } else if (kept >= 0 && shadows[kept].total == total) {
        memcpy(shadows[kept].bytes + offset, data, (size_t)size);
        glBufferData(target, total, shadows[kept].bytes, (unsigned)usage);
        how = 3, copies++;
    } else if (size > 0 && data && offset >= 0 && offset + size <= total) {
        void *to = glMapBufferRange(target, offset, size, 0x0002 /* GL_MAP_WRITE_BIT */ | 0x0004 /* GL_MAP_INVALIDATE_RANGE_BIT */);
        if (to) {
            memcpy(to, data, (size_t)size);
            glUnmapBuffer(target);
            how = 2, parts++;
        }
    }
    if (!how) glBufferSubData(target, offset, size, data), plain++;
    const u64 took = armTicksToNs(armGetSystemTick() - began) / 1000;
    if (took > 20000 && said < 30) {
        said++;
        nx2_log("[gl] a write into a buffer took %u us (%s): %d bytes at %d of a buffer of %d bytes, target %x, use %x; so far %u whole, %u from the port's copy, %u through a mapping, %u plain\n", took,
                how == 1 ? "as a new buffer" : how == 3 ? "as a new buffer from the port's copy" : how == 2 ? "through a mapping of the part" : "plainly", (s64)size, (s64)offset, (s64)total,
                (u64)target, (u64)(u32)usage, (u64)whole, (u64)copies, (u64)parts, (u64)plain);
    }
}
static void *gl_watched(const char *name) {
    if (!strcmp(name, "glCompileShader")) return (void *)h_compile_shader;
    if (!strcmp(name, "glShaderSource")) return (void *)h_shader_source;
    if (!strcmp(name, "glViewport")) return (void *)h_viewport;
    if (!strcmp(name, "glBufferSubData")) return (void *)h_buffer_sub_data;
    if (!strcmp(name, "glBufferData")) return (void *)h_buffer_data;
    if (!strcmp(name, "glDeleteBuffers")) return (void *)h_delete_buffers;
    if (!strcmp(name, "glTexImage2D")) return (void *)h_tex_image_2d;
    if (!strcmp(name, "glRenderbufferStorage")) return (void *)h_renderbuffer_storage;
    return NULL;
}
// glShaderSource, as the game is given it. A Switch game that draws with OpenGL may write its shaders for the desktop's OpenGL
// ("#version 150"), which the Switch's driver takes; the host's is OpenGL ES, whose compiler refuses the line itself ("GLSL 1.50
// is not supported"), and a game without its first shader ended at its start (log, 2026-11-28). So a shader that names a
// version of the desktop's is given ES's in its place: the two languages are the same in nearly everything such a shader
// uses, and ES wants the precision of its numbers and of the less common samplers said, which is said for it.
void glShaderSource(unsigned shader, int count, const char *const *strings, const int *lengths);
static void h_shader_source(unsigned shader, int count, const char *const *strings, const int *lengths) {
    size_t total = 0;
    for (int k = 0; k < count; k++) total += !strings[k] ? 0 : lengths && lengths[k] >= 0 ? (size_t)lengths[k] : strlen(strings[k]);
    static const char head[] = "#version 320 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler3D;\nprecision highp sampler2DArray;\n"
                               "precision highp sampler2DShadow;\nprecision highp samplerCubeShadow;\nprecision highp sampler2DArrayShadow;\n"
                               "precision highp isampler2D;\nprecision highp usampler2D;\nprecision highp samplerCube;\nprecision highp sampler2D;\n";
    char *whole = malloc(2 * total + sizeof head + 64);  // (room for the names that are given a few letters more, below)
    if (!whole) {
        glShaderSource(shader, count, strings, lengths);
        return;
    }
    size_t at = 0;
    for (int k = 0; k < count; k++) {
        if (!strings[k]) continue;
        const size_t n = lengths && lengths[k] >= 0 ? (size_t)lengths[k] : strlen(strings[k]);
        memcpy(whole + at, strings[k], n), at += n;
    }
    whole[at] = 0;
    // (the version's line: the first thing in the text but for blanks. One that says "es" is left as it is.)
    char *v = whole;
    while (*v == ' ' || *v == 9 || *v == 10 || *v == 13) v++;
    char *end = !strncmp(v, "#version", 8) ? strchr(v, 10) : NULL;
    int desktop = 0;
    if (end) {
        desktop = 1;
        for (const char *c = v; c + 1 < end; c++)
            if (c[0] == 'e' && c[1] == 's') desktop = 0;
    }
    static u32 said;
    if (desktop) {
        const size_t rest = strlen(end + 1);
        memmove(whole + sizeof head - 1, end + 1, rest + 1);
        memcpy(whole, head, sizeof head - 1);
        if (said++ < 3) nx2_log("[gl] a shader written for the desktop's OpenGL (its version's line) is given OpenGL ES's in its place\n");
    }
    // (And the names such a shader may give its own things that are words of the language in OpenGL ES: "sample" is one, and
    // a game's shader with a variable of that name didn't compile, "unexpected SAMPLE"; log, 2026-11-28. Each is given a few
    // letters more, wherever it stands as a whole word.)
    if (desktop) {
        static const char *const words[] = {"sample", "patch", "precise", "buffer", "shared", "coherent", "restrict", "readonly", "writeonly", "resource", "subroutine"};
        const size_t room = 2 * total + sizeof head + 64;
        for (char *c = whole + sizeof head - 1; *c; c++) {
            const char before = c[-1];
            if ((before >= 'a' && before <= 'z') || (before >= 'A' && before <= 'Z') || (before >= '0' && before <= '9') || before == '_') continue;
            // (The precisions such a shader names mean nothing on the desktop, where every number is of the highest: here they
            // are kept to, and "mediump" may be sixteen bits, too few to say where in a texture of thousands of texels a
            // texel is. A game's moving things shimmered, each drawn from a large sheet of them; 2026-11-28. So both of the
            // lower ones are made the highest.)
            {
                const char a7 = !strncmp(c, "mediump", 7) ? c[7] : 'x', a4 = !strncmp(c, "lowp", 4) ? c[4] : 'x';
                if (!((a7 >= 'a' && a7 <= 'z') || (a7 >= 'A' && a7 <= 'Z') || (a7 >= '0' && a7 <= '9') || a7 == '_')) {
                    memcpy(c, "highp  ", 7);
                    c += 6;
                    continue;
                }
                if (!((a4 >= 'a' && a4 <= 'z') || (a4 >= 'A' && a4 <= 'Z') || (a4 >= '0' && a4 <= '9') || a4 == '_')) {
                    const size_t rest = strlen(c + 4);
                    if ((size_t)(c - whole) + 5 + rest + 1 > room) break;
                    memmove(c + 5, c + 4, rest + 1);
                    memcpy(c, "highp", 5);
                    c += 4;
                    continue;
                }
            }
            for (u32 w = 0; w < sizeof words / sizeof *words; w++) {
                const size_t n = strlen(words[w]);
                const char after = c[n * (strncmp(c, words[w], n) == 0)];
                if (strncmp(c, words[w], n) || (after >= 'a' && after <= 'z') || (after >= 'A' && after <= 'Z') || (after >= '0' && after <= '9') || after == '_') continue;
                const size_t rest = strlen(c + n);
                if ((size_t)(c - whole) + n + 4 + rest + 1 > room) break;
                memmove(c + n + 4, c + n, rest + 1);
                memcpy(c + n, "_nx2", 4);
                c += n + 3;
                break;
            }
        }
    }
    const char *one = whole;
    glShaderSource(shader, 1, &one, NULL);
    free(whole);
}
static void h_compile_shader(unsigned shader) {
    static u32 seen, failed;
    glCompileShader(shader);
    int ok = 0;
    glGetShaderiv(shader, 0x8B81 /* GL_COMPILE_STATUS */, &ok);
    if (!seen) {
        const unsigned char *version = glGetString(0x1F02 /* GL_VERSION */), *glsl = glGetString(0x8B8C /* GL_SHADING_LANGUAGE_VERSION */);
        nx2_log("[gl] the host's OpenGL says it is \"%s\", its shading language \"%s\"\n", version ? (const char *)version : "?", glsl ? (const char *)glsl : "?");
    }
    if (seen++ >= 3 && (ok || failed >= 4)) return;
    if (!ok) failed++;
    static char text[6000], log[1200];
    int n = 0, m = 0;
    glGetShaderSource(shader, sizeof text - 1, &n, text);
    text[n > 0 && n < (int)sizeof text ? n : 0] = 0;
    glGetShaderInfoLog(shader, sizeof log - 1, &m, log);
    log[m > 0 && m < (int)sizeof log ? m : 0] = 0;
    nx2_log("[gl] shader %u %s (%d bytes of text). The compiler's words:\n", (u64)shader, ok ? "compiled" : "did NOT compile", (s64)n);
    for (char *line = log; *line;) {  // (a line of the log each)
        char *end = strchr(line, 10);
        if (end) *end = 0;
        if (*line) nx2_log("[gl]   | %s\n", line);
        if (!end) break;
        line = end + 1;
    }
    int lines = 0;
    for (char *line = text; *line && lines < (ok ? 12 : 70); lines++) {
        char *end = strchr(line, 10);
        if (end) *end = 0;
        char part[181];
        strncpy(part, line, 180), part[180] = 0;
        nx2_log("[gl]   %d: %s\n", (s64)lines + 1, part);
        if (!end) break;
        line = end + 1;
    }
}
static void *h_get_proc(const char *name) {
    void *f = gl_watched(name) ? gl_watched(name) : (void *)eglGetProcAddress(name);
    void *g = f ? through_host(f) : NULL;
    extern int nx2_log_waits(void);
    if (!g || proc_logged++ < 12 || nx2_log_waits()) nx2_log("[gl] %s: %s\n", name, !f ? "the host's OpenGL doesn't have it" : g ? "bound" : "no room left");
    if (g) {
        const u64 index = (u64)((const u32 *)g - nx2_host_pool) / 2;
        if (index < HOST_MAX && !host_names[index]) host_names[index] = name;
    }
    if (!g) {
        u32 k = 0;
        while (k < gl_missing_count && gl_missing_name[k] != name) k++;
        if (k == gl_missing_count && gl_missing_count < GL_MISSING) gl_missing_name[gl_missing_count++] = name;
        nx2_log_flush();
        if (k < GL_MISSING) return (void *)gl_missing_fn[k];
    }
    return g;
}
static EGLDisplay h_get_display(EGLNativeDisplayType id) {
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    nx2_log("[gl] eglGetDisplay(%p): %p (error %x)\n", (u64)id, (u64)d, (u64)eglGetError());
    return d;
}
static EGLBoolean h_initialize(EGLDisplay d, EGLint *major, EGLint *minor) {
    EGLint a = 0, b = 0;
    const EGLBoolean ok = eglInitialize(d, &a, &b);
    nx2_log("[gl] eglInitialize: %u, EGL %u.%u (error %x)\n", (u64)ok, (u64)a, (u64)b, (u64)eglGetError());
    if (major) *major = a;
    if (minor) *minor = b;
    return ok;
}
static EGLBoolean h_choose_config(EGLDisplay d, const EGLint *attribs, EGLConfig *configs, EGLint size, EGLint *count) {
    for (u32 k = 0; attribs && attribs[k] != EGL_NONE && k < 40; k += 2) nx2_log("[gl]   config asked: %x = %x\n", (u64)(u32)attribs[k], (u64)(u32)attribs[k + 1]);
    const EGLBoolean ok = eglChooseConfig(d, attribs, configs, size, count);
    nx2_log("[gl] eglChooseConfig: %u, %d configs (error %x)\n", (u64)ok, (s64)(count ? *count : -1), (u64)eglGetError());
    return ok;
}
static EGLContext h_create_context(EGLDisplay d, EGLConfig config, EGLContext share, const EGLint *attribs) {
    for (u32 k = 0; attribs && attribs[k] != EGL_NONE && k < 20; k += 2) nx2_log("[gl]   context asked: %x = %x\n", (u64)(u32)attribs[k], (u64)(u32)attribs[k + 1]);
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLContext c = eglCreateContext(d, config, share, attribs);
    nx2_log("[gl] eglCreateContext: %p (error %x)\n", (u64)c, (u64)eglGetError());
    return c;
}
static EGLSurface h_create_surface(EGLDisplay d, EGLConfig config, EGLNativeWindowType window, const EGLint *attribs) {
    // the window at the size the game is told the screen has (below): as it comes, the two differed and a corner of the picture
    // filled the screen (seen on the console, 2026-11-22)
    const Result sized = nwindowSetDimensions(nwindowGetDefault(), (u32)res_w, (u32)res_h);
    u32 ww = 0, wh = 0;
    nwindowGetDimensions(nwindowGetDefault(), &ww, &wh);
    nx2_log("[gl] the window: %ux%u asked (%x), %ux%u now\n", (u64)res_w, (u64)res_h, (u64)sized, (u64)ww, (u64)wh);
    EGLSurface s = eglCreateWindowSurface(d, config, nwindowGetDefault(), attribs);
    nx2_log("[gl] eglCreateWindowSurface (window %p): %p (error %x)\n", (u64)window, (u64)s, (u64)eglGetError());
    return s;
}
static EGLBoolean h_make_current(EGLDisplay d, EGLSurface draw, EGLSurface read, EGLContext c) {
    const EGLBoolean ok = eglMakeCurrent(d, draw, read, c);
    nx2_log("[gl] eglMakeCurrent: %u (error %x)\n", (u64)ok, (u64)eglGetError());
    return ok;
}
static u32 swaps;
extern int nx2_nvn_thread(void);  // (nvn2.c: the drawing thread is on; its steps aren't said, each waited for the card)
static EGLBoolean h_swap(EGLDisplay d, EGLSurface s) {
    // (Where a picture's time goes, for a game that draws with OpenGL: from one picture shown to the next, and of that the
    // time inside the host's eglSwapBuffers, which includes waiting for the screen. Said every 300 pictures. A game ran at
    // thirty pictures a second with skips and the log had nothing to say of it; 2026-11-28.)
    static u64 last, between, inside, worst, worst_inside;
    static u32 counted, steady, slow, slower;
    // (and how much the game did for each picture: the calls it made into OpenGL since the one before. A game that shows the
    // same picture twice makes next to none for the second: pictures of fewer than a third of the usual count are counted.)
    static u32 calls_before, calls_sum, calls_least = ~0u, calls_most, thin, usual;
    {
        const u32 now_calls = __atomic_load_n(&host_calls, __ATOMIC_RELAXED), made = now_calls - calls_before;
        calls_before = now_calls;
        calls_sum += made;
        if (made < calls_least) calls_least = made;
        if (made > calls_most) calls_most = made;
        if (usual && made * 3 < usual) thin++;
    }
    {
        static u32 errors;
        const unsigned e = errors < 40 ? glGetError() : 0;
        if (e) errors++, nx2_log("[gl] OpenGL reports an error before picture %u is shown: %x\n", (u64)swaps, (u64)e);
    }
    const u64 before = armGetSystemTick();
    {
        static u32 said_late;
        const u64 all = __atomic_exchange_n(&took_all, 0, __ATOMIC_RELAXED), most = took_most, rom = __atomic_exchange_n(&nx2_rom_ticks, 0, __ATOMIC_RELAXED);
        const u64 reads = __atomic_exchange_n(&nx2_rom_reads, 0, __ATOMIC_RELAXED), bytes = __atomic_exchange_n(&nx2_rom_bytes, 0, __ATOMIC_RELAXED);
        const u32 count = __atomic_exchange_n(&took_count, 0, __ATOMIC_RELAXED), which = took_most_index;
        took_most = 0;
        const u64 work = shown_at ? armTicksToNs(before - shown_at) / 1000 : 0;  // (from the last picture shown to this one ready)
        if (work > 40000 && swaps > 900 && said_late < 60) {
            said_late++;
            nx2_log("[gl] picture %u took %u us to make: its %u calls into OpenGL took %u us in all, the longest %u us (%s); reading the game's data took %u us (%u reads, %u bytes)\n",
                    (u64)swaps, work, (u64)count, armTicksToNs(all) / 1000, armTicksToNs(most) / 1000,
                    which < HOST_MAX && host_names[which] ? host_names[which] : "one of the port's own", armTicksToNs(rom) / 1000, reads, bytes);
        }
    }
    extern int nx2_log_waits(void);
    if (nx2_log_waits() && !nx2_nvn_thread()) nx2_log("[at] the picture is handed over\n");
    const EGLBoolean ok = eglSwapBuffers(d, s);
    if (nx2_log_waits() && !nx2_nvn_thread()) nx2_log("[at] it was\n");
    const u64 after = armGetSystemTick();
    {
        extern void nx2_swap_shown(u64 at);
        nx2_swap_shown(after);
    }
    if (last) {
        const u64 gap = armTicksToNs(after - last) / 1000, in = armTicksToNs(after - before) / 1000;
        between += gap, inside += in, counted++;
        if (gap > worst) worst = gap;
        if (in > worst_inside) worst_inside = in;
        if (gap <= 18000) steady++;
        else if (gap <= 34000) slow++;
        else slower++;
    }
    last = after;
    // (every 300 pictures for the first minute or so, then every 1800: each report is a few lines to the card)
    if (counted >= (swaps < 3600 ? 300u : 1800u)) {
        nx2_log("[gl] pictures %u to %u: %u us apart on average (the worst %u), %u us of that inside the host's swap (the worst %u); %u came within 18 ms, %u within 34 ms, %u later\n",
                (u64)swaps - counted, (u64)swaps, between / counted, worst, inside / counted, worst_inside, (u64)steady, (u64)slow, (u64)slower);
        nx2_log("[gl]   the game's calls into OpenGL for a picture: %u on average, %u the least, %u the most; %u pictures had fewer than a third of the usual\n",
                (u64)(calls_sum / counted), (u64)calls_least, (u64)calls_most, (u64)thin);
        {
            static s64 day_before, tick_before;
            static u32 day_reads_before, tick_reads_before;
            static u64 real_before;
            const u64 real_now = armTicksToNs(armGetSystemTick()) / 1000;
            if (real_before && (real_gettimeofday || real_system_tick))
                nx2_log("[gl]   over those pictures the console's timer went %u us; the game's gettimeofday went %d us (%u reads), its GetSystemTick %d us (%u reads, at a Switch's 19.2 million a second)\n",
                        real_now - real_before, clock_day_us - day_before, (u64)(clock_day_reads - day_reads_before), (s64)((clock_tick - tick_before) * 10 / 192),
                        (u64)(clock_tick_reads - tick_reads_before));
            real_before = real_now, day_before = clock_day_us, tick_before = clock_tick, day_reads_before = clock_day_reads, tick_reads_before = clock_tick_reads;
        }
        usual = calls_sum / counted;
        calls_sum = 0, calls_least = ~0u, calls_most = 0, thin = 0;
        between = inside = worst = worst_inside = 0, counted = steady = slow = slower = 0;
    }
    if (swaps < 3 || !ok || swaps % 600 == 0) nx2_log("[gl] eglSwapBuffers %u: %u\n", (u64)swaps, (u64)ok);
    swaps++;
    return ok;
}
static EGLBoolean h_destroy_surface(EGLDisplay d, EGLSurface s) { return eglDestroySurface(d, s); }

// ---------------------------------------------------------------- the SDK's own (these run as the game: no host library in them)
// The screen, as the game is told: the size of the window above. (A game picks its size by one of these.)
static void display_resolution(int *w, int *h) { *w = res_w, *h = res_h; }
static int operation_mode(void) { return res_h > 720; }    // 1: docked
static int performance_mode(void) { return res_h > 720; }  // 1: boost

// The controllers' buttons, as the game reads them: seen here for the menu's sake.
__attribute__((weak)) void nx2_nvn_calls_go(void);
static u64 pad_seen;  // every button down in a state read since the last picture
// L, R, X and A held together for a second: the game is closed, as "close the game" in the menu closes it (the system is asked
// to close the application, and the process ends). Asked for, 2026-11-28: a way out of a game without the HOME menu's own steps.
// (The buttons as the game reads them: bit 0 A, 2 X, 6 L, 7 R.)
static void pad_quit(u64 buttons) {
    enum { ALL = 1 << 0 | 1 << 2 | 1 << 6 | 1 << 7 };
    static u64 since;
    static int closing;
    if ((buttons & ALL) != ALL) {
        since = 0;
        return;
    }
    const u64 now = armGetSystemTick();
    if (!since) since = now ? now : 1;
    if (armTicksToNs(now - since) < 1000000000ull || __atomic_exchange_n(&closing, 1, __ATOMIC_ACQ_REL)) return;
    nx2_log("[menu] L, R, X and A were held for a second: the game is closed\n");
    void (*const quit)(void) = (void (*)(void))through_host(nx2_menu_quit);
    if (quit) quit();
    nx2_exit();
}
#define PAD(n) \
    static void (*real_pad##n)(u64 *, const u32 *); \
    static void pad##n(u64 *state, const u32 *id) { \
        real_pad##n(state, id); \
        pad_seen |= state[1]; \
        pad_quit(state[1]); \
        if ((state[1] & 0x300) == 0x300 && nx2_nvn_calls_go) nx2_nvn_calls_go(); /* (ZL and ZR together: the port's NVN says its calls from here; nvn2.c) */ \
    }
PAD(0) PAD(1) PAD(2) PAD(3) PAD(4)
enum { B_A = 1 << 0, B_B = 1 << 1, B_PLUS = 1 << 10, B_MINUS = 1 << 11, B_LEFT = 1 << 12 | 1 << 16, B_UP = 1 << 13 | 1 << 17,
       B_RIGHT = 1 << 14 | 1 << 18, B_DOWN = 1 << 15 | 1 << 19 };

// the buttons now, asked of the SDK as the game does (player 1 in each style it has, and the handheld)
static u64 pad_now(void) {
    u64 state[16], all = 0;
    static const u32 first = 0, handheld = 0x20;
    void (*const fn[5])(u64 *, const u32 *) = {real_pad0, real_pad1, real_pad2, real_pad3, real_pad4};
    for (int k = 0; k < 5; k++) {
        if (!fn[k]) continue;
        state[1] = 0;
        fn[k](state, k == 3 ? &handheld : &first);
        all |= state[1];
    }
    return all;
}

// The menu: the game waits here, in its eglSwapBuffers, while the menu's own pictures are shown.
static void menu(EGLDisplay d, EGLSurface s) {
    void (*const begin)(void) = (void (*)(void))through_host(nx2_menu_begin);
    void (*const end)(void) = (void (*)(void))through_host(nx2_menu_end);
    void (*const draw)(const Nx2Menu *) = (void (*)(const Nx2Menu *))through_host(nx2_menu_draw);
    void (*const save)(int) = (void (*)(int))through_host(nx2_menu_save);
    void (*const set_debug)(int) = (void (*)(int))through_host(nx2_menu_debug);
    EGLBoolean (*const swap)(EGLDisplay, EGLSurface) = (EGLBoolean (*)(EGLDisplay, EGLSurface))through_host(eglSwapBuffers);
    if (!begin || !end || !draw || !save || !swap || !set_debug) return;
    static Nx2Menu m;
    m.screen_w = res_w, m.screen_h = res_h, m.current_h = res_h, m.selected = 0, m.debug = nx2_debug;
    if (!m.res_h) m.res_h = res_h;
    begin();
    u64 before = ~0ull;  // (what is down as the menu opens isn't a press)
    for (;;) {
        const u64 now = pad_now(), press = now & ~before;
        before = now;
        if (press & B_UP) m.selected = (m.selected + 3) % 4;
        if (press & B_DOWN) m.selected = (m.selected + 1) % 4;
        if (m.selected == 2 && (press & (B_LEFT | B_RIGHT | B_A))) {
            m.debug = !m.debug;
            set_debug(m.debug);
        }
        if (m.selected == 1 && (press & (B_LEFT | B_RIGHT | B_A))) {
            m.res_h = m.res_h == 720 ? 1080 : 720;
            save(m.res_h);
        }
        if ((press & B_B) || (m.selected == 0 && (press & B_A))) break;
        if (m.selected == 3 && (press & B_A)) {
            nx2_log("[menu] the game is closed from the menu\n");
            ((void (*)(void))through_host(nx2_menu_quit))();
            nx2_exit();
        }
        draw(&m);
        swap(d, s);
    }
    end();
}

// eglSwapBuffers, as the game calls it: Plus and Minus held five seconds open the menu
static EGLBoolean (*host_swap)(EGLDisplay, EGLSurface);
static EGLBoolean g_swap(EGLDisplay d, EGLSurface s) {
    static u64 since;
    static int opened;
    const u64 seen = pad_seen, now = armGetSystemTick();
    pad_seen = 0;
    if ((seen & (B_PLUS | B_MINUS)) == (B_PLUS | B_MINUS)) {
        if (!since) since = now;
        else if (!opened && armTicksToNs(now - since) >= 5000000000ull) opened = 1, menu(d, s);
    } else {
        since = 0, opened = 0;
    }
    return host_swap(d, s);
}

// The screen's refresh, as an event a game may wait on (nn::vi::GetDisplayVsyncEvent): the SDK's own would ask the display service
// about a display that is nothing of its making, and a game was ended there (a Switch 2, 2026-11-23). The game is
// given an event the SDK makes for it, of the kind that stays within the program, and it is signalled when a picture has been
// shown (the host's swap returns at a refresh): once at the start too, so that a game which waits before its first picture goes on.
// (Not an event of the kernel's, signalled by a thread of the port's: a homebrew program isn't let make one on a Switch 2. The
// four games built with that ended before their first line of log was on the card; 2026-11-23.)
static void *vsync_event;
static u64 vsync_last;  // when it was last signalled (the system's ticks)
static void (*vsync_signal)(void *);
// A thread of the game's kind (the SDK's own: made and started by its functions) that does nothing but sleep four thousandths of
// a second at a time. The refresh event is signalled when one of the game's threads is about to sleep (nx2_vsync_tick, below), and
// a game whose threads all wait, for the refresh among other things, has none that sleeps: a game showed three
// pictures and then stood still, every thread of it waiting (a Switch 2, 2026-11-23). This one always sleeps.
static void (*ticker_sleep)(s64);
static void ticker(void *arg) {
    (void)arg;
    for (;;) ticker_sleep(4000000);
}
static void ticker_start(void) {
    static int started;
    if (__atomic_exchange_n(&started, 1, __ATOMIC_ACQ_REL)) return;
    u32 (*create)(void *, void (*)(void *), void *, void *, u64, int) =
        (u32 (*)(void *, void (*)(void *), void *, void *, u64, int))nx2_symbol("_ZN2nn2os12CreateThreadEPNS0_10ThreadTypeEPFvPvES3_S3_mi");
    void (*start)(void *) = (void (*)(void *))nx2_symbol("_ZN2nn2os11StartThreadEPNS0_10ThreadTypeE");
    void *(*aligned)(u64, u64) = (void *(*)(u64, u64))nx2_symbol("aligned_alloc");
    ticker_sleep = (void (*)(s64))nx2_symbol("_ZN2nn2os11SleepThreadENS_8TimeSpanE");
    // (the thread's record and its stack are the game's memory: the SDK maps a stack where the kernel has stacks, and that is
    // done with memory of a heap)
    u8 *room = create && start && aligned && ticker_sleep ? aligned(0x1000, 0x12000) : NULL;
    u32 rc = ~0u;
    if (room) {
        memset(room, 0, 0x12000);
        rc = create(room + 0x10000, ticker, NULL, room, 0x10000, 16);
        if (!rc) start(room + 0x10000);
    }
    nx2_log("[gl] a thread that only sleeps, for the refresh event to be signalled by: %s (%x)\n", !room ? "not to be had" : rc ? "the SDK refused it" : "started",
            (u64)rc);
}
static u32 vi_vsync(void *event, void *display) {
    (void)display;
    void (*create)(void *, int, int) = (void (*)(void *, int, int))nx2_symbol("_ZN2nn2os17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb");
    vsync_signal = (void (*)(void *))nx2_symbol("_ZN2nn2os17SignalSystemEventEPNS0_15SystemEventTypeE");
    nx2_log("[gl] the game asks for the screen's refresh event: %s\n", create && vsync_signal ? "given one of the SDK's own making" : "the SDK has no way to make one");
    if (create && vsync_signal) {
        create(event, 1, 0);  // (cleared by the wait that sees it; within this program)
        vsync_signal(event);
        vsync_event = event;
        ticker_start();
    }
    return 0;
}

// (for nvn2.c: a host function as the game may call it, and the end of a picture, the menu's check with it)
void *nx2_through_host(void *target) { return through_host(target); }
// (for the port's own drawing thread, nvn2.c: the picture handed over where the OpenGL context is, with no menu; and the refresh
// event, which a thread of the game's signals)
u32 nx2_host_waits(void) { return host_waited; }
u32 nx2_present_direct(void *d, void *s) { return h_swap((EGLDisplay)d, (EGLSurface)s); }
void nx2_vsync_now(void) {
    if (!vsync_event || !vsync_signal) return;
    __atomic_store_n(&vsync_last, armGetSystemTick(), __ATOMIC_RELAXED);
    vsync_signal(vsync_event);
}
u32 nx2_present(void *d, void *s) {
    if (!host_swap) host_swap = (EGLBoolean (*)(EGLDisplay, EGLSurface))through_host(h_swap);
    const u32 ok = g_swap((EGLDisplay)d, (EGLSurface)s);
    if (vsync_event) {
        __atomic_store_n(&vsync_last, armGetSystemTick(), __ATOMIC_RELAXED);
        vsync_signal(vsync_event);
    }
    return ok;
}
// The refresh event again, when a sixtieth of a second has gone by with none: a game that waits for a refresh before it shows its
// first picture would wait for ever on one signalled only by pictures shown. A game did: every thread of it idle, and
// no picture asked for (a Switch 2, 2026-11-23). Called by svc.c when a thread of the game's is about to sleep: the signal has to
// be made by one of the game's threads (the SDK's event is not the kernel's), and one that sleeps holds nothing of the event's.
void nx2_vsync_tick(void) {
    static int busy;
    if (!vsync_event) return;
    const u64 now = armGetSystemTick(), last = __atomic_load_n(&vsync_last, __ATOMIC_RELAXED);
    if (now - last < armGetSystemTickFreq() / 60 || __atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&vsync_last, now, __ATOMIC_RELAXED);
    vsync_signal(vsync_event);
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

// The system's font, which a game asks the SDK for (nn::pl) to draw its text with. On a Switch 2 the service behind it answers a
// homebrew program with an error, and the SDK ends the game (A game, result 3e80aa; 2026-11-23). So the game is
// given a font of the port's: a TrueType file at <folder>/font.ttf, which tools/install.py puts there (a free one that comes with
// devkitPro's examples). It isn't the console's, so the letters look different, and it has no Japanese: enough for a game to run.
// Without the file the SDK's own functions are left in place.
static void *font_data;
static u64 font_size;
static void *font_buttons;
static void font_load(void) {  // (as the host)
    {
        extern const u8 nx2_extfont[], nx2_extfont_end[];
        const size_t size = (size_t)(nx2_extfont_end - nx2_extfont);
        font_buttons = malloc(size);
        if (font_buttons) memcpy(font_buttons, nx2_extfont, size);
    }
    FILE *f = fopen(nx2_at("font.ttf"), "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        font_data = n > 0 ? malloc((size_t)n) : NULL;
        if (font_data && fread(font_data, 1, (size_t)n, f) == (size_t)n) font_size = (u64)n;
        fclose(f);
    }
    nx2_log("[gl] the font games are given in place of the system's (<folder>/font.ttf): %s, %u bytes\n", font_size ? "there" : "not there", font_size);
}
static u32 font_state(u32 type) {
    static u32 said;
    if (said++ < 8) nx2_log("[font] the game asks whether the system's font %u is loaded: told it is\n", (u64)type);
    return 1;  // loaded
}
// (Number 5 is the one of controller buttons, which a game's own fonts haven't: given the letters' font, each was a "?" in Super Mario
// Bros. Wonder's prompts; tools/extfont.py draws one. 2026-11-30.)
extern const u8 nx2_extfont[], nx2_extfont_end[];
enum { FONT_BUTTONS = 5 };
static u64 font_bytes(u32 type) {
    static u32 said;
    if (type == FONT_BUTTONS && font_buttons) return (u64)(nx2_extfont_end - nx2_extfont);
    if (said++ < 8) nx2_log("[font] the game asks how long the system's font %u is: told %u bytes\n", (u64)type, font_size);
    return font_size;
}
static void *font_address(u32 type) {
    static u32 said;
    if (type == FONT_BUTTONS) {
        // (in memory the game may read: the loader's own is, but a font engine may want it where the other is)
        static void *copy;
        const u64 size = (u64)(nx2_extfont_end - nx2_extfont);
        if (!copy && font_buttons) copy = font_buttons, nx2_log("[font] the game is given a font of controller buttons (%u bytes)\n", size);
        return copy ? copy : font_data;
    }
    if (said++ < 8) nx2_log("[font] the game asks where the system's font %u is: told %p\n", (u64)type, (u64)font_data);
    return font_data;
}
static volatile int in_check;  // the game is checking a text the keyboard handed it
static void (*real_load_font)(void *, char *, const u8 *, u32, u32);
static void (*real_set_font)(void *, char *);
static int (*real_glyph_exist)(void *, u32);
static int (*real_font_error)(void *);
static void watch_load_font(void *engine, char *name, const u8 *data, u32 index, u32 room) {
    static u32 said;
    const u32 n = said++;
    if (n < 24)
        nx2_log("[font] a font is loaded into the SDK's engine %p: data at %p (%x %x %x %x %x %x %x %x), index %u%s\n", (u64)engine, (u64)data, (u64)data[0], (u64)data[1], (u64)data[2],
                (u64)data[3], (u64)data[4], (u64)data[5], (u64)data[6], (u64)data[7], (u64)index, data == font_data ? ": the port's font" : "");
    real_load_font(engine, name, data, index, room);
    if (n < 24) nx2_log("[font]   the engine names it \"%s\"; its error: %d\n", name ? name : "", (s64)(real_font_error ? real_font_error(engine) : -1));
}
static void watch_set_font(void *engine, char *name) {
    static u32 said, said_in;
    real_set_font(engine, name);
    if (in_check ? said_in++ < 60 : said++ < 24) nx2_log("[font] the engine %p is set to the font \"%s\"; its error: %d\n", (u64)engine, name ? name : "", (s64)(real_font_error ? real_font_error(engine) : -1));
}
// The game's own check of a text typed on the system's keyboard (nn::swkbd::SetTextCheckCallback), watched: what it is handed,
// what it answers and what it says to the player.
static int (*game_check)(void *, u64 *, u64 *);
static void (*real_set_check)(void *, int (*)(void *, u64 *, u64 *));
static void hex_said(const char *what, const u8 *p, u32 n) {
    static const char digit[] = "0123456789abcdef";
    char line[3 * 48 + 1];
    u32 at = 0;
    for (u32 k = 0; p && k < n && k < 48; k++) line[at++] = digit[p[k] >> 4], line[at++] = digit[p[k] & 15], line[at++] = ' ';
    line[at] = 0;
    nx2_log("[kbd]   %s: %s\n", what, line);
}
static int watch_check(void *out, u64 *out_size, u64 *text) {
    static u32 said;
    const int say = said++ < 12;
    if (say) {
        nx2_log("[kbd] the game is handed a text to check: at %p, %u bytes of room\n", text ? text[0] : 0, text ? text[1] : 0);
        if (text && text[0]) hex_said("the text", (const u8 *)text[0], 48);
    }
    in_check = 1;
    const int result = game_check(out, out_size, text);
    in_check = 0;
    if (say) {
        nx2_log("[kbd] the game's answer: %d (0: it will do); what it says to the player is %u bytes long\n", (s64)result, out_size ? *out_size : 0);
        if (out && result) hex_said("its words", (const u8 *)out, 48);
    }
    return result;
}
static void watch_set_check(void *arg, int (*check)(void *, u64 *, u64 *)) {
    nx2_log("[kbd] the game gives the keyboard its check of a text: %p\n", (u64)check);
    game_check = check;
    real_set_check(arg, check ? watch_check : NULL);
}
static int watch_glyph_exist(void *engine, u32 code) {
    static u32 said, said_in;
    const int there = real_glyph_exist(engine, code);
    if (in_check ? said_in++ < 120 : said++ < 60) nx2_log("[font] is letter %x in the engine %p's font: %d (its error: %d)\n", (u64)code, (u64)engine, (s64)there, (s64)(real_font_error ? real_font_error(engine) : -1));
    return there;
}
// nn::pl::GetSharedFont: the fonts a language is to be drawn with, in order. One is given, the port's. (Each entry is 24 bytes:
// which font, where it is and how long; a game reads the last two, main+41e67c. The call behind it is refused as the
// others are, result 3e80aa; log, 2026-11-23.)
static void font_list(int *count, u64 *fonts, int room, u64 language) {
    (void)language;
    if (room > 0 && fonts) fonts[0] = 0, fonts[1] = (u64)font_data, fonts[2] = font_size;
    if (room > 1 && fonts && font_buttons) fonts[3] = FONT_BUTTONS, fonts[4] = (u64)font_buttons, fonts[5] = (u64)(nx2_extfont_end - nx2_extfont);
    if (count) *count = room > 1 && font_buttons ? 2 : room > 0 ? 1 : 0;
}

static void nothing(void) {}
static u32 nothing_ok(void) { return 0; }

static void initialize_compat_graphics(void *memory, u64 size) {
    (void)memory;
    (void)size;
    nx2_log("[graphics] using the host compatibility layer for Switch 1 graphics\n");
}
static u32 hdr_none(u8 *on, u32 *format, u16 *nits, const void *display) {
    (void)display;
    *on = 0, *format = 0, *nits = 0;
    return 0;
}
// (A try: the header of a file of the game's, asked for its first block. A game has ended many times right after its
// first such call from main+898040: said here before it can, if the header or the block isn't memory that can be read.)
static const u8 *(*real_first_block)(const u8 *);
static int can_read(u64 at, u64 size) {
    MemoryInfo mi;
    u32 pi;
    if (at < 0x10000 || R_FAILED(svcQueryMemory(&mi, &pi, at)) || !(mi.perm & Perm_R)) return 0;
    return at + size <= mi.addr + mi.size || can_read(mi.addr + mi.size, 1);
}
static const u8 *first_block_watched(const u8 *header) {
    static u32 calls, said;
    const u32 k = __atomic_add_fetch(&calls, 1, __ATOMIC_RELAXED);
    const u64 *frame = __builtin_frame_address(0);
    const char *m = "?";
    u64 o = frame[1];
    nx2_where(frame[1], &m, &o);
    const int ok = can_read((u64)header, 0x20);
    if (!ok || (o - 4 == 0x898040 && said < 4)) {
        if (o - 4 == 0x898040) said++;
        nx2_log("[file] GetFirstBlock, call %u, from %s+%x: the header at %p %s\n", (u64)k, m, o - 4, (u64)header, ok ? "can be read" : "CAN'T BE READ");
        if (ok)
            nx2_log("[file]   it begins %x %x %x %x\n", *(const u64 *)header, *(const u64 *)(header + 8), *(const u64 *)(header + 16), *(const u64 *)(header + 24));
    }
    const u8 *block = ok ? real_first_block(header) : NULL;
    if (ok && !can_read((u64)block, 0x20))
        nx2_log("[file] GetFirstBlock, call %u, from %s+%x: the block it gives, %p, CAN'T BE READ (header at %p: %x %x %x)\n", (u64)k, m, o - 4, (u64)block,
                (u64)header, *(const u64 *)header, *(const u64 *)(header + 8), *(const u64 *)(header + 16));
    return ok ? block : real_first_block(header);
}
static void asleep_for_good(void) {
    nx2_log("[os] the thread that starts the amiibo library is put to sleep for good\n");
    for (;;) svcSleepThread(1000000000ull);
}
static void process_name(const char **name, u64 *length) {
    static const char mine[] = NX2_NAME;
    *name = mine, *length = sizeof mine - 1;
}
static u64 dummy[8];
static u32 vi_out(void **out) {  // nn::vi::OpenDefaultDisplay, CreateLayer: an object the game only hands back
    *out = dummy;
    return 0;
}
static u32 vi_window(void **out, void *layer) {  // nn::vi::GetNativeWindow
    (void)layer;
    *out = dummy;  // (eglCreateWindowSurface, above, uses the host's window whatever it is handed)
    return 0;
}
static void nv_memory_info(u64 *info) {  // nv::GetGraphicsMemoryInfo
    for (u32 k = 0; k < 4; k++) info[k] = 0;
}

// nn::os::CreateThread, watched: what it is given and whether it comes back (A game ends inside one, on a Switch 2,
// before the kernel is asked for the thread; 2026-11-23)
static u32 (*real_create_thread)(void *, void *, void *, void *, u64, int);
static u32 create_thread_watched(void *thread, void *entry, void *arg, void *stack, u64 size, int priority) {
    static u32 n;
    const u32 k = ++n;
    if (nx2_debug) nx2_log("[os] CreateThread %u: record %p, stack %p, %x bytes, priority %d\n", (u64)k, (u64)thread, (u64)stack, size, (s64)priority);
    if (nx2_debug) {
        // (who asked, as far up as the frames go; and, when it is a game's own thread class asking (main+6184dc), the
        // thread's name and the heap its stack was asked of: its 30th thread arrives with no record and no stack. Diagnosis, to go.)
        const u64 *frame = __builtin_frame_address(0);
        const char *m = "?";
        u64 o = 0, first = 0;
        for (int i = 0; i < 10 && frame && !((u64)frame & 7); i++) {
            m = "?", o = frame[1];
            nx2_where(frame[1], &m, &o);
            if (!i) first = o;
            nx2_log("[os]   called from %s+%x\n", m, o - 4);
            const u64 *up = (const u64 *)frame[0];
            if (up <= frame || (u64)up - (u64)frame > 0x10000) break;
            frame = up;
        }
        const Nx2Module *game = NULL;
        for (unsigned i = 0; i < nx2_module_count; i++)
            if (!strcmp(nx2_modules[i].name, "main")) game = &nx2_modules[i];
        if (first - 4 == 0x6184dc && arg && game) {
            const char *name = *(const char **)((u8 *)arg + 40);
            nx2_log("[os]   thread named %s\n", name ? name : "(none)");
            {  // (<folder>/trace may name a thread instead of a function: every call is logged from that thread's making)
                extern char nx2_trace[96];
                extern int nx2_trace_on;
                if (nx2_trace_on == 1 && name && nx2_trace[0] && strstr(name, nx2_trace)) nx2_trace_on = 2;
            }
            u64 **at = *(u64 ***)nx2_host(game, 0x12f9000 + 3656);
            u64 *manager = at ? *at : NULL;
            u64 *heap = manager ? ((u64 * (*)(u64 *)) nx2_host(game, 0x609f64))(manager) : NULL;
            nx2_log("[os]   heap manager %p, the current heap %p\n", (u64)manager, (u64)heap);
            if (heap) {
                for (int i = 0; i < 40; i += 4) nx2_log("[os]   heap +%x: %x %x %x %x\n", (u64)(i * 8), heap[i], heap[i + 1], heap[i + 2], heap[i + 3]);
                m = "?", o = heap[0];
                nx2_where(heap[0], &m, &o);
                nx2_log("[os]   the heap's table at %s+%x\n", m, o);
                // (the heap's blocks in use, when it gave nothing: where each is, its header, and how it begins)
                const u64 lo = heap[6], hi = heap[6] + heap[7];
                const u64 *p = (const u64 *)heap[31];
                for (int i = 0; !thread && i < 260 && (u64)p >= lo && (u64)p < hi && !((u64)p & 7); i++) {
                    m = "", o = p[4];
                    nx2_where(p[4], &m, &o);
                    nx2_log("[os]   block %p: %x %x | %x %x %x %x %s\n", (u64)p, p[2], p[3], p[4], p[5], p[6], p[7], m);
                    p = (const u64 *)p[1];
                }
            }
        }
    }
    const u32 rc = real_create_thread(thread, entry, arg, stack, size, priority);
    if (nx2_debug) nx2_log("[os] CreateThread %u: back, %x\n", (u64)k, (u64)rc);
    return rc;
}

// nn::os::InitializeMutex, watched where it is a game's heap class making its own (main+6089d4): which heap, of what
// size, in which, and who asked. The game ends on a Switch 2 right after one is made (log, 2026-11-23). Diagnosis, to go.
static void (*real_initialize_mutex)(void *, int, int);
static void initialize_mutex_watched(void *mutex, int recursive, int level) {
    real_initialize_mutex(mutex, recursive, level);
    if (!nx2_debug) return;
    const u64 *frame = __builtin_frame_address(0);
    const char *m = "?";
    u64 o = frame[1];
    nx2_where(frame[1], &m, &o);
    if (strcmp(m, "main") || o - 4 != 0x6089d4) return;
    static u32 said;  // (the first few hundred: the game makes one for each picture later on, and the log held it back)
    if (__atomic_add_fetch(&said, 1, __ATOMIC_RELAXED) > 300) return;
    const u64 *heap = (const u64 *)((u8 *)mutex - 0xb0);
    const char *name = (const char *)heap[5];
    nx2_log("[os] a heap named %s: at %p, %x bytes from %p, in the heap at %p\n", name ? name : "(none)", (u64)heap, heap[7], heap[6], heap[8]);
    for (int i = 0; i < 10 && frame && !((u64)frame & 7); i++) {
        m = "?", o = frame[1];
        nx2_where(frame[1], &m, &o);
        nx2_log("[os]   called from %s+%x\n", m, o - 4);
        const u64 *up = (const u64 *)frame[0];
        if (up <= frame || (u64)up - (u64)frame > 0x10000) break;
        frame = up;
    }
}

// A game's video, decoded by a thread of the port's own (build/add_movie.py has the story). The game's threads only copy: the
// data in, a picture out. The thread is started with the port, and sleeps until there is data.
#if __has_include(<libavcodec/avcodec.h>)
#include <libavcodec/avcodec.h>
#define MOVIE_REAL 1
#define MD_PACKETS 16
#define MD_PICTURES 24  // (a game may hold sixteen at once: mvqueue.h)
static struct {
    u32 size;
    s64 time;
} md_packet[MD_PACKETS];
static u8 md_data[MD_PACKETS][2u << 20];
static u32 md_put, md_got;  // (packets put by the game, taken by the thread)
static u32 md_generation;   // (a new video, or a flush: the decoder begins again)
static struct {
    s64 time;
    u32 ready;
} md_picture[MD_PICTURES];
static u8 md_pixels[MD_PICTURES][3u << 20];
static u32 md_made;
static Thread md_thread;
static u32 md_late;  // pictures the game asked for that weren't decoded yet (the one before was given)
extern const AVCodec ff_h264_decoder, ff_hevc_decoder, ff_vp9_decoder;  // (named, so only these three are linked in)

static void md_keep(const AVFrame *f, int w, int h) {
    if (f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P) {
        static int said;
        if (!said++) nx2_log("[movie] the decoder's pictures are of format %d, which isn't copied yet: dark ones are given\n", (s64)f->format);
        return;
    }
    if (f->width < w) w = f->width;
    if (f->height < h) h = f->height;
    const u32 slot = md_made % MD_PICTURES;
    __atomic_store_n(&md_picture[slot].ready, 0, __ATOMIC_RELEASE);
    u8 *to = md_pixels[slot];
    for (int y = 0; y < h; y++) memcpy(to + (size_t)y * (size_t)w, f->data[0] + (size_t)y * (size_t)f->linesize[0], (size_t)w);
    to += (size_t)w * (size_t)h;
    for (int y = 0; y < h / 2; y++) {  // (the two colors, side by side: NV12, as the game was told)
        const u8 *u = f->data[1] + (size_t)y * (size_t)f->linesize[1], *v = f->data[2] + (size_t)y * (size_t)f->linesize[2];
        for (int x = 0; x < w / 2; x++) to[2 * x] = u[x], to[2 * x + 1] = v[x];
        to += w;
    }
    md_picture[slot].time = f->best_effort_timestamp;
    __atomic_store_n(&md_picture[slot].ready, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&md_made, md_made + 1, __ATOMIC_RELEASE);
}
static void md_run(void *arg) {
    (void)arg;
    AVCodecContext *c = NULL;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    u32 generation = 0, said = 0;
    for (;;) {
        const u32 now = __atomic_load_n(&md_generation, __ATOMIC_ACQUIRE);
        if (now != generation) {
            generation = now;
            if (c) avcodec_free_context(&c);
            for (u32 k = 0; k < MD_PICTURES; k++) __atomic_store_n(&md_picture[k].ready, 0, __ATOMIC_RELEASE);
            said = 0;
        }
        if (md_got == __atomic_load_n(&md_put, __ATOMIC_ACQUIRE) || !packet || !frame) {
            svcSleepThread(2000000);
            continue;
        }
        const u32 k = md_got % MD_PACKETS;
        const u8 *data = md_data[k];
        const u32 size = md_packet[k].size;
        if (!c && size >= 5) {
            const u32 nal = !data[0] && !data[1] && data[2] == 1 ? data[3] : !data[0] && !data[1] && !data[2] && data[3] == 1 ? data[4] : 0x100;
            const AVCodec *codec = nal == 0x100 ? &ff_vp9_decoder : nal == 0x40 || nal == 0x42 || nal == 0x44 || nal == 0x26 ? &ff_hevc_decoder : &ff_h264_decoder;
            c = avcodec_alloc_context3(codec);
            // (A 1080p video took 17 to 28 ms a picture on one thread, where 33 is all there is: most were asked for before they
            // were there; Animal Crossing, 2026-11-29. The tiles of a picture are decoded side by side, which delays nothing.)
            extern volatile int nx2_host_thread_core;
            if (c) c->thread_count = 3, c->thread_type = FF_THREAD_SLICE;
            __atomic_store_n(&nx2_host_thread_core, 3, __ATOMIC_RELEASE);
            const int rc = c ? avcodec_open2(c, codec, NULL) : -1;
            __atomic_store_n(&nx2_host_thread_core, -1, __ATOMIC_RELEASE);
            if (c) nx2_log("[movie] the decoder has %d threads, of kind %d\n", (s64)c->thread_count, (s64)c->active_thread_type);
            nx2_log("[movie] the video's data begins %x %x %x %x %x: taken for %s; the decoder is opened: %d\n", (u64)data[0], (u64)data[1], (u64)data[2], (u64)data[3],
                    (u64)data[4], codec->name, (s64)rc);
            if (rc < 0 && c) avcodec_free_context(&c);
        }
        if (c) {
            packet->data = (u8 *)data, packet->size = (int)size, packet->pts = md_packet[k].time;
            const u64 began = armGetSystemTick();
            const int sent = avcodec_send_packet(c, packet);
            int pictures = 0;
            while (!avcodec_receive_frame(c, frame)) md_keep(frame, c->width, c->height), pictures++;
            {  // (how long a picture takes to decode, and how far behind the game's asking the decoder is: said every 120)
                static u64 all, worst;
                static u32 count;
                const u64 took = armGetSystemTick() - began;
                all += took, count++;
                if (took > worst) worst = took;
                if (count == 120) {
                    nx2_log("[movie] 120 pieces decoded: %u us each on average, the longest %u; %u wait to be decoded; %u pictures were asked for before they were there\n",
                            armTicksToNs(all / count) / 1000, armTicksToNs(worst) / 1000, (u64)(__atomic_load_n(&md_put, __ATOMIC_ACQUIRE) - md_got), (u64)__atomic_exchange_n(&md_late, 0, __ATOMIC_RELAXED));
                    {
                        extern u32 nx2_movie_stat(int which);
                        nx2_log("[movie]   the game's side meanwhile: %u waits of 5 ms in sending data, %u asks for a picture answered none ready, %u all held\n", (u64)nx2_movie_stat(0), (u64)nx2_movie_stat(1), (u64)nx2_movie_stat(2));
                    }
                    all = worst = 0, count = 0;
                }
            }
            if (said < 12) said++, nx2_log("[movie] data of %u bytes for time %d decoded: answer %d, %d pictures (%d x %d)\n", (u64)size, md_packet[k].time, (s64)sent, (s64)pictures, (s64)c->width, (s64)c->height);
        }
        __atomic_store_n(&md_got, md_got + 1, __ATOMIC_RELEASE);
    }
}
static Thread sa_thread;
static void sa_run(void *arg);
void nx2_movie_boot(void) {
    // (a core no thread of a game's is given, where the console has one: the games' are on cores 0 to 2 (svc.c) and the log's writer on 4.
    // Sharing theirs, a 1080p video was decoded slower than it plays: Animal Crossing's, 2026-11-29.)
#ifdef __SWITCH2__
    if (R_SUCCEEDED(threadCreate(&sa_thread, sa_run, NULL, NULL, 1u << 20, 0x2C, 3)) || R_SUCCEEDED(threadCreate(&sa_thread, sa_run, NULL, NULL, 1u << 20, 0x2C, -2))) threadStart(&sa_thread);
    if (R_SUCCEEDED(threadCreate(&md_thread, md_run, NULL, NULL, 4u << 20, 0x2C, 3)) && R_SUCCEEDED(threadStart(&md_thread))) {
        nx2_log("[movie] the video decoder's thread has core 3\n");
        return;
    }
#endif
    if (R_SUCCEEDED(threadCreate(&md_thread, md_run, NULL, NULL, 4u << 20, 0x2C, -2))) threadStart(&md_thread);
}
// (the game's side: copies only)
static void md_send(const u8 *data, u32 size, s64 time) {
    if (!data || !size || size > sizeof md_data[0]) return;
    for (int tries = 0; tries < 100 && md_put - __atomic_load_n(&md_got, __ATOMIC_ACQUIRE) >= MD_PACKETS; tries++) svcSleepThread(1000000);
    if (md_put - __atomic_load_n(&md_got, __ATOMIC_ACQUIRE) >= MD_PACKETS) return;
    const u32 k = md_put % MD_PACKETS;
    memcpy(md_data[k], data, size + 0 < sizeof md_data[0] - 64 ? size : sizeof md_data[0] - 64);
    memset(md_data[k] + (size < sizeof md_data[0] - 64 ? size : sizeof md_data[0] - 64), 0, 64);  // (the decoder reads a little past the end)
    md_packet[k].size = size < sizeof md_data[0] - 64 ? size : sizeof md_data[0] - 64, md_packet[k].time = time;
    __atomic_store_n(&md_put, md_put + 1, __ATOMIC_RELEASE);
}
static const u8 *md_take(s64 time) {
    // (the picture of that time; it may be a moment in coming, so it is waited for a little. Then the nearest before it.)
    for (int tries = 0; tries < 20; tries++) {
        for (u32 k = 0; k < MD_PICTURES; k++)
            if (__atomic_load_n(&md_picture[k].ready, __ATOMIC_ACQUIRE) && md_picture[k].time == time) return md_pixels[k];
        if (md_got == __atomic_load_n(&md_put, __ATOMIC_ACQUIRE) && tries) break;  // (nothing left to decode: it won't come)
        svcSleepThread(2000000);
    }
    __atomic_fetch_add(&md_late, 1, __ATOMIC_RELAXED);
    int best = -1;
    for (u32 k = 0; k < MD_PICTURES; k++)
        if (__atomic_load_n(&md_picture[k].ready, __ATOMIC_ACQUIRE) && md_picture[k].time <= time && (best < 0 || md_picture[k].time > md_picture[best].time)) best = (int)k;
    return best < 0 ? NULL : md_pixels[best];
}

// ---- a video's sound, decoded (Vorbis). The game's threads only copy, as for the pictures: a piece of data is handed to a thread of
// the port's and waited for, a millisecond or so, and what came of it is kept by its time until the game asks for it.
extern const AVCodec ff_vorbis_decoder;
#define SA_RING 64
#define SA_MOST 16384  // samples of all channels in one piece
static struct {
    s64 time;
    u32 bytes, ready;
    s16 pcm[SA_MOST];
} sa_piece[SA_RING];
static u8 sa_extra[32768], sa_data[65536];
static u32 sa_extra_size, sa_size, sa_made, sa_generation;
static s64 sa_time;
static volatile int sa_asked, sa_on;
static Thread sa_thread;
// (the two headers a decoder is set up from, as the game's file has them, made into the one block the decoder takes: a count,
// the first two's lengths, the three one after the other; the second of the three, the comments, is an empty one made here)
static void sa_headers(const u8 *ident, u32 n0, const u8 *setup, u32 n1) {
    static const u8 comment[16] = {3, 'v', 'o', 'r', 'b', 'i', 's', 0, 0, 0, 0, 0, 0, 0, 0, 1};
    u32 at = 0;
    sa_extra_size = 0, sa_on = 0;
    if (!ident || !setup || n0 < 30 || !n1 || n0 + n1 + sizeof comment + 300 > sizeof sa_extra - 64) return;
    sa_extra[at++] = 2;
    for (u32 n = n0; ; n -= 255) {
        sa_extra[at++] = n >= 255 ? 255 : (u8)n;
        if (n < 255) break;
    }
    sa_extra[at++] = sizeof comment;
    memcpy(sa_extra + at, ident, n0), at += n0;
    memcpy(sa_extra + at, comment, sizeof comment), at += sizeof comment;
    memcpy(sa_extra + at, setup, n1), at += n1;
    memset(sa_extra + at, 0, 64);
    sa_extra_size = at;
    __atomic_store_n(&sa_generation, sa_generation + 1, __ATOMIC_RELEASE);
    sa_on = 1;
}
static void sa_run(void *arg) {
    (void)arg;
    AVCodecContext *c = NULL;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    u32 generation = 0, said = 0;
    for (;;) {
        if (!__atomic_load_n(&sa_asked, __ATOMIC_ACQUIRE) || !packet || !frame) {
            svcSleepThread(300000);
            continue;
        }
        const u32 now = __atomic_load_n(&sa_generation, __ATOMIC_ACQUIRE);
        if (now != generation) {
            generation = now, said = 0;
            if (c) avcodec_free_context(&c);
        }
        if (!c && sa_extra_size) {
            c = avcodec_alloc_context3(&ff_vorbis_decoder);
            if (c) {
                c->extradata = av_mallocz(sa_extra_size + 64);
                if (c->extradata) memcpy(c->extradata, sa_extra, sa_extra_size), c->extradata_size = (int)sa_extra_size;
            }
            const int rc = c && c->extradata ? avcodec_open2(c, &ff_vorbis_decoder, NULL) : -1;
            nx2_log("[movie] the sound's decoder (Vorbis, %u bytes of setup) is opened: %d\n", (u64)sa_extra_size, (s64)rc);
            if (rc < 0 && c) avcodec_free_context(&c);
        }
        const u32 slot = sa_made % SA_RING;
        __atomic_store_n(&sa_piece[slot].ready, 0, __ATOMIC_RELEASE);
        u32 samples = 0;
        int sent = -1;
        if (c) {
            packet->data = sa_data, packet->size = (int)sa_size, packet->pts = sa_time;
            sent = avcodec_send_packet(c, packet);
            while (!avcodec_receive_frame(c, frame)) {
#if LIBAVCODEC_VERSION_MAJOR >= 60
                const int channels = frame->ch_layout.nb_channels;
#else
                const int channels = frame->channels;
#endif
                for (int n = 0; n < frame->nb_samples && samples + (u32)channels <= SA_MOST; n++)
                    for (int ch = 0; ch < channels; ch++) {
                        float v = 0;
                        if (frame->format == AV_SAMPLE_FMT_FLTP) v = ((const float *)frame->extended_data[ch])[n];
                        else if (frame->format == AV_SAMPLE_FMT_FLT) v = ((const float *)frame->extended_data[0])[n * channels + ch];
                        else if (frame->format == AV_SAMPLE_FMT_S16) v = ((const s16 *)frame->extended_data[0])[n * channels + ch] / 32768.0f;
                        else if (frame->format == AV_SAMPLE_FMT_S16P) v = ((const s16 *)frame->extended_data[ch])[n] / 32768.0f;
                        v *= 32767.0f;
                        sa_piece[slot].pcm[samples++] = (s16)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int)v);
                    }
            }
        }
        if (said < 8) said++, nx2_log("[movie] sound of %u bytes for time %d decoded: answer %d, %u samples\n", (u64)sa_size, sa_time, (s64)sent, (u64)samples);
        sa_piece[slot].time = sa_time, sa_piece[slot].bytes = samples * 2;
        __atomic_store_n(&sa_piece[slot].ready, 1, __ATOMIC_RELEASE);
        sa_made++;
        __atomic_store_n(&sa_asked, 0, __ATOMIC_RELEASE);
    }
}
// (the game's side)
static void sa_decode(const u8 *data, u32 size, s64 time) {
    if (!sa_on || !data || !size || size > sizeof sa_data - 64) return;
    for (int tries = 0; tries < 200 && __atomic_load_n(&sa_asked, __ATOMIC_ACQUIRE); tries++) svcSleepThread(250000);
    if (__atomic_load_n(&sa_asked, __ATOMIC_ACQUIRE)) return;
    memcpy(sa_data, data, size), memset(sa_data + size, 0, 64);
    sa_size = size, sa_time = time;
    __atomic_store_n(&sa_asked, 1, __ATOMIC_RELEASE);
    for (int tries = 0; tries < 200 && __atomic_load_n(&sa_asked, __ATOMIC_ACQUIRE); tries++) svcSleepThread(250000);
}
static const s16 *sa_pcm(s64 time, u32 *bytes) {
    for (u32 k = 0; sa_on && k < SA_RING; k++)
        if (__atomic_load_n(&sa_piece[k].ready, __ATOMIC_ACQUIRE) && sa_piece[k].time == time) return *bytes = sa_piece[k].bytes, sa_piece[k].pcm;
    return NULL;
}
static void md_again(void) { __atomic_store_n(&md_generation, md_generation + 1, __ATOMIC_RELEASE); }
#else
void nx2_movie_boot(void) {}
#endif

#include "mvqueue.h"
// android::MediaCodec::CreateByType, with no codec to give: a strong pointer to none (where x8 says), and the word of an error
// where one is asked for (x3).
void mv_no_codec(void);
__asm__(".section .text.mv_no_codec,\"ax\",%progbits\n.balign 4\n.global mv_no_codec\n.type mv_no_codec,%function\nmv_no_codec:\n"
        "str xzr, [x8]\ncbz x3, 1f\nmov w9, #-19\nstr w9, [x3]\n1: mov x0, xzr\nret\n.previous\n");
static void mv_no_callback(void) {
    static int said;
    if (!said++) nx2_log("[movie] a decoder is made without the SDK's own codec behind it\n");
}
// A video decoder that decodes nothing. The SDK's player decodes with the console's own video decoder, through a driver a homebrew
// program on a Switch 2 isn't given; told that the start had failed, a game went on asking for room to put the video's
// data in, and the menu that shows the video ("one player") waited on its first picture for ever (2026-11-24). So the decoder's
// part is played here: the game is given room for its data, which is dropped, and for each piece it sends it is given a dark
// picture with that piece's time, by the same events the real one would tell it with. The game's own decoder object is left
// as its constructor made it; none of its other functions run.
static struct {
    void **events;  // (the game's: room for input, output ready, a change of format, an error; the order found by trying)
    int w, h, said;
    MvQueue q;  // the pictures that wait, and those the game holds: four at most, as a real decoder has only so many buffers
} mv;
static u8 mv_in[2u << 20], mv_out[3u << 20];
static void mv_signal(int which) {
    static void (*signal)(void *);
    if (!signal) signal = (void (*)(void *))nx2_symbol("_ZN2nn2os11SignalEventEPNS0_9EventTypeE");
    if (signal && mv.events && mv.events[which]) signal(mv.events[which]);
}
// The movie library's decoder is for sound as well as pictures (movie::DecoderImpl, made with its type): a game whose video has
// sound makes two, and the stand-in, which has one state, was given both. Silksong's opening cutscene set up two "video
// decoders" of 1280 x 720 (the sound's had no size, so the video's own was taken), one was stopped at once, and no data came
// for either: the screen stayed black (log, 2026-11-28). A decoder whose format is sound is the SDK's own: every call on it
// goes to the game's function of that name. Only a video's is the stand-in's.
static void *mv_sound[8];
static int mv_is_sound(const void *decoder) {
    for (int k = 0; k < 8; k++)
        if (decoder && mv_sound[k] == decoder) return 1;
    return 0;
}
static void mv_sound_mark(void *decoder, int sound) {
    for (int k = 0; k < 8; k++)
        if (mv_sound[k] == decoder) mv_sound[k] = NULL;
    if (sound)
        for (int k = 0; k < 8; k++)
            if (!mv_sound[k]) {
                mv_sound[k] = decoder;
                break;
            }
}
static void *mv_sdk(const char *name) {
    char full[128];
    // (no snprintf: this runs on the game's threads, which have none of the C library's per-thread data; it ended the game in
    // __syscall_getreent's abort, Silksong's cutscene, 2026-11-28)
    static const char head[] = "_ZN5movie11DecoderImpl";
    const size_t n = strlen(name);
    if (sizeof head - 1 + n >= sizeof full) return NULL;
    memcpy(full, head, sizeof head - 1), memcpy(full + sizeof head - 1, name, n + 1);
    return nx2_symbol(full);
}
// (each call on a sound decoder is said, its start and its answer, the first 60: a call that doesn't come back shows as a start
// with no answer. Silksong's cutscene stayed black after the sound decoder was set up, its video's never asked for data; 2026-11-28)
static u32 mv_sound_said;
static void mv_sound_say(const char *name, int done, u32 rc) {
    if (__atomic_load_n(&mv_sound_said, __ATOMIC_RELAXED) >= 60) return;
    __atomic_fetch_add(&mv_sound_said, 1, __ATOMIC_RELAXED);
    if (done) nx2_log("[movie] sound decoder: %s answered %x\n", name, (u64)rc);
    else nx2_log("[movie] sound decoder: %s asked of the SDK's own\n", name);
}
#define MV_SOUND(name, type, ...)                                \
    if (mv_is_sound(decoder)) {                                  \
        static __typeof__(type) sdk_fn;                          \
        if (!sdk_fn) sdk_fn = (type)mv_sdk(name);                \
        mv_sound_say(name, 0, 0);                                \
        const u32 sdk_rc = sdk_fn ? sdk_fn(__VA_ARGS__) : 1;     \
        mv_sound_say(name, 1, sdk_rc);                           \
        return sdk_rc;                                           \
    }
static u32 mv_size(void) { return (u32)(mv.w > 0 && mv.h > 0 ? mv.w * mv.h * 3 / 2 : 0); }
// (what the stand-in was asked since the last time it was told of, for a report of a game standing still: build/add_stall.py)
static u32 mv_counts[7];
static u32 mv_slept, mv_none, mv_all_held;  // (for the decoder's report: waits of 5 ms in sending, asks answered "none ready", "all held")
void nx2_movie_counts(unsigned *counts) {
    for (int k = 0; k < 7; k++) counts[k] = __atomic_exchange_n(&mv_counts[k], 0, __ATOMIC_RELAXED);
    counts[7] = (unsigned)mv.q.count;
}
u32 nx2_movie_stat(int which) { return __atomic_exchange_n(which == 0 ? &mv_slept : which == 1 ? &mv_none : &mv_all_held, 0, __ATOMIC_RELAXED); }
#define MV_COUNT(k) __atomic_add_fetch(&mv_counts[k], 1, __ATOMIC_RELAXED)
static void mv_say(const char *what, s64 a, s64 b) {
    if (mv.said < 400) mv.said++, nx2_log("[movie] %s (%d, %d)\n", what, a, b);
}
static void mv_buffer(void *buffer, void *memory, u32 room, u32 used) {
    static void (*set)(void *, void *, u64);
    static void (*range)(void *, int, int);
    if (!set) set = (void (*)(void *, void *, u64))nx2_symbol("_ZN5movie6Buffer18SetDataAndCapacityEPvm");
    if (!range) range = (void (*)(void *, int, int))nx2_symbol("_ZN5movie6Buffer8SetRangeEii");
    if (set) set(buffer, memory, room);
    if (range) range(buffer, 0, (int)used);
}
static void mv_format(void *data) {
    static void (*set)(void *, const char *, int);
    static void (*rect)(void *, const char *, int, int, int, int);
    if (!set) set = (void (*)(void *, const char *, int))nx2_symbol("_ZN5movie9MediaData8SetInt32EPKci");
    if (!rect) rect = (void (*)(void *, const char *, int, int, int, int))nx2_symbol("_ZN5movie9MediaData7SetRectEPKciiii");
    if (!data || !set) return;
    set(data, "width", mv.w), set(data, "height", mv.h), set(data, "stride", mv.w), set(data, "slice-height", mv.h), set(data, "color-format", 21);
    // (where the two planes of a picture are in what is copied out, as the SDK's own decoder says it: a game that isn't told takes
    // the colors from the picture's beginning, its brightness, and shows it in green and pink; Silksong, 2026-11-29)
    set(data, "nv12-y-offset", 0), set(data, "nv12-uv-offset", mv.w * mv.h), set(data, "nv12-y-stride", mv.w), set(data, "nv12-uv-stride", mv.w);
    if (rect) rect(data, "crop", 0, 0, mv.w - 1, mv.h - 1);
}
// The video's own setup data: the game's extractor gives it in the format at Configure ("csd-0", "csd-1": H.264's sequence and
// picture parameters, with their start codes), not in the stream, as Android's decoders take it. The port's decoder has to be
// given it before the first picture's data: without it every piece was refused as unreadable (answer -1094995529), Silksong's
// cutscene, 2026-11-29. Kept here, and put before the first piece the game sends after a Configure, a Stop or a Flush.
static u8 mv_csd[64u << 10];
static u32 mv_csd_size, mv_csd_pending;
static u8 mv_join[2u << 20];
static void mv_keep_csd(const void *format) {
    static int (*find_buffer)(const void *, const char *, void **);
    static const void *(*data_of)(const void *);
    static u64 (*size_of)(const void *);
    if (!find_buffer) find_buffer = (int (*)(const void *, const char *, void **))nx2_symbol("_ZNK5movie9MediaData10FindBufferEPKcPPNS_6BufferE");
    if (!data_of) data_of = (const void *(*)(const void *))nx2_symbol("_ZNK5movie6Buffer4DataEv");
    if (!size_of) size_of = (u64 (*)(const void *))nx2_symbol("_ZNK5movie6Buffer4SizeEv");
    mv_csd_size = 0;
    static const char *const names[3] = {"csd-0", "csd-1", "csd-2"};
    for (int k = 0; k < 3 && find_buffer && data_of && size_of && format; k++) {
        void *buffer = NULL;
        if (!find_buffer(format, names[k], &buffer) || !buffer) continue;
        const u8 *d = data_of(buffer);
        const u64 n = size_of(buffer);
        if (!d || !n || mv_csd_size + n + 4 > sizeof mv_csd) continue;
        if (n < 4 || d[0] || d[1] || (d[2] != 1 && (d[2] || d[3] != 1)))  // (no start code of its own: one is put before it)
            mv_csd[mv_csd_size++] = 0, mv_csd[mv_csd_size++] = 0, mv_csd[mv_csd_size++] = 0, mv_csd[mv_csd_size++] = 1;
        memcpy(mv_csd + mv_csd_size, d, (size_t)n);
        mv_csd_size += (u32)n;
        nx2_log("[movie] the video's setup data %s: %u bytes, beginning %x %x %x %x %x\n", names[k], n, (u64)d[0], (u64)(n > 1 ? d[1] : 0),
                (u64)(n > 2 ? d[2] : 0), (u64)(n > 3 ? d[3] : 0), (u64)(n > 4 ? d[4] : 0));
    }
    if (!mv_csd_size) nx2_log("[movie] the video's format has no setup data of its own (csd-0): the stream is to have it\n");
    mv_csd_pending = mv_csd_size != 0;
}
static void **mv_events_of(const void *decoder);
// A video's sound, decoded to silence. The SDK's own sound decoder, set up and started, never told the game it could take data
// (the console's way of decoding a video's sound isn't a homebrew program's to use), and the game's player, which feeds a
// video and its sound together, sent nothing to either: Silksong's opening cutscene stayed black until skipped (2026-11-29).
// So the sound's decoder is played here as the video's is: room for each piece of data the game sends, dropped, and for each a
// quiet stretch of sound with that piece's time, by the same events. Its own state, apart from the video's.
static struct {
    void **events;
    int channels, rate, said;
    MvQueue q;
} sd;
static u8 sd_in[256u << 10];
enum { SD_SAMPLES = 1024 };  // (a piece of AAC's sound: 1024 of each channel's samples)
static u32 sd_bytes(void) { return (u32)SD_SAMPLES * (u32)sd.channels * 2; }
static u32 sd_room(void) { return sd_bytes() * 4 < 32768 ? 32768 : sd_bytes() * 4; }  // (a decoded piece may be longer than a quiet one)
static int sd_at;  // (the number of the piece asked for: set by who asks)
static void sd_say(const char *what, s64 a, s64 b) {
    if (sd.said < 60) sd.said++, nx2_log("[movie] sound: %s (%d, %d)\n", what, a, b);
}
static void sd_say(const char *what, s64 a, s64 b);
static void sd_signal(int which) {
    static void (*signal)(void *);
    if (!signal) signal = (void (*)(void *))nx2_symbol("_ZN2nn2os11SignalEventEPNS0_9EventTypeE");
    sd_say(sd.events && sd.events[which] ? "event signalled: which (it is there)" : "event signalled: which (NONE THERE)", which, sd.events ? (s64)(u64)sd.events[which] : 0);
    if (signal && sd.events && sd.events[which]) signal(sd.events[which]);
}
static void sd_format(void *data) {
    static void (*set)(void *, const char *, int);
    static void (*set_text)(void *, const char *, const char *);
    if (!set) set = (void (*)(void *, const char *, int))nx2_symbol("_ZN5movie9MediaData8SetInt32EPKci");
    if (!set_text) set_text = (void (*)(void *, const char *, const char *))nx2_symbol("_ZN5movie9MediaData9SetStringEPKcS2_");
    if (!data || !set) return;
    sd_say("its format asked", 0, 0);
    if (set_text) set_text(data, "mime", "audio/raw");
    set(data, "channel-count", sd.channels), set(data, "sample-rate", sd.rate);
}
static u32 sd_configure(void *decoder, void *format, const char *mime) {
    static int (*find)(const void *, const char *, int *);
    if (!find) find = (int (*)(const void *, const char *, int *))nx2_symbol("_ZNK5movie9MediaData9FindInt32EPKcPi");
    sd.channels = sd.rate = 0, sd.said = 0;
    sd.q.held = mv.q.held ? 64 : 0;
    mvq_clear(&sd.q);
    if (find && format) find(format, "channel-count", &sd.channels), find(format, "sample-rate", &sd.rate);
    if (sd.channels <= 0 || sd.channels > 8) sd.channels = 2;
    if (sd.rate <= 0) sd.rate = 48000;
    if (mv_events_of(decoder)) sd.events = mv_events_of(decoder);
#ifdef MOVIE_REAL
    {  // (Vorbis: its two headers, from the format the game's file gave)
        static int (*find_buffer)(const void *, const char *, void **);
        static const void *(*data_of)(const void *);
        static u64 (*size_of)(const void *);
        if (!find_buffer) find_buffer = (int (*)(const void *, const char *, void **))nx2_symbol("_ZNK5movie9MediaData10FindBufferEPKcPPNS_6BufferE");
        if (!data_of) data_of = (const void *(*)(const void *))nx2_symbol("_ZNK5movie6Buffer4DataEv");
        if (!size_of) size_of = (u64 (*)(const void *))nx2_symbol("_ZNK5movie6Buffer4SizeEv");
        void *b0 = NULL, *b1 = NULL;
        sa_headers(NULL, 0, NULL, 0);
        if (mime && !strcmp(mime, "audio/vorbis") && find_buffer && data_of && size_of && format && find_buffer(format, "csd-0", &b0) && b0 && find_buffer(format, "csd-1", &b1) && b1)
            sa_headers(data_of(b0), (u32)size_of(b0), data_of(b1), (u32)size_of(b1));
        nx2_log("[movie] the sound's setup data: %u and %u bytes: %s\n", (u64)(b0 && size_of ? size_of(b0) : 0), (u64)(b1 && size_of ? size_of(b1) : 0), sa_on ? "it is decoded" : "not what is decoded here: silence");
    }
#endif
    nx2_log("[movie] the game sets a sound decoder up (%s, %d channels, %d a second): it is given silence, at the sound's own times; its events at %p\n", mime, (s64)sd.channels, (s64)sd.rate, (u64)sd.events);
    return 0;
}
static u32 sd_events(void **events) {
    sd.events = events;
    sd_say("its events registered again", (s64)(u64)events, 0);
    return 0;
}
static u32 sd_out_size(int *size, int *align) {
    sd_say("the room for a piece of sound asked", (s64)sd_bytes(), 0);
    if (size) *size = (int)sd_room();
    if (align) *align = 16;
    return 0;
}
static u32 sd_start(void *decoder) {
    if (mv_events_of(decoder)) sd.events = mv_events_of(decoder);
    mvq_clear(&sd.q);
    sd_say("started", 0, 0);
    sd_signal(2), sd_signal(0);
    return 0;
}
static u32 sd_stop(void) {
    mvq_clear(&sd.q);
    sd_say("stopped, flushed or reset", 0, 0);
    return 0;
}
static u32 sd_in_index(int *index, int *remaining) {
    sd_say("room for input asked: how many wait", sd.q.count, (s64)(u64)__builtin_return_address(0));
    if (remaining) *remaining = 0;
    if (mvq_full(&sd.q)) {
        if (index) *index = -1;
        return 1;
    }
    if (index) *index = 0;
    return 0;
}
static u32 sd_in_buffer(void *buffer) {
    mv_buffer(buffer, sd_in, sizeof sd_in, 0);
    return 0;
}
static u32 sd_send(int offset, int size, s64 time, u32 flags) {
    sd_say("input sent: its size, its time", size, time);
#ifdef MOVIE_REAL
    if (size > 0 && offset >= 0 && (u64)offset + (u64)size <= sizeof sd_in) sa_decode(sd_in + offset, (u32)size, time);
#endif
    mvq_put(&sd.q, time, flags);
    sd_signal(1);
    if (!mvq_full(&sd.q)) sd_signal(0);
    return 0;
}
static u32 sd_out_index(int *index, s64 *time, u32 *flags, int *remaining) {
    const int number = mvq_take(&sd.q, time, flags, remaining);
    if (number < 0) {
        if (index) *index = -1;
        return 1;
    }
    if (index) *index = number;
    sd_say("sound given: its number, how many more wait", number, sd.q.count);
    sd_signal(0);
    return 0;
}
static u32 sd_out_buffer(void *buffer) {
    static void *(*base)(const void *);
    static u64 (*capacity)(const void *);
    static void (*range)(void *, int, int);
    if (!base) base = (void *(*)(const void *))nx2_symbol("_ZNK5movie6Buffer4BaseEv");
    if (!capacity) capacity = (u64 (*)(const void *))nx2_symbol("_ZNK5movie6Buffer8CapacityEv");
    if (!range) range = (void (*)(void *, int, int))nx2_symbol("_ZN5movie6Buffer8SetRangeEii");
    void *to = base && buffer ? base(buffer) : NULL;
    const u64 room = capacity && buffer ? capacity(buffer) : 0;
#ifdef MOVIE_REAL
    {
        u32 bytes = 0;
        const s16 *pcm = sd_at >= 0 && sd_at < MVQ_HELD ? sa_pcm(sd.q.out_time[sd_at], &bytes) : NULL;
        if (pcm && to) {
            if (bytes > room) bytes = (u32)room;
            memcpy(to, pcm, bytes);
            if (range) range(buffer, 0, (int)bytes);
            return 0;
        }
    }
#endif
    const u64 size = sd_bytes() < room ? sd_bytes() : room;
    if (to && size) memset(to, 0, size);
    if (range && to) range(buffer, 0, (int)size);
    return 0;
}
static u32 sd_out_copy(void *to, int *size) {
#ifdef MOVIE_REAL
    {
        u32 bytes = 0;
        const s16 *pcm = sd_at >= 0 && sd_at < MVQ_HELD ? sa_pcm(sd.q.out_time[sd_at], &bytes) : NULL;
        if (pcm && to) {
            if (size && *size > 0 && (u32)*size < bytes) bytes = (u32)*size;
            memcpy(to, pcm, bytes);
            if (size) *size = (int)bytes;
            return 0;
        }
    }
#endif
    const u32 n = size && *size > 0 && (u32)*size < sd_bytes() ? (u32)*size : sd_bytes();
    if (to) memset(to, 0, n);
    if (size) *size = (int)n;
    return 0;
}
static u32 sd_release(int index) {
    mvq_release(&sd.q, index);
    if (mvq_ready(&sd.q)) sd_signal(1);
    return 0;
}
static u32 mv_configure(void *decoder, void *format) {
    static int (*find)(const void *, const char *, int *);
    if (!find) find = (int (*)(const void *, const char *, int *))nx2_symbol("_ZNK5movie9MediaData9FindInt32EPKcPi");
    {
        static int (*find_text)(const void *, const char *, const char **);
        if (!find_text) find_text = (int (*)(const void *, const char *, const char **))nx2_symbol("_ZNK5movie9MediaData10FindStringEPKcPS2_");
        const char *mime = NULL;
        if (find_text && format) find_text(format, "mime", &mime);
        const int sound = mime && !strncmp(mime, "audio/", 6);
        mv_sound_mark(decoder, sound);
        void **events = mv_events_of(decoder);
        if (sound) return sd_configure(decoder, format, mime);
        if (mime) nx2_log("[movie] the decoder's format: %s\n", mime);
        mv_keep_csd(format);
        mv.q.held = mime && !strcmp(mime, "video/x-vnd.on2.vp9") ? 16 : 0;
        sd.q.held = mv.q.held ? 64 : 0;  // (its sound, set up before it or after)
        if (events) mv.events = events;  // (a video's own events, whichever decoder registered last)
    }
    mv.w = mv.h = 0, mvq_clear(&mv.q);
    // (pictures out of their order are looked for when the setup data's profile can have them: 66, the baseline, can't)
    mv.q.window = mv_csd_size > 6 && (mv_csd[4] & 31) == 7 && mv_csd[5] != 66 ? 4 : 0;
    if (find && format) find(format, "width", &mv.w), find(format, "height", &mv.h);
    if (mv.w <= 0 || mv.h <= 0 || mv_size() > sizeof mv_out) mv.w = 1280, mv.h = 720;
    memset(mv_out, 16, (size_t)mv.w * (size_t)mv.h);  // (a dark picture: luma, then the two colors' middle)
    memset(mv_out + (size_t)mv.w * (size_t)mv.h, 128, (size_t)mv.w * (size_t)mv.h / 2);
#ifdef MOVIE_REAL
    md_again();
    nx2_log("[movie] the game sets a video decoder up: %d x %d. Its data is decoded by the port's own decoder\n", (s64)mv.w, (s64)mv.h);
#else
    nx2_log("[movie] the game sets a video decoder up: %d x %d. There is none for this port on a Switch 2: the game is given dark pictures, at the video's own times\n", (s64)mv.w, (s64)mv.h);
#endif
    return 0;
}
// (A game registers a decoder's events before it configures it, so before it is known to be sound or a video's: each decoder's
// are kept here by the decoder, and given to the SDK's own when Configure finds it is sound, or made the stand-in's when it is
// a video's. Kept as one, the sound decoder's took the video's place and the SDK's sound decoder had none: Silksong's
// cutscene waited on both, black; 2026-11-29.)
static struct {
    void *decoder;
    void **events;
} mv_registered[8];
static void **mv_events_of(const void *decoder) {
    for (int k = 0; k < 8; k++)
        if (decoder && mv_registered[k].decoder == decoder) return mv_registered[k].events;
    return NULL;
}
static u32 mv_events(void *decoder, void **events) {
    if (mv_is_sound(decoder)) return sd_events(events);
    int slot = -1;
    for (int k = 0; k < 8 && slot < 0; k++)
        if (mv_registered[k].decoder == decoder) slot = k;
    for (int k = 0; k < 8 && slot < 0; k++)
        if (!mv_registered[k].decoder) slot = k;
    if (slot < 0) slot = 0;
    mv_registered[slot].decoder = decoder, mv_registered[slot].events = events;
    if (!mv.events) mv.events = events;  // (a video's start takes its own: mv_start)
    mv_say("a decoder's events registered", (s64)slot, 0);
    return 0;
}
static u32 mv_out_size(void *decoder, int *size, int *align) {
    if (mv_is_sound(decoder)) return sd_out_size(size, align);
    (void)decoder;
    if (size) *size = (int)mv_size();
    if (align) *align = 16;
    return 0;
}
static u32 mv_start(void *decoder) {
    if (mv_is_sound(decoder)) return sd_start(decoder);
    if (mv_events_of(decoder)) mv.events = mv_events_of(decoder);
    mvq_clear(&mv.q);
    mv_say("started", 0, 0);
    {
        extern void nx2_trail(int lines);
        nx2_trail(6000);
    }
    mv_signal(2), mv_signal(0);
    return 0;
}
static u32 mv_stop_as(void *decoder, const char *name);
static u32 mv_stop(void *decoder) { return mv_stop_as(decoder, "4StopEv"); }
static u32 mv_flush(void *decoder) { return mv_stop_as(decoder, "5FlushEv"); }
static u32 mv_reset(void *decoder) { return mv_stop_as(decoder, "5ResetEv"); }
static u32 mv_stop_as(void *decoder, const char *name) {
    if (mv_is_sound(decoder)) {
        // (After a Flush a decoder has all its room for input again, and says so: the game's player waits to be told before
        // it sends the sound's first piece. Not told, it sent none, the sound's clock stood still at the start, and the video's
        // pictures waited on it for ever, four held, none shown; Silksong's cutscene, 2026-11-29.)
        const u32 rc = sd_stop();
        if (!strcmp(name, "5FlushEv")) sd_signal(0);
        return rc;
    }
    mv_csd_pending = mv_csd_size != 0;  // (the decoder begins again: it is given the setup data again)
    (void)decoder;
    mvq_clear(&mv.q);
    mv_say("stopped, flushed or reset", 0, 0);
#ifdef MOVIE_REAL
    md_again();
#endif
    return 0;
}
static u32 mv_in_index(void *decoder, int *index, int *remaining) {
    if (mv_is_sound(decoder)) return sd_in_index(index, remaining);
    (void)decoder;
    if (mvq_full(&mv.q)) {  // (pictures wait that the game hasn't taken: no room for more data until it does)
        if (index) *index = -1;
        if (remaining) *remaining = 0;
        MV_COUNT(1);
        mv_say("room for input asked: none for now", 0, 0);
        return 1;
    }
    if (index) *index = 0;
    if (remaining) *remaining = 0;
    mv_say("room for input asked", 0, 0);
    return 0;
}
static u32 mv_in_buffer(void *decoder, int index, void *buffer) {
    if (mv_is_sound(decoder)) return sd_in_buffer(buffer);
    (void)decoder, (void)index;
    mv_buffer(buffer, mv_in, sizeof mv_in, 0);
    return 0;
}
static u32 mv_send(void *decoder, int index, int offset, int size, s64 time, u32 flags) {
    if (mv_is_sound(decoder)) return sd_send(offset, size, time, flags);
    (void)decoder, (void)index, (void)offset;
    MV_COUNT(0);
    mv_say("input sent: its size, its flags", size, flags);
#ifdef MOVIE_REAL
    if (size > 0 && offset >= 0 && (u64)offset + (u64)size <= sizeof mv_in) {
        if (mv_csd_pending && mv_csd_size + (u64)size <= sizeof mv_join) {
            mv_csd_pending = 0;
            memcpy(mv_join, mv_csd, mv_csd_size), memcpy(mv_join + mv_csd_size, mv_in + offset, (size_t)size);
            md_send(mv_join, mv_csd_size + (u32)size, time);
        } else md_send(mv_in + offset, (u32)size, time);
    }
#endif
    {
        // (No faster than the video itself, a fifth of a second ahead at most: the real decoder takes its time, and the game
        // counts on it. Given every picture at once, as fast as it could send the data, a game ended.)
        static s64 first_time, last_time;
        static u64 first_tick;
        const u64 now = armGetSystemTick();
        if (!first_tick || time < last_time || time > last_time + 2000000) first_tick = now, first_time = time;
        last_time = time;
        for (int tries = 0; tries < 400; tries++) {
            // (...and only while pictures wait that the game hasn't taken. A game sends several seconds of a video's data
            // before it shows the first picture, its main thread waiting meanwhile: held to the video's own pace here, that
            // was a freeze of nearly eight seconds where a cutscene begins; 2026-11-28. With pictures waiting the game is
            // already kept from sending more, by the room it is told there is: mv_in_index.)
            if (mv.q.count < mv.q.window + 2) break;
            const s64 played = (s64)(armTicksToNs(armGetSystemTick() - first_tick) / 1000);
            // (a game that holds sixteen pictures reads that far ahead for the sound that lies behind them in its file: kept to a fifth
            // of a second, its sound ran dry once a second; Animal Crossing's video, 2026-11-29)
            if (time - first_time <= played + (mv.q.held > 4 ? 1500000 : 200000)) break;
            mv_slept++;
            svcSleepThread(5000000);
        }
    }
    mvq_put(&mv.q, time, flags);
    mv_signal(1);
    if (!mvq_full(&mv.q)) mv_signal(0);
    return 0;
}
static u32 mv_out_index(void *decoder, int *index, s64 *time, u32 *flags, int *remaining) {
    if (mv_is_sound(decoder)) return sd_out_index(index, time, flags, remaining);
    const int number = mvq_take(&mv.q, time, flags, remaining);
    if (number < 0) {
        if (index) *index = -1;
        MV_COUNT(number == -1 ? 3 : 4);
        if (number == -1) mv_none++;
        else mv_all_held++;
        mv_say(number == -1 ? "a picture asked for, none ready" : "a picture asked for: the game holds all four", 0, 0);
        return 1;
    }
    if (index) *index = number;
    MV_COUNT(2);
    mv_say("a picture given: its number, its time", number, mv.q.out_time[number]);
    mv_signal(0);
    return 0;
}
#ifdef MOVIE_REAL
// A picture written into the game's own texture (build/add_movie2.py). The buffer's 8 bytes are a texture's name: what they point
// at, or the buffer's memory itself, whichever the game's NVN says is a texture of the video's size.
static u8 md_rgba[1920 * 1088 * 4];
static int mv_readable(u64 at, u64 size) {
    MemoryInfo mi;
    u32 pi;
    if (!at || (at & 7) || R_FAILED(svcQueryMemory(&mi, &pi, at))) return 0;
    return (mi.perm & Perm_R) && at + size <= mi.addr + mi.size;
}
__attribute__((weak)) int nx2_eden_texels(unsigned long long gpu_va, const void *rgba, int w, int h, int stride);  // (Eden's side: build/eden-glue/texels.cpp)
static void mv_texture(int index, void *where) {
    extern int nx2_eden_on;
    static void *(*loader)(const char *);
    static int (*width)(const void *), (*height)(const void *), (*format)(const void *), (*flags)(const void *), (*pool_flags)(const void *);
    static const void *(*pool_of)(const void *);
    static s64 (*offset_of)(const void *), (*stride_of)(const void *);
    static u64 (*address_of)(const void *);
    static int looked, said;
    if (!looked) {
        looked = 1;
        // (with the port's own graphics, the port's NVN: the SDK's own would read these eight-byte records as its textures)
        extern void *nx2_nvn_override(const char *name);
        loader = nx2_eden_on ? (void *(*)(const char *))nx2_symbol("nvnBootstrapLoader") : (void *(*)(const char *))nx2_nvn_override("nvnBootstrapLoader");
        if (loader) {
            width = (int (*)(const void *))loader("nvnTextureGetWidth"), height = (int (*)(const void *))loader("nvnTextureGetHeight");
            format = (int (*)(const void *))loader("nvnTextureGetFormat"), flags = (int (*)(const void *))loader("nvnTextureGetFlags");
            pool_of = (const void *(*)(const void *))loader("nvnTextureGetMemoryPool"), offset_of = (s64 (*)(const void *))loader("nvnTextureGetMemoryOffset");
            stride_of = (s64 (*)(const void *))loader("nvnTextureGetStride");
            pool_flags = (int (*)(const void *))loader("nvnMemoryPoolGetFlags"), address_of = (u64 (*)(const void *))loader("nvnMemoryPoolGetBufferAddress");
        }
        nx2_log("[movie] the game's NVN, to find a texture's memory: loader %p, width %p, pool %p, offset %p, the pool's address %p; Eden's side %p\n", (u64)loader, (u64)width,
                (u64)pool_of, (u64)offset_of, (u64)address_of, (u64)nx2_eden_texels);
    }
    if (!width || !height || mv.w <= 0 || mv.h <= 0 || (u64)mv.w * (u64)mv.h * 4 > sizeof md_rgba) return;
    u64 named = 0;
    memcpy(&named, where, 8);
    const void *texture = NULL;
    int w = 0, h = 0;
    const u64 tries[2] = {named, (u64)where};
    for (int k = 0; k < 2 && !texture; k++) {
        // (the port's own NVN keeps a texture as eight bytes, and the game's buffer is that record itself: no more than those need be there)
        if (!mv_readable(tries[k], nx2_eden_on ? 0x100 : 8)) continue;
        w = width((const void *)tries[k]), h = height((const void *)tries[k]);
        if (w >= mv.w && w <= mv.w + 64 && h >= mv.h && h <= mv.h + 64) texture = (const void *)tries[k];
    }
    if (!texture) {
        if (said < 4) said++, nx2_log("[movie] the buffer of 8 bytes at %p holds %x: no texture of the video's size is found there\n", (u64)where, named);
        return;
    }
    const int f = format ? format(texture) : 0, tf = flags ? flags(texture) : 0;
    const void *pool = pool_of ? pool_of(texture) : NULL;
    const int pool_ok = pool && mv_readable((u64)pool, 0x100);
    const s64 offset = offset_of ? offset_of(texture) : -1, stride = tf & 0x10 && stride_of ? stride_of(texture) : 0;
    const u64 address = pool_ok && address_of ? address_of(pool) : 0;
    const u8 *picture = index >= 0 && index < MVQ_HELD ? md_take(mv.q.out_time[index]) : NULL;
    int rc = -9;
    // (with the port's own graphics there is no memory of Eden's to write: the picture is given to the port's NVN as texels)
    static void (*write_texels)(const void *, const void *, const void *, const void *);
    if (!nx2_eden_on && !write_texels && loader) write_texels = (void (*)(const void *, const void *, const void *, const void *))loader("nvnTextureWriteTexels");
    const int native = !nx2_eden_on && write_texels;
    if (picture && ((nx2_eden_texels && address && offset >= 0) || native) && (f == 37 || f == 55 || f == 56)) {
        const u8 *ys = picture, *uv = picture + (size_t)mv.w * (size_t)mv.h;
        u8 *to = md_rgba;
        for (int y = 0; y < mv.h; y++) {
            const u8 *row = uv + (size_t)(y / 2) * (size_t)mv.w;
            for (int x = 0; x < mv.w; x++) {
                const int c = 298 * (ys[x] - 16), d = row[x & ~1] - 128, e = row[x | 1] - 128;
                int r = (c + 459 * e + 128) >> 8, g = (c - 55 * d - 136 * e + 128) >> 8, b = (c + 541 * d + 128) >> 8;
                to[0] = (u8)(r < 0 ? 0 : r > 255 ? 255 : r), to[1] = (u8)(g < 0 ? 0 : g > 255 ? 255 : g), to[2] = (u8)(b < 0 ? 0 : b > 255 ? 255 : b), to[3] = 255;
                to += 4;
            }
            ys += mv.w;
        }
        if (native) {
            const s32 region[6] = {0, 0, 0, mv.w, mv.h, 1};
            write_texels(texture, NULL, region, md_rgba);
            rc = 0;
        } else rc = nx2_eden_texels(address + (u64)offset, md_rgba, mv.w, mv.h, (int)stride);
    }
    static int last_rc = 99;
    const int news = rc != last_rc;
    last_rc = rc;
    if (said < 12 && (news || said < 2))
        said++, nx2_log("[movie] the texture at %p: %d x %d, format %d, flags %x, row %d; its pool %p (flags %x) is at %x in the GPU's memory, the texture %x into it; a picture %s, put there: %d\n",
                        (u64)texture, (s64)w, (s64)h, (s64)f, (u64)tf, stride, (u64)pool, (u64)(pool_ok && pool_flags ? pool_flags(pool) : 0), address, (u64)offset,
                        picture ? "is decoded" : "isn't decoded yet", (s64)rc);
}
#endif
static u32 mv_out_buffer(void *decoder, int index, void *buffer) {
    if (mv_is_sound(decoder)) return (sd_at = index, sd_out_buffer(buffer));
    (void)decoder;
    // (the picture is copied into the memory the game's buffer already has: the game gives it its own, and reads the picture there)
    static void *(*base)(const void *);
    static u64 (*capacity)(const void *);
    static void (*range)(void *, int, int);
    if (!base) base = (void *(*)(const void *))nx2_symbol("_ZNK5movie6Buffer4BaseEv");
    if (!capacity) capacity = (u64 (*)(const void *))nx2_symbol("_ZNK5movie6Buffer8CapacityEv");
    if (!range) range = (void (*)(void *, int, int))nx2_symbol("_ZN5movie6Buffer8SetRangeEii");
    void *to = base && buffer ? base(buffer) : NULL;
    const u64 room = capacity && buffer ? capacity(buffer) : 0;
    const u64 size = mv_size() < room ? mv_size() : room;
    MV_COUNT(5);
    mv_say("a picture copied to the game's buffer: its room, what is copied", (s64)room, (s64)size);
#ifdef MOVIE_REAL
    if (to && room == 8) {  // (a texture's name, not a picture's room)
        mv_texture(index, to);
        return 0;
    }
#endif
    const u8 *picture = mv_out;
#ifdef MOVIE_REAL
    if (index >= 0 && index < MVQ_HELD && md_take(mv.q.out_time[index])) picture = md_take(mv.q.out_time[index]);
#endif
    if (to && size) memcpy(to, picture, size);
    if (range && to) range(buffer, 0, (int)size);
    return 0;
}
// (The game's player may ask for a picture to be put into its texture and let go in one call. Not stood in for, the call went
// to the SDK's own, which knew nothing of the pictures given: none was put anywhere or let go, and with all four held the
// game asked for more for ever, its screen black; Silksong, 2026-11-29.)
static u32 mv_release(void *decoder, int index);
static u32 mv_copy_release(void *decoder, int index, void *buffer) {
    if (mv_is_sound(decoder)) return sd_release(index);
    static void *(*base)(const void *);
    static u64 (*capacity)(const void *);
    if (!base) base = (void *(*)(const void *))nx2_symbol("_ZNK5movie6Buffer4BaseEv");
    if (!capacity) capacity = (u64 (*)(const void *))nx2_symbol("_ZNK5movie6Buffer8CapacityEv");
    void *to = base && buffer ? base(buffer) : NULL;
    const u64 room = capacity && buffer ? capacity(buffer) : 0;
    mv_say("a picture put into the game's texture and let go: its number, the buffer's room", index, (s64)room);
#ifdef MOVIE_REAL
    if (to) mv_texture(index, to);
#else
    (void)to;
#endif
    return mv_release(decoder, index);
}
static u32 mv_out_buffer_format(void *decoder, int index, void *buffer, void *format) {
    if (mv_is_sound(decoder)) return (sd_format(format), (sd_at = index, sd_out_buffer(buffer)));
    mv_format(format);
    return mv_out_buffer(decoder, index, buffer);
}
static u32 mv_out_copy(void *decoder, int index, void *to, int *size) {
    if (mv_is_sound(decoder)) return (sd_at = index, sd_out_copy(to, size));
    (void)decoder;
    mv_say("a picture copied out", size ? *size : -1, 0);
    const u8 *picture = mv_out;
#ifdef MOVIE_REAL
    if (index >= 0 && index < MVQ_HELD && md_take(mv.q.out_time[index])) picture = md_take(mv.q.out_time[index]);
#endif
    if (to) memcpy(to, picture, mv_size());
    if (size) *size = (int)mv_size();
    return 0;
}
static u32 mv_release(void *decoder, int index) {
    if (mv_is_sound(decoder)) return sd_release(index);
    (void)decoder;
    mvq_release(&mv.q, index);
    MV_COUNT(6);
    mv_say("a picture let go: its number", index, 0);
    if (mvq_ready(&mv.q)) mv_signal(1);
    return 0;
}
static u32 mv_get_format(void *decoder, void *format) {
    if (mv_is_sound(decoder)) return (sd_format(format), 0);
    (void)decoder;
    mv_say("the pictures' format asked", 0, 0);
    mv_format(format);
    return 0;
}
static u32 mv_get_buffer_format(void *decoder, int index, void *format) {
    if (mv_is_sound(decoder)) return (sd_format(format), 0);
    (void)decoder, (void)index;
    mv_format(format);
    return 0;
}
static u32 mv_no_error(void *decoder) {
    if (mv_is_sound(decoder)) return 0;
    (void)decoder;
    return 0;
}

void *nx2_override(const char *name) {
    // (A game whose graphics are Eden's (eden.c) keeps the SDK's own start of its graphics driver, nv::InitializeGraphics and
    // the three beside it: that start is what opens the graphics service Eden answers. Given the port's, which do nothing, the
    // driver was never started and the SDK ended the game with result 2a2 at its first use of it; log, 2026-11-27.)
    {
        extern int nx2_eden_on;
        extern void nx2_eden_look(void);
        nx2_eden_look();
        if (nx2_eden_on && !strncmp(name, "_ZN2nv", 6)) return NULL;
        // (and the SDK's own display: its window is the real thing, a queue of pictures behind a binder, which Eden's side is
        // the other end of. Given the port's stand-in for a window, the game's driver made its pictures' buffers and ended in a
        // fault at its first use of it; log, 2026-11-27.)
        if (nx2_eden_on && !strncmp(name, "_ZN2nn2vi", 9)) return NULL;
        // (and a game that draws with OpenGL keeps the SDK's own OpenGL: it is a driver in the game's SDK that speaks to the
        // same graphics service, so Eden answers it as it does NVN's. The port's stand-ins for EGL's entry points are for
        // the port's own graphics.)
        if (nx2_eden_on && !strncmp(name, "egl", 3)) return NULL;
    }
    static const struct {
        const char *name;
        void *with;
    } movie[] = {{"9ConfigureEPNS_9MediaDataE", mv_configure}, {"20RegisterClientEventsEPNS_13DecoderEventsE", mv_events},
                 {"19GetOutputBufferSizeEPiS1_", mv_out_size}, {"5StartEv", mv_start}, {"4StopEv", mv_stop}, {"5FlushEv", mv_flush}, {"5ResetEv", mv_reset},
                 {"23AcquireInputBufferIndexEPiS1_", mv_in_index}, {"14GetInputBufferEiPNS_6BufferE", mv_in_buffer},
                 {"24SendInputBufferForDecodeEiiilj", mv_send}, {"24AcquireOutputBufferIndexEPiPlPjS1_", mv_out_index},
                 {"15GetOutputBufferEiPNS_6BufferE", mv_out_buffer}, {"15GetOutputBufferEiPNS_6BufferEPNS_9MediaDataE", mv_out_buffer_format},
                 {"15GetOutputBufferEiPvPi", mv_out_copy}, {"24ReleaseOutputBufferIndexEi", mv_release}, {"15GetOutputFormatEPNS_9MediaDataE", mv_get_format},
                 {"21GetOutputBufferFormatEiPNS_9MediaDataE", mv_get_buffer_format}, {"12GetLastErrorEv", mv_no_error},
                 {"41CopyOutputBufferToClientTextureAndReleaseEiPNS_6BufferE", mv_copy_release}};
    // (The codec each decoder would make, which is the SDK's: it isn't used, all that is asked of a decoder being answered here. Made
    // all the same, the second of a game's two ended the game within a thread of its own: Animal Crossing's first video,
    // 2026-11-29. Told of none, the decoder's constructor and its end go on without; its callback would be told to the codec.)
    if (!strcmp(name, "_ZN7android10MediaCodec12CreateByTypeERKNS_2spINS_7ALooperEEEPKcbPi")) return mv_no_codec;
    if (!strcmp(name, "_ZN5movie22DecoderMessageReceiver11SetCallbackEPNS_11DecoderImplERN7android2spINS3_10MediaCodecEEE")) return mv_no_callback;
    if (!strncmp(name, "_ZN5movie11DecoderImpl", 22))
        for (u32 k = 0; k < sizeof movie / sizeof *movie; k++)
            if (!strcmp(name + 22, movie[k].name)) return movie[k].with;
    // The process's name, which a Switch 2 game's SDK puts on its log's lines: it is read from the header of the module nnMain is
    // in, found by walking the memory map from nnMain's address back to where its memory begins. Here that is the port's own start,
    // not the game's module, and a game ended in that search at its first printed line (log, 2026-11-24). The name is
    // the port's to give.
    if (!strcmp(name, "_ZN2nn4diag6detail21GetProcessNamePointerEPPKcPm")) return process_name;
#ifdef NX2_GAME_MB
    // (A try: the thread that starts the amiibo library never comes back from it. A game is closed by the system a
    // moment after that thread's start, every run; 2026-11-24.)
    {  // (tries, chosen by <folder>/nfptry: letters for what is left out)
        static int tries = -1;
        if (tries < 0) {
            tries = 0;
            FILE *f = fopen(nx2_at("nfptry"), "rb");
            if (f) {
                char t[16] = {0};
                fread(t, 1, sizeof t - 1, f);
                fclose(f);
                for (const char *c = t; *c; c++) tries |= *c == 'n' ? 1 : *c == 'b' ? 2 : *c == 'h' ? 4 : *c == 'q' ? 8 : *c == 'a' ? 16 : 0;
            }
        }
        if (!strcmp(name, "_ZNK2nn4util16BinaryFileHeader13GetFirstBlockEv")) {
            real_first_block = (const u8 *(*)(const u8 *))nx2_symbol(name);
            if (real_first_block) return first_block_watched;
        }
        if ((tries & 1) && !strcmp(name, "_ZN2nn3nfp10InitializeEv")) return asleep_for_good;
        if ((tries & 2) && !strcmp(name, "_ZN2nn2oe15SetCpuBoostModeENS0_12CpuBoostModeE")) return nothing;
        if ((tries & 4) && (!strcmp(name, "_ZN2nn2vi35SetLayerNextHdrContentGamutMetadataEPNS0_5LayerENS0_15HdrContentGamutE") ||
                            !strcmp(name, "_ZN2nn2vi39SetLayerNextHdrToSdrToneMappingMetadataEPNS0_5LayerENS0_14HdrToneMappingE")))
            return nothing_ok;
        if ((tries & 16) && !strcmp(name, "_ZN2nn5audio18StartAudioRendererENS0_19AudioRendererHandleE")) return nothing_ok;
        if ((tries & 8) && !strcmp(name, "_ZN2nn2vi21QueryDisplayHdrStatusEPbPNS0_15HdrOutputFormatEPtPKNS0_7DisplayE")) return hdr_none;
    }
#endif
    if (!strcmp(name, "_ZN2nn2os15InitializeMutexEPNS0_9MutexTypeEbi")) {
        real_initialize_mutex = (void (*)(void *, int, int))nx2_symbol(name);
        if (real_initialize_mutex) return initialize_mutex_watched;
    }
    if (!strcmp(name, "_ZN2nn2os12CreateThreadEPNS0_10ThreadTypeEPFvPvES3_S3_mi")) {
        real_create_thread = (u32 (*)(void *, void *, void *, void *, u64, int))nx2_symbol(name);
        if (real_create_thread) return create_thread_watched;
    }
    // A Switch 2 game (<folder>/native is there): its SDK's own graphics are left to it, the display and NVN's driver, which
    // is made for this console's graphics processor. Nothing of those is replaced, and the host's own are never started.
    static int native = -1;
    if (native < 0) {
        FILE *f = fopen(nx2_at("native"), "rb");
        native = f != NULL;
        if (f) fclose(f);
#ifdef NX2_BUILT_NUP
        if (!NX2_SWITCH1_CODE) native = 1;
#elif defined(NX2_GAME_MB)
        native = 1;  // (built as a Switch 2 game, tools/build.py: the file is for a try with any other)
#endif
        if (native) nx2_log("[gl] a Switch 2 game, or <folder>/native is there: the game's own graphics are left to its SDK\n");
    }
    if (native) {
        extern void *nx2_nvn_watch(const char *name);  // (nvnwatch.c: the driver's own functions, counted as the game calls them)
        void *watch = nx2_nvn_watch(name);
        return watch ? watch : nx2_audio_override(name);
    }
    static const struct {
        const char *name;
        void *fn;
        int host;
    } table[] = {
        {"eglGetDisplay", h_get_display, 1},
        {"eglInitialize", h_initialize, 1},
        {"eglChooseConfig", h_choose_config, 1},
        {"eglCreateContext", h_create_context, 1},
        {"eglCreateWindowSurface", h_create_surface, 1},
        {"eglMakeCurrent", h_make_current, 1},
        {"eglSwapBuffers", g_swap, 0},
        {"_ZN2nn2oe27GetDefaultDisplayResolutionEPiS1_", display_resolution, 0},
        {"_ZN2nn2oe16GetOperationModeEv", operation_mode, 0},
        {"_ZN2nn2oe18GetPerformanceModeEv", performance_mode, 0},
        {"eglDestroySurface", h_destroy_surface, 1},
        {"eglGetProcAddress", h_get_proc, 1},
        {"_ZN2nv20SetGraphicsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", nothing, 0},
        {"_ZN2nv28SetGraphicsDevtoolsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", nothing, 0},
        {"_ZN2nv18InitializeGraphicsEPvm", initialize_compat_graphics, 0},
        {"_ZN2nv22DumpGraphicsMemoryInfoEv", nothing, 0},
        {"_ZN2nv21GetGraphicsMemoryInfoEPNS_10MemoryInfoE", nv_memory_info, 0},
        {"_ZN2nn2vi10InitializeEv", nothing, 0},
        {"_ZN2nn2vi18OpenDefaultDisplayEPPNS0_7DisplayE", vi_out, 0},
        {"_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayE", vi_out, 0},
        {"_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayEii", vi_out, 0},
        {"_ZN2nn2vi12DestroyLayerEPNS0_5LayerE", nothing, 0},
        {"_ZN2nn2vi15GetNativeWindowEPPvPNS0_5LayerE", vi_window, 0},
        // (the layer handed out above is nothing of the SDK's: what it would do to one is left undone. A game was ended in
        // SetLayerScalingMode, given it; log, 2026-11-23)
        {"_ZN2nn2vi19SetLayerScalingModeEPNS0_5LayerENS0_11ScalingModeE", nothing, 0},
        {"_ZN2nn2vi12SetLayerCropEPNS0_5LayerEiiii", nothing, 0},
        {"_ZN2nn2vi12SetLayerSizeEPNS0_5LayerEii", nothing, 0},
        {"_ZN2nn2vi13SetLayerAlphaEPNS0_5LayerEf", nothing, 0},
        {"_ZN2nn2vi12CloseDisplayEPNS0_7DisplayE", nothing, 0},
        {"_ZN2nn2vi20GetDisplayVsyncEventEPNS_2os15SystemEventTypeEPNS0_7DisplayE", vi_vsync, 0},
    };
    if (!host_swap) host_swap = (EGLBoolean (*)(EGLDisplay, EGLSurface))through_host(h_swap);
    // nn::hid::GetNpadState, for each kind of state the game reads: the SDK's, with a look at the buttons
    static const struct {
        const char *name;
        void *fn;
        void (**real)(u64 *, const u32 *);
    } pads[] = {
        {"_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj", pad0, &real_pad0},
        {"_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj", pad1, &real_pad1},
        {"_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyLeftStateERKj", pad2, &real_pad2},
        {"_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj", pad3, &real_pad3},
        {"_ZN2nn3hid12GetNpadStateEPNS0_17NpadJoyRightStateERKj", pad4, &real_pad4},
    };
    for (u32 k = 0; k < sizeof pads / sizeof *pads; k++)
        if (!strcmp(pads[k].name, name)) {
            *pads[k].real = (void (*)(u64 *, const u32 *))nx2_symbol(name);
            return *pads[k].real ? pads[k].fn : NULL;
        }
    for (u32 k = 0; k < sizeof table / sizeof *table; k++)
        if (!strcmp(table[k].name, name)) return table[k].host ? through_host(table[k].fn) : table[k].fn;
    {
        extern int nx2_eden_on;
        if (!nx2_eden_on && !strcmp(name, "gettimeofday")) {
            real_gettimeofday = (int (*)(s64 *, void *))nx2_symbol(name);
            if (real_gettimeofday) return (void *)watch_gettimeofday;
        }
        if (!nx2_eden_on && !strcmp(name, "_ZN2nn2os13GetSystemTickEv")) {
            real_system_tick = (s64 (*)(void))nx2_symbol(name);
            if (real_system_tick) return (void *)watch_system_tick;
        }
    }
    // A function of OpenGL's that a game imports by name (glClear, glViewport: a Switch game's main module has a few dozen,
    // beside the ones it asks eglGetProcAddress for) is the host's too, with the port's own graphics. Left to the game's own
    // modules, it was the driver in the game's SDK, which was never started, EGL being the port's: the first such call jumped
    // to no code and the console closed the game, at its start (found by comparing what the game imports with what was
    // bound; 2026-11-28). One the host lacks is given the stand-in that says its name.
    {
        extern int nx2_eden_on;
        if (!nx2_eden_on && name[0] == 'g' && name[1] == 'l' && name[2] >= 'A' && name[2] <= 'Z') {
            static u32 said;
            void *f = gl_watched(name) ? gl_watched(name) : (void *)eglGetProcAddress(name);
            void *g = f ? through_host(f) : NULL;
            if (g) {
                const u64 index = (u64)((const u32 *)g - nx2_host_pool) / 2;
                if (index < HOST_MAX && !host_names[index]) host_names[index] = name;
            }
            if (!g) {
                u32 k = 0;
                while (k < gl_missing_count && strcmp(gl_missing_name[k], name)) k++;
                if (k == gl_missing_count && gl_missing_count < GL_MISSING) gl_missing_name[gl_missing_count++] = name;
                if (k < GL_MISSING) g = (void *)gl_missing_fn[k];
            }
            if (said++ < 48 || !f) nx2_log("[gl] %s, imported by name: %s\n", name, f ? "the host's" : "the host's OpenGL doesn't have it: a stand-in");
            if (g) return g;
        }
    }
    // (The SDK's font engine, watched: what a game loads into it and whether it finds a letter there. A game refused every name
    // typed, at its first letter, and drew some of its text blank; 2026-11-27.)
    if (!strcmp(name, "_ZN2nn6fontll18ScalableFontEngine8LoadFontEPcPKvjj")) {
        real_load_font = (void (*)(void *, char *, const u8 *, u32, u32))nx2_symbol(name);
        real_font_error = (int (*)(void *))nx2_symbol("_ZN2nn6fontll18ScalableFontEngine8GetErrorEv");
        return real_load_font ? (void *)watch_load_font : NULL;
    }
    if (!strcmp(name, "_ZN2nn6fontll18ScalableFontEngine15CheckGlyphExistEj")) {
        real_glyph_exist = (int (*)(void *, u32))nx2_symbol(name);
        real_font_error = (int (*)(void *))nx2_symbol("_ZN2nn6fontll18ScalableFontEngine8GetErrorEv");
        return real_glyph_exist ? (void *)watch_glyph_exist : NULL;
    }
    if (!strcmp(name, "_ZN2nn5swkbd20SetTextCheckCallbackEPNS0_15ShowKeyboardArgEPFNS0_15TextCheckResultEPvPmPNS0_6StringEE")) {
        real_set_check = (void (*)(void *, int (*)(void *, u64 *, u64 *)))nx2_symbol(name);
        return real_set_check ? (void *)watch_set_check : NULL;
    }
    if (!strcmp(name, "_ZN2nn6fontll18ScalableFontEngine7SetFontEPc")) {
        real_set_font = (void (*)(void *, char *))nx2_symbol(name);
        real_font_error = (int (*)(void *))nx2_symbol("_ZN2nn6fontll18ScalableFontEngine8GetErrorEv");
        return real_set_font ? (void *)watch_set_font : NULL;
    }
    if (font_size) {
        if (!strcmp(name, "_ZN2nn2pl22GetSharedFontLoadStateENS0_14SharedFontTypeE")) return font_state;
        if (!strcmp(name, "_ZN2nn2pl17GetSharedFontSizeENS0_14SharedFontTypeE")) return font_bytes;
        if (!strcmp(name, "_ZN2nn2pl20GetSharedFontAddressENS0_14SharedFontTypeE")) return font_address;
        if (!strcmp(name, "_ZN2nn2pl21RequestSharedFontLoadENS0_14SharedFontTypeE")) return nothing;
        if (!strcmp(name, "_ZN2nn2pl13GetSharedFontEPiPNS0_14SharedFontDataEiNS_8settings12LanguageCodeE")) return font_list;
    }
    void *nvn = nx2_nvn_override(name);
    return nvn ? nvn : nx2_audio_override(name);
}
#endif
