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
#define ON_DONE (-1)
#define NOWHERE (-2)

// A remote of the library, and on the list of its buttons one of them.
typedef struct { uint8_t remote, button; } Choice;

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

static int ticked(Choice c)
{
    for (int i = 0; i < p.count; i++)
        if (p.chosen[i].remote == c.remote && p.chosen[i].button == c.button) return i;
    return -1;
}

// ---- screens ----

static void title(const char *s, int width)
{
    lv_point_t size;
    lv_text_get_size(&size, s, &kui_font_name, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_t *o;
    int height = name_text(lv_screen_active(), s, size.x > width ? &kui_font_button : &kui_font_name, width, 1, &o);
    lv_obj_set_style_text_color(o, lv_color_hex(skin->text), 0);
    lv_obj_set_pos(o, 164, ARROW_Y - height / 2);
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

// The buttons of one remote, from y down. Returns where they end.
static int button_tiles(int remote, int y, int *rows)
{
    const Remote *r = screen_library()->items[remote];
    uint8_t at[BUTTONS_MAX];
    int n = buttons_of(r, at);
    for (int i = 0; i < n; i++) {
        int cell = p.cells++;
        p.cell[cell] = (Choice){(uint8_t)remote, at[i]};
        p.row[cell] = (uint16_t)(*rows + i / 2);
        int number = ticked(p.cell[cell]);
        lv_obj_t *o = tile(cell, number < 0 ? LOOK_KEY : LOOK_SOLID, i % 2 * (TILE_W + GAP),
                           y + i / 2 * (TILE_H + GAP), TILE_W, TILE_H);
        name_on(o, button_label(r->kind, r->buttons[at[i]].id), TILE_W, p.many ? MARK + 10 : 0);
        if (!p.many) continue;
        // an empty circle to begin with, so that nothing moves when it is ticked
        lv_obj_t *mark = box(o, 10, (TILE_H - MARK) / 2, MARK, MARK);
        fill(mark, number < 0 ? skin->bg : skin->accent, LV_RADIUS_CIRCLE);
        if (number < 0) continue;
        char digits[12];
        snprintf(digits, sizeof digits, "%d", number + 1);
        lv_obj_t *label = text(mark, digits, &kui_font_button, LV_SIZE_CONTENT);
        lv_obj_set_style_text_color(label, lv_color_hex(skin->bg), 0);
        lv_obj_center(label);
    }
    *rows += (n + 1) / 2;
    return y + (n + 1) / 2 * (TILE_H + GAP);
}

// Every remote's buttons under its name. The column's children are remembered to scroll to.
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
        y = button_tiles(i, y + HEADING, &rows) + 4;
    }
}

// Shows the cursor's tile, and the heading over it when it is in the first row under one.
static void follow(void)
{
    if (!p.follow || p.cursor < 0) return;
    int seen = -1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(p.column); i++) {
        lv_obj_t *o = lv_obj_get_child(p.column, (int32_t)i);
        if (!lv_obj_is_clickable(o) || ++seen != p.cursor) continue;
        // the heading is just before the first two
        for (int back = 1; back <= 2 && back <= (int)i; back++) {
            lv_obj_t *before = lv_obj_get_child(p.column, (int32_t)i - back);
            if (lv_obj_is_clickable(before)) continue;
            lv_obj_scroll_to_view(before, LV_ANIM_OFF);
            break;
        }
        lv_obj_scroll_to_view(o, LV_ANIM_OFF);
        break;
    }
}

void pick_build(void)
{
    screen_arrow(PICK_BACK);
    if (p.many) {
        char count[24];
        if (p.full) snprintf(count, sizeof count, "%d is the limit", BUTTONS_MAX);
        else if (p.count) snprintf(count, sizeof count, "%d chosen", p.count);
        else snprintf(count, sizeof count, "Tick buttons");
        title(count, 168);
        if (p.count) {
            lv_obj_t *done = screen_pill(PICK_FINISH, "Done", true);
            lv_obj_set_state(done, LV_STATE_CHECKED, p.cursor == ON_DONE);
        }
    } else title(p.source < 0 ? "Copy from" : screen_library()->items[p.source]->name, 260);

    p.column = screen_list(COLUMN, 2 * TILE_W + GAP);
    p.cells = 0;
    int rows = 0;
    if (p.many) tick_list();
    else if (p.source < 0) remote_tiles();
    else button_tiles(p.source, 0, &rows);
    lv_obj_update_layout(p.column);
    lv_obj_scroll_to_y(p.column, p.y, LV_ANIM_OFF);
    follow();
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
    int at = ticked(c);
    p.full = at < 0 && p.count == BUTTONS_MAX;
    if (at >= 0) {
        p.count--;
        memmove(&p.chosen[at], &p.chosen[at + 1], (size_t)(p.count - at) * sizeof p.chosen[0]);
    } else if (!p.full) p.chosen[p.count++] = c;
    return again();
}

Pick pick_tap(int what)
{
    if (p.column) p.y = lv_obj_get_scroll_y(p.column);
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
    p.follow = true;
    return again();
}
