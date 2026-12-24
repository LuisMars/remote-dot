// SPDX-License-Identifier: GPL-3.0-or-later
#include "faces.h"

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
    lv_obj_set_style_border_color(o, lv_color_hex(skin->text), LV_STATE_CHECKED);
    lv_obj_set_style_text_color(o, lv_color_hex(skin->mark_text), LV_STATE_CHECKED);
}

void put_icon(lv_obj_t *o, const lv_image_dsc_t *source)
{
    lv_obj_center(icon_on(o, source));
}

void put_word(lv_obj_t *o, const char *s, const lv_font_t *font)
{
    lv_obj_center(text(o, s, font, LV_SIZE_CONTENT));
}

#define ICON_GAP 2

static void offset(lv_obj_t *o, int x, int y) { lv_obj_align(o, LV_ALIGN_CENTER, x, y); }

void icon_word(lv_obj_t *o, const lv_image_dsc_t *source, const char *word, const lv_font_t *font)
{
    int high = (int)source->header.h, line = lv_font_get_line_height(font);
    offset(icon_on(o, source), 0, -(line + ICON_GAP) / 2);
    offset(text(o, word, font, LV_SIZE_CONTENT), 0, (high + ICON_GAP) / 2);
}

void more_face(lv_obj_t *o) { icon_word(o, icon(ICON_MORE), "More", &kui_font_button); }

void named_face(lv_obj_t *o, const char *id, const char *name, int width)
{
    bool alone;
    const lv_image_dsc_t *source = icon_for(id, name, &alone);
    lv_obj_t *label;
    int height = name_text(o, name, &kui_font_button, width - 20, source ? 1 : 2, &label);
    if (!source) {
        lv_obj_center(label);
        return;
    }
    lv_obj_t *picture = icon_on(o, source);
    offset(picture, 0, -(height + ICON_GAP) / 2);
    offset(label, 0, ((int)source->header.h + ICON_GAP) / 2);
    const uint32_t COLOURS[] = {[DOT_RED] = skin->red, [DOT_GREEN] = skin->green, [DOT_YELLOW] = skin->yellow,
                                [DOT_BLUE] = skin->blue};
    Dot dot = icon_dot(name);
    if (dot != DOT_NONE) fill(box(picture, 6, 6, 28, 28), COLOURS[dot], LV_RADIUS_CIRCLE);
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

void square_end(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_area_t a, whole;
    lv_obj_get_coords(o, &whole);
    // as it is drawn: smaller while pressed
    lv_area_increase(&whole, lv_obj_get_style_transform_width(o, LV_PART_MAIN),
                     lv_obj_get_style_transform_height(o, LV_PART_MAIN));
    a = whole;
    if (lv_event_get_user_data(e)) a.y1 = (a.y1 + a.y2) / 2;   // the top half squares its bottom
    else a.y2 = (a.y1 + a.y2) / 2;
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_color = lv_obj_get_style_bg_color(o, LV_PART_MAIN);
    rect.radius = 12;
    rect.border_color = lv_obj_get_style_border_color(o, LV_PART_MAIN);
    rect.border_width = lv_obj_get_style_border_width(o, LV_PART_MAIN);
    // the whole button with small corners, seen only where the halves meet
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t clip = layer->_clip_area;
    if (a.y1 > layer->_clip_area.y1) layer->_clip_area.y1 = a.y1;
    if (a.y2 < layer->_clip_area.y2) layer->_clip_area.y2 = a.y2;
    if (layer->_clip_area.y1 <= layer->_clip_area.y2) lv_draw_rect(layer, &rect, &whole);
    layer->_clip_area = clip;
}

#define ICON_WORD_H 68    // the height an icon needs to keep its word under it
#define ROCKER_TALL 124   // and half a rocker to be spread out

void face(lv_obj_t *o, const Slot *slot)
{
    int high = lv_obj_get_style_height(o, 0), wide = lv_obj_get_style_width(o, 0);
    bool alone, up;
    const lv_image_dsc_t *source = icon_for(slot->id, slot->label, &alone);
    const char *quantity = rocker(slot->id, &up);
    const lv_font_t *font = &kui_font_button;
    if (quantity) {   // the large sign beside the icon, and the word under the two where there is room
        bool word = high >= ICON_WORD_H;
        int apart = high >= ROCKER_TALL ? 8 : 0, y = word ? -12 - apart : 0;
        offset(icon_on(o, source), -21, y);
        offset(icon_on(o, icon(up ? ICON_PLUS_SIGN : ICON_MINUS_SIGN)), 17, y);
        if (word) offset(text(o, quantity, font, LV_SIZE_CONTENT), 0, 22 + apart);
        return;
    }
    const char *word = is(slot->id, "warmer") ? "Warm" : is(slot->id, "cooler") ? "Cool"
                     : !strncmp(slot->id, "speed_", 6) ? slot->id + 6 : slot->label;
    if (!source) {
        put_word(o, word, font);
        return;
    }
    lv_point_t size;
    lv_text_get_size(&size, word, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    bool room = high >= ICON_WORD_H && size.x <= wide - 8;
    // a number or "OK" says more than its icon, where only one of them fits
    if (!alone && !room && (is(slot->id, "ok") || !strncmp(slot->id, "speed_", 6))) put_word(o, word, font);
    else if (alone || !room) put_icon(o, source);
    else icon_word(o, source, word, font);
}

int find(const Placed *p, int n, const char *id)
{
    for (int i = 0; i < n; i++)
        if (p[i].slot && is(p[i].slot->id, id)) return i;
    return -1;
}

bool pad(const Placed *p, int n)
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
        fill(box(screen, column->x, top, column->w, bottom - top), skin->solid, 30);
    }
    if (row && (at[3] || at[4])) {
        int left = at[3] ? at[3]->x : column ? column->x : row->x;
        int right = at[4] ? at[4]->x + at[4]->w : column ? column->x + column->w : row->x + row->w;
        fill(box(screen, left, row->y, right - left, row->h), skin->solid, 30);
    }
    return true;
}

void focusable(lv_obj_t *o)
{
    lv_obj_set_style_radius(o, 32, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(skin->notice), LV_STATE_CHECKED);
    lv_obj_set_style_border_width(o, 5, LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(o, 3, 0);   // gives way to the border, so nothing inside moves
    lv_obj_set_style_pad_all(o, 0, LV_STATE_CHECKED);
}

