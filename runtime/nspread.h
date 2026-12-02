// SPDX-License-Identifier: MIT
#pragma once
#include <switch.h>

#define NSP_KEYS_PATH "sdmc:/switch/prod.keys"
#define NSP_DIRECT_BUILD_ID "NSP7"
#define NCA_DIRECT_BUILD_ID "NCA1"

typedef struct Nsp Nsp;
typedef struct {
    u64 title_id, rom_size;
    u32 version;
    bool loose_archives;
    u8 digest[32];
} NspInfo;

const char *nsp_open(const char *path, Nsp **out, NspInfo *info);
void nsp_close(Nsp *nsp);
bool nsp_lookup(const Nsp *nsp, const char *name, u32 *file);
void *nsp_read_module(const Nsp *nsp, u32 file, size_t *size);
// A package's name (0x201 bytes) and its picture, a JPEG (to be freed): either may be NULL. Only what is asked for is read.
bool nsp_control(const char *path, char *title, u8 **icon, size_t *icon_size);
// How large the data is as it is read; a dump whose files lie in a folder is gone through for it (0: it couldn't be).
u64 nsp_rom_size(Nsp *nsp);
// One of Game Vault's decrypted dumps: 1 two images, 2 the files themselves; 0 none.
int nsp_vault_kind(const char *path);
bool nsp_read_rom(const Nsp *nsp, u64 offset, void *out, size_t size);
