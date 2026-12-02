// SPDX-License-Identifier: MIT
// A game's folders in /switch/s2loader: data/<name>_<id> and logs/<name>_<id>, the name the game's own in small letters and
// underscores ("metroid_dread_89917572528eaf73"; asked for, 2026-12-01), the id the sixteen digits a game was always known by.
// A folder there already for the id is the game's, whatever it is called: a name read otherwise another time (from the file's
// name, say, where it was the game's own) never makes a second folder, and never leaves a save behind. (Part of nupbuild.c.)
#include <dirent.h>

enum { GAME_NAME_MAX = 40 };

// "Pokémon Legends: Z-A" -> "pokemon_legends_z_a"; nothing of it to keep -> ""
static void game_slug(char *out, const char *title) {
    size_t n = 0;
    bool gap = false;
    for (const unsigned char *c = (const unsigned char *)(title ? title : ""); *c && n < GAME_NAME_MAX; c++) {
        char k = 0;
        if ((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9')) k = (char)*c;
        else if (*c >= 'A' && *c <= 'Z') k = (char)(*c - 'A' + 'a');
        else if (*c == 0xc3 && c[1] >= 0x80 && c[1] <= 0xbf) {  // (the letters of Latin-1 with a mark: the letter alone)
            static const char plain[] = "aaaaaaaceeeeiiiidnooooo_ouuuuyts";
            k = c[1] == 0xbf ? 'y' : plain[(c[1] - 0x80) & 31];
            if (k == '_') k = 0;
            c++;
        } else if (*c == '\'') continue;  // ("Link's" -> "links")
        if (k) {
            if (gap && n) out[n++] = '_';
            if (n < GAME_NAME_MAX) out[n++] = k;
            gap = false;
        } else gap = true;
    }
    while (n && out[n - 1] == '_') n--;
    out[n] = 0;
}

// the game's folder in `root`: the one there for its id, else <name>_<id> (made by whoever writes in it first)
static void game_folder_in(char *out, const char *root, u64 id, const char *title) {
    char hex[17];
    snprintf(hex, sizeof hex, "%016llx", (unsigned long long)id);
    DIR *d = opendir(root);
    for (struct dirent *e; d && (e = readdir(d));) {
        const size_t n = strlen(e->d_name);
        if (!strcmp(e->d_name, hex) || (n > 17 && e->d_name[n - 17] == '_' && !strcmp(e->d_name + n - 16, hex))) {
            snprintf(out, FS_MAX_PATH, "%s/%s", root, e->d_name);
            closedir(d);
            return;
        }
    }
    if (d) closedir(d);
    char slug[GAME_NAME_MAX + 1];
    game_slug(slug, title);
    if (slug[0]) snprintf(out, FS_MAX_PATH, "%s/%s_%s", root, slug, hex);
    else snprintf(out, FS_MAX_PATH, "%s/%s", root, hex);
}
// its log folder: of the same name, in /switch/s2loader/logs
static void game_logs_of(char *out, const char *folder) {
    const char *name = strrchr(folder, '/');
    snprintf(out, FS_MAX_PATH, "%s/%s", NX2_LOGS, name ? name + 1 : folder);
}
