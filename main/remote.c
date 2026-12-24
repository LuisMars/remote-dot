// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote.h"
#include "app.h"   // the canvas

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define SLOTS(a) a, sizeof a / sizeof a[0]

static const Slot TV_SLOTS[] = {
    {"power", "Power", false, false},         {"input", "Input", false, false},          {"mute", "Mute", false, false},
    {"back", "Back", false, true},           {"up", "Up", true, true},                 {"home", "Home", false, false},
    {"rewind", "Rewind", true, false},        {"play", "Play/Pause", false, false},     {"forward", "Fast forward", true, false},
    {"pause", "Pause", false, false},
    {"left", "Left", true, true},            {"ok", "OK", false, true},                {"right", "Right", true, true},
    {"menu", "Menu", false, false},           {"down", "Down", true, true},             {"vol_up", "Volume up", true, false},
    {"vol_down", "Volume down", true, false}, {"ch_up", "Channel up", true, false},      {"ch_down", "Channel down", true, false},
};

static const Slot SOUNDBAR_SLOTS[] = {
    {"power", "Power", false, false},     {"input", "Input", false, false},         {"mute", "Mute", false, false},
    {"vol_up", "Volume up", true, false}, {"vol_down", "Volume down", true, false}, {"bass_up", "Bass up", true, false},
    {"bass_down", "Bass down", true, false}, {"play", "Play/Pause", false, false},
};

static const Slot FAN_SLOTS[] = {
    {"power", "Power", false, false},     {"speed_up", "Speed up", true, false}, {"speed_down", "Speed down", true, false},
    {"speed_1", "Speed 1", false, false}, {"speed_2", "Speed 2", false, false},  {"speed_3", "Speed 3", false, false},
    {"swing", "Swing", false, false},     {"timer", "Timer", false, false},
};

static const Slot LIGHTS_SLOTS[] = {
    {"on", "On", false, false},           {"off", "Off", false, false},      {"brighter", "Brighter", true, false},
    {"dimmer", "Dimmer", true, false},    {"warmer", "Warmer", true, false}, {"cooler", "Cooler", true, false},
};

const Layout LAYOUTS[KIND_COUNT] = {
    [TV]       = {"tv",       "TV",       SLOTS(TV_SLOTS)},
    [SOUNDBAR] = {"soundbar", "Soundbar", SLOTS(SOUNDBAR_SLOTS)},
    [FAN]      = {"fan",      "Fan",      SLOTS(FAN_SLOTS)},
    [LIGHTS]   = {"lights",   "Lights",   SLOTS(LIGHTS_SLOTS)},
    [OTHER]    = {"other",    "Other",    NULL, 0},
};

// The canvas is 502 x 410 with 114 px corners, the Dot held sideways. The 60 px bar is above TOP (8 px
// above, clear of the arrow's target). Buttons stay EDGE inside the corner arcs, and four columns of
// 88 px still fit across the glass at BOTTOM.
#define TOP       68
#define BOTTOM   396
#define HEIGHT   (BOTTOM - TOP)
#define SIDE      10
#define EDGE      10
#define GAP        8
#define MAX_W    170   // one column of several
#define LONE_W   190   // the only column
#define SHARED_W 190   // a button with another beside it in its row
#define WIDE_W   304   // a button with a row to itself
#define PAD_W    112
#define PAD_H    112
#define ROW_H    112   // a row with no rocker beside it
#define TALL_H   160   // half a rocker
#define GRID_COLS  4
#define GRID_ROWS  3
#define GROUP_MAX  10
#define GROUP_IDS  6
#define CENTER_ROWS 4
#define CELL_ROWS  12   // rows while they are being packed

// Volume is a column on the left, channel one on the right. UNDER goes below volume, in its column, and
// is among the rows without it. The arrows make a cross; everything else (CELLS) makes rows between
// the columns.
typedef enum { CELLS, LEFT, RIGHT, UNDER, PAD } Shape;
typedef struct { uint8_t shape; const char *id[GROUP_IDS]; } Group;

// In priority order: the first to stay on page 1. TV navigation comes last: only teaching draws it, and
// without it teaching's first page is the remote's own.
static const Group GROUPS[KIND_COUNT][GROUP_MAX] = {
    [TV] = {
        {LEFT,  {"vol_up", "vol_down"}},
        {CELLS, {"power"}},
        {UNDER, {"mute"}},
        {CELLS, {"home"}},
        {CELLS, {"rewind", "play", "forward"}},
        {CELLS, {"pause"}},
        {CELLS, {"input"}},
        {RIGHT, {"ch_up", "ch_down"}},
        {CELLS, {"menu"}},
        {PAD,   {"up", "left", "ok", "right", "down", "back"}},
    },
    [SOUNDBAR] = {
        {CELLS, {"power", "input"}},
        {UNDER, {"mute"}},
        {LEFT,  {"vol_up", "vol_down"}},
        {RIGHT, {"bass_up", "bass_down"}},
        {CELLS, {"play"}},
    },
    [FAN] = {
        {CELLS, {"power", "swing", "timer"}},
        {LEFT,  {"speed_up", "speed_down"}},
        {CELLS, {"speed_1", "speed_2", "speed_3"}},
    },
    [LIGHTS] = {
        {CELLS, {"on", "off"}},
        {LEFT,  {"brighter", "dimmer"}},
        {CELLS, {"warmer", "cooler"}},
    },
};

// The rows between the columns, top to bottom. They break and close up to fit, except a whole one (one a
// kind at most): it never splits, and goes below the first row of the others. An arrow is in one only when it has no cross.
typedef struct { bool whole; const char *id[GROUP_IDS]; } Row;
static const Row CENTER[KIND_COUNT][CENTER_ROWS] = {
    [TV]       = {{false, {"power", "input", "home"}}, {true, {"rewind", "play", "forward"}},
                  {false, {"pause", "mute", "menu"}}, {false, {"back", "up", "left", "ok", "right", "down"}}},
    [SOUNDBAR] = {{false, {"power", "input"}}, {false, {"play", "mute"}}},
    [FAN]      = {{false, {"power", "swing", "timer"}}, {false, {"speed_1", "speed_2", "speed_3"}}},
    [LIGHTS]   = {{false, {"on", "off"}}, {false, {"warmer", "cooler"}}},
};

// Where the cross puts its buttons, in thirds. Its corners take Back, Home, Menu and More.
typedef struct { const char *id; uint8_t col, row; } Cell;
static const Cell CROSS[] = {{"up", 1, 0}, {"left", 0, 1}, {"ok", 1, 1}, {"right", 2, 1}, {"down", 1, 2}};
static const Cell CORNERS[] = {{"back", 0, 0}, {"home", 2, 0}, {"menu", 0, 2}};

static int least(int a, int b) { return a < b ? a : b; }
static int most(int a, int b) { return a > b ? a : b; }

static const Slot MORE;   // stands for the More button while arranging

static const Cell *cell_of(const Cell *cells, int n, const char *id)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(cells[i].id, id)) return &cells[i];
    return NULL;
}

#define IN(cells, id) cell_of(cells, sizeof cells / sizeof cells[0], id)

// remote_button takes a Remote it may hand out for writing; this only asks.
static bool learned(const Remote *r, const char *id) { return remote_button((Remote *)r, id) != NULL; }

static const Slot *find_slot(Kind kind, const char *id)
{
    for (int i = 0; i < LAYOUTS[kind].count; i++)
        if (!strcmp(LAYOUTS[kind].slots[i].id, id)) return &LAYOUTS[kind].slots[i];
    return NULL;
}

// The learned slots, where the two tables have them; NULL where nothing was learned.
typedef struct {
    Kind kind;
    const Slot *group[GROUP_MAX][GROUP_IDS], *center[CENTER_ROWS][GROUP_IDS];
} Learned;

// What one page shows.
typedef struct {
    const Slot *rocker[2][2];                 // left and right, top to bottom
    int rockers[2];
    const Slot *under;                        // below the left rocker
    bool cross;
    const Slot *pad[3][3];                    // by row and column
    const Slot *other[GRID_ROWS * GRID_COLS]; // beside the cross, a column of their own
    int others;
    const Slot *cell[CELL_ROWS][GRID_COLS];
    int len[CELL_ROWS], rows;                 // without a cross
} Page;

static unsigned bit_of(Kind kind, const Slot *s) { return 1u << (s - LAYOUTS[kind].slots); }

// The columns of the cross: only the middle one, when nothing is to its sides.
static int cross_columns(const Page *page)
{
    for (int row = 0; row < 3; row++)
        if (page->pad[row][0] || page->pad[row][2]) return 3;
    return 1;
}

// Joins the lowest two neighbouring rows that fit in one.
static bool join_rows(Page *page, int room)
{
    for (int row = page->rows - 2; row >= 0; row--) {
        if (page->len[row] + page->len[row + 1] > room) continue;
        for (int i = 0; i < page->len[row + 1]; i++) page->cell[row][page->len[row]++] = page->cell[row + 1][i];
        for (int next = row + 1; next < page->rows - 1; next++) {
            memcpy(page->cell[next], page->cell[next + 1], sizeof page->cell[0]);
            page->len[next] = page->len[next + 1];
        }
        page->rows--;
        return true;
    }
    return false;
}

// Moves the first cell of the lowest row of two or more up to the highest row with a free place, which
// keeps the order of the rows and leaves More last.
static bool fill_place(Page *page, int room)
{
    int to = 0, from = page->rows - 1;
    while (to < page->rows && page->len[to] >= room) to++;
    while (from > to && page->len[from] < 2) from--;
    if (from <= to) return false;
    page->cell[to][page->len[to]++] = page->cell[from][0];
    memmove(page->cell[from], page->cell[from] + 1, (size_t)--page->len[from] * sizeof page->cell[0][0]);
    return true;
}

// Sorts the learned buttons of the groups in mask into columns, cross and rows, adds More, and reports
// whether they fit at the smallest size.
static bool arrange(const Learned *have, unsigned mask, bool more, Page *page)
{
    memset(page, 0, sizeof *page);
    unsigned on = 0;
    int arrows = 0;
    for (int g = 0; g < GROUP_MAX; g++) {
        if (!(mask >> g & 1)) continue;
        int shape = GROUPS[have->kind][g].shape;
        for (int i = 0; i < GROUP_IDS; i++) {
            const Slot *s = have->group[g][i];
            if (!s) continue;
            on |= bit_of(have->kind, s);
            if (shape == LEFT || shape == RIGHT) page->rocker[shape - LEFT][page->rockers[shape - LEFT]++] = s;
            if (shape == UNDER) page->under = s;
            if (shape == PAD && IN(CROSS, s->id)) arrows++;
        }
    }
    page->cross = arrows > 1;
    if (!page->rockers[0]) page->under = NULL;
    if (page->under) on &= ~bit_of(have->kind, page->under);   // not in the rows too

    int columns = (page->rockers[0] > 0) + (page->rockers[1] > 0);
    int room = least(3, GRID_COLS - columns);   // cells in a row

    const Slot *whole[GRID_COLS];
    int wide = 0;   // cells of the whole row
    for (int row = 0; row < CENTER_ROWS; row++) {
        int n = 0;
        for (int i = 0; i < GROUP_IDS; i++) {
            const Slot *s = have->center[row][i];
            if (!s || !(on & bit_of(have->kind, s))) continue;
            if (page->cross) {
                const Cell *corner = IN(CORNERS, s->id);
                if (corner) page->pad[corner->row][corner->col] = s;
                else if (!IN(CROSS, s->id)) {
                    if (page->others >= GRID_ROWS * GRID_COLS) return false;
                    page->other[page->others++] = s;
                }
            } else if (CENTER[have->kind][row].whole) {
                whole[wide++] = s;
            } else {
                if (n == room) {
                    page->len[page->rows++] = n;
                    n = 0;
                }
                page->cell[page->rows][n++] = s;
            }
        }
        if (n) page->len[page->rows++] = n;
    }

    if (page->cross) {
        for (int g = 0; g < GROUP_MAX; g++)
            for (int i = 0; i < GROUP_IDS; i++) {
                const Slot *s = have->group[g][i];
                if (!(mask >> g & 1) || GROUPS[have->kind][g].shape != PAD || !s) continue;
                const Cell *cell = IN(CROSS, s->id);
                if (cell) page->pad[cell->row][cell->col] = s;   // Back is a corner
            }
        if (more) page->pad[2][2] = &MORE;
        // no column left for the others: they take the corners the cross has free
        if (page->others && columns + cross_columns(page) + 1 > GRID_COLS) {
            int placed = 0;
            for (int row = 0; row < 3; row += 2)
                for (int col = 0; col < 3; col += 2)
                    if (!page->pad[row][col] && placed < page->others) page->pad[row][col] = page->other[placed++];
            if (placed < page->others) return false;
            page->others = 0;
        }
        return page->others <= GRID_ROWS && columns + cross_columns(page) + (page->others > 0) <= GRID_COLS;
    }

    if (more) {
        int widest = 2;   // More may sit beside a button, but does not add a column to the grid
        for (int row = 0; row < page->rows; row++) widest = most(widest, page->len[row]);
        int last = page->rows - 1;
        // one row between the columns is at mid height: More goes below it, to stay at the bottom
        bool alone = columns && page->rows == 1 && !wide;
        if (page->rows && !alone && page->len[last] < least(room, widest))
            page->cell[last][page->len[last]++] = &MORE;
        else {
            page->cell[page->rows][0] = &MORE;
            page->len[page->rows++] = 1;
        }
    }
    // too many rows: join neighbours; when none fit, an earlier free place takes a later cell
    int limit = GRID_ROWS - (wide > 0);
    while (page->rows > limit && (join_rows(page, room) || fill_place(page, room))) {}
    if (page->rows > limit || wide > room) return false;
    for (int row = 0; row < page->rows; row++)
        if (page->len[row] > room) return false;
    if (wide) {   // below the first row of the others, unless that one ends with More
        int at = page->rows && page->cell[0][page->len[0] - 1] != &MORE;
        for (int row = page->rows++; row > at; row--) {
            memcpy(page->cell[row], page->cell[row - 1], sizeof page->cell[0]);
            page->len[row] = page->len[row - 1];
        }
        memcpy(page->cell[at], whole, (size_t)wide * sizeof whole[0]);
        page->len[at] = wide;
    }
    return true;
}

// Whether some key sends id: a choice can leave an arrow, OK or Back with none.
static bool on_some_key(const Remote *r, const char *id)
{
    for (int k = 0; k < K_NONE; k++) {
        const char *sent = layout_key(r, (Key)k);
        if (sent && !strcmp(sent, id)) return true;
    }
    return false;
}

// The slot for a learned id, unless it is left to the keys.
static const Slot *drawn(const Remote *r, const char *id, bool all)
{
    const Slot *s = find_slot(r->kind, id);
    return s && (all || !s->on_keys || !on_some_key(r, id)) ? s : NULL;
}

// Splits the learned slots into pages; returns how many, and the arrangement of the one asked for. Without
// all, those the physical keys send are left out.
static int paginate(const Remote *r, int want, bool all, Page *page)
{
    bool extra = false;
    for (int i = 0; i < r->count; i++) extra |= !strncmp(r->buttons[i].id, "x:", 2);
    if (r->kind == OTHER) return 0;

    Learned have = {.kind = r->kind};
    for (int g = 0; g < GROUP_MAX; g++)
        for (int i = 0; i < GROUP_IDS; i++) {
            const char *id = GROUPS[r->kind][g].id[i];
            if (id && learned(r, id)) have.group[g][i] = drawn(r, id, all);
        }
    for (int row = 0; row < CENTER_ROWS; row++)
        for (int i = 0; i < GROUP_IDS; i++) {
            const char *id = CENTER[r->kind][row].id[i];
            if (id && learned(r, id)) have.center[row][i] = drawn(r, id, all);
        }

    bool any = false;   // the groups hold every slot
    for (int g = 0; g < GROUP_MAX; g++)
        for (int i = 0; i < GROUP_IDS; i++) any |= have.group[g][i] != NULL;
    if (!any) return 0;

    unsigned every = (1u << GROUP_MAX) - 1, first = every;
    int pages = 1;
    if (!arrange(&have, every, extra, page)) {
        pages = 2;
        do first >>= 1;
        while (first && !arrange(&have, first, true, page));
    }
    if (want >= 0 && want < pages) {
        bool fits = arrange(&have, want ? every & ~first : first, extra || pages == 2, page);
        assert(fits);   // page 1 was chosen to fit, and what it leaves over is less than a page
        (void)fits;
    }
    return pages;
}

static int pages_of(const Remote *r, bool all)
{
    Page page;
    return paginate(r, -1, all, &page);
}

int layout_pages(const Remote *r) { return pages_of(r, false); }
int layout_pages_all(const Remote *r) { return pages_of(r, true); }

// How far in from each side a button must start when it has a corner at height y.
static int glass_inset(int y)
{
    int reach = CORNER - EDGE - PLACED_RADIUS;   // between the centres of the glass's arc and the button's
    int dy = y < SCREEN_H / 2 ? CORNER - (y + PLACED_RADIUS) : y - PLACED_RADIUS - (SCREEN_H - CORNER);
    if (dy < 0) dy = 0;
    int dx = 0;
    while ((dx + 1) * (dx + 1) + dy * dy <= reach * reach) dx++;
    return CORNER - PLACED_RADIUS - dx;
}

typedef struct { Placed *out; int n; } Output;

static void put_button(Output *o, const Slot *s, int x, int y, int w, int h)
{
    o->out[o->n++] = (Placed){s == &MORE ? NULL : s, (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h};
}

// A rocker fills the height of the content; half of one is a single button in its middle. With under,
// the column is three equal parts, under in the last, and half a rocker sits in the middle of the other two.
static void put_left(Output *o, const Page *page, int x, int w)
{
    int third = (HEIGHT - 2 * GAP) / 3, n = page->rockers[0];
    int height = page->under ? HEIGHT - third - GAP : HEIGHT;
    int h = n < 2 ? TALL_H : page->under ? third : least((HEIGHT - GAP) / 2, TALL_H);
    for (int i = 0; i < n; i++)
        put_button(o, page->rocker[0][i], x, n == 2 ? TOP + i * (height - h) : TOP + (height - h) / 2, w, h);
    if (page->under) put_button(o, page->under, x, BOTTOM - third, w, third);
}

static void put_right(Output *o, const Page *page, int x, int w)
{
    int n = page->rockers[1];
    int h = n == 2 ? least((HEIGHT - GAP) / 2, TALL_H) : TALL_H;
    for (int i = 0; i < n; i++)
        put_button(o, page->rocker[1][i], x, n == 2 ? TOP + i * (HEIGHT - h) : TOP + (HEIGHT - h) / 2, w, h);
}

static int place(const Remote *r, int want, bool all, Placed out[PLACED_MAX])
{
    Page page;
    if (want < 0 || want >= paginate(r, want, all, &page)) return 0;

    // how many rows and columns
    int columns = (page.rockers[0] > 0) + (page.rockers[1] > 0);
    int rows = page.rows, center = 0, used = 0;
    if (page.cross) {
        for (int row = 0; row < 3; row++)
            if (page.pad[row][0] || page.pad[row][1] || page.pad[row][2]) used++;
        rows = most(used, page.others);
        center = cross_columns(&page);
    } else {
        for (int row = 0; row < rows; row++) center = most(center, page.len[row]);
    }
    int total_columns = columns + center + (page.others > 0);

    // the height of a row, and where the block of rows starts
    int row_max = page.cross ? PAD_H : columns ? TALL_H : ROW_H;
    int h = rows ? least((HEIGHT - (rows - 1) * GAP) / rows, row_max) : 0;
    int block = rows * h + (rows - 1) * GAP;
    if (rows && HEIGHT - block < rows) block = HEIGHT;   // rounding must not leave the last row short
    int height = columns ? HEIGHT : block;
    int y = TOP + (HEIGHT - block) / 2, edge = TOP + (HEIGHT - height) / 2;

    int inset = most(SIDE, most(glass_inset(edge), glass_inset(edge + height)));
    int max_w = page.cross ? PAD_W : total_columns == 1 ? LONE_W : MAX_W;
    int w = least((SCREEN_W - 2 * inset - (total_columns - 1) * GAP) / total_columns, max_w);
    int x = (SCREEN_W - total_columns * w - (total_columns - 1) * GAP) / 2;

    Output o = {out, 0};
    if (page.rockers[0]) {
        put_left(&o, &page, x, w);
        x += w + GAP;
    }
    if (page.others) {
        for (int i = 0; i < page.others; i++)
            put_button(&o, page.other[i], x, y + i * (h + GAP), w, h);
        x += w + GAP;
    }
    if (page.cross) {
        // the cross closes up rows that hold nothing, and keeps More at the bottom
        int top = y + (rows - used) * (h + GAP) / (page.pad[2][2] == &MORE ? 1 : 2);
        for (int row = 0, shown = 0; row < 3; row++) {
            bool any = false;
            for (int col = 0; col < 3; col++) {
                if (!page.pad[row][col]) continue;
                put_button(&o, page.pad[row][col], x + (center == 3 ? col * (w + GAP) : 0),
                           top + shown * (h + GAP), w, h);
                any = true;
            }
            shown += any;
        }
    }
    int width = center * w + (center - 1) * GAP;
    for (int row = 0; row < page.rows && !page.cross; row++) {
        int n = page.len[row];
        int top = y + row * (block + GAP) / rows, tall = y + (row + 1) * (block + GAP) / rows - GAP - top;
        int each = least((width - (n - 1) * GAP) / n, SHARED_W);
        int left = x + (width - n * each - (n - 1) * GAP) / 2;
        if (n == 1) {
            each = least(width, WIDE_W);
            left = x + (width - each) / 2;
            if (page.cell[row][0] == &MORE) {   // More keeps its place when it has no row to join
                top = BOTTOM - tall;
                if (width >= 2 * 88 + GAP) each = least((width - GAP) / 2, MAX_W);
                left = least(x + width, SCREEN_W - glass_inset(BOTTOM)) - each;
            }
        }
        for (int i = 0; i < n; i++) put_button(&o, page.cell[row][i], left + i * (each + GAP), top, each, tall);
    }
    if (center) x += width + GAP;
    if (page.rockers[1]) put_right(&o, &page, x, w);

    // More is always the last one
    for (int i = 0; i < o.n - 1; i++)
        if (!out[i].slot) {
            Placed more = out[i];
            memmove(&out[i], &out[i + 1], (size_t)(o.n - 1 - i) * sizeof *out);
            out[o.n - 1] = more;
            break;
        }
    return o.n;
}

int layout_place(const Remote *r, int page, Placed out[PLACED_MAX]) { return place(r, page, false, out); }
int layout_place_all(const Remote *r, int page, Placed out[PLACED_MAX]) { return place(r, page, true, out); }

// What a physical key sends: the first learned of these. A later one is used only if nothing in its
// unless list is learned, so that the D-pad never mixes two kinds.
typedef struct { const char *id, *unless; } Send;

#define ARROWS " up down left right "
#define SPEEDS " speed_up speed_down "
#define CHANNELS " up down left right ch_up ch_down "

static const Send SENDS[KIND_COUNT][K_NONE][3] = {
    [TV] = {
        [K_UP] = {{"up"}, {"vol_up", ARROWS}},
        [K_DOWN] = {{"down"}, {"vol_down", ARROWS}},
        [K_LEFT] = {{"left"}, {"ch_down", ARROWS}, {"rewind", CHANNELS}},
        [K_RIGHT] = {{"right"}, {"ch_up", ARROWS}, {"forward", CHANNELS}},
        [K_ACTION] = {{"ok"}, {"power"}},
        [K_BACK] = {{"back"}, {"mute"}},
    },
    [SOUNDBAR] = {
        [K_UP] = {{"vol_up"}},       [K_DOWN] = {{"vol_down"}},
        [K_LEFT] = {{"bass_down"}},  [K_RIGHT] = {{"bass_up"}},
        [K_ACTION] = {{"power"}, {"play"}},
        [K_BACK] = {{"mute"}, {"input"}},
    },
    [FAN] = {
        [K_UP] = {{"speed_up"}, {"speed_3", SPEEDS}},
        [K_DOWN] = {{"speed_down"}, {"speed_1", SPEEDS}},
        [K_LEFT] = {{"speed_1"}},    [K_RIGHT] = {{"speed_3"}},
        [K_ACTION] = {{"power"}},
        [K_BACK] = {{"swing"}, {"timer"}},
    },
    [LIGHTS] = {
        [K_UP] = {{"brighter"}},     [K_DOWN] = {{"dimmer"}},
        [K_LEFT] = {{"warmer"}},     [K_RIGHT] = {{"cooler"}},
        [K_ACTION] = {{"on"}},       [K_BACK] = {{"off"}},
    },
};

// Whether any id in a space-separated list is learned.
static bool any_learned(const Remote *r, const char *list)
{
    for (int i = 0; i < r->count; i++) {
        char word[LABEL_MAX + 4];
        snprintf(word, sizeof word, " %s ", r->buttons[i].id);
        if (strstr(list, word)) return true;
    }
    return false;
}

const char *layout_key(const Remote *r, Key key)
{
    if (key >= K_NONE) return NULL;
    if (*r->keys[key]) {
        const Button *chosen = remote_button((Remote *)r, r->keys[key]);
        if (chosen) return chosen->id;
    }
    for (int i = 0; i < 3; i++) {
        const Send *send = &SENDS[r->kind][key][i];
        if (!send->id) break;
        if (send->unless && any_learned(r, send->unless)) continue;
        if (learned(r, send->id)) return send->id;
    }
    return NULL;
}

Button *remote_button(Remote *r, const char *id)
{
    for (int i = 0; i < r->count; i++)
        if (!strcmp(r->buttons[i].id, id)) return &r->buttons[i];
    return NULL;
}

// Some bytes of the file text; not NUL-terminated.
typedef struct { const char *p; size_t len; } Span;

// 1 to 24 bytes of printable ASCII
static bool is_label(Span s)
{
    if (!s.len || s.len >= LABEL_MAX) return false;
    for (size_t i = 0; i < s.len; i++)
        if (s.p[i] < 0x20 || s.p[i] > 0x7E) return false;
    return true;
}

// A slot of the kind, or "x:" and a name a file can hold.
static bool id_valid(Kind kind, const char *id)
{
    if (strncmp(id, "x:", 2)) return find_slot(kind, id) != NULL;
    return is_label((Span){id + 2, strlen(id + 2)});
}

bool remote_set(Remote *r, const char *id, const Signal *s, int count)
{
    if (count < 1 || count > 2 || !id_valid(r->kind, id)) return false;
    for (int i = 0; i < count; i++)
        if (!s[i].n || s[i].n > SIGNAL_MAX) return false;
    Button *b = remote_button(r, id);
    if (!b) {
        if (r->count >= BUTTONS_MAX) return false;
        b = &r->buttons[r->count++];
        strcpy(b->id, id);
    }
    b->sends = 0;   // taught, it is this remote's own
    b->repeats = false;
    b->count = (uint8_t)count;
    b->next = 0;
    for (int i = 0; i < count; i++) b->signal[i] = s[i];
    return true;
}

bool remote_remove(Remote *r, const char *id)
{
    Button *b = remote_button(r, id);
    if (!b) return false;
    for (int k = 0; k < K_NONE; k++)
        if (!strcmp(r->keys[k], id)) r->keys[k][0] = 0;
    r->count--;
    memmove(b, b + 1, (size_t)(&r->buttons[r->count] - b) * sizeof *b);
    return true;
}

int button_sends(const Remote *r, const Button *b) { return b->sends ? b->sends : r->sends; }

const char *button_label(Kind kind, const char *id)
{
    if (!strncmp(id, "x:", 2)) return id + 2;
    const Slot *s = find_slot(kind, id);
    return s ? s->label : id;
}

bool remote_copy(Remote *r, const char *id, const Remote *from, int at)
{
    if (at < 0 || at >= from->count || !id_valid(r->kind, id)) return false;
    Button *b = remote_button(r, id);
    if (!b) {
        if (r->count >= BUTTONS_MAX) return false;
        b = &r->buttons[r->count++];
    }
    const Button *source = &from->buttons[at];
    const Slot *slot = find_slot(from->kind, source->id);
    bool repeats = slot ? slot->repeats : source->repeats;
    uint8_t sends = (uint8_t)button_sends(from, source);
    memmove(b, source, sizeof *b);   // it may be itself
    snprintf(b->id, sizeof b->id, "%s", id);
    b->next = 0;
    b->sends = sends;
    b->repeats = repeats && !strncmp(id, "x:", 2);
    return true;
}

bool remote_name_taken(const Remote *r, const char *name, const char *own)
{
    for (int i = 0; i < r->count; i++) {
        const char *id = r->buttons[i].id;
        if (!strncmp(id, "x:", 2) && strcmp(id, own) && !strcasecmp(id + 2, name)) return true;
    }
    for (int i = 0; i < LAYOUTS[r->kind].count; i++)
        if (!strcasecmp(LAYOUTS[r->kind].slots[i].label, name)) return true;
    return false;
}

// ---- pairs ----

static bool named_id(const char *id) { return !strncmp(id, "x:", 2); }

// The words that make two names a pair's, the + one first; a sign may also end a word.
static const char *const SIGNS[][2] = {{"up", "down"}, {"+", "-"}, {"brighter", "dimmer"}};
#define LIGHT_SIGN 3   // 1 + the last of SIGNS

// Which pair of SIGNS a name has a half of, from 1, or 0; stem: the other words. *up: the + half.
static int sign_of(const char *name, char stem[LABEL_MAX], bool *up)
{
    int sign = 0;
    size_t used = 0;
    stem[0] = 0;
    for (const char *p = name; *p;) {
        p += strspn(p, " ");
        size_t length = strcspn(p, " "), keep = length;
        for (int i = 0; !sign && length && i < LIGHT_SIGN; i++)
            for (int half = 0; !sign && half < 2; half++) {
                size_t n = strlen(SIGNS[i][half]);
                bool whole = n == length && !strncasecmp(p, SIGNS[i][half], n);
                bool ends = i == 1 && length > 1 && p[length - 1] == *SIGNS[i][half];
                if (!whole && !ends) continue;
                sign = i + 1;
                *up = !half;
                keep = whole ? 0 : length - 1;
            }
        if (keep && used + keep + 2 <= LABEL_MAX)
            used += (size_t)snprintf(stem + used, LABEL_MAX - used, "%s%.*s", used ? " " : "", (int)keep, p);
        p += length;
    }
    // Up and Down, + and - by themselves are arrows and signs, not halves of anything
    return sign && sign != LIGHT_SIGN && !*stem ? 0 : sign;
}

static Quantity quantity_of(int sign, const char *stem)
{
    static const struct { const char *word; bool whole; Quantity what; } WORDS[] = {
        {"vol", false, Q_VOLUME}, {"ch", true, Q_CHANNEL}, {"chan", false, Q_CHANNEL}, {"bass", false, Q_BASS},
        {"speed", false, Q_SPEED}, {"fan", true, Q_SPEED}, {"bright", false, Q_LIGHT}, {"light", false, Q_LIGHT}};
    if (!sign) return Q_NONE;
    if (sign == LIGHT_SIGN) return Q_LIGHT;
    for (const char *p = stem; *p; p += strcspn(p, " "), p += strspn(p, " "))
        for (size_t i = 0; i < sizeof WORDS / sizeof WORDS[0]; i++) {
            size_t n = strlen(WORDS[i].word);
            if (!strncasecmp(p, WORDS[i].word, n) && (!WORDS[i].whole || !p[n] || p[n] == ' ')) return WORDS[i].what;
        }
    return Q_OTHER;
}

Quantity pair_stem(const char *name, char stem[LABEL_MAX])
{
    bool up;
    int sign = sign_of(name, stem, &up);
    return quantity_of(sign, stem);
}

int button_pair(const Remote *r, int at, bool *up)
{
    char stem[LABEL_MAX], other[LABEL_MAX];
    int sign = sign_of(button_label(r->kind, r->buttons[at].id), stem, up);
    if (!sign) return -1;
    // the k-th + of a stem goes with its k-th -
    int before = 0, found = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < (pass ? r->count : at); i++) {
            bool its;
            if (named_id(r->buttons[i].id) != named_id(r->buttons[at].id) ||
                sign_of(button_label(r->kind, r->buttons[i].id), other, &its) != sign || strcasecmp(stem, other))
                continue;
            if (!pass) before += its == *up;
            else if (its != *up && found++ == before) return i;
        }
    return -1;
}

// Where in a label the word, or the last character, that makes it half of a pair is: from *at, *length long.
static bool sign_at(const char *label, size_t *at, size_t *length)
{
    for (const char *p = label + strspn(label, " "); *p; p += strcspn(p, " "), p += strspn(p, " ")) {
        size_t n = strcspn(p, " ");
        for (int i = 0; i < LIGHT_SIGN; i++)
            for (int half = 0; half < 2; half++) {
                size_t sign = strlen(SIGNS[i][half]);
                bool whole = sign == n && !strncasecmp(p, SIGNS[i][half], n);
                if (!whole && !(i == 1 && n > 1 && p[n - 1] == *SIGNS[i][half])) continue;
                *at = (size_t)(p - label) + (whole ? 0 : n - 1);
                *length = whole ? n : 1;
                return true;
            }
    }
    return false;
}

static bool sign_word(const char *p, size_t n)
{
    for (int i = 0; i < LIGHT_SIGN; i++)
        for (int half = 0; half < 2; half++)
            if (strlen(SIGNS[i][half]) == n && !strncasecmp(p, SIGNS[i][half], n)) return true;
    return n > 1 && (p[n - 1] == '+' || p[n - 1] == '-');
}

// The most of the first n characters of s that neither ends in a space nor cuts a word into a sign's
// ("Upstairs" to "Up"), which the halves of a pair would then be read by.
static int cut_at(const char *s, int n)
{
    for (;; n--) {
        while (n > 0 && s[n - 1] == ' ') n--;
        if (!n || !s[n] || s[n] == ' ') return n;
        int word = n;
        while (word && s[word - 1] != ' ') word--;
        if (!sign_word(s + word, (size_t)(n - word))) return n;
    }
}

// The words of name that are no sign's: put before a label, one would be read in place of the label's own.
static void unsigned_words(char out[LABEL_MAX], const char *name)
{
    size_t used = 0;
    out[0] = 0;
    for (const char *p = name; *p; p += strcspn(p, " ")) {
        p += strspn(p, " ");
        size_t n = strcspn(p, " ");
        if (n && !sign_word(p, n))
            used += (size_t)snprintf(out + used, LABEL_MAX - used, "%s%.*s", used ? " " : "", (int)n, p);
    }
}

// label without `over` of its characters, from the words beside its sign: before it, then after it. Both
// halves of a pair lose the same ones, so that they stay one.
static void shorten(char out[LABEL_MAX], const char *label, int over)
{
    size_t at, length, n = strlen(label);
    if (over <= 0 || !sign_at(label, &at, &length)) {
        int keep = (int)n - (over > 0 ? over : 0);
        snprintf(out, LABEL_MAX, "%.*s", cut_at(label, keep > 0 ? keep : 0), label);
        return;
    }
    bool attached = at && label[at - 1] != ' ';
    int front = (int)at, back = (int)(n - at - length);
    while (front && label[front - 1] == ' ') front--;
    const char *rest = label + n - back;
    while (*rest == ' ') rest++, back--;
    int cut = over < front ? over : front;
    if (cut) front = cut_at(label, front - cut);
    back = cut_at(rest, over - cut < back ? back - (over - cut) : 0);
    snprintf(out, LABEL_MAX, "%.*s%s%.*s%s%.*s", front, label, front && !attached ? " " : "", (int)length,
             label + at, back ? " " : "", back, rest);
}

// "<front> <label><end>" in the room a name has: front gives way first, then label. size: of the longer
// label of the two halves of a pair, or of the label, so that halves are cut alike.
static void compose(char out[LABEL_MAX], const char *front, const char *label, const char *end, int size)
{
    int room = LABEL_MAX - 1 - (int)strlen(end), left = room - size - 1;
    size_t at, length;
    char words[LABEL_MAX];
    if (sign_at(label, &at, &length)) {
        unsigned_words(words, front);
        front = words;
    }
    int cut = (int)strlen(front) < left ? (int)strlen(front) : left;
    cut = cut > 0 ? cut_at(front, cut) : 0;
    if (cut > 0) snprintf(out, LABEL_MAX, "%.*s %s%s", cut, front, label, end);
    else {
        char fitted[LABEL_MAX];
        shorten(fitted, label, size - room);
        snprintf(out, LABEL_MAX, "%.*s%s", room, fitted, end);
    }
}

// The name of the n-th try: the label, then behind the remote's name, then numbered from 2.
static void attempt(char out[LABEL_MAX], const Remote *from, const char *label, int size, int n)
{
    char number[16] = "";
    if (n > 1) snprintf(number, sizeof number, " %d", n);
    if (!n) snprintf(out, LABEL_MAX, "%s", label);
    else compose(out, from->name, label, number, size);
}

void copy_pair_names(const Remote *r, const Remote *from, int at, int other, bool remote_named, char a[LABEL_MAX],
                     char b[LABEL_MAX])
{
    const char *first = button_label(from->kind, from->buttons[at].id);
    const char *second = button_label(from->kind, from->buttons[other].id);
    int size = (int)(strlen(first) > strlen(second) ? strlen(first) : strlen(second));
    int n = remote_named;
    do {
        attempt(a, from, first, size, n);
        attempt(b, from, second, size, n);
        n++;
    } while (remote_name_taken(r, a, "") || remote_name_taken(r, b, "") || !strcasecmp(a, b));
}

void copy_name(const Remote *r, const Remote *from, int at, char out[LABEL_MAX])
{
    const char *label = button_label(from->kind, from->buttons[at].id);
    int size = (int)strlen(label);
    bool up;
    int other = button_pair(from, at, &up);
    if (other >= 0) {   // the other half is here behind the remote's name: so is this one
        const char *partner = button_label(from->kind, from->buttons[other].id);
        if ((int)strlen(partner) > size) size = (int)strlen(partner);
        char theirs[LABEL_MAX];
        attempt(theirs, from, partner, size, 1);
        attempt(out, from, label, size, 1);
        if (remote_name_taken(r, theirs, "") && !remote_name_taken(r, out, "")) return;
    }
    for (int n = 0;; n++) {
        attempt(out, from, label, size, n);
        if (!remote_name_taken(r, out, "")) return;
    }
}

// ---- moving ----

int named_units(const Remote *r, int unit[BUTTONS_MAX])
{
    int n = 0;
    for (int i = 0; i < r->count; i++) {
        bool up;
        if (!named_id(r->buttons[i].id)) continue;
        int other = button_pair(r, i, &up);
        if (other < 0 || other > i) unit[n++] = i;
    }
    return n;
}

bool remote_move(Remote *r, const char *id, int place)
{
    static Button spare;   // about 2 KB: not for the stack
    int unit[BUTTONS_MAX], n = named_units(r, unit), from = -1;
    bool up;
    for (int u = 0; u < n; u++) {
        int other = button_pair(r, unit[u], &up);
        if (!strcmp(r->buttons[unit[u]].id, id) || (other >= 0 && !strcmp(r->buttons[other].id, id))) from = u;
    }
    if (from < 0 || place < 0 || place >= n) return false;
    int moved = unit[from];
    for (int step = place > from ? 1 : -1; from != place; from += step) unit[from] = unit[from + step];
    unit[place] = moved;
    // the named buttons in their new order, into the places the named ones have
    int order[BUTTONS_MAX], slot[BUTTONS_MAX], count = 0, slots = 0;
    for (int u = 0; u < n; u++) {
        int other = button_pair(r, unit[u], &up);
        order[count++] = unit[u];
        if (other >= 0) order[count++] = other;
    }
    for (int i = 0; i < r->count; i++)
        if (named_id(r->buttons[i].id)) slot[slots++] = i;
    for (int k = 0; k < slots; k++) {   // one swap each, and what was there is looked up where it went
        if (order[k] == slot[k]) continue;
        spare = r->buttons[slot[k]];
        r->buttons[slot[k]] = r->buttons[order[k]];
        r->buttons[order[k]] = spare;
        for (int later = k + 1; later < slots; later++)
            if (order[later] == slot[k]) order[later] = order[k];
    }
    return true;
}

// ---- what the Dot's buttons send ----

bool remote_key(Remote *r, Key key, const char *id)
{
    if (key >= K_NONE || (*id && !remote_button(r, id))) return false;
    snprintf(r->keys[key], sizeof r->keys[key], "%s", id);
    return true;
}

bool remote_rename(Remote *r, const char *id, const char *to)
{
    Button *b = remote_button(r, id);
    if (!b || !named_id(id) || !named_id(to) || !id_valid(r->kind, to)) return false;
    char was[sizeof b->id];
    snprintf(was, sizeof was, "%s", b->id);   // id may be the button's own
    snprintf(b->id, sizeof b->id, "%s", to);
    for (int k = 0; k < K_NONE; k++)
        if (!strcmp(r->keys[k], was)) snprintf(r->keys[k], sizeof r->keys[k], "%s", b->id);
    return true;
}

// The named button with that name, whatever the case, or NULL.
static const Button *by_name(const Remote *r, const char *name)
{
    for (int i = 0; i < r->count; i++)
        if (named_id(r->buttons[i].id) && !strcasecmp(r->buttons[i].id + 2, name)) return &r->buttons[i];
    return NULL;
}

// The D-pad's own names, by Key.
static const char *const OWN[K_NONE] = {"Up", "Down", "Left", "Right", "OK", "Back"};

// Puts the first pair of that quantity on two keys, if neither has anything.
static void give_pair(Remote *r, Quantity what, Key plus, Key minus)
{
    if (*r->keys[plus] || *r->keys[minus]) return;
    for (int i = 0; i < r->count; i++) {
        char stem[LABEL_MAX];
        bool up;
        int other = button_pair(r, i, &up);
        if (other < 0 || pair_stem(button_label(r->kind, r->buttons[i].id), stem) != what) continue;
        remote_key(r, plus, r->buttons[up ? i : other].id);
        remote_key(r, minus, r->buttons[up ? other : i].id);
        return;
    }
}

void mix_keys(Remote *r)
{
    memset(r->keys, 0, sizeof r->keys);
    for (int k = 0; k < K_NONE; k++) {
        const Button *b = by_name(r, OWN[k]);
        if (b) remote_key(r, (Key)k, b->id);
    }
    give_pair(r, Q_VOLUME, K_UP, K_DOWN);
    give_pair(r, Q_CHANNEL, K_RIGHT, K_LEFT);
}

// ---- the page of named buttons ----

// An arrow, OK or Back that a key sends is pressed there, not on the screen.
static bool on_a_key(const Remote *r, const char *id)
{
    bool own = false;
    for (int k = 0; k < K_NONE; k++) own |= !strcasecmp(id + 2, OWN[k]);
    for (int k = 0; own && k < K_NONE; k++)
        if (!strcmp(r->keys[k], id)) return true;
    return false;
}

int grid_cells(const Remote *r, GridCell out[BUTTONS_MAX + 1])
{
    bool taken[2 * BUTTONS_MAX + 4][2] = {0};
    int n = 0;
    for (int i = 0; i <= r->count; i++) {
        bool add = i == r->count, up = false;
        int other = -1;
        if (!add) {
            if (!named_id(r->buttons[i].id) || on_a_key(r, r->buttons[i].id)) continue;
            other = button_pair(r, i, &up);
            if (other >= 0 && other < i) continue;   // placed with its other half
        }
        int cell = 0;
        while (taken[cell / 2][cell % 2] || (other >= 0 && taken[cell / 2 + 1][cell % 2])) cell++;
        int8_t row = (int8_t)(cell / 2), col = (int8_t)(cell % 2);
        taken[row][col] = true;
        if (other < 0) {
            out[n++] = (GridCell){(int8_t)(add ? -1 : i), row, col};
            continue;
        }
        taken[row + 1][col] = true;
        out[n++] = (GridCell){(int8_t)(up ? i : other), row, col};
        out[n++] = (GridCell){(int8_t)(up ? other : i), (int8_t)(row + 1), col};
    }
    for (int i = 1; i < n; i++) {   // reading order
        GridCell c = out[i];
        int j = i;
        for (; j && out[j - 1].row * 2 + out[j - 1].col > c.row * 2 + c.col; j--) out[j] = out[j - 1];
        out[j] = c;
    }
    return n;
}

const Signal *button_next(Button *b)
{
    const Signal *s = &b->signal[b->next];
    if (b->count == 2) b->next ^= 1;
    return s;
}

typedef struct { char *out; size_t cap, len; bool full; } Writer;

__attribute__((format(printf, 2, 3)))
static void put(Writer *w, const char *format, ...)
{
    if (w->full) return;
    va_list args;
    va_start(args, format);
    int n = vsnprintf(w->out + w->len, w->cap - w->len, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= w->cap - w->len) w->full = true;
    else w->len += (size_t)n;
}

bool tag_valid(const char *tag)
{
    size_t len = strlen(tag), bytes = (len + 1) / 3;
    if (len % 3 != 2 || (bytes != 4 && bytes != 7 && bytes != 10)) return false;
    for (size_t i = 0; i < len; i++) {
        char c = tag[i];
        if (i % 3 == 2 ? c != ':' : !((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
    }
    return bytes != 4 || strncmp(tag, "08", 2);   // phones and bank cards make those up each time
}

static int tag_at(const Remote *r, const char *tag)
{
    for (int i = 0; i < TAGS_MAX; i++)
        if (!strcmp(r->tags[i], tag)) return i;
    return -1;
}

bool remote_linked(const Remote *r, const char *tag) { return *tag && tag_at(r, tag) >= 0; }

bool remote_link(Remote *r, const char *tag)
{
    if (!tag_valid(tag)) return false;
    if (remote_linked(r, tag)) return true;
    int at = tag_at(r, "");
    if (at < 0) return false;
    snprintf(r->tags[at], sizeof r->tags[at], "%s", tag);
    return true;
}

bool remote_unlink(Remote *r, const char *tag)
{
    if (!remote_linked(r, tag)) return false;
    memset(r->tags[tag_at(r, tag)], 0, sizeof r->tags[0]);
    return true;
}

bool tag_look(TagSeen *s, const char *tag, uint32_t now_ms)
{
    // looks that stopped, as with the screen off, do not add up: misses count only in a row
    if (now_ms - s->looked_ms > TAG_GONE_MS) s->misses = 0;
    s->looked_ms = now_ms;
    if (!*tag) {
        // a single empty look says nothing: the reader misses now and then, and may not have looked for long
        if (s->misses < 2) s->misses++;
        if (s->misses == 2 && now_ms - s->seen_ms >= TAG_GONE_MS) *s->id = 0;
        return false;
    }
    bool fresh = strcmp(s->id, tag) != 0;
    snprintf(s->id, sizeof s->id, "%s", tag);
    s->seen_ms = now_ms;
    s->misses = 0;
    return fresh;
}

static const char *const KEY_NAMES[K_NONE] = {"up", "down", "left", "right", "blue", "red"};

// Whether what a file would say of r can be read back.
static bool writable(const Remote *r)
{
    if (r->kind >= KIND_COUNT || (r->sends != 1 && r->sends != 3)) return false;
    const char *end = memchr(r->name, 0, sizeof r->name);
    if (!end || !is_label((Span){r->name, (size_t)(end - r->name)})) return false;
    for (int i = 0; i < r->count; i++) {
        const Button *b = &r->buttons[i];
        if (!id_valid(r->kind, b->id) || b->count < 1 || b->count > 2) return false;
        if (b->sends && b->sends != 1 && b->sends != 3) return false;
    }
    for (int k = 0; k < K_NONE; k++)
        if (!memchr(r->keys[k], 0, sizeof r->keys[k])) return false;
    return true;
}

size_t remote_format(const Remote *r, char *out, size_t cap)
{
    if (!writable(r)) return 0;
    Writer w = {out, cap, 0, false};
    put(&w, "remote-dot 1\nkind %s\nname %s\norder %lu\nsends %d\n",
        LAYOUTS[r->kind].id, r->name, (unsigned long)r->order, r->sends);
    // only when used, so that a remote without them stays readable by version 1.0
    if (r->flip_mute) put(&w, "flip 1\n");
    for (int i = 0; i < TAGS_MAX; i++)
        if (*r->tags[i]) put(&w, "tag %s\n", r->tags[i]);
    for (int k = 0; k < K_NONE; k++)
        if (*r->keys[k] && remote_button((Remote *)r, r->keys[k])) put(&w, "key %s %s\n", KEY_NAMES[k], r->keys[k]);
    for (int i = 0; i < r->count; i++) {
        const Button *b = &r->buttons[i];
        put(&w, "button %s\n", b->id);
        // of a copied one only, so that a remote without any stays readable by version 1.0
        if (b->sends) put(&w, "sends %d%s\n", b->sends, b->repeats ? " repeat" : "");
        for (int j = 0; j < b->count; j++) {
            put(&w, "raw");
            for (int k = 0; k < b->signal[j].n; k++) put(&w, " %u", (unsigned)b->signal[j].us[k]);
            put(&w, "\n");
        }
    }
    put(&w, "end\n");
    return w.full ? 0 : w.len;
}

// Takes the next line, without its newline. false if no newline is left.
static bool next_line(Span *text, Span *line)
{
    const char *end = text->len ? memchr(text->p, '\n', text->len) : NULL;
    if (!end) return false;
    *line = (Span){text->p, (size_t)(end - text->p)};
    text->p = end + 1;
    text->len -= line->len + 1;
    return true;
}

static bool skip(Span *line, const char *prefix)
{
    size_t n = strlen(prefix);
    if (line->len < n || memcmp(line->p, prefix, n)) return false;
    line->p += n;
    line->len -= n;
    return true;
}

static bool is(Span line, const char *word) { return skip(&line, word) && !line.len; }

// The next line must start with key; value gets the rest.
static bool field(Span *text, const char *key, Span *value)
{
    return next_line(text, value) && skip(value, key);
}

// Takes a decimal number no larger than max from the front of line.
static bool number(Span *line, uint32_t max, uint32_t *out)
{
    uint32_t value = 0;
    size_t i = 0;
    for (; i < line->len && line->p[i] >= '0' && line->p[i] <= '9'; i++) {
        uint32_t digit = (uint32_t)(line->p[i] - '0');
        if (digit > max || value > (max - digit) / 10) return false;
        value = value * 10 + digit;
    }
    if (!i) return false;
    line->p += i;
    line->len -= i;
    *out = value;
    return true;
}

static bool parse_header(Remote *r, Span *text)
{
    Span value;
    if (!next_line(text, &value) || !is(value, "remote-dot 1")) return false;

    if (!field(text, "kind ", &value)) return false;
    int kind = 0;
    while (kind < KIND_COUNT && !is(value, LAYOUTS[kind].id)) kind++;
    if (kind == KIND_COUNT) return false;
    r->kind = (Kind)kind;

    if (!field(text, "name ", &value) || !is_label(value)) return false;
    memcpy(r->name, value.p, value.len);

    if (!field(text, "order ", &value) || !number(&value, UINT32_MAX, &r->order) || value.len) return false;

    uint32_t sends;
    if (!field(text, "sends ", &value) || !number(&value, 3, &sends) || value.len) return false;
    if (sends != 1 && sends != 3) return false;
    r->sends = (uint8_t)sends;
    return true;
}

// The lines a file may have before its buttons: whether it mutes face down, its tags, then its keys.
static bool parse_extras(Remote *r, Span *text)
{
    Span rest = *text, line;
    if (next_line(&rest, &line) && skip(&line, "flip ")) {
        if (!is(line, "0") && !is(line, "1")) return false;
        r->flip_mute = is(line, "1");
        *text = rest;
    }
    int n = 0;
    for (rest = *text; next_line(&rest, &line) && skip(&line, "tag "); *text = rest) {
        char tag[TAG_MAX] = {0};
        if (n == TAGS_MAX || line.len >= sizeof tag) return false;
        memcpy(tag, line.p, line.len);
        // a NUL inside the line would cut it short
        if (strlen(tag) != line.len || remote_linked(r, tag) || !remote_link(r, tag)) return false;
        n++;
    }
    for (rest = *text; next_line(&rest, &line) && skip(&line, "key "); *text = rest) {
        int k = 0;
        while (k < K_NONE && !(line.len > strlen(KEY_NAMES[k]) && !memcmp(line.p, KEY_NAMES[k], strlen(KEY_NAMES[k])) &&
                               line.p[strlen(KEY_NAMES[k])] == ' ')) k++;
        if (k == K_NONE || *r->keys[k] || !skip(&line, KEY_NAMES[k]) || !skip(&line, " ")) return false;
        // an id that a button could have: a choice of one the file turns out not to have is dropped
        char id[sizeof r->keys[k]] = {0};
        if (line.len >= sizeof id) return false;
        memcpy(id, line.p, line.len);
        if (strlen(id) != line.len || !id_valid(r->kind, id)) return false;
        memcpy(r->keys[k], id, sizeof id);
    }
    return true;
}

// Adds an empty button for a line's id, if it is one this kind of remote can have.
static Button *parse_button(Remote *r, Span id)
{
    Span name = id;
    bool known = skip(&name, "x:") && is_label(name);
    for (int i = 0; !known && i < LAYOUTS[r->kind].count; i++) known = is(id, LAYOUTS[r->kind].slots[i].id);
    if (!known || r->count >= BUTTONS_MAX) return NULL;

    Button *b = &r->buttons[r->count];
    memcpy(b->id, id.p, id.len);   // fits, and the zeroed button terminates it
    if (remote_button(r, b->id)) return NULL;
    r->count++;
    return b;
}

// " 9000 4500 560": each duration after a single space
static bool parse_raw(Signal *s, Span line)
{
    while (line.len) {
        uint32_t us;
        if (s->n >= SIGNAL_MAX || !skip(&line, " ") || !number(&line, UINT16_MAX, &us) || !us) return false;
        s->us[s->n++] = (uint16_t)us;
    }
    return s->n > 0;
}

// A copied button's line before its raw ones: "sends 1" or "sends 3", with " repeat" after it when
// holding the button repeats it.
static bool parse_sends(Button *b, Span line)
{
    uint32_t sends;
    if (!number(&line, 3, &sends) || (sends != 1 && sends != 3)) return false;
    b->sends = (uint8_t)sends;
    b->repeats = is(line, " repeat");
    return b->repeats || !line.len;
}

static bool parse(Remote *r, Span text)
{
    if (!parse_header(r, &text) || !parse_extras(r, &text)) return false;
    Button *b = NULL;
    Span line;
    while (next_line(&text, &line)) {
        if (skip(&line, "raw")) {
            if (!b || b->count >= 2 || !parse_raw(&b->signal[b->count], line)) return false;
            b->count++;
            continue;
        }
        if (b && !b->count && !b->sends && skip(&line, "sends ")) {
            if (!parse_sends(b, line)) return false;
            continue;
        }
        if (b && !b->count) return false;
        if (is(line, "end")) {
            for (int k = 0; k < K_NONE; k++)
                if (*r->keys[k] && !remote_button(r, r->keys[k])) r->keys[k][0] = 0;
            return !text.len;
        }
        if (!skip(&line, "button ") || !(b = parse_button(r, line))) return false;
    }
    return false;
}

bool remote_parse(Remote *r, const char *text, size_t len)
{
    memset(r, 0, sizeof *r);
    if (parse(r, (Span){text, len})) return true;
    memset(r, 0, sizeof *r);
    return false;
}
