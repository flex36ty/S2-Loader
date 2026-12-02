// SPDX-License-Identifier: MIT
// Game Vault's decrypted dumps, read where they lie (part of nspread.c). Nothing is written into them: Game Vault checks its folders file by file.
//
//   /gamevault/image-dumps/<title>-<when>/     exefs.nsp and romfs.bin, two images, and export.json
//   /gamevault/emulator-dumps/<title>-<when>/  exefs/ and romfs/, the files themselves, and export.json
//
// The second has no image of its data, which is what a game asks for by place: the image's tables are made in memory of the folder's names, and
// what is read of it comes from the files as they are. (That is done when the data is first wanted, not when the launcher lists the dump: a game
// may have two hundred thousand files.)
enum { LOOSE_OPEN = 8, LOOSE_NONE = 0xffffffff, LOOSE_PATH = 1024, LOOSE_DEEP = 48 };
typedef struct {
    u64 at, size;             // where its bytes are in the data, how many
    u32 parent, name, next;   // its folder, its name in `names`, the folder's next file
    u32 entry;                // where its row is in the table
} LooseFile;
typedef struct {
    u32 parent, name, first_dir, last_dir, next_dir, first_file, last_file, entry;
} LooseDir;
typedef struct Loose {
    LooseFile *files;
    LooseDir *dirs;
    char *names;
    u32 nfiles, ndirs, files_room, dirs_room, names_size, names_room;
    u8 *meta;
    u64 meta_size, data_size, meta_at;
    u8 header[0x50];
    volatile u32 lock;
    struct {
        FsFile file;
        u32 which;  // (+1; 0: none)
        u32 used;
    } open[LOOSE_OPEN];
    u32 clock;
} Loose;

static bool loose_room(void **at, u32 *room, u32 want, size_t each) {
    if (want <= *room) return true;
    if (want > 1u << 30) return false;
    u32 more = *room ? *room : 1024;
    while (more < want) more *= 2;
    void *got = realloc(*at, (size_t)more * each);
    if (!got) return false;
    *at = got, *room = more;
    return true;
}
static u32 loose_name(Loose *l, const char *name) {
    const u32 length = (u32)strlen(name) + 1, at = l->names_size;
    if (!loose_room((void **)&l->names, &l->names_room, at + length, 1)) return LOOSE_NONE;
    memcpy(l->names + at, name, length);
    l->names_size += length;
    return at;
}
// the path of a file or a folder on the card: 0 when it has no room
static u32 loose_path(const Loose *l, const char *root, u32 dir, u32 name, char *out) {
    u32 chain[LOOSE_DEEP], deep = 0, n = 0;
    for (u32 d = dir; d; d = l->dirs[d].parent) {
        if (deep == LOOSE_DEEP) return 0;
        chain[deep++] = d;
    }
    const size_t head = strlen(root);
    if (head + 7 >= LOOSE_PATH) return 0;
    memcpy(out, root, head), memcpy(out + head, "/romfs", 6), n = (u32)head + 6;
    for (u32 k = deep + 1; k-- > 0;) {
        const char *part = k ? l->names + l->dirs[chain[k - 1]].name : name == LOOSE_NONE ? NULL : l->names + name;
        if (!part) continue;
        const size_t length = strlen(part);
        if (n + length + 2 > LOOSE_PATH) return 0;
        out[n++] = '/';
        memcpy(out + n, part, length), n += (u32)length;
    }
    out[n] = 0;
    return n;
}
static void loose_put32(u8 *p, u32 v) { memcpy(p, &v, 4); }
static void loose_put64(u8 *p, u64 v) { memcpy(p, &v, 8); }
static u32 loose_hash(u32 parent, const char *name) {
    u32 h = parent ^ 123456789;
    for (; *name; name++) h = (h >> 5 | h << 27) ^ (u8)*name;
    return h;
}
static u32 loose_places(u32 n) {  // (how many places a table's hashes have, as the tools that make such images have it)
    if (n < 3) return 3;
    if (n < 19) return n | 1;
    while (n % 2 == 0 || n % 3 == 0 || n % 5 == 0 || n % 7 == 0 || n % 11 == 0 || n % 13 == 0 || n % 17 == 0) n++;
    return n;
}
static void loose_free(Loose *l) {
    if (!l) return;
    for (u32 k = 0; k < LOOSE_OPEN; k++)
        if (l->open[k].which) fsFileClose(&l->open[k].file);
    free(l->files), free(l->dirs), free(l->names), free(l->meta), free(l);
}
static Loose *loose_make(FsFileSystem *sd, const char *root) {
    enum { AT_ONCE = 64 };
    Loose *l = calloc(1, sizeof *l);
    FsDirectoryEntry *entries = malloc(AT_ONCE * sizeof *entries);
    bool ok = l && entries && loose_room((void **)&l->dirs, &l->dirs_room, 1, sizeof *l->dirs) && loose_name(l, "") == 0;
    static char path[LOOSE_PATH];  // (one dump at a time: the launcher, or the game's start)
    if (ok) l->dirs[0] = (LooseDir){0, 0, LOOSE_NONE, LOOSE_NONE, LOOSE_NONE, LOOSE_NONE, LOOSE_NONE, 0}, l->ndirs = 1;
    for (u32 d = 0; ok && d < l->ndirs; d++) {
        FsDir dir;
        ok = loose_path(l, root, d, LOOSE_NONE, path) && R_SUCCEEDED(fsFsOpenDirectory(sd, path, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &dir));
        if (!ok) break;
        s64 got = 0;
        while (ok) {
            if (R_FAILED(fsDirRead(&dir, &got, AT_ONCE, entries))) ok = false;
            if (!ok || got <= 0) break;
            for (s64 k = 0; ok && k < got; k++) {
                if (!strcmp(entries[k].name, ".") || !strcmp(entries[k].name, "..")) continue;
                const u32 name = loose_name(l, entries[k].name);
                if (name == LOOSE_NONE) ok = false;
                else if (entries[k].type == FsDirEntryType_Dir) {
                    if (!(ok = loose_room((void **)&l->dirs, &l->dirs_room, l->ndirs + 1, sizeof *l->dirs))) break;
                    const u32 at = l->ndirs++;
                    l->dirs[at] = (LooseDir){d, name, LOOSE_NONE, LOOSE_NONE, LOOSE_NONE, LOOSE_NONE, LOOSE_NONE, 0};
                    if (l->dirs[d].first_dir == LOOSE_NONE) l->dirs[d].first_dir = at;
                    else l->dirs[l->dirs[d].last_dir].next_dir = at;
                    l->dirs[d].last_dir = at;
                } else {
                    if (!(ok = entries[k].file_size >= 0 && loose_room((void **)&l->files, &l->files_room, l->nfiles + 1, sizeof *l->files))) break;
                    const u32 at = l->nfiles++;
                    l->files[at] = (LooseFile){l->data_size, (u64)entries[k].file_size, d, name, LOOSE_NONE, 0};
                    l->data_size += ((u64)entries[k].file_size + 15) & ~15ull;
                    if (l->dirs[d].first_file == LOOSE_NONE) l->dirs[d].first_file = at;
                    else l->files[l->dirs[d].last_file].next = at;
                    l->dirs[d].last_file = at;
                }
            }
        }
        fsDirClose(&dir);
    }
    free(entries);
    if (!ok || !l->nfiles) {
        loose_free(l);
        return NULL;
    }
    // the tables: each folder's and each file's row, and the places their names' hashes are found at
    u64 dir_table = 0, file_table = 0;
    for (u32 d = 0; d < l->ndirs; d++) l->dirs[d].entry = (u32)dir_table, dir_table += 0x18 + ((strlen(l->names + l->dirs[d].name) + 3) & ~3ull);
    for (u32 f = 0; f < l->nfiles; f++) l->files[f].entry = (u32)file_table, file_table += 0x20 + ((strlen(l->names + l->files[f].name) + 3) & ~3ull);
    const u32 dir_places = loose_places(l->ndirs), file_places = loose_places(l->nfiles);
    const u64 dir_hash_at = 0, dir_at = dir_hash_at + dir_places * 4ull, file_hash_at = dir_at + dir_table, file_at = file_hash_at + file_places * 4ull;
    l->meta_size = file_at + file_table;
    l->meta_at = 0x200 + l->data_size;
    if (l->meta_size > 512u << 20 || dir_table > LOOSE_NONE - 1 || file_table > LOOSE_NONE - 1 || !(l->meta = calloc(1, l->meta_size))) {
        loose_free(l);
        return NULL;
    }
    memset(l->meta + dir_hash_at, 0xff, dir_places * 4ull), memset(l->meta + file_hash_at, 0xff, file_places * 4ull);
    for (u32 d = 0; d < l->ndirs; d++) {
        const LooseDir *x = &l->dirs[d];
        const char *name = l->names + x->name;
        u8 *row = l->meta + dir_at + x->entry, *place = l->meta + dir_hash_at + loose_hash(l->dirs[x->parent].entry, name) % dir_places * 4ull;
        loose_put32(row, l->dirs[x->parent].entry);
        loose_put32(row + 4, x->next_dir == LOOSE_NONE ? LOOSE_NONE : l->dirs[x->next_dir].entry);
        loose_put32(row + 8, x->first_dir == LOOSE_NONE ? LOOSE_NONE : l->dirs[x->first_dir].entry);
        loose_put32(row + 12, x->first_file == LOOSE_NONE ? LOOSE_NONE : l->files[x->first_file].entry);
        memcpy(row + 16, place, 4), loose_put32(place, x->entry);
        loose_put32(row + 20, (u32)strlen(name)), memcpy(row + 24, name, strlen(name));
    }
    for (u32 f = 0; f < l->nfiles; f++) {
        const LooseFile *x = &l->files[f];
        const char *name = l->names + x->name;
        u8 *row = l->meta + file_at + x->entry, *place = l->meta + file_hash_at + loose_hash(l->dirs[x->parent].entry, name) % file_places * 4ull;
        loose_put32(row, l->dirs[x->parent].entry);
        loose_put32(row + 4, x->next == LOOSE_NONE ? LOOSE_NONE : l->files[x->next].entry);
        loose_put64(row + 8, x->at), loose_put64(row + 16, x->size);
        memcpy(row + 24, place, 4), loose_put32(place, x->entry);
        loose_put32(row + 28, (u32)strlen(name)), memcpy(row + 32, name, strlen(name));
    }
    const u64 h[10] = {0x50, l->meta_at + dir_hash_at, dir_places * 4ull, l->meta_at + dir_at, dir_table,
                       l->meta_at + file_hash_at, file_places * 4ull, l->meta_at + file_at, file_table, 0x200};
    memcpy(l->header, h, sizeof l->header);
    return l;
}
// (one reader at a time, its own files: the paths are put together with nothing of the C library that a game's thread can't run)
static bool loose_file_read(Loose *l, FsFileSystem *sd, const char *root, u32 f, u64 offset, void *out, size_t size) {
    u32 at = 0;
    for (u32 k = 0; k < LOOSE_OPEN; k++) {
        if (l->open[k].which == f + 1) {
            at = k;
            break;
        }
        if (l->open[k].used < l->open[at].used) at = k;
    }
    if (l->open[at].which != f + 1) {
        static char path[LOOSE_PATH];
        if (l->open[at].which) fsFileClose(&l->open[at].file), l->open[at].which = 0;
        if (!loose_path(l, root, l->files[f].parent, l->files[f].name, path) || R_FAILED(fsFsOpenFile(sd, path, FsOpenMode_Read, &l->open[at].file))) return false;
        l->open[at].which = f + 1;
    }
    l->open[at].used = ++l->clock;
    return read_file(&l->open[at].file, offset, out, size);
}
static bool loose_read(Loose *l, FsFileSystem *sd, const char *root, u64 offset, u8 *out, size_t size) {
    bool ok = true;
    while (__atomic_exchange_n(&l->lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);
    while (ok && size) {
        u64 take = size;
        if (offset < 0x200) {
            if (take > 0x200 - offset) take = 0x200 - offset;
            for (u64 k = 0; k < take; k++) out[k] = offset + k < sizeof l->header ? l->header[offset + k] : 0;
        } else if (offset >= l->meta_at) {
            const u64 in = offset - l->meta_at;
            if (!(ok = fits(in, take, l->meta_size))) break;
            memcpy(out, l->meta + in, take);
        } else {
            const u64 in = offset - 0x200;
            u32 lo = 0, hi = l->nfiles;  // (the last file that begins at or before it: an empty one begins where the next does)
            while (hi - lo > 1) {
                const u32 mid = lo + (hi - lo) / 2;
                if (l->files[mid].at <= in) lo = mid;
                else hi = mid;
            }
            const LooseFile *x = &l->files[lo];
            const u64 into = in - x->at;
            if (into < x->size) {
                if (take > x->size - into) take = x->size - into;
                ok = loose_file_read(l, sd, root, lo, into, out, take);
            } else {  // (what fills it up to the next)
                const u64 end = lo + 1 < l->nfiles ? l->files[lo + 1].at : l->data_size;
                if (take > end - in) take = end - in;
                memset(out, 0, take);
            }
        }
        out += take, offset += take, size -= take;
    }
    __atomic_store_n(&l->lock, 0, __ATOMIC_RELEASE);
    return ok;
}

// ---------------------------------------------------------------- what a dump is
// a number of export.json's: "name": "hex" or "name": decimal
static bool vault_number(const char *text, const char *name, unsigned base, u64 *out) {
    char key[40];
    snprintf(key, sizeof key, "\"%s\"", name);
    const char *at = strstr(text, key);
    if (!at) return false;
    at += strlen(key);
    while (*at == ' ' || *at == ':' || *at == '\t' || *at == '\n' || *at == '\r') at++;
    if (*at == '"') at++;
    char *end;
    *out = strtoull(at, &end, (int)base);
    return end != at;
}
static bool vault_there(FsFileSystem *sd, const char *directory, const char *name, FsDirEntryType want) {
    char path[FS_MAX_PATH] = {0};
    FsDirEntryType type;
    const int n = snprintf(path, sizeof path, "%s/%s", directory, name);
    return n > 0 && n < (int)sizeof path && R_SUCCEEDED(fsFsGetEntryType(sd, path, &type)) && type == want;
}
static bool vault_open(FsFileSystem *sd, const char *directory, const char *name, FsFile *file, u64 *size) {
    char path[FS_MAX_PATH] = {0};
    s64 bytes = 0;
    const int n = snprintf(path, sizeof path, "%s/%s", directory, name);
    if (n < 0 || n >= (int)sizeof path || R_FAILED(fsFsOpenFile(sd, path, FsOpenMode_Read, file))) return false;
    if (R_FAILED(fsFileGetSize(file, &bytes)) || bytes < 0) {
        fsFileClose(file);
        return false;
    }
    *size = (u64)bytes;
    return true;
}
// 0: none of Game Vault's decrypted dumps; 1: two images; 2: the files themselves
static int vault_kind(FsFileSystem *sd, const char *directory) {
    if (vault_there(sd, directory, "exefs.nsp", FsDirEntryType_File) && vault_there(sd, directory, "romfs.bin", FsDirEntryType_File)) return 1;
    if (vault_there(sd, directory, "exefs/main", FsDirEntryType_File) && vault_there(sd, directory, "romfs", FsDirEntryType_Dir)) return 2;
    return 0;
}
int nsp_vault_kind(const char *path) {
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    return sd && !strncmp(path, "sdmc:/", 6) ? vault_kind(sd, path + 5) : 0;
}
static bool vault_image_read(const void *source, u64 offset, void *out, size_t size) {
    const Nsp *nsp = source;
    return fits(offset, size, nsp->code_size) && read_file(&nsp->code_file, offset, out, size);
}
static const char *vault_dump_open(FsFileSystem *sd, const char *directory, int kind, Nsp *nsp, NspInfo *info) {
    if (vault_there(sd, directory, "INCOMPLETE.txt", FsDirEntryType_File) || vault_there(sd, directory, "DELETE_IN_PROGRESS.txt", FsDirEntryType_File))
        return "This Game Vault dump isn't finished. Resume it in Game Vault.";
    char text[4096] = {0};
    FsFile file;
    u64 size = 0, version = 0;
    if (!vault_open(sd, directory, "export.json", &file, &size)) return "This Game Vault dump has no export.json.";
    const bool read = size && size < sizeof text && read_file(&file, 0, text, size);
    fsFileClose(&file);
    if (!read || !vault_number(text, "title_id", 16, &info->title_id) || !info->title_id) return "This Game Vault dump's export.json can't be read.";
    vault_number(text, "version", 10, &version);
    info->version = (u32)version, info->loose_archives = true;
    nsp->vault = kind, nsp->sd = sd;
    snprintf(nsp->directory, sizeof nsp->directory, "%s", directory);
    // (the code's own header has the sums of all of it: that and what the dump says of itself are what tell one dump from another)
    u8 head[0x100] = {0};
    if (kind == 1) {
        if (!vault_open(sd, directory, "exefs.nsp", &nsp->code_file, &nsp->code_size)) return "The dump's exefs.nsp can't be opened.";
        nsp->code_open = true;
        Member main;
        if (!pfs_open(&nsp->exefs, vault_image_read, nsp, nsp->code_size) || !pfs_find(&nsp->exefs, "main", false, &main) || main.size < sizeof head ||
            !vault_image_read(nsp, main.offset, head, sizeof head)) return "The dump's exefs.nsp isn't as it should be.";
        if (!vault_open(sd, directory, "romfs.bin", &nsp->file, &nsp->size)) return "The dump's romfs.bin can't be opened.";
        nsp->file_open = true;
        u8 rom[0x50];
        if (!file_read(nsp, 0, rom, sizeof rom) || le64(rom) != sizeof rom) return "The dump's romfs.bin isn't as it should be.";
        info->rom_size = nsp->size;
    } else {
        if (!vault_open(sd, directory, "exefs/main", &file, &size)) return "The dump's code can't be opened.";
        const bool got = size >= sizeof head && read_file(&file, 0, head, sizeof head);
        fsFileClose(&file);
        if (!got) return "The dump's code can't be read.";
    }
    if (memcmp(head, "NSO0", 4)) return "The dump's code isn't as it should be.";
    Sha256Context sum;
    sha256ContextCreate(&sum);
    sha256ContextUpdate(&sum, text, sizeof text);
    sha256ContextUpdate(&sum, head, sizeof head);
    sha256ContextUpdate(&sum, kind == 1 ? "images" : "folder", 6);
    sha256ContextGetHash(&sum, info->digest);
    return NULL;
}
// (a folder's data is gone through now: 0 when that can't be done)
u64 nsp_rom_size(Nsp *nsp) {
    if (nsp->vault != 2) return nsp->vault == 1 ? nsp->size : nsp->packed.count ? nsp->packed.size : nsp->rom.size;
    if (!nsp->loose) nsp->loose = loose_make(nsp->sd, nsp->directory);
    return nsp->loose ? nsp->loose->meta_at + nsp->loose->meta_size : 0;
}
static const char *const vault_names[] = {"main", "rtld", "sdk", "subsdk0", "subsdk1", "subsdk2", "subsdk3", "subsdk4", "subsdk5", "subsdk6", "subsdk7", "subsdk8", "subsdk9", "main.npdm"};
static bool vault_lookup(const Nsp *nsp, const char *name, u32 *file) {
    char path[32];
    for (u32 k = 0; k < sizeof vault_names / sizeof *vault_names; k++) {
        if (strcmp(vault_names[k], name)) continue;
        snprintf(path, sizeof path, "exefs/%s", name);
        *file = k;
        return vault_there(nsp->sd, nsp->directory, path, FsDirEntryType_File);
    }
    return false;
}
static void *vault_module(const Nsp *nsp, u32 k, size_t *size) {
    FsFile file;
    u64 bytes = 0, at = 0;
    bool got = false;
    u8 *data = NULL;
    char path[32];
    if (nsp->vault == 1) {
        Member member;
        if (!pfs_member(&nsp->exefs, k, &member)) return NULL;
        file = nsp->code_file, bytes = member.size, at = member.offset;
    } else {
        if (k >= sizeof vault_names / sizeof *vault_names) return NULL;
        snprintf(path, sizeof path, "exefs/%s", vault_names[k]);
        if (!vault_open(nsp->sd, nsp->directory, path, &file, &bytes)) return NULL;
    }
    if (bytes && bytes <= 256u << 20 && (data = malloc(bytes))) got = read_file(&file, at, data, bytes);
    if (nsp->vault == 2) fsFileClose(&file);
    if (!got) {
        free(data);
        return NULL;
    }
    *size = bytes;
    return data;
}
