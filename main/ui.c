// SPDX-License-Identifier: GPL-3.0-or-later
// Home, the remote screens and sending.
#include "app.h"
#include "kui_glyphs.h"
#include "lvgl.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Kode's faces, linked by name: kui.h needs the board's headers, which the simulator has not got.
LV_FONT_DECLARE(kui_font_title)
LV_FONT_DECLARE(kui_font_name)
LV_FONT_DECLARE(kui_font_button)

#define INK    0x141414
#define TEXT   0xF2ECE2
#define MUTED  0xC2BAB3
#define KEY    0x1E1D1C   // an occasional key: dark, with a rim
#define RIM    0x6A665F
#define SOLID  0x5C5A56   // rockers and the pad: the keys used most
#define YELLOW 0xFFAC00

#define HOLD_MS     150
#define SWIPE_PX    60
#define STILL_PX    24   // a finger that moved further is swiping, not holding
#define EDGE_X      490  // thumbs on the D-pad brush the glass from here on
#define MESSAGE_MS  2500
#define FLASH_MS    150
#define ITEMS       (BUTTONS_MAX + 4)

typedef enum { LOOK_KEY, LOOK_SOLID, LOOK_CLEAR, LOOK_BLUE, LOOK_RED, LOOK_ACTION } Look;
typedef enum { DO_SEND, DO_MORE, DO_HOME, DO_OPEN, DO_ADD, DO_LEARN, DO_RESTORE } Action;

// What a button on screen does. arg: a button of the remote, or a remote of the library.
typedef struct { lv_obj_t *obj; Action action; int arg; bool repeats; const char *id; } Item;

static struct {
    Library library;
    StoreResult store;
    bool loaded, home, dirty, want_sync, restore_failed;
    int index, page, selected, cell, busy;   // the D-pad's tile on Home (-1: none) and button in a grid; busy: a job or -1
    Item items[ITEMS];
    int count;
    lv_obj_t *title, *message;
    uint32_t message_until, idle_at;
    struct {   // the finger
        bool down, dead, left, swiped, used;
        int x, y, item;
        uint32_t at;
        lv_obj_t *obj;
    } touch;
    struct {   // the signal being sent, and whether it is to be sent again
        const Signal *signal;
        bool held, again, sent;
        Key key;   // K_NONE: held by the finger
        uint32_t at;
    } send;
    Key lit_key;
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

static void send_now(void)
{
    ui.send.again = false;
    start((Job){.kind = JOB_SEND, .remote = current(), .signal = ui.send.signal, .sends = current()->sends});
}

// One press: the same signal for as long as it is held.
static void send_press(const Item *item, Key key, bool held, uint32_t at)
{
    feel(FEEL_PRESS);
    ui.send.signal = button_next(&current()->buttons[item->arg]);
    ui.send.held = held && item->repeats;
    ui.send.sent = false;
    ui.send.key = key;
    ui.send.at = at;
    send_now();
}

// Input is dropped while this is true: nothing may fire late, or change what a job reads.
static bool blocked(void)
{
    return ui.send.held || ui.busy == JOB_SEND || ui.busy == JOB_LOAD || ui.busy == JOB_RESTORE;
}

// ---- icons the kit does not have, drawn once ----

enum { ICON_W = 48, ICON_H = 44 };
static uint8_t tv_pixels[ICON_W * ICON_H], fan_pixels[ICON_W * ICON_H], keys_pixels[ICON_W * ICON_H];

static bool in_box(float x, float y, float half_w, float half_h, float r)
{
    float dx = fabsf(x) - (half_w - r), dy = fabsf(y) - (half_h - r);
    dx = dx > 0 ? dx : 0;
    dy = dy > 0 ? dy : 0;
    return fabsf(x) <= half_w && fabsf(y) <= half_h && dx * dx + dy * dy <= r * r;
}

static bool tv_shape(float x, float y)   // from the middle
{
    bool screen = in_box(x, y + 5, 23, 16, 6) && !in_box(x, y + 5, 19, 12, 2);
    return screen || in_box(x, y - 17, 12, 2, 2);
}

static bool fan_shape(float x, float y)
{
    float r = sqrtf(x * x + y * y);
    float blade = cosf(1.5f * atan2f(y, x) + .6f * r / 21);
    return r < 4 || (r > 7 && r < 21 * powf(fabsf(blade), .7f));
}

static bool keys_shape(float x, float y)   // four keys
{
    float dx = fabsf(x) - 10, dy = fabsf(y) - 10;
    return in_box(dx, dy, 8, 8, 4) && !in_box(dx, dy, 4, 4, 1);
}

static void draw_icon(uint8_t *pixels, bool (*shape)(float, float))
{
    for (int y = 0; y < ICON_H; y++)
        for (int x = 0; x < ICON_W; x++) {
            int hit = 0;
            for (int i = 0; i < 16; i++)
                hit += shape(x + (i % 4 + .5f) / 4 - ICON_W / 2.f, y + (i / 4 + .5f) / 4 - ICON_H / 2.f);
            pixels[y * ICON_W + x] = (uint8_t)(hit * 255 / 16);
        }
}

#define ICON(bytes) {.header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A8, .w = ICON_W, \
                               .h = ICON_H, .stride = ICON_W}, .data_size = sizeof bytes, .data = bytes}
static const lv_image_dsc_t tv_icon = ICON(tv_pixels), fan_icon = ICON(fan_pixels);
static const lv_image_dsc_t keys_icon = ICON(keys_pixels);

static const lv_image_dsc_t *kind_icon(Kind kind)
{
    static const lv_image_dsc_t *const icons[KIND_COUNT] = {
        [TV] = &tv_icon, [SOUNDBAR] = &kui_glyph_spk2_40, [FAN] = &fan_icon,
        [LIGHTS] = &kui_glyph_sun3_40, [OTHER] = &keys_icon,
    };
    return icons[kind];
}

// ---- widgets ----

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static void fill(lv_obj_t *o, uint32_t colour, int radius)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(colour), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, int width)
{
    lv_obj_t *o = lv_label_create(parent);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(o, width);
    lv_label_set_text(o, s);
    return o;
}

// A name the user chose: at most `lines` lines, then an ellipsis. Returns its height.
static int name_text(lv_obj_t *parent, const char *s, const lv_font_t *font, int width, int lines, lv_obj_t **out)
{
    lv_point_t size;
    lv_text_get_size(&size, s, font, 0, 0, width, LV_TEXT_FLAG_NONE);
    int line = lv_font_get_line_height(font);
    int height = size.y < lines * line ? size.y : lines * line;
    *out = text(parent, s, font, width);
    lv_label_set_long_mode(*out, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(*out, height);
    return height;
}

// Text on the page, centred on (x, y).
static lv_obj_t *words(const char *s, const lv_font_t *font, uint32_t colour, int x, int y, int width)
{
    lv_obj_t *o = text(lv_screen_active(), s, font, width);
    lv_obj_set_style_text_color(o, lv_color_hex(colour), 0);
    lv_obj_align(o, LV_ALIGN_CENTER, x - SCREEN_W / 2, y - SCREEN_H / 2);
    return o;
}

static lv_obj_t *image(lv_obj_t *parent, const lv_image_dsc_t *source, uint32_t colour, uint32_t pressed)
{
    lv_obj_t *o = lv_image_create(parent);
    lv_image_set_src(o, source);
    lv_obj_set_style_image_recolor(o, lv_color_hex(colour), 0);
    lv_obj_set_style_image_recolor(o, lv_color_hex(pressed), LV_STATE_PRESSED);
    lv_obj_set_style_image_recolor_opa(o, LV_OPA_COVER, 0);
    return o;
}

static void touched(lv_event_t *e);

static void listen_to(lv_obj_t *o, int item)
{
    static const lv_event_code_t codes[] = {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED,
                                            LV_EVENT_PRESS_LOST};
    for (int i = 0; i < 4; i++) lv_obj_add_event_cb(o, touched, codes[i], (void *)(intptr_t)item);
}

static lv_obj_t *button(lv_obj_t *parent, Action action, int arg, Look look, int x, int y, int w, int h)
{
    static const struct { uint32_t bg, fg, pressed; } LOOKS[] = {
        [LOOK_KEY] = {KEY, TEXT, TEXT},         [LOOK_SOLID] = {SOLID, TEXT, TEXT},
        [LOOK_CLEAR] = {0, TEXT, TEXT},         [LOOK_BLUE] = {COLOR_BLUE, 0xFFFFFF, 0x8ED8FF},
        [LOOK_RED] = {COLOR_RED, 0xFFFFFF, 0xFFA3AA}, [LOOK_ACTION] = {YELLOW, INK, TEXT},
    };
    assert(ui.count < ITEMS);
    lv_obj_t *o = lv_button_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_state_trickle(o, true);   // so that icons turn dark with their button
    fill(o, LOOKS[look].bg, 28);
    if (look == LOOK_CLEAR) lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    if (look == LOOK_KEY) {
        lv_obj_set_style_border_width(o, 2, 0);
        lv_obj_set_style_border_color(o, lv_color_hex(RIM), 0);
        lv_obj_set_style_border_color(o, lv_color_hex(TEXT), LV_STATE_PRESSED);
    }
    lv_obj_set_style_bg_color(o, lv_color_hex(LOOKS[look].pressed), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_text_color(o, lv_color_hex(LOOKS[look].fg), 0);
    lv_obj_set_style_text_color(o, lv_color_hex(INK), LV_STATE_PRESSED);
    listen_to(o, ui.count);
    ui.items[ui.count++] = (Item){.obj = o, .action = action, .arg = arg};
    return o;
}

// A button's icon or word in its middle.
static void put_icon(lv_obj_t *o, const lv_image_dsc_t *source, uint32_t colour)
{
    lv_obj_center(image(o, source, colour, INK));
}

static void put_word(lv_obj_t *o, const char *s, const lv_font_t *font)
{
    lv_obj_center(text(o, s, font, LV_SIZE_CONTENT));
}

// ---- the faces of a remote's buttons ----

static bool is(const char *a, const char *b) { return !strcmp(a, b); }

// The quantity a rocker changes, or NULL; up is its top half.
static const char *rocker(const char *id, bool *up)
{
    static const struct { const char *up, *down, *word; } ROCKERS[] = {
        {"vol_up", "vol_down", "Vol"},       {"ch_up", "ch_down", "Ch"},       {"bass_up", "bass_down", "Bass"},
        {"speed_up", "speed_down", "Speed"}, {"brighter", "dimmer", "Light"},
    };
    for (size_t i = 0; i < sizeof ROCKERS / sizeof ROCKERS[0]; i++) {
        *up = is(id, ROCKERS[i].up);
        if (*up || is(id, ROCKERS[i].down)) return ROCKERS[i].word;
    }
    return NULL;
}

// The end of a rocker that meets its other half is squared off, so the two read as one control.
static void square_end(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    if (lv_event_get_user_data(e)) a.y1 = (a.y1 + a.y2) / 2;   // the top half squares its bottom
    else a.y2 = (a.y1 + a.y2) / 2;
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_color = lv_obj_get_style_bg_color(o, LV_PART_MAIN);
    rect.radius = 12;
    lv_draw_rect(lv_event_get_layer(e), &rect, &a);
}

static void face(lv_obj_t *o, const Slot *slot)
{
    static const struct { const char *id, *symbol; } SYMBOLS[] = {
        {"up", LV_SYMBOL_UP},       {"down", LV_SYMBOL_DOWN},  {"left", LV_SYMBOL_LEFT},
        {"right", LV_SYMBOL_RIGHT}, {"home", LV_SYMBOL_HOME},  {"play", LV_SYMBOL_PLAY " " LV_SYMBOL_PAUSE},
    };
    const char *id = slot->id;
    bool up;
    const char *quantity = rocker(id, &up);
    if (quantity) {
        lv_obj_center(text(o, quantity, &kui_font_button, LV_SIZE_CONTENT));
        lv_obj_align(lv_obj_get_child(o, 0), LV_ALIGN_CENTER, 0, -26);
        lv_obj_align(text(o, up ? LV_SYMBOL_PLUS : LV_SYMBOL_MINUS, &lv_font_montserrat_48, LV_SIZE_CONTENT),
                     LV_ALIGN_CENTER, 0, 17);
        return;
    }
    if (is(id, "power")) { put_icon(o, &kui_glyph_power_40, lv_color_to_u32(lv_obj_get_style_text_color(o, 0))); return; }
    if (is(id, "mute")) { put_icon(o, &kui_glyph_spk0_40, lv_color_to_u32(lv_obj_get_style_text_color(o, 0))); return; }
    for (size_t i = 0; i < sizeof SYMBOLS / sizeof SYMBOLS[0]; i++)
        if (is(id, SYMBOLS[i].id)) { put_word(o, SYMBOLS[i].symbol, &lv_font_montserrat_32); return; }
    if (!strncmp(id, "speed_", 6)) put_word(o, id + 6, &kui_font_title);
    else put_word(o, is(id, "warmer") ? "Warm" : is(id, "cooler") ? "Cool" : slot->label, &kui_font_button);
}

// ---- screens ----

static int find(const Placed *p, int n, const char *id)
{
    for (int i = 0; i < n; i++)
        if (p[i].slot && is(p[i].slot->id, id)) return i;
    return -1;
}

// The arrows and OK sit on one cross-shaped plate.
static bool pad(const Placed *p, int n)
{
    static const char *const ids[] = {"up", "ok", "down", "left", "right"};
    const Placed *at[5] = {0};
    int found = 0;
    for (int i = 0; i < 5; i++) {
        int j = find(p, n, ids[i]);
        if (j >= 0) at[i] = &p[j], found++;
    }
    if (found < 2) return false;
    const Placed *column = at[0] ? at[0] : at[1] ? at[1] : at[2];
    const Placed *row = at[3] ? at[3] : at[1] ? at[1] : at[4];
    lv_obj_t *screen = lv_screen_active();
    if (column && (at[0] || at[2])) {
        int top = column->y, bottom = column->y + column->h;
        for (int i = 0; i < 3; i++)
            if (at[i] && at[i]->y < top) top = at[i]->y;
        for (int i = 0; i < 3; i++)
            if (at[i] && at[i]->y + at[i]->h > bottom) bottom = at[i]->y + at[i]->h;
        if (row && row->y < top) top = row->y;
        if (row && row->y + row->h > bottom) bottom = row->y + row->h;
        fill(box(screen, column->x, top, column->w, bottom - top), SOLID, 30);
    }
    if (row && (at[3] || at[4])) {
        int left = at[3] ? at[3]->x : column ? column->x : row->x;
        int right = at[4] ? at[4]->x + at[4]->w : column ? column->x + column->w : row->x + row->w;
        fill(box(screen, left, row->y, right - left, row->h), SOLID, 30);
    }
    return true;
}

static int find_button(const Remote *r, const char *id)
{
    for (int i = 0; i < r->count; i++)
        if (is(r->buttons[i].id, id)) return i;
    return -1;
}

// Page 2 has More only when named buttons follow it, which leaves no way back to page 1 by touch. Ask
// for the page as if one followed, to get More where the layout would put it.
static int place(const Remote *r, int page, Placed out[PLACED_MAX])
{
    int n = layout_place(r, page, out);
    if (!page || !n || !out[n - 1].slot || r->count >= BUTTONS_MAX) return n;
    Remote *more = malloc(sizeof *more);
    if (!more) return n;
    *more = *r;
    strcpy(more->buttons[more->count++].id, "x:");
    n = layout_place(more, page, out);
    free(more);
    return n;
}

static void learned_page(const Remote *r)
{
    Placed p[PLACED_MAX];
    int n = place(r, ui.page, p);
    bool cross = pad(p, n);
    const char *blue = layout_key(r, K_ACTION), *red = layout_key(r, K_BACK);
    for (int i = 0; i < n; i++) {
        const Slot *slot = p[i].slot;
        if (!slot) {
            put_word(button(lv_screen_active(), DO_MORE, 0, LOOK_KEY, p[i].x, p[i].y, p[i].w, p[i].h), "More",
                     &kui_font_button);
            continue;
        }
        const char *id = slot->id;
        bool up, on_pad = cross && (is(id, "up") || is(id, "down") || is(id, "left") || is(id, "right") || is(id, "ok"));
        bool half = rocker(id, &up) != NULL;
        Look look = blue && is(blue, id) ? LOOK_BLUE : red && is(red, id) ? LOOK_RED
                  : on_pad ? LOOK_CLEAR : half ? LOOK_SOLID : LOOK_KEY;
        int b = find_button(r, id);
        lv_obj_t *o = button(lv_screen_active(), DO_SEND, b, look, p[i].x, p[i].y, p[i].w, p[i].h);
        ui.items[ui.count - 1].repeats = slot->repeats;
        ui.items[ui.count - 1].id = slot->id;
        if (on_pad && look != LOOK_CLEAR) {   // set into the plate with a dark ring
            lv_obj_set_style_border_width(o, 4, 0);
            lv_obj_set_style_border_color(o, lv_color_black(), 0);
        }
        if (half) {
            lv_obj_set_style_radius(o, 44, 0);
            bool paired = false;   // with its other half in the same column
            for (int j = 0; j < n; j++) paired |= j != i && p[j].slot && p[j].x == p[i].x && p[j].w == p[i].w;
            if (paired) lv_obj_add_event_cb(o, square_end, LV_EVENT_DRAW_MAIN_END, up ? o : NULL);
        }
        face(o, slot);
    }
}

// A column that scrolls, for lists that outgrow the glass.
static lv_obj_t *list(int y, int width)
{
    lv_obj_t *o = box(lv_screen_active(), 28, y, width, 404 - y);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_all(o, 8, 0);
    lv_obj_set_style_pad_top(o, 96 - y, 0);   // the tiles scroll it; it takes no presses of its own
    return o;
}

// The named buttons: the D-pad moves the selection, blue sends it.
static void grid_page(const Remote *r)
{
    bool more = r->kind != OTHER;   // beside the grid, where Home has Add
    int width = more ? 161 : 211;
    lv_obj_t *column = list(96, 2 * width + 24);   // below the arrow, however far it scrolls
    int shown = 0;
    for (int i = 0; i < r->count; i++) {
        const char *id = r->buttons[i].id;
        if (strncmp(id, "x:", 2)) continue;
        lv_obj_t *o = button(column, DO_SEND, i, LOOK_KEY, shown % 2 * (width + 8), shown / 2 * 100, width, 92);
        lv_obj_set_style_bg_color(o, lv_color_hex(COLOR_BLUE), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(o, lv_color_hex(TEXT), LV_STATE_CHECKED);
        lv_obj_t *label;
        name_text(o, id + 2, &kui_font_button, width - 20, 2, &label);
        lv_obj_center(label);
        shown++;
    }
    if (ui.cell >= shown) ui.cell = shown - 1;
    lv_obj_set_state(ui.items[ui.count - shown + ui.cell].obj, LV_STATE_CHECKED, true);
    if (!more) return;
    lv_obj_t *next = button(lv_screen_active(), DO_MORE, 0, LOOK_KEY, 374, 96, 92, 300);
    lv_obj_set_style_radius(next, 32, 0);
    put_word(next, "More", &kui_font_button);
}

static bool is_grid(void) { return current()->count && ui.page == layout_pages(current()); }

static int page_count(const Remote *r)
{
    int pages = layout_pages(r);
    bool named = false;
    for (int i = 0; i < r->count; i++) named |= !strncmp(r->buttons[i].id, "x:", 2);
    return pages + named;
}

static void remote_screen(void)
{
    const Remote *r = current();
    lv_obj_t *back = button(lv_screen_active(), DO_HOME, 0, LOOK_CLEAR, ARROW_X - 44, ARROW_Y - 44, 88, 88);
    lv_obj_set_style_radius(back, LV_RADIUS_CIRCLE, 0);
    lv_obj_t *disc = box(back, 12, 12, 64, 64);
    fill(disc, KEY, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_opa(disc, LV_OPA_TRANSP, LV_STATE_PRESSED);
    put_icon(back, &kui_glyph_chev_l_30, TEXT);
    lv_point_t size;
    lv_text_get_size(&size, r->name, &kui_font_name, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    bool wide = size.x > 188;   // too long to sit in the middle, clear of the arrow
    name_text(lv_screen_active(), r->name, &kui_font_name, wide ? 270 : 188, 1, &ui.title);
    lv_obj_set_style_text_color(ui.title, lv_color_hex(TEXT), 0);
    lv_obj_align(ui.title, LV_ALIGN_TOP_MID, wide ? 36 : 0, ARROW_Y - lv_font_get_line_height(&kui_font_name) / 2);

    if (!r->count) {
        words("No buttons yet", &kui_font_title, TEXT, 251, 128, 340);
        put_word(button(lv_screen_active(), DO_LEARN, 0, LOOK_ACTION, 101, 168, 300, 112), "Learn buttons",
                 &kui_font_name);
        words("Have your remote ready.\nAim it at the Dot's top edge.", &kui_font_button, MUTED, 251, 335, 380);
    } else if (is_grid()) grid_page(r);
    else learned_page(r);
}

// What the D-pad has selected on Home: a thick border, which the list and the glass cannot cut off.
static void focusable(lv_obj_t *o)
{
    lv_obj_set_style_radius(o, 32, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(YELLOW), LV_STATE_CHECKED);
    lv_obj_set_style_border_width(o, 5, LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(o, 3, 0);   // gives way to the border, so nothing inside moves
    lv_obj_set_style_pad_all(o, 0, LV_STATE_CHECKED);
}

static void tile(lv_obj_t *column, int i, int width, int height)
{
    const Remote *r = ui.library.items[i];
    lv_obj_t *o = button(column, DO_OPEN, i, LOOK_KEY, i % 2 * (width + 8), i / 2 * (height + 8), width, height);
    focusable(o);
    lv_obj_t *icon = image(o, kind_icon(r->kind), TEXT, INK), *name;
    int h = name_text(o, r->name, &kui_font_button, width - 20, 2, &name);
    int tall = 44 + 8 + h;
    lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, (height - 4 - tall) / 2 + (44 - (int)kind_icon(r->kind)->header.h) / 2);
    lv_obj_align(name, LV_ALIGN_TOP_MID, 0, (height - 4 - tall) / 2 + 52);
}

// What went wrong with the storage, and what to do about it; NULL when nothing did.
static const char *notice(char *out, size_t cap)
{
    if (ui.restore_failed) return "Could not restore\nCheck the SD card";
    if (!ui.store.ok) return "Could not read your remotes\nRestart the app";
    if (ui.store.damaged == 1) return "1 remote could not be read\nAdd it again";
    if (ui.store.damaged > 1) {
        snprintf(out, cap, "%d remotes could not be read\nAdd them again", ui.store.damaged);
        return out;
    }
    return ui.store.backup_failed ? "SD backup failed\nCheck the card" : NULL;
}

static void home_screen(void)
{
    int n = ui.library.count;
    char buffer[64];
    const char *wrong = notice(buffer, sizeof buffer);
    if (wrong) words(wrong, &kui_font_button, YELLOW, 251, 46, 350);
    else words(n ? "Remotes" : "No remotes yet", &kui_font_title, TEXT, 251, 46, 270);

    if (!n) {
        bool restore = ui.store.can_restore;
        lv_obj_t *add = button(lv_screen_active(), DO_ADD, 0, LOOK_ACTION, 101, restore ? 96 : 132, 300, restore ? 108 : 112);
        put_word(add, LV_SYMBOL_PLUS, &lv_font_montserrat_32);
        lv_obj_align(lv_obj_get_child(add, 0), LV_ALIGN_LEFT_MID, 42, 0);
        lv_obj_align(text(add, "Add remote", &kui_font_name, LV_SIZE_CONTENT), LV_ALIGN_LEFT_MID, 88, 0);
        if (restore)
            put_word(button(lv_screen_active(), DO_RESTORE, 0, LOOK_KEY, 101, 214, 300, 92),
                     ui.busy == JOB_RESTORE ? "Restoring..." : "Restore from SD", &kui_font_button);
        words("Have your remote ready.\nAim it at the Dot's top edge.", &kui_font_button, MUTED, 251,
              restore ? 350 : 315, restore ? 360 : 380);
        return;
    }
    bool room = n < REMOTES_MAX;   // for another remote, and so for Add
    int across = room ? 322 : 430;
    lv_obj_t *column = list(88, across + 16);
    int height = n <= 2 ? 300 : 142, width = n == 1 ? across : (across - 8) / 2;
    for (int i = 0; i < n; i++) tile(column, i, width, height);
    if (room) {
        lv_obj_t *add = button(lv_screen_active(), DO_ADD, 0, LOOK_KEY, 366, 96, 100, 300);
        focusable(add);
        lv_obj_align(text(add, LV_SYMBOL_PLUS, &lv_font_montserrat_48, LV_SIZE_CONTENT), LV_ALIGN_CENTER, 0, -40);
        lv_obj_align(text(add, "Add\nremote", &kui_font_button, LV_SIZE_CONTENT), LV_ALIGN_CENTER, 0, 30);
    }
    if (ui.selected >= ui.count) ui.selected = ui.count - 1;
    if (ui.selected >= 0) {
        lv_obj_set_state(ui.items[ui.selected].obj, LV_STATE_CHECKED, true);
        lv_obj_update_layout(column);
        lv_obj_scroll_to_view(ui.items[ui.selected].obj, LV_ANIM_OFF);
    }
}

static void show_message(void)
{
    if (ui.message || !ui.message_until || ui.home) return;
    ui.message = box(lv_screen_active(), 137, 8, 228, 76);
    fill(ui.message, YELLOW, 30);
    lv_obj_t *o = text(ui.message, "Could not send\nTry again", &kui_font_button, 220);
    lv_obj_set_style_text_color(o, lv_color_hex(INK), 0);
    lv_obj_center(o);
    lv_obj_set_hidden(ui.title, true);
}

static void build(void)
{
    ui.dirty = false;
    // The finger's object is about to go, so this touch must not act on the new screen.
    if (ui.touch.down) {
        for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) lv_indev_wait_release(i);
        ui.touch.down = false;
    }
    lv_obj_t *screen = lv_screen_active();
    lv_obj_clean(screen);
    ui.count = 0;
    ui.title = ui.message = ui.lit = NULL;
    if (!ui.loaded) words("Opening remotes...", &kui_font_name, MUTED, 251, 205, 340);
    else if (ui.home) home_screen();
    else remote_screen();
    show_message();
}

// ---- input ----

static void open_home(void)
{
    ui.home = true;
    ui.dirty = true;
    ui.message_until = 0;
    if (ui.selected >= 0) ui.selected = ui.index;   // keep the D-pad on the remote just left
    ui.want_sync = true;
    sync();
}

static void open_remote(int index)
{
    ui.home = false;
    ui.index = index;
    ui.page = ui.cell = 0;
    ui.dirty = true;
    ui.message_until = 0;
}

static void act(const Item *item, Key key, bool held, uint32_t at)
{
    if (item->action == DO_SEND) {
        if (ui.busy < 0) send_press(item, key, held, at);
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
    case DO_OPEN: open_remote(item->arg); break;
    case DO_RESTORE:
        ui.restore_failed = false;
        ui.dirty = true;
        start((Job){.kind = JOB_RESTORE, .library = &ui.library});
        break;
    default: break;   // adding and learning come later
    }
}

static void leave(void)
{
    ui.touch.left = true;
    if (ui.touch.obj) lv_obj_set_state(ui.touch.obj, LV_STATE_PRESSED, false);
    if (ui.send.key == K_NONE) ui.send.held = false;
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
        // nor does a button light up if its signal could not go out
        ui.touch.dead = p.x >= EDGE_X || blocked() || (item >= 0 && ui.busy >= 0 && ui.items[item].action == DO_SEND);
        ui.touch.left = ui.touch.swiped = ui.touch.used = false;
        ui.touch.x = p.x;
        ui.touch.y = p.y;
        ui.touch.at = lv_tick_get();
        ui.touch.item = item;
        ui.touch.obj = item >= 0 ? o : NULL;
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
    if (!ui.home && ui.loaded && abs(dx) >= SWIPE_PX && abs(dx) > abs(dy)) {
        ui.touch.swiped = true;
        leave();
    } else if (ui.touch.obj && !ui.touch.left && !inside(ui.touch.obj, p)) leave();
    if (code != LV_EVENT_RELEASED) return;

    ui.touch.down = false;
    if (ui.send.key == K_NONE) ui.send.held = false;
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
    int next = ui.selected, add = ui.count > n ? n : -1;
    if (!n) next = key == K_UP ? 0 : key == K_DOWN ? ui.count - 1 : next;
    else if (next == add) next = key == K_LEFT ? (n > 1 ? 1 : 0) : next;
    else if (key == K_UP) next = next >= 2 ? next - 2 : next;
    else if (key == K_DOWN) next = next + 2 < n ? next + 2 : n - 1;
    else if (key == K_LEFT) next = next % 2 ? next - 1 : next;
    else if (next % 2 == 0 && next + 1 < n) next++;
    else if (add >= 0) next = add;
    select_item(ui.selected, next);
    ui.selected = next;
}

static void remote_key(Key key)
{
    Remote *r = current();
    if (!r->count) {
        if (key == K_BACK) open_home();
        else if (key == K_ACTION) feel(FEEL_PRESS);
        return;
    }
    if (is_grid()) {
        int first = 0, count = 0;
        while (ui.items[first].action != DO_SEND) first++;
        while (first + count < ui.count && ui.items[first + count].action == DO_SEND) count++;
        if (key == K_BACK) {
            if (!layout_pages(r)) open_home();
            else ui.page = 0, ui.dirty = true, feel(FEEL_PRESS);
        } else if (key == K_ACTION) act(&ui.items[first + ui.cell], key, false, lv_tick_get());
        else {   // two to a row
            int next = ui.cell + (key == K_LEFT ? -1 : key == K_RIGHT ? 1 : key == K_UP ? -2 : 2);
            if (next >= 0 && next < count) select_item(first + ui.cell, first + next), ui.cell = next;
        }
        return;
    }
    const char *id = layout_key(r, key);
    if (!id) {
        if (key == K_BACK) feel(FEEL_PRESS), open_home();
        return;
    }
    if (ui.busy >= 0) return;
    Item item = {.action = DO_SEND, .arg = find_button(r, id)};
    for (int i = 0; i < LAYOUTS[r->kind].count; i++)
        if (is(LAYOUTS[r->kind].slots[i].id, id)) item.repeats = LAYOUTS[r->kind].slots[i].repeats;
    for (int i = 0; i < ui.count; i++)
        if (ui.items[i].id && is(ui.items[i].id, id)) {
            ui.lit = ui.items[i].obj;
            ui.lit_key = key;
            lv_obj_set_state(ui.lit, LV_STATE_PRESSED, true);
        }
    act(&item, key, true, lv_tick_get());
}

void ui_key(Key key, bool pressed)
{
    if (key >= K_NONE) return;
    if (!pressed) {
        if (ui.send.key == key) ui.send.held = false;
        if (ui.lit && ui.lit_key == key) {
            lv_obj_set_state(ui.lit, LV_STATE_PRESSED, false);
            ui.lit = NULL;
        }
        return;
    }
    if (ui.dirty) build();
    if (!ui.loaded || blocked()) return;
    if (ui.home) home_key(key);
    else remote_key(key);
}

// ---- the app ----

void ui_answer(const Answer *answer)
{
    ui.busy = -1;
    if (answer->kind == JOB_SEND) {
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
            if (ui.lit) lv_obj_set_state(ui.lit, LV_STATE_PRESSED, false);
            feel(FEEL_FAILED);
            ui.message_until = ui.idle_at = deadline(MESSAGE_MS);
            show_message();
        }
    } else if (answer->kind == JOB_LOAD) {
        ui.loaded = ui.dirty = true;
        ui.store = answer->store;
    } else if (answer->kind == JOB_SYNC || answer->kind == JOB_RESTORE) {
        // a rebuild would drop a touch, so only for something new to show
        bool changed = answer->kind == JOB_RESTORE || answer->store.damaged != ui.store.damaged ||
                       answer->store.backup_failed != ui.store.backup_failed ||
                       answer->store.can_restore != ui.store.can_restore;
        ui.restore_failed = answer->kind == JOB_RESTORE && !answer->store.ok;
        bool ok = ui.store.ok;
        ui.store = answer->store;
        ui.store.ok = ok || answer->store.ok;
        if (changed && ui.home) ui.dirty = true;
    }
    if (ui.home) sync();
}

void ui_tick(void)
{
    if (ui.send.held && ui.send.again && lv_tick_elaps(ui.send.at) >= HOLD_MS) send_now();
    else if (ui.touch.down && !ui.touch.dead && !ui.touch.left && !ui.touch.used && ui.touch.item >= 0 &&
             ui.busy < 0 && lv_tick_elaps(ui.touch.at) >= HOLD_MS && ui.items[ui.touch.item].repeats) {
        lv_point_t p = {ui.touch.x, ui.touch.y};
        for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
            if (lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER) lv_indev_get_point(i, &p);
        if (abs(p.x - ui.touch.x) < STILL_PX && abs(p.y - ui.touch.y) < STILL_PX) {
            ui.touch.used = true;
            send_press(&ui.items[ui.touch.item], K_NONE, true, ui.touch.at);
        }
    }
    if (passed(ui.message_until)) {
        ui.message_until = 0;
        if (ui.message) {
            lv_obj_delete(ui.message);
            lv_obj_set_hidden(ui.title, false);
            ui.message = NULL;
        }
    }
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
    draw_icon(tv_pixels, tv_shape);
    draw_icon(fan_pixels, fan_shape);
    draw_icon(keys_pixels, keys_shape);
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);
    lv_obj_set_clickable(screen, true);
    lv_obj_set_press_lock(screen, true);   // a swipe from the background stays with it
    while (lv_obj_remove_event_cb(screen, touched)) {}
    listen_to(screen, -1);
    start((Job){.kind = JOB_LOAD, .library = &ui.library});
    build();
}
