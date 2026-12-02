// SPDX-License-Identifier: MIT
// Which of a game's files it is reading, for the screen shown as it loads (nvn2.c): the game asks for places in its data, and the data's own
// table says which file each is in. The table is read once, by a thread of its own. Plain C, so that it can be run on a computer (build/t221.py).
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
enum { ROMSEEN = 256 };
// (the last places asked for, put here by whoever reads: rom.c)
extern uint64_t nx2_rom_seen_at[ROMSEEN];
extern volatile uint32_t nx2_rom_seen_count;
typedef struct {
    uint64_t at, size;
    uint32_t row;
} RomName;
static struct {
    uint8_t *files, *dirs;
    uint64_t files_size, dirs_size;
    RomName *list;
    uint32_t count;
    volatile int ready;
} romnames;
static uint32_t romnames_32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t romnames_64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static int romnames_order(const void *a, const void *b) {
    const uint64_t x = ((const RomName *)a)->at, y = ((const RomName *)b)->at;
    return x < y ? -1 : x > y;
}
static int romnames_open(int (*read)(uint64_t at, void *to, uint64_t size)) {
    uint64_t head[10];
    if (!read(0, head, sizeof head) || head[0] != 0x50 || head[8] < 0x20 || head[8] > 128u << 20 || head[4] > 32u << 20) return 0;
    uint8_t *files = malloc(head[8]), *dirs = head[4] >= 0x18 ? malloc(head[4]) : NULL;
    RomName *list = NULL;
    uint32_t count = 0, room = 0;
    int ok = files && read(head[7], files, head[8]);
    if (ok && dirs && !read(head[3], dirs, head[4])) free(dirs), dirs = NULL;
    for (uint64_t at = 0; ok && at + 0x20 <= head[8];) {
        const uint32_t length = romnames_32(files + at + 0x1C);
        const uint64_t size = romnames_64(files + at + 0x10);
        if (length > head[8] - at - 0x20) break;
        if (size && length) {
            if (count == room) {
                RomName *more = realloc(list, (size_t)(room = room ? room * 2 : 4096) * sizeof *more);
                if (!more) { ok = 0; break; }
                list = more;
            }
            list[count].at = head[9] + romnames_64(files + at + 8), list[count].size = size, list[count].row = (uint32_t)at, count++;
        }
        at += 0x20 + ((uint64_t)length + 3) / 4 * 4;
    }
    if (!ok || !count) {
        free(files), free(dirs), free(list);
        return 0;
    }
    qsort(list, count, sizeof *list, romnames_order);
    romnames.files = files, romnames.files_size = head[8], romnames.dirs = dirs, romnames.dirs_size = dirs ? head[4] : 0, romnames.list = list, romnames.count = count;
    __atomic_store_n(&romnames.ready, 1, __ATOMIC_RELEASE);
    return 1;
}
// which file has this place (-1: none)
static int romnames_find(uint64_t at) {
    uint32_t lo = 0, hi = romnames.count;
    while (lo < hi) {  // (the first that begins after it)
        const uint32_t mid = (lo + hi) / 2;
        if (romnames.list[mid].at <= at) lo = mid + 1;
        else hi = mid;
    }
    return lo && at - romnames.list[lo - 1].at < romnames.list[lo - 1].size ? (int)lo - 1 : -1;
}
// its name with the folders it is in; of a long one, the end
static void romnames_path(int which, char *out, size_t size) {
    char path[512];
    size_t at = sizeof path - 1;
    const uint8_t *row = romnames.files + romnames.list[which].row;
    path[at] = 0;
    uint32_t length = romnames_32(row + 0x1C), parent = romnames_32(row);
    const uint8_t *name = row + 0x20;
    for (int deep = 0; deep < 24; deep++) {
        if (length > at) name += length - at, length = (uint32_t)at;
        at -= length, memcpy(path + at, name, length);
        if (!at || !romnames.dirs || (uint64_t)parent + 0x18 > romnames.dirs_size) break;
        const uint8_t *dir = romnames.dirs + parent;
        length = romnames_32(dir + 0x14);
        if (!length || length > romnames.dirs_size - parent - 0x18) break;  // (the root has no name)
        path[--at] = '/';
        name = dir + 0x18, parent = romnames_32(dir);
    }
    for (char *c = path + at; *c; c++)
        if ((uint8_t)*c < 32 || (uint8_t)*c > 126) *c = '?';
    const size_t whole = sizeof path - 1 - at;
    if (size < 8) { if (size) *out = 0; return; }
    if (whole < size) memcpy(out, path + at, whole + 1);
    else memcpy(out, "...", 3), memcpy(out + 3, path + sizeof path - 1 - (size - 4), size - 3);
}
// the files read last, no two alike, the newest first: which of the list each is
static int romnames_last(int *out, int most) {
    int n = 0;
    if (!__atomic_load_n(&romnames.ready, __ATOMIC_ACQUIRE)) return 0;
    const uint32_t count = nx2_rom_seen_count;
    for (uint32_t k = 1; k <= ROMSEEN && k <= count && n < most; k++) {
        const int f = romnames_find(nx2_rom_seen_at[(count - k) % ROMSEEN]);
        int there = f < 0;
        for (int i = 0; i < n; i++) there |= out[i] == f;
        if (!there) out[n++] = f;
    }
    return n;
}
