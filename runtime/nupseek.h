// SPDX-License-Identifier: MIT
#pragma once
#include "nupread.h"

enum { NUP_SEEK_MIN_SIZE = 256 << 20 };
typedef struct NupSeek NupSeek;

#ifdef NX2_LAUNCHER
#include "nupbuild.h"
u64 nup_seek_prepare(Nup *n, u32 file, const char *folder, Nx2BuildProgress progress, void *context);
#endif

#ifdef NX2_BUILT_NUP
typedef enum { NUP_SEEK_ERROR, NUP_SEEK_OK, NUP_SEEK_USE_STREAM } NupSeekResult;
NupSeek *nup_seek_open(const Nup *n, u32 file, const char *folder);
void nup_seek_close(NupSeek *seek);
bool nup_seek_needs_stream(const NupSeek *seek);
NupSeekResult nup_seek_read(const NupSeek *seek, const Nup *n, u64 offset, u8 *out, size_t *size, u8 *scratch, size_t capacity);
#endif
