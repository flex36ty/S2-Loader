// SPDX-License-Identifier: MIT
// The launcher's page of a game's settings: one list in groups that scrolls, and what the chosen one does to its right, with how the game's
// last run ended. (Part of launcher.c, which has what it draws with; apart, so that build/settingspage.py can draw it on a PC.)

static const struct {
    short row;         // (a SettingsRow; -1: a group's name)
    bool native;       // (does something with Native graphics only)
    const char *name;  // (NULL: the setting's own)
    const char *text;
} settings_list[] = {
    {-1, 0, "Picture", NULL},
    {SETTINGS_DIAG + NUP_DIAG_720P, 0, NULL, "What the game is told the console is. Docked: it draws at 1920x1080. Handheld: at 1280x720, which is less than half as much to draw, and faster."},
    {SETTINGS_GRAPHICS, 0, "Graphics", "How the game is drawn. Eden: the most compatible. Native: faster, less tested. Auto: Eden, unless the game was set to native before."},
    {-1, 0, "Speed", NULL},
    {SETTINGS_DIAG + NUP_DIAG_CLOCKS, 0, NULL, "Asks the system for faster clocks when the console is held in hand. It may refuse. Uses more battery, and gets warmer."},
    {SETTINGS_DIAG + NUP_DIAG_DRAWTHREAD, 1, NULL, "Draws on a thread of its own, beside the game's. Faster in many games. Some flicker with it, or run at the wrong speed."},
    {SETTINGS_DIAG + NUP_DIAG_FPS60, 1, NULL, "Shows up to 60 pictures a second in a game made for 30. Some games then run too fast. Leave it off for a game that runs at 60 by itself."},
    {SETTINGS_DIAG + NUP_DIAG_LOW3D, 1, NULL, "Tears of the Kingdom: draws the 3D picture a little smaller while it is too slow, as it does on a Switch, to keep it at 30. Full size again as soon as there is time. Text stays sharp."},
    {SETTINGS_DIAG + NUP_DIAG_PREPARE, 1, NULL, "At the next start, finds the game's shaders in its files and makes them ready before it is played, so that it sticks less. May take long; closing the game stops it, and it goes on at the next start. Turns itself off when done."},
    {SETTINGS_DIAG + NUP_DIAG_LATER, 1, NULL, "Builds new shaders on another core instead of stopping the game for them. Things may be missing for a moment when first seen."},
    {SETTINGS_DIAG + NUP_DIAG_EARLY, 1, NULL, "Loads textures on other cores, before they are drawn, so that the game sticks less. Parallel loading of 4 or more: on two cores. New: turn it off if pictures look wrong."},
    {SETTINGS_DIAG + NUP_DIAG_GLCACHE, 0, NULL, "Keeps compiled shaders on the card, so that the next start sticks less. Always on with Native graphics."},
    {-1, 0, "Sound and loading", NULL},
    {SETTINGS_AUDIO, 0, "Audio output", "How the game's sound is played. Auto is right for most games. Try another if a game is silent or crackles."},
    {SETTINGS_PARALLEL, 0, "Parallel loading", "How many things are made ready at once: new shaders (Background builds, Prepare game), and, of a compressed game, files. Two cores are free as a game runs: more than 4 helps most with Prepare game."},
    {-1, 0, "Fixes", NULL},
    {SETTINGS_DIAG + NUP_DIAG_AUTO, 0, NULL, "After crashes at the start, the game is started in other ways in turn, and the one that works is kept. Off: never."},
    {SETTINGS_DIAG + NUP_DIAG_PLAIN, 1, NULL, "Gives the GPU vertices in an older way. Slower. Try it if shapes are torn or flicker."},
    {-1, 0, "Fault-finding", NULL},
    {SETTINGS_DIAG + NUP_DIAG_CAPTURE, 1, NULL, "Writes what is drawn in three pictures to the game's log. Each stops the game for a few seconds."},
    {SETTINGS_DIAG + NUP_DIAG_SHOTS, 1, NULL, "Keeps a small picture on the card every five seconds, forty at most. Short pauses."},
    {SETTINGS_DIAG + NUP_DIAG_DUMPS, 1, NULL, "Keeps what is drawn into on the card, twice. Long pauses."},
    {SETTINGS_DIAG + NUP_DIAG_FREEZE, 0, NULL, "When the game stops showing pictures, says in its log where each of its threads is."},
    {SETTINGS_DIAG + NUP_DIAG_CRASHLOG, 0, NULL, "Keeps the log's last lines after a crash. The game runs a little slower with it."},
    {SETTINGS_DIAG + NUP_DIAG_API, 0, NULL, "Records what the game asks of the console: its graphics calls, system calls and services, in its folder. For finding what doesn't work yet. The game runs much slower with it."},
};
enum { SETTINGS_COUNT = sizeof settings_list / sizeof *settings_list };
static const u32 idle_ink = RGBA8_MAXALPHA(122, 137, 160);
enum { LIST_TOP = 122, LIST_BOTTOM = 628, LIST_X = 64, LIST_W = 530, ROW_H = 40, GROUP_H = 42, PANEL_X = 640 };

static bool settings_there(const Game *game, int at) { return (void)game, settings_list[at].row >= 0; }
static int settings_at(SettingsRow row) {
    for (int k = 0; k < SETTINGS_COUNT; k++)
        if (settings_list[k].row == (int)row) return k;
    return 1;
}
static SettingsRow settings_first(void) { return (SettingsRow)settings_list[1].row; }
// the setting below or above, round and round
static SettingsRow settings_move(const Game *game, SettingsRow row, int by) {
    int at = settings_at(row);
    do at = (at + by + SETTINGS_COUNT) % SETTINGS_COUNT;
    while (!settings_there(game, at));
    return (SettingsRow)settings_list[at].row;
}
// the first setting of the next group, or of the one before
static SettingsRow settings_jump(const Game *game, SettingsRow row, int by) {
    int at = settings_at(row);
    while (settings_list[at].row >= 0) at--;  // (this group's name)
    do at = (at + by + SETTINGS_COUNT) % SETTINGS_COUNT;
    while (settings_list[at].row >= 0);
    do at++;
    while (!settings_there(game, at));
    return (SettingsRow)settings_list[at].row;
}
static const char *settings_name(int at) { return settings_list[at].name ? settings_list[at].name : nup_diag_name(settings_list[at].row - SETTINGS_DIAG); }
static const char *settings_value(const Game *game, int row, char *room, size_t size) {
    if (row == SETTINGS_PARALLEL) snprintf(room, size, "%u", game->parallel_loading);
    else if (row == SETTINGS_AUDIO) return nup_audio_name(game->audio);
    else if (row == SETTINGS_GRAPHICS) return nup_graphics_name(game->graphics);
    else if (row == SETTINGS_DIAG + NUP_DIAG_720P) return game->diag[NUP_DIAG_720P] ? "720p handheld" : "1080p docked";
    else return game->diag[row - SETTINGS_DIAG] ? "On" : "Off";
    return room;
}
static bool settings_changed(const Game *game, int row) {
    if (row == SETTINGS_PARALLEL) return game->parallel_loading != NUP_PARALLEL_DEFAULT;
    if (row == SETTINGS_AUDIO) return game->audio != NUP_AUDIO_AUTO;
    if (row == SETTINGS_GRAPHICS) return game->graphics != NUP_GRAPHICS_AUTO;
    return game->diag[row - SETTINGS_DIAG] != (row == SETTINGS_DIAG + NUP_DIAG_AUTO);
}
static bool settings_idle(const Game *game, int at) { return settings_list[at].native && game->graphics == NUP_GRAPHICS_EDEN && !(settings_list[at].row == SETTINGS_DIAG + NUP_DIAG_FPS60 && game->title_id == 0x0100f2c0115b6000ull); }

static int text_width(const char *text, size_t n) {
    const u8 *advance = nx2_font + 8;
    const char *at = text;
    int w = 0;
    while (at < text + n && *at) {
        const u8 c = next_glyph(&at);
        if (c >= 32) w += advance[c - 32];
    }
    return w;
}
// Text in as many lines as it takes, broken between words; the place below it.
static int draw_wrapped(u32 *pixels, u32 pitch, int x, int y, int right, int line_h, u32 color, const char *text) {
    char line[160];
    while (*text) {
        size_t n = 0, end = 0;
        while (text[n] && n + 1 < sizeof line) {
            size_t word = n;
            while (text[word] == ' ') word++;
            while (text[word] && text[word] != ' ') word++;
            if (word + 1 >= sizeof line || (end && text_width(text, word) > right - x - 24)) break;
            end = n = word;
        }
        if (!end) end = n ? n : 1;
        memcpy(line, text, end);
        line[end] = 0;
        draw_text(pixels, pitch, x, y, right, 1, color, line);
        y += line_h;
        text += end;
        while (*text == ' ') text++;
    }
    return y;
}

static void draw_game_settings(u32 *pixels, u32 pitch, const Game *game, SettingsRow row, const char *message) {
    char room[24];
    draw_text(pixels, pitch, 64, 24, 1216, 2, ink, "Game settings");
    draw_text(pixels, pitch, 480, 46, 1216, 1, muted, game->title);
    fill_rect(pixels, pitch, 64, 108, 1152, 1, edge);

    // where each lies, and how far down the list is moved so that the chosen one is seen, with its group's name where that fits
    int top[SETTINGS_COUNT], at = 0, total = 0;
    for (int k = 0; k < SETTINGS_COUNT; k++) {
        top[k] = total;
        if (settings_list[k].row < 0) total += GROUP_H;
        else if (settings_there(game, k)) total += ROW_H;
        if (settings_list[k].row == (int)row) at = k;
    }
    const int view = LIST_BOTTOM - LIST_TOP;
    int from = top[at] + ROW_H / 2 - view / 2;
    if (from > total - view) from = total - view;
    if (from < 0) from = 0;
    for (int k = 0; k < SETTINGS_COUNT; k++) {
        const int y = LIST_TOP + top[k] - from;
        if (settings_list[k].row < 0) {
            if (y >= LIST_TOP && y + GROUP_H <= LIST_BOTTOM) draw_text(pixels, pitch, LIST_X, y + 4, LIST_X + LIST_W, 1, accent, settings_list[k].name);
            continue;
        }
        if (!settings_there(game, k) || y < LIST_TOP || y + ROW_H > LIST_BOTTOM) continue;
        const bool chosen = k == at, idle = settings_idle(game, k);
        fill_rect(pixels, pitch, LIST_X, y, LIST_W, ROW_H - 4, chosen ? accent : edge);
        fill_rect(pixels, pitch, LIST_X + 2, y + 2, LIST_W - 4, ROW_H - 8, chosen ? selected_fill : panel);
        if (settings_changed(game, settings_list[k].row)) fill_rect(pixels, pitch, LIST_X + 2, y + 2, 5, ROW_H - 8, accent);
        draw_text(pixels, pitch, LIST_X + 20, y, LIST_X + 330, 1, idle ? idle_ink : ink, settings_name(k));
        const char *value = settings_value(game, settings_list[k].row, room, sizeof room);
        draw_text(pixels, pitch, LIST_X + LIST_W - 28 - text_width(value, strlen(value)), y, LIST_X + LIST_W, 1, idle ? idle_ink : chosen ? accent : muted, value);
        if (chosen) {
            draw_text(pixels, pitch, LIST_X + LIST_W - 52 - text_width(value, strlen(value)), y, LIST_X + LIST_W, 1, accent, "<");
            draw_text(pixels, pitch, LIST_X + LIST_W - 24, y, LIST_X + LIST_W + 20, 1, accent, ">");
        }
    }
    if (total > view) {  // (how much of the list is seen, and where)
        fill_rect(pixels, pitch, LIST_X + LIST_W + 14, LIST_TOP, 6, view, panel);
        fill_rect(pixels, pitch, LIST_X + LIST_W + 14, LIST_TOP + from * view / total, 6, view * view / total, accent);
    }

    fill_rect(pixels, pitch, PANEL_X, LIST_TOP, 576, view, edge);
    fill_rect(pixels, pitch, PANEL_X + 2, LIST_TOP + 2, 572, view - 4, panel);
    int y = LIST_TOP + 10;
    draw_text(pixels, pitch, PANEL_X + 20, y, 1200, 1, accent, settings_name(at));
    y = draw_wrapped(pixels, pitch, PANEL_X + 20, y + 36, 1210, 30, ink, settings_list[at].text);
    if (message) y = draw_wrapped(pixels, pitch, PANEL_X + 20, y + 2, 1210, 30, accent, message);
    else if (settings_idle(game, at)) y = draw_wrapped(pixels, pitch, PANEL_X + 20, y + 4, 1210, 30, accent, "Does nothing with Eden graphics.");
    else if (settings_changed(game, settings_list[at].row)) y = draw_wrapped(pixels, pitch, PANEL_X + 20, y + 4, 1210, 30, muted, "Changed from its default. [Y] puts it back.");
    fill_rect(pixels, pitch, PANEL_X + 20, LIST_TOP + 254, 536, 1, edge);
    draw_last_run(pixels, pitch, game, PANEL_X + 20, LIST_TOP + 258, 29);

    fill_rect(pixels, pitch, 64, 638, 1152, 1, edge);
    draw_text(pixels, pitch, 64, 652, 1216, 1, ink, "[Left/Right] Change     [L/R] Next group     [Y] Default     [B] Back");
}
