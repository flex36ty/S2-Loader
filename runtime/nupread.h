// SPDX-License-Identifier: MIT
#pragma once
#include <switch.h>
#include "nx2.h"

typedef struct {
    u64 title, facts_at;
    u32 root, exefs, romfs, version, facts_size;
    u8 kind;
} NupPackage;

typedef struct {
    const char *name;
    u32 length, index;
    bool directory;
} NupEntry;

typedef struct Nup Nup;

struct Nup {
    FsFile file;
    FsFile *parts;           // Part 002 and later, when the NUP is split.
    u64 size, part_size;
    u32 extra_parts;
    u8 *toc;
    const u8 *dirs, *files, *children, *names;
    size_t toc_size, names_size, children_count;
    NupPackage *packages;
    u32 packages_n, dirs_n, files_n;
    u8 digest[32];
};

typedef bool (*NupSink)(void *context, const void *data, size_t size);

typedef struct {
    u64 size, offset, packed;
    u8 codec;
} NupFile;

enum { NUP_INCOMPLETE_SPLIT = -6 };
size_t nup_name_length(const char *name);
int nup_open(const char *path, Nup **out);
void nup_close(Nup *n);
bool nup_entry(const Nup *n, u32 dir, u32 child, NupEntry *out);
bool nup_children(const Nup *n, u32 dir, u32 *count);
bool nup_lookup(Nup *n, u32 dir, const char *name, u32 *file);
bool nup_file_size(const Nup *n, u32 file, u64 *size);
bool nup_file_info(const Nup *n, u32 file, NupFile *entry);
bool nup_read_bytes(const Nup *n, u64 offset, void *out, size_t size);
bool nup_stream(const Nup *n, u32 file, NupSink write, void *context);
void *nup_read(Nup *n, u32 file, size_t *size);
bool nup_title(Nup *n, u32 package, char *out, size_t size);
u64 nup_title_id(const NupPackage *package);
int nup_program(Nup *n, u32 *package);

#ifdef NX2_LAUNCHER
struct BTree;
int nx2_ipc(struct BTree *tree, void *session, u8 *message);
void nx2_ipc_answer(u8 *message, u32 result, const u8 *raw, u32 raw_size, u32 object);
#endif
