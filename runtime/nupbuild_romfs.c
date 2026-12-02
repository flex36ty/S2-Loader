// SPDX-License-Identifier: MIT
#ifdef NX2_LAUNCHER
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nupbuild.h"
#include "nuprom.h"

#define NONE UINT32_MAX
#define DATA_START NX2_ROM_DATA_START

typedef struct {
    char *path;
    u64 order;
    u32 source, length;
    bool directory;
    u32 table, parent, first_dir, first_file, sibling;
    u64 size, data_at;
} Node;

typedef struct {
    Node *items;
    u32 count, capacity;
} Tree;

static bool gather(const Nup *n, Tree *tree, u32 dir, u64 order, char *path, size_t prefix, unsigned depth) {
    u32 children;
    if (depth >= 64 || !nup_children(n, dir, &children)) return false;
    NupEntry entry;
    for (u32 i = 0; i < children; i++) {
        if (!nup_entry(n, dir, i, &entry)) return false;
        const size_t length = prefix + entry.length;
        if (length + 2 >= FS_MAX_PATH || tree->count >= (1u << 20)) return false;
        memcpy(path + prefix, entry.name, entry.length);
        path[length] = 0;
        if (tree->count == tree->capacity) {
            const u32 capacity = tree->capacity ? tree->capacity * 2 : 128;
            Node *items = realloc(tree->items, capacity * sizeof *items);
            if (!items) return false;
            tree->items = items;
            tree->capacity = capacity;
        }
        Node *node = &tree->items[tree->count++];
        *node = (Node){
            .path = strdup(path), .order = order, .source = entry.index, .length = entry.length,
            .directory = entry.directory, .first_dir = NONE, .first_file = NONE, .sibling = NONE,
        };
        if (!node->path) return false;
        if (entry.directory) {
            path[length] = '/';
            if (!gather(n, tree, entry.index, order, path, length + 1, depth + 1)) return false;
        } else if (!nup_file_size(n, entry.index, &node->size)) return false;
    }
    return true;
}

static int order_nodes(const void *a, const void *b) {
    const Node *x = a, *y = b;
    const int order = strcmp(x->path, y->path);
    if (order) return order;
    return (x->order > y->order) - (x->order < y->order);
}

static bool resolve_tree(Tree *tree) {
    qsort(tree->items, tree->count, sizeof *tree->items, order_nodes);
    Node *items = tree->items;
    u32 out = 0;
    for (u32 i = 0; i < tree->count;) {
        u32 next = i + 1;
        bool consistent = true;
        while (next < tree->count && !strcmp(items[i].path, items[next].path)) {
            consistent &= items[i].directory == items[next].directory;
            next++;
        }
        if (!consistent) return false;
        Node newest = items[next - 1];
        for (u32 j = i; j < next; j++) {
            if (j != next - 1) free(items[j].path);
            items[j].path = NULL;
        }
        items[out++] = newest;
        i = next;
    }
    tree->count = out;
    for (u32 i = out; i-- > 1;) {
        Node *node = &items[i];
        char parent[FS_MAX_PATH];
        const size_t length = strlen(node->path) - node->length;
        if (length) memcpy(parent, node->path, length - 1);
        parent[length ? length - 1 : 0] = 0;
        u32 lo = 0, hi = out;
        while (lo < hi) {
            const u32 mid = lo + (hi - lo) / 2;
            if (strcmp(items[mid].path, parent) < 0) lo = mid + 1;
            else hi = mid;
        }
        if (lo == out || strcmp(items[lo].path, parent)) return false;
        Node *dir = &items[lo];
        if (!dir->directory) return false;
        node->parent = dir - items;
        u32 *first = node->directory ? &dir->first_dir : &dir->first_file;
        node->sibling = *first;
        *first = i;
    }
    return true;
}

static u32 buckets(u32 count) {
    if (count < 3) return 3;
    if (count < 19) return count | 1;
    while (!(count % 2 && count % 3 && count % 5 && count % 7 && count % 11 && count % 13 && count % 17)) count++;
    return count;
}

static u32 name_hash(u32 parent, const char *name, u32 length) {
    u32 value = parent ^ 123456789;
    for (u32 i = 0; i < length; i++) value = ((value >> 5) | (value << 27)) ^ (u8)name[i];
    return value;
}

static void put32(u8 *out, u32 v) { memcpy(out, &v, sizeof v); }
static void put64(u8 *out, u64 v) { memcpy(out, &v, sizeof v); }

static bool write_index(const Nup *n, Tree *tree, const char *path, u64 *memory) {
    Node *items = tree->items;
    u32 dirs_count = 0, files_count = 0, dirs_size = 0, files_size = 0;
    u64 at = 0;
    for (u32 i = 0; i < tree->count; i++) {
        Node *node = &items[i];
        const u32 name_size = (node->length + 3) & ~3u;
        if (node->directory) {
            node->table = dirs_size;
            dirs_size += 24 + name_size;
            dirs_count++;
        } else {
            node->table = files_size;
            files_size += 32 + name_size;
            at = (at + 15) & ~15ull;
            if (node->size > (u64)INT64_MAX - at - (1u << 29)) return false;
            node->data_at = at;
            at += node->size;
            files_count++;
        }
    }
    if (!files_count || files_count > NX2_ROM_MAX_FILES) return false;
    const u32 dh_count = buckets(dirs_count), fh_count = buckets(files_count);
    const u64 names_at = DATA_START + ((at + 15) & ~15ull);
    const u64 total = names_at + 4ull * dh_count + dirs_size + 4ull * fh_count + files_size;
    if (total - names_at > NX2_ROM_MAX_TABLES) return false;
    u8 *dt = calloc(1, dirs_size), *ft = calloc(1, files_size);
    u32 *dh = malloc(dh_count * sizeof *dh), *fh = malloc(fh_count * sizeof *fh);
    NupRomSpan *spans = calloc(files_count, sizeof *spans);
    bool ok = dt && ft && dh && fh && spans;
    u32 file = 0;
    if (!ok) goto done;
    memset(dh, 0xff, dh_count * sizeof *dh);
    memset(fh, 0xff, fh_count * sizeof *fh);
    for (u32 i = 0; i < tree->count; i++) {
        const Node *node = &items[i];
        const char *name = node->path + strlen(node->path) - node->length;
        const u32 parent = items[node->parent].table;
        const u32 sibling = node->sibling == NONE ? NONE : items[node->sibling].table;
        const u32 hash = name_hash(parent, name, node->length);
        u8 *entry = (node->directory ? dt : ft) + node->table;
        put32(entry, parent);
        put32(entry + 4, sibling);
        if (node->directory) {
            const u32 bucket = hash % dh_count;
            put32(entry + 8, node->first_dir == NONE ? NONE : items[node->first_dir].table);
            put32(entry + 12, node->first_file == NONE ? NONE : items[node->first_file].table);
            put32(entry + 16, dh[bucket]);
            put32(entry + 20, node->length);
            memcpy(entry + 24, name, node->length);
            dh[bucket] = node->table;
        } else {
            const u32 bucket = hash % fh_count;
            NupFile info;
            if (!nup_file_info(n, node->source, &info)) { ok = false; goto done; }
            spans[file++] = (NupRomSpan){.at = DATA_START + node->data_at, .size = node->size, .file = node->source};
            put64(entry + 8, node->data_at);
            put64(entry + 16, node->size);
            put32(entry + 24, fh[bucket]);
            put32(entry + 28, node->length);
            memcpy(entry + 32, name, node->length);
            fh[bucket] = node->table;
        }
    }

    NupRomIndex index = {.size = total, .tables_at = names_at, .magic = NX2_ROM_INDEX_MAGIC, .count = file};
    memcpy(index.digest, n->digest, sizeof index.digest);
    index.header[0] = 0x50;
    u64 pos = names_at;
    const u64 lengths[] = {4ull * dh_count, dirs_size, 4ull * fh_count, files_size};
    for (unsigned i = 0; i < 4; i++) {
        index.header[1 + i * 2] = pos;
        index.header[2 + i * 2] = lengths[i];
        pos += lengths[i];
    }
    index.header[9] = DATA_START;

    FILE *out = fopen(path, "wb");
    ok = out && fwrite(&index, sizeof index, 1, out) == 1 &&
         fwrite(spans, sizeof *spans, file, out) == file &&
         fwrite(dh, 1, lengths[0], out) == lengths[0] && fwrite(dt, 1, lengths[1], out) == lengths[1] &&
         fwrite(fh, 1, lengths[2], out) == lengths[2] && fwrite(ft, 1, lengths[3], out) == lengths[3];
    if (out && fclose(out)) ok = false;
    if (ok) *memory = sizeof index + sizeof *spans * file + total - names_at;
done:
    free(spans);
    free(dh);
    free(fh);
    free(dt);
    free(ft);
    return ok;
}

bool nup_build_rom_index(Nup *n, u32 package, const char *output, u64 *memory) {
    Tree tree = {0};
    tree.items = malloc(sizeof *tree.items);
    if (!tree.items) return false;
    tree.capacity = tree.count = 1;
    tree.items[0] = (Node){.path = strdup(""), .directory = true, .first_dir = NONE, .first_file = NONE, .sibling = NONE};
    bool ok = tree.items[0].path != NULL;
    char path[FS_MAX_PATH];
    const u64 title = nup_title_id(&n->packages[package]);
    for (u32 i = 0; ok && i < n->packages_n; i++) {
        const NupPackage *p = &n->packages[i];
        if (p->kind <= 1 && p->romfs < n->dirs_n && nup_title_id(p) == title) {
            ok = gather(n, &tree, p->romfs, ((u64)p->kind << 32) | p->version, path, 0, 0);
        }
    }
    ok = ok && resolve_tree(&tree) && write_index(n, &tree, output, memory);
    for (u32 i = 0; i < tree.count; i++) free(tree.items[i].path);
    free(tree.items);
    return ok;
}
#endif
