// SPDX-License-Identifier: MIT
#ifdef NX2_LAUNCHER
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <lz4.h>
#include "nupbuild.h"
#include "nupbuilt.h"
#include "zbic.h"

static u32 word(const u8 *bytes) {
    u32 value;
    memcpy(&value, bytes, sizeof value);
    return value;
}

static u64 wide(const u8 *bytes) {
    u64 value;
    memcpy(&value, bytes, sizeof value);
    return value;
}

static bool in_image(u64 offset, u64 bytes, u64 end) {
    return offset <= end && bytes <= end - offset;
}

// Why a module is refused is said, with the numbers: there are a dozen reasons, and "invalid module" named none of them
// (a Switch game's main was refused so, with nothing to go on; launcher log, 2026-11-26).
#define REFUSE(what, a, b) (nx2_log("[build] NSO refused: %s (%x, %x)\n", what, (u64)(a), (u64)(b)), false)
#define FAIL(what, a, b) do { why = what, why_a = (u64)(a), why_b = (u64)(b); goto fail; } while (0)
static bool load_nso(Nx2BuiltModule *m, const u8 *raw, size_t size, u8 **result) {
    if (size < 0x100 || memcmp(raw, "NSO0", 4)) return REFUSE("not an NSO: its size, its first word", size, size >= 4 ? word(raw) : 0);
    const u32 flags = word(raw + 0x0c);
    const u32 data_off = word(raw + 0x34), data_size = word(raw + 0x38);
    const u64 image_size = (u64)data_off + data_size;
    const u32 bss_size = word(raw + 0x3c);
    const u32 ro_off = word(raw + 0x24), ro_size = word(raw + 0x28), text_size = word(raw + 0x18);
    // (a game's bss may be gigabytes: one's main asked for 1.9 GB, another's for 3.1; build/fix_bigbss.py)
    if (image_size > (256u << 20) || bss_size > (3328u << 20)) return REFUSE("too large: its image (256 MB at most), its bss (3328 MB at most)", image_size, bss_size);
    if (text_size < 8 || (text_size & 3) || word(raw + 0x14)) return REFUSE("its code: size, where it begins", text_size, word(raw + 0x14));
    if (ro_off < text_size || !in_image(ro_off, ro_size, data_off)) return REFUSE("its read-only data: where, how much", ro_off, ro_size);
    if ((ro_off | data_off) & 0xfff) return REFUSE("segments not at whole pages: read-only data, data", ro_off, data_off);
    u8 *image = calloc(1, image_size);
    if (!image) return REFUSE("no memory for its image of so many bytes", image_size, 0);
    const char *why = "?";
    u64 why_a = 0, why_b = 0;
    for (unsigned k = 0; k < 3; k++) {
        const u8 *header = raw + 0x10 + k * 0x10;
        const u32 from = word(header), to = word(header + 4), bytes = word(header + 8);
        const bool packed = (flags >> k) & 1;
        const u32 stored = packed ? word(raw + 0x60 + k * 4) : bytes;
        if (!in_image(from, stored, size) || !in_image(to, bytes, image_size)) FAIL("a segment lies outside the file or the image: which, its stored size", k, stored);
        if (packed) {
            const bool zbic = stored >= 4 && !memcmp(raw + from, "ZBIC", 4);
            const bool decoded = zbic ? zbic_decompress(raw + from, stored, image + to, bytes) :
                LZ4_decompress_safe((const char *)raw + from, (char *)image + to, stored, bytes) == (int)bytes;
            if (!decoded) FAIL(zbic ? "a ZBIC segment didn't unpack: which, its size" : "an LZ4 segment didn't unpack: which, its size", k, bytes);
        } else memcpy(image + to, raw + from, bytes);
    }

    // (A game of 32-bit code can't be run: this port runs a game's code as its own, and its own is 64-bit. Told here, by what the
    // code looks like: nearly every 32-bit instruction begins with the nibble E, and few 64-bit ones do. Such a game was
    // started and ended at once with "a jump to a place with no code"; 2026-11-27.)
    {
        u32 looked = 0, old = 0;
        for (u32 at = 0x40; at + 4 <= text_size && at < 0x10040; at += 4, looked++)
            if (word(image + at) >> 28 == 0xE) old++;
        if (looked >= 256 && old * 10 > looked * 7) FAIL("this is a 32-bit game, which this port can't run (only 64-bit games): instructions looked at, how many are 32-bit ones", looked, old);
    }
    const u32 mod0 = word(image + 4);
    if (!in_image(mod0, 28, image_size) || memcmp(image + mod0, "MOD0", 4))
        FAIL("no MOD0 header where the image says: where, what is there", mod0, in_image(mod0, 4, image_size) ? word(image + mod0) : 0);
    const s64 dynamic = (s64)mod0 + (s32)word(image + mod0 + 4);
    const s64 bss_end = (s64)mod0 + (s32)word(image + mod0 + 12);
    const s64 module_object = (s64)mod0 + (s32)word(image + mod0 + 24);
    u32 end = (image_size + bss_size + 0xfff) & ~0xfffull;
    if (bss_end > end && bss_end < (512u << 20)) end = (bss_end + 0xfff) & ~0xfffull;
    if (dynamic < 0 || !in_image(dynamic, 16, image_size) || module_object < 0 || module_object >= end)
        FAIL("MOD0 points outside the module: its dynamic section, its module object", dynamic, module_object);
    u64 strings = (u64)ro_off + word(raw + 0x90), strings_size = word(raw + 0x94);
    u64 symbols = (u64)ro_off + word(raw + 0x98), count = word(raw + 0x9c) / 24;
    if (!count) {
        strings = symbols = strings_size = 0;
        u64 hash = 0;
        for (u64 at = dynamic; in_image(at, 16, image_size); at += 16) {
            const u64 tag = wide(image + at), value = wide(image + at + 8);
            if (!tag) break;
            if (tag == 4) hash = value;
            if (tag == 5) strings = value;
            if (tag == 6) symbols = value;
            if (tag == 10) strings_size = value;
        }
        if (hash && in_image(hash, 8, image_size)) count = word(image + hash + 4);
        else if (strings > symbols) count = (strings - symbols) / 24;
    }
    if (!count || count > image_size / 24 || !in_image(symbols, count * 24, image_size)) FAIL("its table of symbols: where, how many", symbols, count);
    if (!strings_size || !in_image(strings, strings_size, image_size)) FAIL("its symbols' names: where, how many bytes", strings, strings_size);
    for (u32 k = 0; k < count; k++) {
        const u32 name = word(image + symbols + k * 24);
        if (name >= strings_size || !memchr(image + strings + name, 0, strings_size - name)) FAIL("a symbol's name lies outside the names: which symbol, where", k, name);
    }

    for (u32 at = 0; at < text_size; at += 4) {
        const u32 instr = word(image + at);
        if ((instr & 0xffe0001f) != 0xd4000001) continue;
        if (m->nsvcs == NX2_BUILT_MAX_SVCS) FAIL("more system calls in its code than a port has room for: the most, where the next is", NX2_BUILT_MAX_SVCS, at);
        m->svcs[m->nsvcs * 2] = at;
        m->svcs[m->nsvcs * 2 + 1] = (instr >> 5) & 0xffff;
        m->nsvcs++;
    }
    m->image_size = image_size;
    m->text_size = text_size;
    m->ro_off = ro_off;
    m->ro_size = ro_size;
    m->data_off = data_off;
    m->end = end;
    m->mod0 = mod0;
    m->dynamic = dynamic;
    m->module_object = module_object;
    m->dynsym = symbols;
    m->nsyms = count;
    m->dynstr = strings;
    m->dynstr_size = strings_size;
    *result = image;
    return true;
fail:
    nx2_log("[build] NSO refused: %s (%x, %x)\n", why, why_a, why_b);
    free(image);
    return false;
}
#undef FAIL
#undef REFUSE

static bool build_modules(Nup *n, u32 package, const Nsp *nsp, const char *path, u64 *reserve,
                          Nx2BuildProgress progress, void *context) {
    static const char *const names[] = {
        "main", "subsdk0", "subsdk1", "subsdk2", "subsdk3", "subsdk4",
        "subsdk5", "subsdk6", "subsdk7", "subsdk8", "subsdk9", "sdk",
    };
    Nx2BuiltHeader *table = calloc(1, sizeof *table);
    if (!table) return false;
    table->magic = NX2_BUILT_MAGIC;
    FILE *file = fopen(path, "wb");
    bool ok = file && fwrite(table, sizeof *table, 1, file) == 1;
    u64 need = 64ull << 20, offset = sizeof *table;
    const u32 dir = n ? n->packages[package].exefs : 0;
    for (unsigned k = 0; ok && k < sizeof names / sizeof names[0]; k++) {
        u32 entry;
        if (!(n ? nup_lookup(n, dir, names[k], &entry) : nsp_lookup(nsp, names[k], &entry))) continue;
        if (table->count == NX2_BUILT_MAX_MODULES) { ok = false; break; }
        progress(context, "Preparing game code", k, sizeof names / sizeof names[0]);
        Nx2BuiltModule *m = &table->modules[table->count];
        size_t size;
        u8 *raw = n ? nup_read(n, entry, &size) : nsp_read_module(nsp, entry, &size);
        u8 *image = NULL;
        ok = raw && load_nso(m, raw, size, &image);
        free(raw);
        if (ok && n && k == 0 && word(image) != 1) ok = false;
        if (ok) ok = fwrite(image, 1, m->image_size, file) == m->image_size;
        free(image);
        if (!ok) {
            nx2_log("[build] cannot prepare NSO %s (invalid module or unsupported compression)\n", names[k]);
            break;
        }
        snprintf(m->name, sizeof m->name, "%s", names[k]);
        m->offset = offset;
        offset += m->image_size;
        need += (m->end + 0x2fffffull) & ~0x1fffffull;
        table->count++;
    }
    ok = ok && table->count >= 2 && !strcmp(table->modules[0].name, "main") &&
         !strcmp(table->modules[table->count - 1].name, "sdk") &&
         fseeko(file, 0, SEEK_SET) == 0 && fwrite(table, sizeof *table, 1, file) == 1;
    if (file && fclose(file)) ok = false;
    free(table);
    if (ok) *reserve = need;
    return ok;
}

bool nup_build_modules(Nup *n, u32 package, const char *path, u64 *reserve,
                       Nx2BuildProgress progress, void *context) {
    return build_modules(n, package, NULL, path, reserve, progress, context);
}

bool nsp_build_modules(const Nsp *nsp, const char *path, u64 *reserve,
                       Nx2BuildProgress progress, void *context) {
    return build_modules(NULL, 0, nsp, path, reserve, progress, context);
}
#endif
