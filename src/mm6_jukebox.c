/* [JB] The jukebox (user, 2026-12-26: "a jukebox mode to the main menu. It should allow shuffling and custom play queue").
 *
 * The title menu's JUKEBOX row (mm6_save.c) opens it over the title, whichever game's title that is: a list of every song of
 * the eight games, a player, and a queue of the player's own. Notes: tools/crossover/JUKEBOX.md.
 *
 * Pages (Left / Right): QUEUE, ALL, one per game. A plays the song under the cursor and then the rest of that page (again: pause);
 * START puts it into the queue or takes it out; on the QUEUE page START picks it up to move it (B takes it out). SELECT goes to
 * the player's buttons: previous, play, next, add the page to the queue / clear the queue, shuffle, repeat. B leaves.
 *
 * What plays next: `order`, made from the page a song was started on; with shuffle a Fisher-Yates shuffle of it with the chosen
 * song first. Short tunes that end (GAME START, STAGE CLEAR: under 12 s) play when they are chosen or in the queue, and are
 * passed over when a whole page plays. A song that loops plays at least twice and up to a minute (eight times at most), then fades; with
 * REPEAT ONE it goes on for ever.
 *
 * The sound is mm6_music.c's (mm6_music_juke_*): a player of its own, so the title's music waits where it is. The picture is
 * MM6's menu font in BG tiles, as mm6_options.c: the title's tiles, names and palettes are kept and put back.
 * State: savestate record "mm6.jukebox" (empty while it is closed). The queue, shuffle and repeat are also in the settings
 * file beside the save. */
#include "mm6_jukebox.h"
#include "mm6_music.h"
#include "mm6_net.h"
#include "mm6_options.h"
#include "mm6_save.h"
#include "cyc_core.h"
#include "cyc_input.h"
#include "cyc_mod.h"
#include "cyc_ring.h"
#include "logical_input.h"
#include "mod_savestate.h"
#include <stdlib.h>
#include <string.h>

#define R(a) cyc_mod_peek((uint16_t)(a))
#define W(a, v) cyc_mod_poke((uint16_t)(a), (uint8_t)(v))

typedef struct { uint8_t game, id; uint16_t intro, loop; const char *name; } Song;
static const Song k_song[] = {
#include "mm6_jukebox_songs.h"
};
enum { SONGS = sizeof k_song / sizeof k_song[0], NONE = 255 };
_Static_assert(SONGS < NONE, "a song's number is a byte");

enum { PAD_RIGHT = 0x01, PAD_LEFT = 0x02, PAD_DOWN = 0x04, PAD_UP = 0x08, PAD_START = 0x10, PAD_SELECT = 0x20, PAD_B = 0x40, PAD_A = 0x80 };
enum { SFX_CURSOR = 0x32, SFX_OK = 0x33, CURSOR_Y = 0x04CD, PAL_BUF = 0x0360, PAL_DIRTY = 0x46 };
enum { CHR_BYTES = 0x1000, NT_BYTES = 0x400, PAL_BYTES = 16 };
enum { T_QUEUE, T_ALL, T_GAMES, TABS = T_GAMES + 8 };
static const uint8_t k_game[8] = {1, 2, 3, 4, 5, 6, 9, 10};
enum { F_LIST, F_CARRY, F_BUTTONS };                    /* where the pad goes: the list, a queued song in the hand, the buttons */
enum { B_PREV, B_PLAY, B_NEXT, B_ALL, B_SHUFFLE, B_REPEAT, BUTTONS };
enum { REP_OFF, REP_ALL, REP_ONE, REPS };
enum { MSG_NONE, MSG_ADDED, MSG_TAKEN, MSG_CLEARED, MSG_SURE, MSG_ALL_IN, MSGS };
enum { FADE = 240, TAIL = 40, JINGLE = 12 * 60, LONG = 60 * 60, MSG_FRAMES = 90, STORE_FRAMES = 60, RESTART = 180 };
enum { LIST_ROW = 8, LIST_ROWS = 11 };

static struct {
    uint8_t version, open, tab, focus, button;
    uint8_t shuffle, repeat;
    uint8_t now, paused, src;                           /* the song on (NONE), and the page it was started on */
    uint8_t n, at;                                      /* order's length, and where in it `now` is */
    uint8_t queued;                                     /* the queue's length */
    uint8_t msg, msg_t, dirty;                          /* the help line's message; frames until the settings are written */
    uint8_t hold, pad;                                  /* Up / Down held; the shoulder buttons before */
    uint8_t cur[TABS];
    uint16_t fade;                                      /* frames left of the fade-out */
    uint32_t t, seed;                                   /* frames since the song began */
    uint8_t queue[SONGS], order[SONGS];
    uint8_t pal[PAL_BYTES], nt[NT_BYTES], chr[CHR_BYTES];   /* the title's */
} S;
enum { SS_VERSION = 1 };
static int s_loaded;                                    /* the settings were read into S (they stay while it is closed) */

/* ---- the lists ------------------------------------------------------------------------------------------- */
static int ready(int song) { return mm6_music_juke_ready(k_song[song].game); }
static int in_queue(int song) { for (int i = 0; i < S.queued; ++i) if (S.queue[i] == song) return i + 1; return 0; }
static int tab_live(int tab) { return tab < T_GAMES || mm6_music_juke_ready(k_game[tab - T_GAMES]); }
/* the page's songs into out (SONGS bytes): their number */
static int page(int tab, uint8_t *out)
{
    int n = 0;
    if (tab == T_QUEUE) { memcpy(out, S.queue, S.queued); return S.queued; }
    for (int i = 0; i < SONGS; ++i) if (ready(i) && (tab == T_ALL || k_song[i].game == k_game[tab - T_GAMES])) out[n++] = (uint8_t)i;
    return n;
}
static int jingle(int song) { return !k_song[song].loop && k_song[song].intro < JINGLE; }
/* frames it plays before the fade (or its end) */
static unsigned play_length(const Song *s)
{
    unsigned loops = 2;
    if (!s->loop) return s->intro + TAIL;
    while (loops < 8 && s->intro + loops * s->loop < LONG) ++loops;
    return s->intro + loops * s->loop;
}

/* ---- playing --------------------------------------------------------------------------------------------- */
static unsigned rnd(unsigned n) { S.seed ^= S.seed << 13; S.seed ^= S.seed >> 17; S.seed ^= S.seed << 5; return S.seed % n; }
static void shuffle_from(int first)                     /* order[first..] */
{
    for (int i = S.n - 1; i > first; --i) {
        const int j = first + (int)rnd((unsigned)(i - first + 1));
        const uint8_t v = S.order[i];
        S.order[i] = S.order[j]; S.order[j] = v;
    }
}
/* the order anew from its page, `now` in its place (shuffled: first) */
static void make_order(void)
{
    uint8_t all[SONGS];
    const int n = page(S.src, all);
    S.n = 0; S.at = 0;
    for (int i = 0; i < n; ++i) {
        if (!ready(all[i]) || (S.src != T_QUEUE && jingle(all[i]) && all[i] != S.now)) continue;
        if (all[i] == S.now) S.at = S.n;
        S.order[S.n++] = all[i];
    }
    if (S.now != NONE && S.n < SONGS && (!S.n || S.order[S.at] != S.now)) {   /* it was taken out of the queue: the rest follows it */
        memmove(S.order + 1, S.order, S.n);
        S.order[0] = S.now; ++S.n;
    }
    if (!S.shuffle || S.n < 2) return;
    if (S.now == NONE) { shuffle_from(0); return; }
    S.order[S.at] = S.order[0]; S.order[0] = S.now; S.at = 0;
    shuffle_from(1);
}
static void play(int song)
{
    uint8_t list[SONGS];
    const int n = page(S.tab, list);
    if (S.focus != F_CARRY && S.now != NONE && S.cur[S.tab] < n && list[S.cur[S.tab]] == S.now)   /* the cursor was on the song before: it goes along */
        for (int i = 0; i < n; ++i) if (list[i] == song) { S.cur[S.tab] = (uint8_t)i; break; }
    S.now = (uint8_t)song; S.t = 0; S.fade = 0; S.paused = 0;
    mm6_music_juke_play(k_song[song].game, k_song[song].id);
}
static void stop(void) { S.now = NONE; S.t = 0; S.fade = 0; S.paused = 0; S.n = S.at = 0; mm6_music_juke_stop(); }
static void start_page(int tab, int song)
{
    S.src = (uint8_t)tab;
    play(song);
    make_order();
}
static void pause(int on) { S.paused = (uint8_t)on; mm6_music_juke_pause(on); }
/* the next song (step 1) or the one before (-1); by hand it goes round at the ends */
static void skip(int step, int by_hand)
{
    if (!S.n) { stop(); return; }
    int at = S.at + step;
    if (at < 0) at = S.n - 1;
    else if (at >= S.n) {
        if (!by_hand && S.repeat == REP_OFF) { stop(); return; }
        const uint8_t last = S.now;                     /* another round, from the page as it is now */
        S.now = NONE; make_order(); S.now = last;
        if (!S.n) { stop(); return; }
        if (S.shuffle && S.n > 1 && S.order[0] == last) { S.order[0] = S.order[S.n - 1]; S.order[S.n - 1] = last; }
        at = 0;
    }
    S.at = (uint8_t)at;
    play(S.order[at]);
}
static void go_back(void)
{
    if (S.t > RESTART || S.n < 2) play(S.now); else skip(-1, 1);
}
void mm6_jukebox_settings_begin(void) { if (!S.open) { S.queued = S.shuffle = 0; S.repeat = REP_ALL; } s_loaded = 1; }
static void scan(void);
void mm6_jukebox_frame_end(void)
{
    if (cyc_mod_isolated()) return;
    if (getenv("MM6_JUKE_SCAN") && cyc_ring_frame == 600) scan();
    if (!S.open) return;
    if (S.dirty && !--S.dirty) mm6_save_settings_store();
    if (S.now == NONE || S.paused) return;
    const Song *s = &k_song[S.now];
    ++S.t;
    if (s->loop) {
        if (S.fade) { if (--S.fade) return; }
        else {
            if (S.repeat != REP_ONE && S.t >= play_length(s)) { S.fade = FADE; mm6_music_juke_fade(FADE); }
            return;
        }
    } else if (S.t < play_length(s)) return;
    if (S.repeat == REP_ONE) play(S.now); else skip(1, 0);
}

/* ---- the queue --------------------------------------------------------------------------------------------- */
static void changed(void) { S.dirty = STORE_FRAMES; }
static void say(int msg) { S.msg = (uint8_t)msg; S.msg_t = MSG_FRAMES; }
/* the play order follows the queue while the queue plays: a new song last (shuffled: anywhere ahead) */
static void add(int song)
{
    if (S.queued >= SONGS || in_queue(song)) return;
    S.queue[S.queued++] = (uint8_t)song;
    changed();
    if (S.now == NONE || S.src != T_QUEUE || !ready(song) || S.n >= SONGS) return;
    int i = S.shuffle ? S.at + 1 + (int)rnd((unsigned)(S.n - S.at)) : S.n;
    memmove(S.order + i + 1, S.order + i, (size_t)(S.n - i));
    S.order[i] = (uint8_t)song;
    ++S.n;
}
static void take_out(int i)                             /* the queue's i-th; if it plays, it plays to its end */
{
    const int song = S.queue[i];
    memmove(S.queue + i, S.queue + i + 1, (size_t)(S.queued - i - 1));
    --S.queued;
    if (S.cur[T_QUEUE] >= S.queued && S.cur[T_QUEUE]) --S.cur[T_QUEUE];
    changed();
    if (S.now == NONE || S.src != T_QUEUE || song == S.now) return;
    for (int k = 0; k < S.n; ++k) {
        if (S.order[k] != song) continue;
        memmove(S.order + k, S.order + k + 1, (size_t)(S.n - k - 1));
        --S.n;
        if (k < S.at) --S.at;
        break;
    }
}
static void reorder(void) { changed(); if (S.now != NONE && S.src == T_QUEUE && !S.shuffle && in_queue(S.now)) make_order(); }

/* ---- the picture ---------------------------------------------------------------------------------------------- */
enum { DIM = 1, WHITE = 2, BRIGHT = 3 };                /* colours: the font is loaded in all three */
/* pictures among the characters */
#define NOTE "\1"
#define DOT "\2"
#define PLAY "\3"
#define PAUSE "\4"
#define PREV "\5"
#define NEXT "\6"
#define UP "\7"
#define DOWN "\x08"
#define CHARS NOTE DOT PLAY PAUSE PREV NEXT UP DOWN ">ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-:.'/?"
static const uint8_t k_icon[8][8] = {
    {0x0C, 0x0E, 0x0B, 0x09, 0x08, 0x38, 0x78, 0x30}, {0x00, 0x00, 0x18, 0x3C, 0x3C, 0x18, 0x00, 0x00},
    {0x60, 0x70, 0x78, 0x7C, 0x78, 0x70, 0x60, 0x00}, {0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x00},
    {0x62, 0x66, 0x6E, 0x7E, 0x6E, 0x66, 0x62, 0x00}, {0x46, 0x66, 0x76, 0x7E, 0x76, 0x66, 0x46, 0x00},
    {0x00, 0x00, 0x10, 0x38, 0x7C, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x7C, 0x38, 0x10, 0x00, 0x00, 0x00},
};
enum { N_CHARS = sizeof CHARS - 1, BAR_TILE = 1 + 3 * N_CHARS, BAR_CELLS = 18 };
_Static_assert(BAR_TILE + 9 <= 256, "the tiles fit one pattern table");
static uint8_t tile(char c, int color)
{
    const char *p = c && c != ' ' ? strchr(CHARS, c) : NULL;
    return p ? (uint8_t)(1 + (color - 1) * N_CHARS + (p - CHARS)) : 0;
}
static void poke_tile(int t, const uint8_t lo[8], const uint8_t hi[8])
{
    for (int y = 0; y < 8; ++y) { cyc_mod_chr_poke((uint16_t)(t * 16 + y), lo[y]); cyc_mod_chr_poke((uint16_t)(t * 16 + 8 + y), hi[y]); }
}
static void load_tiles(void)
{
    static const uint8_t none[8] = {0};
    poke_tile(0, none, none);
    for (int i = 0; i < N_CHARS; ++i) {
        uint8_t g[8] = {0};
        if (i < 8) memcpy(g, k_icon[i], 8); else (void)mm6_options_glyph(CHARS[i], g);
        for (int c = DIM; c <= BRIGHT; ++c) poke_tile(tile(CHARS[i], c), c & 1 ? g : none, c & 2 ? g : none);
    }
    for (int k = 0; k <= 8; ++k) {                      /* the time bar: k pixels of a cell done (colour 3), the rest colour 1 */
        uint8_t lo[8] = {0}, hi[8] = {0};
        for (int y = 2; y < 6; ++y) { lo[y] = 0xFF; hi[y] = (uint8_t)(0xFF00 >> k); }
        poke_tile(BAR_TILE + k, lo, hi);
    }
}
static void put(uint8_t *nt, int row, int col, int color, const char *s)
{
    for (; *s && col < 32; ++s, ++col) if (col >= 0) nt[row * 32 + col] = tile(*s, color);
}
static void put_right(uint8_t *nt, int row, int end, int color, const char *s) { put(nt, row, end - (int)strlen(s), color, s); }
static void rows_palette(uint8_t *nt, int row, int pal)  /* that row and the other of its pair */
{
    uint8_t *a = &nt[0x3C0 + row / 4 * 8];
    const int shift = row & 2 ? 4 : 0;
    for (int i = 0; i < 8; ++i) a[i] = (uint8_t)((a[i] & ~(15 << shift)) | (pal * 5) << shift);
}
static void clock_text(char *out, size_t cap, unsigned frames) { const unsigned s = frames * 10 / 601; snprintf(out, cap, "%u:%02u", s / 60, s % 60); }
static const char *help(void)
{
    static const char *const k_msg[MSGS] = {"", "ADDED TO THE QUEUE", "TAKEN OUT OF THE QUEUE", "THE QUEUE IS EMPTY NOW", "SURE? A: CLEAR THE QUEUE", "ALL OF THEM ARE QUEUED"};
    if (S.msg_t) return k_msg[S.msg];
    switch (S.focus) {
    case F_CARRY: return "UP/DOWN:MOVE A:DROP B:REMOVE";
    case F_BUTTONS: return "A:CHOOSE B:BACK";
    default: return S.tab == T_QUEUE ? S.queued ? "A:PLAY START:MOVE SELECT:MENU" : "LEFT/RIGHT:PAGE B:EXIT" : "A:PLAY START:QUEUE SELECT:MENU";
    }
}
static void draw_list(uint8_t *nt)
{
    uint8_t list[SONGS];
    char text[24];
    const int n = page(S.tab, list), cur = S.cur[S.tab];
    snprintf(text, sizeof text, "%d SONG%s", n, n == 1 ? "" : "S");
    put_right(nt, LIST_ROW - 2, 30, DIM, text);
    if (S.tab < T_GAMES) snprintf(text, sizeof text, "%s", S.tab == T_QUEUE ? "YOUR QUEUE" : "ALL GAMES");
    else snprintf(text, sizeof text, "MEGA MAN %d", k_game[S.tab - T_GAMES]);
    put(nt, LIST_ROW - 2, 2, WHITE, text);
    if (!n) {
        put(nt, LIST_ROW + 3, 6, DIM, "THE QUEUE IS EMPTY.");
        put(nt, LIST_ROW + 5, 3, DIM, "FIND A SONG AND PRESS START.");
        return;
    }
    int top = cur - LIST_ROWS / 2;
    if (top > n - LIST_ROWS) top = n - LIST_ROWS;
    if (top < 0) top = 0;
    for (int i = 0; i < LIST_ROWS && top + i < n; ++i) {
        const int song = list[top + i], row = LIST_ROW + i, here = top + i == cur;
        const int color = !ready(song) ? DIM : here && S.focus != F_BUTTONS ? BRIGHT : WHITE;
        if (here) put(nt, row, S.focus == F_CARRY ? 2 : 1, S.focus == F_BUTTONS ? DIM : BRIGHT, ">");
        if (song == S.now) put(nt, row, 3, BRIGHT, S.paused ? PAUSE : NOTE);
        else if (S.tab != T_QUEUE && in_queue(song)) put(nt, row, 3, DIM, DOT);
        put(nt, row, 5, color, k_song[song].name);
        if (S.tab < T_GAMES) snprintf(text, sizeof text, "MM%d", k_song[song].game);
        else clock_text(text, sizeof text, k_song[song].intro + k_song[song].loop);
        put_right(nt, row, 29, DIM, text);
    }
    if (top) put(nt, LIST_ROW, 30, DIM, UP);
    if (top + LIST_ROWS < n) put(nt, LIST_ROW + LIST_ROWS - 1, 30, DIM, DOWN);
}
static void draw_player(uint8_t *nt)
{
    enum { ROW = LIST_ROW + LIST_ROWS + 1 };
    static const char *const k_repeat[REPS] = {"REPEAT OFF", "REPEAT ALL", "REPEAT ONE"};
    char text[24];
    unsigned done = 0, total = 0;
    if (S.now == NONE) put(nt, ROW, 2, WHITE, "NOTHING IS PLAYING");
    else {
        const Song *s = &k_song[S.now];
        snprintf(text, sizeof text, strlen(s->name) > 16 ? "MM%d" : "MEGA MAN %d", s->game);
        put(nt, ROW, 2, WHITE, s->name);
        put_right(nt, ROW, 30, BRIGHT, text);
        done = S.t; total = play_length(s) + (s->loop ? FADE : 0);
        if (s->loop && S.fade) done = total - S.fade;
        else if (s->loop && S.repeat == REP_ONE) { total = s->intro + s->loop; if (done >= s->intro) done = s->intro + (done - s->intro) % s->loop; }
        if (done > total) done = total;
        clock_text(text, sizeof text, done); put(nt, ROW + 1, 2, WHITE, text);
        clock_text(text, sizeof text, total); put_right(nt, ROW + 1, 30, WHITE, text);
    }
    const unsigned px = total ? done * (BAR_CELLS * 8) / total : 0;
    for (unsigned i = 0; i < BAR_CELLS; ++i) nt[(ROW + 1) * 32 + 7 + i] = (uint8_t)(BAR_TILE + (px >= i * 8 + 8 ? 8 : px > i * 8 ? px - i * 8 : 0));
    static const struct { uint8_t row, col; } k_at[BUTTONS] = {{ROW + 3, 3}, {ROW + 3, 6}, {ROW + 3, 9}, {ROW + 3, 13}, {ROW + 5, 3}, {ROW + 5, 18}};
    for (int b = 0; b < BUTTONS; ++b) {
        const char *s = b == B_PREV ? PREV : b == B_PLAY ? S.now != NONE && !S.paused ? PAUSE : PLAY : b == B_NEXT ? NEXT : b == B_ALL ? S.tab == T_QUEUE ? "CLEAR THE QUEUE" : "QUEUE THEM ALL"
                      : b == B_SHUFFLE ? S.shuffle ? "SHUFFLE ON" : "SHUFFLE OFF" : k_repeat[S.repeat];
        const int here = S.focus == F_BUTTONS && S.button == b;
        put(nt, k_at[b].row, k_at[b].col, here ? BRIGHT : WHITE, s);
        if (here) put(nt, k_at[b].row, k_at[b].col - 1, BRIGHT, ">");
    }
}
static void draw(void)
{
    static const char *const k_tab[TABS] = {"QUEUE", "ALL", "1", "2", "3", "4", "5", "6", "9", "10"};
    uint8_t nt[NT_BYTES] = {0};
    int col = 3;
    put(nt, 2, 12, WHITE, "JUKEBOX");
    for (int t = 0; t < TABS; ++t) {
        if (!tab_live(t)) continue;
        put(nt, 4, col, t == S.tab ? BRIGHT : DIM, k_tab[t]);
        col += (int)strlen(k_tab[t]) + 1;
    }
    draw_list(nt);
    draw_player(nt);
    const char *h = help();
    put(nt, 27, (32 - (int)strlen(h)) / 2, S.msg_t ? BRIGHT : DIM, h);
    rows_palette(nt, 2, 1);
    rows_palette(nt, 20, 2);
    size_t len = 0;
    const uint8_t *ci = cyc_ppu_ciram(&len);
    for (int i = 0; i < NT_BYTES; i += 32) if (!ci || len < NT_BYTES || memcmp(ci + i, nt + i, 32)) cyc_mod_ciram_upload((size_t)i, nt + i, 32);
}
static void set_palette(void)
{
    static const uint8_t pal[PAL_BYTES] = {0x0F, 0x10, 0x30, 0x28,    /* grey, white, yellow */
                                           0x0F, 0x10, 0x21, 0x28,    /* the heading */
                                           0x0F, 0x01, 0x30, 0x21,    /* the song on: the bar's rest, words, the bar */
                                           0x0F, 0x10, 0x30, 0x28};
    for (int i = 0; i < PAL_BYTES; ++i) W(PAL_BUF + i, pal[i]);
    W(PAL_DIRTY, 1);
}

/* ---- open / close ------------------------------------------------------------------------------------------- */
int mm6_jukebox_is_open(void) { return S.open; }
void mm6_jukebox_show(void)
{
    size_t len = 0;
    const uint8_t *chr = cyc_chr_ram(&len);
    if (S.open || mm6_net_locked() || cyc_mod_isolated() || !chr || len < CHR_BYTES) return;
    memcpy(S.chr, chr, CHR_BYTES);
    const uint8_t *ci = cyc_ppu_ciram(&len);
    if (!ci || len < NT_BYTES) return;
    memcpy(S.nt, ci, NT_BYTES);
    for (int i = 0; i < PAL_BYTES; ++i) S.pal[i] = R(PAL_BUF + i);
    if (!s_loaded) mm6_jukebox_settings_begin();
    S.version = SS_VERSION; S.open = 1; S.now = NONE; S.paused = 0; S.n = S.at = 0; S.focus = F_LIST; S.button = B_PLAY;
    S.t = 0; S.fade = 0; S.msg_t = S.dirty = S.hold = 0; S.pad = 0xFF; S.src = T_ALL;
    S.tab = S.queued ? T_QUEUE : T_ALL;
    memset(S.cur, 0, sizeof S.cur);
    S.seed = (cyc_ring_frame + 1) * 2654435761u ^ (cyc_mod_headless() ? 0 : mm6_net_clock());
    if (!S.seed) S.seed = 1;
    mm6_music_juke_open();
    load_tiles();
    set_palette();
    draw();
}
static void close_screen(void)
{
    mm6_music_juke_close();
    for (int i = 0; i < CHR_BYTES; ++i) cyc_mod_chr_poke((uint16_t)i, S.chr[i]);
    cyc_mod_ciram_upload(0, S.nt, NT_BYTES);
    for (int i = 0; i < PAL_BYTES; ++i) W(PAL_BUF + i, S.pal[i]);
    W(PAL_DIRTY, 1);
    if (S.dirty) mm6_save_settings_store();
    S.dirty = 0; S.now = NONE;
    S.open = 0;
}

/* ---- input ------------------------------------------------------------------------------------------------------ */
static void sound(uint8_t id) { if (S.now == NONE || S.paused) W(0x00DC, id); }   /* (nothing over the music) */
static void turn(int step)
{
    do S.tab = (uint8_t)((S.tab + step + TABS) % TABS); while (!tab_live(S.tab));
    sound(SFX_CURSOR);
}
static void choose(const uint8_t *list, int n)
{
    const int song = n ? list[S.cur[S.tab]] : NONE;
    if (song == NONE || !ready(song)) return;
    if (song == S.now) pause(!S.paused); else start_page(S.tab, song);
}
static void press_button(const uint8_t *list, int n)
{
    switch (S.button) {
    case B_PREV: if (S.now != NONE) go_back(); break;
    case B_NEXT: if (S.now != NONE) skip(1, 1); break;
    case B_PLAY:
        if (S.now != NONE) pause(!S.paused);
        else if (n && S.shuffle) { S.now = NONE; S.src = S.tab; make_order(); if (S.n) play(S.order[0]); }   /* any of them */
        else choose(list, n);
        break;
    case B_ALL:
        if (S.tab == T_QUEUE) {
            if (!S.queued) break;
            if (S.msg_t && S.msg == MSG_SURE) { while (S.queued) take_out(S.queued - 1); say(MSG_CLEARED); }
            else say(MSG_SURE);
        } else {
            for (int i = 0; i < n; ++i) if (!jingle(list[i])) add(list[i]);
            say(MSG_ALL_IN);
        }
        break;
    case B_SHUFFLE: S.shuffle ^= 1; changed(); if (S.now != NONE) make_order(); break;
    default: S.repeat = (uint8_t)((S.repeat + 1) % REPS); changed(); break;
    }
}
static void list_input(uint8_t pressed, int step, const uint8_t *list, int n)
{
    uint8_t *cur = &S.cur[S.tab];
    if (S.focus == F_CARRY) {
        if (pressed & PAD_B) { take_out(*cur); say(MSG_TAKEN); S.focus = F_LIST; }
        else if (pressed & (PAD_A | PAD_START | PAD_SELECT)) { S.focus = F_LIST; sound(SFX_OK); }
        else if (step && *cur + step >= 0 && *cur + step < n) {
            const uint8_t v = S.queue[*cur];
            S.queue[*cur] = S.queue[*cur + step]; S.queue[*cur + step] = v;
            *cur = (uint8_t)(*cur + step);
            sound(SFX_CURSOR);
            reorder();
        }
        return;
    }
    if (pressed & PAD_B) { W(0x00DC, SFX_OK); close_screen(); return; }
    if (pressed & PAD_SELECT) { S.focus = F_BUTTONS; S.msg_t = 0; sound(SFX_CURSOR); return; }
    if (pressed & (PAD_LEFT | PAD_RIGHT)) { S.msg_t = 0; turn(pressed & PAD_LEFT ? -1 : 1); return; }
    if (!n) return;
    if (step) {
        /* a new press goes round at the ends, a held one stops there */
        int to = *cur + step;
        if (to < 0 || to >= n) { if (!(pressed & (PAD_UP | PAD_DOWN))) return; to = to < 0 ? n - 1 : 0; }
        *cur = (uint8_t)to;
        sound(SFX_CURSOR);
    } else if (pressed & PAD_A) choose(list, n);
    else if (pressed & PAD_START) {
        const int song = list[*cur], at = in_queue(song);
        if (S.tab == T_QUEUE) { S.focus = F_CARRY; S.msg_t = 0; }
        else if (at) { take_out(at - 1); say(MSG_TAKEN); }
        else { add(song); say(MSG_ADDED); }
        sound(SFX_OK);
    }
}
static void buttons_input(uint8_t pressed, const uint8_t *list, int n)
{
    if (pressed & (PAD_B | PAD_SELECT)) { S.focus = F_LIST; S.msg_t = 0; sound(SFX_CURSOR); }
    else if (pressed & (PAD_A | PAD_START)) { sound(SFX_OK); press_button(list, n); }
    else if (pressed & (PAD_LEFT | PAD_RIGHT)) { S.button = (uint8_t)((S.button + (pressed & PAD_LEFT ? BUTTONS - 1 : 1)) % BUTTONS); S.msg_t = 0; sound(SFX_CURSOR); }
    else if (pressed & (PAD_UP | PAD_DOWN)) {
        S.button = (uint8_t)(S.button < B_ALL ? B_SHUFFLE : S.button == B_ALL ? B_REPEAT : S.button == B_SHUFFLE ? B_PLAY : B_ALL);
        S.msg_t = 0; sound(SFX_CURSOR);
    }
}
void mm6_jukebox_title_frame(uint8_t pressed)
{
    if (!S.open || cyc_mod_isolated()) return;
    W(0x05F6, 0x40); W(0x05DF, 6);                       /* MM6's demo timer held, its cursor and sprites away (as mm6_options.c) */
    W(CURSOR_Y, 0xF8);
    for (int i = 0; i < 64; ++i) W(0x0200 + 4 * i, 0xF8);
    if (S.msg_t) --S.msg_t;
    uint8_t list[SONGS];
    const int n = page(S.tab, list);
    const uint8_t held = (uint8_t)((R(0x40) | pressed) & (PAD_UP | PAD_DOWN));
    int step = pressed & PAD_UP ? -1 : pressed & PAD_DOWN ? 1 : 0;
    if (!held || held == (PAD_UP | PAD_DOWN)) S.hold = 0;
    else {
        if (S.hold < 255) ++S.hold;
        if (!step && S.hold > 18 && (S.hold > 90 ? 1 : S.hold % 4 == 0)) step = held & PAD_UP ? -1 : 1;
        if (S.hold == 255) S.hold = 253;
    }
    const uint8_t pad = (uint8_t)(nes_input_game_buttons(1) & (CYC_GAME_L | CYC_GAME_R)), fresh = (uint8_t)(pad & ~S.pad);
    S.pad = pad;
    if (S.now != NONE && fresh & CYC_GAME_R) skip(1, 1);
    else if (S.now != NONE && fresh & CYC_GAME_L) go_back();
    else if (S.focus == F_BUTTONS) buttons_input(pressed, list, n);
    else list_input(pressed, step, list, n);
    if (S.open) draw();
}

/* ---- the settings file: "jukebox-mode SHUFFLE REPEAT", "jukebox 2:05 9:14 ..." (game:song, eight a line) ------------ */
void mm6_jukebox_settings_line(const char *line)
{
    int a, b, len;
    if (S.open) return;
    if (sscanf(line, "jukebox-mode %d %d", &a, &b) == 2) { S.shuffle = a != 0; S.repeat = (uint8_t)(b >= 0 && b < REPS ? b : REP_ALL); return; }
    if (strncmp(line, "jukebox ", 8)) return;
    unsigned id;
    for (line += 8; sscanf(line, "%d:%x%n", &a, &id, &len) == 2; line += len)
        for (int i = 0; i < SONGS; ++i) if (k_song[i].game == a && k_song[i].id == id && !in_queue(i)) { S.queue[S.queued++] = (uint8_t)i; break; }
}
void mm6_jukebox_settings_write(FILE *f)
{
    if (!s_loaded) return;
    if (S.shuffle || S.repeat != REP_ALL) fprintf(f, "jukebox-mode %d %d\n", S.shuffle, S.repeat);
    for (int i = 0; i < S.queued; ++i) fprintf(f, "%s%d:%02X%s", i % 8 ? " " : "jukebox ", k_song[S.queue[i]].game, k_song[S.queue[i]].id, i % 8 == 7 || i + 1 == S.queued ? "\n" : "");
}

/* QA: MM6_JUKE_SCAN=game: its songs' lengths (tools/crossover/jukebox/lengths.py) */
static void scan(void)
{
    const int game = atoi(getenv("MM6_JUKE_SCAN"));
    for (int i = 0; i < SONGS; ++i) {
        unsigned intro = 0, loop = 0;
        int same = -1;
        if (k_song[i].game != game) continue;
        const int ok = mm6_music_juke_scan(game, k_song[i].id, 36000, &intro, &loop, &same);
        fprintf(stderr, "[juke-scan] %d %02X %d %u %u %d %s\n", game, k_song[i].id, ok, intro, loop, same, k_song[i].name);
    }
}

/* ---- savestate ------------------------------------------------------------------------------------------------------ */
static int ss_get(uint8_t *out, int cap)
{
    if (!S.open) return 0;
    if (cap < (int)sizeof S) return -1;
    memcpy(out, &S, sizeof S);
    return (int)sizeof S;
}
static int ss_valid(const uint8_t *in, int len)
{
    if (!len) return 1;
    if (!in || len != (int)sizeof S || in[0] != SS_VERSION) return 0;
    static union { uint8_t b[sizeof S]; __typeof__(S) s; } u;
    memcpy(u.b, in, sizeof u.b);
    int ok = u.s.open == 1 && u.s.tab < TABS && u.s.focus <= F_BUTTONS && u.s.button < BUTTONS && u.s.shuffle <= 1 && u.s.repeat < REPS && u.s.src < TABS &&
             (u.s.now == NONE || u.s.now < SONGS) && u.s.n <= SONGS && u.s.at <= u.s.n && u.s.queued <= SONGS && u.s.msg < MSGS;
    for (int i = 0; ok && i < u.s.queued; ++i) ok = u.s.queue[i] < SONGS;
    for (int i = 0; ok && i < u.s.n; ++i) ok = u.s.order[i] < SONGS;
    for (int i = 0; ok && i < TABS; ++i) ok = u.s.cur[i] < SONGS;
    return ok;
}
static int ss_set(const uint8_t *in, int len)
{
    if (!ss_valid(in, len)) return 0;
    if (len) memcpy(&S, in, sizeof S);
    else S.open = 0;                                    /* (the queue of now stays) */
    return 1;
}
void mm6_jukebox_register(void)
{
    nes_mod_register_savestate_hook("mm6.jukebox", ss_get, ss_set);
    nes_mod_register_savestate_validator("mm6.jukebox", ss_valid);
}
