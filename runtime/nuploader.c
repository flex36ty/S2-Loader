// SPDX-License-Identifier: MIT
// A port that takes its game from a .nup on the card (tools/build.py --nup): the container read as the program starts, its
// modules mapped and relocated, then the loader's own start (nx2_load). The container is beside this port's program:
// /switch/nx2-relink/<name>/<name>.nup, and the port's own folder is /nx2-relink/<name>/.
#include <switch.h>
#include <switch.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zstd.h>


#include "nuploader.h"
#include "nupread.h"
#include "nx2.h"

static char nup_path[FS_MAX_PATH];

void nx2_nup_path(const char *path) {   // (launcher.c gives it; a port finds its own)
    if (path) snprintf(nup_path, sizeof nup_path, "%s", path);
}

static void say(const char *fmt, ...) {
    va_list ap;
    char line[400];
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    nx2_log("[nup] %s\n", line);
}

static u32 u32_at(const void *p) { return *(const u32 *)p; }
static u64 u64_at(const void *p) { return *(const u64 *)p; }

// The port's own .nup, found beside its program.
static int find_nup(void) {
    char plain[FS_MAX_PATH];
    snprintf(plain, sizeof plain, "%s", nx2_home() + 5);
    FsDir d;
    if (R_FAILED(fsFsOpenDirectory(fsdevGetDeviceFileSystem("sdmc"), plain, FsDirOpenMode_ReadFiles, &d))) return -1;
    FsDirectoryEntry e;
    s64 got = 0;
    while (R_SUCCEEDED(fsDirRead(&d, &got, 1, &e)) && got) {
        const size_t stem = nup_name_length(e.name);
        if (stem) {
            const int length = snprintf(nup_path, sizeof nup_path, "%s/%.*s", nx2_home(),
                                        (int)(stem + 4), e.name);
            if (length < 0 || (size_t)length >= sizeof nup_path) continue;
            fsDirClose(&d);
            return 0;
        }
    }
    fsDirClose(&d);
    return -2;
}

// A module mapped: its image's base.
typedef struct {
    const NupModule *t;
    u8 *base;
} Mapped;
static Mapped mapped[16];

static void *own(const NupModule *m, u64 at) {
    for (int k = 0; k < 16; k++)
        if (mapped[k].t == m) return mapped[k].base + at;
    return NULL;
}

// One module of the container, put together as its NSO has it: 3 pieces, the bss zeroed by the mapping, in place at the
// module's own addresses (its text at 0 of the mapping).
static int map_module(Nup *n, u32 dir, const NupModule *m) {
    u32 f;
    if (!nup_lookup(n, dir, m->name, &f)) { say("%s is not in the container", m->name); return -1; }
    size_t size = 0;
    u8 *raw = nup_read(n, f, &size);
    if (!raw || size < 0x100 || memcmp(raw, "NSO0", 4)) { say("%s: not an NSO", m->name); free(raw); return -2; }
    const u64 need = (u64)m->text_size + m->ro_size + m->data_size + m->bss_size;
    void *at = NULL;
    if (R_FAILED(svcSetHeapSize(&at, (need + 0x1FFFFFull) & ~0x1FFFFFull))) {
        say("%s: no room for %u KB", m->name, (u32)(need >> 10));
        free(raw);
        return -3;
    }
    u8 *base = at;
    for (int k = 0; k < 16; k++) if (!mapped[k].t) { mapped[k].t = m, mapped[k].base = base; break; }
    say("%s at %p (%u KB text, %u ro, %u data, %u bss)", m->name, (u64)base, m->text_size, m->ro_size, m->data_size, m->bss_size);

    // the NSO's 3 pieces, each in place: the file's header says where each starts in the image and how it is kept
    const u32 flags = u32_at(raw + 0x0C);
    u64 out_off = 0;   // (the NSO's own offsets are from its text: walk the pieces in order)
    for (int k = 0; k < 3; k++) {
        const u32 file_off = u32_at(raw + 0x10 + k * 0x10);
        const u32 mem_off = u32_at(raw + 0x14 + k * 0x10);
        const u32 part = u32_at(raw + 0x18 + k * 0x10);
        const u32 kept = u32_at(raw + 0x60 + k * 4);
        const u8 *src = raw + file_off;
        u8 *dst = base + mem_off;
        if (!(flags >> k & 1)) { memcpy(dst, src, part); continue; }
        if (flags & 0x80) {
            const size_t got = ZSTD_decompress(dst, part, src, kept);
            if (ZSTD_isError(got)) { say("%s piece %d: %s", m->name, k, ZSTD_getErrorName(got)); free(raw); return -4; }
            continue;
        }
        u8 *out = dst;
        for (u32 off = 0; off < kept;) {
            const u32 head = u32_at(src + off);
            off += 4;
            const u32 bits = head & 0x0FFFFFFF, kind = head >> 28;
            if (kind == 0xF1) {
                extern int LZ4_decompress_safe(const char *src, char *dst, int compressed, int capacity);
                const int got = LZ4_decompress_safe((const char *)src + off, (char *)out, (int)bits, 1 << 16);
                if (got < 0) { say("%s piece %d: lz4 at %u", m->name, k, off); free(raw); return -4; }
                off += bits, out += got;
            } else if (kind == 0xF2) {
                memcpy(out, src + off, bits);
                off += bits, out += bits;
            } else {
                say("%s piece %d: block kind %x", m->name, k, kind);
                free(raw);
                return -4;
            }
        }
    }
    // the bss is zero, and the relocation writes over all of it before anything runs
    memset(base + m->text_size + m->ro_size + m->data_size, 0, m->bss_size);
    (void)out_off;
    free(raw);
    return 0;
}

// The place a value of the module's means, in its image (values are the module's own addresses).
static u64 place(const NupModule *m, u32 sym) {
    const NupSym *s = &m->syms[sym];
    if (!s->shndx || s->shndx > 4) return 0;
    return (u64)own(m, u64_at(m->names + s->name_off));
}

// The RELA table's entries, written as the loader expects (a symbol's place + the addend).
static void relocate(const NupModule *m) {
    for (u32 k = 0; k < m->nrels; k++) {
        const NupRel *r = &m->rels[k];
        u64 v = 0;
        if (r->sym < m->nsyms && m->syms[r->sym].shndx) v = place(m, r->sym);
        else v = 0;
        v += r->addend;
        if (r->at + 8 > m->text_size + m->ro_size + m->data_size + m->bss_size) continue;
        *(u64 *)own(m, r->at) = v;
    }
}

int nx2_load_from_nup(void) {
    if (!nup_path[0] && find_nup()) { say("no .nup beside the program (%s)", nx2_home()); return -1; }
    Nup *n = NULL;
    if (nup_open(nup_path, &n)) { say("%s: can't be read", nup_path); return -2; }
    u32 package = 0;
    if (n->packages_n > 1 && nup_program(n, &package)) package = 0;
    const u32 dir = n->packages[package].exefs;
    const NupModuleTable *t = &nup_game_modules;
    say("%s: %u modules", nup_path, t->count);
    for (u32 k = 0; k < t->count; k++)
        if (map_module(n, dir, &t->modules[k])) { nup_close(n); return -3; }
    for (u32 k = 0; k < t->count; k++) relocate(&t->modules[k]);
    say("mapped and relocated");
    nup_close(n);
    return 0;
}
