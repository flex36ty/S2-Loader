// SPDX-License-Identifier: MIT
#pragma once
#include <switch.h>
#include "nx2.h"

#define NX2_TEMPLATE_DIR NX2_DATA_PATH "/nx2-title-id-000"
#define NX2_TEMPLATE_CONFIG "NX2PORTCONFv004"
#define NX2_DIRECT_BUILD_ID "NUPG"
#define NX2_AUDIO_PORT_TAG "NX2A"
#define NX2_MKW_TITLE_ID 0x0400c3f00006e000ull
#define NX2_POKOPIA_TITLE_ID 0x0400a3a01ee4c000ull
#define NX2_BUILT_MAGIC 0x31424d4e
#define NX2_BUILT_MAX_MODULES 7
#define NX2_BUILT_MAX_SVCS 165

typedef struct {
    u64 offset;
    char name[12];
    u32 image_size, text_size, ro_off, ro_size, data_off, end;
    u32 mod0, dynamic, module_object, dynsym, nsyms, dynstr, dynstr_size;
    u32 nsvcs, svcs[2 * NX2_BUILT_MAX_SVCS];
} Nx2BuiltModule;

typedef struct {
    u32 magic, count;
    Nx2BuiltModule modules[NX2_BUILT_MAX_MODULES];
} Nx2BuiltHeader;

typedef struct {
    char marker[16];
    u64 reserve;
    u64 game_mb;
    u64 title_id;
    char nup_path[FS_MAX_PATH];
    u8 nsp;  // (1: its files are read by nspread.c, and its code is a Switch game's; 2: so read, its code a Switch 2 game's)
    u8 nsp_digest[32];
    // The game's code is a Switch game's, whatever its files came in: its graphics go through the port's own renderer, since
    // its SDK's driver asks the system for a service (nvdrv) a port isn't given. An NSP's always is; a NUP's may be (a game
    // sold as a "Switch 2 Edition" had a Switch game's SDK in a NUP, was left to that SDK's graphics, and ended itself as
    // they began; log, 2026-11-26).
    u8 compat;
    char home[160], logs[160];  // the game's folder and its log folder, "sdmc:/switch/s2loader/data/<name>_<id>" (gamefolder.h)
} Nx2BuiltConfig;
#define NX2_SWITCH1_CODE (nx2_built_config.nsp == 1 || nx2_built_config.compat)

#ifdef NX2_BUILT_NUP
extern const volatile Nx2BuiltConfig nx2_built_config;
bool nx2_open_built_modules(void);
bool nx2_read_built_image(unsigned index, void *out, size_t size);
void nx2_close_built_modules(void);
#endif
