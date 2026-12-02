// The log: a ring any thread appends to without the C library (the game's threads have the console SDK's data where libnx keeps a
// thread's own, so nothing of newlib's that looks there may run on them), and a thread of the port's that writes it to the card.
#include <switch.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <stdlib.h>
static const char *crash_kept_note;
static unsigned crash_kept_files;

#include "nx2.h"
#ifdef NX2_BUILT_NUP
#include "nupbuilt.h"
#endif

#define RING (1u << 18)
static char ring[RING];
static u64 ring_in;  // bytes ever put (atomic)
static u64 ring_out;
int nx2_debug;
int nx2_sixty;  // (the launcher's "60 fps" setting of the game)
int nx2_onecore;
int nx2_ipclog;
int nx2_pin;
int nx2_nvnlock;
int nx2_bounce;
int nx2_stackwatch;
int nx2_noplt;
int nx2_ownapplet;
static volatile int quit, written;
static volatile int closing, crash_now;  // (the user closes the game; a crash's file is to be written now)
static volatile u64 flushed;   // bytes on the card (the writer's)
static volatile int waiting;   // the game has started: a line's caller waits until the card has it
static Thread writer;

static void put(char *line, int *n, char c) {
    if (*n < 510) line[(*n)++] = c;
}
static void put_num(char *line, int *n, u64 v, unsigned base, int min, int upper) {
    char t[24];
    int k = 0;
    do {
        const unsigned d = (unsigned)(v % base);
        t[k++] = (char)(d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10);
        v /= base;
    } while (v);
    while (k < min) t[k++] = '0';
    while (k) put(line, n, t[--k]);
}

void nx2_log(const char *fmt, ...) {
    char line[512];
    int n = 0;
    va_list ap;
    va_start(ap, fmt);
    for (const char *f = fmt; *f; f++) {
        if (*f != '%') {
            put(line, &n, *f);
            continue;
        }
        f++;
        int min = 0;
        while (*f >= '0' && *f <= '9') min = min * 10 + (*f++ - '0');
        switch (*f) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            for (int k = 0; s && s[k] && k < 300; k++) put(line, &n, s[k]);
            break;
        }
        case 'c': put(line, &n, (char)va_arg(ap, int)); break;
        case 'x': put_num(line, &n, va_arg(ap, u64), 16, min, 0); break;
        case 'X': put_num(line, &n, va_arg(ap, u64), 16, min, 1); break;
        case 'p': put(line, &n, '0'), put(line, &n, 'x'), put_num(line, &n, va_arg(ap, u64), 16, 0, 0); break;
        case 'u': put_num(line, &n, va_arg(ap, u64), 10, min, 0); break;
        case 'd': {
            const s64 v = va_arg(ap, s64);
            if (v < 0) put(line, &n, '-');
            put_num(line, &n, (u64)(v < 0 ? -v : v), 10, min, 0);
            break;
        }
        default: put(line, &n, *f); break;
        }
    }
    va_end(ap);
    const u64 at = __atomic_fetch_add(&ring_in, (u64)n, __ATOMIC_SEQ_CST);
    for (int k = 0; k < n; k++) ring[(at + (u64)k) & (RING - 1)] = line[k];
    // A thread of the game's in a stretch where its SDK has said it isn't to be taken off its core (the count in the thread's own
    // area, at 0x100; tools/relink.py, NOT_ASKED) may make no system call: the kernel ends the program for one. The line is in the
    // ring, and the writer thread has it on the card in its own time.
    if (*(const volatile u16 *)((const u8 *)armGetTls() + 0x100)) return;
    svcOutputDebugString(line, (u64)n);
    // With the game running, the line is on the card before its caller goes on: a fault ends the program at once on a Switch 2, and
    // the lines of the 50 ms before it were lost with it. (Only system calls here: the writer thread does the writing.)
    if (waiting)
        for (int k = 0; k < 1000 && flushed < at + (u64)n; k++) svcSleepThread(500000);
}
void nx2_log_wait(int on) { waiting = on; }
// (The launcher's "Crash log" setting of the game, and whether it is on: what is said only for it, each call a game makes
// into OpenGL for one, goes by this. It went by `waiting`, which is on for every game once it has started, and a game's
// loading was slowed to a few pictures a second by thirty thousand such lines with the setting off; 2026-11-28.)
static volatile int crash_log;
// The crash log, kept beside the log and not waited for (it was: each line of the log on the card before its caller went on, 20 ms each, and
// a game was so slow with it that it ended elsewhere, or not at all; Tears of the Kingdom, 2026-12-01). The ring the lines are in is put
// into a file of its size, made beforehand (<folder>/fast.bin), over and over by a thread of its own: what is written there is the system's
// within a millisecond or two, and stays when the program ends. The first 512 bytes say how far it goes; build/readfast.py puts it
// after the log's own lines. (A line is counted before it is all in the ring: the last kilobyte is written again each time.)
// --- fast begin
typedef struct {
    char magic[8];
    u64 in, size;
} FastHead;
enum { FAST_AGAIN = 1024 };
// what of the ring is to be written now: as two stretches at most (each one's place in the ring, and its length); how many
static int fast_pieces(u64 done, u64 in, u64 size, u64 at[2], u64 len[2]) {
    u64 from = done > FAST_AGAIN ? done - FAST_AGAIN : 0;
    if (in - from > size) from = in - size;
    if (from >= in) return 0;
    at[0] = from % size, len[0] = in - from < size - at[0] ? in - from : size - at[0];
    at[1] = 0, len[1] = in - from - len[0];
    return len[1] ? 2 : 1;
}
// --- fast end
static Thread fast_thread;
static void fast_main(void *unused) {
    (void)unused;
    FsFileSystem *card = fsdevGetDeviceFileSystem("sdmc");
    static char path[FS_MAX_PATH];
    const char *from = nx2_log_at("fast.bin");
    for (const char *c = from; *c; c++)
        if (*c == ':') { from = c + 1; break; }
    for (u32 k = 0; from[k] && k < sizeof path - 1; k++) path[k] = from[k];
    remove(nx2_log_at("fast.prev.bin")), rename(nx2_log_at("fast.bin"), nx2_log_at("fast.prev.bin"));
    FsFile f;
    if (!card || R_FAILED(fsFsCreateFile(card, path, 512 + RING, 0)) || R_FAILED(fsFsOpenFile(card, path, FsOpenMode_Write, &f))) return;
    static FastHead head __attribute__((aligned(16))) = {"NX2FAST1", 0, RING};
    for (u64 done = 0;;) {
        const u64 in = __atomic_load_n(&ring_in, __ATOMIC_SEQ_CST);
        if (in == done) {
            svcSleepThread(100000);
            continue;
        }
        u64 at[2], len[2];
        const int n = fast_pieces(done, in, RING, at, len);
        for (int k = 0; k < n; k++) fsFileWrite(&f, (s64)(512 + at[k]), ring + at[k], len[k], FsWriteOption_None);
        head.in = in;
        fsFileWrite(&f, 0, &head, sizeof head, FsWriteOption_Flush);
        done = in;
    }
}
void nx2_log_crash(int on) {
    crash_log = on;
    static int begun;
    if (on && !begun++ && (R_SUCCEEDED(threadCreate(&fast_thread, fast_main, NULL, NULL, 0x8000, 0x2A, 4)) || R_SUCCEEDED(threadCreate(&fast_thread, fast_main, NULL, NULL, 0x8000, 0x2A, -2)))) threadStart(&fast_thread);
}
int nx2_log_slow(void) { return waiting; }  // (each line is waited for)
int nx2_log_waits(void) { return crash_log; }

static Mutex flush_lock;
static FILE *kept;
static void flush(void) {
    mutexLock(&flush_lock);
    const u64 in = __atomic_load_n(&ring_in, __ATOMIC_SEQ_CST);
    if (in - ring_out > RING) ring_out = in - RING;
    // (The file stays open from its first line to the run's end. Opened anew for each write, two games' logs both stopped for
    // good half a minute into runs that went on for minutes, with no word why, 2026-11-27: an opening that fails says nothing.)
    if (in != ring_out && !kept) kept = fopen(nx2_log_at("log.txt"), "a");
    FILE *f = in == ring_out ? NULL : kept;
    if (!f) {
        mutexUnlock(&flush_lock);
        return;
    }
    while (ring_out < in) {
        const u32 at = (u32)(ring_out & (RING - 1));
        const u64 len = in - ring_out < RING - at ? in - ring_out : RING - at;
        fwrite(ring + at, 1, len, f);
        ring_out += len;
    }
    fflush(f);
    // (The card is asked to have it for good only every ten seconds, or at once where a caller waits for its line, the crash
    // log's way, or the run is ending: asked at every write, the card's file system was busy for tens of milliseconds each
    // time, and a game that reads its files as it plays stood still for as long when the two met; 2026-11-28.)
    {
        static u64 synced;
        const u64 now = armGetSystemTick();
        if (waiting || quit || crash_now || closing || !synced || armTicksToNs(now - synced) > 30000000000ull) fsync(fileno(f)), synced = now ? now : 1;
    }
    flushed = ring_out;
    mutexUnlock(&flush_lock);
}
// (closed, for the file to be read whole or the run to end; the next line opens it again)
static void kept_close(void) {
    mutexLock(&flush_lock);
    if (kept) fclose(kept), kept = NULL;
    mutexUnlock(&flush_lock);
}
void nx2_log_flush(void) { flush(); }

// ---------------------------------------------------------------- a run that ended badly: <folder>/crash.txt
// One file, always of the same name and in the port's own folder, to send with a report: what ended the run in words, what the port
// and the console are, and the run's whole log. It is written:
//   - as the program ends, when the port knows why: the game's SDK ended it (an abort, svc.c), the game called something no module
//     has (loader.c), a fault the console handed the program (a Switch's);
//   - at the next start, when the run before left no word and the console says it ended in a fault: on a Switch 2 a fault ends
//     the program at once and nothing of it reaches the program. A file, "running", is in the folder from a run's start to its
//     end, with the time the run began. Found there at a start, the run before ended with no word: it was closed from the HOME
//     menu (the system ends a program so, and tells it nothing), the console was turned off, or it faulted. The console's own
//     reports tell which (erpt.c): one of a program's fault, written between that run's start and its log's last line, makes the
//     run's log the crash file, with the kind of fault. With none, the run was closed, and no crash file is written: a file
//     there after every game closed would be sent as a fault's.
#ifndef NX2_VERSION
#define NX2_VERSION "dev"
#endif
static const char *volatile crash_why;
void nx2_crash(const char *why) { crash_why = why; }
// (the same, and the file written before this returns: for a fault's handler, after which the system ends the program its own way)
void nx2_crash_now(const char *why) {
    crash_why = why, crash_now = 1;
    for (int k = 0; k < 300 && crash_now; k++) svcSleepThread(10000000);
}
void nx2_closing(void) { closing = 1; }

static void crash_file(const char *why, const char *detail, const char *log_path) {
    FILE *out = fopen(nx2_log_at("crash.txt"), "w");
    if (!out) return;
    const u32 hos = hosversionGet();
    const time_t now = time(NULL);
    char when[32] = "";
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", gmtime(&now));
    fprintf(out, "%s %s crash report\n", NX2_TOOL, NX2_VERSION);
    fprintf(out, "port:     %s\n", NX2_NAME);
#ifdef __SWITCH2__
    fprintf(out, "console:  Switch 2, system %u.%u.%u\n", (unsigned)HOSVER_MAJOR(hos), (unsigned)HOSVER_MINOR(hos), (unsigned)HOSVER_MICRO(hos));
#else
    fprintf(out, "console:  Switch, system %u.%u.%u\n", (unsigned)HOSVER_MAJOR(hos), (unsigned)HOSVER_MINOR(hos), (unsigned)HOSVER_MICRO(hos));
#endif
    fprintf(out, "written:  %s (UTC, the console's clock)\n", when);
    fprintf(out, "ended:    %s\n", why);
    if (detail && *detail) fprintf(out, "console's record: %s\n", detail);
    fprintf(out, "\nTo report this, send this file as it is. It has no personal data: the port's own log follows.\n");
    fprintf(out, "--------------------------------------------------------------------------------\n");
    FILE *in = fopen(log_path, "rb");
    if (in) {
        static char block[0x4000];
        size_t n;
        while ((n = fread(block, 1, sizeof block, in)) > 0) fwrite(block, 1, n, out);
        fclose(in);
    }
    fclose(out);
}

static void writer_main(void *arg) {
    (void)arg;
    int closed_said = 0;
    for (;;) {
        svcSleepThread(waiting ? 500000 : 50000000);  // (50 ms)
        const int q = quit;
        flush();
        if (crash_now) {
            kept_close();
            crash_file(crash_why, NULL, nx2_log_at("log.txt"));
            remove(nx2_log_at("running"));
            crash_now = 0;
        }
        if (closing && !closed_said) {  // (the user closes the game: the system may end the program at any moment from here)
            closed_said = 1;
            remove(nx2_log_at("running"));
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
            extern void nx2_recover_end(u32 how);
            nx2_recover_end(2);
#endif
        }
        if (q) {
            kept_close();
            if (crash_why) crash_file(crash_why, NULL, nx2_log_at("log.txt"));
            remove(nx2_log_at("running"));
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
            extern void nx2_recover_end(u32 how);
            nx2_recover_end(crash_why ? 5 : 1);
#endif
            written = 1;
            for (;;) svcSleepThread(1000000000);
        }
    }
}

// The game's folder and its log folder. A game S2 Loader starts has them in the settings the launcher writes into its program
// (nupbuilt.h); S2 Loader's own logs are in logs/s2loader; anything else keeps all in the folder it was built with.
static const char *folder_of(int logs) {
#ifdef NX2_BUILT_NUP
    const char *given = logs ? (const char *)nx2_built_config.logs : (const char *)nx2_built_config.home;
    if (given[0]) return given;
#endif
#ifdef NX2_LOGS_HOME
    if (logs) return "sdmc:" NX2_LOGS_HOME;
#endif
    return "sdmc:" NX2_HOME;
}
static char at_ring[64][FS_MAX_PATH];
static u32 at_next;
static const char *at(int logs, const char *name) {
    char *out = at_ring[__atomic_fetch_add(&at_next, 1, __ATOMIC_RELAXED) % 64];
    const char *f = folder_of(logs);
    size_t n = 0;
    while (f[n] && n < FS_MAX_PATH - 2) out[n] = f[n], n++;
    out[n++] = '/';
    while (*name && n < FS_MAX_PATH - 1) out[n++] = *name++;
    out[n] = 0;
    return out;
}
const char *nx2_at(const char *name) { return at(0, name); }
const char *nx2_log_at(const char *name) { return at(1, name); }
const char *nx2_home(void) { return folder_of(0); }

// A crash kept whole (asked for, 2026-12-01): its report, its log and its flight recording, of the same run, in a folder of their own,
// <log folder>/crashes/<the console's time, UTC>, at the start after it. Before, crash.txt stayed till the next crash, beside the logs of
// later runs, and which recording was the crash's couldn't be told. The ten newest are kept.
#ifndef NX2_BUILD_NAME
#define NX2_BUILD_NAME "?"
#endif
enum { CRASHES_KEPT = 10 };
static bool crash_copy(const char *from, const char *to, u8 *buffer, size_t size) {
    FILE *in = fopen(from, "rb");
    if (!in) return false;
    FILE *out = fopen(to, "wb");
    bool ok = out != NULL;
    for (size_t n; ok && (n = fread(buffer, 1, size, in)) > 0;) ok = fwrite(buffer, 1, n, out) == n;
    fclose(in);
    if (out && fclose(out)) ok = false;
    return ok;
}
static void crash_keep(void) {
    struct stat st;
    if (stat(nx2_log_at("crash.txt"), &st)) return;
    static char folder[FS_MAX_PATH];  // (said in the log after this returns)
    char from[FS_MAX_PATH], to[FS_MAX_PATH], when[32];
    const time_t now = time(NULL);
    strftime(when, sizeof when, "%Y-%m-%d_%H-%M-%S", gmtime(&now));
    snprintf(folder, sizeof folder, "%s", nx2_log_at("crashes"));
    mkdir(folder, 0777);
    snprintf(folder + strlen(folder), sizeof folder - strlen(folder), "/%s", when);
    if (mkdir(folder, 0777) && (stat(folder, &st) || !S_ISDIR(st.st_mode))) return;
    static const char *const files[] = {"log.txt", "flight.bin", "fast.bin", "slice.bin", "step.bin", "profile.bin", "stderr.txt", "eden-stderr.txt", "api-report.txt"};
    u8 *buffer = malloc(1 << 16);
    unsigned copied = 0;
    for (unsigned k = 0; buffer && k < sizeof files / sizeof *files; k++) {
        snprintf(from, sizeof from, "%s", nx2_log_at(files[k]));
        snprintf(to, sizeof to, "%s/%s", folder, files[k]);
        copied += crash_copy(from, to, buffer, 1 << 16);
    }
    free(buffer);
    snprintf(to, sizeof to, "%s/crash.txt", folder);
    const bool moved = !rename(nx2_log_at("crash.txt"), to);
    snprintf(to, sizeof to, "%s/build.txt", folder);
    FILE *b = fopen(to, "w");
    if (b) {
        fprintf(b, "build %s (%s), compiled %s %s\nthe game's folder %s\nits logs %s\nkept %s UTC, at the start after the crash\n", NX2_BUILD_NAME, NX2_NAME, __DATE__, __TIME__,
                nx2_at(""), nx2_log_at(""), when);
        fclose(b);
    }
    // (the oldest let go, past the ten newest: their names sort by time)
    char crashes[FS_MAX_PATH];
    snprintf(crashes, sizeof crashes, "%s", nx2_log_at("crashes"));
    for (int pass = 0; pass < 64; pass++) {
        DIR *d = opendir(crashes);
        if (!d) break;
        char oldest[64] = "";
        int count = 0;
        for (struct dirent *e; (e = readdir(d));) {
            if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof oldest) continue;
            count++;
            if (!oldest[0] || strcmp(e->d_name, oldest) < 0) snprintf(oldest, sizeof oldest, "%s", e->d_name);
        }
        closedir(d);
        if (count <= CRASHES_KEPT || !oldest[0]) break;
        snprintf(from, sizeof from, "%s/%s", crashes, oldest);
        DIR *o = opendir(from);
        for (struct dirent *e; o && (e = readdir(o));) {
            if (e->d_name[0] == '.') continue;
            snprintf(to, sizeof to, "%s/%s", from, e->d_name);
            remove(to);
        }
        if (o) closedir(o);
        if (rmdir(from)) break;
    }
    crash_kept_note = moved ? folder : NULL;
    crash_kept_files = copied;
}

void nx2_log_start(void) {
    for (int k = 0; k < 2; k++) {  // (each folder down to the game's, and to its log folder)
        char way[FS_MAX_PATH];
        snprintf(way, sizeof way, "%s", k ? nx2_log_at("") : nx2_at(""));
        for (char *c = strchr(way, '/'); c && (c = strchr(c + 1, '/'));) *c = 0, mkdir(way, 0777), *c = '/';
    }
    FILE *left = fopen(nx2_log_at("running"), "rb");
    const char *before = NULL;  // (what is said of the run before, in this run's log)
    u32 ended_as = 1;  // (recover.h's RecoverEnd: well)
    if (left) {  // the run before ended with no word
        long long began = 0;
        if (fscanf(left, "%lld", &began) != 1) began = 0;
        fclose(left);
#ifdef __SWITCH2__
        char record[160] = "";
        struct stat st;
        const s64 ended = began && !stat(nx2_log_at("log.txt"), &st) && st.st_mtime > began ? (s64)st.st_mtime : 0;
        int nx2_erpt_last(char *to, size_t size, s64 from, s64 to_time);
        const int fault = began ? nx2_erpt_last(record, sizeof record, began, ended) : -1;
        if (fault > 0) {
            ended_as = 4;
            crash_file("the console closed the program for a fault", record, nx2_log_at("log.txt"));
            before = "[nx2] the run before this one ended in a fault, by the console's own record: its report, log and recording are kept together (below)" "\n";
        } else if (fault < 0) {
            ended_as = 3;
            crash_file("the run ended with no word to the program, and the console's records couldn't be asked: it was closed from the HOME menu, "
                       "or the console was turned off, or it ended in a fault", NULL, nx2_log_at("log.txt"));
            before = "[nx2] the run before this one ended with no word; the console's records couldn't be asked: its report, log and recording are kept together (below)" "\n";
        } else
            ended_as = 2, before = "[nx2] the run before this one was closed from outside (the HOME menu, or the console turned off): the console recorded no fault" "\n";
#else
        // (a Switch hands a fault to the program, which writes the file then: a run that left no word was closed from outside)
        (void)began;
        before = "[nx2] the run before this one was closed from outside (the HOME menu, or the console turned off)" "\n";
#endif
    }
    crash_keep();
    static char kept_line[FS_MAX_PATH + 96];
    if (crash_kept_note) snprintf(kept_line, sizeof kept_line, "[nx2] the crash before is kept with its log and flight recording (%u files) in %s" "\n", crash_kept_files, crash_kept_note + 5);
    remove(nx2_log_at("log.prev.txt"));
    rename(nx2_log_at("log.txt"), nx2_log_at("log.prev.txt"));
    FILE *mark = fopen(nx2_log_at("running"), "wb");
    if (mark) {
        fprintf(mark, "%lld" "\n", (long long)time(NULL));
        fclose(mark);
    }
    // (On a Switch 2 the writer has a core no thread of a game's is given: the games' are on cores 0 to 2, svc.c, and a thread of
    // equal priority that never sleeps keeps a core for good. Three logs of a game's stopped 26 seconds into runs of minutes,
    // 2026-11-27. Core 4, or the program's own where that is refused.)
#ifdef __SWITCH2__
    if (R_SUCCEEDED(threadCreate(&writer, writer_main, NULL, NULL, 0x10000, 0x2C, 4)) && R_SUCCEEDED(threadStart(&writer))) {
    } else
#endif
    if (R_SUCCEEDED(threadCreate(&writer, writer_main, NULL, NULL, 0x10000, 0x2C, -2))) threadStart(&writer);
    if (before) nx2_log("%s", before);
    if (crash_kept_note) nx2_log("%s", kept_line);
    nx2_log("[nx2] build %s, compiled %s %s; logs in %s" "\n", NX2_BUILD_NAME, __DATE__, __TIME__, nx2_log_at("") + 5);
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    extern void nx2_recover_start(u32 ended);
    nx2_recover_start(ended_as);
#else
    (void)ended_as;
#endif
}
// (The writer thread's handle: something of the kernel's that can be waited on and is never signalled while the program runs.
// svc.c hands it to a game where the system's own event must not be seen.)
u32 nx2_log_writer_handle(void) { return writer.handle; }

// The program goes back to where it was started from (main's return): its run ended well.
void nx2_log_end(void) {
    flush();
    kept_close();
    remove(nx2_log_at("running"));
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    extern void nx2_recover_end(u32 how);
    nx2_recover_end(1);
#endif
}

// (callable from a thread of the game's: only system calls here)
void nx2_exit(void) {
    quit = 1;
    for (int k = 0; k < 100 && !written; k++) svcSleepThread(20000000);
    svcExitProcess();
    for (;;) {
    }
}
