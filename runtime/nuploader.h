// SPDX-License-Identifier: MIT
// A port that takes its game from a .nup on the card (tools/build.py --nup): where each module's pieces lie in the container,
// and what relocating them needs. tools/nupmodules.py writes the table; nuploader.c maps and relocates from it.
// (Only stdint.h is pulled in: nupread.h has already brought in switch.h, and nx2.h of this tree has no guard of its own.)
#pragma once
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

typedef struct {
    u32 name_off;   // in the module's names blob
    u16 shndx;      // the section it is in (0 undefined, 1 text, 2 rodata, 3 data, 4 bss)
    u8  info;
} NupSym;

typedef struct {
    u32 at, type, sym, addend;   // a RELA, as the module holds it: offset, kind, symbol, addend
} NupRel;

typedef struct {
    const char *name;
    u32 text_at, text_size, ro_at, ro_size, data_at, data_size, bss_size, nsyms;
    u32 mod0, dynamic, module_object;
    const char *names;           // \0 separated, one per NupSym
    const NupSym *syms;
    const NupRel *rels;
    u32 nrels;
    const u32 *svcs;
    u32 nsvcs;
} NupModule;

typedef struct {
    u32 count, header;           // (header: 3, as the loader takes it)
    const NupModule *modules;
} NupModuleTable;

extern const NupModuleTable nup_game_modules;

/// The container this run uses (the launcher gives the chosen dump; a port alone finds its own).
void nx2_nup_path(const char *path);

/// Maps the container's modules and relocates them. 0 on success.
int nx2_load_from_nup(void);
