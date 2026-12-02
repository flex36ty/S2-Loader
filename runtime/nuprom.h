// SPDX-License-Identifier: MIT
#pragma once
#include "nupread.h"

#define NX2_ROM_INDEX_PATH "romfs.nup-index"
#define NX2_ROM_INDEX_MAGIC 0x3252494e
#define NX2_ROM_DATA_START 0x200
#define NX2_ROM_MAX_FILES (1u << 20)
#define NX2_ROM_MAX_TABLES (128u << 20)
#define NX2_ROM_DECODER_ALLOWANCE (16ull << 20)
#define NX2_ROM_LARGE_CACHE_EXTRA (48ull << 20)
#define NX2_ROM_MAX_CACHE_EXTRA (88ull << 20)
#define NX2_ROM_LARGE_STREAMS 4

typedef struct {
    u64 size, tables_at;
    u32 magic, count;
    u8 digest[32];
    u64 header[NX2_ROM_DATA_START / sizeof(u64)];
} NupRomIndex;

typedef struct {
    u64 at, size;
    u32 file, reserved;
} NupRomSpan;

bool nup_rom_open(const char *nup, const char *index, u64 title_id, s64 *size);
u32 nup_rom_read(u64 offset, void *out, u64 length, u64 *got);

#ifdef NX2_BUILT_NUP
extern unsigned nx2_nup_stream_limit;
#endif
