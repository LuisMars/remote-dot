// SPDX-License-Identifier: GPL-3.0-or-later
// Home, the remote screens and sending.
#include "app.h"
#include "edit.h"
#include "faces.h"
#include "teach.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HOLD_MS     150
#define SWIPE_PX    60
#define STILL_PX    24   // a finger that moved further is swiping, not holding
#define EDGE_X      490  // thumbs on the D-pad brush the glass from here on
#define MESSAGE_MS  2500
#define GETTING_MS  8000   // longer than the SDK holds a send for the link
#define FLASH_MS    150
#define TITLE_END   422  // the right end of a title with no legend beside it
#define LEGEND_END  428
#define LIST_Y      (BAR_H + 8)
#define LIST_END    386  // where a list stops, so that its last row is clear of the curve
#define LEGEND_GAP  12
#define LEGEND_WORD 92    // the most a name in the legend takes
#define TITLE_LEAST 88    // the name in the bar is never narrower: it is touched
#define STACK_END   408   // and of the legend with one word above the other, which reaches higher
#define WAIT_MS     1000   // a press that waited longer for a sync is forgotten
#define CANCEL_MS   1200   // or for a listen to stop, which takes up to a second
#define UNMUTE_MS   3000   // turned back while a job runs, the second Mute waits no longer than this
#define ITEMS       (REMOTES_MAX * BUTTONS_MAX + 8)   // the list a mix is ticked in
#define ASKED_MAX   32   // new tags remembered as asked about
#define TAG_KEEP_MS 5000   // a tag that had to wait longer than this is forgotten
#define TITLE_X     (ARROW_X + 52)   // right after the arrow's target

typedef enum { DO_SEND, DO_MORE, DO_HOME, DO_OPEN, DO_ADD, DO_LEARN, DO_RESTORE, DO_EDIT, DO_NEW_BUTTON,
               DO_PAGE, DO_SKINS, DO_SKIN } Action;

// What a button on screen does. arg: a button of the remote, a remote of the library, or for teach.c and edit.c.
typedef struct { lv_obj_t *obj; Action action; int arg; bool repeats; const char *id; } Item;

static struct {
    Library library;
    StoreResult store;
    bool loaded, home, dirty, want_sync;
    const char *restore_trouble;   // why the last restore did not work, or NULL
    bool skins, skin_unsaved;   // on the skin page; the choice is still to be stored
    int index, page, selected, cell, busy;   // the D-pad's tile on Home (-1: none) and button in a grid; busy: a job or -1
    Item items[ITEMS];
    int count;
    lv_obj_t *title, *legend, *message;
    uint32_t message_until, idle_at;
    const char *message_says;
    bool getting;                  // the message is that of a press waiting for the infrared link
    struct {   // the finger
        bool down, dead, left, swiped, used;
        int x, y, item;
        uint32_t at;
        lv_obj_t *obj;
    } touch;
    struct {   // the signal being sent, and whether it is to be sent again
        Remote *remote;
        const Signal *signal;
        int sends;
        bool held, again, sent;
        Key key;   // K_NONE: held by the finger
        uint32_t at;
    } send;
    struct {   // a press made while a sync runs, to be sent when it answers
        bool on, held;
        Item item;
        Key key;
        uint32_t at, since;   // when it was accepted, and when the finger or key went down
    } waiting;
    struct {   // muted by being laid face down
        Remote *remote;     // to be unmuted when turned back, or NULL
        bool sending;       // the send that mutes is out
        uint32_t unmute_by; // turned back, and the send that unmutes is due
    } flip;
    struct {
        char due[TAG_MAX];                // one that came near, to be acted on; "" for none
        uint32_t at;                      // when it came
        char asked[ASKED_MAX][TAG_MAX];   // new ones asked about, so that none is asked twice
        int asks;
    } tag;
    Key lit_key;   // lit: a button lit for a key, or for a press that waits
    lv_obj_t *lit;
} ui;

static Remote *current(void) { return ui.library.items[ui.index]; }

// ---- jobs and feedback ----

static void start(Job job)
{
    ui.busy = (int)job.kind;
    submit(job);
}

static void sync(void)
{
    if (!ui.want_sync || ui.busy >= 0) return;
    ui.want_sync = false;
    start((Job){.kind = JOB_SYNC, .library = &ui.library});
}

static uint32_t deadline(uint32_t ms) { uint32_t t = lv_tick_get() + ms; return t ? t : 1; }
static bool passed(uint32_t at) { return at && (int32_t)(lv_tick_get() - at) >= 0; }

static void message(const char *says, uint32_t ms);

// Stores the chosen skin once the worker is free. A choice that cannot be stored still applies.
static void keep_skin(void)
{
    if (!ui.skin_unsaved || ui.busy >= 0) return;
    ui.skin_unsaved = false;
    start((Job){.kind = JOB_SETTING, .skin = (int)(skin - SKINS)});
}

void ui_skin(int index)
{
    skin_use(index);
    ui.skin_unsaved = true;
    ui.dirty = true;
    keep_skin();
}

static void send_now(void)
{
    ui.send.again = false;
    start((Job){.kind = JOB_SEND, .remote = ui.send.remote, .signal = ui.send.signal, .sends = ui.send.sends});
}

// One press: the same signal for as long as it is held.
static void send_press(const Item *item, Key key, bool held, uint32_t at)
{
    Button *b = &current()->buttons[item->arg];
    // muted by hand: turning the Dot back must not undo it
    if (current() == ui.flip.remote && !strcmp(b->id, "mute")) ui.flip.remote = NULL;
    ui.send.remote = current();
    ui.send.signal = button_next(b);
    ui.send.sends = button_sends(current(), b);
    ui.send.held = held && item->repeats;
    ui.send.sent = false;
    ui.send.key = key;
    ui.send.at = at;
    send_now();
    // the link is still coming up: the send waits for it, for some seconds after the app has opened
    if (!ir_ready()) {
        message("Getting ready...", GETTING_MS);
        ui.getting = true;
    }
}

// Input is dropped while this is true: nothing may fire late, or change what a job reads.
static bool blocked(void)
{
    return ui.send.held || (ui.waiting.on && ui.waiting.held) || ui.busy == JOB_SEND || ui.busy == JOB_LOAD ||
           ui.busy == JOB_RESTORE || ui.busy == JOB_SAVE || ui.busy == JOB_DELETE;
}

static void unlight(void)
{
    if (ui.lit) lv_obj_set_state(ui.lit, LV_STATE_PRESSED, false);
    ui.lit = NULL;
}

static void light(lv_obj_t *o, Key key)
{
    unlight();
    ui.lit = o;
    ui.lit_key = key;
    if (o) lv_obj_set_state(o, LV_STATE_PRESSED, true);
}

// ---- widgets ----

static void touched(lv_event_t *e);

static void listen_to(lv_obj_t *o, int item)
{
    static const lv_event_code_t codes[] = {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED,
                                            LV_EVENT_PRESS_LOST};
    for (int i = 0; i < 4; i++) lv_obj_add_event_cb(o, touched, codes[i], (void *)(intptr_t)item);
}

static lv_obj_t *button(lv_obj_t *parent, Action action, int arg, Look look, int x, int y, int w, int h)
{
    // Solid buttons: the tone says how much a key is used. Pressed, it takes the text's colour.
    const struct { uint32_t bg, fg, pressed, pressed_fg; } LOOKS[] = {
        [LOOK_KEY] = {skin->key, skin->text, skin->text, skin->bg},
        [LOOK_SOLID] = {skin->tint, skin->tint_text, skin->text, skin->bg},
        [LOOK_QUIET] = {skin->quiet, skin->muted, skin->text, skin->bg},
        [LOOK_CLEAR] = {skin->bg, skin->text, skin->text, skin->bg},
        [LOOK_BLUE] = {skin->blue, skin->mark_text, skin->blue_pushed, skin->mark_pushed_text},
        [LOOK_RED] = {skin->red, skin->mark_text, skin->red_pushed, skin->mark_pushed_text},
        [LOOK_ACTION] = {skin->accent, skin->bg, skin->text, skin->bg},
        [LOOK_SECOND] = {skin->second, skin->text, skin->red_pushed, skin->mark_pushed_text},
    };
    assert(ui.count < ITEMS);
    lv_obj_t *o = lv_button_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_state_trickle(o, true);   // so that icons turn dark with their button
    fill(o, LOOKS[look].bg, PLACED_RADIUS);
    if (look == LOOK_CLEAR) lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(LOOKS[look].pressed), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_text_color(o, lv_color_hex(LOOKS[look].fg), 0);
    lv_obj_set_style_text_color(o, lv_color_hex(LOOKS[look].pressed_fg), LV_STATE_PRESSED);
    give(o);
    listen_to(o, ui.count);
    ui.items[ui.count++] = (Item){.obj = o, .action = action, .arg = arg};
    return o;
}

// ---- screens ----

static bool named(const Remote *r)
{
    for (int i = 0; i < r->count; i++)
        if (!strncmp(r->buttons[i].id, "x:", 2)) return true;
    return false;
}

// Pages before the named buttons. A TV taught only what the keys send still has one, which says so.
static int main_pages(const Remote *r)
{
    int slots = 0;
    for (int i = 0; i < r->count; i++) slots += strncmp(r->buttons[i].id, "x:", 2) != 0;
    int pages = layout_pages(r);
    return pages ? pages : slots > 0;
}

static int page_count(const Remote *r) { return main_pages(r) + named(r); }

static bool is_grid(void) { return named(current()) && ui.page == main_pages(current()); }

// Where the button at has its cell, or the tile that adds one for -1.
static int cell_at(const GridCell *cell, int n, int at)
{
    for (int i = 0; i < n; i++)
        if (cell[i].at == at) return i;
    return -1;
}

// Volume, playback and power are what a hand goes to; these step back.
static bool used_less(const char *id) { return is(id, "input") || is(id, "menu") || is(id, "pause") || is(id, "timer"); }

static void learned_page(const Remote *r)
{
    Placed p[PLACED_MAX];
    int n = layout_place(r, ui.page, p);
    const char *blue = layout_key(r, K_ACTION), *red = layout_key(r, K_BACK);
    for (int i = 0; i < n; i++) {
        const Slot *slot = p[i].slot;
        if (!slot) {
            more_face(button(lv_screen_active(), DO_MORE, 0, LOOK_QUIET, p[i].x, p[i].y, p[i].w, p[i].h));
            continue;
        }
        const char *id = slot->id;
        bool up, half = rocker(id, &up) != NULL;
        Look look = blue && is(blue, id) ? LOOK_BLUE : red && is(red, id) ? LOOK_RED
                  : half ? LOOK_SOLID : used_less(id) ? LOOK_QUIET : LOOK_KEY;
        int b = remote_index(r, id);
        lv_obj_t *o = button(lv_screen_active(), DO_SEND, b, look, p[i].x, p[i].y, p[i].w, p[i].h);
        ui.items[ui.count - 1].repeats = slot->repeats;
        ui.items[ui.count - 1].id = slot->id;
        const Placed *other = other_half(p, n, &p[i]);
        if (other) rocker_half(o, &p[i], other);
        else face(o, slot);
    }
}

// A TV taught nothing that goes on the screen.
static void keys_only_page(const Remote *r)
{
    bool arrows = false, blue = layout_key(r, K_ACTION) != NULL, red = layout_key(r, K_BACK) != NULL;
    for (int k = K_UP; k <= K_RIGHT; k++) arrows |= layout_key(r, (Key)k) != NULL;
    const char *way = arrows ? "Use the D-pad" : blue && red ? "Use blue or red" : blue ? "Use blue" : "Use red";
    words(way, &kui_font_title, skin->text, SCREEN_W / 2, 180, 340);
    if (page_count(r) > 1)
        more_face(button(lv_screen_active(), DO_MORE, 0, LOOK_QUIET, 156, 268, 190, 116));
}

// What blue and red send, beside the real buttons: what was chosen for them, and on a layout's page the
// usual when the page does not show it. Blue left of red, or above it when the title needs the room. Returns
// where it starts, or LEGEND_END + LEGEND_GAP when there is nothing to say.
static int legend(const Remote *r, bool layout, bool stacked)
{
    const struct { Key key; uint32_t colour; } KEYS[] = {{K_BACK, skin->red}, {K_ACTION, skin->blue}};
    Placed p[PLACED_MAX];
    int n = layout_place(r, ui.page, p), x = LEGEND_END + LEGEND_GAP;
    int height = lv_font_get_line_height(&kui_font_button);
    const char *word[2] = {0};
    int wide[2] = {0}, widest = 0;
    for (int i = 0; i < 2; i++) {
        const char *id = layout_key(r, KEYS[i].key);
        if (!id || (!*r->keys[KEYS[i].key] && (!layout || find(p, n, id) >= 0))) continue;
        word[i] = button_label(r->kind, id);
        lv_point_t size;
        lv_text_get_size(&size, word[i], &kui_font_button, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        wide[i] = size.x < LEGEND_WORD ? size.x : LEGEND_WORD;
        if (wide[i] > widest) widest = wide[i];
    }
    if (!word[0] && !word[1]) return x;
    stacked = stacked && word[0] && word[1];
    if (stacked) x = STACK_END - widest - 6 - 14;
    ui.legend = box(lv_screen_active(), 0, stacked ? 6 : ARROW_Y - height / 2, SCREEN_W, stacked ? 2 * height : height);
    for (int i = 0; i < 2; i++) {
        if (!word[i]) continue;
        int left = stacked ? x : (x -= LEGEND_GAP + wide[i] + 6 + 14);
        int top = stacked && i == 0 ? height : 0;   // red below
        lv_obj_t *label = text(ui.legend, word[i], &kui_font_button, wide[i]);
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);   // a long name is cut
        lv_obj_set_height(label, height);
        lv_obj_set_style_text_color(label, lv_color_hex(skin->text), 0);
        lv_obj_set_pos(label, left + 14 + 6, top);
        fill(box(ui.legend, left, top + height / 2 - 7, 14, 14), KEYS[i].colour, LV_RADIUS_CIRCLE);
    }
    return x;
}

// A button in the top bar. A fill to the edge would be cut off, so a press shows in a smaller shape.
static lv_obj_t *bar_button(Action action, int x, int w, int glow_x, int glow_y, int glow_w)
{
    lv_obj_t *o = button(lv_screen_active(), action, 0, LOOK_CLEAR, x, 0, w, BAR_H);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_STATE_PRESSED);
    lv_obj_t *glow = box(o, glow_x, glow_y, glow_w, BAR_H - 2 * glow_y);
    fill(glow, skin->text, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_opa(glow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(glow, LV_OPA_COVER, LV_STATE_PRESSED);
    return o;
}


#define MARK_W 20   // the chevron that says the name opens Edit
#define MARK_GAP 6

// The remote's name between the arrow and the legend: in the middle of the glass if it fits there. It
// opens Edit, which the chevron beside it says; under it, when a long name leaves no room beside.
static void title(const char *name, int right)
{
    int left = TITLE_X, middle = SCREEN_W / 2;
    int half = right - middle < middle - left ? right - middle : middle - left;
    lv_point_t size;
    lv_text_get_size(&size, name, &kui_font_name, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    bool under = size.x + MARK_GAP + MARK_W > right - left;
    int name_width = size.x < right - left ? size.x : right - left;
    int width = under ? name_width : name_width + MARK_GAP + MARK_W;
    int x = width <= 2 * half ? middle - width / 2 : left;
    int wide = width + 16 > 88 ? width + 16 : 88;
    if (wide > right - left) wide = right - left;
    int from = x + width / 2 - wide / 2;
    if (from + wide > right) from = right - wide;
    if (from < left) from = left;
    lv_obj_t *o = bar_button(DO_EDIT, from, wide, 0, 12, wide);   // that low, its glow clears the curve
    ui.title = o;   // hidden, button and all, while a message takes its place
    lv_obj_t *label;
    name_text(o, name, &kui_font_name, name_width, 1, &label);
    lv_obj_set_pos(label, x - from, ARROW_Y - (under ? 3 : 0) - lv_font_get_line_height(&kui_font_name) / 2);
    static const lv_point_precise_t chevron[] = {{2, 2}, {10, 9}, {18, 2}};
    lv_obj_t *mark = lv_line_create(o);
    lv_line_set_points(mark, chevron, 3);
    lv_obj_set_style_line_width(mark, 3, 0);
    lv_obj_set_style_line_rounded(mark, true, 0);
    lv_obj_set_style_line_color(mark, lv_color_hex(skin->muted), 0);
    lv_obj_set_pos(mark, under ? x - from + width / 2 - MARK_W / 2 : x - from + name_width + MARK_GAP,
                   under ? 46 : ARROW_Y - 4);
}

// A column that scrolls, for lists that outgrow the glass. The tiles scroll it; it takes no presses of its own.
static lv_obj_t *list(int x, int width)
{
    lv_obj_t *o = box(lv_screen_active(), x, LIST_Y, width, LIST_END - LIST_Y);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
    return o;
}

// Whether the D-pad has anything to select on the page of named buttons: blue to send it, and an arrow to
// move by.
static bool selects(const Remote *r)
{
    bool arrow = !*r->keys[K_UP] || !*r->keys[K_DOWN] || !*r->keys[K_LEFT] || !*r->keys[K_RIGHT];
    return arrow && !*r->keys[K_ACTION];
}

// Each pair of the page puts its sign where the choice now leaves room. first: the item of the first cell.
static void settle_pairs(const Remote *r, int first)
{
    GridCell cell[BUTTONS_MAX + 1];
    int n = grid_cells(r, cell);
    for (int i = 0; i < n; i++) {
        bool up;
        int other = cell[i].at < 0 ? -1 : button_pair(r, cell[i].at, &up);
        if (other < 0 || !up) continue;
        pair_settle(ui.items[first + i].obj, ui.items[first + cell_at(cell, n, other)].obj);
    }
}

// The named buttons: the D-pad moves the selection, blue sends it.
static void grid_page(const Remote *r)
{
    bool more = page_count(r) > 1;   // beside the grid, where Home has Add
    int width = more ? 155 : 205;
    lv_obj_t *column = list(42, 2 * width + 8);
    GridCell cell[BUTTONS_MAX + 1];
    int n = grid_cells(r, cell), rows = 0;
    for (int i = 0; i < n; i++)
        if (cell[i].row >= rows) rows = cell[i].row + 1;
    // a few buttons fill the page between them; more are a list
    int high = rows == 1 ? 200 : rows == 2 ? 155 : 96, top = rows == 1 ? (LIST_END - LIST_Y - high) / 2 : 0;
    // with a coloured key among them, blue cannot also say which is selected: a ring does
    bool coloured = false;
    for (int i = 0; i < r->count; i++)
        coloured |= !strncmp(r->buttons[i].id, "x:", 2) && icon_dot(r->buttons[i].id + 2) != DOT_NONE;
    for (int i = 0; i < n; i++) {
        int at = cell[i].at, other = -1;
        bool up;
        if (at >= 0) other = button_pair(r, at, &up);
        Placed mine = {NULL, (int16_t)(cell[i].col * (width + 8)), (int16_t)(top + cell[i].row * (high + 8)),
                       (int16_t)width, (int16_t)high};
        lv_obj_t *o = button(column, at < 0 ? DO_NEW_BUTTON : DO_SEND, at < 0 ? 0 : at,
                             at < 0 ? LOOK_QUIET : other >= 0 ? LOOK_SOLID : LOOK_KEY, mine.x, mine.y, width, high);
        if (at >= 0) ui.items[ui.count - 1].repeats = r->buttons[at].repeats;
        if (coloured && other < 0) focusable(o);
        else choosable(o);
        if (at < 0) put_icon(o, icon(ICON_PLUS));
        else if (other < 0) named_key(o, r, r->buttons[at].id, width);
        else {
            Placed theirs = mine;
            theirs.y = (int16_t)(mine.y + (up ? high + 8 : -high - 8));
            pair_face(o, r, at, &mine, &theirs);
        }
    }
    if (ui.cell >= n) ui.cell = n - 1;
    // on the chosen one, or the one just added, whether or not anything can be selected
    lv_obj_t *chosen = ui.items[ui.count - n + ui.cell].obj;
    if (selects(r)) lv_obj_set_state(chosen, LV_STATE_CHECKED, true);
    lv_obj_update_layout(column);
    lv_obj_scroll_to_view(chosen, LV_ANIM_OFF);
    settle_pairs(r, ui.count - n);
    if (!more) return;
    lv_obj_t *next = button(lv_screen_active(), DO_MORE, 0, LOOK_QUIET, 368, LIST_Y, 92, LIST_END - LIST_Y);
    lv_obj_set_style_radius(next, 32, 0);
    more_face(next);
}

// The arrow at the top left.
static void arrow(Action action, int arg)
{
    lv_obj_t *back = bar_button(action, ARROW_X - 44, 88, 20, 10, 48);
    ui.items[ui.count - 1].arg = arg;
    put_icon(back, icon(ICON_BACK));
}

static void remote_screen(void)
{
    const Remote *r = current();
    arrow(DO_HOME, 0);
    bool layout = !is_grid();
    int start = r->count ? legend(r, layout, false) : LEGEND_END + LEGEND_GAP;
    lv_point_t size;
    lv_text_get_size(&size, r->name, &kui_font_name, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int need = size.x > TITLE_LEAST ? size.x : TITLE_LEAST;   // the name is a button too
    if (start <= LEGEND_END && need > start - 8 - TITLE_X) {
        lv_obj_delete(ui.legend);
        start = legend(r, layout, true);
    }
    title(r->name, start <= LEGEND_END ? start - 8 : TITLE_END);

    if (!r->count) {
        headline("No buttons yet");
        bool own = r->kind == OTHER;   // no layout to learn: its buttons are named
        put_word(button(lv_screen_active(), own ? DO_NEW_BUTTON : DO_LEARN, 0, LOOK_ACTION, 101, 148, 300, 136),
                 own ? "Add button" : "Learn buttons", &kui_font_name);
        words("Have your remote ready.\nAim it at the Dot's top edge.", &kui_font_button, skin->muted, 251, 336, 380);
    } else if (is_grid()) grid_page(r);
    else if (!layout_pages(r)) keys_only_page(r);
    else learned_page(r);
}

static void tile(lv_obj_t *column, int i, int width, int height)
{
    const Remote *r = ui.library.items[i];
    lv_obj_t *o = button(column, DO_OPEN, i, LOOK_KEY, i % 2 * (width + 8), i / 2 * (height + 8), width, height);
    focusable(o);
    bool large = height >= 200;
    const lv_image_dsc_t *source = kind_icon(r->kind, large);
    lv_obj_t *picture = icon_on(o, source), *name;
    int h = name_text(o, r->name, large ? &kui_font_name : &kui_font_button, width - 20, 2, &name);
    int icon_high = (int)source->header.h, under = icon_high + (large ? 14 : 6);
    int from = (height - 4 - under - h) / 2;
    lv_obj_align(picture, LV_ALIGN_TOP_MID, 0, from);
    lv_obj_align(name, LV_ALIGN_TOP_MID, 0, from + under);
}

// What went wrong with the storage, and what to do about it; NULL when nothing did.
static const char *notice(char *out, size_t cap)
{
    if (ui.restore_trouble) return ui.restore_trouble;
    if (!ui.store.ok) return "Read failed.\nRestart the app";
    if (ui.store.damaged == 1) return "1 unreadable.\nAdd it again";
    if (ui.store.damaged > 1) {
        snprintf(out, cap, "%d unreadable.\nAdd again", ui.store.damaged);
        return out;
    }
    if (ui.store.from_card) return "From card.\nCheck buttons";   // that copy may be older
    return ui.store.backup_failed ? "Backup failed.\nCheck SD card" : NULL;
}

// The way to the skins, at the right end of the bar. The D-pad's ring is on its glow: the bar is by the curve.
static void palette_button(void)
{
    lv_obj_t *o = bar_button(DO_SKINS, PALETTE_X - 44, 88, 18, 12, 52);
    lv_obj_t *glow = lv_obj_get_child(o, 0);
    lv_obj_set_style_border_color(glow, lv_color_hex(skin->accent), 0);
    lv_obj_set_style_border_width(glow, 3, LV_STATE_CHECKED);
    put_icon(o, icon(ICON_PALETTE));
}

#define THEME_W 88
#define THEME_H 120
#define THEME_X 15     // five tiles and four gaps, in the middle
#define THEME_Y 104    // and two rows, clear of the curve

// A tile in the colours of its own theme: the glass, a key and the accent. The one in use has the ring and a tick.
static void skin_tile(int i)
{
    const Skin *s = &SKINS[i];
    lv_obj_t *o = button(lv_screen_active(), DO_SKIN, i, LOOK_CLEAR, THEME_X + i % 5 * (THEME_W + 8),
                         THEME_Y + i / 5 * (THEME_H + 8), THEME_W, THEME_H);
    lv_obj_add_state(o, LV_STATE_USER_3);   // wears colours of its own
    fill(o, s->tint, PLACED_RADIUS);
    lv_obj_set_style_bg_color(o, lv_color_hex(s->text), LV_STATE_PRESSED);
    lv_obj_set_style_text_color(o, lv_color_hex(s->tint_text), 0);
    lv_obj_set_style_text_color(o, lv_color_hex(s->bg), LV_STATE_PRESSED);
    focusable(o);
    lv_obj_set_style_radius(o, PLACED_RADIUS, 0);
    lv_obj_align(text(o, s->name, &kui_font_button, LV_SIZE_CONTENT), LV_ALIGN_CENTER, 0, -32);
    const uint32_t swatch[] = {s->bg, s->key, s->accent};
    for (int j = 0; j < 3; j++) {
        lv_obj_t *dot = box(o, 0, 0, 20, 20);
        fill(dot, swatch[j], LV_RADIUS_CIRCLE);
        lv_obj_align(dot, LV_ALIGN_CENTER, (j - 1) * 24, 4);
    }
    if (s != skin) return;
    lv_obj_set_state(o, LV_STATE_CHECKED, true);
    lv_obj_align(icon_on(o, icon(ICON_CHECK)), LV_ALIGN_CENTER, 0, 36);
}

static void skins_screen(void)
{
    arrow(DO_HOME, 0);
    words("Themes", &kui_font_name, skin->text, 251, ARROW_Y, 170);
    for (int i = 0; i < SKIN_COUNT; i++) skin_tile(i);
}

// The D-pad's choice on Home, scrolled to where it lies in a list.
static void show_selected(void)
{
    if (ui.selected >= ui.count) ui.selected = ui.count - 1;
    if (ui.selected < 0) return;
    lv_obj_t *chosen = ui.items[ui.selected].obj;
    lv_obj_set_state(chosen, LV_STATE_CHECKED, true);
    lv_obj_update_layout(lv_screen_active());
    lv_obj_scroll_to_view(chosen, LV_ANIM_OFF);
}

static void home_screen(void)
{
    int n = ui.library.count;
    char buffer[64];
    const char *wrong = notice(buffer, sizeof buffer);
    // in two short lines, or a little to the left, to stay clear of the palette
    if (wrong) words(wrong, &kui_font_button, skin->accent, 251, ARROW_Y, 180);
    else words(n ? "Remotes" : "No remotes yet", &kui_font_name, skin->text, n ? 251 : 241, ARROW_Y, n ? 180 : 200);

    if (!n) {
        bool restore = ui.store.can_restore;
        lv_obj_t *add = button(lv_screen_active(), DO_ADD, 0, LOOK_ACTION, 101, restore ? 88 : 100, 300, restore ? 124 : 140);
        focusable(add);
        put_word(add, "Add remote", &kui_font_name);
        if (restore) {
            lv_obj_t *back = button(lv_screen_active(), DO_RESTORE, 0, LOOK_KEY, 101, 224, 300, 92);
            focusable(back);
            put_word(back, "Restore from SD", &kui_font_button);
        }
        words("Have your remote ready.\nAim it at the Dot's top edge.", &kui_font_button, skin->muted, 251,
              restore ? 350 : 312, restore ? 340 : 380);
        palette_button();
        show_selected();
        return;
    }
    int across = 314;
    lv_obj_t *column = list(40, across);
    // one row, two rows, or two and the top of a third to show that there is more
    int height = n <= 2 ? LIST_END - LIST_Y : n <= 4 ? 155 : 146, width = n == 1 ? across : (across - 8) / 2;
    for (int i = 0; i < n; i++) tile(column, i, width, height);
    // there when the list is full too, to say so
    lv_obj_t *add = button(lv_screen_active(), DO_ADD, 0, LOOK_QUIET, 362, LIST_Y, 100, LIST_END - LIST_Y);
    focusable(add);
    lv_obj_align(icon_on(add, icon(ICON_PLUS)), LV_ALIGN_CENTER, 0, -40);
    lv_obj_align(text(add, "Add\nremote", &kui_font_button, LV_SIZE_CONTENT), LV_ALIGN_CENTER, 0, 30);
    palette_button();
    show_selected();
}

static void show_message(void)
{
    if (ui.message || !ui.message_until || !ui.title) return;
    ui.message = box(lv_screen_active(), 164, 12, 260, 36);
    fill(ui.message, skin->accent, LV_RADIUS_CIRCLE);
    lv_obj_t *o = text(ui.message, ui.message_says, &kui_font_button, 260);
    lv_obj_set_style_text_color(o, lv_color_hex(skin->bg), 0);
    lv_obj_center(o);
    lv_obj_set_hidden(ui.title, true);
    if (ui.legend) lv_obj_set_hidden(ui.legend, true);
}

// Words over the title for a while; they take the place of any there.
static void message(const char *says, uint32_t ms)
{
    if (ui.message) lv_obj_delete(ui.message);
    ui.message = NULL;
    ui.getting = false;
    ui.message_says = says;
    ui.message_until = deadline(ms);
    show_message();
}

static void build(void)
{
    ui.dirty = false;
    // The finger's object is about to go, so this touch must not act on the new screen.
    if (ui.touch.down) {
        for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) lv_indev_wait_release(i);
        ui.touch.down = false;
        if (ui.send.key == K_NONE) ui.send.held = false;   // its release will not be heard
    }
    lv_obj_t *screen = lv_screen_active();
    lv_obj_clean(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(skin->bg), 0);
    ui.count = 0;
    ui.title = ui.legend = ui.message = ui.lit = NULL;
    ui.waiting.on = false;   // its button is gone, so the press is too
    if (ui.busy == JOB_RESTORE) words("Restoring from SD...", &kui_font_name, skin->muted, 251, 205, 340);
    else if (!ui.loaded) words("Opening remotes...", &kui_font_name, skin->muted, 251, 205, 340);
    else if (edit_on()) edit_build();
    else if (teach_on()) teach_build();
    else if (ui.skins) skins_screen();
    else if (ui.home) home_screen();
    else remote_screen();
    show_message();
}

// ---- what teach.c borrows ----

lv_obj_t *screen_button(int what, Look look, int x, int y, int w, int h)
{
    return button(lv_screen_active(), DO_PAGE, what, look, x, y, w, h);
}

lv_obj_t *screen_list(int x, int width) { return list(x, width); }

lv_obj_t *screen_item(lv_obj_t *column, int what, Look look, int x, int y, int w, int h)
{
    return button(column, DO_PAGE, what, look, x, y, w, h);
}

void screen_arrow(int what) { arrow(DO_PAGE, what); }

lv_obj_t *screen_pill(int what, const char *word, bool main_one)
{
    lv_obj_t *o = button(lv_screen_active(), DO_PAGE, what, LOOK_CLEAR, 340, 0, 96, BAR_H);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_STATE_PRESSED);
    lv_obj_t *pill = box(o, 8, 12, 76, BAR_H - 24);   // that low and narrow, it clears the curve
    fill(pill, main_one ? skin->accent : skin->tint, LV_RADIUS_CIRCLE);
    lv_obj_set_state_trickle(pill, true);   // so that the word changes with it
    lv_obj_set_style_bg_color(pill, lv_color_hex(skin->text), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(pill, lv_color_hex(skin->blue), LV_STATE_CHECKED);
    lv_obj_t *label = text(pill, word, &kui_font_button, LV_SIZE_CONTENT);
    lv_obj_set_style_text_color(label, lv_color_hex(main_one ? skin->bg : skin->tint_text), 0);
    lv_obj_set_style_text_color(label, lv_color_hex(skin->bg), LV_STATE_PRESSED);
    lv_obj_set_style_text_color(label, lv_color_hex(skin->mark_text), LV_STATE_CHECKED);
    lv_obj_center(label);
    return o;
}
void screen_changed(void) { ui.dirty = true; }
void screen_submit(Job job) { start(job); }
int screen_busy(void) { return ui.busy; }
Library *screen_library(void) { return &ui.library; }

// ---- input ----

static void open_home(void)
{
    ui.home = true;
    ui.skins = false;
    ui.dirty = true;
    if (ui.index >= ui.library.count) ui.index = 0;   // the last remote was deleted
    ui.message_until = 0;
    if (ui.selected >= 0) ui.selected = ui.index;   // keep the D-pad on the remote just left
    ui.want_sync = true;
    sync();
}

static void open_remote(int index)
{
    ui.home = ui.skins = false;
    ui.index = index;
    ui.page = ui.cell = 0;
    ui.dirty = true;
    ui.message_until = 0;
}

void screen_home(void) { open_home(); }
void screen_open(int remote) { open_remote(remote); }

void screen_named(int remote, const char *id)
{
    open_remote(remote);
    const Remote *r = current();
    if (!named(r)) return;
    ui.page = main_pages(r);
    GridCell cell[BUTTONS_MAX + 1];
    int n = grid_cells(r, cell), found = cell_at(cell, n, id ? remote_index(r, id) : -1);
    ui.cell = found >= 0 ? found : cell_at(cell, n, -1);
}

// A send, now or as soon as the sync, or the end of a listen that teaching left behind, is over.
static void press_send(const Item *item, Key key, bool held, uint32_t at)
{
    bool waits = ui.busy == JOB_SYNC || ui.busy == JOB_LISTEN || ui.busy == JOB_SETTING;
    if ((ui.busy >= 0 && !waits) || (waits && ui.waiting.on)) return;
    // a key takes over from a finger, which then does nothing until it lifts
    if (key != K_NONE && ui.touch.down) {
        ui.touch.dead = true;
        if (ui.touch.obj) lv_obj_set_state(ui.touch.obj, LV_STATE_PRESSED, false);
    }
    feel(FEEL_PRESS);
    if (key != K_NONE || waits) light(item->obj, key);
    if (!waits) {
        send_press(item, key, held, at);
        return;
    }
    ui.waiting.on = true;
    ui.waiting.held = held && item->repeats;
    ui.waiting.item = *item;
    ui.waiting.key = key;
    ui.waiting.at = lv_tick_get();
    ui.waiting.since = at;
}

static void act(const Item *item, Key key, bool held, uint32_t at)
{
    if (item->action == DO_SEND) {
        press_send(item, key, held, at);
        return;
    }
    if (item->action == DO_RESTORE && ui.busy >= 0) return;
    feel(FEEL_PRESS);
    switch (item->action) {
    case DO_MORE:
        ui.page = (ui.page + 1) % page_count(current());
        ui.cell = 0;
        ui.dirty = true;
        break;
    case DO_HOME: open_home(); break;
    case DO_SKINS:
        ui.home = false;
        ui.skins = ui.dirty = true;
        ui.message_until = 0;
        break;
    case DO_SKIN: ui_skin(item->arg); break;
    case DO_ADD:
        ui.home = false;
        ui.message_until = ui.idle_at = 0;   // or a failed send's would turn off the light of a listen
        teach_add();
        ui.dirty = true;
        break;
    case DO_LEARN:
        ui.message_until = ui.idle_at = 0;
        teach_learn(current(), ui.index);
        break;
    case DO_EDIT:
        ui.message_until = ui.idle_at = 0;
        edit_open(current(), ui.index);
        break;
    case DO_NEW_BUTTON:
        ui.message_until = ui.idle_at = 0;
        edit_add_button(current(), false, ui.index, false, "");
        break;
    case DO_PAGE:
        if (edit_on()) edit_tap(item->arg);
        else teach_tap(item->arg);
        break;
    case DO_OPEN: open_remote(item->arg); break;
    case DO_RESTORE:
        ui.restore_trouble = NULL;
        ui.dirty = true;
        start((Job){.kind = JOB_RESTORE, .library = &ui.library});
        break;
    default: break;
    }
}

static void leave(void)
{
    ui.touch.left = true;
    if (ui.touch.obj) lv_obj_set_state(ui.touch.obj, LV_STATE_PRESSED, false);
    if (ui.send.key == K_NONE) ui.send.held = false;
    if (ui.waiting.on && ui.waiting.held && ui.waiting.key == K_NONE) {
        ui.waiting.on = false;
        unlight();
    }
}

static bool inside(const lv_obj_t *o, lv_point_t p)
{
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    return p.x >= a.x1 && p.x <= a.x2 && p.y >= a.y1 && p.y <= a.y2;
}

static void touched(lv_event_t *e)
{
    lv_indev_t *finger = lv_indev_active();
    if (!finger) return;
    lv_obj_t *o = lv_event_get_current_target(e);
    lv_point_t p;
    lv_indev_get_point(finger, &p);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        int item = (int)(intptr_t)lv_event_get_user_data(e);
        ui.touch.down = true;
        ui.touch.dead = p.x >= EDGE_X || blocked();
        ui.touch.left = ui.touch.swiped = ui.touch.used = false;
        ui.touch.x = p.x;
        ui.touch.y = p.y;
        ui.touch.at = lv_tick_get();
        ui.touch.item = item;
        ui.touch.obj = item >= 0 ? o : NULL;
        // nor does a button light up if its signal could not go out
        bool full = item >= 0 && ui.waiting.on && ui.items[item].action == DO_SEND && o != ui.lit;
        ui.touch.dead |= full;
        if (ui.touch.dead) lv_obj_set_state(o, LV_STATE_PRESSED, false);
        return;
    }
    if (!ui.touch.down) return;
    if (code == LV_EVENT_PRESS_LOST) {
        leave();
        ui.touch.down = false;
        return;
    }
    if (ui.touch.dead) {
        if (code == LV_EVENT_RELEASED) ui.touch.down = false;
        return;
    }
    int dx = p.x - ui.touch.x, dy = p.y - ui.touch.y;
    if (!ui.home && !ui.skins && !teach_on() && !edit_on() && ui.loaded && abs(dx) >= SWIPE_PX && abs(dx) > abs(dy)) {
        ui.touch.swiped = true;
        leave();
    } else if (ui.touch.obj && !ui.touch.left && !inside(ui.touch.obj, p)) leave();
    if (code != LV_EVENT_RELEASED) return;

    ui.touch.down = false;
    if (ui.send.key == K_NONE) ui.send.held = false;
    if (ui.waiting.key == K_NONE) ui.waiting.held = false;
    if (ui.touch.swiped) {
        int n = ui.library.count;
        if (n > 1 && !blocked()) {
            feel(FEEL_PRESS);
            open_remote((ui.index + (dx < 0 ? 1 : n - 1)) % n);
        }
    } else if (ui.touch.item >= 0 && !ui.touch.left && !ui.touch.used && !lv_indev_get_scroll_obj(finger) && !blocked())
        act(&ui.items[ui.touch.item], K_NONE, false, ui.touch.at);
}

static void select_item(int from, int to)
{
    lv_obj_set_state(ui.items[from].obj, LV_STATE_CHECKED, false);
    lv_obj_set_state(ui.items[to].obj, LV_STATE_CHECKED, true);
    lv_obj_scroll_to_view(ui.items[to].obj, LV_ANIM_OFF);
}

// Home's tiles are two to a row, with Add in a column of its own to their right.
static void home_key(Key key)
{
    int n = ui.library.count;
    if (!ui.count || key == K_BACK) return;
    if (ui.selected < 0) {
        ui.selected = 0;
        if (key != K_ACTION) {
            select_item(0, 0);
            return;
        }
    }
    if (key == K_ACTION) {
        act(&ui.items[ui.selected], key, false, lv_tick_get());
        return;
    }
    // after the tiles: Add, then Restore on an empty Home, and last the palette in the bar
    int next = ui.selected, add = n, palette = ui.count - 1;
    if (next == palette) next = key == K_DOWN || key == K_LEFT ? add : next;
    else if (!n) next = key == K_UP ? (next ? next - 1 : palette) : key == K_DOWN && next + 1 < palette ? next + 1 : next;
    else if (key == K_UP && (next < 2 || next == add)) next = palette;
    else if (next == add) next = key == K_LEFT ? (n > 1 ? 1 : 0) : next;
    else if (key == K_UP) next = next >= 2 ? next - 2 : next;
    else if (key == K_DOWN) next = next + 2 < n ? next + 2 : n - 1;
    else if (key == K_LEFT) next = next % 2 ? next - 1 : next;
    else if (next % 2 == 0 && next + 1 < n) next++;
    else next = add;
    select_item(ui.selected, next);
    ui.selected = next;
}

// Moving to a tile is choosing it.
static void skin_key(Key key)
{
    int i = (int)(skin - SKINS), next = i;
    if (key == K_BACK) {
        feel(FEEL_PRESS);
        open_home();
        return;
    }
    if (key == K_LEFT && i % 5 > 0) next = i - 1;
    else if (key == K_RIGHT && i % 5 < 4) next = i + 1;
    else if (key == K_UP && i >= 5) next = i - 5;
    else if (key == K_DOWN && i < 5) next = i + 5;
    if (next == i) return;
    feel(FEEL_PRESS);
    ui_skin(next);
}

// A button the D-pad, blue or red sends: as a press of it on the page, held while the key is.
static void send_key(const Remote *r, const char *id, Key key)
{
    Item item = {.action = DO_SEND, .arg = remote_index(r, id)};
    item.repeats = r->buttons[item.arg].repeats;   // a copy's own; a slot says it itself
    for (int i = 0; i < LAYOUTS[r->kind].count; i++)
        if (is(LAYOUTS[r->kind].slots[i].id, id)) item.repeats = LAYOUTS[r->kind].slots[i].repeats;
    for (int i = 0; i < ui.count; i++)
        if (ui.items[i].action == DO_SEND && ui.items[i].arg == item.arg) item.obj = ui.items[i].obj;
    act(&item, key, true, lv_tick_get());
}

// The cell the D-pad moves to, or -1: left and right in reading order, up and down in the column, past the
// cells nothing is in. With Left or Right sending something, Up and Down read on as well; and the one arrow
// left, when the other three send, goes round.
static int grid_step(const Remote *r, Key key)
{
    GridCell cell[BUTTONS_MAX + 1];
    int n = grid_cells(r, cell), from = ui.cell, step = key == K_LEFT || key == K_UP ? -1 : 1;
    bool reading = key == K_LEFT || key == K_RIGHT || *r->keys[K_LEFT] || *r->keys[K_RIGHT];
    int taken = 0;
    for (int k = K_UP; k <= K_RIGHT; k++) taken += *r->keys[k] != 0;
    if (taken == 3) return (from + step + n) % n;
    for (int i = from + step; i >= 0 && i < n; i += step)
        if (reading || cell[i].col == cell[from].col) return i;
    return -1;
}

static void page_key(Key key)
{
    Remote *r = current();
    if (!r->count) {
        if (key == K_BACK) open_home();
        else if (key == K_ACTION) {   // the one thing to do here
            int i = 0;
            while (ui.items[i].action != DO_LEARN && ui.items[i].action != DO_NEW_BUTTON) i++;
            act(&ui.items[i], key, false, lv_tick_get());
        }
        return;
    }
    if (is_grid()) {
        int first = 0, count = 0;
        while (ui.items[first].action != DO_SEND && ui.items[first].action != DO_NEW_BUTTON) first++;
        while (first + count < ui.count &&
               (ui.items[first + count].action == DO_SEND || ui.items[first + count].action == DO_NEW_BUTTON))
            count++;
        if (*r->keys[key]) send_key(r, layout_key(r, key), key);
        else if (key == K_BACK) {
            if (!main_pages(r)) open_home();
            else ui.page = 0, ui.dirty = true, feel(FEEL_PRESS);
        } else if (!selects(r)) return;
        else if (key == K_ACTION) act(&ui.items[first + ui.cell], key, true, lv_tick_get());
        else {
            int next = grid_step(r, key);
            if (next < 0) return;
            select_item(first + ui.cell, first + next);
            ui.cell = next;
            settle_pairs(r, first);
        }
        return;
    }
    const char *id = layout_key(r, key);
    if (!id) {
        if (key == K_BACK) feel(FEEL_PRESS), open_home();
        return;
    }
    send_key(r, id, key);
}

static bool on_remote(void) { return ui.loaded && !ui.home && !ui.skins && !teach_on() && !edit_on(); }

// ---- NFC tags ----

// Where a tag may act: Home, a remote's pages, the skins, Edit's menu and Link a tag.
static Mood mood(void) { return teach_on() ? MOOD_NEVER : edit_on() ? edit_mood() : MOOD_ACTS; }

static void open_tagged(int index)
{
    bool shown = on_remote() && ui.index == index;
    feel(shown ? FEEL_HERE : FEEL_HEARD);
    ui.idle_at = 0;   // or an earlier send's would turn this light off
    if (shown) return;
    edit_reset();
    open_remote(index);
}

// Acts on the tag that came near, once nothing else is going on.
static void tag_step(void)
{
    if (!*ui.tag.due || !ui.loaded) return;
    Mood m = mood();
    if (m == MOOD_NEVER || lv_tick_elaps(ui.tag.at) >= TAG_KEEP_MS) {   // however it came to wait
        *ui.tag.due = 0;
        return;
    }
    if (m == MOOD_LATER || ui.busy >= 0 || ui.send.held || ui.waiting.on) return;
    char tag[TAG_MAX];
    memcpy(tag, ui.tag.due, sizeof tag);
    *ui.tag.due = 0;
    if (edit_on() && edit_awaits_tag()) {
        feel(FEEL_HEARD);
        edit_tag(tag);
        return;
    }
    for (int i = 0; i < ui.library.count; i++)
        if (remote_linked(ui.library.items[i], tag)) {
            open_tagged(i);
            return;
        }
    // a phone's made-up ID is not worth a question
    if (!ui.library.count || !tag_valid(tag)) return;
    int kept = ui.tag.asks < ASKED_MAX ? ui.tag.asks : ASKED_MAX;
    for (int i = 0; i < kept; i++)
        if (is(ui.tag.asked[i], tag)) return;
    if (!edit_offer_tag(tag)) return;
    memcpy(ui.tag.asked[ui.tag.asks++ % ASKED_MAX], tag, sizeof tag);
    feel(FEEL_HEARD);
    ui.message_until = 0;
}

void ui_tag(const char *tag)
{
    if (ui.dirty) build();
    if (mood() == MOOD_NEVER) return;   // nor is it kept for later
    ui.tag.at = lv_tick_get();
    snprintf(ui.tag.due, sizeof ui.tag.due, "%s", tag);
    tag_step();
}

// ---- face down ----

// Whether r's Mute may be sent by turning the Dot; where it is among r's buttons, or -1.
static int flip_button(const Remote *r) { return r->flip_mute ? remote_index(r, "mute") : -1; }

static void send_mute(Remote *r, int at)
{
    ui.send.remote = r;
    ui.send.signal = button_next(&r->buttons[at]);
    ui.send.sends = button_sends(r, &r->buttons[at]);
    ui.send.held = ui.send.sent = false;
    ui.send.key = K_NONE;
    ui.send.at = lv_tick_get();
    send_now();
}

// The second Mute, as soon as nothing else is going on. Teaching and Edit are left alone.
static void unmute(void)
{
    if (!ui.flip.unmute_by) return;
    bool late = passed(ui.flip.unmute_by);
    if (!late && (teach_on() || edit_on() || ui.busy >= 0 || ui.waiting.on || blocked())) return;
    Remote *r = NULL;
    for (int i = 0; i < ui.library.count; i++)   // it may have been deleted
        if (ui.library.items[i] == ui.flip.remote) r = ui.flip.remote;
    ui.flip.remote = NULL;
    ui.flip.unmute_by = 0;
    if (!late && r && flip_button(r) >= 0) {
        feel(FEEL_PRESS);
        send_mute(r, flip_button(r));
    }
}

void ui_motion(Motion what)
{
    if (ui.dirty) build();
    if (what == MOTION_FACE_UP && ui.flip.remote) {
        ui.flip.unmute_by = deadline(UNMUTE_MS);
        unmute();
    } else if (what == MOTION_FACE_DOWN) {
        ui.flip.unmute_by = 0;   // down again before it was due
        if (!on_remote() || ui.flip.remote || ui.busy >= 0 || ui.waiting.on || blocked()) return;
        Remote *r = current();
        int at = flip_button(r);
        if (at < 0) return;
        feel(FEEL_PRESS);
        send_mute(r, at);
        ui.flip.remote = r;
        ui.flip.sending = true;
    }
}

bool ui_wants_motion(void) { return ui.flip.remote || (on_remote() && flip_button(current()) >= 0); }

// ---- for saving the screen ----

bool ui_working(void)
{
    // not a sync, which goes on by itself, nor a listen, which is teaching's
    return ui.send.held || ui.waiting.on || ui.busy == JOB_SEND || ui.busy == JOB_SAVE || ui.busy == JOB_DELETE ||
           ui.busy == JOB_RESTORE || ui.busy == JOB_LOAD;
}

// As page_key would have it.
bool ui_key_sends(Key key)
{
    if (!on_remote() || !current()->count) return false;
    const Remote *r = current();
    if (!is_grid()) return layout_key(r, key) != NULL;
    if (*r->keys[key]) return true;
    if (key != K_ACTION || !selects(r)) return false;
    GridCell cell[BUTTONS_MAX + 1];
    int n = grid_cells(r, cell);
    return ui.cell < n && cell[ui.cell].at >= 0;
}

bool ui_teaching(void) { return teach_on() || (edit_on() && edit_awaits_tag()); }

void ui_key(Key key, bool pressed)
{
    if (key >= K_NONE) return;
    if (!pressed) {
        if (ui.send.key == key) ui.send.held = false;
        if (ui.waiting.key == key) ui.waiting.held = false;
        if (ui.lit_key == key && !ui.waiting.on) unlight();
        return;
    }
    if (ui.dirty) build();
    if (!ui.loaded || blocked()) return;
    if (edit_on()) edit_key(key);
    else if (teach_on()) teach_key(key);
    else if (ui.skins) skin_key(key);
    else if (ui.home) home_key(key);
    else page_key(key);
}

// ---- the app ----

void ui_answer(const Answer *answer)
{
    ui.busy = -1;
    if (edit_on() && (answer->kind == JOB_SAVE || answer->kind == JOB_DELETE)) {
        edit_answer(answer);
        if (ui.dirty) build();
    } else if (answer->kind == JOB_LISTEN || answer->kind == JOB_SAVE || (answer->kind == JOB_SEND && teach_on())) {
        teach_answer(answer);
        // at once, so that no finger meets the old screen; then the feedback
        if (ui.dirty && (answer->kind != JOB_LISTEN || teach_on())) build();
        if (teach_on()) teach_tick();
    } else if (answer->kind == JOB_SEND) {
        if (ui.flip.sending && !answer->ok) ui.flip.remote = NULL;   // nothing to take back
        ui.flip.sending = false;
        if (ui.getting) ui.message_until = deadline(0);   // gone at the next tick
        ui.getting = false;
        if (answer->ok) {
            if (!ui.send.sent) {
                ui.send.sent = true;
                feel(FEEL_SENT);
                ui.idle_at = deadline(FLASH_MS);
            }
            if (ui.send.held) {
                if (lv_tick_elaps(ui.send.at) >= HOLD_MS) send_now();
                else ui.send.again = true;
            }
        } else {
            ui.send.held = false;
            ui.touch.used = true;
            if (ui.touch.down && ui.touch.obj) lv_obj_set_state(ui.touch.obj, LV_STATE_PRESSED, false);
            unlight();
            feel(FEEL_FAILED);
            ui.idle_at = deadline(MESSAGE_MS);
            message("Not sent. Try again", MESSAGE_MS);
        }
    } else if (answer->kind == JOB_LOAD) {
        ui.loaded = ui.dirty = true;
        ui.store = answer->store;
    } else if (answer->kind == JOB_SYNC || answer->kind == JOB_RESTORE) {
        // a rebuild would drop a touch, so only for something new to show
        StoreResult store = answer->store;
        if (answer->kind == JOB_SYNC) {   // only a load or a restore tells these
            store.damaged = ui.store.damaged;
            store.from_card = ui.store.from_card;
        }
        bool changed = answer->kind == JOB_RESTORE || store.damaged != ui.store.damaged ||
                       store.backup_failed != ui.store.backup_failed || store.can_restore != ui.store.can_restore;
        ui.restore_trouble = answer->kind == JOB_RESTORE && !edit_on()   // Edit says so itself
                                 ? edit_restore_trouble(&store, ui.library.count > 0) : NULL;
        store.ok |= ui.store.ok;
        ui.store = store;
        if (changed && ui.home) ui.dirty = true;
        if (answer->kind == JOB_RESTORE && edit_on()) {
            edit_answer(answer);
            build();
        }
    }
    if (ui.waiting.on &&
        (answer->kind == JOB_SYNC || answer->kind == JOB_LISTEN || answer->kind == JOB_SETTING)) {
        ui.waiting.on = false;
        if (!ui.waiting.held) unlight();
        if (!ui.dirty && !ui.home && (ui.waiting.held || lv_tick_elaps(ui.waiting.at) <
                                                      (answer->kind == JOB_LISTEN ? CANCEL_MS : WAIT_MS)))
            send_press(&ui.waiting.item, ui.waiting.key, ui.waiting.held, ui.waiting.since);
    }
    unmute();   // these two before Home's sync takes the worker
    tag_step();
    if (ui.home) sync();
    keep_skin();
}

void ui_tick(void)
{
    // LVGL lets go of a tapped button's look; keep it while its press waits
    if (ui.waiting.on && ui.lit) lv_obj_set_state(ui.lit, LV_STATE_PRESSED, true);
    if (ui.send.held && ui.send.again && lv_tick_elaps(ui.send.at) >= HOLD_MS) send_now();
    else if (ui.touch.down && !ui.touch.dead && !ui.touch.left && !ui.touch.used && ui.touch.item >= 0 &&
             !blocked() && !ui.waiting.on && lv_tick_elaps(ui.touch.at) >= HOLD_MS && ui.items[ui.touch.item].repeats) {
        lv_point_t p = {ui.touch.x, ui.touch.y};
        for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
            if (lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER) lv_indev_get_point(i, &p);
        if (abs(p.x - ui.touch.x) < STILL_PX && abs(p.y - ui.touch.y) < STILL_PX) {
            ui.touch.used = true;
            act(&ui.items[ui.touch.item], K_NONE, true, ui.touch.at);
        }
    }
    if (passed(ui.message_until)) {
        ui.message_until = 0;
        if (ui.message) {
            lv_obj_delete(ui.message);
            lv_obj_set_hidden(ui.title, false);
            if (ui.legend) lv_obj_set_hidden(ui.legend, false);
            ui.message = NULL;
        }
    }
    if (ui.dirty) build();
    if (edit_on()) edit_tick();
    if (teach_on()) teach_tick();
    unmute();
    tag_step();
    keep_skin();
    if (passed(ui.idle_at)) {
        ui.idle_at = 0;
        feel(FEEL_IDLE);
    }
    if (ui.dirty) build();
}

void ui_start(void)
{
    for (int i = 0; i < ui.library.count; i++) free(ui.library.items[i]);
    memset(&ui, 0, sizeof ui);
    ui.home = ui.dirty = true;
    ui.selected = ui.busy = -1;
    ui.send.key = K_NONE;
    edit_reset();
    teach_reset();
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(skin->bg), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);
    lv_obj_set_clickable(screen, true);
    lv_obj_set_press_lock(screen, true);   // a swipe from the background stays with it
    while (lv_obj_remove_event_cb(screen, touched)) {}
    listen_to(screen, -1);
    start((Job){.kind = JOB_LOAD, .library = &ui.library});
    build();
}
