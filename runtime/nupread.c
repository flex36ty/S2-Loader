// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zstd.h>
#include "nupread.h"

static u32 r32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u64 r64(const u8 *p) { return (u64)r32(p) | (u64)r32(p + 4) << 32; }

static bool span(u64 offset, u64 length, u64 end) {
    return offset <= end && length <= end - offset;
}

size_t nup_name_length(const char *name) {
    size_t length = strlen(name);
    if (length > 8 && !strcmp(name + length - 4, ".001")) length -= 4;
    return length > 4 && !strncasecmp(name + length - 4, ".nup", 4) ? length - 4 : 0;
}

static bool read_file(const FsFile *file, u64 offset, void *out, size_t size) {
    u64 got = 0;
    return R_SUCCEEDED(fsFileRead((FsFile *)file, (s64)offset, out, size, FsReadOption_None, &got)) && got == size;
}

bool nup_read_bytes(const Nup *n, u64 offset, void *out, size_t size) {
    if (!span(offset, size, n->size)) return false;
    if (!n->part_size) return read_file(&n->file, offset, out, size);
    u8 *dest = out;
    while (size) {
        const u64 part = offset / n->part_size, at = offset % n->part_size;
        const u64 available = n->part_size - at;
        const size_t take = available < size ? (size_t)available : size;
        const FsFile *file = part ? &n->parts[part - 1] : &n->file;
        if (!read_file(file, at, dest, take)) return false;
        offset += take;
        dest += take;
        size -= take;
    }
    return true;
}

static bool open_split_parts(Nup *n, FsFileSystem *sd, char *path, size_t base_length, u64 total) {
    const u64 part_size = n->size;
    if (total < part_size || part_size > UINT32_MAX) return false;
    const u64 count = (total - 1) / part_size + 1;
    if (count > 999) return false;
    if (count > 1) {
        n->parts = calloc(count - 1, sizeof *n->parts);
        if (!n->parts) return false;
    }
    for (unsigned i = 1; i < count; i++) {
        snprintf(path + base_length, sizeof ".001", ".%03u", i + 1);
        FsFile *file = &n->parts[i - 1];
        if (R_FAILED(fsFsOpenFile(sd, path, FsOpenMode_Read, file))) return false;
        n->extra_parts++;
        const u64 remaining = total - i * part_size;
        const u64 expected = remaining < part_size ? remaining : part_size;
        s64 size;
        if (R_FAILED(fsFileGetSize(file, &size)) || size != (s64)expected) return false;
    }
    n->part_size = part_size;
    n->size = total;
    return true;
}

#define read_at nup_read_bytes

int nup_open(const char *path, Nup **out) {
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    if (!strncmp(path, "sdmc:/", 6)) path += 5;
    Nup *n = calloc(1, sizeof *n);
    if (!n) return -1;
    if (!sd || *path != '/') {
        free(n);
        return -2;
    }
    char part_path[FS_MAX_PATH];
    const size_t length = strlen(path), stem = nup_name_length(path);
    const bool first_part = stem && length == stem + 8;
    const bool split = first_part || R_FAILED(fsFsOpenFile(sd, path, FsOpenMode_Read, &n->file));
    const size_t base_length = first_part ? length - 4 : length;
    if (split) {
        if (!stem || base_length >= sizeof part_path - 4) {
            free(n);
            return -2;
        }
        memcpy(part_path, path, base_length);
        memcpy(part_path + base_length, ".001", sizeof ".001");
        if (R_FAILED(fsFsOpenFile(sd, part_path, FsOpenMode_Read, &n->file))) {
            free(n);
            return -2;
        }
    }
    int error = split ? NUP_INCOMPLETE_SPLIT : -3;
    u8 head[0x80];
    s64 size;
    if (R_FAILED(fsFileGetSize(&n->file, &size)) || size < (s64)sizeof head) goto fail;
    n->size = size;
    if (!read_at(n, 0, head, sizeof head) || memcmp(head, "NUP\1", 4)) goto fail;
    const u64 declared_size = r64(head + 0x40);
    if (split) {
        if (!open_split_parts(n, sd, part_path, base_length, declared_size)) goto fail;
    } else if (declared_size && declared_size != n->size) goto fail;
    const u64 toc_at = r64(head + 8), toc_size = r64(head + 0x10);
    error = -4;
    if (toc_size < 0x30 || toc_size > (64u << 20) || !span(toc_at, toc_size, n->size)) goto fail;
    n->toc = malloc(toc_size);
    if (!n->toc || !read_at(n, toc_at, n->toc, toc_size) || memcmp(n->toc, "TOC\1", 4)) goto fail;
    n->toc_size = toc_size;
    sha256CalculateHash(n->digest, n->toc, toc_size);
    if (memcmp(n->digest, head + 0x18, sizeof n->digest)) goto fail;

    const u8 *t = n->toc;
    const u64 packages = r32(t + 4), dirs = r64(t + 8), files = r64(t + 0x10);
    const u64 names_at = r64(t + 0x18), names_size = r64(t + 0x20);
    error = -5;
    if (!packages || packages > 64 || !dirs || dirs > (1u << 20) || files > (1u << 20)) goto fail;
    const u64 dirs_at = 0x30 + packages * 0x40;
    const u64 files_at = dirs_at + dirs * 0x18, children_at = files_at + files * 0x50;
    if (children_at > names_at || !span(names_at, names_size, toc_size)) goto fail;
    n->dirs = t + dirs_at;
    n->files = t + files_at;
    n->children = t + children_at;
    n->children_count = (names_at - children_at) / 4;
    n->names = t + names_at;
    n->names_size = names_size;
    n->dirs_n = dirs;
    n->files_n = files;
    n->packages_n = packages;
    n->packages = calloc(packages, sizeof(*n->packages));
    if (!n->packages) goto fail;
    for (u32 i = 0; i < packages; i++) {
        const u8 *p = t + 0x30 + i * 0x40;
        n->packages[i] = (NupPackage){
            .title = r64(p), .root = r32(p + 8), .exefs = r32(p + 0x0c), .romfs = r32(p + 0x10),
            .version = r32(p + 0x14), .kind = p[0x18], .facts_at = r64(p + 0x20), .facts_size = r32(p + 0x28),
        };
    }
    *out = n;
    return 0;
fail:
    nup_close(n);
    return error;
}

bool nup_children(const Nup *n, u32 dir, u32 *count) {
    if (dir >= n->dirs_n) return false;
    const u8 *folder = n->dirs + dir * 0x18;
    *count = r32(folder + 12);
    return span(r32(folder + 8), *count, n->children_count);
}

bool nup_entry(const Nup *n, u32 dir, u32 child, NupEntry *out) {
    u32 count;
    if (!nup_children(n, dir, &count) || child >= count) return false;
    const u32 first = r32(n->dirs + dir * 0x18 + 8);
    const u32 id = r32(n->children + ((size_t)first + child) * 4);
    const bool directory = id < n->dirs_n;
    const u32 index = directory ? id : id - n->dirs_n;
    if (!directory && index >= n->files_n) return false;
    const u8 *record = directory ? n->dirs + index * 0x18 : n->files + index * 0x50;
    const u32 offset = r32(record), length = r32(record + 4);
    if (!length || !span(offset, length, n->names_size)) return false;
    const char *name = (const char *)n->names + offset;
    if (memchr(name, 0, length) || memchr(name, '/', length)) return false;
    *out = (NupEntry){name, length, index, directory};
    return true;
}

bool nup_lookup(Nup *n, u32 dir, const char *name, u32 *file) {
    NupEntry e;
    const size_t length = strlen(name);
    for (u32 i = 0; nup_entry(n, dir, i, &e); i++) {
        if (!e.directory && e.length == length && !memcmp(e.name, name, length)) {
            if (file) *file = e.index;
            return true;
        }
    }
    return false;
}

bool nup_file_size(const Nup *n, u32 file, u64 *size) {
    if (file >= n->files_n) return false;
    *size = r64(n->files + file * 0x50 + 8);
    return true;
}

bool nup_file_info(const Nup *n, u32 file, NupFile *entry) {
    if (file >= n->files_n) return false;
    const u8 *record = n->files + file * 0x50;
    *entry = (NupFile){r64(record + 8), r64(record + 16), r64(record + 24), record[0x40]};
    return span(entry->offset, entry->packed, n->size) && entry->codec <= 1 &&
           (entry->codec || entry->size == entry->packed);
}

bool nup_stream(const Nup *n, u32 file, NupSink write, void *context) {
    NupFile info;
    if (!nup_file_info(n, file, &info)) return false;
    const u8 *record = n->files + file * 0x50;
    const u64 plain = info.size, offset = info.offset, packed = info.packed;
    const u8 codec = info.codec;
    if (!plain && !packed) return true;

    const size_t chunk = 1 << 20;
    u8 *input = malloc(chunk), *output = codec ? malloc(chunk) : NULL;
    ZSTD_DStream *decoder = codec ? ZSTD_createDStream() : NULL;
    bool ok = input && (!codec || (output && decoder && !ZSTD_isError(ZSTD_initDStream(decoder))));
    Sha256Context hash;
    sha256ContextCreate(&hash);
    u64 written = 0;
    size_t remaining = codec ? 1 : 0;
    for (u64 at = 0; ok && at < packed;) {
        const size_t take = packed - at < chunk ? (size_t)(packed - at) : chunk;
        if (!read_at(n, offset + at, input, take)) { ok = false; break; }
        at += take;
        if (!codec) {
            sha256ContextUpdate(&hash, input, take);
            ok = write(context, input, take);
            written += take;
            continue;
        }
        ZSTD_inBuffer in = {input, take, 0};
        do {
            ZSTD_outBuffer out = {output, chunk, 0};
            const size_t before = in.pos;
            remaining = ZSTD_decompressStream(decoder, &out, &in);
            if (ZSTD_isError(remaining) || out.pos > plain - written || (in.pos == before && !out.pos)) {
                ok = false;
                break;
            }
            sha256ContextUpdate(&hash, output, out.pos);
            ok = write(context, output, out.pos);
            written += out.pos;
            if (out.pos < chunk && in.pos == in.size) break;
        } while (ok && (in.pos < in.size || (remaining && at == packed)));
    }
    u8 digest[32];
    sha256ContextGetHash(&hash, digest);
    ZSTD_freeDStream(decoder);
    free(output);
    free(input);
    return ok && written == plain && !remaining && !memcmp(digest, record + 32, sizeof digest);
}

static bool copy_bytes(void *context, const void *data, size_t size) {
    u8 **dest = context;
    memcpy(*dest, data, size);
    *dest += size;
    return true;
}

void *nup_read(Nup *n, u32 file, size_t *size) {
    u64 length;
    if (!nup_file_size(n, file, &length) || length > (256u << 20)) return NULL;
    u8 *data = malloc(length ? length : 1), *next = data;
    if (!data || !nup_stream(n, file, copy_bytes, &next)) {
        free(data);
        return NULL;
    }
    *size = length;
    return data;
}

u64 nup_title_id(const NupPackage *p) {
    return p->kind == 1 && (p->title & 0xfff) == 0x800 ? p->title - 0x800 : p->title;
}

static bool read_fact(Nup *n, const NupPackage *p, u64 *at, u32 *kind, u32 *length) {
    u8 header[8];
    if (!span(p->facts_at, p->facts_size, n->size) || !span(*at, sizeof header, p->facts_size) ||
        !read_at(n, p->facts_at + *at, header, sizeof header)) return false;
    *kind = r32(header) & 0xffff;
    *length = r32(header + 4);
    *at += sizeof header;
    return span(*at, *length, p->facts_size);
}

static int first_fact_in(Nup *n, const NupPackage *p) {
    u32 kind, length;
    for (u64 at = 0; read_fact(n, p, &at, &kind, &length); at += length) {
        u8 magic[4];
        if (length >= sizeof magic && read_at(n, p->facts_at + at, magic, sizeof magic) &&
            !memcmp(magic, "META", sizeof magic)) return kind;
    }
    return -1;
}

static bool title_from_facts(Nup *n, const NupPackage *p, char *out, size_t size) {
    const int first = first_fact_in(n, p);
    const u32 first_fact = first < 0 ? 0 : (u32)first;
    u64 nacp = 0;
    u32 nacp_size = 0, kind, length;
    for (u64 at = 0; read_fact(n, p, &at, &kind, &length); at += length) {
        if (kind == first_fact + 4 && length) {
            const size_t take = length < size - 1 ? length : size - 1;
            if (!read_at(n, p->facts_at + at, out, take)) return false;
            out[take] = 0;
            if (out[0]) return true;
        }
        if (kind == first_fact + 1 && length >= 0x300) nacp = p->facts_at + at, nacp_size = length;
    }
    for (u32 language = 0; language < 16 && (language + 1) * 0x300 <= nacp_size; language++) {
        const size_t take = size - 1 < 0x200 ? size - 1 : 0x200;
        if (!read_at(n, nacp + (u64)language * 0x300, out, take)) return false;
        out[take] = 0;
        if (out[0]) return true;
    }
    return false;
}

bool nup_title(Nup *n, u32 package, char *out, size_t size) {
    if (package >= n->packages_n || size < 2) return false;
    const u64 id = nup_title_id(&n->packages[package]);
    if (title_from_facts(n, &n->packages[package], out, size)) return true;
    for (u32 i = 0; id && i < n->packages_n; i++)
        if (i != package && n->packages[i].kind <= 1 && nup_title_id(&n->packages[i]) == id &&
            title_from_facts(n, &n->packages[i], out, size)) return true;
    const char *name = id == 0x0400c3f00006e000 ? "Mario Kart World" :
                       id == 0x0400a3a01ee4c000 ? "Pokemon Pokopia" : NULL;
    if (name) snprintf(out, size, "%s", name);
    return name != NULL;
}

int nup_program(Nup *n, u32 *package) {
    int best = -1;
    for (u32 i = 0; i < n->packages_n; i++) {
        if (n->packages[i].kind > 1 || !nup_lookup(n, n->packages[i].exefs, "main", NULL)) continue;
        if (best < 0 || n->packages[i].version > n->packages[best].version ||
            (n->packages[i].version == n->packages[best].version && n->packages[i].kind < n->packages[best].kind))
            best = (int)i;
    }
    if (best < 0) return -1;
    *package = (u32)best;
    return 0;
}

void nup_close(Nup *n) {
    fsFileClose(&n->file);
    for (u32 i = 0; i < n->extra_parts; i++) fsFileClose(&n->parts[i]);
    free(n->parts);
    free(n->packages);
    free(n->toc);
    free(n);
}
