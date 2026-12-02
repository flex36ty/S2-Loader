// SPDX-License-Identifier: MIT
// What a program with no game of its own has to answer, of what the runtime asks for one: the launcher (NX2_LAUNCHER), which
// lists the dumps on the card, and a port that takes its game from a .nup at run time (NX2_NUP, which maps the game's own
// modules from the container). Nothing of a game's files is linked into either.
#include "nupread.h"
#include <stddef.h>

#if defined(NX2_LAUNCHER) || defined(NX2_NUP)
// (the service hooks: both have no game linked. nx2_modules/nx2_images/nx2_map_modules come from the generated modules.c)
int nx2_ipc(struct BTree *tree, void *session, u8 *message) { (void)tree, (void)session, (void)message; return 0; }

#endif

#if defined(NX2_LAUNCHER)
// (the launcher has no game in its own link: these are its empty tables, and whole.c's entry)
const Nx2Image nx2_images[1];
const int nx2_whole = 0;
// (whole.c's table, which the launcher leaves out)
int nx2_map_modules(void) { return 0; }
// (the rest of it: of the link: its parts of the port, at their emptiest)
u32 nx2_audren_master, nx2_audio_master;
void nx2_vsync_tick(void) {}
void *nx2_main_handle;
struct nx2_nvn_mark nx2_nvn_ring[NX2_NVN_RING];
u32 nx2_nvn_ring_in;
void *nx2_override(const char *name) { (void)name; return NULL; }
void nx2_gl_config(void) {}
void nx2_host_capture(void) {}
int nx2_pac_test(void) { return 0; }
#endif
