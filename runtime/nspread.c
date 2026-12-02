// SPDX-License-Identifier: MIT
#if defined(NX2_LAUNCHER) || defined(NX2_BUILT_NUP)
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nspread.h"

typedef bool (*ReadAt)(const void *source, u64 offset, void *out, size_t size);

typedef struct {
    u8 *table;
    u64 data, size;
    u32 count, names_size;
    u32 row;  // (a row's bytes: 24 in an NSP's table, 64 in a card image's)
} Pfs;

typedef struct {
    const char *name;
    u64 offset, size;
} Member;

typedef struct {
    u64 offset, size;
    u8 key[16];
} Archive;

typedef struct {
    u64 offset, size, counter;
    bool encrypted;
} Section;

// A game's data kept compressed in its archive (a table of pieces: where each is in the data as the game reads it, where its
// bytes are in the archive, how many, and how they are packed: as they are, all zeros, or LZ4). The size the archive's header
// gives is then the packed bytes', and what the game reads is larger: a game's SDK, told the packed size, found its tables
// beyond the data's end and ended at once (2002-4281; 2026-11-28).
typedef struct {
    u64 at, from;   // (where the piece begins as read; where its bytes are)
    u32 packed;     // (how many bytes there)
    u8 kind;        // (0 as they are, 1 zeros, 3 LZ4)
} Piece;
enum { KEPT = 4 };
typedef struct {
    Piece *pieces;
    u32 count;
    u64 size;       // (the data's size as read)
    u8 *packed;     // (room for one piece's bytes as they are in the archive)
    u32 packed_room, piece_room;
    volatile u32 lock;
    u32 next;
    struct {
        u32 piece;  // (which piece, +1; 0: none)
        u8 *bytes;
    } kept[KEPT];
} Packed;

struct Nsp {
    FsFile file;
    u64 size;
    bool file_open;
    Archive program;
    Section code, rom;
    Pfs exefs;
    Packed packed;
    int vault;           // (one of Game Vault's decrypted dumps, vaultdump.h: 1 two images, 2 the files themselves)
    FsFile code_file;
    u64 code_size;
    bool code_open;
    FsFileSystem *sd;
    char directory[FS_MAX_PATH];
    struct Loose *loose;
};

typedef struct {
    const FsFile *file;
    const Archive *archive;
    const Section *section;
} View;

typedef struct {
    FsFileSystem *sd;
    const char *directory;
    const Nsp *nsp;
    const Pfs *table;
    u32 skip;  // (how many of a suffix's matches to pass over)
    u8 kind;   // (which archive of the game's is looked for: 0 its program, else a content's kind; 3: its name and picture)
} ContentSource;

typedef struct {
    FsFile file;
    u64 offset, size;
    bool owned;
} Content;

static u16 le16(const u8 *p) {
    return (u16)p[0] | (u16)p[1] << 8;
}

static u32 le32(const u8 *p) {
    return le16(p) | (u32)le16(p + 2) << 16;
}

static u64 le64(const u8 *p) {
    return le32(p) | (u64)le32(p + 4) << 32;
}

static bool fits(u64 offset, u64 size, u64 end) {
    return offset <= end && size <= end - offset;
}

static bool ends_with(const char *name, const char *suffix) {
    const size_t length = strlen(name), tail = strlen(suffix);
    return length >= tail && !memcmp(name + length - tail, suffix, tail);
}

static bool read_file(const FsFile *file, u64 offset, void *out, size_t size) {
    u64 got = 0;
    return R_SUCCEEDED(fsFileRead((FsFile *)file, offset, out, size, FsReadOption_None, &got)) && got == size;
}

static bool file_read(const void *source, u64 offset, void *out, size_t size) {
    const Nsp *nsp = source;
    return fits(offset, size, nsp->size) && read_file(&nsp->file, offset, out, size);
}

static bool pfs_member(const Pfs *pfs, u32 index, Member *out);
static bool pfs_find_first(const Pfs *pfs, const char *name, Member *out) {
    for (u32 i = 0; pfs_member(pfs, i, out); i++)
        if (!strcmp(out->name, name)) return true;
    return false;
}

static bool pfs_member(const Pfs *pfs, u32 index, Member *out) {
    if (index >= pfs->count) return false;
    const u8 *row = pfs->table + index * pfs->row;
    const u32 name_at = le32(row + 16);
    const u64 offset = le64(row), size = le64(row + 8);
    if (name_at >= pfs->names_size || !fits(offset, size, pfs->size - pfs->data)) return false;
    const char *name = (const char *)pfs->table + pfs->count * pfs->row + name_at;
    if (!*name || !memchr(name, 0, pfs->names_size - name_at)) return false;
    *out = (Member){name, pfs->data + offset, size};
    return true;
}

static bool pfs_open(Pfs *pfs, ReadAt read, const void *source, u64 size) {
    u8 header[16];
    if (size < sizeof header || !read(source, 0, header, sizeof header) || memcmp(header, "PFS0", 4))
        return false;
    const u32 count = le32(header + 4), names = le32(header + 8);
    if (!count || count > 1024 || !names || names > (256u << 10)) return false;
    const size_t table_size = count * 24 + names;
    if (!fits(sizeof header, table_size, size)) return false;
    u8 *table = malloc(table_size);
    if (!table) return false;
    *pfs = (Pfs){table, sizeof header + table_size, size, count, names, 24};
    if (!read(source, sizeof header, table, table_size)) return false;
    for (u32 i = 0; i < count; i++) {
        Member member;
        if (!pfs_member(pfs, i, &member)) return false;
    }
    return true;
}

// A card image's table (HFS0), which begins `base` bytes into the file and ends at `end`: rows of 64 bytes (where a file is, its
// size, its name's place, then a hash this doesn't check).
static bool hfs_open(Pfs *pfs, ReadAt read, const void *source, u64 base, u64 end) {
    u8 header[16];
    if (!fits(base, sizeof header, end) || !read(source, base, header, sizeof header) || memcmp(header, "HFS0", 4)) return false;
    const u32 count = le32(header + 4), names = le32(header + 8);
    if (!count || count > 1024 || !names || names > (256u << 10)) return false;
    const size_t table_size = count * 64 + names;
    if (!fits(base + sizeof header, table_size, end)) return false;
    u8 *table = malloc(table_size);
    if (!table) return false;
    *pfs = (Pfs){table, base + sizeof header + table_size, end, count, names, 64};
    if (!read(source, base + sizeof header, table, table_size)) return false;
    for (u32 i = 0; i < count; i++) {
        Member member;
        if (!pfs_member(pfs, i, &member)) return false;
    }
    return true;
}

// A card image (XCI): its header names the place of a table of partitions, and the one called "secure" is a table of the game's
// archives, as an NSP's is. (Some dumps have 4096 bytes of the card's keys before the header.)
static bool xci_open(Pfs *pfs, ReadAt read, const void *source, u64 size) {
    u8 head[0x200];
    u64 shift = 0;
    if (size < 0x200 || !read(source, 0, head, sizeof head)) return false;
    if (memcmp(head + 0x100, "HEAD", 4)) {
        shift = 0x1000;
        if (size < shift + 0x200 || !read(source, shift, head, sizeof head) || memcmp(head + 0x100, "HEAD", 4)) return false;
    }
    Pfs root = {0};
    Member secure;
    const bool ok = hfs_open(&root, read, source, shift + le64(head + 0x130), size) && pfs_find_first(&root, "secure", &secure) &&
                    hfs_open(pfs, read, source, secure.offset, secure.offset + secure.size);
    free(root.table);
    return ok;
}

static bool pfs_find(const Pfs *pfs, const char *name, bool suffix, Member *out) {
    for (u32 i = 0; pfs_member(pfs, i, out); i++)
        if (suffix ? ends_with(out->name, name) : !strcmp(out->name, name)) return true;
    return false;
}

static bool content_open(const ContentSource *source, const char *name, bool suffix, Content *content) {
    if (!source->directory) {
        Member member;
        u32 passed = 0, i = 0;
        for (;; i++) {
            if (!pfs_member(source->table, i, &member)) return false;
            if (!(suffix ? ends_with(member.name, name) : !strcmp(member.name, name))) continue;
            if (!suffix || passed++ >= source->skip) break;
        }
        *content = (Content){.file = source->nsp->file, .offset = member.offset, .size = member.size};
        return true;
    }
    char filename[FS_MAX_PATH] = {0};
    if (suffix) {
        FsDir dir;
        if (R_FAILED(fsFsOpenDirectory(source->sd, source->directory, FsDirOpenMode_ReadFiles, &dir))) return false;
        FsDirectoryEntry entry;
        s64 got;
        while (R_SUCCEEDED(fsDirRead(&dir, &got, 1, &entry)) && got) {
            if (!ends_with(entry.name, name)) continue;
            if (filename[0]) {
                filename[0] = 0;
                break;
            }
            memcpy(filename, entry.name, strlen(entry.name) + 1);
        }
        fsDirClose(&dir);
        if (!filename[0]) return false;
        name = filename;
    }
    char path[FS_MAX_PATH];
    const int length = snprintf(path, sizeof path, "%s/%s", source->directory, name);
    if (length < 0 || length >= (int)sizeof path ||
        R_FAILED(fsFsOpenFile(source->sd, path, FsOpenMode_Read, &content->file))) return false;
    s64 size;
    if (R_FAILED(fsFileGetSize(&content->file, &size)) || size <= 0) {
        fsFileClose(&content->file);
        return false;
    }
    content->owned = true;
    content->offset = 0;
    content->size = (u64)size;
    return true;
}

static void content_close(Content *content) {
    if (content->owned) fsFileClose(&content->file);
    content->owned = false;
}

static bool content_read(const Content *content, u64 offset, void *out, size_t size) {
    return fits(offset, size, content->size) && read_file(&content->file, content->offset + offset, out, size);
}

static int hex_digit(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = (unsigned char)tolower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool read_key(FILE *file, const char *name, u8 *key, size_t size) {
    rewind(file);
    char line[256];
    const size_t length = strlen(name);
    while (fgets(line, sizeof line, file)) {
        char *p = line + strspn(line, " \t");
        if (strncmp(p, name, length)) continue;
        p += length;
        p += strspn(p, " \t");
        if (*p++ != '=') continue;
        p += strspn(p, " \t");
        if (strspn(p, "0123456789abcdefABCDEF") != size * 2) return false;
        for (size_t i = 0; i < size; i++) key[i] = hex_digit(p[i * 2]) * 16 + hex_digit(p[i * 2 + 1]);
        return true;
    }
    return false;
}

static void hex_name(char *out, const u8 *bytes) {
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 16; i++) {
        out[i * 2] = digits[bytes[i] >> 4];
        out[i * 2 + 1] = digits[bytes[i] & 15];
    }
    out[32] = 0;
}

static bool ticket_key(const ContentSource *source, const u8 *rights, u8 *key) {
    char name[37];
    hex_name(name, rights);
    memcpy(name + 32, ".tik", 5);
    Content ticket = {0};
    u8 data[0x3c0];
    if (!content_open(source, name, false, &ticket)) return false;
    const u32 signature = content_read(&ticket, 0, data, 4) ? le32(data) : 0;
    static const u16 signature_sizes[] = {0x240, 0x140, 0x80, 0x240, 0x140, 0x80};
    bool ok = false;
    if (signature >= 0x10000 && signature <= 0x10005) {
        const u16 at = signature_sizes[signature - 0x10000];
        ok = content_read(&ticket, 0, data, at + 0x180) && !data[at + 0x141] &&
             !memcmp(data + at + 0x160, rights, 16);
        if (ok) memcpy(key, data + at + 0x40, 16);
    }
    content_close(&ticket);
    return ok;
}

static bool archive_key(const ContentSource *source, FILE *keys, const u8 *header, u8 *out) {
    const unsigned version = header[0x206] > header[0x220] ? header[0x206] : header[0x220];
    const unsigned generation = version ? version - 1 : 0;
    const u8 *rights = header + 0x230;
    static const u8 zero[16];
    char name[48];
    u8 encrypted[16], key[16];
    if (memcmp(rights, zero, sizeof zero)) {
        snprintf(name, sizeof name, "titlekek_%02x", generation);
        if (!ticket_key(source, rights, encrypted)) {
            if (!source->directory) return false;
            FILE *titles = fopen("sdmc:/switch/title.keys", "rb");
            if (!titles) return false;
            char rights_name[33];
            hex_name(rights_name, rights);
            const bool found = read_key(titles, rights_name, encrypted, sizeof encrypted);
            fclose(titles);
            if (!found) return false;
        }
    } else {
        static const char *const areas[] = {"application", "ocean", "system"};
        if (header[0x207] >= sizeof areas / sizeof *areas) return false;
        snprintf(name, sizeof name, "key_area_key_%s_%02x", areas[header[0x207]], generation);
        memcpy(encrypted, header + 0x320, 16);
    }
    if (!read_key(keys, name, key, sizeof key)) return false;
    Aes128Context aes;
    aes128ContextCreate(&aes, key, false);
    aes128DecryptBlock(&aes, out, encrypted);
    return true;
}

static bool nca_header(const Content *content, const u8 *key, u8 *header) {
    if (!content_read(content, 0, header, 0xc00)) return false;
    Aes128XtsContext aes;
    aes128XtsContextCreate(&aes, key, key + 16, false);
    for (unsigned i = 0; i < 6; i++) {
        u8 *sector = header + i * 0x200;
        aes128XtsContextResetSector(&aes, i, true);
        aes128XtsDecrypt(&aes, sector, sector, 0x200);
    }
    return !memcmp(header + 0x200, "NCA3", 4) && le64(header + 0x208) == content->size;
}

static bool nca_region(const Archive *archive, const u8 *header, bool rom, Section *out) {
    for (unsigned i = 0; i < 4; i++) {
        const u8 *range = header + 0x240 + 16 * i, *fs = header + 0x400 + i * 0x200;
        const u64 start = (u64)le32(range) << 9, end = (u64)le32(range + 4) << 9;
        if (!start || fs[2] != (rom ? 0 : 1)) continue;
        const u32 levels = le32(fs + 0x14);
        if (rom ? fs[3] != 3 || memcmp(fs + 8, "IVFC", 4) || levels < 2 || levels > 7 : fs[3] != 2)
            continue;
        if (fs[4] != 1 && fs[4] != 3) continue;
        // (a sparse archive isn't read; a compressed one is, its data only: packed_open)
        if (!memcmp(fs + 0x158, "BKTR", 4) || (!rom && !memcmp(fs + 0x188, "BKTR", 4))) return false;
        u8 hash[32];
        sha256CalculateHash(hash, fs, 0x200);
        if (end <= start || end > archive->size || memcmp(hash, header + 0x280 + i * 32, sizeof hash))
            return false;
        const u8 *data = fs + (rom ? 0x18 + (levels - 2) * 0x18 : 0x40);
        const u64 offset = le64(data), size = le64(data + 8);
        if (!size || !fits(offset, size, end - start)) return false;
        *out = (Section){start + offset, size, le64(fs + 0x140), fs[4] == 3};
        return true;
    }
    return false;
}

static bool section_read(const void *source, u64 offset, void *out, size_t size) {
    const View *view = source;
    const Section *section = view->section;
    const u64 at = section->offset + offset;
    if (!fits(offset, size, section->size) || !read_file(view->file, view->archive->offset + at, out, size))
        return false;
    if (!section->encrypted || !size) return true;
    const u64 blocks = at >> 4;
    u8 counter[16], skip[16] = {0};
    for (unsigned i = 0; i < 8; i++) {
        counter[i] = section->counter >> (56 - i * 8);
        counter[8 + i] = blocks >> (56 - i * 8);
    }
    Aes128CtrContext ctr;
    aes128CtrContextCreate(&ctr, view->archive->key, counter);
    if (at & 15) aes128CtrCrypt(&ctr, skip, skip, at & 15);
    aes128CtrCrypt(&ctr, out, out, size);
    return true;
}

static bool program_member_one(const ContentSource *source, FILE *keys, const u8 *key, Content *program, NspInfo *info);
// (each metadata archive in a file's table is tried in turn: a card image may hold an update's beside the game's)
static bool program_member(const ContentSource *source, FILE *keys, const u8 *key,
                           Content *program, NspInfo *info) {
    if (source->directory) return program_member_one(source, keys, key, program, info);
    for (u32 skip = 0; skip < 16; skip++) {
        ContentSource one = *source;
        one.skip = skip;
        Content meta = {0};
        if (!content_open(&one, ".cnmt.nca", true, &meta)) return false;
        if (program_member_one(&one, keys, key, program, info)) {
            one.skip = 0;
            return true;
        }
    }
    return false;
}

static bool program_member_one(const ContentSource *source, FILE *keys, const u8 *key, Content *program, NspInfo *info) {
    Member cnmt;
    Content meta = {0};
    u8 header[0xc00], *records = NULL;
    if (!content_open(source, ".cnmt.nca", true, &meta)) return false;
    Archive archive = {.offset = meta.offset, .size = meta.size};
    Section section;
    const View view = {&meta.file, &archive, &section};
    Pfs inner = {0};
    bool ok = nca_header(&meta, key, header) && header[0x205] == 1 && nca_region(&archive, header, false, &section) &&
              (!section.encrypted || archive_key(source, keys, header, archive.key)) &&
              pfs_open(&inner, section_read, &view, section.size) && pfs_find(&inner, ".cnmt", true, &cnmt) &&
              cnmt.size >= 0x20 && cnmt.size <= (64u << 10);
    if (ok) {
        records = malloc(cnmt.size);
        ok = records && section_read(&view, cnmt.offset, records, cnmt.size) && records[12] == 0x80;
    }
    if (ok) {
        const u32 start = 0x20 + le16(records + 0xe), count = le16(records + 0x10);
        ok = false;
        if (fits(start, (u64)count * 0x38, cnmt.size)) {
            for (u32 i = 0; i < count; i++) {
                const u8 *row = records + start + i * 0x38;
                if (row[0x36] != (source->kind ? source->kind : 1) || row[0x37]) continue;
                char name[37];
                hex_name(name, row + 0x20);
                memcpy(name + 32, ".nca", 5);
                const u64 size = le32(row + 0x30) | (u64)le16(row + 0x34) << 32;
                ok = content_open(source, name, false, program) && program->size == size;
                break;
            }
        }
        info->title_id = le64(records);
        info->version = le32(records + 8);
        sha256CalculateHash(info->digest, records, cnmt.size);
    }
    free(records);
    free(inner.table);
    content_close(&meta);
    return ok;
}

#include "vaultdump.h"
static bool packed_open(Nsp *nsp, const u8 *header);
const char *nsp_open(const char *path, Nsp **out, NspInfo *info) {
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    FsDirEntryType type;
    *out = NULL;
    memset(info, 0, sizeof *info);
    if (!sd || strncmp(path, "sdmc:/", 6) || R_FAILED(fsFsGetEntryType(sd, path + 5, &type)))
        return "Could not open the game backup.";
    const bool loose = type == FsDirEntryType_Dir;
    info->loose_archives = loose;
    Nsp *nsp = calloc(1, sizeof *nsp);
    if (!nsp) return "Not enough memory to open the game backup.";
    const int dump = loose ? vault_kind(sd, path + 5) : 0;
    if (dump) {
        const char *wrong = vault_dump_open(sd, path + 5, dump, nsp, info);
        if (wrong) nsp_close(nsp);
        else *out = nsp;
        return wrong;
    }
    const char *error = "The NSP file table is invalid.";
    Pfs package = {0};
    Content program = {0};
    const ContentSource source = {sd, loose ? path + 5 : NULL, nsp, &package};
    FILE *keys = NULL;
    if (!loose) {
        error = "Could not open the NSP.";
        if (R_FAILED(fsFsOpenFile(sd, path + 5, FsOpenMode_Read, &nsp->file))) goto done;
        nsp->file_open = true;
        error = "The NSP file table is invalid.";
        s64 size;
        if (R_FAILED(fsFileGetSize(&nsp->file, &size)) || size < 16) goto done;
        nsp->size = size;
        if (!pfs_open(&package, file_read, nsp, nsp->size)) {
            free(package.table), package.table = NULL;
            if (!xci_open(&package, file_read, nsp, nsp->size)) goto done;  // (a card image: its "secure" partition)
        }
    }
    error = "Loading this backup needs /switch/prod.keys.";
    keys = fopen(NSP_KEYS_PATH, "rb");
    if (!keys) goto done;
    error = "The keyset is missing the NCA header key.";
    u8 key[32], header[0xc00];
    if (!read_key(keys, "header_key", key, sizeof key)) goto done;
    error = loose ? "Could not read the base-game NCA metadata or find its Program archive."
                  : "Could not read the base NSP metadata. Check the keys and use a base game package.";
    if (!program_member(&source, keys, key, &program, info) || !info->title_id ||
        !nca_header(&program, key, header) || header[0x205] != 0 || le64(header + 0x210) != info->title_id)
        goto done;
    nsp->program = (Archive){.offset = program.offset, .size = program.size};
    error = loose ? "Could not decrypt the Program NCA. Check /switch/title.keys or the original ticket."
                  : "Could not open the Program archive with the keys and ticket in this backup.";
    if (!archive_key(&source, keys, header, nsp->program.key)) goto done;
    if (loose) {
        nsp->file = program.file;
        nsp->size = program.size;
        nsp->file_open = true;
        program.owned = false;
    }
    error = "The Program NCA uses an unsupported or unreadable ExeFS or RomFS layout.";
    if (!nca_region(&nsp->program, header, false, &nsp->code) ||
        !nca_region(&nsp->program, header, true, &nsp->rom)) goto done;
    const View view = {&nsp->file, &nsp->program, &nsp->code};
    u8 rom_header[0x50];
    error = "The game's data is compressed in a way this can't read.";
    if (!packed_open(nsp, header)) goto done;
    error = "The Program NCA uses an unsupported or unreadable ExeFS or RomFS layout.";
    if (!pfs_open(&nsp->exefs, section_read, &view, nsp->code.size) ||
        !nsp_read_rom(nsp, 0, rom_header, sizeof rom_header) || le64(rom_header) != sizeof rom_header) goto done;
    info->rom_size = nsp->packed.count ? nsp->packed.size : nsp->rom.size;
    *out = nsp;
    error = NULL;
done:
    if (keys) fclose(keys);
    content_close(&program);
    free(package.table);
    if (error) nsp_close(nsp);
    return error;
}

bool nsp_control(const char *path, char *title, u8 **icon, size_t *icon_size) {
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    FsDirEntryType type;
    if (title) title[0] = 0;
    if (icon) *icon = NULL, *icon_size = 0;
    if (!sd || strncmp(path, "sdmc:/", 6) || R_FAILED(fsFsGetEntryType(sd, path + 5, &type))) return false;
    const bool loose = type == FsDirEntryType_Dir;
    if (loose && vault_kind(sd, path + 5)) return false;  // (a decrypted dump has no name or picture of its own)
    Nsp *nsp = calloc(1, sizeof *nsp);
    if (!nsp) return false;
    Pfs package = {0};
    Content control = {0};
    NspInfo info = {0};
    const ContentSource source = {sd, loose ? path + 5 : NULL, nsp, &package, 0, 3};
    u8 key[32], header[0xc00], rom[0x50], *files = NULL;
    bool found = false;
    FILE *keys = NULL;
    Archive archive = {0};
    Section section;
    if (!loose) {
        s64 size = 0;
        if (R_FAILED(fsFsOpenFile(sd, path + 5, FsOpenMode_Read, &nsp->file))) goto done;
        nsp->file_open = true;
        if (R_FAILED(fsFileGetSize(&nsp->file, &size)) || size < 16) goto done;
        nsp->size = (u64)size;
        if (!pfs_open(&package, file_read, nsp, nsp->size)) {
            free(package.table), package.table = NULL;
            if (!xci_open(&package, file_read, nsp, nsp->size)) goto done;
        }
    }
    keys = fopen(NSP_KEYS_PATH, "rb");
    if (!keys || !read_key(keys, "header_key", key, sizeof key) || !program_member(&source, keys, key, &control, &info) || !nca_header(&control, key, header) || header[0x205] != 2) goto done;
    archive.offset = control.offset, archive.size = control.size;
    const View view = {&control.file, &archive, &section};
    if (!nca_region(&archive, header, true, &section) || (section.encrypted && !archive_key(&source, keys, header, archive.key)) || !section_read(&view, 0, rom, sizeof rom) || le64(rom) != sizeof rom) goto done;
    const u64 table = le64(rom + 0x38), table_size = le64(rom + 0x40), data = le64(rom + 0x48);
    if (!table_size || table_size > 64u << 10 || !fits(table, table_size, section.size) || !(files = malloc(table_size)) || !section_read(&view, table, files, table_size)) goto done;
    for (u64 at = 0; at + 0x20 <= table_size;) {
        const u8 *row = files + at;
        const u64 offset = le64(row + 8), size = le64(row + 16);
        const u32 length = le32(row + 0x1c);
        if (!fits(at + 0x20, length, table_size)) break;
        const char *name = (const char *)row + 0x20;
        const bool there = fits(data, offset, section.size) && fits(data + offset, size, section.size);
        if (title && there && length == 12 && !memcmp(name, "control.nacp", 12) && size >= 0x3000) {
            for (u32 language = 0; language < 16 && !title[0]; language++) {
                if (!section_read(&view, data + offset + language * 0x300, title, 0x200)) title[0] = 0;
                title[0x200] = 0;
            }
            for (char *c = title; *c; c++)
                if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
            if (title[0]) found = true;
        }
        // (the first picture in English, or the first there is)
        if (icon && there && length > 9 && !memcmp(name, "icon_", 5) && size && size <= 1u << 20 && (!*icon || (length == 24 && !memcmp(name, "icon_AmericanEnglish.dat", 24)))) {
            u8 *got = malloc(size);
            if (got && section_read(&view, data + offset, got, size)) free(*icon), *icon = got, *icon_size = size, found = true;
            else free(got);
        }
        at += 0x20 + ((length + 3) & ~3u);
    }
done:
    if (keys) fclose(keys);
    free(files);
    content_close(&control);
    free(package.table);
    if (nsp->file_open) fsFileClose(&nsp->file);
    free(nsp);
    return found;
}

// (whose data the blocks kept in memory are, nsp_read_rom: none once that package is closed, so that another opened where it
// was in memory isn't taken for it)
static const Nsp *rom_cache_of;
volatile u64 nx2_rom_ticks, nx2_rom_reads, nx2_rom_bytes;  // (how long the reads took, how many, of how much: gl2.c says them)
void nsp_close(Nsp *nsp) {
    if (rom_cache_of == nsp) rom_cache_of = NULL;
    if (nsp->file_open) fsFileClose(&nsp->file);
    if (nsp->code_open) fsFileClose(&nsp->code_file);
    loose_free(nsp->loose);
    free(nsp->exefs.table);
    free(nsp->packed.pieces), free(nsp->packed.packed);
    for (unsigned k = 0; k < KEPT; k++) free(nsp->packed.kept[k].bytes);
    free(nsp);
}

bool nsp_lookup(const Nsp *nsp, const char *name, u32 *file) {
    if (nsp->vault == 2) return vault_lookup(nsp, name, file);
    Member member;
    for (u32 i = 0; pfs_member(&nsp->exefs, i, &member); i++) {
        if (strcmp(member.name, name)) continue;
        *file = i;
        return true;
    }
    return false;
}

void *nsp_read_module(const Nsp *nsp, u32 file, size_t *size) {
    if (nsp->vault) return vault_module(nsp, file, size);
    Member member;
    if (!pfs_member(&nsp->exefs, file, &member) || !member.size || member.size > 256u << 20) return NULL;
    const View view = {&nsp->file, &nsp->program, &nsp->code};
    u8 *data = malloc(member.size);
    if (!data) return NULL;
    if (!section_read(&view, member.offset, data, member.size)) {
        free(data);
        return NULL;
    }
    *size = member.size;
    return data;
}

// LZ4's block form, unpacked: 1 if exactly `room` bytes came of the `size` given.
static bool lz4_unpack(const u8 *in, size_t size, u8 *out, size_t room) {
    const u8 *end = in + size;
    u8 *o = out, *const oend = out + room;
    while (in < end) {
        const u8 token = *in++;
        size_t run = token >> 4;
        if (run == 15) {
            u8 b;
            do {
                if (in >= end) return false;
                b = *in++, run += b;
            } while (b == 255);
        }
        if (run > (size_t)(end - in) || run > (size_t)(oend - o)) return false;
        memcpy(o, in, run), in += run, o += run;
        if (in >= end) break;  // (the last sequence is literals alone)
        if (end - in < 2) return false;
        const size_t back = in[0] | (size_t)in[1] << 8;
        in += 2;
        size_t match = token & 15;
        if (match == 15) {
            u8 b;
            do {
                if (in >= end) return false;
                b = *in++, match += b;
            } while (b == 255);
        }
        match += 4;
        if (!back || back > (size_t)(o - out) || match > (size_t)(oend - o)) return false;
        for (const u8 *from = o - back; match; match--) *o++ = *from++;
    }
    return o == oend;
}

// The table of a compressed data's pieces, read whole: it is at the place the archive's header names, a first node of 16 KB
// (not needed here), then sets of 16 KB, each with a count and up to 682 pieces of 24 bytes.
static bool packed_open(Nsp *nsp, const u8 *header) {
    const u8 *fs = NULL;
    for (unsigned i = 0; i < 4 && !fs; i++) {
        const u8 *one = header + 0x400 + i * 0x200;
        if (le32(header + 0x240 + 16 * i) && one[2] == 0 && one[3] == 3) fs = one;
    }
    if (!fs || memcmp(fs + 0x188, "BKTR", 4)) return true;  // (not compressed)
    const u64 table = le64(fs + 0x178), table_size = le64(fs + 0x180);
    const u32 count = le32(fs + 0x190), sets = (count + 681) / 682;
    Packed *p = &nsp->packed;
    if (!count || sets > 2046 || !fits(table, table_size, nsp->rom.size) || table_size < 0x4000 + (u64)sets * 0x4000) return false;
    p->pieces = malloc((size_t)count * sizeof *p->pieces);
    u8 *set = malloc(0x4000);
    const View view = {&nsp->file, &nsp->program, &nsp->rom};
    bool ok = p->pieces && set;
    u32 n = 0, most = 0, most_packed = 0;
    for (u32 s = 0; ok && s < sets; s++) {
        ok = section_read(&view, table + 0x4000 + (u64)s * 0x4000, set, 0x4000);
        const u32 here = ok ? le32(set + 4) : 0;
        ok = ok && here && here <= 682 && n + here <= count;
        for (u32 k = 0; ok && k < here; k++) {
            const u8 *e = set + 16 + k * 24;
            p->pieces[n] = (Piece){le64(e), le64(e + 8), le32(e + 20), e[16]};
            ok = (!n || p->pieces[n].at > p->pieces[n - 1].at) && (e[16] == 0 || e[16] == 1 || e[16] == 3) &&
                 (e[16] != 3 || fits(p->pieces[n].from, p->pieces[n].packed, table));  // (a piece kept as it is has no size of its own here: -1)
            n++;
        }
        if (ok && s + 1 == sets) p->size = le64(set + 8);  // (where the last set ends: the data's size as read)
    }
    ok = ok && n == count && !p->pieces[0].at && p->size > p->pieces[count - 1].at;
    for (u32 k = 0; ok && k < count; k++) {
        const u64 len = (k + 1 < count ? p->pieces[k + 1].at : p->size) - p->pieces[k].at;
        if (p->pieces[k].kind == 3) {
            ok = len <= (16u << 20) && p->pieces[k].packed <= (16u << 20);
            if (len > most) most = (u32)len;
            if (p->pieces[k].packed > most_packed) most_packed = p->pieces[k].packed;
        } else if (p->pieces[k].kind == 0) ok = fits(p->pieces[k].from, len, table);
    }
    free(set);
    if (ok && most) {
        p->packed = malloc(most_packed);
        ok = p->packed != NULL;
        for (u32 k = 0; ok && k < KEPT; k++) ok = (p->kept[k].bytes = malloc(most)) != NULL;
    }
    p->count = ok ? count : 0, p->piece_room = most, p->packed_room = most_packed;
    return ok;
}

static bool packed_read(Nsp *nsp, u64 offset, u8 *out, size_t size) {
    Packed *p = &nsp->packed;
    if (!fits(offset, size, p->size)) return false;
    const View view = {&nsp->file, &nsp->program, &nsp->rom};
    u32 lo = 0, hi = p->count - 1;  // (the last piece that begins at or before the offset)
    while (lo < hi) {
        const u32 mid = (lo + hi + 1) / 2;
        if (p->pieces[mid].at <= offset) lo = mid;
        else hi = mid - 1;
    }
    for (u32 k = lo; size; k++) {
        const Piece *e = &p->pieces[k];
        const u64 len = (k + 1 < p->count ? p->pieces[k + 1].at : p->size) - e->at, in = offset - e->at;
        const size_t take = len - in < size ? (size_t)(len - in) : size;
        if (e->kind == 1) memset(out, 0, take);
        else if (e->kind == 0) {
            if (!section_read(&view, e->from + in, out, take)) return false;
        } else {
            while (__atomic_exchange_n(&p->lock, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);
            u32 slot = KEPT;
            for (u32 s = 0; s < KEPT; s++)
                if (p->kept[s].piece == k + 1) slot = s;
            bool ok = true;
            if (slot == KEPT) {
                slot = p->next++ % KEPT;
                p->kept[slot].piece = 0;
                ok = section_read(&view, e->from, p->packed, e->packed) && lz4_unpack(p->packed, e->packed, p->kept[slot].bytes, (size_t)len);
                if (ok) p->kept[slot].piece = k + 1;
            }
            if (ok) memcpy(out, p->kept[slot].bytes + in, take);
            __atomic_store_n(&p->lock, 0, __ATOMIC_RELEASE);
            if (!ok) return false;
        }
        out += take, offset += take, size -= take;
    }
    return true;
}

// (the data as the package has it, decrypted and unpacked: what the blocks kept in memory are read from, romcache.h)
static bool rom_read_plain(void *from, u64 offset, void *out, size_t size) {
    Nsp *nsp = from;
    if (nsp->vault == 1) return file_read(nsp, offset, out, size);
    if (nsp->vault == 2) return nsp->loose && loose_read(nsp->loose, nsp->sd, nsp->directory, offset, out, size);
    if (nsp->packed.count) return packed_read(nsp, offset, out, size);
    const View view = {&nsp->file, &nsp->program, &nsp->rom};
    return section_read(&view, offset, out, size);
}
#include "romcache.h"
bool nsp_read_rom(const Nsp *nsp, u64 offset, void *out, size_t size) {
    // (One package's data at a time, one reader at a time: a game reads from several threads.)
    static RomCache cache;
    static u32 busy;
    static u64 said_at;
    extern void nx2_log(const char *fmt, ...);
    const u64 total = nsp->vault ? nsp_rom_size((Nsp *)nsp) : nsp->packed.count ? nsp->packed.size : nsp->rom.size;
    const u64 began = armGetSystemTick();
    while (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) svcSleepThread(20000);
    if (rom_cache_of != nsp) {  // (another package: nothing kept is its)
        memset(cache.block, 0, sizeof cache.block), memset(cache.used, 0, sizeof cache.used);
        cache.clock = cache.next = 0, rom_cache_of = nsp;
    }
    const bool ok = romcache_read(&cache, rom_read_plain, (Nsp *)nsp, total, offset, out, size);
    // (how it goes, said now and then: every 4000 trips to the card)
    const u64 trips = cache.trips + cache.straight;
    const bool say = trips >= said_at + 4000;
    const u64 hits = cache.hits, misses = cache.misses, straight = cache.straight, card = cache.trips;
    if (say) said_at = trips;
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
    {  // (gl2.c says these of a picture that came late: how long the game's reads took in it, how many, of how much)
        __atomic_fetch_add(&nx2_rom_ticks, armGetSystemTick() - began, __ATOMIC_RELAXED);
        __atomic_fetch_add(&nx2_rom_reads, 1, __ATOMIC_RELAXED), __atomic_fetch_add(&nx2_rom_bytes, size, __ATOMIC_RELAXED);
    }
    if (say)
        nx2_log("[rom] the game's data kept in memory by the block: %u blocks were there when asked for, %u weren't (%u trips to the card for them), %u reads of a megabyte or more went straight\n",
                hits, misses, card, straight);
    return ok;
}
#endif
