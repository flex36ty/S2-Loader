// SPDX-License-Identifier: MIT
// A game's compiled shaders, found in its own files before it is run: the container Nintendo's tools write (BNSH: a list of variations, each
// with a program of a shader per stage), wherever it lies: in a file by itself, in a shader archive (.bfsha), an effects' file or a model,
// in an archive of files (SARC), packed with zstd or Yaz0 or not. (The layouts are as nxnative's shader_split.py reads them, and its notes;
// MIT. The code is this port's.) Nothing of the system's is used: build/t204.c runs it on a PC.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *data, *control;
    uint32_t data_size, control_size;
} ScanStage;
typedef struct {
    // a variation's shaders, by stage: vertex, two of tessellation, geometry, fragment, compute (data: NULL where there is none)
    int (*found)(void *arg, const ScanStage stage[6]);  // (0: no more is wanted)
    size_t (*unpack)(const uint8_t *data, size_t size, uint8_t **out, size_t limit);  // (zstd: the size, 0 when it can't be)
    void *arg;
    uint32_t containers, variations, packed, unreadable;
    int stopped;
} Scan;
enum { SCAN_UNPACKED_MAX = 256 << 20 };

static uint32_t scan32(const uint8_t *d) { uint32_t v; memcpy(&v, d, 4); return v; }
static uint64_t scan64(const uint8_t *d) { uint64_t v; memcpy(&v, d, 8); return v; }
static int scan_in(size_t size, uint64_t at, uint64_t length) { return at <= size && length <= size - at; }

static void scan_bnsh(Scan *s, const uint8_t *d, size_t size) {
    if (!scan_in(size, 0, 0x88) || memcmp(d + 0x60, "grsc", 4)) return;
    const uint32_t count = scan32(d + 0x7C);
    const uint64_t first = scan64(d + 0x80);
    if (count > 1u << 20 || !scan_in(size, first, (uint64_t)count * 0x40)) { s->unreadable++; return; }
    s->containers++;
    for (uint32_t v = 0; v < count && !s->stopped; v++) {
        const uint64_t program = scan64(d + first + 0x40 * (uint64_t)v + 0x10);
        if (!program) continue;
        if (!scan_in(size, program, 8 + 8 * 6)) { s->unreadable++; continue; }
        ScanStage stage[6];
        memset(stage, 0, sizeof stage);
        int any = 0;
        for (int k = 0; k < 6; k++) {
            const uint64_t code = scan64(d + program + 8 + 8 * k);
            if (!code) continue;
            if (!scan_in(size, code, 8 + 24)) { s->unreadable++; continue; }
            const uint64_t control = scan64(d + code + 8), data = scan64(d + code + 16);
            const uint32_t data_size = scan32(d + code + 24), control_size = scan32(d + code + 28);
            if (!scan_in(size, control, control_size) || !scan_in(size, data, data_size) || data_size < 0x80) { s->unreadable++; continue; }
            stage[k].data = d + data, stage[k].control = d + control, stage[k].data_size = data_size, stage[k].control_size = control_size, any = 1;
        }
        if (!any) continue;
        s->variations++;
        if (!s->found(s->arg, stage)) s->stopped = 1;
    }
}

// Yaz0: a byte of flags, then for each, from the top: a byte as it is, or how far back and how many
static uint8_t *scan_yaz0(const uint8_t *d, size_t size, size_t *out_size) {
    const uint32_t n = (uint32_t)d[4] << 24 | (uint32_t)d[5] << 16 | (uint32_t)d[6] << 8 | d[7];
    if (!n || n > SCAN_UNPACKED_MAX) return NULL;
    uint8_t *out = (uint8_t *)malloc(n);
    size_t at = 16, to = 0;
    uint32_t flags = 0, left = 0;
    while (out && to < n) {
        if (!left) {
            if (at >= size) break;
            flags = d[at++], left = 8;
        }
        if (flags & 0x80) {
            if (at >= size) break;
            out[to++] = d[at++];
        } else {
            if (at + 2 > size) break;
            const uint32_t back = ((uint32_t)(d[at] & 15) << 8 | d[at + 1]) + 1;
            uint32_t many = d[at] >> 4;
            at += 2;
            if (many) many += 2;
            else {
                if (at >= size) break;
                many = d[at++] + 0x12u;
            }
            if (back > to) break;
            while (many-- && to < n) out[to] = out[to - back], to++;
        }
        flags <<= 1, left--;
    }
    if (out && to < n) { free(out); out = NULL; }
    *out_size = n;
    return out;
}

static void scan_data(Scan *s, const uint8_t *d, size_t size, int depth) {
    if (size < 0x40 || depth > 6 || s->stopped) return;
    const uint32_t magic = scan32(d);
    if (magic == 0xFD2FB528 || magic == 0x307A6159 /* Yaz0 */) {
        uint8_t *plain = NULL;
        size_t n = 0;
        if (magic == 0x307A6159) plain = scan_yaz0(d, size, &n);
        else n = s->unpack(d, size, &plain, SCAN_UNPACKED_MAX);
        if (!plain || !n) s->unreadable++;
        else s->packed++, scan_data(s, plain, n, depth + 1);
        free(plain);
        return;
    }
    if (!memcmp(d, "SARC", 4) && scan32(d + 4) >> 16 == 0xFEFF) {
        const uint32_t header = scan32(d + 4) & 0xFFFF, data = scan32(d + 12);
        if (scan_in(size, header, 12) && !memcmp(d + header, "SFAT", 4)) {
            const uint32_t count = (uint32_t)d[header + 6] | (uint32_t)d[header + 7] << 8;
            for (uint32_t k = 0; k < count && !s->stopped; k++) {
                const uint64_t node = header + 12 + 16ull * k;
                if (!scan_in(size, node, 16)) break;
                const uint32_t from = scan32(d + node + 8), to = scan32(d + node + 12);
                if (to <= from || !scan_in(size, (uint64_t)data + from, to - from)) continue;
                const uint8_t *m = d + data + from;
                uint8_t *even = NULL;
                if ((uintptr_t)m & 7 && (even = (uint8_t *)malloc(to - from))) memcpy(even, m, to - from), m = even;  // (so that it begins on eight)
                scan_data(s, m, to - from, depth + 1);
                free(even);
            }
            return;
        }
    }
    for (size_t at = 0; at + 0x88 <= size && !s->stopped; at += 8)
        if (scan64(d + at) == 0x48534E42ull /* BNSH */) scan_bnsh(s, d + at, size - at);
}

// What a file is worth looking into, by its name: 1 first (shaders by name), 2 after (what may hold them), 0 not at all.
static int scan_has(const char *name, const char *what) {
    const size_t n = strlen(what);
    for (; *name; name++) {
        size_t k = 0;
        while (k < n && name[k] && (name[k] | 32) == (what[k] | 32)) k++;
        if (k == n) return 1;
    }
    return 0;
}
static int scan_worth(const char *name) {
    static const char *const never[] = {".bntx", ".bphsh", ".bphsc", ".bwav", ".bfwav", ".bfstm", ".bfsar", ".bars", ".webm", ".mp4", ".byml", ".json", ".msbt", ".txt",
                                        ".hght", ".mate", ".extm", ".bk2", ".wem", ".bank", ".ogg", ".opus", ".png", ".bfttf", ".bffnt", ".ttf", ".lopus", ".fsb", ".anim."};
    static const char *const maybe[] = {".zs", ".szs", ".sarc", ".pack", ".blarc", ".bfres", ".arc", ".ptcl", ".bea", "nx_nvn", ".gsh", ".bin"};
    if (scan_has(name, "bfsha") || scan_has(name, "bnsh") || scan_has(name, "shader") || scan_has(name, "esetb") || scan_has(name, "agl_resource")) return 1;
    for (unsigned k = 0; k < sizeof never / sizeof *never; k++)
        if (scan_has(name, never[k])) return 0;
    for (unsigned k = 0; k < sizeof maybe / sizeof *maybe; k++)
        if (scan_has(name, maybe[k])) return 2;
    return 0;
}

// The files of a game's RomFS: every one's name, place and size, read from its table.
typedef struct {
    uint64_t at, size;
    uint8_t worth;
} ScanFile;
static uint32_t scan_files(int (*read)(uint64_t at, void *to, uint64_t size), ScanFile **out) {
    uint64_t head[10];
    *out = NULL;
    if (!read(0, head, sizeof head) || head[0] != 0x50 || head[8] < 0x20 || head[8] > 256u << 20) return 0;
    uint8_t *t = (uint8_t *)malloc(head[8]);
    if (!t || !read(head[7], t, head[8])) { free(t); return 0; }
    uint32_t count = 0, room = 0;
    for (uint64_t at = 0; at + 0x20 <= head[8];) {
        const uint32_t length = scan32(t + at + 0x1C);
        char name[300];
        if (length > head[8] - at - 0x20) break;
        const uint32_t keep = length < sizeof name - 1 ? length : (uint32_t)sizeof name - 1;
        memcpy(name, t + at + 0x20, keep), name[keep] = 0;
        const int worth = scan_worth(name);
        const uint64_t size = scan64(t + at + 0x10);
        if (worth && size >= 0x40 && size <= SCAN_UNPACKED_MAX) {
            if (count == room) {
                ScanFile *more = (ScanFile *)realloc(*out, (room = room ? room * 2 : 1024) * sizeof *more);
                if (!more) break;
                *out = more;
            }
            (*out)[count].at = head[9] + scan64(t + at + 8), (*out)[count].size = size, (*out)[count].worth = (uint8_t)worth, count++;
        }
        at += 0x20 + ((uint64_t)length + 3) / 4 * 4;
    }
    free(t);
    return count;
}
