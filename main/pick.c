// SPDX-License-Identifier: GPL-3.0-or-later
// Three screens of the same make: tiles two to a row, moved through as they look. One button is chosen
// by its remote and then itself; several are ticked in one list, under their remotes' names.
#include "pick.h"
#include "faces.h"
#include "teach.h"
#include <stdio.h>

#define CELLS   (REMOTES_MAX * BUTTONS_MAX)
#define TILE_W  205
#define TILE_H  96
#define GAP     8
#define COLUMN  42                  // where the column of tiles starts
#define SHOWN   318                 // and how high it is
#define HEADING 36
#define MARK    36                  // the circle a ticked tile has its number in
#define ROW     (TILE_H + GAP)
#define AHEAD   (2 * ROW)           // how far past what shows the ticks' tiles are made
#define POOL    24                  // more tiles than that stretch ever holds
#define ON_DONE (-1)
#define NOWHERE (-2)

// A remote of the library, and on the list of its buttons one of them.
typedef struct { uint8_t remote, button; } Choice;

// One of the tiles the list of ticks is shown with, and what it shows.
typedef struct {
    lv_obj_t *tile, *name, *mark, *number;
    int cell, ticked;              // cell -1: not in use
    bool chosen;
} Made;

static struct {
    const Remote *except;
    bool many, full;               // full: one more was tried
    int source;                    // one: the remote whose buttons are listed, -1 while it is being chosen
    Choice cell[CELLS], chosen[BUTTONS_MAX];
    uint16_t row[CELLS];           // where each cell is, to move through them; a row holds two
    int cells, count;
    int cursor;                    // a cell, ON_DONE, or NOWHERE until the D-pad is used
    bool follow;                   // the D-pad moved: scroll to it
    int y;                         // how far the list is scrolled
    lv_obj_t *column;
    // the list of ticks only: it can hold hundreds, so only the tiles near what shows are made, and a tick
    // or a step of the D-pad changes them where they are
    int32_t top[CELLS];            // where each cell is in the column
    Made slot[POOL];
    lv_obj_t *title, *done;
} p;

static bool offered(int i)
{
    const Remote *r = screen_library()->items[i];
    return r != p.except && r->count;
}

bool pick_any(const Remote *except)
{
    for (int i = 0; i < screen_library()->count; i++)
        if (screen_library()->items[i] != except && screen_library()->items[i]->count) return true;
    return false;
}

void pick_start(const Remote *except, bool many)
{
    p.except = except;
    p.many = many;
    p.full = p.follow = false;
    p.source = -1;
    p.count = p.y = 0;
    p.cursor = many ? NOWHERE : 0;
    p.column = NULL;
}

int pick_count(void) { return p.count; }

const Remote *pick_chosen(int i, int *at)
{
    *at = p.chosen[i].button;
    return screen_library()->items[p.chosen[i].remote];
}

// The buttons of a remote as its pages have them: the layout's in its own order, then the named ones.
static int buttons_of(const Remote *r, uint8_t out[BUTTONS_MAX])
{
    int n = 0;
    for (int i = 0; i < LAYOUTS[r->kind].count; i++)
        for (int at = 0; at < r->count; at++)
            if (is(r->buttons[at].id, LAYOUTS[r->kind].slots[i].id)) out[n++] = (uint8_t)at;
    for (int at = 0; at < r->count; at++)
        if (!strncmp(r->buttons[at].id, "x:", 2)) out[n++] = (uint8_t)at;
    return n;
}

// The other half of c's pair, which is ticked with it, or -1.
static int partner(Choice c)
{
    bool up;
    return button_pair(screen_library()->items[c.remote], c.button, &up);
}

// What the list of ticks has a tile for: every button, a pair once. Returns how many.
static int tiles_of(const Remote *r, uint8_t out[BUTTONS_MAX])
{
    int n = buttons_of(r, out), kept = 0;
    for (int i = 0; i < n; i++) {
        bool up, shown = false;
        int other = button_pair(r, out[i], &up);
        for (int j = 0; j < kept; j++) shown |= out[j] == other;
        if (!shown) out[kept++] = out[i];
    }
    return kept;
}

static int ticked(Choice c)
{
    for (int i = 0; i < p.count; i++)
        if (p.chosen[i].remote == c.remote && p.chosen[i].button == c.button) return i;
    return -1;
}

// ---- screens ----

static void set_title(const char *s, int width)
{
    lv_point_t size;
    lv_text_get_size(&size, s, &kui_font_name, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const lv_font_t *font = size.x > width ? &kui_font_button : &kui_font_name;
    int height = lv_font_get_line_height(font);
    lv_obj_set_style_text_font(p.title, font, 0);
    lv_obj_set_size(p.title, width, height);
    lv_obj_set_pos(p.title, 164, ARROW_Y - height / 2);
    lv_label_set_text(p.title, s);
}

static void title(const char *s, int width)
{
    p.title = text(lv_screen_active(), "", &kui_font_name, width);
    lv_label_set_long_mode(p.title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_color(p.title, lv_color_hex(skin->text), 0);
    set_title(s, width);
}

static lv_obj_t *tile(int cell, Look look, int x, int y, int w, int h)
{
    lv_obj_t *o = screen_item(p.column, cell, look, x, y, w, h);
    choosable(o);
    lv_obj_set_state(o, LV_STATE_CHECKED, cell == p.cursor);
    return o;
}

// A name in one or two lines, in the middle of what is left of the tile beside `taken`.
static void name_on(lv_obj_t *o, const char *name, int width, int taken)
{
    lv_obj_t *label;
    name_text(o, name, &kui_font_button, width - taken - 16, 2, &label);
    lv_obj_align(label, LV_ALIGN_CENTER, taken / 2, 0);
}

// The remotes to copy from, larger when there are few.
static void remote_tiles(void)
{
    const Library *lib = screen_library();
    int n = 0;
    for (int i = 0; i < lib->count; i++) n += offered(i);
    int high = n <= 2 ? 200 : n <= 4 ? 155 : TILE_H, top = n <= 2 ? (SHOWN - high) / 2 : 0;
    for (int i = 0; i < lib->count; i++) {
        if (!offered(i)) continue;
        int at = p.cells++;
        p.cell[at] = (Choice){(uint8_t)i, 0};
        p.row[at] = (uint16_t)(at / 2);
        int wide = n == 1 ? 2 * TILE_W + GAP : TILE_W;   // the only one has the row
        name_on(tile(at, LOOK_KEY, at % 2 * (TILE_W + GAP), top + at / 2 * (high + GAP), wide, high), lib->items[i]->name,
                wide, 0);
    }
}

// The buttons of the one remote being copied from.
static void button_tiles(int remote)
{
    const Remote *r = screen_library()->items[remote];
    uint8_t at[BUTTONS_MAX];
    int n = buttons_of(r, at);
    for (int i = 0; i < n; i++) {
        int cell = p.cells++;
        p.cell[cell] = (Choice){(uint8_t)remote, at[i]};
        p.row[cell] = (uint16_t)(i / 2);
        lv_obj_t *o = tile(cell, LOOK_KEY, i % 2 * (TILE_W + GAP), i / 2 * ROW, TILE_W, TILE_H);
        name_on(o, button_label(r->kind, r->buttons[at[i]].id), TILE_W, 0);
    }
}

// ---- the list of ticks ----

static int column_of(int cell) { return cell && p.row[cell - 1] == p.row[cell]; }

// Whether the cell is in the first row under its remote's name.
static bool under_name(int cell)
{
    int first = cell - column_of(cell);
    return !first || p.cell[first - 1].remote != p.cell[first].remote;
}

// Puts a slot's tile where the cell is, with what it says now.
static void fill_slot(Made *s, int cell)
{
    int number = ticked(p.cell[cell]);
    bool chosen = cell == p.cursor;
    if (s->cell == cell && s->ticked == number && s->chosen == chosen) return;
    if (s->cell != cell) {
        const Remote *r = screen_library()->items[p.cell[cell].remote];
        char both[LABEL_MAX + 4];
        const char *name = button_label(r->kind, r->buttons[p.cell[cell].button].id);
        if (partner(p.cell[cell]) >= 0) {
            pair_label(r, p.cell[cell].button, both);
            name = both;
        }
        lv_point_t size;
        int width = lv_obj_get_style_width(s->name, 0), most = 2 * lv_font_get_line_height(&kui_font_button);
        lv_text_get_size(&size, name, &kui_font_button, 0, 0, width, LV_TEXT_FLAG_NONE);
        lv_obj_set_height(s->name, size.y < most ? size.y : most);
        lv_label_set_text(s->name, name);
        lv_obj_set_pos(s->tile, column_of(cell) * (TILE_W + GAP), p.top[cell]);
        lv_obj_set_hidden(s->tile, false);
    }
    s->cell = cell;
    s->ticked = number;
    s->chosen = chosen;
    lv_obj_set_style_bg_color(s->tile, lv_color_hex(number < 0 ? skin->key : skin->tint), 0);
    lv_obj_set_style_text_color(s->tile, lv_color_hex(number < 0 ? skin->text : skin->tint_text), 0);
    lv_obj_set_state(s->tile, LV_STATE_CHECKED, chosen);
    // an empty circle to begin with, so that nothing moves when it is ticked
    lv_obj_set_style_bg_color(s->mark, lv_color_hex(number < 0 ? skin->bg : skin->accent), 0);
    char digits[12] = "";
    if (number >= 0) {   // its place among the ticked tiles, where a pair is one
        int place = 1;
        for (int i = 0; i < number; i++)
            place += !(i && p.chosen[i - 1].remote == p.chosen[i].remote && partner(p.chosen[i - 1]) == p.chosen[i].button);
        snprintf(digits, sizeof digits, "%d", place);
    }
    lv_label_set_text(s->number, digits);
}

// Gives the slots the cells on and near what shows. A cell keeps its slot while it stays there.
static void show_window(void)
{
    int from = lv_obj_get_scroll_y(p.column) - AHEAD, to = lv_obj_get_scroll_y(p.column) + SHOWN + AHEAD;
    int first = 0;
    while (first < p.cells && p.top[first] + TILE_H <= from) first++;
    int end = first;
    while (end < p.cells && end - first < POOL && p.top[end] < to) end++;
    for (int cell = first; cell < end; cell++) fill_slot(&p.slot[cell % POOL], cell);
    for (int i = 0; i < POOL; i++) {
        Made *s = &p.slot[i];
        if (s->cell >= first && s->cell < end) continue;
        s->cell = -1;
        lv_obj_set_hidden(s->tile, true);
    }
}

static void scrolled(lv_event_t *e)
{
    (void)e;
    p.y = lv_obj_get_scroll_y(p.column);
    show_window();
}

// The count in the bar, and Done once there is something to be done with.
static void show_count(void)
{
    char count[24];
    if (p.full) snprintf(count, sizeof count, "%d is the limit", BUTTONS_MAX);
    else if (p.count) snprintf(count, sizeof count, "%d chosen", p.count);
    else snprintf(count, sizeof count, "Tick buttons");
    set_title(count, 168);
    lv_obj_set_hidden(p.done, !p.count);
    lv_obj_set_state(p.done, LV_STATE_CHECKED, p.cursor == ON_DONE);
}

// Every remote's name, and where its buttons go under it.
static void tick_list(void)
{
    const Library *lib = screen_library();
    int y = 0, rows = 0;
    for (int i = 0; i < lib->count; i++) {
        if (!offered(i)) continue;
        lv_obj_t *name = text(p.column, lib->items[i]->name, &kui_font_button, 2 * TILE_W);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_set_style_text_color(name, lv_color_hex(skin->muted), 0);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(name, lv_font_get_line_height(&kui_font_button));
        lv_obj_set_pos(name, 4, y);
        y += HEADING;
        uint8_t at[BUTTONS_MAX];
        int n = tiles_of(lib->items[i], at);
        for (int j = 0; j < n; j++) {
            int cell = p.cells++;
            p.cell[cell] = (Choice){(uint8_t)i, at[j]};
            p.row[cell] = (uint16_t)(rows + j / 2);
            p.top[cell] = y + j / 2 * ROW;
        }
        rows += (n + 1) / 2;
        y += (n + 1) / 2 * ROW + 4;
    }
    box(p.column, 0, y - 1, 1, 1);   // so that the list scrolls as far as if every tile were there
    for (int i = 0; i < POOL; i++) {
        Made *s = &p.slot[i];
        s->tile = tile(i, LOOK_KEY, 0, 0, TILE_W, TILE_H);
        s->cell = -1;
        s->name = text(s->tile, "", &kui_font_button, TILE_W - MARK - 10 - 16);
        lv_label_set_long_mode(s->name, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(s->name, LV_ALIGN_CENTER, (MARK + 10) / 2, 0);
        s->mark = box(s->tile, 10, (TILE_H - MARK) / 2, MARK, MARK);
        fill(s->mark, skin->bg, LV_RADIUS_CIRCLE);
        s->number = text(s->mark, "", &kui_font_button, LV_SIZE_CONTENT);
        lv_obj_set_style_text_color(s->number, lv_color_hex(skin->bg), 0);
        lv_obj_center(s->number);
        lv_obj_set_hidden(s->tile, true);
    }
    lv_obj_add_event_cb(p.column, scrolled, LV_EVENT_SCROLL, NULL);
}

// Scrolls no further than it takes to show the cell, and the name over it when it is in the first row.
static void scroll_to(int cell)
{
    int y = lv_obj_get_scroll_y(p.column), from = p.top[cell] - (under_name(cell) ? HEADING : 0);
    if (from < y) y = from;
    else if (p.top[cell] + TILE_H > y + SHOWN) y = p.top[cell] + TILE_H - SHOWN;
    lv_obj_scroll_to_y(p.column, y, LV_ANIM_OFF);
}

// Shows the cursor's tile among a remote's buttons, or the remotes.
static void follow(void)
{
    if (!p.follow || p.cursor < 0) return;
    int seen = -1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(p.column); i++) {
        lv_obj_t *o = lv_obj_get_child(p.column, (int32_t)i);
        if (!lv_obj_is_clickable(o) || ++seen != p.cursor) continue;
        lv_obj_scroll_to_view(o, LV_ANIM_OFF);
        break;
    }
}

lv_obj_t *pick_show(int cell)
{
    if (cell < 0 || cell >= p.cells) return NULL;
    if (p.many) {
        scroll_to(cell);
        show_window();
        return p.slot[cell % POOL].tile;
    }
    int seen = -1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(p.column); i++) {
        lv_obj_t *o = lv_obj_get_child(p.column, (int32_t)i);
        if (!lv_obj_is_clickable(o) || ++seen != cell) continue;
        lv_obj_scroll_to_view(o, LV_ANIM_OFF);
        return o;
    }
    return NULL;
}

void pick_build(void)
{
    screen_arrow(PICK_BACK);
    if (p.many) {
        title("", 168);
        p.done = screen_pill(PICK_FINISH, "Done", true);
    } else title(p.source < 0 ? "Copy from" : screen_library()->items[p.source]->name, 260);

    p.column = screen_list(COLUMN, 2 * TILE_W + GAP);
    p.cells = 0;
    int y = p.y;   // the list of ticks notes where it is scrolled as it is built
    if (p.many) tick_list();
    else if (p.source < 0) remote_tiles();
    else button_tiles(p.source);
    lv_obj_update_layout(p.column);
    lv_obj_scroll_to_y(p.column, y, LV_ANIM_OFF);
    if (p.many) {
        show_window();
        show_count();
    } else follow();
    p.follow = false;
}

// ---- input ----

static Pick again(void)
{
    screen_changed();
    return PICK_GOES_ON;
}

static Pick choose(int what)
{
    if (what == PICK_FINISH) return p.count ? PICK_DONE : PICK_GOES_ON;
    if (what == PICK_BACK) {
        if (p.many || p.source < 0) return PICK_CANCEL;
        p.cursor = 0;
        for (int i = 0, at = 0; i < screen_library()->count; i++) {
            if (!offered(i)) continue;
            if (i == p.source) p.cursor = at;
            at++;
        }
        p.source = -1;
        p.y = 0;
        p.follow = true;
        return again();
    }
    if (what < 0 || what >= p.cells) return PICK_GOES_ON;
    Choice c = p.cell[what];
    if (!p.many && p.source < 0) {
        p.source = c.remote;
        p.cursor = p.y = 0;
        return again();
    }
    if (!p.many) {
        p.chosen[0] = c;
        p.count = 1;
        p.cursor = what;   // back here if it could not be saved
        return PICK_DONE;
    }
    int at = ticked(c), other = partner(c), buttons = other < 0 ? 1 : 2;   // a pair's halves stay together
    p.full = at < 0 && p.count + buttons > BUTTONS_MAX;
    if (at >= 0) {
        p.count -= buttons;
        memmove(&p.chosen[at], &p.chosen[at + buttons], (size_t)(p.count - at) * sizeof p.chosen[0]);
    } else if (!p.full) {
        p.chosen[p.count++] = c;
        if (other >= 0) p.chosen[p.count++] = (Choice){c.remote, (uint8_t)other};
    }
    show_window();
    show_count();
    return PICK_GOES_ON;
}

Pick pick_tap(int what)
{
    if (p.column) p.y = lv_obj_get_scroll_y(p.column);
    if (p.many && what >= 0) what = what < POOL ? p.slot[what].cell : -1;   // a tile of the pool: what it shows
    return choose(what);
}

// The cell in the row above or below, in the same column if it has one there; -1 when there is none.
static int in_row(int row, int column)
{
    int found = -1;
    for (int i = 0, at = 0; i < p.cells; i++) {
        at = i && p.row[i] == p.row[i - 1] ? at + 1 : 0;
        if (p.row[i] == row && at <= column) found = i;
    }
    return found;
}

Pick pick_key(Key key)
{
    if (key == K_BACK) return pick_tap(PICK_BACK);
    if (p.column) p.y = lv_obj_get_scroll_y(p.column);
    int at = p.cursor, next = at;
    if (at == NOWHERE) next = 0;
    else if (key == K_ACTION) return choose(at == ON_DONE ? PICK_FINISH : at);
    else if (at == ON_DONE) next = key == K_DOWN || key == K_LEFT ? 0 : ON_DONE;
    else {
        int row = p.row[at], column = at && p.row[at - 1] == row;
        if (key == K_LEFT && column) next = at - 1;
        else if (key == K_RIGHT && at + 1 < p.cells && p.row[at + 1] == row) next = at + 1;
        else if (key == K_UP && row) next = in_row(row - 1, column);
        else if (key == K_UP && p.many && p.count) next = ON_DONE;
        else if (key == K_DOWN && in_row(row + 1, column) >= 0) next = in_row(row + 1, column);
    }
    if (next == at) return PICK_GOES_ON;
    p.cursor = next;
    if (p.many) {
        if (next >= 0) scroll_to(next);
        show_window();
        show_count();
        return PICK_GOES_ON;
    }
    p.follow = true;
    return again();
}
