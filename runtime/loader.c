// The loader: what rtld, the console's first module, does for a game, done for modules that are part of this program.
//   1. each module's relocations (its dynamic section's RELA, JMPREL and RELR tables), a module address becoming a pointer through
//      nx2_host, since a module's data is no longer after its code;
//   2. symbols between modules (main's imports from sdk), first definition in load order;
//   3. rtld's record of each module (ModuleObject), linked in a list the SDK walks (nn::ro, the unwinder);
//   4. the start: the functions rtld calls by name, in its order, ending in nnMain.
// Written from the open reimplementation of rtld's behaviour (oss-rtld); the ModuleObject's layout is the part most likely to differ
// between SDK versions.
#include <switch.h>

#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

#include "nx2.h"
#ifdef NX2_BUILT_NUP
#include "nupbuilt.h"
#endif
#ifdef NX2_NUP
#include "nuploader.h"
#endif

typedef struct {
    s64 tag;
    u64 val;
} Dyn;
typedef struct {
    u32 name;
    u8 info, other;
    u16 shndx;
    u64 value, size;
} Sym;
typedef struct {
    u64 offset, info;
    s64 addend;
} Rela;

// (libounce's headers have these names as macros since it loads shared libraries itself, 20261123: this file's own are kept)
#undef DT_PLTRELSZ
#undef DT_HASH
#undef DT_STRTAB
#undef DT_SYMTAB
#undef DT_RELA
#undef DT_RELASZ
#undef DT_STRSZ
#undef DT_INIT
#undef DT_FINI
#undef DT_REL
#undef DT_RELSZ
#undef DT_JMPREL
#undef DT_INIT_ARRAY
#undef DT_INIT_ARRAYSZ
#undef DT_RELRSZ
#undef DT_RELR
#undef DT_PLTGOT
#undef DT_RELACOUNT
enum { DT_PLTRELSZ = 2, DT_HASH = 4, DT_STRTAB = 5, DT_SYMTAB = 6, DT_RELA = 7, DT_RELASZ = 8, DT_STRSZ = 10, DT_INIT = 12, DT_FINI = 13,
       DT_REL = 17, DT_RELSZ = 18, DT_JMPREL = 23, DT_INIT_ARRAY = 25, DT_INIT_ARRAYSZ = 27, DT_RELRSZ = 35, DT_RELR = 36, DT_PLTGOT = 3,
       DT_RELACOUNT = 0x6ffffff9 };
enum { R_ABS64 = 257, R_GLOB_DAT = 1025, R_JUMP_SLOT = 1026, R_RELATIVE = 1027, R_TLSDESC = 1031 };

// rtld's record of a module (oss-rtld's ModuleObject), which the module reserves in its bss
typedef struct ModuleObject {
    struct ModuleObject *next, *prev;
    void *rela_or_rel_plt, *rela_or_rel;
    u8 *module_base;
    Dyn *dynamic;
    u64 is_rela;
    u64 rela_or_rel_plt_size;
    void (*dt_init)(void);
    void (*dt_fini)(void);
    u32 *hash_bucket, *hash_chain;
    char *dynstr;
    Sym *dynsym;
    u64 dynstr_size;
    void **got;
    u64 rela_dyn_size, rel_dyn_size, rel_count, rela_count, hash_nchain_value, hash_nbucket_value;
    void *got_stub_ptr;
} ModuleObject;
static struct {
    ModuleObject *next, *prev;
} module_list;  // (a list head, as rtld's g_pAutoLoadList points at)

// The same record as a Switch 2 game's SDK has it (SDK 20: the module's first word is 1, tools/game2.py). Read from that SDK's own
// nn::ro::LoadModule, which fills one for each module it loads (A game's sdk+1567ac on; 2026-11-25): the
// module's base and its dynamic section are 8 bytes further on than in the record above, with a pointer more before them; whether
// the relocations are RELA is a bit of a byte of flags near the end, not a word of its own; the fields from the PLT's size to the
// GOT's stub are where they were; and after them are the module's name's place, a size, the SDK's number and the flags. With the
// older record, that SDK took the dynamic section for the base when it went over the game's modules as one of the game's own was
// unloaded (nn::ro::UnloadModule), and the game ended with a data abort.
typedef struct {
    ModuleObject *next, *prev;                    // 0x00
    void *rela_plt, *rela, *rel;                  // 0x10
    u8 *module_base;                              // 0x28
    Dyn *dynamic;                                 // 0x30
    u64 rela_plt_size;                            // 0x38
    void (*dt_init)(void);                        // 0x40
    void (*dt_fini)(void);                        // 0x48
    void *hash_bucket;                            // 0x50  (SysV: the buckets; GNU: the bloom filter)
    u64 hash_chain;                               // 0x58  (SysV: the chains' address; GNU: the bloom filter's size, 32 bits)
    char *dynstr;                                 // 0x60
    Sym *dynsym;                                  // 0x68
    u64 dynstr_size;                              // 0x70
    void **got;                                   // 0x78
    u64 rela_dyn_size, rel_dyn_size, rel_count, rela_count;  // 0x80
    u64 hash_nchain;                              // 0xA0  (GNU: the bloom filter's shift)
    u64 hash_nbucket;                             // 0xA8  (GNU: the hash table's address)
    u64 soname;                                   // 0xB0
    u64 size;                                     // 0xB8
    u8 sdk, pad[2], flags;                        // 0xC0: 20; 0xC3: 1 bound as called, 2 RELA, 4 bound at load, 16 a GNU hash table
    u32 pad2;
    u64 stub;                                     // 0xC8
} ModuleObject20;

// ---------------------------------------------------------------- symbols
typedef struct {
    const char *name;
    void *addr;
} Entry;
static Entry *table;
static bool inits_one_by_one;  // (<folder>/inits: call_initializers)
static u32 table_mask;

static u32 hash_of(const char *s) {
    u32 h = 2166136261u;
    for (; *s; s++) h = (h ^ (u8)*s) * 16777619u;
    return h;
}
static const Sym *sym_at(const Nx2Module *m, u64 i) { return (const Sym *)nx2_host(m, m->dynsym) + i; }
static const char *name_of(const Nx2Module *m, const Sym *s) { return (const char *)nx2_host(m, m->dynstr) + s->name; }

static void build_table(void) {
    u64 total = 0;
    for (unsigned k = 0; k < nx2_module_count; k++) total += nx2_modules[k].nsyms;
    u32 size = 1024;
    while (size < total + total / 4) size <<= 1;  // (no larger than it must be: the memory is the game's; main.c)
    table = calloc(size, sizeof *table);
    table_mask = size - 1;
    u64 defined = 0;
    for (unsigned k = 0; k < nx2_module_count; k++) {
        const Nx2Module *m = &nx2_modules[k];
        for (u64 i = 1; i < m->nsyms; i++) {
            const Sym *s = sym_at(m, i);
            if (!s->shndx || (s->info >> 4) == 0) continue;  // undefined here, or local
            const char *name = name_of(m, s);
            u32 h = hash_of(name) & table_mask;
            while (table[h].name && strcmp(table[h].name, name)) h = (h + 1) & table_mask;
            if (table[h].name) continue;  // an earlier module has it
            table[h].name = name;
            table[h].addr = nx2_host(m, s->value);
            defined++;
        }
    }
    nx2_log("[load] %u symbols defined in %u modules\n", defined, (u64)nx2_module_count);
}

void *nx2_symbol(const char *name) {
    for (u32 h = hash_of(name) & table_mask; table[h].name; h = (h + 1) & table_mask)
        if (!strcmp(table[h].name, name)) return table[h].addr;
    return NULL;
}

// A variable of rtld's the SDK points at, set in every module that has the pointer, not only the first: a game with two copies of
// the SDK (Luigi's Mansion 3: subsdk0 "nnSdkEn" beside sdk "nnSdk", 22 bytes apart) had its second's left null, and that copy's
// nn::ro read address 0 among its initializers (data abort, 2168-0002; log, 2026-11-27). Says how many had it.
static unsigned set_in_every(const char *name, void *value) {
    unsigned set = 0;
    for (unsigned k = 0; k < nx2_module_count; k++) {
        const Nx2Module *m = &nx2_modules[k];
        for (u64 i = 1; i < m->nsyms; i++) {
            const Sym *sym = sym_at(m, i);
            if (!sym->shndx || (sym->info >> 4) == 0 || strcmp(name_of(m, sym), name)) continue;
            *(void **)nx2_host(m, sym->value) = value;
            set++;
            break;
        }
    }
    if (set > 1) nx2_log("[load] %s: set in %u modules (more than one has the SDK)\n", name, (u64)set);
    return set;
}

int nx2_where(u64 host, const char **module, u64 *offset) {
#ifdef __SWITCH2__
    host &= (1ull << 39) - 1;  // (a Switch 2 game signs its return addresses: the high bits are the signature)
#endif
    for (unsigned k = 0; k < nx2_module_count; k++) {
        const Nx2Module *m = &nx2_modules[k];
        if (host >= (u64)m->text && host < (u64)m->text + m->data_off) {
            *module = m->name, *offset = host - (u64)m->text;
            return 1;
        }
        if (host >= (u64)m->data && host < (u64)m->data + (m->end - m->data_off)) {
            *module = m->name, *offset = host - (u64)m->data + m->data_off;
            return 1;
        }
    }
    return 0;
}

// a symbol no module has, called: said, and the game ends
static void unresolved(void) {
    nx2_log("[load] the game called a function no module defines (returning to %p)\n", (u64)__builtin_return_address(0));
    nx2_crash("the game called a function that none of its modules has (the log's lines \"no module defines\" name what was missing)");
    nx2_exit();
}

#ifdef NX2_BUILT_NUP
// An unsupported descriptor can sit unused for the entire game. If it is called,
// record the descriptor and call site before ending the port.
static void tls_descriptor_unavailable(const u64 *descriptor) {
    const char *owner = "?", *caller = "?";
    u64 offset = (u64)descriptor, call = (u64)__builtin_return_address(0) - 4;
    nx2_where(offset, &owner, &offset);
    nx2_where(call, &caller, &call);
    nx2_log("[load] unsupported TLS descriptor %s+%x called from %s+%x\n", owner, offset, caller, call);
    nx2_crash("the game called an unsupported thread-local storage descriptor");
    nx2_exit();
}
#endif

// ---------------------------------------------------------------- calls between modules, in the log
// Each PLT slot of the game's own modules (not the SDK's: its calls to itself are too many) goes through a small piece of code
// (svc_entry.s) that says here which slot it was. From nnMain on, a slot's first call is logged, with where it was called from: when
// the game ends without a word (a fault ends the program at once on a Switch 2), the last of these lines says how far it got.
#define PLT_MAX 8192
extern const u32 nx2_plt_pool[];
static struct {
    void *target;
    const char *name;
    u32 calls;
} plt[PLT_MAX];
static u32 plt_count;
static int plt_on;
static int plt_budget = 4000;
#ifdef NX2_BUILT_NUP
static u64 (*manual_lookup)(const void *source, const char *name);
static bool loaded_runtime_module;
static const void *main_thread_tls;

bool nx2_trace_main_wait(const void *thread_tls) {
    return thread_tls == main_thread_tls && __atomic_load_n(&loaded_runtime_module, __ATOMIC_ACQUIRE);
}
#endif

char nx2_trace[96];
// <folder>/slow: the calls of functions whose name has the file's text in it each wait a little first, one thread at a time (with
// "!" first: the calls of every other function). For a game that ends at no fixed place when it runs at its own speed and doesn't
// when every call is logged: which calls have to be kept apart.
char nx2_slow[64];
static u32 slow_lock;
int nx2_trace_on;  // 0: off; 1: waiting for the function named; 2: every call is logged
static int trace_budget = 30000;
int nx2_net_on;  // (netwatch.c: a computer is being told; every call between modules is put in the ring it sends)
void *nx2_plt_called(u32 i, u64 from) {
    if (plt[i].target == (void *)unresolved) {
        const char *name = plt[i].name;
#ifdef NX2_BUILT_NUP
        if (__atomic_load_n(&loaded_runtime_module, __ATOMIC_ACQUIRE) && manual_lookup) {
            const u64 address = manual_lookup(NULL, name);
            if (address) {
                nx2_log("[load] %s resolved in a dynamically loaded module\n", name);
                return (void *)address;
            }
        }
#endif
        const char *module = "?";
        u64 offset = from;
        nx2_where(from, &module, &offset);
        nx2_log("[load] unresolved import %s called from %s+%x\n", name, module, offset - 4);
        return (void *)unresolved;
    }
#ifdef __SWITCH2__  // (the ring is the Switch 2 port's: nvnwatch.c)
    if (nx2_net_on) {
        const u32 at = __atomic_fetch_add(&nx2_nvn_ring_in, 1, __ATOMIC_RELAXED) % NX2_NVN_RING;
        u64 tls;
        __asm__("mrs %0, tpidrro_el0" : "=r"(tls));
        nx2_nvn_ring[at] = (struct nx2_nvn_mark){.thread = tls, .a = from, .b = (u64)plt[i].target, .r = 0, .call = i, .what = 0xFFFF, .phase = 2};
    }
#endif
    if (nx2_trace_on && plt_on) {
        if (nx2_trace_on == 1 && strstr(plt[i].name, nx2_trace)) nx2_trace_on = 2;
        if (nx2_trace_on == 2 && __atomic_fetch_sub(&trace_budget, 1, __ATOMIC_RELAXED) > 0) {
            const char *module = "?";
            u64 off = from;
            nx2_where(from, &module, &off);
            nx2_log("[t] %s, from %s+%x\n", plt[i].name, module, off - 4);
        }
    }
    if (nx2_slow[0] && plt_on) {
        const int not = nx2_slow[0] == '!';
        if ((strstr(plt[i].name, nx2_slow + not) != NULL) != not) {
            while (__atomic_exchange_n(&slow_lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);
            svcSleepThread(100000);
            __atomic_store_n(&slow_lock, 0, __ATOMIC_RELEASE);
        }
    }
    if (plt_on && __atomic_fetch_add(&plt[i].calls, 1, __ATOMIC_RELAXED) < 1 && __atomic_fetch_sub(&plt_budget, 1, __ATOMIC_RELAXED) > 0) {
        const char *module = "?";
        u64 off = from;
        nx2_where(from, &module, &off);
        nx2_log("[call] %s, from %s+%x\n", plt[i].name, module, off - 4);
    }
    return plt[i].target;
}
static u64 plt_slot(const Nx2Module *m, const char *name, void *target) {
#if defined(__SWITCH2__) && defined(NX2_BUILT_NUP)
    {  // (apireport.c: each function a module takes from another, counted)
        extern void *nx2_api_wrap(const char *name, const char *module, void *real);
        // (Not those of the SDK's as it is now: with them each run of Tears of the Kingdom's ended as it loaded, and which of them isn't to be
        // come between isn't known. NVN's, the system calls and the services are recorded.)
        if (0 && target != (void *)unresolved && strcmp(m->name, "sdk")) target = nx2_api_wrap(name, m->name, target);
    }
#endif
    if (plt_count >= PLT_MAX || (target != (void *)unresolved && (nx2_noplt || !strcmp(m->name, "sdk")))) return (u64)target;
    plt[plt_count].target = target, plt[plt_count].name = name;
    return (u64)(nx2_plt_pool + 2 * plt_count++);
}

// a function reached through a slot of its own, so that its first call is said in the log by name (nvn2.c's)
void *nx2_traced(const char *name, void *target) {
    if (plt_count >= PLT_MAX) return target;
    plt[plt_count].target = target, plt[plt_count].name = name;
    return (void *)(nx2_plt_pool + 2 * plt_count++);
}

// ---------------------------------------------------------------- relocations
static u32 bad_writes, missing;
static u32 overridden __attribute__((unused));
static u32 bound_elsewhere __attribute__((unused));  // (names a module defines, bound to an earlier module's: apply_rela)

#ifdef NX2_BUILT_NUP
static const char graphics_init_symbol[] = "_ZN2nv18InitializeGraphicsEPvm";
static void (*sdk_initialize_graphics)(void *, u64);
static void *runtime_graphics_init, *runtime_nvn_bootstrap;
static Result (*sdk_load_module)(void *, const void *, void *, u64, int);
static Result (*sdk_load_module_extended)(void *, const void *, void *, u64, int, bool);

static void initialize_graphics(void *memory, u64 size) {
    nx2_log("[graphics] SDK initialization with %u KiB of transfer memory\n", size >> 10);
    nx2_graphics_trace(true);
    sdk_initialize_graphics(memory, size);
    nx2_graphics_trace(false);
    nx2_log("[graphics] SDK initialization returned\n");
}

static Result report_module_load(Result result) {
    if (R_SUCCEEDED(result)) __atomic_store_n(&loaded_runtime_module, true, __ATOMIC_RELEASE);
    nx2_log("[ro] SDK LoadModule returned %x\n", (u64)result);
    return result;
}

static Result load_module(void *module, const void *image, void *bss, u64 size, int mode) {
    return report_module_load(sdk_load_module(module, image, bss, size, mode));
}

static Result load_module_extended(void *module, const void *image, void *bss, u64 size, int mode, bool local) {
    return report_module_load(sdk_load_module_extended(module, image, bss, size, mode, local));
}

static void *sdk_startup_override(const char *name, void *target) {
    if (!strcmp(name, graphics_init_symbol)) {
        // The Switch 1 compatibility layer starts graphics through its own
        // NVN bootstrap or EGL. The game's SDK would open the legacy driver.
        if (NX2_SWITCH1_CODE) return nx2_override(name);
        if (!target) return NULL;
        sdk_initialize_graphics = target;
        return initialize_graphics;
    }
    if (!target) return NULL;
    if (!strcmp(name, "_ZN2nn2ro10LoadModuleEPNS0_6ModuleEPKvPvmi")) {
        sdk_load_module = target;
        return load_module;
    }
    if (!strcmp(name, "_ZN2nn2ro10LoadModuleEPNS0_6ModuleEPKvPvmib")) {
        sdk_load_module_extended = target;
        return load_module_extended;
    }
    return NULL;
}

static Result (*mkw_allocate)(void **address, u64 size);
static Result (*mkw_set_heap)(u64 size);
static u64 (*mkw_get_heap)(void);

static Result mkw_startup_allocate(void **address, u64 size) {
    if ((size >> 20) != 7206) return mkw_allocate(address, size);

    // Mario Kart World starts with a 6300 MiB SDK heap, then asks its heap manager for one 7206 MiB block.
    // Grow through the SDK so it adds the new region to its free list as well as resizing the kernel heap.
    const u64 target = 7280ull << 20;
    const u64 before = mkw_get_heap();
    if (before < target) {
        nx2_log("[heap] Mario Kart startup: growing SDK heap from %u to %u MiB\n", before >> 20, target >> 20);
        const Result changed = mkw_set_heap(target);
        const u64 actual = mkw_get_heap();
        nx2_log("[heap] Mario Kart SDK resize result %x, heap %u MiB\n", (u64)changed, actual >> 20);
        if (R_FAILED(changed) || actual < size) {
            *address = NULL;
            return R_FAILED(changed) ? changed : 0x1003;
        }
    }
    const Result result = mkw_allocate(address, size);
    nx2_log("[heap] Mario Kart startup allocation of %u MiB returned %x\n", size >> 20, (u64)result);
    return result;
}

static void *mkw_startup_override(const Nx2Module *module, const char *name, void *target) {
    if (nx2_built_config.title_id != NX2_MKW_TITLE_ID || strcmp(module->name, "main") || !target ||
        strcmp(name, "_ZN2nn2os19AllocateMemoryBlockEPmm")) return NULL;
    mkw_set_heap = (Result (*)(u64))nx2_symbol("_ZN2nn2os17SetMemoryHeapSizeEm");
    mkw_get_heap = (u64 (*)(void))nx2_symbol("_ZN2nn2os17GetMemoryHeapSizeEv");
    if (!mkw_set_heap || !mkw_get_heap) return NULL;
    mkw_allocate = (Result (*)(void **, u64))target;
    return mkw_startup_allocate;
}

// The SDK's sized delete delegates to its unsized delete through the PLT. Bind both sides of
// each allocation family to the game so an SDK deallocation can handle a game-owned pointer.
static void *mkw_sdk_allocator(const Nx2Module *module, const char *name) {
    if (nx2_built_config.title_id != NX2_MKW_TITLE_ID || strcmp(module->name, "sdk") || strncmp(name, "_Z", 2))
        return NULL;
    static const char *const operators[] = {
        "_Znwm", "_Znam", "_ZdlPv", "_ZdaPv",
        "_ZnwmRKSt9nothrow_t", "_ZnamRKSt9nothrow_t", "_ZdlPvRKSt9nothrow_t",
        "_ZnwmSt11align_val_t", "_ZnamSt11align_val_t", "_ZdlPvSt11align_val_t", "_ZdaPvSt11align_val_t",
    };
    static void *targets[sizeof operators / sizeof operators[0]];
    static bool checked, available;
    if (!checked) {
        checked = true;
        if (!nx2_module_count || strcmp(nx2_modules[0].name, "main")) return NULL;
        const Nx2Module *main = &nx2_modules[0];
        for (unsigned i = 0; i < sizeof operators / sizeof operators[0]; i++) {
            targets[i] = nx2_symbol(operators[i]);
            const u64 address = (u64)targets[i], begin = (u64)main->text;
            if (!address || address < begin || address - begin >= main->data_off) return NULL;
        }
        available = true;
    }
    if (available) {
        for (unsigned i = 0; i < sizeof operators / sizeof operators[0]; i++)
            if (!strcmp(name, operators[i])) return targets[i];
    }
    return NULL;
}
#endif

static u64 *slot(const Nx2Module *m, u64 off) {
    if (off < m->data_off || off + 8 > m->end) {  // in the code or the read-only data, which this program can't write
        if (bad_writes++ < 8) nx2_log("[load] %s: a relocation at %x is outside the data: left as it was\n", m->name, off);
        return NULL;
    }
    return (u64 *)nx2_host(m, off);
}

static void apply_rela(const Nx2Module *m, const Rela *r, u64 count) {
    for (u64 i = 0; i < count; i++, r++) {
        u64 *p = slot(m, r->offset);
        if (!p) continue;
        const u32 type = (u32)r->info, symi = (u32)(r->info >> 32);
        if (type == R_RELATIVE) {
            *p = (u64)nx2_host(m, (u64)r->addend);
        } else if (type == R_ABS64 || type == R_GLOB_DAT || type == R_JUMP_SLOT) {
            const Sym *s = sym_at(m, symi);
            const char *name = name_of(m, s);
            void *v = s->shndx ? (void *)nx2_host(m, s->value) : nx2_symbol(name);
#ifdef NX2_BUILT_NUP
            // rtld's own rule (ModuleObject::TryResolveSymbol): a name of plain visibility is looked for in every module, the
            // first loaded first, and a module's own definition of it is not preferred; only a name of protected or hidden
            // visibility is the module's own. A Switch game with a second copy of the SDK before the SDK (Luigi's Mansion 3:
            // subsdk0 "nnSdkEn") has, on a Switch, every call of the SDK's go to the copy; bound to itself here, the SDK ran
            // beside its copy, never started, and the game ended in its initializers (log, 2026-11-27). The same rule is what
            // gives a game's own malloc and operator new to its SDK.
            if (s->shndx && NX2_SWITCH1_CODE && !(s->other & 3) && (s->info >> 4)) {
                void *first = nx2_symbol(name);
                if (first && first != v) v = first, bound_elsewhere++;
            }
            if (s->shndx && type == R_JUMP_SLOT) {
                void *allocator = mkw_sdk_allocator(m, name);
                if (allocator) {
                    v = allocator;
                    nx2_log("[load] sdk %s bound to the game's allocator\n", name);
                }
            }
#endif
#ifdef __SWITCH2__
            if (!s->shndx) {  // an import the port answers itself (gl2.c)
                void *mine = NULL;
#ifdef NX2_BUILT_NUP
                mine = type == R_JUMP_SLOT ? sdk_startup_override(name, v) : NULL;
                if (!mine) mine = mkw_startup_override(m, name, v);
#endif
                if (!mine) mine = nx2_override(name);
                if (mine) v = mine, overridden++;
            } else if (!strncmp(name, "_ZN5movie", 9) || !strncmp(name, "_ZN2nn4diag6detail21GetProcessName", 34) || !strncmp(name, "_ZN7android10MediaCodec12CreateByType", 37)) {
                // (and a few a module calls of its own: the video player's start, the process's name)
                void *mine = nx2_override(name);
                if (mine) v = mine, overridden++;
            }
#endif
            if (!v && s->shndx == 0) v = nx2_symbol(name);
            if (!v) {
                const int weak = (s->info >> 4) == 2;
                if (!weak && missing++ < 40) nx2_log("[load] %s: no module defines %s\n", m->name, name);
                *p = !weak && type == R_JUMP_SLOT ? plt_slot(m, name, unresolved) : 0;
                continue;
            }
            *p = type == R_JUMP_SLOT ? plt_slot(m, name, v) : (u64)v + (u64)r->addend;
        } else if (type) {
#ifdef NX2_BUILT_NUP
            if (type == R_TLSDESC && !(r->offset & 7) && m->end - r->offset >= 16 && !p[0] && !p[1])
                p[0] = (u64)tls_descriptor_unavailable;
#endif
            if (bad_writes++ < 8)
                nx2_log("[load] %s: unhandled relocation %u at %x (symbol %u, addend %x)\n", m->name,
                        (u64)type, r->offset, (u64)symi, (u64)r->addend);
        }
    }
}

// DT_RELR: packed relative relocations. An even word is an address to relocate; an odd one is a bitmap for the 63 words after the last.
static void apply_relr(const Nx2Module *m, const u64 *e, u64 count) {
    u64 where = 0;
    for (u64 i = 0; i < count; i++) {
        const u64 v = e[i];
        if (!(v & 1)) {
            u64 *p = slot(m, v);
            if (p) *p = (u64)nx2_host(m, *p);
            where = v + 8;
        } else {
            for (u64 bits = v >> 1, k = 0; bits; bits >>= 1, k++)
                if (bits & 1) {
                    u64 *p = slot(m, where + k * 8);
                    if (p) *p = (u64)nx2_host(m, *p);
                }
            where += 63 * 8;
        }
    }
}

typedef void (*Fn)(void);
static struct {
    Fn *array;
    u64 count;
    Fn init;
} inits[16];

static void relocate(unsigned k) {
    const Nx2Module *m = &nx2_modules[k];
    if (memcmp(nx2_host(m, m->mod0), "MOD0", 4)) {
        nx2_log("[load] %s: no MOD0 header where the tool said\n", m->name);
        return;
    }
    u64 tag[40] = {0}, relacount = 0;
    for (const Dyn *d = (const Dyn *)nx2_host(m, m->dynamic); d->tag; d++) {
        if (d->tag >= 0 && d->tag < 40) tag[d->tag] = d->val;
        if (d->tag == DT_RELACOUNT) relacount = d->val;
    }
    if (tag[DT_RELR]) apply_relr(m, (const u64 *)nx2_host(m, tag[DT_RELR]), tag[DT_RELRSZ] / 8);
    if (tag[DT_RELA]) apply_rela(m, (const Rela *)nx2_host(m, tag[DT_RELA]), tag[DT_RELASZ] / sizeof(Rela));
    if (tag[DT_JMPREL]) apply_rela(m, (const Rela *)nx2_host(m, tag[DT_JMPREL]), tag[DT_PLTRELSZ] / sizeof(Rela));
    if (tag[DT_REL]) nx2_log("[load] %s: has REL relocations (%x bytes), which aren't handled\n", m->name, tag[DT_RELSZ]);
    if (k < 16) {
        inits[k].init = tag[DT_INIT] ? (Fn)nx2_host(m, tag[DT_INIT]) : NULL;
        inits[k].array = tag[DT_INIT_ARRAY] ? (Fn *)nx2_host(m, tag[DT_INIT_ARRAY]) : NULL;
        inits[k].count = tag[DT_INIT_ARRAYSZ] / 8;
    }
    // rtld's record, in the module's bss, on the list
    if (*(const u32 *)nx2_host(m, 0) == 1 && m->module_object >= m->data_off && m->module_object + sizeof(ModuleObject20) <= m->end) {
        // (a Switch 2 game's module: the record as its SDK has it)
        ModuleObject20 *o = (ModuleObject20 *)nx2_host(m, m->module_object);
        memset(o, 0, sizeof *o);
        o->module_base = m->text;
        o->dynamic = (Dyn *)nx2_host(m, m->dynamic);
        // The relocations are said to be none for a module that was relinked: the SDK goes over them with the base and each one's
        // offset (to take back what a module being unloaded had given), and a relinked module's data is not at that distance from
        // its code. They were all seen to here, at load, and none is ever bound to a module loaded later.
        if (nx2_images[k].image) {
            o->rela = tag[DT_RELA] ? nx2_host(m, tag[DT_RELA]) : NULL;
            o->rela_dyn_size = tag[DT_RELASZ];
            o->rela_count = relacount;
            o->rela_plt = tag[DT_JMPREL] ? nx2_host(m, tag[DT_JMPREL]) : NULL;
            o->rela_plt_size = tag[DT_PLTRELSZ];
        }
        o->dt_init = inits[k < 16 ? k : 0].init;
        o->dt_fini = tag[DT_FINI] ? (Fn)nx2_host(m, tag[DT_FINI]) : NULL;
        o->sdk = 20, o->flags = 2 | 4;
        u64 gnu = 0;
        for (const Dyn *d = (const Dyn *)nx2_host(m, m->dynamic); d->tag; d++)
            if (d->tag == 0x6ffffef5) gnu = d->val;  // DT_GNU_HASH
        if (gnu) {
            const u32 *h = (const u32 *)nx2_host(m, gnu);
            o->hash_bucket = (void *)(h + 4), o->hash_chain = h[2], o->hash_nchain = h[3], o->hash_nbucket = (u64)h;
            o->flags |= 16;
        } else if (tag[DT_HASH]) {
            u32 *h = (u32 *)nx2_host(m, tag[DT_HASH]);
            o->hash_nbucket = h[0], o->hash_nchain = h[1];
            o->hash_bucket = h + 2, o->hash_chain = (u64)(h + 2 + h[0]);
        }
        o->dynstr = (char *)nx2_host(m, m->dynstr);
        o->dynstr_size = m->dynstr_size;
        o->dynsym = (Sym *)nx2_host(m, m->dynsym);
        o->got = tag[DT_PLTGOT] ? (void **)nx2_host(m, tag[DT_PLTGOT]) : NULL;
        o->prev = module_list.prev;
        o->next = (ModuleObject *)&module_list;
        module_list.prev->next = (ModuleObject *)o;
        module_list.prev = (ModuleObject *)o;
    } else if (m->module_object >= m->data_off && m->module_object + sizeof(ModuleObject) <= m->end) {
        ModuleObject *o = (ModuleObject *)nx2_host(m, m->module_object);
        memset(o, 0, sizeof *o);
        o->module_base = m->text;
        o->dynamic = (Dyn *)nx2_host(m, m->dynamic);
        o->is_rela = 1;
        o->rela_or_rel = tag[DT_RELA] ? nx2_host(m, tag[DT_RELA]) : NULL;
        o->rela_dyn_size = tag[DT_RELASZ];
        o->rela_count = relacount;
        o->rela_or_rel_plt = tag[DT_JMPREL] ? nx2_host(m, tag[DT_JMPREL]) : NULL;
        o->rela_or_rel_plt_size = tag[DT_PLTRELSZ];
        o->dt_init = inits[k < 16 ? k : 0].init;
        o->dt_fini = tag[DT_FINI] ? (Fn)nx2_host(m, tag[DT_FINI]) : NULL;
        if (tag[DT_HASH]) {
            u32 *h = (u32 *)nx2_host(m, tag[DT_HASH]);
            o->hash_nbucket_value = h[0], o->hash_nchain_value = h[1];
            o->hash_bucket = h + 2, o->hash_chain = h + 2 + h[0];
        }
        o->dynstr = (char *)nx2_host(m, m->dynstr);
        o->dynstr_size = m->dynstr_size;
        o->dynsym = (Sym *)nx2_host(m, m->dynsym);
        o->got = tag[DT_PLTGOT] ? (void **)nx2_host(m, tag[DT_PLTGOT]) : NULL;
        o->prev = module_list.prev;
        o->next = (ModuleObject *)&module_list;
        module_list.prev->next = o;
        module_list.prev = o;
    }
    nx2_log("[load] %s: code at %p, data at %p; RELA %x, JMPREL %x, RELR %x bytes; %u initializers\n", m->name, (u64)m->text, (u64)m->data,
            tag[DT_RELASZ], tag[DT_PLTRELSZ], tag[DT_RELRSZ], (u64)(k < 16 ? inits[k].count : 0));
}

int nx2_map_modules(void);  // whole.c: the modules kept whole, mapped by the console's loader service

int nx2_load(void) {
#ifdef NX2_NUP
    // the game comes from the .nup on the card: its modules are mapped and relocated here (nuploader.c), and the loop below
    // walks them as it walks linked ones
    if (nx2_load_from_nup()) {
        nx2_log("[load] the game's modules couldn't be taken from the container (the lines that begin \"[nup]\" say why)\n");
        return -1;
    }
#endif
#ifdef __SWITCH2__
    nx2_ro_start();  // (memory for the modules a game loads as it runs, asked for now, on a thread of the host's; ro.c)
#endif
#ifdef NX2_BUILT_NUP
    if (!nx2_open_built_modules()) {
        nx2_close_built_modules();
        nx2_log("[load] the generated modules.bin is missing or invalid\n");
        return -1;
    }
#endif
    const int map_status = nx2_whole ? nx2_map_modules() : 0;
#ifdef NX2_BUILT_NUP
    nx2_close_built_modules();
#endif
    if (map_status) {
        nx2_log("[load] the modules couldn't be put in memory: the game isn't started\n");
        nx2_log_flush();
        return -1;
    }
    module_list.next = module_list.prev = (ModuleObject *)&module_list;
    build_table();
    for (unsigned k = 0; k < nx2_module_count; k++) relocate(k);
    // what rtld sets in the SDK when the SDK has it
    static const char *k_lists[] = {"_ZN2nn2ro6detail15g_pAutoLoadListE", "_ZN2nn2ro6detail17g_pManualLoadListE"};
    static struct {
        void *next, *prev;
    } manual;
    manual.next = manual.prev = &manual;
    set_in_every(k_lists[0], &module_list);
    set_in_every(k_lists[1], &manual);
    // The SDK's nn::ro, when a game starts it (to load modules of its own as it runs), puts its function for looking a name up in
    // those modules where rtld keeps one: at the place this pointer of the SDK's names, which rtld sets to a variable of its own.
    // Left null, the SDK wrote to address 0 in nn::ro::Initialize: a game ended there (data abort,
    // 2168-0002 in the console's report; sdk+156034, 2026-11-25).
#ifndef NX2_BUILT_NUP
    static void *manual_lookup;
#endif
    set_in_every("_ZN2nn2ro6detail36g_pLookupGlobalManualFunctionPointerE", &manual_lookup);
    // (and a flag of rtld's that the SDK reads through a pointer of the same kind as it puts a module in its list: left null, the
    // SDK read address 0 when the game's first module was in memory, sdk+156d28; the same game, the same day. The flag: nothing
    // said by the SDK about the names it binds.)
    static u8 ro_debug;
    set_in_every("_ZN2nn2ro6detail14g_pRoDebugFlagE", &ro_debug);
    {
        FILE *f = fopen(nx2_at("inits"), "rb");
        if (f) fclose(f), inits_one_by_one = true, nx2_log("[init] <folder>/inits is there: each initializer will be called here and named first\n");
    }
    if (bound_elsewhere) nx2_log("[load] %u names a module defines itself are bound to an earlier module's, as rtld binds them\n", (u64)bound_elsewhere);
    nx2_log("[load] done: %u relocations skipped, %u symbols missing\n", (u64)bad_writes, (u64)missing);
    return 0;
}

// rtld's call_initializator: every module's DT_INIT and its array, the last module first (the SDK before the game)
static void call_initializers(void) {
    // (<folder>/inits: each initializer called here, one at a time, each named and the log written out before it runs, in
    // place of a module's init function: for a game that ends among them with no word of which. A game with two copies of the
    // SDK ended in the second's init function, its fault unsaid; log, 2026-11-27. For finding one, not for playing.)
    // (looked for at load, not here: this runs on the game's thread, where the host's C library can't be used; looking here
    // ended two games at this point, svcBreak; log, 2026-11-27)
    const bool one_by_one = inits_one_by_one;
    for (int k = (int)(nx2_module_count < 16 ? nx2_module_count : 16) - 1; k >= 0; k--) {
        nx2_log("[init] %s: its init function, then %u initializers\n", nx2_modules[k].name, inits[k].count);
        if (one_by_one) {
            for (u64 i = 0; i < inits[k].count; i++)
                if (inits[k].array[i] && (u64)inits[k].array[i] != ~0ull) {
                    nx2_log("[init] %s %u, at %s+%x\n", nx2_modules[k].name, i, nx2_modules[k].name,
                            (u64)inits[k].array[i] - (u64)nx2_modules[k].text);
                    inits[k].array[i]();  // (the line is on the card first: nx2_log waits for the writer while the game runs)
                }
            continue;
        }
        // A module's init function (the SDK's crt's) sees to its own initializers: it hands them to the C library
        // (__nnmusl_init_dso) or, failing that, calls each. Called here as well they ran twice, which two games bore and one didn't:
        // an object of a game's put itself on a list a second time, and the walk to the list's end never
        // ended (main's initializer 11; log, 2026-11-22). So the list is this loader's only for a module with no init function.
        if (inits[k].init) {
            nx2_log("[init] %s: its init function sees to them\n", nx2_modules[k].name);
            inits[k].init();
            continue;
        }
        for (u64 i = 0; i < inits[k].count; i++)
            if (inits[k].array[i] && (u64)inits[k].array[i] != ~0ull) {
                nx2_log("[init] %s %u\n", nx2_modules[k].name, i);  // (one that doesn't return is the last named)
                inits[k].array[i]();
            }
    }
}

// A fault in the game (or in the port), written to the log before the system ends the program: where it was, what it touched, who
// called. libnx hands a fault here when the loader passes it on, on a stack of its own. Without this a crash leaves nothing in the
// log (A game on a Switch 2, ended somewhere after its first textures; 2026-11-23).
__attribute__((aligned(16))) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof __nx_exception_stack;
u32 __nx_exception_ignoredebug = 1;  // (told here even with a debugger attached, as the kernel may say of a Switch 2's loader)
void __libnx_exception_handler(ThreadExceptionDump *ctx) {
    const char *m1 = "?", *m2 = "?";
    u64 o1 = ctx->pc.x, o2 = ctx->lr.x;
    nx2_where(ctx->pc.x, &m1, &o1), nx2_where(ctx->lr.x, &m2, &o2);
    nx2_log("[fault] kind %x at %s+%x, called from %s+%x; the address touched %x (esr %x)\n", (u64)ctx->error_desc, m1, o1, m2, o2, ctx->far.x, (u64)ctx->esr);
    nx2_log("[fault] x0 %x, x1 %x, x2 %x, x3 %x, x4 %x, x8 %x, x9 %x, x19 %x, x20 %x, sp %x\n", ctx->cpu_gprs[0].x, ctx->cpu_gprs[1].x, ctx->cpu_gprs[2].x,
            ctx->cpu_gprs[3].x, ctx->cpu_gprs[4].x, ctx->cpu_gprs[8].x, ctx->cpu_gprs[9].x, ctx->cpu_gprs[19].x, ctx->cpu_gprs[20].x, ctx->sp.x);
    // (who called, a few frames up: the frame pointer's chain, as far as it stays near the stack pointer)
    u64 fp = ctx->fp.x;
    for (int k = 0; k < 8 && fp >= ctx->sp.x && fp - ctx->sp.x < 0x100000 && !(fp & 7); k++) {
        const u64 *frame = (const u64 *)fp;
        const char *m = "?";
        u64 o = frame[1];
        nx2_where(frame[1], &m, &o);
        nx2_log("[fault]   called from %s+%x\n", m, o);
        if (frame[0] <= fp) break;
        fp = frame[0];
    }
    nx2_crash_now("a fault in the game's code, which the console handed to the program (the log's lines that begin \"[fault]\" say where)");
}

// Where the game's main thread is, said every few seconds for its first minutes: a game that shows nothing and makes no system call
// leaves no other trace (A game, a black screen and a log that ends at its initializers; 2026-11-22). The main
// thread is stopped for the look, as the kernel asks.
static Thread watcher;
static u32 watched;
static void watch(void *arg) {
    (void)arg;
#ifdef NX2_GAME_MB
    enum { LOOKS = 1200, RUNNING_ONLY = 1 };  // (a Switch 2 game's own: a look a second, and of the other threads only those in the game's code)
#else
    enum { LOOKS = 36, RUNNING_ONLY = 0 };
#endif
    for (int n = 0; n < LOOKS; n++) {
        // (a Switch 2 game's own: after the first eleven looks, a second apart, the main thread is stopped for a look ten
        // times a second for two minutes. That is for a game that ends with no word; without the long log, <folder>/debug, or
        // a <folder>/pause to act on, the looking ends there and the game's main thread is left alone.)
        if (RUNNING_ONLY && n >= 11 && !nx2_debug) {
            FILE *pause = fopen(nx2_at("pause"), "rb");
            if (!pause) break;
            fclose(pause);
        }
        svcSleepThread(RUNNING_ONLY ? (n < 11 ? 1000000000ull : 100000000ull) : n < 6 ? 1000000000ull : n < 12 ? 5000000000ull : 20000000000ull);  // (the first few looks a second apart: a start that stops at once)
#ifdef __SWITCH2__
        fflush(stderr), fsync(fileno(stderr));  // (the host's own messages, to the card: gl2.c)
        // (For a game the system closes with no word: <folder>/pause holds a look's number and, after it, which of the game's
        // threads are stopped there for good, "all" or a range "from-to" (0 the main thread). Closed all the same, the cause isn't
        // in those threads.)
        {
            static int pause_at = -1, from, to = 95;
            if (pause_at < 0) {
                pause_at = 0;
                FILE *f = fopen(nx2_at("pause"), "rb");
                if (f) {
                    if (fscanf(f, "%d %d-%d", &pause_at, &from, &to) < 1) pause_at = 0;
                    fclose(f);
                }
            }
            if (RUNNING_ONLY && n >= 10 && n % 5 == 0) nx2_log("[watch] look %d\n", (s64)n);
            if (pause_at && n == pause_at) {
                extern u32 nx2_threads[96];
                u32 stopped = 0;
                if (from == 0) stopped += R_SUCCEEDED(svcSetThreadActivity(watched, ThreadActivity_Paused));
                for (int k = from > 1 ? from - 1 : 0; k < 96 && k < to; k++)
                    if (nx2_threads[k]) stopped += R_SUCCEEDED(svcSetThreadActivity(nx2_threads[k], ThreadActivity_Paused));
                nx2_log("[watch] look %d: the game's threads %d to %d are stopped for good (%u of them; <folder>/pause)\n", (s64)n, (s64)from, (s64)to, (u64)stopped);
                for (int k = 0; k < 60; k++) {
                    svcSleepThread(1000000000ull);
                    nx2_log("[watch] %d s after they were stopped: the program is still here\n", (s64)(k + 1));
                }
            }
        }
#endif
        ThreadContext c;
        if (R_FAILED(svcSetThreadActivity(watched, ThreadActivity_Paused))) continue;
        const Result rc = svcGetThreadContext3(&c, watched);
        svcSetThreadActivity(watched, ThreadActivity_Runnable);
        if (R_FAILED(rc)) continue;
        const char *m1 = "?", *m2 = "?";
        u64 o1 = c.pc.x, o2 = c.lr;
        nx2_where(c.pc.x, &m1, &o1), nx2_where(c.lr, &m2, &o2);
        if (!RUNNING_ONLY || n < 11 || nx2_where(c.pc.x, &m1, &o1))
        nx2_log("[watch] the main thread is at %s+%x, called from %s+%x; x0 %x, x1 %x, x8 %x, sp %x\n", m1, o1, m2, o2, c.cpu_gprs[0].x,
                c.cpu_gprs[1].x, c.cpu_gprs[8].x, c.sp);
        // (and, from the fourth look on, where each of the game's other threads is and who called it there, by its frames: a game
        // that shows nothing and ends nothing is waiting somewhere; a game, a Switch 2, 2026-11-23)
        extern u32 nx2_threads[96];
        for (u32 k = 0; n >= 3 && nx2_debug && k < 96; k++) {
            const u32 h = nx2_threads[k];
            if (!h || R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) continue;
            ThreadContext t;
            const Result got = svcGetThreadContext3(&t, h);
            char line[400];
            int at = 0;
            const char *in = "?";
            u64 in_off = 0;
            if (R_SUCCEEDED(got) && (!RUNNING_ONLY || nx2_where(t.pc.x, &in, &in_off))) {
                u64 pcs[7] = {t.pc.x, t.lr}, count = 2;
                const u64 *frame = (const u64 *)t.fp;
                while (count < 7 && frame && !((u64)frame & 15) && (u64)frame >= t.sp && (u64)frame - t.sp < 0x80000) {
                    pcs[count++] = frame[1];
                    const u64 *up = (const u64 *)frame[0];
                    if (up <= frame) break;
                    frame = up;
                }
                for (u64 i = 0; i < count && at < 340; i++) {
                    const char *m = "?";
                    u64 o = pcs[i] & ((1ull << 39) - 1);
                    nx2_where(pcs[i], &m, &o);
                    at += snprintf(line + at, sizeof line - (size_t)at, "%s%s+%llx", i ? ", " : "", m, (unsigned long long)o);
                }
            }
            svcSetThreadActivity(h, ThreadActivity_Runnable);
            if (at) nx2_log("[watch]   thread %u: %s\n", (u64)(k + 1), line);
        }
    }
}

// Where each of the game's threads is, and who called it there, by its frames: for a stall's report (svc.c's nx2_svc_stall,
// called from a thread of Eden's, which is none of these). A thread that holds a lock and makes no system call is found by it:
// one game froze so, 2026-11-28.
void nx2_threads_where(void) {
    extern u32 nx2_threads[96];
    for (u32 k = 0; k <= 96; k++) {
        const u32 h = k ? nx2_threads[k - 1] : watched;
        if (!h || R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) continue;
        ThreadContext t;
        const Result got = svcGetThreadContext3(&t, h);
        char line[400];
        int at = 0;
        if (R_SUCCEEDED(got)) {
            u64 pcs[8] = {t.pc.x, t.lr}, count = 2;
            const u64 *frame = (const u64 *)t.fp;
            while (count < 8 && frame && !((u64)frame & 15) && (u64)frame >= t.sp && (u64)frame - t.sp < 0x80000) {
                pcs[count++] = frame[1];
                const u64 *up = (const u64 *)frame[0];
                if (up <= frame) break;
                frame = up;
            }
            for (u64 i = 0; i < count && at < 340; i++) {
                const char *m = "?";
                u64 o = pcs[i] & ((1ull << 39) - 1);
                nx2_where(pcs[i], &m, &o);
                at += snprintf(line + at, sizeof line - (size_t)at, "%s%s+%llx", i ? ", " : "", m, (unsigned long long)o);
            }
        }
        svcSetThreadActivity(h, ThreadActivity_Runnable);
        if (at) nx2_log("[stall]   thread %u (handle %x) is at %s; x0 %x, x1 %x, x2 %x, x8 %x\n", (u64)k, (u64)h, line, t.cpu_gprs[0].x, t.cpu_gprs[1].x, t.cpu_gprs[2].x, t.cpu_gprs[8].x);
        else nx2_log("[stall]   thread %u (handle %x): its registers aren't to be had (%x)\n", (u64)k, (u64)h, (u64)got);
    }
}

// Where each of the game's threads is, over and over, put on the card as it is found (only with the launcher's Crash log on): the
// console closes a program for a fault with no word to it, but the thread that faulted stays where it is until it does, and the
// others may go on for a moment. <folder>/flight.bin, eight looks in turn, 64 KB each: a head of eight words, then for each thread
// its handle, what the kernel said, its registers and its callers (build/readflight.py).
static Thread flight_thread;
// One of the game's threads at a time (only with the launcher's Crash log on, from a moment nvn2.c says: nx2_slices). A fault on a
// Switch 2 ends the program with no word of which thread it was in or where. So the game's threads are all stopped but one, which goes on
// for a moment, and which one it is, with where it stands, is on the card before it does (<folder>/slice.bin): when the program is
// ended, that is the thread, and the place it stood at not long before. A thread that stands where it stood is let go on for a
// moment without: it waits for something. The port's own threads aren't stopped. (Super Mario Bros. Wonder, 2026-11-30.)
volatile int nx2_slices;
static u32 watched;
static u64 slice_pages[97][8];
// (Written by a thread of its own: a thread that has been stopped may hold a lock of the file system's that the write needs. When the
// word that it is written doesn't come, all of them go on for a moment, until it does. The first run stood still for that.)
static FsFile slice_file;
static volatile u64 slice_asked, slice_done;
static u64 slice_words[64];
static Thread slice_thread;
static void slice_writer(void *unused) {
    (void)unused;
    for (;;) {
        const u64 n = __atomic_load_n(&slice_asked, __ATOMIC_ACQUIRE);
        if (n == slice_done) {
            svcSleepThread(20000);
            continue;
        }
        fsFileWrite(&slice_file, (s64)(n & 127) * 512, slice_words, sizeof slice_words, FsWriteOption_Flush);
        __atomic_store_n(&slice_done, n, __ATOMIC_RELEASE);
    }
}
static void slices_all(u32 *stopped, int go) {
    for (u32 k = 0; k < 97; k++)
        if (stopped[k] && stopped[k] != ~0u) svcSetThreadActivity(stopped[k], go ? ThreadActivity_Runnable : ThreadActivity_Paused);
}
volatile u64 nx2_slice_thread;  // (one thread's id: that one alone is stopped, again and again)
volatile int nx2_slices_begun;
static int slice_reads(u64 at, u64 size) {
    MemoryInfo mi;
    u32 pi;
    return at >= 0x10000 && !(at & 7) && R_SUCCEEDED(svcQueryMemory(&mi, &pi, at)) && (mi.perm & Perm_R) && at + size <= mi.addr + mi.size;
}
static u64 slice_more[512];  // (a record: 64 words as ever, the heap's address, its first 64 words, then those of each heap above it)
static void slice_heaps(void) {
    u64 heap = 0;
    u64 *to = slice_more + 64;
    memset(to, 0, sizeof slice_more - 512);
    const u64 at = 0x19201000ull + 0x35ae0a0;  // (Super Mario Bros. Wonder's main)
    if (slice_reads(at, 8)) heap = *(const u64 *)at;
    for (int k = 0; k < 5 && slice_reads(heap, 512); k++) {
        to[0] = heap;
        memcpy(to + 1, (const void *)heap, 512);
        // (its name: sead has a string's vtable and its pointer near the object's start)
        for (int n = 1; n < 12; n++) {
            const u64 p = ((const u64 *)heap)[n];
            MemoryInfo mi;
            u32 pi;
            if (p < 0x10000 || R_FAILED(svcQueryMemory(&mi, &pi, p)) || !(mi.perm & Perm_R) || p + 40 > mi.addr + mi.size) continue;
            const u8 *c = (const u8 *)p;
            int len = 0;
            while (len < 39 && c[len] >= 32 && c[len] < 127) len++;
            if (len >= 3 && !c[len]) {
                memcpy(to + 65, c, (size_t)len);
                to[70] = (u64)n;
                break;
            }
        }
        const u64 up = ((const u64 *)heap)[7];  // (the heap this one is of: its size and that are side by side)
        to[71] = up;
        heap = up;
        to += 80;
    }
}
static void slices_one(void) {
    extern u32 nx2_threads[96];
    FsFileSystem *card = fsdevGetDeviceFileSystem("sdmc");
    char path[FS_MAX_PATH] = {0};
    const char *colon = strchr(nx2_log_at(""), ':');
    snprintf(path, sizeof path, "%sslice.bin", colon ? colon + 1 : "");
    u32 h = 0, at_k = 0;
    for (u32 k = 0; k < 97 && !h; k++) {
        const u32 t = k ? nx2_threads[k - 1] : watched;
        u64 id = 0;
        if (t && R_SUCCEEDED(svcGetThreadId(&id, t)) && id == nx2_slice_thread) h = t, at_k = k;
    }
    if (card) fsFsDeleteFile(card, path), fsFsCreateFile(card, path, 1024 * 4096, 0);
    const Result opened = card ? fsFsOpenFile(card, path, FsOpenMode_Write, &slice_file) : 1;
    nx2_log("[slice] the thread is the %uth (handle %x), the file %x\n", (u64)at_k, (u64)h, (u64)opened);
    nx2_slices_begun = 1;
    if (!h || R_FAILED(opened)) {
        nx2_slices = 0;
        return;
    }
    u64 seq = 0, quick = 0;
    for (;;) {
        ThreadContext t;
        if (R_SUCCEEDED(svcSetThreadActivity(h, ThreadActivity_Paused))) {
            if (R_FAILED(svcGetThreadContext3(&t, h))) memset(&t, 0, sizeof t);
            const u64 now[4] = {t.pc.x, t.sp, t.lr, t.cpu_gprs[0].x ^ t.cpu_gprs[19].x * 3};
            if (memcmp(slice_pages[0], now, sizeof now)) {
                memcpy(slice_pages[0], now, sizeof now);
                u64 *const w = slice_words;
                memset(w, 0, sizeof slice_words);
                w[0] = 0x45434C53, w[1] = ++seq, w[2] = at_k, w[3] = h, w[4] = t.pc.x, w[5] = t.lr, w[6] = t.sp, w[7] = t.fp;
                for (int r = 0; r < 29; r++) w[8 + r] = t.cpu_gprs[r].x;
                w[37] = t.fp, w[38] = armGetSystemTick();
                MemoryInfo mi;
                u32 pi;
                if (t.sp && R_SUCCEEDED(svcQueryMemory(&mi, &pi, t.sp)) && (mi.perm & Perm_R)) {
                    const u64 end = mi.addr + mi.size;
                    u64 at = t.fp;
                    for (int n = 0; n < 24 && !(at & 15) && at >= t.sp && at + 16 <= end; n++) {
                        w[40 + n] = ((const u64 *)at)[1];
                        if (((const u64 *)at)[0] <= at) break;
                        at = ((const u64 *)at)[0];
                    }
                }
                memcpy(slice_more, slice_words, sizeof slice_words);
                slice_heaps();
                fsFileWrite(&slice_file, (s64)(seq & 1023) * 4096, slice_more, sizeof slice_more, FsWriteOption_Flush);
            } else quick++;
            svcSetThreadActivity(h, ThreadActivity_Runnable);
        }
        svcSleepThread(quick > 64 ? (quick = 0, 200000) : 1000);
    }
}
static void slices_run(void) {
    if (nx2_slice_thread) {
        slices_one();
        return;
    }
    extern u32 nx2_threads[96];
    FsFileSystem *card = fsdevGetDeviceFileSystem("sdmc");
    char path[FS_MAX_PATH] = {0};
    const char *colon = strchr(nx2_log_at(""), ':');
    snprintf(path, sizeof path, "%sslice.bin", colon ? colon + 1 : "");
    if (!card) return;
    fsFsCreateFile(card, path, 64 * 1024, 0);
    if (R_FAILED(fsFsOpenFile(card, path, FsOpenMode_Write, &slice_file))) return;
    if (R_FAILED(threadCreate(&slice_thread, slice_writer, NULL, NULL, 0x4000, 0x20, 4)) && R_FAILED(threadCreate(&slice_thread, slice_writer, NULL, NULL, 0x4000, 0x20, -2))) return;
    threadStart(&slice_thread);
    nx2_log("[slice] from here one of the game's threads goes on at a time, and <folder>/slice.bin has which\n");
    u64 seq = 0;
    u32 stopped[97] = {0};
    const u64 zelda_ = 0x19a81000ull + 0x748090;  // (nothing else is looked at so)
    for (;;) {
        for (u32 k = 0; k < 97; k++) {
            const u32 h = k ? nx2_threads[k - 1] : watched;
            if (!h || stopped[k] == ~0u) continue;
            ThreadContext t;
            const Result rc = svcSetThreadActivity(h, ThreadActivity_Paused);
            if (R_VALUE(rc) == 0xE401) {  // (it has ended)
                stopped[k] = ~0u;
                continue;
            }
            stopped[k] = h;
            if (R_FAILED(svcGetThreadContext3(&t, h))) memset(&t, 0, sizeof t);
            const u64 now[4] = {t.pc.x, t.sp, t.lr, t.cpu_gprs[0].x ^ t.cpu_gprs[19].x * 3};
            const int moved = memcmp(slice_pages[k], now, sizeof now) != 0;
            int builds = 0;  // (Tears of the Kingdom's thread that builds a screen goes on for less at a time)
            memcpy(slice_pages[k], now, sizeof now);
            if (moved) {
                u64 *const w = slice_words;
                memset(w, 0, sizeof slice_words);
                w[0] = 0x45434C53, w[1] = ++seq, w[2] = k, w[3] = h, w[4] = t.pc.x, w[5] = t.lr, w[6] = t.sp, w[7] = t.fp;
                for (int r = 0; r < 29; r++) w[8 + r] = t.cpu_gprs[r].x;
                w[37] = t.fp;
                MemoryInfo mi;
                u32 pi;
                if (t.sp && R_SUCCEEDED(svcQueryMemory(&mi, &pi, t.sp)) && (mi.perm & Perm_R)) {
                    const u64 end = mi.addr + mi.size;
                    u64 at = t.fp;
                    for (int n = 0; n < 24 && !(at & 15) && at >= t.sp && at + 16 <= end; n++) {
                        w[40 + n] = ((const u64 *)at)[1];
                        if (zelda_ && (w[40 + n] & ((1ull << 39) - 1)) == zelda_) builds = 1;
                        if (((const u64 *)at)[0] <= at) break;
                        at = ((const u64 *)at)[0];
                    }
                }
                // (the last hundred and twenty-eight, in turn)
                __atomic_store_n(&slice_asked, seq, __ATOMIC_RELEASE);
                for (u32 waits = 0; __atomic_load_n(&slice_done, __ATOMIC_ACQUIRE) != seq; waits++) {
                    svcSleepThread(100000);
                    if (waits % 300 != 299) continue;
                    w[38]++;  // (how often they all had to go on for it)
                    slices_all(stopped, 1);
                    svcSleepThread(3000000);
                    slices_all(stopped, 0);
                }
            }
            svcSetThreadActivity(h, ThreadActivity_Runnable);
            svcSleepThread(builds ? 8000 : moved ? 250000 : 30000);
            svcSetThreadActivity(h, ThreadActivity_Paused);
        }
    }
}
// Where the threads are that are somewhere else than at the look before, some hundreds of times a second: the last 256 looks of as many as
// moved (28 at most), <folder>/flight.bin (build/fl4.py). One that waits is said once, when it begins to. (All of them, each time, were 22 ms
// between two looks: a game's main thread does a whole picture in that.)
// --- flight begin
enum { FLIGHT_LOOK = 0x4000, FLIGHT_LOOKS = 256, FLIGHT_EACH = 72, FLIGHT_THREADS = 161 };
static u64 flight_was[FLIGHT_THREADS][3];
static int flight_moved(u32 k, u64 pc, u64 sp, u64 x) {
    if (flight_was[k][0] == pc && flight_was[k][1] == sp && flight_was[k][2] == x) return 0;
    flight_was[k][0] = pc, flight_was[k][1] = sp, flight_was[k][2] = x;
    return 1;
}
// --- flight end
static void flight_fast(void) {
    extern u32 nx2_threads[96];
    extern u32 nx2_host_threads[64];
    extern u32 nx2_nvn_pictures(void) __attribute__((weak));
    static u64 page[FLIGHT_LOOK / 8] __attribute__((aligned(16)));
    static u32 gone[FLIGHT_THREADS];
    FsFileSystem *card = fsdevGetDeviceFileSystem("sdmc");
    char path[FS_MAX_PATH] = {0};
    const char *colon = strchr(nx2_log_at(""), ':');
    snprintf(path, sizeof path, "%sflight.bin", colon ? colon + 1 : "");
    remove(nx2_log_at("flight.prev.bin")), rename(nx2_log_at("flight.bin"), nx2_log_at("flight.prev.bin"));
    FsFile f;
    if (!card || R_FAILED(fsFsCreateFile(card, path, FLIGHT_LOOK * FLIGHT_LOOKS, 0)) || R_FAILED(fsFsOpenFile(card, path, FsOpenMode_Write, &f))) return;
    for (u64 seq = 1;; seq++) {
        u64 *to = page + 8, count = 0;
        const u64 began = armGetSystemTick();
        for (u32 n = 0; n < FLIGHT_THREADS && (u64)(to - page) + FLIGHT_EACH <= FLIGHT_LOOK / 8; n++) {
            const u32 k = n < 64 ? 97 + n : n - 64;  // (the port's own first: there is room for so many)
            u32 h = k > 96 ? nx2_host_threads[k - 97] : k ? nx2_threads[k - 1] : watched;
            if (k > 96)
                for (u32 g = 0; g < 96 && h; g++)
                    if (nx2_threads[g] == h || flight_thread.handle == h) h = 0;
            // (a handle that is gone is another thread's later: the compiler's threads come and go, and were none of them seen)
            if (!h || (gone[k] == h && ((seq + k) & 7))) continue;
            ThreadContext t;
            const Result stopped = svcSetThreadActivity(h, ThreadActivity_Paused);
            if (R_VALUE(stopped) == 0xE401) {
                gone[k] = h;
                continue;
            }
            if (R_FAILED(stopped)) continue;
            if (R_SUCCEEDED(svcGetThreadContext3(&t, h)) && flight_moved(k, t.pc.x, t.sp, t.cpu_gprs[19].x ^ t.lr)) {
                memset(to, 0, FLIGHT_EACH * 8);
                to[0] = h | (u64)k << 32;
                for (int r = 0; r < 29; r++) to[2 + r] = t.cpu_gprs[r].x;
                to[31] = t.fp, to[32] = t.lr, to[33] = t.sp, to[34] = t.pc.x;
                MemoryInfo mi;
                u32 pi;
                if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, t.sp)) && (mi.perm & Perm_R)) {
                    const u64 end = mi.addr + mi.size;
                    u64 at = t.fp;
                    for (int m = 0; m < 24 && !(at & 15) && at >= t.sp && at + 16 <= end; m++) {
                        to[35 + m] = ((const u64 *)at)[1];
                        const u64 up = ((const u64 *)at)[0];
                        if (up <= at) break;
                        at = up;
                    }
                }
                to += FLIGHT_EACH, count++;
            }
            svcSetThreadActivity(h, ThreadActivity_Runnable);
        }
        page[0] = 0x3254484749ull, page[1] = seq, page[2] = count, page[3] = began, page[4] = armGetSystemTick(), page[5] = FLIGHT_EACH, page[6] = nx2_nvn_pictures ? nx2_nvn_pictures() : 0;
        fsFileWrite(&f, (s64)(seq % FLIGHT_LOOKS) * FLIGHT_LOOK, page, (8 + count * FLIGHT_EACH) * 8, FsWriteOption_Flush);
        svcSleepThread(200000);
    }
}
static void flight_loop(void *arg) {
    extern int nx2_log_slow(void);
    {
        extern int nx2_log_waits(void);
        if (nx2_log_waits() && !nx2_log_slow()) {
            flight_fast();
            return;
        }
    }
    (void)arg;
    extern int nx2_log_waits(void);
    extern u32 nx2_threads[96];
    enum { LOOK = 0x10000, EACH = 72 };
    static u64 page[LOOK / 8];
    enum { gone_to = 161 };
    static u32 gone[gone_to];
    if (!nx2_log_waits()) return;
    remove(nx2_log_at("flight.prev.bin")), rename(nx2_log_at("flight.bin"), nx2_log_at("flight.prev.bin"));  // (the run before this one's)
    FILE *f = fopen(nx2_log_at("flight.bin"), "wb");
    if (!f) return;
    setvbuf(f, NULL, _IONBF, 0);
    for (u64 seq = 1;; seq++) {
        u64 *to = page + 8, count = 0;
        if (nx2_slices) slices_run();
        const u64 began = armGetSystemTick();
        for (u32 k = 0; k <= 96 + 64 && (u64)(to - page) + EACH <= LOOK / 8; k++) {
            extern u32 nx2_host_threads[64];
            u32 h = k > 96 ? nx2_host_threads[k - 97] : k ? nx2_threads[k - 1] : watched;
            if (k > 96)  // (the port's own threads: not this one, nor a game's, which are in both)
                for (u32 g = 0; g < 96 && h; g++)
                    if (nx2_threads[g] == h || flight_thread.handle == h) h = 0;
            if (!h || (k < gone_to && gone[k] == h)) continue;
            ThreadContext t;
            const Result stopped = svcSetThreadActivity(h, ThreadActivity_Paused);
            const Result got = R_SUCCEEDED(stopped) ? svcGetThreadContext3(&t, h) : stopped;
            if (R_VALUE(stopped) == 0xE401) {  // (a thread that has ended: not asked of again)
                gone[k] = h;
                continue;
            }
            memset(to, 0, EACH * 8);
            to[0] = h | (u64)k << 32, to[1] = got;
            if (R_SUCCEEDED(got)) {
                for (int r = 0; r < 29; r++) to[2 + r] = t.cpu_gprs[r].x;
                to[31] = t.fp, to[32] = t.lr, to[33] = t.sp, to[34] = t.pc.x;
                MemoryInfo mi;
                u32 pi;
                if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, t.sp)) && (mi.perm & Perm_R)) {
                    const u64 end = mi.addr + mi.size;
                    u64 at = t.fp;
                    for (int n = 0; n < 24 && !(at & 15) && at >= t.sp && at + 16 <= end; n++) {
                        to[35 + n] = ((const u64 *)at)[1];
                        const u64 up = ((const u64 *)at)[0];
                        if (up <= at) break;
                        at = up;
                    }
                }
            }
            if (R_SUCCEEDED(stopped)) svcSetThreadActivity(h, ThreadActivity_Runnable);
            to += EACH, count++;
        }
        page[0] = 0x544847494C46ull, page[1] = seq, page[2] = count, page[3] = began, page[4] = armGetSystemTick(), page[5] = EACH;
        {
            extern u32 nx2_nvn_pictures(void) __attribute__((weak));
            page[6] = nx2_nvn_pictures ? nx2_nvn_pictures() : 0;
        }
        fseek(f, (long)((seq & 7) * LOOK), SEEK_SET);
        fwrite(page, 1, (size_t)(8 + count * EACH) * 8, f);
        fsync(fileno(f));
        svcSleepThread(1000000);
    }
}

// Where the drawing thread's time goes (<folder>/try: "profile"): it is stopped for a look about a thousand times a second, for some
// microseconds, and where it is and who called it is counted; what was counted is put in <folder>/profile.bin every ten seconds,
// with how many draws there were (build/readprofile.py names the places on a PC).
static Thread profile_thread;
volatile u32 nx2_profile_handle;
volatile u32 nx2_profile_draws;
static void profile_loop(void *arg) {
    (void)arg;
    enum { ROWS = 16384, STACK = 6 };
    typedef struct {
        u64 at[STACK];
        u32 count, pad;
    } Row;
    static Row rows[ROWS];
    FILE *f = fopen(nx2_log_at("profile.bin"), "wb");
    if (!f) return;
    extern u32 nx2_nvn_pictures(void) __attribute__((weak));
    for (u32 part = 0; part < 6; part++) {
        memset(rows, 0, sizeof rows);
        u32 looks = 0, lost = 0;
        const u64 began = armGetSystemTick();
        const u32 p0 = nx2_nvn_pictures ? nx2_nvn_pictures() : 0, d0 = nx2_profile_draws;
        while (armTicksToNs(armGetSystemTick() - began) < 10000000000ull) {
            svcSleepThread(900000);
            const u32 h = nx2_profile_handle;
            ThreadContext t;
            if (!h || R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) continue;
            const Result got = svcGetThreadContext3(&t, h);
            u64 at[STACK] = {0};
            if (R_SUCCEEDED(got)) {
                at[0] = t.pc.x, at[1] = t.lr;
                u64 fp = t.fp;
                for (int n = 2; n < STACK && !(fp & 15) && fp >= t.sp && fp - t.sp < 0x100000; n++) {
                    at[n] = ((const u64 *)fp)[1];
                    const u64 up = ((const u64 *)fp)[0];
                    if (up <= fp) break;
                    fp = up;
                }
            }
            svcSetThreadActivity(h, ThreadActivity_Runnable);
            if (R_FAILED(got)) continue;
            looks++;
            u64 key = 0;
            for (int n = 0; n < STACK; n++) key = (key ^ at[n]) * 0x9E3779B97F4A7C15ull, key ^= key >> 31;
            u32 k = (u32)(key % ROWS), tries = 0;
            for (; tries < 64 && rows[k].count && memcmp(rows[k].at, at, sizeof at); tries++) k = (k + 1) % ROWS;
            if (tries == 64) lost++;
            else memcpy(rows[k].at, at, sizeof at), rows[k].count++;
        }
        const u64 head[8] = {0x454C49464F5250ull, part, looks, lost, (nx2_nvn_pictures ? nx2_nvn_pictures() : 0) - p0, nx2_profile_draws - d0, (u64)(void *)profile_loop, sizeof(Row)};
        fwrite(head, 1, sizeof head, f);
        u64 n = 0;
        for (u32 k = 0; k < ROWS; k++) n += rows[k].count != 0;
        fwrite(&n, 1, 8, f);
        for (u32 k = 0; k < ROWS; k++)
            if (rows[k].count) fwrite(&rows[k], 1, sizeof rows[k], f);
        fflush(f), fsync(fileno(f));
    }
    fclose(f);
}
void nx2_profile_start(void) {
    if (R_SUCCEEDED(threadCreate(&profile_thread, profile_loop, NULL, NULL, 0x10000, 0x2B, 4)) || R_SUCCEEDED(threadCreate(&profile_thread, profile_loop, NULL, NULL, 0x10000, 0x2B, -2))) threadStart(&profile_thread);
}

volatile int nx2_everyone_look;
static void look_loop(void *arg) {
    (void)arg;
    // (A game that stops showing pictures and says nothing: after four seconds with no new picture, where each of the game's
    // threads is, is said, twice, a little apart, and the log is put on the card, since a frozen game is closed from outside
    // and what the log still held was lost with it. Three times at most. A game froze so after its save was chosen; 2026-11-28.)
    extern u32 nx2_nvn_pictures(void) __attribute__((weak));
    extern void nx2_log_flush(void);
    u32 last = 0, still = 0, said = 0;
    int report = 0;  // (the launcher's "Freeze report" setting of the game: off unless chosen)
#ifdef NX2_BUILT_NUP
    {
        extern bool nup_diag_load(uint64_t title_id, int which);
        report = nup_diag_load(nx2_built_config.title_id, 3);
    }
#endif
    while (!nx2_everyone_look) {
        svcSleepThread(10000000);
        if (!nx2_nvn_pictures) continue;
        const u32 now = nx2_nvn_pictures();
        if (now != last) {
            last = now, still = 0;
            continue;
        }
        if (!report || !now || ++still != 400 || said >= 3) continue;
        said++;
        nx2_log("[stall] no picture has been shown for four seconds (%u so far): where the game's threads are\n", (u64)now);
        nx2_threads_where();
        svcSleepThread(300000000);
        nx2_log("[stall] and again, a little later\n");
        nx2_threads_where();
        nx2_log_flush();
        still = 0;
    }
    for (int k = 0; k < 600; k++) {
        nx2_log("[stall] look %d at the game's threads\n", (s64)k);
        nx2_threads_where();
        svcSleepThread(4000000);
    }
}

static void step(const char *name) {
    Fn f = (Fn)nx2_symbol(name);
    nx2_log("[start] %s%s\n", name, f ? "" : ": not in this game");
    if (f) f();
}

// The SDK's own start (nn::init::Start, in the SDKs that have it) calls this when the exception handler may be used: rtld's concern.
static void handler_ready(void) {}
// ... and this for the modules' initializers, just before nnMain: from here on the game's calls into the SDK are logged
static void initializers_then_watch(void) {
    nx2_log("[start] the modules' initializers\n");
    call_initializers();
    nx2_log("[start] nnMain next\n");
    plt_on = 1;
}
// (asked by the SDK's nn::ro for each name a module loaded as the game runs takes from the game's own modules; and by lazy binding)
static u64 lookup(const char *name) {
    void *v = nx2_symbol(name);
#ifdef NX2_BUILT_NUP
    // nn::ro binds imports after the game starts. Reuse the startup overrides
    // selected before guest TLS took over, without opening files here.
    if (runtime_graphics_init && !strcmp(name, graphics_init_symbol)) v = runtime_graphics_init;
    if (runtime_nvn_bootstrap && !strcmp(name, "nvnBootstrapLoader")) v = runtime_nvn_bootstrap;
    if (!strncmp(name, "_ZN2nn5audio", sizeof("_ZN2nn5audio") - 1)) {
        void *audio = nx2_audio_override(name);
        if (audio) v = audio;
    }
#endif
    static u32 asked, missing_said;
    const u32 n = __atomic_add_fetch(&asked, 1, __ATOMIC_RELAXED);
    if (!v && __atomic_add_fetch(&missing_said, 1, __ATOMIC_RELAXED) <= 40) nx2_log("[ro] a name asked for at run time that no module has: %s\n", name);
    else if (n <= 4 || (n & (n - 1)) == 0) nx2_log("[ro] name %u asked for at run time: %s, at %p\n", (u64)n, name, (u64)v);
    return (u64)v;
}

// rtld's __rtld_start_app
void nx2_start(u32 main_thread) {
    // (Each line of the log was on the card before its caller went on, from here, for every game: that is the launcher's
    // "Crash log" setting now, and off unless chosen (main.c). A line said from the thread that shows the pictures held it for
    // some twenty milliseconds while the card took it, and the lines said every few seconds of how the pictures come made a
    // game stick for a twentieth of a second each time; 2026-11-28.)
    // what a module asks rtld for by name at run time (nn::ro::LookupSymbol, lazy binding)
    u64 (**look)(const char *) = nx2_symbol("_ZN2nn2ro6detail34g_pLookupGlobalAutoFunctionPointerE");
    if (look) {
#ifdef NX2_BUILT_NUP
        runtime_graphics_init = sdk_startup_override(graphics_init_symbol, nx2_symbol(graphics_init_symbol));
        if (nx2_symbol("nvnBootstrapLoader")) runtime_nvn_bootstrap = nx2_override("nvnBootstrapLoader");
#endif
        set_in_every("_ZN2nn2ro6detail34g_pLookupGlobalAutoFunctionPointerE", (void *)lookup);  // (each copy of the SDK's)
    }
#ifdef NX2_BUILT_NUP
    main_thread_tls = armGetTls();
#endif
    // A newer SDK starts itself: rtld only calls nn::init::Start, which does the steps below in its own order and, between them,
    // nninitInitializeSdkModule (nn::oe, nn::fs and others made ready: without it the game's first nn::oe call faulted; log,
    // 2026-11-22).
    // (A later SDK's takes a third function, called after nnMain returns, for the modules' finalizers: a game's,
    // 11.4. Without this name the steps below were done by hand, and the game stayed in its initializers: log, 2026-11-22.)
    void (*sdk_start)(u64, u64, Fn, Fn, Fn) = (void (*)(u64, u64, Fn, Fn, Fn))nx2_symbol("_ZN2nn4init5StartEmmPFvvES2_");
    if (!sdk_start) sdk_start = (void (*)(u64, u64, Fn, Fn, Fn))nx2_symbol("_ZN2nn4init5StartEmmPFvvES2_S2_");
    watched = main_thread;
#ifdef __SWITCH2__
    {
        extern u32 nx2_main_handle;  // (gl2.c)
        nx2_main_handle = main_thread;
        // (Will a fault be told? The loader hands one to this program's start, and the host library's code there gives up, with
        // no word, unless the kernel answers whether a debugger is attached: said here, since a Switch 2 has never logged one.)
        u64 attached = 0;
        const Result asked = svcGetInfo(&attached, InfoType_DebuggerAttached, INVALID_HANDLE, 0);
        nx2_log("[fault] is a debugger attached: the kernel says %x (answer %x); a fault is %s\n", (u64)asked, attached,
                asked ? "NOT told to this port" : "told to this port");
        extern void nx2_fault_loader(void);  // (fault_raw.c)
        nx2_fault_loader();
        extern void nx2_pac_test(void);  // (pactest.c)
        nx2_pac_test();
        extern void nx2_net_watch(void);  // (netwatch.c)
        nx2_net_watch();
        FILE *test = fopen(nx2_at("faulttest"), "rb");  // (a fault made on purpose, to see whether one reaches the log at all)
        if (test) {
            fclose(test);
            nx2_log("[fault] <folder>/faulttest is there: a fault is made now\n");
            *(volatile u32 *)0x10 = 1;
        }
    }
#endif
    {  // (a thread that waits to be asked where the game's threads are, every few milliseconds: nvn2.c's nx2_nvn_everyone_go)
        static Thread looker;
        if (R_SUCCEEDED(threadCreate(&looker, look_loop, NULL, NULL, 0x20000, 0x2B, -2))) threadStart(&looker);
        if (R_SUCCEEDED(threadCreate(&flight_thread, flight_loop, NULL, NULL, 0x10000, 0x2C, 4)) || R_SUCCEEDED(threadCreate(&flight_thread, flight_loop, NULL, NULL, 0x10000, 0x2C, -2))) threadStart(&flight_thread);
    }
    {  // (<folder>/nowatch: no looks at all, for a game the looking itself may end)
        FILE *off = fopen(nx2_at("nowatch"), "rb");
        if (off) fclose(off);
        else if (R_SUCCEEDED(threadCreate(&watcher, watch, NULL, NULL, 0x8000, 0x2B, -2))) threadStart(&watcher);
    }
#ifdef __SWITCH2__
    {  // (the thread a game's videos are decoded on: runtime/gl2.c)
        extern void nx2_movie_boot(void);
        nx2_movie_boot();
    }
#endif
    // Clear the host's thread-local data before handing the thread to the
    // game. Leave the kernel's 0x100–0x11f region intact. SDK 22 reads the
    // current thread handle at 0x110 when taking its first allocator lock.
    {
        u8 *local = armGetTls();
        u32 thread_handle;
        memcpy(&thread_handle, local + 0x110, sizeof thread_handle);
        nx2_log("[start] preserving the kernel TLS thread handle %x (main thread %x)\n", (u64)thread_handle, (u64)main_thread);
        for (u32 k = 0x120; k < 0x200; k++) local[k] = 0;
    }
    if (sdk_start) {
        nx2_log("[start] nn::init::Start\n");
        nx2_svc_verbose(1);
        sdk_start(main_thread, 0, handler_ready, initializers_then_watch, handler_ready);
        nx2_log("[start] nn::init::Start returned\n");
        nx2_exit();
    }
    step("__nnDetailInitLibc0");
    void (*os_init)(u32, void *) = (void (*)(u32, void *))nx2_symbol("nnosInitialize");
    nx2_log("[start] nnosInitialize%s\n", os_init ? "" : ": not in this game");
    if (os_init) os_init(main_thread, NULL);
    step("__nnDetailInitLibc1");
    step("nndiagStartup");
    step("nninitInitializeSdkModule");
    step("nninitStartup");
    step("__nnDetailInitLibc2");
    initializers_then_watch();
    nx2_svc_verbose(1);
    step("nnMain");
    nx2_log("[start] nnMain returned\n");
    nx2_exit();
}
