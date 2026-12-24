// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define SLOTS(a) a, sizeof a / sizeof a[0]

static const Slot TV_SLOTS[] = {
    {"power", "Power", false},         {"input", "Input", false},          {"mute", "Mute", false},
    {"back", "Back", false},           {"up", "Up", true},                 {"home", "Home", false},
    {"left", "Left", true},            {"ok", "OK", false},                {"right", "Right", true},
    {"menu", "Menu", false},           {"down", "Down", true},             {"vol_up", "Volume up", true},
    {"vol_down", "Volume down", true}, {"ch_up", "Channel up", true},      {"ch_down", "Channel down", true},
};

static const Slot SOUNDBAR_SLOTS[] = {
    {"power", "Power", false},     {"input", "Input", false},         {"mute", "Mute", false},
    {"vol_up", "Volume up", true}, {"vol_down", "Volume down", true}, {"bass_up", "Bass up", true},
    {"bass_down", "Bass down", true}, {"play", "Play/Pause", false},
};

static const Slot FAN_SLOTS[] = {
    {"power", "Power", false},     {"speed_up", "Speed up", true}, {"speed_down", "Speed down", true},
    {"speed_1", "Speed 1", false}, {"speed_2", "Speed 2", false},  {"speed_3", "Speed 3", false},
    {"swing", "Swing", false},     {"timer", "Timer", false},
};

static const Slot LIGHTS_SLOTS[] = {
    {"on", "On", false},           {"off", "Off", false},      {"brighter", "Brighter", true},
    {"dimmer", "Dimmer", true},    {"warmer", "Warmer", true}, {"cooler", "Cooler", true},
};

const Layout LAYOUTS[KIND_COUNT] = {
    [TV]       = {"tv",       "TV",       SLOTS(TV_SLOTS)},
    [SOUNDBAR] = {"soundbar", "Soundbar", SLOTS(SOUNDBAR_SLOTS)},
    [FAN]      = {"fan",      "Fan",      SLOTS(FAN_SLOTS)},
    [LIGHTS]   = {"lights",   "Lights",   SLOTS(LIGHTS_SLOTS)},
    [OTHER]    = {"other",    "Other",    NULL, 0},
};

// The screen is 410 x 502 with 114 px corners. The arrow and title are above TOP, and 3 buttons of
// 96 px still fit across the glass at BOTTOM.
#define SCREEN_W 410
#define SCREEN_H 502
#define CORNER   114
#define TOP       92
#define BOTTOM   484
#define SIDE      10
#define GAP        8
#define MIN_SIZE  88
#define MAX_W    190
#define LONE_W   304   // a button with a row to itself
#define ROCKER_H 140   // volume, channel and the like
#define PAD_H    112   // about square: the cross stops short of the narrow end of the glass
#define ROW_H    104
#define AIR       24   // the most spare height put between two groups
#define ROW_MAX    3
#define GROUP_MAX  6
#define GROUP_IDS  5

// A ROW shares its width. STACK groups in one band are columns side by side, each top to bottom.
// PAD is the arrow cross.
typedef enum { ROW, STACK, PAD } Shape;
// Groups of one band are shown together; bands go down the screen.
typedef struct { uint8_t band, shape; const char *id[GROUP_IDS]; } Group;

// In priority order: the first to stay on page 1.
static const Group GROUPS[KIND_COUNT][GROUP_MAX] = {
    [TV] = {
        {0, ROW,   {"power", "input", "mute"}},
        {1, STACK, {"vol_up", "vol_down"}},
        {1, STACK, {"ch_up", "ch_down"}},
        {3, ROW,   {"back", "home"}},
        {2, PAD,   {"up", "left", "ok", "right", "down"}},
        {3, ROW,   {"menu"}},
    },
    [SOUNDBAR] = {
        {0, ROW,   {"power", "input", "mute"}},
        {1, STACK, {"vol_up", "vol_down"}},
        {1, STACK, {"bass_up", "bass_down"}},
        {2, ROW,   {"play"}},
    },
    [FAN] = {
        {0, ROW,   {"power", "swing", "timer"}},
        {1, STACK, {"speed_up", "speed_down"}},
        {2, ROW,   {"speed_1", "speed_2", "speed_3"}},
    },
    [LIGHTS] = {
        {0, ROW,   {"on", "off"}},
        {1, STACK, {"brighter", "dimmer"}},
        {2, ROW,   {"warmer", "cooler"}},
    },
};

// Where the cross puts its buttons, in thirds. The corners take the row that follows the pad.
typedef struct { const char *id; uint8_t col, row; } Cell;
static const Cell CROSS[] = {{"up", 1, 0}, {"left", 0, 1}, {"ok", 1, 1}, {"right", 2, 1}, {"down", 1, 2}};
static const Cell CORNERS[] = {{"back", 0, 0}, {"home", 2, 0}, {"menu", 0, 2}, {NULL, 2, 2}};   // NULL: More

static const Cell *cell_of(const Cell *cells, int n, const Slot *s)
{
    for (int i = 0; i < n; i++)
        if (s ? cells[i].id && !strcmp(cells[i].id, s->id) : !cells[i].id) return &cells[i];
    return NULL;
}

#define IN(cells, s) cell_of(cells, sizeof cells / sizeof cells[0], s)

// remote_button takes a Remote it may hand out for writing; this only asks.
static bool learned(const Remote *r, const char *id) { return remote_button((Remote *)r, id) != NULL; }

static const Slot *find_slot(Kind kind, const char *id)
{
    for (int i = 0; i < LAYOUTS[kind].count; i++)
        if (!strcmp(LAYOUTS[kind].slots[i].id, id)) return &LAYOUTS[kind].slots[i];
    return NULL;
}

// What one page shows in one band. A NULL item is More.
typedef struct {
    Shape shape;
    int n, rows;
    const Slot *item[PLACED_MAX];
    uint8_t col[PLACED_MAX], row[PLACED_MAX];   // STACK and PAD
    int cols;                                   // STACK
} Band;

typedef struct { int count; Band band[GROUP_MAX + 1]; } Page;

// The learned slots, where their groups have them; NULL where nothing was learned.
typedef struct { Kind kind; const Slot *slot[GROUP_MAX][GROUP_IDS]; } Learned;

// Collects the learned buttons of the groups in mask into bands, adds More, and reports whether they
// fit at the smallest size.
static bool arrange(const Learned *have, unsigned mask, bool more, Page *page)
{
    memset(page, 0, sizeof *page);
    for (int b = 0; b < GROUP_MAX; b++) {
        Band *band = &page->band[page->count];
        for (int g = 0; g < GROUP_MAX; g++) {
            const Group *group = &GROUPS[have->kind][g];
            if (!(mask >> g & 1) || group->band != b) continue;
            int in_column = 0;
            for (int i = 0; i < GROUP_IDS; i++) {
                if (!have->slot[g][i]) continue;
                band->shape = (Shape)group->shape;
                band->col[band->n] = (uint8_t)band->cols;
                band->row[band->n] = (uint8_t)in_column++;
                band->item[band->n++] = have->slot[g][i];
            }
            if (!in_column) continue;
            band->cols++;
            if (in_column > band->rows) band->rows = in_column;
        }
        if (!band->n) continue;
        if (band->shape == PAD && band->n < 2) band->shape = ROW;
        if (band->shape == ROW) band->rows = 1;
        page->count++;
    }

    Band *pad = NULL;
    for (int b = 0; b < page->count; b++) {
        Band *band = &page->band[b];
        if (band->shape == PAD) {
            pad = band;
            for (int i = 0; i < pad->n; i++) {
                const Cell *cell = IN(CROSS, pad->item[i]);
                pad->col[i] = cell->col;
                pad->row[i] = cell->row;
            }
        } else if (pad && band->shape == ROW) {
            int i = 0;
            while (i < band->n && IN(CORNERS, band->item[i])) i++;
            if (i < band->n) continue;
            for (i = 0; i < band->n; i++) {
                const Cell *cell = IN(CORNERS, band->item[i]);
                pad->item[pad->n] = band->item[i];
                pad->col[pad->n] = cell->col;
                pad->row[pad->n++] = cell->row;
            }
            memmove(band, band + 1, (size_t)(--page->count - b) * sizeof *band);
            b--;
        }
    }

    if (more) {
        Band *last = page->count ? &page->band[page->count - 1] : NULL;
        if (pad) {
            const Cell *cell = IN(CORNERS, NULL);
            pad->col[pad->n] = cell->col;
            pad->row[pad->n] = cell->row;
            pad->item[pad->n++] = NULL;
        } else if (last && last->shape == ROW && last->n < ROW_MAX) {
            last->item[last->n++] = NULL;
        } else {
            page->band[page->count++] = (Band){.shape = ROW, .n = 1, .rows = 1};
        }
    }

    // the cross closes up rows that hold nothing
    if (pad) {
        unsigned used = 0;
        for (int i = 0; i < pad->n; i++) used |= 1u << pad->row[i];
        for (int i = 0; i < pad->n; i++) pad->row[i] = (uint8_t)__builtin_popcount(used & ((1u << pad->row[i]) - 1));
        pad->rows = __builtin_popcount(used);
    }

    int rows = 0;
    for (int b = 0; b < page->count; b++) {
        if (page->band[b].shape == ROW && page->band[b].n > ROW_MAX) return false;
        rows += page->band[b].rows;
    }
    return rows * MIN_SIZE + (rows - 1) * GAP <= BOTTOM - TOP;
}

// Splits the learned slots into pages; returns how many, and the arrangement of the one asked for.
static int paginate(const Remote *r, int want, Page *page)
{
    bool any = false, extra = false;
    for (int i = 0; i < r->count; i++) {
        if (!strncmp(r->buttons[i].id, "x:", 2)) extra = true;
        else any = true;
    }
    if (!any || r->kind == OTHER) return 0;

    Learned have = {.kind = r->kind};
    for (int g = 0; g < GROUP_MAX; g++)
        for (int i = 0; i < GROUP_IDS; i++) {
            const char *id = GROUPS[r->kind][g].id[i];
            if (id && learned(r, id)) have.slot[g][i] = find_slot(r->kind, id);
        }

    unsigned all = (1u << GROUP_MAX) - 1, first = all;
    int pages = 1;
    if (!arrange(&have, all, extra, page)) {
        pages = 2;
        do first >>= 1;
        while (first && !arrange(&have, first, true, page));
    }
    if (want == 0) arrange(&have, first, extra || pages == 2, page);
    if (want == 1 && pages == 2) arrange(&have, all & ~first, extra, page);
    return pages;
}

int layout_pages(const Remote *r)
{
    Page page;
    return paginate(r, -1, &page);
}

static int least(int a, int b) { return a < b ? a : b; }
static int most(int a, int b) { return a > b ? a : b; }

// How far in from each side the glass starts at height y.
static int glass_inset(int y)
{
    int dy = y < CORNER ? CORNER - y : y > SCREEN_H - CORNER ? y - (SCREEN_H - CORNER) : 0;
    int dx = 0;   // the furthest from the arc's centre that stays on it
    while ((dx + 1) * (dx + 1) + dy * dy <= CORNER * CORNER) dx++;
    return CORNER - dx;
}

// Gives each row its height and returns the spare height left over.
static int row_heights(const Page *page, int height[GROUP_MAX + 1])
{
    int rows = 0;
    for (int b = 0; b < page->count; b++) {
        height[b] = MIN_SIZE;
        rows += page->band[b].rows;
    }
    int spare = BOTTOM - TOP - rows * MIN_SIZE - (rows - 1) * GAP;

    // rockers grow first, then the cross, then plain rows
    static const struct { Shape shape; int max; } GROW[] = {{STACK, ROCKER_H}, {PAD, PAD_H}, {ROW, ROW_H}};
    for (size_t g = 0; g < sizeof GROW / sizeof GROW[0]; g++) {
        int growing = 0;
        for (int b = 0; b < page->count; b++)
            if (page->band[b].shape == GROW[g].shape) growing += page->band[b].rows;
        if (!growing) continue;
        int add = least(spare / growing, GROW[g].max - MIN_SIZE);
        for (int b = 0; b < page->count; b++)
            if (page->band[b].shape == GROW[g].shape) height[b] += add;
        spare -= add * growing;
    }
    return spare;
}

int layout_place(const Remote *r, int want, Placed out[PLACED_MAX])
{
    Page page;
    if (want < 0 || want >= paginate(r, want, &page)) return 0;

    int height[GROUP_MAX + 1];
    int spare = row_heights(&page, height);
    int air = page.count > 1 ? least(spare / (page.count + 1), AIR) : 0;
    int y = TOP + (spare - air * (page.count - 1)) / 2;
    int n = 0;

    for (int b = 0; b < page.count; b++) {
        const Band *band = &page.band[b];
        int h = height[b], band_h = band->rows * h + (band->rows - 1) * GAP;
        bool lone_more = band->shape == ROW && band->n == 1 && !band->item[0];
        if (lone_more) y = BOTTOM - h;   // More keeps its place when it has no row to join
        int inset = most(SIDE, most(glass_inset(y), glass_inset(y + band_h)));
        int width = SCREEN_W - 2 * inset;
        int lone = least(width, LONE_W);

        unsigned used = 0;
        for (int i = 0; i < band->n; i++) used |= 1u << band->col[i];
        bool column = (band->shape == STACK && band->cols == 1) || (band->shape == PAD && used == 1u << 1);
        int cols = band->shape == ROW ? band->n : band->shape == PAD ? 3 : band->cols;
        int w = least((width - (cols - 1) * GAP) / cols, MAX_W);
        int left = (SCREEN_W - cols * w - (cols - 1) * GAP) / 2;

        for (int i = 0; i < band->n; i++) {
            Placed p = {band->item[i], 0, 0, (int16_t)w, (int16_t)h};
            int col = band->shape == ROW ? i : band->col[i];
            int py = y + (band->shape == ROW ? 0 : band->row[i] * (h + GAP));
            if (band->shape == STACK) {
                int in_column = 0;
                for (int j = 0; j < band->n; j++) in_column += band->col[j] == col;
                if (in_column == 1) {   // half a pair: one button in the middle of its column
                    p.h = (int16_t)least(band_h, ROCKER_H);
                    py = y + (band_h - p.h) / 2;
                }
            }
            p.x = (int16_t)(left + col * (w + GAP));
            if (column || (band->shape == ROW && band->n == 1)) {
                p.w = (int16_t)lone;
                p.x = (int16_t)((SCREEN_W - lone) / 2);
                if (lone_more) {   // the right half, so that it stays at the bottom right
                    p.w = (int16_t)((lone - GAP) / 2);
                    p.x = (int16_t)((SCREEN_W + lone) / 2 - p.w);
                }
            }
            p.y = (int16_t)py;
            out[n++] = p;
        }
        y += band_h + GAP + air;
    }

    // More is always the last one
    for (int i = 0; i < n - 1; i++)
        if (!out[i].slot) {
            Placed more = out[i];
            memmove(&out[i], &out[i + 1], (size_t)(n - 1 - i) * sizeof *out);
            out[n - 1] = more;
            break;
        }
    return n;
}

// What a physical key sends: first if learned; otherwise second, if none of the ids in unless is.
typedef struct { const char *first, *second, *unless; } Send;

#define ARROWS " up down left right "
#define SPEEDS " speed_up speed_down "

static const Send SENDS[KIND_COUNT][K_NONE] = {
    [TV] = {
        [K_UP] = {"up", "vol_up", ARROWS},        [K_DOWN] = {"down", "vol_down", ARROWS},
        [K_LEFT] = {"left", "ch_down", ARROWS},   [K_RIGHT] = {"right", "ch_up", ARROWS},
        [K_ACTION] = {"ok", "power", NULL},       [K_BACK] = {"back", "mute", NULL},
    },
    [SOUNDBAR] = {
        [K_UP] = {"vol_up", NULL, NULL},          [K_DOWN] = {"vol_down", NULL, NULL},
        [K_LEFT] = {"bass_down", NULL, NULL},     [K_RIGHT] = {"bass_up", NULL, NULL},
        [K_ACTION] = {"power", "play", NULL},     [K_BACK] = {"mute", "input", NULL},
    },
    [FAN] = {
        [K_UP] = {"speed_up", "speed_3", SPEEDS}, [K_DOWN] = {"speed_down", "speed_1", SPEEDS},
        [K_LEFT] = {"speed_1", NULL, NULL},       [K_RIGHT] = {"speed_3", NULL, NULL},
        [K_ACTION] = {"power", NULL, NULL},       [K_BACK] = {"swing", "timer", NULL},
    },
    [LIGHTS] = {
        [K_UP] = {"brighter", NULL, NULL},        [K_DOWN] = {"dimmer", NULL, NULL},
        [K_LEFT] = {"warmer", NULL, NULL},        [K_RIGHT] = {"cooler", NULL, NULL},
        [K_ACTION] = {"on", NULL, NULL},          [K_BACK] = {"off", NULL, NULL},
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
    const Send *send = &SENDS[r->kind][key];
    if (send->first && learned(r, send->first)) return send->first;
    if (!send->second || (send->unless && any_learned(r, send->unless))) return NULL;
    return learned(r, send->second) ? send->second : NULL;
}

Button *remote_button(Remote *r, const char *id)
{
    for (int i = 0; i < r->count; i++)
        if (!strcmp(r->buttons[i].id, id)) return &r->buttons[i];
    return NULL;
}

bool remote_set(Remote *r, const char *id, const Signal *s, int count)
{
    if (count < 1 || count > 2 || strlen(id) >= sizeof r->buttons[0].id) return false;
    Button *b = remote_button(r, id);
    if (!b) {
        if (r->count >= BUTTONS_MAX) return false;
        b = &r->buttons[r->count++];
        strcpy(b->id, id);
    }
    b->count = (uint8_t)count;
    b->next = 0;
    for (int i = 0; i < count; i++) b->signal[i] = s[i];
    return true;
}

bool remote_remove(Remote *r, const char *id)
{
    Button *b = remote_button(r, id);
    if (!b) return false;
    r->count--;
    memmove(b, b + 1, (size_t)(&r->buttons[r->count] - b) * sizeof *b);
    return true;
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

size_t remote_format(const Remote *r, char *out, size_t cap)
{
    Writer w = {out, cap, 0, false};
    put(&w, "remote-dot 1\nkind %s\nname %s\norder %lu\nsends %d\n",
        LAYOUTS[r->kind].id, r->name, (unsigned long)r->order, r->sends);
    for (int i = 0; i < r->count; i++) {
        const Button *b = &r->buttons[i];
        put(&w, "button %s\n", b->id);
        for (int j = 0; j < b->count; j++) {
            put(&w, "raw");
            for (int k = 0; k < b->signal[j].n; k++) put(&w, " %u", (unsigned)b->signal[j].us[k]);
            put(&w, "\n");
        }
    }
    put(&w, "end\n");
    return w.full ? 0 : w.len;
}

// Some bytes of the file text; not NUL-terminated.
typedef struct { const char *p; size_t len; } Span;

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
        if (value > (max - digit) / 10) return false;
        value = value * 10 + digit;
    }
    if (!i) return false;
    line->p += i;
    line->len -= i;
    *out = value;
    return true;
}

// 1 to 24 bytes of printable ASCII
static bool is_label(Span s)
{
    if (!s.len || s.len >= LABEL_MAX) return false;
    for (size_t i = 0; i < s.len; i++)
        if (s.p[i] < 0x20 || s.p[i] > 0x7E) return false;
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

static bool parse(Remote *r, Span text)
{
    if (!parse_header(r, &text)) return false;
    Button *b = NULL;
    Span line;
    while (next_line(&text, &line)) {
        if (skip(&line, "raw")) {
            if (!b || b->count >= 2 || !parse_raw(&b->signal[b->count], line)) return false;
            b->count++;
            continue;
        }
        if (b && !b->count) return false;
        if (is(line, "end")) return !text.len;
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
