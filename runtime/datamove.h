// SPDX-License-Identifier: MIT
// What the launcher and its games kept before, copied to /switch/s2loader/data, where they keep it now (asked for, 2026-12-01): NUP Launcher's
// /switch/nuplauncher/data where a game's folder was whole there, else /nx2-relink and /switch/nx2-relink. Nothing in the old folders is written, moved or deleted: they stay as they were, a game's saved data among it. (Part of nupbuild.c.)
//
// A game's folder is copied once, as the game is prepared. Its saved data first, into a folder of another name, read back and compared, and given
// its own name only when all of it is there: a game never starts with half its saved data, nor with none where there was some. Then its switch files
// and settings, then what only saves time (shaders, prepared code). Logs, reports and pictures aren't copied.
#include <dirent.h>
#include <unistd.h>

#define MOVE_OLD "sdmc:/nx2-relink"
#define MOVE_OLD_SETTINGS "sdmc:/switch/nx2-relink"
#define MOVE_NEWER "sdmc:/switch/nuplauncher/data"  // (NUP Launcher's, from build 285: newer than the others where it is whole)
#define MOVE_DONE "/copied-from-nx2-relink"
enum { MOVE_BUFFER = 1 << 20, MOVE_DEEP = 24 };
typedef struct {
    Nx2BuildProgress progress;
    void *context;
    const char *phase;
    u8 *buffer;
    u64 done, total;
    u32 files;
} Move;

static int move_path(char *out, const char *folder, const char *name) {
    const int n = snprintf(out, FS_MAX_PATH, "%s/%s", folder, name);
    return n > 0 && n < FS_MAX_PATH;
}
static bool move_ends(const char *name, const char *tail) {
    const size_t n = strlen(name), t = strlen(tail);
    return n >= t && !strcmp(name + n - t, tail);
}
static bool move_begins(const char *name, const char *head) { return !strncmp(name, head, strlen(head)); }
// (what a run leaves to be looked at, and what says that a run is going on: of no use to the next)
static bool move_left_out(const char *name) {
    static const char *const heads[] = {"log", "crash", "flight", "fast", "api-", "look", "shot-", "step", "part-", "flick-", "gpu-", "eden-stderr", "profile", "slice", "stderr", "running",
                                        "missing-", "vulkan-caps", "drawn-", "control-", "copied-from-nx2-relink"};
    if (!strcmp(name, "reports") || !strcmp(name, "save") || move_ends(name, ".nro") || move_ends(name, ".building") || move_ends(name, ".bak")) return true;
    for (unsigned k = 0; k < sizeof heads / sizeof *heads; k++)
        if (move_begins(name, heads[k])) return true;
    return false;
}
// (the last: what says that the rest is whole)
static bool move_stamp(const char *name) { return move_begins(name, "built-") || move_begins(name, "seen-"); }
static u64 move_size(const char *folder, bool top, int deep) {
    u64 bytes = 0;
    DIR *d = deep < MOVE_DEEP ? opendir(folder) : NULL;
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d));) {
        char path[FS_MAX_PATH];
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || (top && move_left_out(e->d_name)) || !move_path(path, folder, e->d_name) || stat(path, &st)) continue;
        bytes += S_ISDIR(st.st_mode) ? move_size(path, false, deep + 1) : (u64)st.st_size;
    }
    closedir(d);
    return bytes;
}
static bool move_same(const char *a, const char *b, u8 *buffer) {
    FILE *x = fopen(a, "rb"), *y = fopen(b, "rb");
    bool same = x && y;
    while (same) {
        const size_t n = fread(buffer, 1, MOVE_BUFFER / 2, x), m = fread(buffer + MOVE_BUFFER / 2, 1, MOVE_BUFFER / 2, y);
        same = n == m && !memcmp(buffer, buffer + MOVE_BUFFER / 2, n) && !ferror(x) && !ferror(y);
        if (!n) break;
    }
    if (x) fclose(x);
    if (y) fclose(y);
    return same;
}
static bool move_file(Move *m, const char *from, const char *to, bool compare) {
    FILE *in = fopen(from, "rb"), *out = in ? fopen(to, "wb") : NULL;
    bool ok = in && out;
    while (ok) {
        const size_t n = fread(m->buffer, 1, MOVE_BUFFER, in);
        if (!n) {
            ok = !ferror(in);
            break;
        }
        ok = fwrite(m->buffer, 1, n, out) == n;
        m->done += n;
        if (m->progress) m->progress(m->context, m->phase, m->done, m->total > m->done ? m->total : m->done);
    }
    if (in) fclose(in);
    if (out && fclose(out)) ok = false;
    if (ok && compare) ok = move_same(from, to, m->buffer);
    if (ok) m->files++;
    else if (out) remove(to);
    return ok;
}
// what is there already stays as it is
static bool move_tree(Move *m, const char *from, const char *to, bool compare, int deep) {
    if (deep >= MOVE_DEEP) return false;
    struct stat st;
    if (mkdir(to, 0777) && (stat(to, &st) || !S_ISDIR(st.st_mode))) return false;
    DIR *d = opendir(from);
    if (!d) return false;
    bool ok = true;
    for (struct dirent *e; ok && (e = readdir(d));) {
        char a[FS_MAX_PATH], b[FS_MAX_PATH];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!move_path(a, from, e->d_name) || !move_path(b, to, e->d_name) || stat(a, &st)) ok = false;
        else if (S_ISDIR(st.st_mode)) ok = move_tree(m, a, b, compare, deep + 1);
        else {
            struct stat there;
            if (!compare && !stat(b, &there)) continue;
            ok = move_file(m, a, b, compare);
        }
    }
    closedir(d);
    return ok;
}
// the files of a game's old folder itself, and its folders: the stamps, or all but the stamps
static bool move_top(Move *m, const char *from, const char *to, bool stamps) {
    DIR *d = opendir(from);
    if (!d) return false;
    bool ok = true;
    for (struct dirent *e; (e = readdir(d));) {
        char a[FS_MAX_PATH], b[FS_MAX_PATH];
        struct stat st, there;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || move_left_out(e->d_name) || move_stamp(e->d_name) != stamps) continue;
        if (!move_path(a, from, e->d_name) || !move_path(b, to, e->d_name) || stat(a, &st)) ok = false;
        else if (S_ISDIR(st.st_mode)) ok = move_tree(m, a, b, false, 1) && ok;
        else if (stat(b, &there)) ok = move_file(m, a, b, false) && ok;
    }
    closedir(d);
    return ok;
}
static bool move_note(const char *folder) {
    char path[FS_MAX_PATH];
    snprintf(path, sizeof path, "%s" MOVE_DONE, folder);
    return save_file(path, "1", 1);
}
// NULL: it is copied, was before, or there was nothing; else what to say instead of starting the game
static const char *move_game(u64 id, const char *folder, Nx2BuildProgress progress, void *context) {
    char old[FS_MAX_PATH], path[FS_MAX_PATH], save[FS_MAX_PATH], half[FS_MAX_PATH];
    struct stat st;
    snprintf(old, sizeof old, MOVE_NEWER "/%016llx" MOVE_DONE, (unsigned long long)id);  // (whole there: it was copied, or had nothing to copy)
    if (stat(old, &st)) snprintf(old, sizeof old, MOVE_OLD "/%016llx", (unsigned long long)id);
    else snprintf(old, sizeof old, MOVE_NEWER "/%016llx", (unsigned long long)id);
    snprintf(path, sizeof path, "%s" MOVE_DONE, folder);
    if (!stat(path, &st)) return NULL;
    if (stat(old, &st) || !S_ISDIR(st.st_mode)) return move_note(folder) ? NULL : "The game's folder in " NX2_DATA_PATH " can't be written.";
    Move m = {progress, context, "Copying your save", malloc(MOVE_BUFFER), 0, 0, 0};
    if (!m.buffer) return "Not enough memory to copy the game's save.";
    const char *error = NULL;
    // the saved data
    snprintf(path, sizeof path, "%s/save", old), snprintf(save, sizeof save, "%s/save", folder), snprintf(half, sizeof half, "%s/save.copying", folder);
    if (!stat(path, &st) && S_ISDIR(st.st_mode) && stat(save, &st)) {
        m.total = move_size(path, false, 0);
        if (!move_tree(&m, path, half, true, 0) || rename(half, save)) error = "Your save couldn't be copied to its new place. The game isn't started; the old save is untouched.";
        nx2_log("[data] the saved data of %s: %u files, %u KB, %s\n", old, (u64)m.files, m.done >> 10, error ? "NOT copied" : "copied and compared");
    }
    // the rest
    if (!error) {
        FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
        s64 space = 0;
        m.phase = "Copying the game's settings and shaders", m.files = 0, m.done = 0, m.total = move_size(old, true, 0);
        const bool room = sd && R_SUCCEEDED(fsFsGetFreeSpace(sd, "/", &space)) && space > 0 && (u64)space > m.total + (512ull << 20);
        if (room) {
            const bool whole = move_top(&m, old, folder, false);
            if (whole) move_top(&m, old, folder, true);
            nx2_log("[data] the rest of %s: %u files, %u MB copied%s\n", old, (u64)m.files, m.done >> 20, whole ? "" : "; not all could be: what is missing is made anew");
        } else {  // (the small ones at least: how the game is set)
            DIR *d = opendir(old);
            for (struct dirent *e; d && (e = readdir(d));) {
                char from[FS_MAX_PATH], to[FS_MAX_PATH];
                if (!move_left_out(e->d_name) && !move_stamp(e->d_name) && move_path(from, old, e->d_name) && move_path(to, folder, e->d_name) && !stat(from, &st) && S_ISREG(st.st_mode) &&
                    st.st_size <= 64 << 10 && stat(to, &st)) move_file(&m, from, to, false);
            }
            if (d) closedir(d);
            nx2_log("[data] there isn't room for the rest of %s (%u MB): its small files alone are copied, %u of them\n", old, m.total >> 20, (u64)m.files);
        }
        if (!move_note(folder)) error = "The game's folder in " NX2_DATA_PATH " can't be written.";
    }
    free(m.buffer);
    return error;
}
// Every folder down to a game's. And, once, the launcher's own settings.
static void move_settings(void) {
    static const char *const made[] = {"sdmc:/switch", "sdmc:/switch/s2loader", NX2_DATA, NX2_SETTINGS};
    char a[FS_MAX_PATH], b[FS_MAX_PATH];
    struct stat st;
    for (unsigned k = 0; k < sizeof made / sizeof *made; k++) mkdir(made[k], 0777);
    if (!stat(NX2_SETTINGS MOVE_DONE, &st)) return;
    const char *from = !stat(MOVE_NEWER "/settings" MOVE_DONE, &st) ? MOVE_NEWER "/settings" : MOVE_OLD_SETTINGS;
    DIR *d = opendir(from);
    Move m = {NULL, NULL, NULL, malloc(MOVE_BUFFER), 0, 0, 0};
    bool ok = m.buffer != NULL;
    for (struct dirent *e; ok && d && (e = readdir(d));) {
        if (move_ends(e->d_name, ".nro") || move_ends(e->d_name, ".nup") || move_ends(e->d_name, ".nsp") || move_ends(e->d_name, ".xci") || strstr(e->d_name, ".nup.") ||
            !move_path(a, from, e->d_name) || !move_path(b, NX2_SETTINGS, e->d_name) || stat(a, &st) || !S_ISREG(st.st_mode) || st.st_size > 64 << 10 || !stat(b, &st)) continue;
        ok = move_file(&m, a, b, true);
    }
    if (d) closedir(d);
    free(m.buffer);
    if (ok) move_note(NX2_SETTINGS);
    nx2_log("[data] the settings kept in %s: %u copied%s\n", from + 5, (u64)m.files, ok ? "" : ", NOT all: tried again the next time");
}
void nx2_data_settings(void) { move_settings(); }
