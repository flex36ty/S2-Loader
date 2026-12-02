// SPDX-License-Identifier: MIT
// What a game asks of the console, recorded (the launcher's "API report" setting of the game): each function of the SDK's and of NVN's it calls,
// how often and with what; each system call; each request to a service with how it was answered; and all of them in order, the last of them
// kept on the card. <folder>/api-report.txt (what is counted, written anew every fifteen seconds), api-trace.bin (the calls in order) and
// api-ipc.bin (the first request of each kind, and its answer): tools/apireport.py reads them. The game is slower with it.
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP) && !defined(NX2_LAUNCHER)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "nx2.h"

// (nothing of the C library's is used where the game's threads come: what it keeps for a thread is the game's SDK's there)
enum { API_MOST = 4096, COMBOS = 24, RECORDS = 1 << 18, RECORDS_ON_CARD = 1 << 20, SERVICES = 512 };
typedef struct {
    u64 args;  // (what the second to the fourth were, each in 21 bits: API_OTHER, one that isn't a small number)
    u32 n;
} Combo;
typedef struct {
    void *real;
    const char *name, *module;
    u64 last[4];
    u32 n, kind, combos_more;  // (kind: 0 counted, 1 in the trace as well)
    Combo combos[COMBOS];
} Api;
typedef struct {
    u64 tick;
    u32 what, thread;  // (what: a function's number; 0x10000 | a system call's; 0x20000 a service's; 0x30000 a picture)
    u64 a[4];
} Record;
typedef struct {
    u32 state, cmd, type, n, failed, rc, result, slowest, said;
    char name[28];
    u8 asked[256], answer[256];
} ApiService;
#define API_OTHER 0x1FFFFFu
int nx2_api_on;
static Api *apis;
static u32 api_count;
static Record *records;
static u64 records_in, records_lost;
static ApiService *services;
static u32 svc_n[0xC0], pictures;

__attribute__((target("general-regs-only"), noinline)) static void record(u32 what, u64 a, u64 b, u64 c, u64 d) {
    Record *r = &records[__atomic_fetch_add(&records_in, 1, __ATOMIC_RELAXED) & (RECORDS - 1)];
    r->tick = armGetSystemTick(), r->what = what, r->thread = (u32)((u64)armGetTls() >> 9);
    r->a[0] = a, r->a[1] = b, r->a[2] = c, r->a[3] = d;
}
// --- combo begin
static u64 combo_of(const u64 *x) {
    u64 all = 0;
    for (u32 k = 1; k < 4; k++) {
        const u64 v = x[k];
        all = all << 21 | (v < API_OTHER ? v : API_OTHER);
    }
    return all + 1;  // (0: nothing there)
}
__attribute__((target("general-regs-only"), noinline)) static void combo_count(Api *e, u64 args) {
    u32 at = (u32)(args * 0x9E3779B97F4A7C15ull >> 59) % COMBOS;
    for (u32 k = 0; k < COMBOS; k++, at = (at + 1) % COMBOS) {
        u64 was = __atomic_load_n(&e->combos[at].args, __ATOMIC_RELAXED);
        if (!was) __atomic_compare_exchange_n(&e->combos[at].args, &was, args, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED), was = __atomic_load_n(&e->combos[at].args, __ATOMIC_RELAXED);
        if (was == args) {
            __atomic_add_fetch(&e->combos[at].n, 1, __ATOMIC_RELAXED);
            return;
        }
    }
    __atomic_add_fetch(&e->combos_more, 1, __ATOMIC_RELAXED);
}
// --- combo end
__attribute__((target("general-regs-only"), used)) void *nx2_api_called(const u64 *x, u32 k) {
    Api *e = &apis[k];
    __atomic_add_fetch(&e->n, 1, __ATOMIC_RELAXED);
    if (e->kind) {
        e->last[0] = x[0], e->last[1] = x[1], e->last[2] = x[2], e->last[3] = x[3];
        combo_count(e, combo_of(x));
        record(k, x[0], x[1], x[2], x[3]);
    }
    return e->real;
}
// (the registers a function is called with are given it as they came, and it returns to its caller, not to here)
extern u8 nx2_api_thunks[];
__asm__(".text\n.balign 16\nnx2_api_common:\n    sub sp, sp, #80\n    stp x0, x1, [sp, #0]\n    stp x2, x3, [sp, #16]\n    stp x4, x5, [sp, #32]\n    stp x6, x7, [sp, #48]\n"
        "    stp x8, x30, [sp, #64]\n    mov x0, sp\n    mov w1, w16\n    bl nx2_api_called\n    mov x16, x0\n"
        "    ldp x0, x1, [sp, #0]\n    ldp x2, x3, [sp, #16]\n    ldp x4, x5, [sp, #32]\n    ldp x6, x7, [sp, #48]\n    ldp x8, x30, [sp, #64]\n"
        "    add sp, sp, #80\n    br x16\n"
        ".global nx2_api_thunks\nnx2_api_thunks:\n.set nx2_a, 0\n.rept 4096\n    movz w16, #nx2_a\n    b nx2_api_common\n    .set nx2_a, nx2_a + 1\n.endr\n");
static int api_kind(const char *n) {
    return !strncmp(n, "_ZN2nn", 6) || !strncmp(n, "_ZNK2nn", 7) || !strncmp(n, "_ZN2nv", 6) || !strncmp(n, "nvn", 3) || !strncmp(n, "nn", 2) || !strncmp(n, "glslc", 5) || !strncmp(n, "curl", 4) || !strncmp(n, "_ZN5movie", 9);
}
void *nx2_api_wrap(const char *name, const char *module, void *real) {
    if (!nx2_api_on || !real || !name || !api_kind(name)) return real;
    // (what is called by the hundred thousand, and tells nothing)
    static const char *const left[] = {"mem", "str", "pthread_", "__cxa", "_Zn", "_Zd", "malloc", "free", "calloc", "realloc", "setjmp", "longjmp", "_setjmp", "_longjmp", "__", "_ZN2nn2os12GetSystemTick", "_ZN2nn2os18TryLock", "_ZN2nn2os9LockMutex", "_ZN2nn2os11UnlockMutex", "_ZN2nn2os11GetTlsValue", "_ZN2nn2os16GetCurrentThread"};
    if (api_kind(name) ? 0 : 1)
        for (u32 k = 0; k < sizeof left / sizeof *left; k++)
            if (!strncmp(name, left[k], strlen(left[k]))) return real;
    for (u32 k = 15; k < sizeof left / sizeof *left; k++)
        if (!strncmp(name, left[k], strlen(left[k]))) return real;
    const u32 n = __atomic_load_n(&api_count, __ATOMIC_ACQUIRE);
    for (u32 k = 0; k < n; k++)
        if (apis[k].real == real && !strcmp(apis[k].name, name)) return nx2_api_thunks + k * 8;
    const u32 k = __atomic_fetch_add(&api_count, 1, __ATOMIC_ACQ_REL);
    if (k >= API_MOST) {
        __atomic_fetch_sub(&api_count, 1, __ATOMIC_ACQ_REL);
        return real;
    }
    apis[k].name = name, apis[k].module = module, apis[k].kind = (u32)api_kind(name);
    __atomic_store_n(&apis[k].real, real, __ATOMIC_RELEASE);
    return nx2_api_thunks + k * 8;
}
void nx2_api_svc(const u64 *r, u32 n) {
    if (n >= 0xC0) return;
    __atomic_add_fetch(&svc_n[n], 1, __ATOMIC_RELAXED);
    if (n != 0x1A && n != 0x1B && n != 0x1C && n != 0x1D && n != 0x1E && n != 0x21 && n != 0x34 && n != 0x35) record(0x10000 | n, r[0], r[1], r[2], r[3]);
}
void nx2_api_ipc(const char *name, u32 type, u32 cmd, u32 rc, u32 result, u64 ticks, const u8 *asked, const u8 *answer) {
    u32 h = 2166136261u;
    for (u32 k = 0; name[k] && k < 27; k++) h = (h ^ (u8)name[k]) * 16777619u;
    h = (h ^ cmd) * 16777619u, h = (h ^ type) * 16777619u;
    const u32 us = (u32)(armTicksToNs(ticks) / 1000);
    u64 text = 0;
    for (u32 k = 0; name[k] && k < 8; k++) text |= (u64)(u8)name[k] << k * 8;
    record(0x20000, text, (u64)cmd << 32 | type, (u64)rc << 32 | result, us);
    for (u32 t = 0, at = h >> 23; t < SERVICES; t++, at = (at + 1) & (SERVICES - 1)) {
        ApiService *s = &services[at];
        u32 was = 0;
        if (__atomic_compare_exchange_n(&s->state, &was, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            for (u32 k = 0; name[k] && k < 27; k++) s->name[k] = name[k];
            s->cmd = cmd, s->type = type;
            memcpy(s->asked, asked, 256), memcpy(s->answer, answer, 256);
            __atomic_store_n(&s->state, 2, __ATOMIC_RELEASE);
        } else if (was == 1) return;  // (another thread is just making it)
        u32 k = 0;
        while (k < 27 && s->name[k] && s->name[k] == name[k]) k++;
        if (s->cmd != cmd || s->type != type || (k < 27 && s->name[k] != name[k])) continue;
        __atomic_add_fetch(&s->n, 1, __ATOMIC_RELAXED);
        if (rc || result) {
            s->rc = rc, s->result = result;
            // (of one that fails, the first that failed is kept)
            if (!__atomic_fetch_add(&s->failed, 1, __ATOMIC_RELAXED)) memcpy(s->asked, asked, 256), memcpy(s->answer, answer, 256);
        }
        if (us > s->slowest) s->slowest = us;
        return;
    }
}
void nx2_api_picture(u32 n) {
    if (!nx2_api_on) return;
    pictures = n;
    record(0x30000, n, 0, 0, 0);
}
extern u32 nx2_nvn_absent(u32 k, const char **name, u32 *calls) __attribute__((weak));
static void report(void) {
    FILE *f = fopen(nx2_log_at("api-report.new"), "wb");
    if (!f) return;
    static char room[65536];
    setvbuf(f, room, _IOFBF, sizeof room);
    const u32 n = __atomic_load_n(&api_count, __ATOMIC_ACQUIRE);
    fprintf(f, "nx2 api report 1\npictures\t%u\nrecords\t%llu\tnot kept\t%llu\tfrequency\t%llu\n", (unsigned)pictures, (unsigned long long)records_in, (unsigned long long)records_lost, (unsigned long long)armGetSystemTickFreq());
    if (nx2_nvn_absent) {
        const char *name;
        u32 calls;
        for (u32 k = 0; nx2_nvn_absent(k, &name, &calls); k++) fprintf(f, "absent\t%s\t%u\n", name, (unsigned)calls);
    }
    for (u32 k = 0; k < n && k < API_MOST; k++) {
        const Api *e = &apis[k];
        if (!e->name || !e->real) continue;
        fprintf(f, "call\t%u\t%s\t%s\t%u\t%llx,%llx,%llx,%llx\t%u\t", (unsigned)k, e->name, e->module, (unsigned)e->n, (unsigned long long)e->last[0], (unsigned long long)e->last[1], (unsigned long long)e->last[2], (unsigned long long)e->last[3], (unsigned)e->combos_more);
        for (u32 c = 0; c < COMBOS; c++)
            if (e->combos[c].args) fprintf(f, "%llx:%u ", (unsigned long long)(e->combos[c].args - 1), (unsigned)e->combos[c].n);
        fputc('\n', f);
    }
    for (u32 k = 0; k < 0xC0; k++)
        if (svc_n[k]) fprintf(f, "svc\t%x\t%u\n", (unsigned)k, (unsigned)svc_n[k]);
    for (u32 k = 0; k < SERVICES; k++) {
        const ApiService *s = &services[k];
        if (__atomic_load_n(&s->state, __ATOMIC_ACQUIRE) != 2) continue;
        fprintf(f, "ipc\t%u\t%s\t%u\t%d\t%u\t%u\t%x\t%x\t%u\n", (unsigned)k, s->name, (unsigned)s->type, (int)s->cmd, (unsigned)s->n, (unsigned)s->failed, (unsigned)s->rc, (unsigned)s->result, (unsigned)s->slowest);
    }
    fputs("end\n", f);
    const int good = !ferror(f);
    if (fclose(f) || !good) return;
    remove(nx2_log_at("api-report.txt"));
    rename(nx2_log_at("api-report.new"), nx2_log_at("api-report.txt"));
    f = fopen(nx2_log_at("api-ipc.bin"), "wb");
    if (f) {
        for (u32 k = 0; k < SERVICES; k++)
            if (__atomic_load_n(&services[k].state, __ATOMIC_ACQUIRE) == 2) fwrite(&k, 4, 1, f), fwrite(services[k].asked, 512, 1, f);
        fclose(f);
    }
}
static Thread api_thread;
static void api_main(void *unused) {
    (void)unused;
    remove(nx2_log_at("api-report.prev.txt")), rename(nx2_log_at("api-report.txt"), nx2_log_at("api-report.prev.txt"));
    FsFileSystem *card = fsdevGetDeviceFileSystem("sdmc");
    static char path[FS_MAX_PATH];
    const char *from = nx2_log_at("api-trace.bin");
    for (const char *c = from; *c; c++)
        if (*c == ':') { from = c + 1; break; }
    for (u32 k = 0; from[k] && k < sizeof path - 1; k++) path[k] = from[k];
    FsFile f;
    remove(nx2_log_at("api-trace.bin"));
    const int open = card && R_SUCCEEDED(fsFsCreateFile(card, path, 512 + (s64)RECORDS_ON_CARD * sizeof(Record), 0)) && R_SUCCEEDED(fsFsOpenFile(card, path, FsOpenMode_Write, &f));
    static u64 head[8] __attribute__((aligned(16)));
    head[0] = 0x3145434152544150ull, head[2] = RECORDS_ON_CARD, head[3] = sizeof(Record);
    u64 done = 0, last = armGetSystemTick(), begun = last;
    int good = open;
    for (u32 turn = 0;; turn++) {
        const u64 in = __atomic_load_n(&records_in, __ATOMIC_ACQUIRE);
        if (in - done > RECORDS - 4096) records_lost += in - done - (RECORDS - 4096), done = in - (RECORDS - 4096);
        while (good && in - done >= 40) {
            u64 n = in - 32 - done;  // (the last may be half written yet)
            const u64 a = done % RECORDS, b = done % RECORDS_ON_CARD;
            if (n > RECORDS - a) n = RECORDS - a;
            if (n > RECORDS_ON_CARD - b) n = RECORDS_ON_CARD - b;
            if (n > 16384) n = 16384;
            if (R_FAILED(fsFileWrite(&f, (s64)(512 + b * sizeof(Record)), records + a, n * sizeof(Record), FsWriteOption_None))) good = 0;
            done += n;
            head[1] = done;
            if (good) fsFileWrite(&f, 0, head, sizeof head, FsWriteOption_Flush);
        }
        if (armTicksToNs(armGetSystemTick() - last) > (armTicksToNs(armGetSystemTick() - begun) < 20000000000ull ? 2000000000ull : 15000000000ull)) last = armGetSystemTick(), report();
        svcSleepThread(2000000);
    }
}
void nx2_api_start(void) {
    apis = calloc(API_MOST, sizeof *apis), records = calloc(RECORDS, sizeof *records), services = calloc(SERVICES, sizeof *services);
    if (!apis || !records || !services) {
        nx2_log("[api] no memory for the API report: it is off\n");
        return;
    }
    nx2_api_on = 1;
    nx2_log("[api] the API report is on (the launcher's setting of the game): <folder>/api-report.txt, api-trace.bin, api-ipc.bin; the game is slower with it\n");
    if (R_SUCCEEDED(threadCreate(&api_thread, api_main, NULL, NULL, 0x20000, 0x2B, 4)) || R_SUCCEEDED(threadCreate(&api_thread, api_main, NULL, NULL, 0x20000, 0x2B, -2))) threadStart(&api_thread);
}
#endif
