// SPDX-License-Identifier: GPL-3.0-or-later
#include "faces.h"
#include <stdio.h>

lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

#define SHRINK  3     // how far a button's edges draw in under the finger
#define EASE_MS 80    // and take to come back

// It draws in at once under the finger, and eases back.
void give(lv_obj_t *o)
{
    static const lv_style_prop_t size[] = {LV_STYLE_TRANSFORM_WIDTH, LV_STYLE_TRANSFORM_HEIGHT, 0};
    static lv_style_transition_dsc_t back, at_once;
    static lv_style_t eases;
    static bool made;
    if (!made) {
        lv_style_transition_dsc_init(&back, size, lv_anim_path_ease_out, EASE_MS, 0, NULL);
        lv_style_transition_dsc_init(&at_once, size, lv_anim_path_linear, 0, 0, NULL);
        lv_style_init(&eases);
        lv_style_set_transition(&eases, &back);
        made = true;
    }
    lv_obj_set_style_transform_width(o, -SHRINK, LV_STATE_PRESSED);
    lv_obj_set_style_transform_height(o, -SHRINK, LV_STATE_PRESSED);
    lv_obj_set_style_transition(o, &at_once, LV_STATE_PRESSED);
    // added, not local: LVGL takes a property's time from the first style that names it, and local ones come first
    lv_obj_add_style(o, &eases, 0);
}

void fill(lv_obj_t *o, uint32_t colour, int radius)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(colour), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
}

lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, int width)
{
    lv_obj_t *o = lv_label_create(parent);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(o, width);
    lv_label_set_text(o, s);
    return o;
}

int text_width(const char *s, const lv_font_t *font)
{
    lv_point_t size;
    lv_text_get_size(&size, s, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

int name_text(lv_obj_t *parent, const char *s, const lv_font_t *font, int width, int lines, lv_obj_t **out)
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

#define HEADLINE_TOP 88

void headline(const char *s)
{
    lv_point_t size;
    lv_text_get_size(&size, s, &kui_font_title, 0, 0, 420, LV_TEXT_FLAG_NONE);
    words(s, &kui_font_title, skin->text, SCREEN_W / 2, HEADLINE_TOP + size.y / 2, 420);
}

lv_obj_t *words(const char *s, const lv_font_t *font, uint32_t colour, int x, int y, int width)
{
    lv_obj_t *o = text(lv_screen_active(), s, font, width);
    lv_obj_set_style_text_color(o, lv_color_hex(colour), 0);
    lv_obj_align(o, LV_ALIGN_CENTER, x - SCREEN_W / 2, y - SCREEN_H / 2);
    return o;
}

void choosable(lv_obj_t *o)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(skin->blue), LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_CHECKED);
    lv_obj_set_style_text_color(o, lv_color_hex(skin->mark_text), LV_STATE_CHECKED);
}

#define SIGN_GAP 4   // between a sign and what it is for

void put_icon(lv_obj_t *o, const lv_image_dsc_t *source)
{
    lv_obj_center(icon_on(o, source));
}

void put_word(lv_obj_t *o, const char *s, const lv_font_t *font)
{
    lv_obj_center(text(o, s, font, LV_SIZE_CONTENT));
}

static void offset(lv_obj_t *o, int x, int y) { lv_obj_align(o, LV_ALIGN_CENTER, x, y); }

void more_face(lv_obj_t *o) { put_icon(o, icon(ICON_MORE)); }

void named_face(lv_obj_t *o, const char *name, int width)
{
    lv_obj_t *label;
    name_text(o, name, &kui_font_button, width - 20, 2, &label);
    lv_obj_center(label);
}

// The icon a named button of r shows, or NULL for its word: two that would look alike both say theirs.
static const lv_image_dsc_t *picture_of(const Remote *r, const char *id)
{
    bool alone;
    const lv_image_dsc_t *source = icon_for(id, id + 2, &alone);
    for (int i = 0; source && i < r->count; i++) {
        const char *other = r->buttons[i].id;
        if (!strncmp(other, "x:", 2) && !is(other, id) && icon_for(other, other + 2, &alone) == source &&
            icon_sign(other + 2) == icon_sign(id + 2))
            return NULL;
    }
    return source;
}

#define RING_ROOM 9   // the ring and the glass between it and a coloured key

// A coloured key: the colour and its initial, for colour is never the only signal. The face is its own box,
// so that it can draw in under the D-pad's ring and leave glass between them; nothing moves.
static void coloured_key(lv_obj_t *o, Dot dot)
{
    bool dark = skin - SKINS < 5;
    const struct { uint32_t fill, ink; const char *initial; } KEYS[] = {
        [DOT_RED] = {skin->red, skin->mark_text, "R"},
        [DOT_GREEN] = {skin->green, dark ? skin->bg : skin->mark_text, "G"},
        [DOT_YELLOW] = {skin->yellow, dark ? skin->bg : skin->text, "Y"},
        [DOT_BLUE] = {skin->blue, skin->mark_text, "B"},
    };
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_STATE_PRESSED);
    lv_obj_t *key = box(o, 0, 0, lv_obj_get_style_width(o, 0), lv_obj_get_style_height(o, 0));
    lv_obj_center(key);
    fill(key, KEYS[dot].fill, PLACED_RADIUS);
    lv_obj_set_style_bg_color(key, lv_color_hex(skin->text), LV_STATE_PRESSED);
    lv_obj_set_style_transform_width(key, -RING_ROOM, LV_STATE_CHECKED);
    lv_obj_set_style_transform_height(key, -RING_ROOM, LV_STATE_CHECKED);
    give(key);
    // under a finger inside the ring it draws in from there
    lv_obj_set_style_transform_width(key, -RING_ROOM - SHRINK, LV_STATE_CHECKED | LV_STATE_PRESSED);
    lv_obj_set_style_transform_height(key, -RING_ROOM - SHRINK, LV_STATE_CHECKED | LV_STATE_PRESSED);
    lv_obj_t *letter = text(o, KEYS[dot].initial, &kui_font_title, LV_SIZE_CONTENT);
    lv_obj_set_style_text_color(letter, lv_color_hex(KEYS[dot].ink), 0);
    lv_obj_set_style_text_color(letter, lv_color_hex(skin->bg), LV_STATE_PRESSED);
    lv_obj_center(letter);
}

void named_key(lv_obj_t *o, const Remote *r, const char *id, int width)
{
    Dot dot = icon_dot(id + 2);
    if (dot != DOT_NONE) {
        coloured_key(o, dot);
        return;
    }
    const lv_image_dsc_t *source = picture_of(r, id);
    int sign = icon_sign(id + 2);
    if (!source) named_face(o, id + 2, width);
    else if (!sign) put_icon(o, source);
    else {
        offset(icon_on(o, source), -(44 + SIGN_GAP) / 2, 0);
        offset(icon_on(o, icon(sign > 0 ? ICON_PLUS_SIGN : ICON_MINUS_SIGN)), (40 + SIGN_GAP) / 2, 0);
    }
}

// ---- the faces of a remote's buttons ----

const char *rocker(const char *id, bool *up)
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

// What a rocker changes, between its + and -: an icon, or else a word.
static lv_obj_t *middle(lv_obj_t *o, const char *id)
{
    bool alone, up;
    const lv_image_dsc_t *source = icon_for(id, "", &alone);
    if (source) return icon_on(o, source);
    const char *word = rocker(id, &up);
    return text(o, is(word, "Ch") ? "CH" : word, &kui_font_button, LV_SIZE_CONTENT);
}

#define SIGN_FROM_END 40   // the middle of a joined rocker's + or -, from the end it is at
#define PILL          44
static char SMALL_SIGN;   // tags what a rocker changes, on each half

// Makes the button o, the cell mine, one half of a shape it shares with the cell other. What the pair
// changes is picture, or else word.
static void joined(lv_obj_t *o, const Placed *mine, const Placed *other, bool plus, const lv_image_dsc_t *picture,
                   const char *word)
{
    const Placed *above = mine->y < other->y ? mine : other, *below = above == mine ? other : mine;
    bool up = above == mine;
    int top = above->y, bottom = below->y + below->h, mid = (above->y + above->h + below->y) / 2;
    int from = up ? top : mid, high = (up ? mid : bottom) - from;
    // to be touched: its half of the whole, the gap going to the nearer one
    lv_obj_set_y(o, from);
    lv_obj_set_height(o, high);
    lv_obj_add_state(o, LV_STATE_USER_4);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_STATE_PRESSED);
    lv_obj_set_style_transform_width(o, 0, LV_STATE_PRESSED);
    lv_obj_set_style_transform_height(o, 0, LV_STATE_PRESSED);
    // to be seen: the whole shape in this half's colours, cut off at the middle
    lv_obj_t *shape = box(o, 0, top - from, mine->w, bottom - top);
    lv_style_value_t v;
    lv_obj_get_local_style_prop(o, LV_STYLE_BG_COLOR, &v, 0);
    fill(shape, lv_color_to_u32(v.color) & 0xFFFFFF, PILL);
    static const lv_state_t states[] = {LV_STATE_CHECKED, LV_STATE_PRESSED};
    for (int i = 0; i < 2; i++)
        if (lv_obj_get_local_style_prop(o, LV_STYLE_BG_COLOR, &v, states[i]) == LV_STYLE_RES_FOUND)
            lv_obj_set_style_bg_color(shape, v.color, states[i]);
    offset(icon_on(o, icon(plus ? ICON_PLUS_SIGN : ICON_MINUS_SIGN)), 0,
           (up ? SIGN_FROM_END : high - SIGN_FROM_END) - high / 2);
    lv_obj_t *small;
    if (picture) small = icon_on(o, picture);
    else {
        small = text(o, word, &kui_font_button, LV_SIZE_CONTENT);
        lv_point_t size;
        lv_text_get_size(&size, word, &kui_font_button, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x > mine->w - 16) {
            lv_label_set_long_mode(small, LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_size(small, mine->w - 16, lv_font_get_line_height(&kui_font_button));
        }
    }
    lv_obj_set_user_data(small, &SMALL_SIGN);
    offset(small, 0, (top + bottom) / 2 - from - high / 2);
}

void rocker_half(lv_obj_t *o, const Placed *mine, const Placed *other)
{
    bool plus, alone;
    const char *word = rocker(mine->slot->id, &plus);
    const lv_image_dsc_t *picture = icon_for(mine->slot->id, "", &alone);
    joined(o, mine, other, plus, picture, is(word, "Ch") ? "CH" : word);
}

// ---- pairs of named buttons ----

// The words of stem but the first that says what the quantity is: whose it is. Else all of it.
static void whose(const char *stem, Quantity what, char out[LABEL_MAX])
{
    size_t used = 0;
    bool dropped = false;
    out[0] = 0;
    for (const char *p = stem; *p; p += strcspn(p, " "), p += strspn(p, " ")) {
        char word[LABEL_MAX], rest[LABEL_MAX];
        snprintf(word, sizeof word, "%.*s up", (int)strcspn(p, " "), p);
        if (!dropped && pair_stem(word, rest) == what) {
            dropped = true;
            continue;
        }
        used += (size_t)snprintf(out + used, LABEL_MAX - used, "%s%.*s", used ? " " : "", (int)strcspn(p, " "), p);
    }
    if (!used) snprintf(out, LABEL_MAX, "%s", *stem ? stem : "Light");
}

// Whether another pair of r changes the same quantity as the one with its halves at a and b.
static bool another_like(const Remote *r, int a, int b, Quantity what)
{
    for (int i = 0; i < r->count; i++) {
        bool up;
        char stem[LABEL_MAX];
        if (i == a || i == b || strncmp(r->buttons[i].id, "x:", 2) || button_pair(r, i, &up) < 0) continue;
        if (pair_stem(r->buttons[i].id + 2, stem) == what) return true;
    }
    return false;
}

void pair_face(lv_obj_t *o, const Remote *r, int at, const Placed *mine, const Placed *other)
{
    bool plus, alone;
    int partner = button_pair(r, at, &plus);
    char stem[LABEL_MAX], word[LABEL_MAX];
    Quantity what = pair_stem(button_label(r->kind, r->buttons[at].id), stem);
    static const char *const LIKE[] = {[Q_VOLUME] = "vol_up", [Q_SPEED] = "speed_up", [Q_LIGHT] = "brighter"};
    const lv_image_dsc_t *picture = NULL;
    if (what != Q_OTHER && another_like(r, at, partner, what)) whose(stem, what, word);
    else if (what == Q_CHANNEL) snprintf(word, sizeof word, "CH");
    else if (what == Q_BASS) snprintf(word, sizeof word, "Bass");
    else if (what == Q_OTHER) snprintf(word, sizeof word, "%s", stem);
    else picture = icon_for(LIKE[what], "", &alone);
    joined(o, mine, other, plus, picture, word);
}

void pair_label(const Remote *r, int at, char out[LABEL_MAX + 4])
{
    char stem[LABEL_MAX];
    pair_stem(button_label(r->kind, r->buttons[at].id), stem);
    snprintf(out, LABEL_MAX + 4, "%s + -", *stem ? stem : "Light");
}

#define ASIDE  22    // how far a word moves to lie wholly in the other half
#define SHORT  130   // half a shape under this has no such room for an icon

void pair_settle(lv_obj_t *plus, lv_obj_t *minus)
{
    int to = lv_obj_has_state(plus, LV_STATE_CHECKED) ? ASIDE
           : lv_obj_has_state(minus, LV_STATE_CHECKED) ? -ASIDE : 0;
    lv_obj_t *half[] = {plus, minus};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *small = small_sign(half[i]);
        bool none = to && lv_obj_check_type(small, &lv_image_class) && lv_obj_get_style_height(half[i], 0) < SHORT;
        lv_obj_set_hidden(small, none);
        lv_obj_set_style_translate_y(small, to, 0);
    }
}

lv_obj_t *small_sign(lv_obj_t *half)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(half); i++) {
        lv_obj_t *o = lv_obj_get_child(half, (int32_t)i);
        if (lv_obj_get_user_data(o) == &SMALL_SIGN) return o;
    }
    return NULL;
}

const Placed *other_half(const Placed *p, int n, const Placed *mine)
{
    bool up, other_up;
    const char *quantity = mine->slot ? rocker(mine->slot->id, &up) : NULL;
    for (int i = 0; quantity && i < n; i++) {
        const char *its = p[i].slot ? rocker(p[i].slot->id, &other_up) : NULL;
        if (its && is(its, quantity) && other_up != up && p[i].x == mine->x && p[i].w == mine->w) return &p[i];
    }
    return NULL;
}

void face(lv_obj_t *o, const Slot *slot)
{
    int high = lv_obj_get_style_height(o, 0), wide = lv_obj_get_style_width(o, 0);
    bool alone, up;
    const lv_image_dsc_t *source = icon_for(slot->id, slot->label, &alone);
    const char *quantity = rocker(slot->id, &up);
    if (quantity) {   // half a rocker by itself: what it changes, beside + or -, or above it
        lv_obj_t *what = middle(o, slot->id), *sign = icon_on(o, icon(up ? ICON_PLUS_SIGN : ICON_MINUS_SIGN));
        lv_point_t size = {40, 40};
        if (!source)
            lv_text_get_size(&size, lv_label_get_text(what), &kui_font_button, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x + SIGN_GAP + 44 <= wide) {
            offset(what, -(44 + SIGN_GAP) / 2, 0);
            offset(sign, (size.x + SIGN_GAP) / 2, 0);
        } else {
            offset(what, 0, high < 90 ? -14 : -20);
            offset(sign, 0, high < 90 ? 14 : 18);
        }
        return;
    }
    if (alone) {
        put_icon(o, source);
        return;
    }
    put_word(o, is(slot->id, "warmer") ? "Warm" : is(slot->id, "cooler") ? "Cool"
                : !strncmp(slot->id, "speed_", 6) ? slot->id + 6 : slot->label, &kui_font_button);
}

int find(const Placed *p, int n, const char *id)
{
    for (int i = 0; i < n; i++)
        if (p[i].slot && is(p[i].slot->id, id)) return i;
    return -1;
}

void focusable(lv_obj_t *o)
{
    lv_obj_set_style_radius(o, 32, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(skin->accent), LV_STATE_CHECKED);
    lv_obj_set_style_border_width(o, 5, LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(o, 5, 0);   // gives way to the ring, so nothing inside moves
    lv_obj_set_style_pad_all(o, 0, LV_STATE_CHECKED);
}

