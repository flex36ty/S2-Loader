// SPDX-License-Identifier: MIT
// The launcher's list of games: what each is (a Switch 2 game or a Switch game, the kind of its file, whether it is a dump), its name and its
// picture. (Part of launcher.c, which has what it draws with; apart, so that build/library.py can draw it on a PC.)

enum { LIB_ROWS = 7, LIB_TOP = 94, LIB_ROW = 78, LIB_W = 716, LIB_PANEL = 800, LIB_PANEL_W = 416, ICON_SMALL = 60, ICON_LARGE = 200,
       GRID_ACROSS = 6, GRID_DOWN = 2, GRID_X = 64, GRID_Y = 98, GRID_STEP_X = 196, GRID_STEP_Y = 240, GRID_ICON = 172 };
static bool library_grid;  // (A: the list, what it is unless chosen otherwise; B: a grid of pictures)
typedef enum { SHOW_ALL, SHOW_SWITCH2, SHOW_SWITCH, SHOW_COUNT } LibraryShow;
static LibraryShow library_show;
static const u32 red = RGBA8_MAXALPHA(230, 0, 18), blue = RGBA8_MAXALPHA(45, 92, 150), amber = RGBA8_MAXALPHA(150, 98, 20), orange = RGBA8_MAXALPHA(240, 170, 70), grey = RGBA8_MAXALPHA(58, 70, 88), white = RGBA8_MAXALPHA(255, 255, 255);

// (a NUP is a Switch 2 game's, and so is whatever has a Switch 2 game's number; an NSP, a card image and an NCA backup are a Switch game's)
static bool game_switch2(const Game *game) { return !game->nsp || (game->title_id >> 56) == 0x04; }
static const char *game_format(const Game *game) {
    if (game->vault_dump) return game->vault_dump == 1 ? "Image" : "Folder";
    if (game->archive_backup) return "NCA";
    const size_t n = strlen(game->file);
    return !game->nsp ? "NUP" : n > 4 && !strcasecmp(game->file + n - 4, ".xci") ? "XCI" : "NSP";
}
// (a dump: its archives in a folder, or a file in a folder of its own, as KaiDump leaves one and this launcher puts one)
static bool game_dump(const Game *game) { return game->archive_backup || game->split || !game->loose; }

// A name for a file whose package doesn't say one: without what is in brackets, dots and underscores, and what a dumping group adds.
static void name_cleaned(char *out, size_t size, const char *name) {
    size_t n = 0;
    int deep = 0;
    char last = ' ';
    if (name[0] && name[1] == '-' && name[2]) name += 2;  // ("n-", "v-")
    const size_t whole = strlen(name);
    int dotted = 0, spaced = 0;
    for (size_t k = 0; k < whole; k++) dotted += name[k] == '.' || name[k] == '_', spaced += name[k] == ' ';
    for (size_t k = 0; k < whole && n + 1 < size; k++) {
        char c = name[k];
        if (c == '[' || c == '(' || c == '{') { deep++; continue; }
        if (c == ']' || c == ')' || c == '}') { deep -= deep > 0; continue; }
        if (deep) continue;
        if (!strncasecmp(name + k, ".NSW", 4) || !strncasecmp(name + k, ".Switch.2", 9)) break;
        if (c == '_' || (c == '.' && dotted > spaced)) c = ' ';
        if (c == ' ' && last == ' ') continue;
        out[n++] = last = c;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    if (!n) snprintf(out, size, "%s", name);
}

static bool library_has(int k) { return library_show == SHOW_ALL || game_switch2(&games[k]) == (library_show == SHOW_SWITCH2); }
static int library_count(void) {
    int n = 0;
    for (int k = 0; k < game_count; k++) n += library_has(k);
    return n;
}
// (the chosen one's place among those shown)
static int library_at(int selected) {
    int at = 0;
    for (int k = 0; k < selected; k++) at += library_has(k);
    return at;
}
// the game `by` places on among those shown, round and round (-1: none is shown)
static int library_move(int from, int by) {
    if (!library_count()) return -1;
    do from = (from + by + game_count) % game_count;
    while (!library_has(from));
    return from;
}
// other games are shown: the chosen one, or the next that is
static int library_turn(int selected, int by) {
    library_show = (LibraryShow)((library_show + by + SHOW_COUNT) % SHOW_COUNT);
    if (selected < 0 || selected >= game_count) selected = 0;
    if (game_count && library_has(selected)) return selected;
    const int next = game_count ? library_move(selected, 1) : -1;
    return next < 0 ? selected : next;
}
// a direction in the grid: one to the side (round and round), or a row (the row below may be shorter)
static int library_step(int selected, int across, int down) {
    if (!library_grid || !down) return library_move(selected, across ? across : down);
    const int count = library_count(), at = library_at(selected), rows = (count + GRID_ACROSS - 1) / GRID_ACROSS;
    int to = ((at / GRID_ACROSS + down + rows) % rows) * GRID_ACROSS + at % GRID_ACROSS;
    if (to >= count) to = count - 1;
    for (int k = 0; k < game_count; k++)
        if (library_has(k) && !to--) return k;
    return selected;
}
// a name as it is shown: without the marks that the font hasn't and no one misses
static void name_plain(char *name) {
    char *to = name;
    for (const u8 *c = (const u8 *)name; *c;) {
        if (c[0] == 0xE2 && c[1] == 0x84 && c[2] == 0xA2) { c += 3; continue; }       // (TM)
        if (c[0] == 0xC2 && (c[1] == 0xAE || c[1] == 0xA9)) { c += 2; continue; }     // (R), (C)
        if (c[0] == 0xE2 && c[1] == 0x80 && (c[2] == 0x98 || c[2] == 0x99)) { *to++ = '\'', c += 3; continue; }
        if (c[0] == 0xE2 && c[1] == 0x80 && (c[2] == 0x93 || c[2] == 0x94)) { *to++ = '-', c += 3; continue; }
        *to++ = (char)*c++;
    }
    while (to > name && to[-1] == ' ') to--;
    *to = 0;
}
static int library_order(const void *a, const void *b) {
    const int by = strcasecmp(((const Game *)a)->title, ((const Game *)b)->title);
    return by ? by : strcmp(((const Game *)a)->file, ((const Game *)b)->file);
}

// Text as tall as is asked (a cell's height), made of the font's one size: each place the mean of those it is of.
static int sized_width(const char *text, int tall) {
    u16 metrics[4];
    memcpy(metrics, nx2_font, sizeof metrics);
    const u8 *advance = nx2_font + 8;
    int w = 0;
    while (*text) {
        const u8 c = next_glyph(&text);
        if (c >= 32) w += advance[c - 32] * 16 * tall / metrics[3];
    }
    return (w + 15) / 16;
}
static void draw_sized(u32 *pixels, u32 pitch, int x, int y, int tall, int bold, u32 color, const char *text) {
    u16 metrics[4];
    memcpy(metrics, nx2_font, sizeof metrics);
    const int atlas_w = metrics[0], cell_w = metrics[2], cell_h = metrics[3], wide = (cell_w * tall + cell_h - 1) / cell_h;
    const u8 *advance = nx2_font + 8, *atlas = advance + 224;
    int at = x * 16;
    while (*text) {
        const u8 c = next_glyph(&text);
        if (c < 32) continue;
        const u8 *mask = atlas + ((c - 32) / 16 * cell_h) * atlas_w + (c - 32) % 16 * cell_w;
        for (int j = 0; j < tall; j++)
            for (int i = 0; i < wide + bold; i++) {
                u32 alpha = 0;
                for (int b = 0; b <= bold; b++) {  // (bold: once more, a place to the right)
                    const int v0 = j * cell_h * 16 / tall, v1 = (j + 1) * cell_h * 16 / tall, u0 = (i - b) * cell_h * 16 / tall, u1 = (i - b + 1) * cell_h * 16 / tall;
                    if (u0 < 0) continue;
                    u32 sum = 0, n = 0;
                    for (int v = v0 + 2; v < v1; v += 4)
                        for (int u = u0 + 2; u < u1; u += 4, n++)
                            if (v / 16 < cell_h && u / 16 < cell_w) sum += mask[v / 16 * atlas_w + u / 16];
                    if (n && sum / n > alpha) alpha = sum / n;
                }
                const int to_x = at / 16 + i, to_y = y + j;
                if (!alpha || to_x < 0 || to_x >= SCREEN_W || to_y < 0 || to_y >= SCREEN_H) continue;
                u32 *dst = pixels + to_y * pitch + to_x;
                const u32 bg = *dst;
                *dst = RGBA8_MAXALPHA(((color & 255) * alpha + (bg & 255) * (255 - alpha)) / 255, (((color >> 8) & 255) * alpha + ((bg >> 8) & 255) * (255 - alpha)) / 255,
                                      (((color >> 16) & 255) * alpha + ((bg >> 16) & 255) * (255 - alpha)) / 255);
            }
        at += advance[c - 32] * 16 * tall / cell_h + bold * 8;
    }
}
// text that ends in "..." where it doesn't fit; and where it begins, to be in the middle
static const char *fitted(const char *text, int tall, int room) {
    static char line[264];
    snprintf(line, 257, "%s", text);
    size_t n = strlen(line);
    if (sized_width(line, tall) <= room) return line;
    do {
        while (n && ((u8)line[n - 1] & 0xC0) == 0x80) n--;
        if (n) n--;
        while (n && line[n - 1] == ' ') n--;
        memcpy(line + n, "...", 4);
    } while (n && sized_width(line, tall) > room);
    return line;
}
static void draw_middle(u32 *pixels, u32 pitch, int middle, int y, int tall, int bold, u32 color, const char *text) {
    draw_sized(pixels, pitch, middle - sized_width(text, tall) / 2, y, tall, bold, color, text);
}
static void fill_round(u32 *pixels, u32 pitch, int x, int y, int w, int h, u32 color) {
    for (int k = 0; k < 4; k++) fill_rect(pixels, pitch, x + 4 - k - (k == 3), y + k, w - 2 * (4 - k - (k == 3)), h - 2 * k, color);
}
static int pill_width(const char *text, int tall) { return sized_width(text, tall) + 18; }
static int draw_pill(u32 *pixels, u32 pitch, int x, int y, int tall, u32 color, const char *text) {
    const int w = pill_width(text, tall);
    fill_round(pixels, pitch, x, y, w, tall, color);
    draw_sized(pixels, pitch, x + 9, y, tall, 0, white, text);
    return x + w + 8;
}
static const char *game_console(const Game *game) { return game_switch2(game) ? "Switch 2" : "Switch"; }
static int pills_width(const Game *game, int tall) { return pill_width(game_console(game), tall) + 8 + pill_width(game_format(game), tall) + (game_dump(game) ? 8 + pill_width("Dump", tall) : 0); }
static int draw_pills(u32 *pixels, u32 pitch, int x, int y, int tall, const Game *game) {
    x = draw_pill(pixels, pitch, x, y, tall, game_switch2(game) ? red : blue, game_console(game));
    x = draw_pill(pixels, pitch, x, y, tall, grey, game_format(game));
    if (game_dump(game)) x = draw_pill(pixels, pitch, x, y, tall, amber, "Dump");
    return x;
}
// a picture, made as large as wanted: each place the mean of those it is of
static void draw_picture(u32 *pixels, u32 pitch, int x, int y, int size, const u32 *from, int side) {
    for (int j = 0; j < size; j++)
        for (int i = 0; i < size; i++) {
            const int y0 = j * side / size, x0 = i * side / size;
            int y1 = (j + 1) * side / size, x1 = (i + 1) * side / size;
            if (y1 <= y0) y1 = y0 + 1;
            if (x1 <= x0) x1 = x0 + 1;
            u32 r = 0, g = 0, b = 0, n = 0;
            for (int v = y0; v < y1; v++)
                for (int u = x0; u < x1; u++, n++) r += from[v * side + u] & 255, g += from[v * side + u] >> 8 & 255, b += from[v * side + u] >> 16 & 255;
            pixels[(y + j) * pitch + x + i] = RGBA8_MAXALPHA(r / n, g / n, b / n);
        }
}
static void draw_icon(u32 *pixels, u32 pitch, int x, int y, int size, const Game *game) {
    if (game->icon && size == ICON_SMALL) draw_picture(pixels, pitch, x, y, size, game->icon_small, ICON_SMALL);
    else if (game->icon) draw_picture(pixels, pitch, x, y, size, game->icon, ICON_LARGE);
    else if (game_switch2(game)) {  // (a plain badge: no logo of Nintendo's is in this program)
        fill_rect(pixels, pitch, x, y, size, size, grey);
        draw_middle(pixels, pitch, x + size / 2, y + size * 14 / 100, size * 26 / 100, 1, white, "Switch");
        draw_middle(pixels, pitch, x + size / 2, y + size * 44 / 100, size * 2 / 5, 1, white, "2");
    } else {  // (a Switch game whose picture can't be had, or hasn't been read yet: its name's first letters)
        char two[3] = {0};
        for (int k = 0, n = 0; game->title[k] && n < 2; k++)
            if ((!k || game->title[k - 1] == ' ') && game->title[k] > 32 && game->title[k] < 127) two[n++] = game->title[k];
        const int tall = size * 3 / 5;
        fill_rect(pixels, pitch, x, y, size, size, blue);
        draw_middle(pixels, pitch, x + size / 2, y + (size - tall) / 2, tall, 1, white, two[0] ? two : "?");
    }
}

// a picture as it is read, kept in the two sizes it is drawn in
static bool library_icon(Game *game, const u32 *from, int side) {
    u32 *kept = malloc((ICON_LARGE * ICON_LARGE + ICON_SMALL * ICON_SMALL) * sizeof *kept);
    if (!kept) return false;
    draw_picture(kept, ICON_LARGE, 0, 0, ICON_LARGE, from, side);
    draw_picture(kept + ICON_LARGE * ICON_LARGE, ICON_SMALL, 0, 0, ICON_SMALL, from, side);
    game->icon = kept, game->icon_small = kept + ICON_LARGE * ICON_LARGE;
    return true;
}

// Text in lines, each as long as fits; the place below the last. (middle: each in the middle of the room there is)
static int draw_lines(u32 *pixels, u32 pitch, int x, int y, int room, int tall, int bold, int middle, int most, u32 color, const char *text) {
    while (*text && most-- > 0) {
        char line[260];
        size_t n = 0, end = 0;
        for (;;) {
            size_t word = n;
            while (text[word] == ' ') word++;
            while (text[word] && text[word] != ' ') word++;
            if (word == n || word >= 256) break;
            memcpy(line, text, word), line[word] = 0;
            if (sized_width(line, tall) > room) break;
            end = n = word;
        }
        if (!end) end = strcspn(text, " ") < 256 ? strcspn(text, " ") : 255;
        memcpy(line, text, end), line[end] = 0;
        const char *const said = !most && text[end] ? fitted(text, tall, room) : fitted(line, tall, room);
        if (middle) draw_middle(pixels, pitch, x + room / 2, y, tall, bold, color, said);
        else draw_sized(pixels, pitch, x, y, tall, bold, color, said);
        y += tall + tall / 6, text += end;
        while (*text == ' ') text++;
    }
    return y;
}
static void said_update(char *line, size_t size, const Game *game) {
    if (game->version >> 16) snprintf(line, size, "%u", (unsigned)(game->version >> 16));
    else snprintf(line, size, "%s", game->title_id ? "None" : "Not known");
}
static void said_size(char *line, size_t size, const Game *game) {
    if (game->size) snprintf(line, size, "%u.%u GB", (unsigned)(game->size / 1000000000ull), (unsigned)(game->size / 100000000ull % 10));
    else snprintf(line, size, "In several files");
}
static void draw_fact(u32 *pixels, u32 pitch, int *y, const char *name, const char *value) {
    draw_sized(pixels, pitch, LIB_PANEL + 24, *y, 28, 0, muted, name);
    draw_sized(pixels, pitch, LIB_PANEL + LIB_PANEL_W - 24 - sized_width(value, 28), *y, 28, 0, ink, value);
    *y += 34;
}
static void draw_list(u32 *pixels, u32 pitch, int selected, const char *message) {
    const int count = library_count();
    int from = library_at(selected) - LIB_ROWS / 2;
    if (from > count - LIB_ROWS) from = count - LIB_ROWS;
    if (from < 0) from = 0;
    for (int k = 0, n = 0; k < game_count; k++) {
        if (!library_has(k)) continue;
        const int row = n++ - from, y = LIB_TOP + row * LIB_ROW;
        if (row < 0 || row >= LIB_ROWS) continue;
        const Game *game = &games[k];
        fill_round(pixels, pitch, 64, y, LIB_W, 72, k == selected ? accent : panel);
        if (k == selected) fill_round(pixels, pitch, 66, y + 2, LIB_W - 4, 68, selected_fill);
        draw_icon(pixels, pitch, 70, y + 6, ICON_SMALL, game);
        draw_sized(pixels, pitch, 146, y + 4, 34, 0, ink, fitted(game->title, 34, LIB_W - 100));
        draw_pills(pixels, pitch, 146, y + 41, 24, game);
        if (game->build_error) draw_sized(pixels, pitch, 64 + LIB_W - 14 - sized_width("Problem", 24), y + 41, 24, 0, orange, "Problem");
    }
    if (count > LIB_ROWS) {
        const int tall = LIB_ROWS * LIB_ROW - 6;
        fill_rect(pixels, pitch, 64 + LIB_W + 7, LIB_TOP, 5, tall, panel);
        fill_rect(pixels, pitch, 64 + LIB_W + 7, LIB_TOP + from * tall / count, 5, LIB_ROWS * tall / count, accent);
    }
    const Game *game = &games[selected];
    const int inner = LIB_PANEL_W - 40;
    char line[64];
    fill_round(pixels, pitch, LIB_PANEL, LIB_TOP, LIB_PANEL_W, LIB_ROWS * LIB_ROW - 6, panel);
    draw_icon(pixels, pitch, LIB_PANEL + (LIB_PANEL_W - ICON_LARGE) / 2, LIB_TOP + 16, ICON_LARGE, game);
    int y = draw_lines(pixels, pitch, LIB_PANEL + 20, LIB_TOP + ICON_LARGE + 22, inner, 36, 1, 1, 2, ink, game->title) + 2;
    draw_pills(pixels, pitch, LIB_PANEL + (LIB_PANEL_W - pills_width(game, 28)) / 2, y, 28, game);
    y += 38;
    if (message || game->build_error) {
        draw_lines(pixels, pitch, LIB_PANEL + 20, y + 4, inner, 28, 0, 0, 5, accent, message ? message : game->build_error);
        return;
    }
    said_update(line, sizeof line, game), draw_fact(pixels, pitch, &y, "Update", line);
    said_size(line, sizeof line, game), draw_fact(pixels, pitch, &y, "Size", line);
    draw_fact(pixels, pitch, &y, "Last run", game->last_run ? game->last_run : "None yet");
    if (game->title_id) snprintf(line, sizeof line, "%016llX", (unsigned long long)game->title_id), draw_fact(pixels, pitch, &y, "Title", line);
}
static void draw_grid(u32 *pixels, u32 pitch, int selected, const char *message) {
    const int count = library_count(), rows = (count + GRID_ACROSS - 1) / GRID_ACROSS;
    int from = library_at(selected) / GRID_ACROSS;
    from = from + GRID_DOWN > rows ? rows - GRID_DOWN : from;
    if (from < 0) from = 0;
    for (int k = 0, n = 0; k < game_count; k++) {
        if (!library_has(k)) continue;
        const int place = n++ - from * GRID_ACROSS;
        if (place < 0 || place >= GRID_ACROSS * GRID_DOWN) continue;
        const Game *game = &games[k];
        const int x = GRID_X + place % GRID_ACROSS * GRID_STEP_X, y = GRID_Y + place / GRID_ACROSS * GRID_STEP_Y;
        if (k == selected) {
            fill_round(pixels, pitch, x - 8, y - 8, GRID_ICON + 16, 232, accent);
            fill_round(pixels, pitch, x - 5, y - 5, GRID_ICON + 10, 226, selected_fill);
        }
        draw_icon(pixels, pitch, x, y, GRID_ICON, game);
        fill_rect(pixels, pitch, x, y + GRID_ICON - 26, GRID_ICON, 26, game_switch2(game) ? red : blue);
        draw_sized(pixels, pitch, x + 8, y + GRID_ICON - 25, 24, 0, white, game_console(game));
        draw_sized(pixels, pitch, x + GRID_ICON - 8 - sized_width(game_format(game), 24), y + GRID_ICON - 25, 24, 0, white, game_format(game));
        if (game_dump(game)) draw_pill(pixels, pitch, x + 6, y + 6, 24, amber, "Dump");
        if (game->build_error) draw_pill(pixels, pitch, x + GRID_ICON - 6 - pill_width("!", 24), y + 6, 24, amber, "!");
        draw_middle(pixels, pitch, x + GRID_ICON / 2, y + GRID_ICON + 8, 28, 0, k == selected ? ink : muted, fitted(game->title, 28, GRID_ICON));
    }
    if (rows > GRID_DOWN) {
        const int tall = GRID_DOWN * GRID_STEP_Y - 20;
        fill_rect(pixels, pitch, 1232, GRID_Y, 5, tall, panel);
        fill_rect(pixels, pitch, 1232, GRID_Y + from * tall / rows, 5, GRID_DOWN * tall / rows, accent);
    }
    const Game *game = &games[selected];
    char line[96], a[24], b[24];
    fill_round(pixels, pitch, 56, 580, 1168, 56, panel);
    if (message || game->build_error) {
        draw_sized(pixels, pitch, 76, 592, 30, 0, accent, fitted(message ? message : game->build_error, 30, 1128));
        return;
    }
    said_update(a, sizeof a, game), said_size(b, sizeof b, game);
    if (game->version >> 16) snprintf(line, sizeof line, "Update %s   -   %s   -   %s", a, b, game->last_run ? game->last_run : "Not run yet");
    else snprintf(line, sizeof line, "%s   -   %s", b, game->last_run ? game->last_run : "Not run yet");
    const int right = 1204 - sized_width(line, 28);
    draw_sized(pixels, pitch, right, 594, 28, 0, muted, line);
    draw_sized(pixels, pitch, 76, 590, 34, 1, ink, fitted(game->title, 34, right - 76 - 40));
}
static void draw_library(u32 *pixels, u32 pitch, int selected, const char *message) {
    char line[160];
#ifdef NX2_LAUNCHER_SHARED
    draw_sized(pixels, pitch, 64, 18, 48, 1, ink, "S2 Loader");
#else
    draw_sized(pixels, pitch, 64, 18, 48, 1, ink, "S2 Loader");
#endif
    static const char *const shows[SHOW_COUNT] = {"All", "Switch 2", "Switch"};
    const LibraryShow show_was = library_show;
    int x = 528;
    draw_sized(pixels, pitch, 478, 30, 26, 0, muted, "ZL");
    for (int k = 0; k < SHOW_COUNT; k++) {
        library_show = (LibraryShow)k;
        snprintf(line, sizeof line, "%s (%d)", shows[k], library_count());
        const int w = sized_width(line, 32), on = k == (int)show_was;
        if (on) fill_rect(pixels, pitch, x, 68, w, 4, accent);
        draw_sized(pixels, pitch, x, 28, 32, 0, on ? accent : muted, line);
        x += w + 32;
    }
    library_show = show_was;
    draw_sized(pixels, pitch, x - 8, 30, 26, 0, muted, "ZR");
    draw_sized(pixels, pitch, 1216 - sized_width("[R] Game Vault", 28), 30, 28, 0, muted, "[R] Game Vault");
    fill_rect(pixels, pitch, 64, 80, 1152, 1, edge);
    fill_rect(pixels, pitch, 64, 646, 1152, 1, edge);
    if (!library_count()) {
        draw_sized(pixels, pitch, 64, 120, 34, 0, muted, game_count ? "No game of this kind is on the SD card" : "No game backups found on the SD card");
        draw_sized(pixels, pitch, 64, 662, 32, 0, ink, game_count ? "[ZL/ZR] Show others     [B] Exit" : "[B] Exit");
        return;
    }
    if (library_grid) draw_grid(pixels, pitch, selected, message);
    else draw_list(pixels, pitch, selected, message);
    snprintf(line, sizeof line, "[A] Launch     %s[-] %s     [B] Exit", games[selected].audio_settings ? "[X] Settings     " : "", library_grid ? "List view" : "Grid view");
    draw_sized(pixels, pitch, 64, 662, 32, 0, ink, line);
}
