// SPDX-License-Identifier: MIT
#ifdef NX2_LAUNCHER
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "nupbuild.h"
#include "nupbuilt.h"
#include "nuprom.h"
#include "nupseek.h"

extern const u8 nx2_template_start[], nx2_template_end[];

static void asset_path(char *path, const char *folder, const char *name) {
    snprintf(path, FS_MAX_PATH, "%s/%s", folder, name);
}

static bool save_file(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const bool written = fwrite(data, 1, size, f) == size;
    return !fclose(f) && written;
}

// A Switch game's folder is given the font its game is to draw text with (runtime/gl2.c: <folder>/font.ttf), when it has none:
// without one the game's SDK asks the system for its font, a Switch 2 refuses, and the SDK ends the game (result 3e80aa).
extern const u8 nx2_font_start[], nx2_font_end[];
static void give_font(const char *folder) {
    char path[FS_MAX_PATH];
    struct stat st;
    asset_path(path, folder, "font.ttf");
    if (nx2_font_end == nx2_font_start || !stat(path, &st)) return;
    const bool saved = save_file(path, nx2_font_start, (size_t)(nx2_font_end - nx2_font_start));
    nx2_log("[build] a font for the game's text put at %s: %s\n", path, saved ? "written" : "could NOT be written");
}

#include "gamefolder.h"
void nx2_game_folder(char *out, u64 id, const char *title) { game_folder_in(out, NX2_DATA, id, title); }
static bool write_port(const char *path, const char *folder, const char *title,
                       const char *game_path, const u8 *digest, u64 reserve, u64 game_mb, u64 title_id,
                       bool replace, u8 nsp, bool loose_archives, bool compat) {
    char temp[FS_MAX_PATH];
    const int length = snprintf(temp, sizeof temp, "%s.building", path);
    if (length < 0 || (size_t)length >= sizeof temp || strlen(game_path) >= FS_MAX_PATH) return false;
    const size_t size = nx2_template_end - nx2_template_start;
    u8 *image = malloc(size);
    if (!image) return false;
    memcpy(image, nx2_template_start, size);

    const size_t config_size = sizeof(NX2_TEMPLATE_CONFIG);
    char logs[FS_MAX_PATH];
    game_logs_of(logs, folder);
    if (strlen(folder) >= sizeof ((Nx2BuiltConfig *)0)->home || strlen(logs) >= sizeof ((Nx2BuiltConfig *)0)->logs) { free(image); return false; }
    unsigned settings = 0;
    for (size_t i = 0; i + sizeof(Nx2BuiltConfig) <= size; i++) {
        if (image[i] == 'N' && !memcmp(image + i, NX2_TEMPLATE_CONFIG, config_size)) {
            memcpy(image + i + offsetof(Nx2BuiltConfig, home), folder, strlen(folder) + 1);
            memcpy(image + i + offsetof(Nx2BuiltConfig, logs), logs, strlen(logs) + 1);
            memcpy(image + i + offsetof(Nx2BuiltConfig, reserve), &reserve, sizeof reserve);
            memcpy(image + i + offsetof(Nx2BuiltConfig, game_mb), &game_mb, sizeof game_mb);
            memcpy(image + i + offsetof(Nx2BuiltConfig, title_id), &title_id, sizeof title_id);
            memcpy(image + i + offsetof(Nx2BuiltConfig, nup_path), game_path, strlen(game_path) + 1);
            image[i + offsetof(Nx2BuiltConfig, nsp)] = nsp;
            image[i + offsetof(Nx2BuiltConfig, compat)] = compat;
            if (nsp) memcpy(image + i + offsetof(Nx2BuiltConfig, nsp_digest), digest, 32);
            settings++;
        }
    }

    u32 image_size = 0;
    if (size >= 0x80 && !memcmp(image + 0x10, "NRO0", 4)) memcpy(&image_size, image + 0x18, sizeof image_size);
    bool ok = settings == 1 && image_size >= 0x80 &&
              image_size <= size - 0x38 && !memcmp(image + image_size, "ASET", 4);
    if (ok) {
        u64 control_at, control_size;
        memcpy(&control_at, image + image_size + 0x18, sizeof control_at);
        memcpy(&control_size, image + image_size + 0x20, sizeof control_size);
        ok = control_at <= size - image_size && control_size <= size - image_size - control_at &&
             control_size >= 16 * 0x300;
        if (ok) {
            const char *build_id = loose_archives ? NCA_DIRECT_BUILD_ID : nsp ? NSP_DIRECT_BUILD_ID : NX2_DIRECT_BUILD_ID;
            memcpy(image + 0x40, build_id, 4);
            memcpy(image + 0x44, digest, 28);
            for (unsigned i = 0; i < 16; i++) {
                char *name = (char *)image + image_size + control_at + i * 0x300;
                memset(name, 0, 0x200);
                snprintf(name, 0x200, "%s", title);
            }
            ok = save_file(temp, image, size);
            char backup[FS_MAX_PATH];
            bool saved = false;
            if (ok && replace) {
                const int n = snprintf(backup, sizeof backup, "%s.%llu.bak", path, (unsigned long long)time(NULL));
                saved = n > 0 && (size_t)n < sizeof backup && rename(path, backup) == 0;
                ok = saved;
            }
            // (a launcher that keeps one runtime for every game writes it anew at each start: the one there makes way)
            if (ok && !replace) remove(path);
            if (ok) ok = rename(temp, path) == 0;
            if (!ok && saved) rename(backup, path);
        }
    }
    if (!ok) remove(temp);
    free(image);
    return ok;
}

#include "datamove.h"
static u64 cached_reserve(const char *folder, const char *stamp, const u8 *digest) {
    char path[FS_MAX_PATH];
    asset_path(path, folder, stamp);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    u8 saved[32];
    u64 reserve = 0;
    if (fread(saved, sizeof saved, 1, f) != 1 || memcmp(saved, digest, sizeof saved) ||
        fread(&reserve, sizeof reserve, 1, f) != 1) reserve = 0;
    fclose(f);
    struct stat st;
    asset_path(path, folder, "modules.bin");
    return stat(path, &st) == 0 && st.st_size > (off_t)sizeof(Nx2BuiltHeader) ? reserve : 0;
}

static u64 prepare_seek_indexes(Nup *n, const char *index, const char *folder,
                                Nx2BuildProgress progress, void *context) {
    FILE *f = fopen(index, "rb");
    if (!f) return 0;
    NupRomIndex header;
    u64 memory = 0;
    if (fread(&header, sizeof header, 1, f) == 1 && header.magic == NX2_ROM_INDEX_MAGIC &&
        !memcmp(header.digest, n->digest, sizeof header.digest) && header.count <= NX2_ROM_MAX_FILES) {
        NupRomSpan span;
        for (u32 i = 0; i < header.count && fread(&span, sizeof span, 1, f) == 1; i++)
            if (span.size >= NUP_SEEK_MIN_SIZE) memory += nup_seek_prepare(n, span.file, folder, progress, context);
    }
    fclose(f);
    return memory;
}

const char *nup_build_port(const char *nup_path, const char *port_path, const char *title, bool replace,
                           Nx2BuildProgress progress, void *context) {
    Nup *n;
    const int rc = nup_open(nup_path, &n);
    if (rc) {
        nx2_log("[build] could not open %s (error %d)\n", nup_path, (s64)rc);
        if (rc == NUP_INCOMPLETE_SPLIT) return "The split NUP is incomplete or unreadable. Check all numbered parts.";
        return "The NUP is incomplete or unreadable.";
    }
    const char *error = "No game program found in this NUP.";
    u32 package;
    if (nup_program(n, &package)) goto done;
    const u64 title_id = nup_title_id(&n->packages[package]);
    if (!title_id) goto done;

    // The TOC contains the game version and each file's digest. Each package set gets its own files.
    u64 id;
    memcpy(&id, n->digest, sizeof id);
    char folder[FS_MAX_PATH], path[FS_MAX_PATH];
    game_folder_in(folder, NX2_DATA, id, title);
    struct stat st;
    error = "Could not create the port folder on the SD card.";
    if (mkdir(folder, 0777) && (stat(folder, &st) || !S_ISDIR(st.st_mode))) goto done;
    if ((error = move_game(id, folder, progress, context))) goto done;
    nx2_log("[build] %s -> %s; files in %s\n", nup_path, port_path, folder);

    u64 reserve = cached_reserve(folder, "built-v2", n->digest);
    const bool have_index = reserve != 0;
    if (!reserve) reserve = cached_reserve(folder, "built-v1", n->digest);
    char ready[FS_MAX_PATH];
    asset_path(ready, folder, "built-v2");
    if (!reserve) {
        asset_path(path, folder, "modules.bin");
        error = "Could not prepare the game code. See the launcher log.";
        if (!nup_build_modules(n, package, path, &reserve, progress, context)) {
            remove(path);
            goto done;
        }
    }

    asset_path(path, folder, NX2_ROM_INDEX_PATH);
    u64 index_bytes = have_index && !stat(path, &st) && st.st_size > (off_t)sizeof(NupRomIndex) ? (u64)st.st_size : 0;
    if (!index_bytes) {
        progress(context, "Indexing files in the NUP", 0, 1);
        error = "Could not index the game files. See the launcher log.";
        if (!nup_build_rom_index(n, package, path, &index_bytes)) {
            remove(path);
            goto done;
        }
        u8 fingerprint[32 + sizeof reserve];
        memcpy(fingerprint, n->digest, 32);
        memcpy(fingerprint + 32, &reserve, sizeof reserve);
        error = "Could not finish writing the port files.";
        if (!save_file(ready, fingerprint, sizeof fingerprint)) goto done;
    }

    const u64 seek_memory = prepare_seek_indexes(n, path, folder, progress, context);
    progress(context, "Writing NRO", 1, 1);
    // This title makes its root heap of what it is told is free less 2826 MB (main+25bbcb8), and at startup stage 40 asks
    // that heap for 3189 MB in one piece, some 2374 MB in: a root of 5563 MB at least. Told of 7800 its root was 4974 MB,
    // the piece was a null and the stage's initializer faulted (2168-0002; log, 2026-11-26). Told of 8600 (a root of
    // 5774 MB) it had that piece, kept whole, and went on to stage 51, whose 297 MB were some 15 MB more than the root had
    // left (log, 14:12 the same day). 8960 makes the root 6134 MB, a little under what the game's own console gives it
    // (9120 MB less the program, less 2826: some 6170).
    // The stages' heaps reach 6099 MB into it (log, 14:26).
    // With nvn2.c's 504 MB of arrays in the program's bss the console had 8213 MB left for the game: 2079 MB outside its
    // heap, which ran out in play (MapPhysicalMemory refused 4174 times, the game in slow motion; log, 14:20). With those
    // asked of the heap only by a game that draws through nvn2.c, it should have some 8717 MB: about 2583 MB outside its
    // heap, where the game counts on 2826. A MapPhysicalMemory refused later in a run would still be this.
    u64 heap = title_id == 0x0400a3a01ee4c000 ? 8000 : title_id == 0x0400486024dec000 ? 8960 : 7800;
    // A Switch 2 game's number begins 04, a Switch game's 01. A NUP with a Switch game's program in it (one sold as a
    // "Switch 2 Edition" was: its SDK module had the same sizes throughout as an NSP's) is built as an NSP's is, but for
    // where its files are read from.
    const bool switch1 = (title_id >> 56) == 0x01;
    reserve += index_bytes + seek_memory + n->toc_size + NX2_ROM_DECODER_ALLOWANCE;
    if (switch1) {
        nx2_log("[build] title %x is a Switch game's (its number begins 01): built with the port's own renderer, 3200 MB for the game\n", title_id);
        heap = 3200;
        give_font(folder);
        reserve += (896ull + 544ull + 1792ull + 1536ull) << 20;  // (what an NSP's port keeps for the renderer: nsp_build_port, below)
    }
    if (write_port(port_path, folder, title, nup_path, n->digest, reserve, heap, title_id, replace, false, false, switch1)) {
        nx2_log("[build] ready: %s\n", port_path);
        error = NULL;
    } else {
        nx2_log("[build] could not publish the NRO: %s\n", port_path);
        error = "Could not write the NRO to the SD card.";
    }
done:
    if (error) nx2_log("[build] %s\n", error);
    nup_close(n);
    return error;
}

const char *nsp_build_port(const char *path, const char *port, const char *title, bool replace,
                           Nx2BuildProgress progress, void *context) {
    Nsp *nsp;
    NspInfo info;
    const char *error = nsp_open(path, &nsp, &info);
    if (error) return error;
    u64 id;
    memcpy(&id, info.digest, sizeof id);
    char folder[FS_MAX_PATH], modules[FS_MAX_PATH], stamp[FS_MAX_PATH];
    game_folder_in(folder, NX2_DATA, id, title);
    struct stat st;
    error = "Could not create the NSP port folder on the SD card.";
    if (mkdir(folder, 0777) && (stat(folder, &st) || !S_ISDIR(st.st_mode))) goto done;
    if ((error = move_game(id, folder, progress, context))) goto done;
    nx2_log("[build] %s %s -> %s; files in %s\n", info.loose_archives ? "NCA" : "NSP", path, port, folder);

    u64 reserve = cached_reserve(folder, "built-nsp-v1", info.digest);
    if (!reserve) {
        asset_path(modules, folder, "modules.bin");
        error = "Could not prepare the Switch 1 game code. See the launcher log.";
        if (!nsp_build_modules(nsp, modules, &reserve, progress, context)) {
            remove(modules);
            goto done;
        }
        u8 fingerprint[32 + sizeof reserve];
        memcpy(fingerprint, info.digest, 32);
        memcpy(fingerprint + 32, &reserve, sizeof reserve);
        asset_path(stamp, folder, "built-nsp-v1");
        error = "Could not finish writing the NSP port files.";
        if (!save_file(stamp, fingerprint, sizeof fingerprint)) goto done;
    }

    progress(context, "Writing NRO", 1, 1);
    give_font(folder);
    const u64 modules_mb = reserve >> 20;
    const int dump_kind = nsp_vault_kind(path);
    // (a Switch 2 game's number begins 04: its own graphics, and the room a NUP of such a game is given)
    const bool switch2 = (info.title_id >> 56) == 0x04;
    u64 game_mb = 3200;
    if (dump_kind == 2) reserve += 384ull << 20;  // (the tables of its files, made in memory)
    if (switch2) {
        nx2_log("[build] title %x is a Switch 2 game's: built with its own graphics\n", info.title_id);
        game_mb = info.title_id == 0x0400a3a01ee4c000 ? 8000 : info.title_id == 0x0400486024dec000 ? 8960 : 7800;
        reserve += NX2_ROM_DECODER_ALLOWANCE;
    } else {
        reserve += 896ull << 20;  // The compatibility renderer keeps a second copy of the game's textures and buffers.
        reserve += 544ull << 20;  // Its command words, kept lists and programs (nvn2.c: 536 MB), asked of the heap now, not arrays of the program.
        reserve += 1792ull << 20;  // The ASTC texture data it keeps with OpenGL at once (nvn2.c: 2048 MB at most, where it was 384).
        // (and with Eden's graphics core the driver's memory is the host's heap too: with 3522 MB in all a malloc of 98 MB had
        // nothing in a game's busy scene, 445 MB free in pieces, while 2.5 GB of the console's were nobody's; build/fix_budget.py)
        reserve += 1536ull << 20;
        // (modules over 512 MB together, a bss of gigabytes: the game is told of that much less, as its own console would leave it,
        // and the host's part and the game's are 8546 MB at most; build/fix_bigbss.py)
        if (modules_mb > 512) game_mb = modules_mb - 512 < 2688 ? 3200 - (modules_mb - 512) : 512;
        if (game_mb != 3200) nx2_log("[build] the game's code and bss are %u MB: the game is told of %u MB\n", modules_mb, game_mb);
    }
    error = write_port(port, folder, title, path, info.digest, reserve, game_mb, info.title_id, replace, switch2 ? 2 : 1, info.loose_archives, false)
        ? NULL : "Could not write the NRO to the SD card.";
done:
    if (error) nx2_log("[build] %s\n", error);
    nsp_close(nsp);
    return error;
}

// 1: this NSP's code is neither prepared nor was its preparation tried before, so the launcher prepares it when it first
// lists it (a Switch game's code was prepared only when the game was chosen: the wait came at the first start). With `tried`
// the try is noted in the game's folder, so one that can't be prepared isn't tried again at every start of the launcher;
// choosing the game still tries.
bool nsp_first_seen(const u8 *digest, const char *title, bool tried) {
    u64 id;
    memcpy(&id, digest, sizeof id);
    char folder[FS_MAX_PATH], path[FS_MAX_PATH];
    game_folder_in(folder, NX2_DATA, id, title);
    asset_path(path, folder, "seen-nsp-v2");
    struct stat st;
    if (tried) {
        if (mkdir(folder, 0777) && (stat(folder, &st) || !S_ISDIR(st.st_mode))) return false;
        return save_file(path, digest, 32);
    }
    // (prepared before, where it was kept before: that is copied when the game is chosen)
    char old[FS_MAX_PATH];
    snprintf(old, sizeof old, MOVE_NEWER "/%016llx", (unsigned long long)id);
    if (cached_reserve(old, "built-nsp-v1", digest)) return false;
    snprintf(old, sizeof old, MOVE_OLD "/%016llx", (unsigned long long)id);
    if (cached_reserve(old, "built-nsp-v1", digest)) return false;
    return !cached_reserve(folder, "built-nsp-v1", digest) && stat(path, &st) != 0;
}
#endif
