// SPDX-License-Identifier: GPL-3.0-or-later
#include "faces.h"
#include <math.h>
#include <stdio.h>

// ---- icons the kit does not have, drawn once ----

enum { ICON_W = 48, ICON_H = 44 };
static uint8_t tv_pixels[ICON_W * ICON_H], fan_pixels[ICON_W * ICON_H], keys_pixels[ICON_W * ICON_H];
static uint8_t rewind_pixels[ICON_W * ICON_H], forward_pixels[ICON_W * ICON_H];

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

// Two triangles to the right, each the size and roundness of the play in play/pause beside them.
static bool forward_shape(float x, float y)
{
    const float wide = 23, tall = 16, round = 3;   // tall: half of the height
    for (float left = -wide; left < wide; left += wide) {
        // inside the triangle drawn in by the rounding, or within that of its edge
        float u = x - left, v = fabsf(y);
        float slope = tall / wide, length = sqrtf(1 + slope * slope);
        float past_back = round - u, past_side = (v - (tall - slope * u)) / length + round;
        float dx = past_back > 0 ? past_back : 0, dy = past_side > 0 ? past_side : 0;
        if (u >= 0 && u <= wide && dx * dx + dy * dy <= round * round) return true;
    }
    return false;
}

static bool rewind_shape(float x, float y) { return forward_shape(-x, y); }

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
static const lv_image_dsc_t rewind_icon = ICON(rewind_pixels), forward_icon = ICON(forward_pixels);

const lv_image_dsc_t *kind_icon(Kind kind)
{
    static const lv_image_dsc_t *const icons[KIND_COUNT] = {
        [TV] = &tv_icon, [SOUNDBAR] = &kui_glyph_spk2_40, [FAN] = &fan_icon,
        [LIGHTS] = &kui_glyph_sun3_40, [OTHER] = &keys_icon,
    };
    return icons[kind];
}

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

lv_obj_t *words(const char *s, const lv_font_t *font, uint32_t colour, int x, int y, int width)
{
    lv_obj_t *o = text(lv_screen_active(), s, font, width);
    lv_obj_set_style_text_color(o, lv_color_hex(colour), 0);
    lv_obj_align(o, LV_ALIGN_CENTER, x - SCREEN_W / 2, y - SCREEN_H / 2);
    return o;
}

lv_obj_t *image(lv_obj_t *parent, const lv_image_dsc_t *source, uint32_t colour, uint32_t pressed)
{
    lv_obj_t *o = lv_image_create(parent);
    lv_image_set_src(o, source);
    lv_obj_set_style_image_recolor(o, lv_color_hex(colour), 0);
    lv_obj_set_style_image_recolor(o, lv_color_hex(pressed), LV_STATE_PRESSED);
    lv_obj_set_style_image_recolor_opa(o, LV_OPA_COVER, 0);
    return o;
}

void put_icon(lv_obj_t *o, const lv_image_dsc_t *source, uint32_t colour)
{
    lv_obj_center(image(o, source, colour, INK));
}

void put_word(lv_obj_t *o, const char *s, const lv_font_t *font)
{
    lv_obj_center(text(o, s, font, LV_SIZE_CONTENT));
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

void face(lv_obj_t *o, const Slot *slot)
{
    static const struct { const char *id, *symbol; } SYMBOLS[] = {
        {"up", LV_SYMBOL_UP},       {"down", LV_SYMBOL_DOWN},  {"left", LV_SYMBOL_LEFT},
        {"right", LV_SYMBOL_RIGHT}, {"home", LV_SYMBOL_HOME},  {"play", LV_SYMBOL_PLAY " " LV_SYMBOL_PAUSE},
        {"pause", LV_SYMBOL_PAUSE},
    };
    const char *id = slot->id;
    bool up;
    const char *quantity = rocker(id, &up);
    if (quantity) {
        // a short box, as on a teaching key with its wave under it, gets a smaller sign
        bool low = lv_obj_get_style_height(o, 0) < 100;
        lv_obj_align(text(o, quantity, &kui_font_button, LV_SIZE_CONTENT), LV_ALIGN_CENTER, 0, low ? -20 : -26);
        lv_obj_align(text(o, up ? LV_SYMBOL_PLUS : LV_SYMBOL_MINUS,
                          low ? &lv_font_montserrat_32 : &lv_font_montserrat_48, LV_SIZE_CONTENT),
                     LV_ALIGN_CENTER, 0, low ? 10 : 17);
        return;
    }
    if (is(id, "power")) { put_icon(o, &kui_glyph_power_40, lv_color_to_u32(lv_obj_get_style_text_color(o, 0))); return; }
    if (is(id, "mute")) { put_icon(o, &kui_glyph_spk0_40, lv_color_to_u32(lv_obj_get_style_text_color(o, 0))); return; }
    if (is(id, "rewind") || is(id, "forward")) {
        put_icon(o, is(id, "rewind") ? &rewind_icon : &forward_icon,
                 lv_color_to_u32(lv_obj_get_style_text_color(o, 0)));
        return;
    }
    for (size_t i = 0; i < sizeof SYMBOLS / sizeof SYMBOLS[0]; i++)
        if (is(id, SYMBOLS[i].id)) { put_word(o, SYMBOLS[i].symbol, &lv_font_montserrat_32); return; }
    if (!strncmp(id, "speed_", 6)) put_word(o, id + 6, &kui_font_title);
    else put_word(o, is(id, "warmer") ? "Warm" : is(id, "cooler") ? "Cool" : slot->label, &kui_font_button);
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
        fill(box(screen, column->x, top, column->w, bottom - top), SOLID, 30);
    }
    if (row && (at[3] || at[4])) {
        int left = at[3] ? at[3]->x : column ? column->x : row->x;
        int right = at[4] ? at[4]->x + at[4]->w : column ? column->x + column->w : row->x + row->w;
        fill(box(screen, left, row->y, right - left, row->h), SOLID, 30);
    }
    return true;
}

void focusable(lv_obj_t *o)
{
    lv_obj_set_style_radius(o, 32, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(YELLOW), LV_STATE_CHECKED);
    lv_obj_set_style_border_width(o, 5, LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(o, 3, 0);   // gives way to the border, so nothing inside moves
    lv_obj_set_style_pad_all(o, 0, LV_STATE_CHECKED);
}

void faces_init(void)
{
    draw_icon(tv_pixels, tv_shape);
    draw_icon(fan_pixels, fan_shape);
    draw_icon(keys_pixels, keys_shape);
    draw_icon(forward_pixels, forward_shape);
    draw_icon(rewind_pixels, rewind_shape);
}
