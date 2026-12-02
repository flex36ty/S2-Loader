// SPDX-License-Identifier: MIT
// List game backups on the SD card and hand off to a port for the selected entry.
#ifdef NX2_LAUNCHER
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <switch.h>
#include "nupbuild.h"
#include "nupbuilt.h"
#include "nupsettings.h"
#include "recover.h"

#define GAMES_DIR "sdmc:/switch/s2loader"
#define OLD_GAMES_DIR "sdmc:/switch/nuplauncher"  // (NUP Launcher's: still read; its dumps are left where they are)
#define LEGACY_GAMES_DIR "sdmc:/switch/nx2-relink"
#define KAIDUMP_DUMPS "sdmc:/switch/KaiDump/dumps"  // (what KaiDump left is still listed)
// (Game Vault's: copies of the installed archives, and decrypted dumps. Read only: nothing is put into its folders.)
#define VAULT_DIR "sdmc:/gamevault"
#define VAULT_OLD_BACKUPS "sdmc:/game-backups"
#define MAX_GAMES 128
#define LIBRARY_VIEW NX2_SETTINGS "/library-view"
enum { SCREEN_W = 1280, SCREEN_H = 720 };

typedef struct {
    char file[FS_MAX_PATH];   // Package path, or the folder of a loose NCA backup.
    char name[128];           // its file name, as a port is named
    char title[256];          // what its package says it is
    u64 title_id;
    u32 version;
    unsigned parallel_loading;
    NupAudioMode audio;
    NupGraphicsMode graphics;
    bool loose, split, nsp, archive_backup, has_digest, direct_nup, audio_settings, diag[NUP_DIAG_COUNT];
    u8 digest[32];
    int vault_dump;           // one of Game Vault's decrypted dumps (nsp_vault_kind)
    bool vault;               // it is in one of Game Vault's folders
    const char *build_error;
    u64 size;                 // the file's (0: in several, or not known)
    u32 *icon, *icon_small;   // its picture, in two sizes (NULL: none, or not read yet)
    const char *last_run;     // how it ended last (NULL: not known)
} Game;

static Game games[MAX_GAMES];
static int game_count;

// (after the two, a row for each fault-finding tool: SETTINGS_DIAG + which)
typedef enum { SETTINGS_PARALLEL, SETTINGS_AUDIO, SETTINGS_GRAPHICS, SETTINGS_DIAG, SETTINGS_LAST = SETTINGS_DIAG + NUP_DIAG_COUNT - 1 } SettingsRow;
typedef enum { PAGE_GAMES, PAGE_VAULT, PAGE_SETTINGS, PAGE_ASK } LauncherPage;

static const u32 background = RGBA8_MAXALPHA(19, 24, 33);
static const u32 panel = RGBA8_MAXALPHA(29, 37, 50);
static const u32 edge = RGBA8_MAXALPHA(67, 81, 101);
static const u32 selected_fill = RGBA8_MAXALPHA(40, 61, 90);
static const u32 accent = RGBA8_MAXALPHA(165, 201, 255);
static const u32 ink = RGBA8_MAXALPHA(241, 244, 251);
static const u32 muted = RGBA8_MAXALPHA(177, 192, 211);

extern const u8 nx2_font[];   // tools/font.py's coverage atlas, also used by menu2.c

static void fill_rect(u32 *pixels, u32 pitch, int x, int y, int w, int h, u32 color) {
    for (int j = 0; j < h; j++) {
        u32 *row = pixels + (y + j) * pitch + x;
        for (int i = 0; i < w; i++) row[i] = color;
    }
}

static u8 next_glyph(const char **text) {
    const u8 *p = (const u8 *)*text;
    const u8 first = *p++;
    unsigned code = first;
    if (first >= 0xc2 && first <= 0xf4) {
        unsigned continuation = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        code = first & (0x3f >> continuation);
        for (; continuation && (*p & 0xc0) == 0x80; continuation--) code = (code << 6) | (*p++ & 0x3f);
        if (continuation) code = '?';
    } else if (first >= 0x80) code = '?';
    *text = (const char *)p;
    return code <= 255 ? code : '?';
}

static void draw_text(u32 *pixels, u32 pitch, int x, int y, int right, int scale, u32 color, const char *text) {
    u16 metrics[4];
    memcpy(metrics, nx2_font, sizeof metrics);
    const int atlas_w = metrics[0], cell_w = metrics[2], cell_h = metrics[3];
    const u8 *advance = nx2_font + sizeof metrics;
    const u8 *atlas = advance + 224;
    while (*text && x + cell_w * scale <= right && y + cell_h * scale <= SCREEN_H) {
        const u8 c = next_glyph(&text);
        if (c < 32) continue;
        const int glyph = c - 32;
        const u8 *mask = atlas + (glyph / 16 * cell_h) * atlas_w + glyph % 16 * cell_w;
        for (int j = 0; j < cell_h; j++) {
            for (int i = 0; i < cell_w; i++) {
                const u32 alpha = mask[j * atlas_w + i];
                if (!alpha) continue;
                for (int dy = 0; dy < scale; dy++) {
                    u32 *dst = pixels + (y + j * scale + dy) * pitch + x + i * scale;
                    for (int dx = 0; dx < scale; dx++) {
                        const u32 bg = dst[dx];
                        dst[dx] = RGBA8_MAXALPHA(
                            ((color & 255) * alpha + (bg & 255) * (255 - alpha)) / 255,
                            (((color >> 8) & 255) * alpha + ((bg >> 8) & 255) * (255 - alpha)) / 255,
                            (((color >> 16) & 255) * alpha + ((bg >> 16) & 255) * (255 - alpha)) / 255);
                    }
                }
            }
        }
        x += advance[glyph] * scale;
    }
}

static void draw_tabs(u32 *pixels, u32 pitch, LauncherPage page) {
    draw_text(pixels, pitch, 64, 29, 1216, 2, ink, "S2 Loader");
    draw_text(pixels, pitch, 64, 80, 1216, 1, page == PAGE_GAMES ? accent : muted, "[L] Games");
    draw_text(pixels, pitch, 210, 80, 1216, 1, page == PAGE_VAULT ? accent : muted, "[R] Game Vault");
    fill_rect(pixels, pitch, 64, 108, 1152, 1, edge);
}

#include "library.h"

static void draw_vault(u32 *pixels, u32 pitch, const char *message) {
    draw_tabs(pixels, pitch, PAGE_VAULT);
    fill_rect(pixels, pitch, 64, 126, 1152, 178, panel);
    draw_text(pixels, pitch, 86, 144, 1194, 1, ink, "Game Vault");
    draw_text(pixels, pitch, 86, 183, 1194, 1, muted, "Back up and restore games, updates and saves, and dump games to play here.");
    draw_text(pixels, pitch, 86, 219, 1194, 1, muted, "What it dumps is in the list of games when you come back.");
    draw_text(pixels, pitch, 86, 255, 1194, 1, muted, "In Game Vault, press the right stick to come back to S2 Loader.");
    if (message) draw_text(pixels, pitch, 64, 594, 1216, 1, accent, message);
    fill_rect(pixels, pitch, 64, 638, 1152, 1, edge);
    draw_text(pixels, pitch, 64, 652, 1216, 1, ink, "[A] Open Game Vault     [B] Back");
}

// How the game's last run ended and what is done about it, to the right of its settings (recover.h)
static void draw_last_run(u32 *pixels, u32 pitch, const Game *game, int x, int y, int step) {
    Recover r;
    char line[96];
    draw_text(pixels, pitch, x, y, 1210, 1, accent, "Last run");
    y += step;
    if (!recover_load(game->title_id, &r)) {
        draw_text(pixels, pitch, x, y, 1210, 1, ink, "Nothing is known of one yet.");
        return;
    }
    const char *how = "It ended normally.";
    if (r.running) how = r.end == END_FROZE ? "It stood still." : "It crashed, or was closed.";
    else if (r.end == END_ABORT) how = "The game ended itself.";
    else if (r.end == END_FROZE) how = "It stood still and was closed.";
    else if (r.end == END_CLOSED) how = "You closed it.";
    draw_text(pixels, pitch, x, y, 1210, 1, ink, how);
    y += step;
    if (r.secs >= 60) snprintf(line, sizeof line, "It ran for about %u min, %u pictures.", (unsigned)(r.secs / 60), (unsigned)r.pictures);
    else snprintf(line, sizeof line, "It ran for about %u s, %u pictures.", (unsigned)r.secs, (unsigned)r.pictures);
    draw_text(pixels, pitch, x, y, 1210, 1, ink, line);
    y += step;
    if (r.end == END_ABORT && r.reason) {
        snprintf(line, sizeof line, "Its error code: 2%03u-%04u", (unsigned)(r.reason & 0x1FF), (unsigned)(r.reason >> 9 & 0x1FFF));
        draw_text(pixels, pitch, x, y, 1210, 1, ink, line);
        y += step;
    }
    if (r.missing) {
        snprintf(line, sizeof line, "It asked for %u things the port lacks", (unsigned)r.missing);
        draw_text(pixels, pitch, x, y, 1210, 1, ink, line);
        y += step;
    }
    if (!game->diag[NUP_DIAG_AUTO]) {
        draw_text(pixels, pitch, x, y, 1210, 1, muted, "Auto recovery is off.");
        return;
    }
    draw_text(pixels, pitch, x, y, 1210, 1, muted, "It was started with");
    y += step;
    draw_text(pixels, pitch, x, y, 1210, 1, r.way ? accent : ink, recover_way_name(r.way));
    if (r.settled && r.tried) {
        y += step;
        draw_text(pixels, pitch, x, y, 1210, 1, muted, "Other ways were tried: this one stays.");
    }
}

#include "settingspage.h"

// Before a game that crashed again and again is started (recover.h): as it is, with the other graphics, or not.
static NupGraphicsMode other_graphics(const Game *game) { return game->graphics == NUP_GRAPHICS_NATIVE ? NUP_GRAPHICS_EDEN : NUP_GRAPHICS_NATIVE; }
static void draw_ask(u32 *pixels, u32 pitch, const Game *game, const char *message) {
    Recover r;
    char line[128];
    recover_load(game->title_id, &r);
    draw_text(pixels, pitch, 64, 29, 1216, 2, ink, "This game keeps crashing");
    fill_rect(pixels, pitch, 64, 108, 1152, 1, edge);
    draw_text(pixels, pitch, 64, 140, 1216, 1, muted, game->title);
    snprintf(line, sizeof line, "It seems to have crashed %u times in a row with these settings,", (unsigned)(r.crashes + 1));
    draw_text(pixels, pitch, 64, 200, 1216, 1, ink, line);
    snprintf(line, sizeof line, "the last time after about %u seconds. Graphics: %s.", (unsigned)r.secs, nup_graphics_name(game->graphics));
    draw_text(pixels, pitch, 64, 238, 1216, 1, ink, line);
    draw_text(pixels, pitch, 64, 290, 1216, 1, muted, "A crash closes the program this was started over.");
    if (r.end == END_ABORT && r.reason) {
        snprintf(line, sizeof line, "It ended itself with error 2%03u-%04u.", (unsigned)(r.reason & 0x1FF), (unsigned)(r.reason >> 9 & 0x1FFF));
        draw_text(pixels, pitch, 64, 328, 1216, 1, muted, line);
    }
    snprintf(line, sizeof line, "[A] Start anyway     [Y] Set Graphics to %s and start     [B] Back", nup_graphics_name(other_graphics(game)));
    if (message) draw_text(pixels, pitch, 64, 590, 1216, 1, accent, message);
    fill_rect(pixels, pitch, 64, 638, 1152, 1, edge);
    draw_text(pixels, pitch, 64, 652, 1216, 1, ink, line);
}

static bool launcher_draw(Framebuffer *fb, LauncherPage page, int selected, SettingsRow settings,
                          const char *message) {
    u32 stride;
    u32 *pixels = framebufferBegin(fb, &stride);
    if (!pixels) return false;
    const u32 pitch = stride / sizeof(*pixels);
    fill_rect(pixels, pitch, 0, 0, SCREEN_W, SCREEN_H, background);
    if (page == PAGE_SETTINGS) draw_game_settings(pixels, pitch, &games[selected], settings, message);
    else if (page == PAGE_VAULT) draw_vault(pixels, pitch, message);
    else if (page == PAGE_ASK) draw_ask(pixels, pitch, &games[selected], message);
    else draw_library(pixels, pitch, selected, message);
    framebufferEnd(fb);
    return true;
}

static bool file_exists(FsFileSystem *sd, const char *path) {
    FsFile probe;
    if (R_FAILED(fsFsOpenFile(sd, path + sizeof("sdmc:") - 1, FsOpenMode_Read, &probe))) return false;
    fsFileClose(&probe);
    return true;
}

static void adjacent_port(const Game *game, char *port) {
    if (game->vault) {
        u64 id;
        memcpy(&id, game->digest, sizeof id);
        char folder[FS_MAX_PATH];
        nx2_game_folder(folder, id, game->title);
        snprintf(port, FS_MAX_PATH, "%.700s/game.nca.nro", folder);
        return;
    }
    if (game->nsp) {
        snprintf(port, FS_MAX_PATH, "%s%s", game->file, game->archive_backup ? "/game.nca.nro" : ".nro");
        return;
    }
    const size_t length = strlen(game->file);
    memcpy(port, game->file, length - 4);
    memcpy(port + length - 4, ".nro", sizeof ".nro");
}

// NX2_LAUNCHER_SHARED ("NUP Launcher Test"): no .nro is made for a game. One copy of the runtime is kept on the card, outside
// /switch so the homebrew menu doesn't list it, and written with the chosen game's settings each time a game is started: a new
// launcher's runtime is every game's at once, and a game's own folder (its code, save and log) is where it always was. The
// .nro files an ordinary launcher made are neither used nor touched.
#ifdef NX2_LAUNCHER_SHARED
#define SHARED_DIR NX2_DATA "/launcher"
#define SHARED_PORT SHARED_DIR "/runtime.nro"
#endif

static bool find_port(const Game *game, char *port) {
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    if (!sd) return false;
#ifdef NX2_LAUNCHER_SHARED
    snprintf(port, FS_MAX_PATH, "%s", SHARED_PORT);
    return file_exists(sd, port);
#endif

    if (game->split || game->nsp) {
        adjacent_port(game, port);
        return file_exists(sd, port);
    }
    if (!strcmp(game->file, LEGACY_GAMES_DIR "/game.nup")) {
        // The Pokopia dump on this card uses the generic name game.nup. This port uses the installed RomFS.
        snprintf(port, FS_MAX_PATH, "sdmc:/switch/pokopia.nro");
        if (file_exists(sd, port)) return true;
    }
    if (game->loose) {
        const int root_length = (int)(strrchr(game->file, '/') - game->file);
        const int size = snprintf(port, FS_MAX_PATH, "%.*s/%s/%s.nro", root_length, game->file, game->name, game->name);
        if (size > 0 && size < FS_MAX_PATH && file_exists(sd, port)) return true;
    }
    adjacent_port(game, port);
    if (file_exists(sd, port)) return true;
    if (game->title_id == NX2_POKOPIA_TITLE_ID) {
        snprintf(port, FS_MAX_PATH, "sdmc:/switch/pokopia.nro");
        if (file_exists(sd, port)) return true;
    }
    return false;
}

typedef enum { EXTERNAL_PORT, STANDALONE_SETTINGS_PORT, DIRECT_PORT, REBUILD_PORT } PortKind;

static PortKind port_kind(const Game *game, const char *port) {
    if (!game->has_digest) return EXTERNAL_PORT;
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    FsFile file;
    if (!sd || R_FAILED(fsFsOpenFile(sd, port + 5, FsOpenMode_Read, &file))) return EXTERNAL_PORT;
    u8 build_id[32];
    u64 bytes = 0;
    const Result rc = fsFileRead(&file, 0x40, build_id, sizeof build_id, FsReadOption_None, &bytes);
    fsFileClose(&file);
    if (R_FAILED(rc) || bytes != sizeof build_id) return EXTERNAL_PORT;
    const char *direct_id = game->archive_backup ? NCA_DIRECT_BUILD_ID : game->nsp ? NSP_DIRECT_BUILD_ID : NX2_DIRECT_BUILD_ID;
    if (!memcmp(build_id, direct_id, 4))
        return memcmp(build_id + 4, game->digest, 28) ? REBUILD_PORT : DIRECT_PORT;
    if (game->archive_backup) return REBUILD_PORT;
    if (game->nsp)
        return !memcmp(build_id, "NSP", 3) && build_id[3] >= '1' && build_id[3] <= '6' ?
               REBUILD_PORT : EXTERNAL_PORT;
    // Earlier direct templates used NUP2 through NUPF. The first template used only the dump digest.
    if (!memcmp(build_id, "NUP", 3) &&
        ((build_id[3] >= '2' && build_id[3] <= '9') || (build_id[3] >= 'A' && build_id[3] <= 'F')))
        return REBUILD_PORT;
    u64 audio_title;
    memcpy(&audio_title, build_id + 24, sizeof audio_title);
    if (audio_title && audio_title == game->title_id && !memcmp(build_id + 20, NX2_AUDIO_PORT_TAG, 4))
        return STANDALONE_SETTINGS_PORT;
    return memcmp(build_id, game->digest, sizeof build_id) ? EXTERNAL_PORT : REBUILD_PORT;
}

typedef struct {
    Framebuffer *framebuffer;
    int game;
} BuildScreen;

static void build_progress(void *context, const char *phase, u64 done, u64 total) {
    const BuildScreen *screen = context;
    char status[256];
    snprintf(status, sizeof status, "%s: %u%%", phase, total ? (unsigned)(done * 100 / total) : 0);
    launcher_draw(screen->framebuffer, PAGE_GAMES, screen->game, SETTINGS_PARALLEL, status);
}

static void prepare_port(Framebuffer *framebuffer, int index) {
    Game *game = &games[index];
    char port[FS_MAX_PATH];
#ifdef NX2_LAUNCHER_SHARED
    // (always written: the runtime there has the settings of the game started last. The game's code is prepared the first
    // time only, as an ordinary launcher's is.)
    game->direct_nup = !game->nsp && game->title_id;
    game->audio_settings = game->direct_nup;
    fsFsCreateDirectory(fsdevGetDeviceFileSystem("sdmc"), SHARED_DIR + 5);
    snprintf(port, sizeof port, "%s", SHARED_PORT);
    BuildScreen shared_screen = {framebuffer, index};
    build_progress(&shared_screen, game->archive_backup ? "Opening NCA backup" : game->nsp ? "Opening NSP" : "Opening NUP", 0, 0);
    game->build_error = game->nsp ? nsp_build_port(game->file, port, game->title, false, build_progress, &shared_screen)
                                 : nup_build_port(game->file, port, game->title, false, build_progress, &shared_screen);
    nx2_log("[launcher] one runtime for every game: %s written for %s (%s)\n", port, game->file, game->build_error ? game->build_error : "ready");
    nx2_log_flush();
    return;
#endif
    const bool installed = find_port(game, port);
    const PortKind kind = installed && (!(game->split || game->nsp) || game->has_digest) ?
        port_kind(game, port) : REBUILD_PORT;
    game->direct_nup = !game->nsp && game->title_id && (kind == DIRECT_PORT || kind == REBUILD_PORT);
    game->audio_settings = game->direct_nup || kind == STANDALONE_SETTINGS_PORT;
    if (kind != REBUILD_PORT) {
        game->build_error = NULL;
        return;
    }
    if (!installed) adjacent_port(game, port);
    BuildScreen screen = {framebuffer, index};
    build_progress(&screen, game->archive_backup ? "Opening NCA backup" : game->nsp ? "Opening NSP" : "Opening NUP", 0, 0);
    game->build_error = game->nsp ? nsp_build_port(game->file, port, game->title, installed, build_progress, &screen)
                                 : nup_build_port(game->file, port, game->title, installed, build_progress, &screen);
    nx2_log_flush();
}

static bool save_parallel_setting(const Game *game, unsigned limit) {
    const bool saved = nup_parallel_save(game->title_id, limit);
    const unsigned value = saved ? limit : nup_parallel_load(game->title_id);
    for (int i = 0; i < game_count; i++)
        if (games[i].title_id == game->title_id) games[i].parallel_loading = value;
    return saved;
}

static bool save_graphics_setting(const Game *game, NupGraphicsMode mode) {
    const bool saved = nup_graphics_save(game->title_id, mode);
    const NupGraphicsMode value = saved ? mode : nup_graphics_load(game->title_id);
    for (int i = 0; i < game_count; i++)
        if (games[i].title_id == game->title_id) games[i].graphics = value;
    return saved;
}

static bool save_diag_setting(const Game *game, int which, bool on) {
    const bool saved = nup_diag_save(game->title_id, which, on);
    const bool value = saved ? on : nup_diag_load(game->title_id, which);
    for (int i = 0; i < game_count; i++)
        if (games[i].title_id == game->title_id) games[i].diag[which] = value;
    return saved;
}

static bool save_audio_setting(const Game *game, NupAudioMode mode) {
    const bool saved = nup_audio_save(game->title_id, mode);
    const NupAudioMode value = saved ? mode : nup_audio_load(game->title_id);
    for (int i = 0; i < game_count; i++)
        if (games[i].title_id == game->title_id) games[i].audio = value;
    return saved;
}

static bool schedule_nro(const char *path) {
    char args[FS_MAX_PATH + 2];
    snprintf(args, sizeof args, "\"%s\"", path);
    const Result rc = envSetNextLoad(path, args);
    nx2_log("[launcher] next load: %s (result %x)\n", path, (u64)rc);
    return R_SUCCEEDED(rc);
}

// A Switch game in an NSP is handed to the Switch emulator on the card, when there is one (eden-nx2: a program of its own,
// started with the game's path as its argument, so nothing of it is in this one). Its graphics, sound and system services are
// an emulator's, known to thousands of games, where a port's own renderer knows the few it has met. NUP Launcher Test only.
#ifdef NX2_LAUNCHER_SHARED
#define EMULATOR_NRO "sdmc:/switch/eden-nx2/eden-switch2.nro"
static bool emulator_takes(const Game *game) {
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    return game->nsp && !game->archive_backup && sd && file_exists(sd, EMULATOR_NRO);
}
static const char *launcher_schedule_emulator(const Game *game) {
    char args[2 * FS_MAX_PATH + 8];
    snprintf(args, sizeof args, "\"%s\" \"%s\"", EMULATOR_NRO, game->file);
    const Result rc = envSetNextLoad(EMULATOR_NRO, args);
    nx2_log("[launcher] a Switch game, handed to the emulator: %s with %s (result %x)\n", EMULATOR_NRO, game->file, (u64)rc);
    return R_SUCCEEDED(rc) ? NULL : "The homebrew loader could not start the emulator.";
}
#endif

static const char *launcher_schedule_port(const Game *game) {
    if (game->build_error) return game->build_error;
    char port[FS_MAX_PATH] = {0};
    nx2_log("[launcher] chosen: %s\n", game->file);
    if (!find_port(game, port)) {
        nx2_log("[launcher] port missing or unreadable: %s\n", port);
        return "The matching .nro is missing or unreadable.";
    }

    return schedule_nro(port) ? NULL : "The homebrew loader could not schedule this port.";
}

// Game Vault: /switch/game-vault.nro, or the one of the highest number beside it. It is told where this launcher is, to come back to.
static char launcher_self[FS_MAX_PATH];
static bool vault_find(FsFileSystem *sd, char *path) {
    snprintf(path, FS_MAX_PATH, "sdmc:/switch/game-vault.nro");
    if (file_exists(sd, path)) return true;
    static const char *const folders[] = {"sdmc:/switch", "sdmc:/switch/game-vault"};
    char best[FS_MAX_PATH] = "";
    for (unsigned k = 0; k < sizeof folders / sizeof *folders; k++) {
        FsDir dir;
        if (R_FAILED(fsFsOpenDirectory(sd, folders[k] + 5, FsDirOpenMode_ReadFiles, &dir))) continue;
        FsDirectoryEntry e;
        s64 got = 0;
        while (R_SUCCEEDED(fsDirRead(&dir, &got, 1, &e)) && got) {
            const size_t n = strlen(e.name);
            if (n < 5 || strncasecmp(e.name, "game-vault", 10) || strcasecmp(e.name + n - 4, ".nro")) continue;
            const char *slash = strrchr(best, '/');
            if (best[0] && strcasecmp(e.name, slash ? slash + 1 : best) <= 0) continue;
            snprintf(best, sizeof best, "%s/%.255s", folders[k], e.name);
        }
        fsDirClose(&dir);
    }
    if (!best[0]) return false;
    snprintf(path, FS_MAX_PATH, "%s", best);
    return true;
}
static const char *launcher_schedule_vault(FsFileSystem *sd) {
    if (!sd) return "The SD card is unavailable.";
    char path[FS_MAX_PATH], args[2 * FS_MAX_PATH + 32];
    if (!vault_find(sd, path)) return "Put Game Vault at /switch/game-vault.nro.";
    if (launcher_self[0] && !strchr(launcher_self, '"')) snprintf(args, sizeof args, "\"%s\" --back \"%s\"", path, launcher_self);
    else snprintf(args, sizeof args, "\"%s\"", path);
    const Result rc = envSetNextLoad(path, args);
    nx2_log("[launcher] Game Vault: %s (result %x); it comes back to %s\n", path, (u64)rc, launcher_self[0] ? launcher_self : "the launcher it finds");
    return R_SUCCEEDED(rc) ? NULL : "The homebrew loader could not open Game Vault.";
}

void nx2_data_settings(void);  // datamove.h: the settings kept elsewhere before, copied once
void nx2_boot_up(void);   // main.c: the log's folder and writer
void nx2_step(const char *what);   // main.c: a line in <folder>/step.txt, with the C library alone (for a black screen)

// A Switch game's own name and picture, as its package has them. (The picture is looked for once the list is shown.)
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_image.h"
#pragma GCC diagnostic pop
static const char *game_last_run(const Game *game) {
    Recover r;
    if (!game->title_id || !recover_load(game->title_id, &r)) return NULL;
    if (r.running) return r.end == END_FROZE ? "It stood still" : "Crashed or closed";
    return r.end == END_ABORT ? "It ended itself" : r.end == END_FROZE ? "It stood still" : r.end == END_CLOSED ? "You closed it" : "Ended normally";
}
static void game_name(Game *game) {
    char title[0x201];
    if (nsp_control(game->file, title, NULL, NULL) && title[0]) snprintf(game->title, sizeof game->title, "%s", title);
}
// The name and the picture of a game as the console has them, for a dump that has neither. (Asked of the system's list of what is installed;
// a game that isn't installed has none there.)
static NsApplicationControlData *installed_data;
static u64 installed_of;
static size_t installed_size;
static bool installed_control(u64 title_id) {
    enum { ROOM = 0x4000 + (4 << 20) };  // (with a Switch's 0x24000 bytes a Switch 2 refuses a game it has: control.c)
    static int state;
    if (!state) state = R_SUCCEEDED(nsInitialize()) ? 1 : -1;
    if (state < 0 || !title_id) return false;
    if (!installed_data && !(installed_data = malloc(ROOM))) return false;
    if (installed_of == title_id) return installed_size != 0;
    installed_of = title_id, installed_size = 0;
    for (int way = 0; way < 3 && !installed_size; way++) {
        u64 got = 0;
        u32 unknown = 0;
        const Result rc = way < 2 ? nsGetApplicationControlData2(NsApplicationControlSource_Storage, title_id, installed_data, ROOM, 0, way ? 0 : 1, &got, &unknown)
                                  : nsGetApplicationControlData(NsApplicationControlSource_Storage, title_id, installed_data, ROOM, &got);
        if (R_SUCCEEDED(rc) && got > sizeof installed_data->nacp && got <= ROOM) installed_size = got;
    }
    return installed_size != 0;
}
static void vault_name(Game *game) {
    if (game->title_id && installed_control(game->title_id)) {
        const char *lang = (const char *)&installed_data->nacp;  // (sixteen languages' names, 0x200 bytes of 0x300 each)
        for (int k = 0; k < 16; k++)
            if ((u8)lang[k * 0x300] >= 0x20) {
                snprintf(game->title, sizeof game->title, "%.255s", lang + k * 0x300);
                return;
            }
    }
    // (the name Game Vault keeps beside a backup of it)
    char path[FS_MAX_PATH];
    if (snprintf(path, sizeof path, "%s/../game-name.txt", game->file) >= (int)sizeof path) return;
    char *up = strstr(path, "/../");
    for (char *c = up; c > path && *--c != '/';) *c = 0;
    const size_t at = strlen(path);
    if (at + sizeof "game-name.txt" > sizeof path) return;
    memcpy(path + at, "game-name.txt", sizeof "game-name.txt");
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[sizeof game->title] = {0};
    if (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0]) snprintf(game->title, sizeof game->title, "%s", line);
    }
    fclose(f);
}
static bool game_picture(Game *game) {
    u8 *jpeg = NULL;
    size_t bytes = 0;
    int w = 0, h = 0, parts = 0;
    bool made = false;
    if (!game->nsp) return false;
    if (!nsp_control(game->file, NULL, &jpeg, &bytes)) {
        if (!game->vault || !installed_control(game->title_id)) return false;
        bytes = installed_size - sizeof installed_data->nacp;
        if (!(jpeg = malloc(bytes))) return false;
        memcpy(jpeg, installed_data->icon, bytes);
    }
    u8 *texels = bytes < 1u << 20 ? stbi_load_from_memory(jpeg, (int)bytes, &w, &h, &parts, 4) : NULL;
    if (texels && w == h && w >= 16 && w <= 2048) made = library_icon(game, (const u32 *)texels, w);
    stbi_image_free(texels);
    free(jpeg);
    return made;
}
static void scan_nca_package(Game *game) {
    Nsp *package;
    NspInfo info;
    game->build_error = nsp_open(game->file, &package, &info);
    if (game->build_error) {
        nx2_log("[launcher] %s: %s\n", game->title, game->build_error);
        return;
    }
    memcpy(game->digest, info.digest, sizeof game->digest);
    game->has_digest = true;
    game->title_id = info.title_id;
    game->version = info.version;
    nsp_close(package);
    game_name(game);
}

static void scan_games(FsFileSystem *sd, const char *directory, bool loose) {
    nx2_log("[launcher] looking for game dumps in %s\n", directory);
    FsDir d;
    if (R_SUCCEEDED(fsFsOpenDirectory(sd, directory + 5, FsDirOpenMode_ReadFiles, &d))) {
        const int first_game = game_count;
        bool archive_metadata = false, archive_content = false;
        FsDirectoryEntry e;
        s64 got = 0;
        while (game_count < MAX_GAMES && R_SUCCEEDED(fsDirRead(&d, &got, 1, &e)) && got) {
            const size_t name_length = strlen(e.name);
            if (e.file_size > 0 && name_length > 4 && !strcasecmp(e.name + name_length - 4, ".nca")) {
                if (name_length > 9 && !strcasecmp(e.name + name_length - 9, ".cnmt.nca")) archive_metadata = true;
                else archive_content = true;
                continue;
            }
            // (a card image, .xci, is read as an NSP is: nspread.c)
            const bool nsp = name_length > 4 && (!strcasecmp(e.name + name_length - 4, ".nsp") || !strcasecmp(e.name + name_length - 4, ".xci"));
            const size_t stem = nsp ? name_length - 4 : nup_name_length(e.name);
            if (!stem || stem >= sizeof games[0].name) continue;
            const bool split = e.name[stem + 4] != '\0';
            Game *g = &games[game_count];
            const int path_size = snprintf(g->file, sizeof g->file, "%s/%.*s", directory, (int)(stem + 4), e.name);
            if (path_size < 0 || path_size >= (int)sizeof g->file - (nsp ? 4 : 0)) continue;
            if (split && file_exists(sd, g->file)) continue;
            g->loose = loose;
            g->split = split;
            g->size = split ? 0 : (u64)e.file_size;
            g->nsp = nsp;
            snprintf(g->name, sizeof g->name, "%.*s", (int)stem, e.name);
            name_cleaned(g->title, sizeof g->title, g->name);
            if (!loose && !strcasecmp(g->name, "game"))
                name_cleaned(g->title, sizeof g->title, strrchr(directory, '/') + 1);
            Nup *n;
            if (nsp) {
                scan_nca_package(g);
            } else if (!nup_open(g->file, &n)) {
                memcpy(g->digest, n->digest, sizeof g->digest);
                g->has_digest = true;
                u32 package = 0;
                if (!nup_program(n, &package)) {
                    g->title_id = nup_title_id(&n->packages[package]);
                    g->parallel_loading = nup_parallel_load(g->title_id);
                    g->audio = nup_audio_load(g->title_id);
                    char title[sizeof g->title];
                    if (nup_title(n, package, title, sizeof title)) snprintf(g->title, sizeof g->title, "%s", title);
                    g->version = (u32)n->packages[package].version;
                }
                nup_close(n);
            }
            nx2_log("[launcher] %d: %s (%s), version %u\n", game_count + 1, g->title, g->name, g->version);
            game_count++;
        }
        fsDirClose(&d);
        if (game_count == first_game && game_count < MAX_GAMES && archive_metadata && archive_content &&
            strlen(directory) + sizeof "/game.nca.nro" <= FS_MAX_PATH &&
            !loose && (!strncmp(directory, GAMES_DIR "/", sizeof GAMES_DIR) || !strncmp(directory, OLD_GAMES_DIR "/", sizeof OLD_GAMES_DIR))) {
            Game *g = &games[game_count++];
            g->archive_backup = true;
            g->nsp = true;
            snprintf(g->file, sizeof g->file, "%s", directory);
            name_cleaned(g->title, sizeof g->title, strrchr(directory, '/') + 1);
            scan_nca_package(g);
            nx2_log("[launcher] %d: %s (NCA backup) in %s\n", game_count, g->title, g->file);
        }
    }
}

static void scan_game_folders(FsFileSystem *sd, const char *root) {
    FsDir dir;
    if (R_FAILED(fsFsOpenDirectory(sd, root + 5, FsDirOpenMode_ReadDirs, &dir))) return;
    FsDirectoryEntry entry;
    s64 got;
    while (game_count < MAX_GAMES && R_SUCCEEDED(fsDirRead(&dir, &got, 1, &entry)) && got) {
        if (!strcmp(entry.name, ".") || !strcmp(entry.name, "..") || ((!strcmp(root, GAMES_DIR) || !strcmp(root, OLD_GAMES_DIR)) && !strcmp(entry.name, "data"))) continue;  // (data: the launcher's own)
        char path[FS_MAX_PATH];
        const int size = snprintf(path, sizeof path, "%s/%s", root, entry.name);
        if (size > 0 && size < (int)sizeof path) scan_games(sd, path, false);
    }
    fsDirClose(&dir);
}

// Game Vault's folders. A name of theirs is <title>-<when>, sixteen digits of sixteen each; anything else in them is passed over.
static bool vault_snapshot(const char *name) {
    for (int k = 0; k < 33; k++)
        if (k == 16 ? name[k] != '-' : !((name[k] >= '0' && name[k] <= '9') || (name[k] >= 'a' && name[k] <= 'f'))) return false;
    return !name[33];
}
static bool vault_archives(FsFileSystem *sd, const char *directory) {
    FsDir dir;
    if (R_FAILED(fsFsOpenDirectory(sd, directory + 5, FsDirOpenMode_ReadFiles, &dir))) return false;
    FsDirectoryEntry e;
    s64 got = 0;
    bool meta = false, content = false;
    while (R_SUCCEEDED(fsDirRead(&dir, &got, 1, &e)) && got) {
        const size_t n = strlen(e.name);
        if (n > 9 && !strcasecmp(e.name + n - 9, ".cnmt.nca")) meta = true;
        else if (n > 4 && !strcasecmp(e.name + n - 4, ".nca")) content = true;
    }
    fsDirClose(&dir);
    return meta && content;
}
static void scan_vault_one(FsFileSystem *sd, const char *directory, const char *snapshot, bool decrypted) {
    // (a backup's packages are in p0 and p1, the game's and its update's, whichever was copied first: the one that opens is the game)
    const char *wrong = NULL;
    for (int part = 0; part < (decrypted ? 1 : 2) && game_count < MAX_GAMES; part++) {
        Game *g = &games[game_count];
        memset(g, 0, sizeof *g);
        const int n = decrypted ? snprintf(g->file, sizeof g->file, "%s/%s", directory, snapshot) : snprintf(g->file, sizeof g->file, "%s/%s/p%d", directory, snapshot, part);
        if (n < 0 || n >= (int)sizeof g->file) return;
        if (decrypted ? !(g->vault_dump = nsp_vault_kind(g->file)) : !vault_archives(sd, g->file)) continue;
        g->archive_backup = g->nsp = g->vault = true;
        snprintf(g->name, sizeof g->name, "%s", snapshot);
        snprintf(g->title, sizeof g->title, "%s", snapshot);
        scan_nca_package(g);
        if (!decrypted && g->build_error) {  // (an update's, most likely: said only if there is no other)
            wrong = g->build_error;
            continue;
        }
        if (!strcmp(g->title, snapshot)) {
            if (!g->title_id) g->title_id = strtoull(snapshot, NULL, 16);
            vault_name(g);
        }
        game_count++;
        nx2_log("[launcher] %d: %s (Game Vault's %s), version %u, in %s\n", game_count, g->title, decrypted ? g->vault_dump == 1 ? "images" : "folder" : "archives", g->version, g->file);
        return;
    }
    if (wrong) nx2_log("[launcher] %s/%s isn't listed: %s\n", directory, snapshot, wrong);
    if (game_count < MAX_GAMES) memset(&games[game_count], 0, sizeof games[0]);
}
static void scan_vault(FsFileSystem *sd, const char *directory, bool decrypted) {
    FsDir dir;
    if (R_FAILED(fsFsOpenDirectory(sd, directory + 5, FsDirOpenMode_ReadDirs, &dir))) return;
    nx2_log("[launcher] looking for Game Vault's dumps in %s\n", directory);
    FsDirectoryEntry entry;
    s64 got;
    while (game_count < MAX_GAMES && R_SUCCEEDED(fsDirRead(&dir, &got, 1, &entry)) && got)
        if (vault_snapshot(entry.name)) scan_vault_one(sd, directory, entry.name, decrypted);
    fsDirClose(&dir);
}

static void organize_new_dump(FsFileSystem *sd, Game *game) {
    // Leave the legacy library and ports already bound to an existing path alone.
    if (!game->loose || game->split || game->nsp || !game->title_id || strncmp(game->file, GAMES_DIR "/", sizeof GAMES_DIR) ||
        !strcmp(game->name, ".") || !strcmp(game->name, "..")) return;
    char port[FS_MAX_PATH];
    if (find_port(game, port)) return;

    char directory[FS_MAX_PATH], destination[FS_MAX_PATH];
    const char *name = strrchr(game->file, '/') + 1;
    snprintf(directory, sizeof directory, GAMES_DIR "/%s", game->name);
    const int size = snprintf(destination, sizeof destination, "%s/%s", directory, name);
    if (size < 0 || size >= (int)sizeof destination) return;
    FsDirEntryType type;
    if (R_SUCCEEDED(fsFsGetEntryType(sd, directory + 5, &type))) {
        if (type != FsDirEntryType_Dir) return;
    } else if (R_FAILED(fsFsCreateDirectory(sd, directory + 5))) return;
    if (R_SUCCEEDED(fsFsGetEntryType(sd, destination + 5, &type))) return;

    const Result rc = fsFsRenameFile(sd, game->file + 5, destination + 5);
    if (R_FAILED(rc)) {
        nx2_log("[launcher] kept %s in place (move result %x)\n", game->file, (u64)rc);
        return;
    }
    nx2_log("[launcher] organized %s as %s\n", game->file, destination);
    memcpy(game->file, destination, (size_t)size + 1);
    game->loose = false;
}

int nx2_launcher_main(int argc, char **argv) {
    if (argc > 0 && argv && argv[0] && !strncmp(argv[0], "sdmc:/", 6)) snprintf(launcher_self, sizeof launcher_self, "%s", argv[0]);
    nx2_boot_up();
    nx2_step("5: the list's scan is starting");
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    if (sd) {
        fsFsCreateDirectory(sd, GAMES_DIR + 5);
        nx2_data_settings();
        scan_games(sd, GAMES_DIR, true);
        scan_games(sd, OLD_GAMES_DIR, true);
        scan_games(sd, LEGACY_GAMES_DIR, true);
        scan_game_folders(sd, GAMES_DIR);
        scan_game_folders(sd, OLD_GAMES_DIR);
        scan_game_folders(sd, LEGACY_GAMES_DIR);
        scan_game_folders(sd, KAIDUMP_DUMPS);
        scan_vault(sd, VAULT_DIR "/image-dumps", true);
        scan_vault(sd, VAULT_DIR "/emulator-dumps", true);
        scan_vault(sd, VAULT_DIR "/backups", false);
        scan_vault(sd, VAULT_OLD_BACKUPS, false);
        // Move files only after closing the directory iterators used to find them.
        for (int i = 0; i < game_count; i++) organize_new_dump(sd, &games[i]);
        for (int i = 0; i < game_count; i++) name_plain(games[i].title), games[i].last_run = game_last_run(&games[i]);
        qsort(games, (size_t)game_count, sizeof *games, library_order);
        FILE *view = fopen(LIBRARY_VIEW, "rb");
        if (view) library_grid = fgetc(view) == 49, fclose(view);
    }
    nx2_step("6: the scan is done; the menu is next");
    nx2_log("[launcher] %d game(s)\n", game_count);

    nx2_step("7: opening the launcher's framebuffer");
    Framebuffer fb = {0};
    Result rc = framebufferCreate(&fb, nwindowGetDefault(), SCREEN_W, SCREEN_H, PIXEL_FORMAT_RGBA_8888, 2);
    const bool created = R_SUCCEEDED(rc);
    if (created) rc = framebufferMakeLinear(&fb);
    if (R_FAILED(rc)) {
        nx2_log("[launcher] framebuffer setup failed: %x\n", (u64)rc);
        if (created) framebufferClose(&fb);
        nx2_log_end();
        return 0;
    }

    int selected = 0, pictures = 0;
    bool redraw = true, shown = false;
    LauncherPage page = PAGE_GAMES;
    SettingsRow settings_row = SETTINGS_PARALLEL;
    const char *message = NULL;
    u64 before = ~0ull;
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        const u64 now = padGetButtons(&pad);
        const u64 press = now & ~before;
        before = now;
        if (page == PAGE_SETTINGS) {
            const Game *game = &games[selected];
            if (press & HidNpadButton_B) {
                page = PAGE_GAMES;
                message = game->build_error;
                redraw = true;
            } else {
                if (press & (HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_L | HidNpadButton_R)) {
                    if (press & HidNpadButton_Down) settings_row = settings_move(game, settings_row, 1);
                    else if (press & HidNpadButton_Up) settings_row = settings_move(game, settings_row, -1);
                    else settings_row = settings_jump(game, settings_row, press & HidNpadButton_R ? 1 : -1);
                    message = NULL;
                    redraw = true;
                }
                if (press & HidNpadButton_Y) {  // (as it is when nothing was chosen)
                    const bool saved = settings_row == SETTINGS_PARALLEL ? save_parallel_setting(game, NUP_PARALLEL_DEFAULT) : settings_row == SETTINGS_AUDIO ? save_audio_setting(game, NUP_AUDIO_AUTO) :
                                       settings_row == SETTINGS_GRAPHICS ? save_graphics_setting(game, NUP_GRAPHICS_AUTO) :
                                       save_diag_setting(game, (int)settings_row - SETTINGS_DIAG, (int)settings_row == SETTINGS_DIAG + NUP_DIAG_AUTO);
                    message = saved ? NULL : "Could not save the setting to the SD card.";
                    redraw = true;
                }
                const int adjustment = !!(press & HidNpadButton_Right) - !!(press & HidNpadButton_Left);
                if (adjustment) {
                    if (settings_row >= SETTINGS_DIAG) {
                        message = save_diag_setting(game, (int)settings_row - SETTINGS_DIAG, adjustment > 0) ? NULL : "Could not save the setting to the SD card.";
                        redraw = true;
                    } else if (settings_row == SETTINGS_GRAPHICS) {
                        const int mode = (int)game->graphics + adjustment;
                        if (mode >= 0 && mode < NUP_GRAPHICS_MODE_COUNT) {
                            message = save_graphics_setting(game, (NupGraphicsMode)mode) ? NULL : "Could not save the setting to the SD card.";
                            redraw = true;
                        }
                    } else if (settings_row == SETTINGS_AUDIO) {
                        const int mode = (int)game->audio + adjustment;
                        if (mode >= 0 && mode < NUP_AUDIO_MODE_COUNT) {
                            message = save_audio_setting(game, (NupAudioMode)mode) ? NULL : "Could not save the setting to the SD card.";
                            redraw = true;
                        }
                    } else {
                        const unsigned limit = nup_parallel_next(game->parallel_loading, adjustment);
                        if (limit != game->parallel_loading) {
                            message = save_parallel_setting(game, limit) ? NULL : "Could not save the setting to the SD card.";
                            redraw = true;
                        }
                    }
                }
            }
        } else if (page == PAGE_ASK) {
            if (press & HidNpadButton_B) {
                page = PAGE_GAMES;
                message = games[selected].build_error;
                redraw = true;
            } else if (press & (HidNpadButton_A | HidNpadButton_Y)) {
                if ((press & HidNpadButton_Y) && !save_graphics_setting(&games[selected], other_graphics(&games[selected]))) {
                    message = "Could not save the setting to the SD card.";
                } else {
                    prepare_port(&fb, selected);
                    message = launcher_schedule_port(&games[selected]);
                    if (!message) break;
                }
                redraw = true;
            }
        } else if (page == PAGE_VAULT) {
            if (press & (HidNpadButton_L | HidNpadButton_B)) {
                page = PAGE_GAMES;
                message = game_count ? games[selected].build_error : NULL;
                redraw = true;
            } else if (press & HidNpadButton_A) {
                message = launcher_schedule_vault(sd);
                if (!message) break;
                redraw = true;
            }
        } else if (press & HidNpadButton_B) {
            break;
        } else if (press & HidNpadButton_R) {
            page = PAGE_VAULT;
            message = NULL;
            redraw = true;
        } else if (game_count > 0) {
            if ((press & HidNpadButton_A) && library_count()) {
#ifdef NX2_LAUNCHER_SHARED
                // (Y held with A: the port, even where the emulator would take the game)
                if (emulator_takes(&games[selected]) && !(padGetButtons(&pad) & HidNpadButton_Y)) {
                    message = launcher_schedule_emulator(&games[selected]);
                } else
#endif
                {
                    Recover last;
                    if ((games[selected].title_id >> 56) == 0x01 && recover_load(games[selected].title_id, &last) &&
                        recover_ask(&last, nup_diag_load(games[selected].title_id, NUP_DIAG_AUTO))) {
                        games[selected].graphics = nup_graphics_load(games[selected].title_id);
                        page = PAGE_ASK;
                        message = NULL;
                        redraw = true;
                        svcSleepThread(16000000);
                        if (!launcher_draw(&fb, page, selected, settings_row, message)) break;
                        continue;
                    }
                    prepare_port(&fb, selected);
                    message = launcher_schedule_port(&games[selected]);
                }
                if (!message) break;
                redraw = true;
            }
            const int previous = selected;
            if (library_count()) {
                if (press & HidNpadButton_AnyDown) selected = library_step(selected, 0, 1);
                if (press & HidNpadButton_AnyUp) selected = library_step(selected, 0, -1);
                if (library_grid && (press & HidNpadButton_AnyRight)) selected = library_step(selected, 1, 0);
                if (library_grid && (press & HidNpadButton_AnyLeft)) selected = library_step(selected, -1, 0);
            }
            if (press & (HidNpadButton_ZL | HidNpadButton_ZR)) selected = library_turn(selected, press & HidNpadButton_ZR ? 1 : -1), message = games[selected].build_error, redraw = true;
            if (press & HidNpadButton_Minus) {  // (the list, or the grid: kept for the next start)
                library_grid = !library_grid, redraw = true;
                FILE *f = fopen(LIBRARY_VIEW, "wb");
                if (f) fputc(library_grid ? '1' : '0', f), fclose(f);
            }
            if (selected != previous) {
                message = games[selected].build_error;
                redraw = true;
            }
            if (press & HidNpadButton_X && library_count() && games[selected].audio_settings) {
                page = PAGE_SETTINGS;
                games[selected].parallel_loading = nup_parallel_load(games[selected].title_id);
                for (int k = 0; k < NUP_DIAG_COUNT; k++) games[selected].diag[k] = nup_diag_load(games[selected].title_id, k);
                games[selected].graphics = nup_graphics_load(games[selected].title_id);
                settings_row = settings_first();
                message = NULL;
                redraw = true;
            }
        }
        if (redraw) {
            if (!launcher_draw(&fb, page, selected, settings_row, message)) {
                nx2_log("[launcher] framebufferBegin failed\n");
                break;
            }
            if (!shown) {
                nx2_step("8: the launcher submitted its first frame");
                nx2_log("[launcher] first framebuffer frame submitted (%ux%u)\n", (u64)SCREEN_W, (u64)SCREEN_H);
                shown = true;
                // (every dump found has its port made here if it has none, an NSP's as a NUP's: an NSP's was made only when it
                // was chosen. One that has a port already is left as it is.)
#ifdef NX2_LAUNCHER_SHARED
                // (nothing is made until a game is chosen; what a game's settings page needs to know is said here)
                // (an NSP has the page too, for its sound alone: a Switch game's sound is silent unless "Native AudioOut" is chosen)
                for (int k = 0; k < game_count; k++) games[k].direct_nup = !games[k].nsp && games[k].title_id, games[k].audio_settings = games[k].title_id != 0;
                // (but an NSP's code, the first time the NSP is listed: the wait is here once, not at the game's first start)
                for (int k = 0; k < game_count; k++) {
                    if (!games[k].nsp || !games[k].has_digest || !nsp_first_seen(games[k].digest, games[k].title, false)) continue;
                    nx2_log("[launcher] %s is new here: its code is prepared now\n", games[k].file);
                    prepare_port(&fb, k);
                    nsp_first_seen(games[k].digest, games[k].title, true);
                }
#else
                for (int k = 0; k < game_count; k++) prepare_port(&fb, k);
#endif
                message = game_count ? games[selected].build_error : NULL;
                redraw = true;
                continue;
            }
            redraw = false;
        }
        // (a Switch game's picture, one at a time, once the list is there)
        while (shown && pictures < game_count) {
            const int k = pictures++;
            if (!games[k].nsp) continue;
            if (game_picture(&games[k])) redraw = page == PAGE_GAMES || redraw;
            break;
        }
        svcSleepThread(16000000);
    }
    framebufferClose(&fb);
    nx2_log_end();
    return 0;
}
#endif
