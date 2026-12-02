// SPDX-License-Identifier: MIT
#pragma once
#include "nupread.h"
#include "nspread.h"

typedef void (*Nx2BuildProgress)(void *context, const char *phase, u64 done, u64 total);

bool nup_build_modules(Nup *n, u32 package, const char *path, u64 *reserve,
                       Nx2BuildProgress progress, void *context);
bool nsp_build_modules(const Nsp *nsp, const char *path, u64 *reserve,
                       Nx2BuildProgress progress, void *context);
bool nup_build_rom_index(Nup *n, u32 package, const char *path, u64 *memory);
const char *nup_build_port(const char *nup_path, const char *port_path, const char *title, bool replace,
                           Nx2BuildProgress progress, void *context);
const char *nsp_build_port(const char *nsp_path, const char *port_path, const char *title, bool replace,
                           Nx2BuildProgress progress, void *context);
bool nsp_first_seen(const u8 *digest, const char *title, bool tried);
void nx2_game_folder(char *out, u64 id, const char *title);  // its folder in /switch/s2loader/data (runtime/gamefolder.h)
