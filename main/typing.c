// SPDX-License-Identifier: GPL-3.0-or-later
// The keyboard places its keys for an upright 410 x 502 screen. Its rows are kept, so that the D-pad
// still moves as it looks, and each row is laid out again across the wide screen. A touch on a key is
// passed on as a tap where the keyboard has that key.
//
// This relies on the Dot Keyboard's message layout: keys centred on y = 134 + 73 * row, five rows of which
// the last is Del, Next or Space, QWERTY or Keypad, and Done; x centred on 205; and the labels "Del",
// "Done", "Next", "Space", "QWERTY", "Keypad", "123", "ABC", "abc" and "Clear". test_keyboard_pinned in
// test/test_ui.c fails when any of that changes.
#include "typing.h"
#include "dot_keyboard.h"
#include "faces.h"
#include "teach.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#define ROWS_Y    98    // where the keyboard has its first row, and how far apart its rows are
#define ROWS_STEP 73
#define MIDDLE    205
#define TOP       68
#define STEP      67
#define HIGH      59
#define HALF      233   // half the width of the rows
#define FIELD_X   164
#define FIELD_W   260
#define ROOM      (FIELD_W - 36)   // for the text

typedef struct { char label[12]; int x, y, width; bool focused, pending; } Cap;

static struct {
    dot_keyboard kb;
    char value[LABEL_MAX], trimmed[LABEL_MAX];
    const char *hint, *error;
    Cap caps[DK_MAX_KEYS];
    lv_obj_t *keys[DK_MAX_KEYS], *field;
    int count, timer;   // timer: what is left of a pending letter, as the keyboard draws it
    bool qwerty, cased, up;
    uint32_t revision;
} k;

static void collect(void *context, const dk_item *item)
{
    (void)context;
    if (item->role == DK_TIMER) k.timer = item->width;
    if (item->role != DK_KEY && item->role != DK_PRIMARY) return;
    assert(k.count < DK_MAX_KEYS);
    Cap *c = &k.caps[k.count++];
    *c = (Cap){.x = item->x, .y = item->y, .width = item->width, .focused = item->focused, .pending = item->pending};
    snprintf(c->label, sizeof c->label, "%s", item->label);
}

static void read_keys(void)
{
    k.count = k.timer = 0;
    dk_draw(&k.kb, lv_tick_get(), NULL, collect, NULL);
}

static int row_of(const Cap *c) { return (c->y - ROWS_Y) / ROWS_STEP; }

void typing_reset(void) { k.qwerty = false; }

void typing_start(const char *hint, const char *text)
{
    static dk_config config = {.mode = DK_MESSAGE, .submit = "Done", .shortcuts = {".", "-", "+", "/"}};
    config.lowercase = true;
    config.qwerty = k.qwerty;
    bool ok = dk_open(&k.kb, &config, k.value, sizeof k.value);
    assert(ok);
    (void)ok;
    snprintf(k.value, sizeof k.value, "%s", text);
    dk_set_cursor(&k.kb, SIZE_MAX);
    k.hint = hint;
    k.error = NULL;
    k.cased = *text != 0;   // a name from before keeps its letters
    k.up = false;
}

// "abc" or "ABC". The symbols' way back to the letters is called "ABC" too, but has no "123" beside it.
static bool is_case_key(const char *label)
{
    if (!is(label, "abc") && !is(label, "ABC")) return false;
    for (int i = 0; i < k.count; i++)
        if (is(k.caps[i].label, "123")) return true;
    return false;
}

// ---- the field ----

static lv_obj_t *bar(lv_obj_t *parent, uint32_t colour, int x, int y, int w, int h)
{
    lv_obj_t *o = box(parent, x, y, w, h);
    fill(o, colour, 1);
    return o;
}

static int width_of(const char *s)
{
    lv_point_t size;
    lv_text_get_size(&size, s, &kui_font_button, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

static void show_field(bool pending)
{
    lv_obj_clean(k.field);
    int height = lv_font_get_line_height(&kui_font_button), top = (36 - height) / 2;
    fill(k.field, k.error ? YELLOW : KEY, 18);
    lv_obj_set_style_border_width(k.field, k.error ? 0 : 2, 0);
    lv_obj_set_style_border_color(k.field, lv_color_hex(RIM), 0);
    int rim = k.error ? 0 : 2;   // a border moves what is inside it
    char shown[LABEL_MAX + 2];
    const char *s = k.error ? k.error : *k.value ? k.value : k.hint;
    // the end of a long name is what is being typed
    snprintf(shown, sizeof shown, "%s", s);
    for (int cut = 1; width_of(shown) > ROOM && s[cut]; cut++) snprintf(shown, sizeof shown, "..%s", s + cut);
    uint32_t colour = k.error ? INK : *k.value ? TEXT : MUTED;
    // a letter that is still cycling is underlined, in the colour of the cursor it stands for
    char last[2] = {0};
    if (pending && !k.error && *k.value) {
        last[0] = shown[strlen(shown) - 1];
        shown[strlen(shown) - 1] = 0;
    }
    int head = *shown ? width_of(shown) : 0, tail = *last ? width_of(last) : 0;
    int x = (FIELD_W - head - tail) / 2;
    if (head) {
        lv_obj_t *label = text(k.field, shown, &kui_font_button, head);
        lv_obj_set_style_text_color(label, lv_color_hex(colour), 0);
        lv_obj_set_pos(label, x - rim, top - rim);
    }
    if (tail) {
        lv_obj_t *letter = text(k.field, last, &kui_font_button, tail);
        lv_obj_set_style_text_color(letter, lv_color_hex(YELLOW), 0);
        lv_obj_set_style_text_decor(letter, LV_TEXT_DECOR_UNDERLINE, 0);
        lv_obj_set_pos(letter, x + head - rim, top - rim);
    } else if (!k.error && *k.value) {
        bar(k.field, YELLOW, x + head + 3 - rim, 7 - rim, 2, 22);
    }
}

static bool any_pending(void)
{
    for (int i = 0; i < k.count; i++)
        if (k.caps[i].pending) return true;
    return false;
}

static lv_obj_t *timer_bar;

static void show_keys(void)
{
    for (int i = 0; i < k.count; i++) {
        lv_obj_set_state(k.keys[i], LV_STATE_CHECKED, k.caps[i].focused);
        lv_obj_set_state(k.keys[i], LV_STATE_USER_2, k.caps[i].pending);
    }
    bool pending = any_pending();
    show_field(pending);
    int width = pending ? k.timer * ROOM / 280 : 0;
    lv_obj_set_size(timer_bar, width, 3);
    lv_obj_set_x(timer_bar, FIELD_X + (FIELD_W - width) / 2);
}

// ---- the screen ----

static void key_face(lv_obj_t *o, const char *label)
{
    if (is(label, "Del")) put_word(o, LV_SYMBOL_BACKSPACE, &lv_font_montserrat_32);
    else put_word(o, label, strlen(label) > 1 && !(label[0] >= '0' && label[1] == ' ') ? &kui_font_button
                                                                                        : &kui_font_name);
    if (is(label, "Clear")) lv_obj_set_style_text_letter_space(lv_obj_get_child(o, 0), -1, 0);   // to fit
}

static Look look_of(const char *label)
{
    static const char *const tools[] = {"Next", "Space", "QWERTY", "Keypad", "123", "ABC", "abc", "Clear"};
    if (is(label, "Done")) return LOOK_ACTION;
    if (is(label, "Del")) return LOOK_RED;
    for (size_t i = 0; i < sizeof tools / sizeof tools[0]; i++)
        if (is(label, tools[i])) return LOOK_SOLID;
    return LOOK_KEY;
}

void typing_build(void)
{
    screen_arrow(TYPING_BACK);
    k.field = box(lv_screen_active(), FIELD_X, 12, FIELD_W, 36);
    timer_bar = bar(lv_screen_active(), YELLOW, FIELD_X, 52, 0, 3);
    read_keys();
    k.revision = dk_layout_revision(&k.kb);
    k.up = true;

    int widest = 0;
    for (int i = 0; i < k.count; i++) {
        int reach = abs(k.caps[i].x - MIDDLE) + k.caps[i].width / 2;
        if (row_of(&k.caps[i]) < 4 && reach > widest) widest = reach;
    }
    // The last row is between the corners, and its widths are for its words: QWERTY needs the most.
    static const struct { int x, width; } LAST[] = {{70, 68}, {144, 80}, {230, 118}, {354, 78}};
    int bottom = 0;
    for (int i = 0; i < k.count; i++) {
        const Cap *c = &k.caps[i];
        int row = row_of(c), width = c->width * HALF / widest - 1;
        int x = SCREEN_W / 2 + (c->x - MIDDLE) * HALF / widest - width / 2;
        if (row == 4) {
            assert(bottom < 4);
            x = LAST[bottom].x, width = LAST[bottom++].width;
        }
        // on QWERTY the case key and Clear, at the ends of a row, reach a little further out for their words
        if (k.qwerty && row == 2 && c->width > 40) width += 6, x -= c->x < MIDDLE ? 6 : 0;
        lv_obj_t *o = screen_button(i, look_of(c->label), x, TOP + row * STEP, width, HIGH);
        lv_obj_add_state(o, KEY_STATE);
        lv_obj_set_style_radius(o, 14, 0);
        // what the D-pad is on: blue, the colour of the button that types it
        lv_obj_set_style_bg_color(o, lv_color_hex(COLOR_BLUE), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_CHECKED);
        lv_obj_set_style_border_color(o, lv_color_hex(TEXT), LV_STATE_CHECKED);
        lv_obj_set_style_border_width(o, 3, LV_STATE_CHECKED);
        lv_obj_set_style_text_color(o, lv_color_hex(0xFFFFFF), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(o, lv_color_hex(YELLOW), LV_STATE_USER_2);
        lv_obj_set_style_border_width(o, 3, LV_STATE_USER_2);
        key_face(o, c->label);
        k.keys[i] = o;
    }
    show_keys();
}

// A name starts with a capital until the case key says otherwise.
static void capital(void)
{
    if (!k.cased && k.value[0] >= 'a' && k.value[0] <= 'z') k.value[0] -= 'a' - 'A';
}

// New keys need a new screen; anything else changes what is there, so that the next touch is not lost.
static void changed(void)
{
    capital();
    k.qwerty = dk_is_qwerty(&k.kb);
    if (dk_layout_revision(&k.kb) != k.revision) {
        k.up = false;
        screen_changed();
        return;
    }
    if (!k.up) return;
    read_keys();
    show_keys();
}

static Typing result(dk_result r)
{
    if (r == DK_CANCEL) return TYPING_CANCEL;
    if (r == DK_IDLE) return TYPING_GOES_ON;
    k.error = NULL;
    changed();
    return r == DK_SUBMIT ? TYPING_DONE : TYPING_GOES_ON;
}

Typing typing_tap(int what)
{
    if (what == TYPING_BACK) return TYPING_CANCEL;
    if (what < 0 || what >= k.count) return TYPING_GOES_ON;
    Cap c = k.caps[what];
    if (is_case_key(c.label)) k.cased = true;
    return result(dk_tap(&k.kb, c.x, c.y, lv_tick_get()));
}

Typing typing_key(Key key)
{
    static const dk_button buttons[] = {[K_UP] = DK_UP,         [K_DOWN] = DK_DOWN,
                                        [K_LEFT] = DK_LEFT,     [K_RIGHT] = DK_RIGHT,
                                        [K_ACTION] = DK_ACCEPT, [K_BACK] = DK_BACK};
    for (int i = 0; key == K_ACTION && i < k.count; i++)
        if (k.caps[i].focused && is_case_key(k.caps[i].label)) k.cased = true;
    return result(dk_press(&k.kb, buttons[key], lv_tick_get()));
}

void typing_tick(void)
{
    if (k.up && dk_tick(&k.kb, lv_tick_get())) changed();
}

const char *typing_text(void)
{
    const char *from = k.value;
    while (*from == ' ') from++;
    size_t n = strlen(from);
    while (n && from[n - 1] == ' ') n--;
    snprintf(k.trimmed, sizeof k.trimmed, "%.*s", (int)n, from);
    return k.trimmed;
}

void typing_error(const char *message)
{
    k.error = message;
    if (k.up) show_keys();
}
