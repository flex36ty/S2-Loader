// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum { NUP_PARALLEL_MIN = 2, NUP_PARALLEL_DEFAULT = 2, NUP_PARALLEL_MAX = 16, NUP_STREAMS_MAX = 8 };

typedef enum {
    NUP_AUDIO_AUTO, NUP_AUDIO_NATIVE, NUP_AUDIO_COMPAT, NUP_AUDIO_MODE_COUNT
} NupAudioMode;

unsigned nup_parallel_load(uint64_t title_id);
bool nup_parallel_save(uint64_t title_id, unsigned limit);
unsigned nup_parallel_next(unsigned limit, int by);  // (2, 4, 6, 16)
NupAudioMode nup_audio_load(uint64_t title_id);
bool nup_audio_save(uint64_t title_id, NupAudioMode mode);
bool nup_audio_native(uint64_t title_id, NupAudioMode mode);
const char *nup_audio_name(NupAudioMode mode);
// Which graphics a Switch game is run with: Eden's graphics core, which answers the game's own driver, or the port's own NVN over
// the host's OpenGL ("native"). Auto: Eden's, unless a file noeden is in the game's folder, as it was before there was a setting.
typedef enum { NUP_GRAPHICS_AUTO, NUP_GRAPHICS_EDEN, NUP_GRAPHICS_NATIVE, NUP_GRAPHICS_MODE_COUNT } NupGraphicsMode;
NupGraphicsMode nup_graphics_load(uint64_t title_id);
bool nup_graphics_save(uint64_t title_id, NupGraphicsMode mode);
const char *nup_graphics_name(NupGraphicsMode mode);

// The tools for finding faults, each one a setting of a game, each off unless chosen (they stop the game for moments, or seconds):
//   the frame capture: holding ZL and ZR in the game writes the next picture's commands to the game's log;
//   screenshots: the picture as shown is kept on the card every five seconds, forty at most;
//   target dumps: twice, in a picture of many draws, every large render target is kept on the card;
//   the freeze report: with no picture shown for four seconds, where the game's threads are is written to the log;
//   the crash log: each line of the log is on the card before the game goes on, so that a game the console closes for a
//   fault leaves its last lines (kept in memory, as they are otherwise, they are lost with it). The game runs slower.
typedef enum { NUP_DIAG_CAPTURE, NUP_DIAG_SHOTS, NUP_DIAG_DUMPS, NUP_DIAG_FREEZE, NUP_DIAG_CRASHLOG, NUP_DIAG_GLCACHE, NUP_DIAG_DRAWTHREAD, NUP_DIAG_FPS60, NUP_DIAG_PLAIN, NUP_DIAG_AUTO, NUP_DIAG_720P, NUP_DIAG_CLOCKS, NUP_DIAG_LATER, NUP_DIAG_PREPARE, NUP_DIAG_EARLY, NUP_DIAG_API, NUP_DIAG_LOW3D,
    NUP_DIAG_COUNT } NupDiag;
bool nup_diag_load(uint64_t title_id, int which);
bool nup_diag_save(uint64_t title_id, int which, bool on);
const char *nup_diag_name(int which);

// (and one that is no fault-finding tool but is kept with them, a setting of a game that is off unless chosen: the host OpenGL's
// own cache of compiled shaders, kept on the card in the game's folder, for a game that draws with OpenGL through the port's own
// graphics. What the host compiles when a shader is first drawn with is kept from one run to the next.)

