// SPDX-License-Identifier: GPL-3.0-or-later
// The real UI on a native LVGL display. submit() records the job and the test supplies answers.
#include "app.h"
#include "faces.h"
#include "icons.h"
#include "pick.h"
#include "rest.h"
#include "skin.h"
#include "teach.h"
#include "typing.h"
#include "dot_keyboard.h"
#include "lvgl.h"
#include "src/misc/lv_text_private.h"
#include <assert.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static uint32_t pixels[SCREEN_H][SCREEN_W];
static lv_indev_t *pointer;
static lv_indev_data_t sample;
static Job last;
static int jobs, listen_cancels, feels[FEEL_IDLE + 1];
static const char *dir;
static bool out;   // a job is waiting for its answer
static Library *library;
static bool radio = true;   // the link to the infrared hardware
static bool reader = true;  // and the tag reader

static Remote *half_restored;

void submit(Job job)
{
    assert(!out);   // one outstanding job
    out = true;
    if (job.library) library = job.library;
    last = job;
    jobs++;
    if (job.kind == JOB_RESTORE && half_restored) {
        job.library->items[0] = half_restored;
        job.library->count = 1;
    }
}
void cancel_listen(void) { listen_cancels++; }
bool ir_ready(void) { return radio; }
bool tags_readable(void) { return reader; }
void feel(Feel what) { feels[what]++; }

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *data)
{
    (void)area, (void)data;
    lv_display_flush_ready(display);
}

static void read_touch(lv_indev_t *device, lv_indev_data_t *data)
{
    (void)device;
    *data = sample;
}

// LVGL draws less, without a word, once its memory runs out: better to stop.
static void memory_left(void)
{
    lv_mem_monitor_t m;
    lv_mem_monitor(&m);
    if (m.free_biggest_size >= 64 * 1024) return;
    puts("LVGL is out of memory");
    abort();
}

static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 10) {
        lv_tick_inc(10);
        ui_tick();
        lv_timer_handler();
        lv_obj_update_layout(lv_screen_active());
    }
    memory_left();
}

static void touch(int x, int y, bool pressed)
{
    sample.point = (lv_point_t){x, y};
    sample.state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    lv_indev_read(pointer);
    run(10);
}

static void tap(int x, int y)
{
    touch(x, y, true);
    touch(x, y, false);
}

static void key(Key k)
{
    ui_key(k, true);
    run(10);
    ui_key(k, false);
    run(10);
}

static void answer(bool ok)
{
    Answer a = {.kind = last.kind, .ok = ok, .store = {.ok = ok}};
    out = false;
    ui_answer(&a);
    run(10);
}

// A screenshot with the glass's rounded corners masked in grey.
static void capture(const char *name)
{
    char path[256];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    FILE *f = fopen(path, "wb");
    assert(f);
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            int dx = x < CORNER ? CORNER - x : x >= SCREEN_W - CORNER ? x - (SCREEN_W - CORNER - 1) : 0;
            int dy = y < CORNER ? CORNER - y : y >= SCREEN_H - CORNER ? y - (SCREEN_H - CORNER - 1) : 0;
            uint32_t c = dx * dx + dy * dy > CORNER * CORNER ? 0x3c3c42 : pixels[y][x];
            fputc(c >> 16 & 255, f), fputc(c >> 8 & 255, f), fputc(c & 255, f);
        }
    assert(!fclose(f));
}

// ---- Usability rules, checked on the real objects. Later tasks call usable() on their screens. ----

#define OBJECTS 400
typedef struct { lv_obj_t *obj; lv_area_t seen; bool scrolls; } Object;
static Object objects[OBJECTS];
static int object_count;

static bool intersect(lv_area_t *a, const lv_area_t *b)
{
    if (a->x1 < b->x1) a->x1 = b->x1;
    if (a->y1 < b->y1) a->y1 = b->y1;
    if (a->x2 > b->x2) a->x2 = b->x2;
    if (a->y2 > b->y2) a->y2 = b->y2;
    return a->x1 <= a->x2 && a->y1 <= a->y2;
}

// Draw order, each with the part of it that shows.
static void collect(lv_obj_t *obj, lv_area_t clip, bool scrolls)
{
    if (lv_obj_is_hidden(obj)) return;
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    if (!intersect(&clip, &coords)) return;
    assert(object_count < OBJECTS);
    objects[object_count++] = (Object){obj, clip, scrolls};
    scrolls = scrolls || (lv_obj_is_scrollable(obj) && obj != lv_screen_active());
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++) collect(lv_obj_get_child(obj, (int32_t)i), clip, scrolls);
}

static double luminance(lv_color_t c)
{
    double channel[3] = {c.red / 255.0, c.green / 255.0, c.blue / 255.0};
    for (int i = 0; i < 3; i++)
        channel[i] = channel[i] <= .04045 ? channel[i] / 12.92 : pow((channel[i] + .055) / 1.055, 2.4);
    return .2126 * channel[0] + .7152 * channel[1] + .0722 * channel[2];
}

static double contrast(lv_color_t a, lv_color_t b)
{
    double x = luminance(a), y = luminance(b);
    return x > y ? (x + .05) / (y + .05) : (y + .05) / (x + .05);
}

static bool opaque(lv_obj_t *obj) { return lv_obj_get_style_bg_opa(obj, LV_PART_MAIN) >= LV_OPA_50; }

// The colour under the middle of what shows of object i: the last opaque thing drawn before it there.
static lv_color_t behind(int i)
{
    lv_area_t a = objects[i].seen;
    int x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2;
    for (int j = i - 1; j >= 0; j--) {
        const lv_area_t *s = &objects[j].seen;
        if (opaque(objects[j].obj) && x >= s->x1 && x <= s->x2 && y >= s->y1 && y <= s->y2)
            return lv_obj_get_style_bg_color(objects[j].obj, LV_PART_MAIN);
    }
    return lv_color_black();
}

#define MARGIN 10   // everything drawn stays this far inside the corner arcs

static bool on_glass(int x, int y)
{
    int dx = x < CORNER ? CORNER - x : x > SCREEN_W - CORNER ? x - (SCREEN_W - CORNER) : 0;
    int dy = y < CORNER ? CORNER - y : y > SCREEN_H - CORNER ? y - (SCREEN_H - CORNER) : 0;
    double reach = CORNER - MARGIN + .5;
    return x >= 0 && y >= 0 && x <= SCREEN_W && y <= SCREEN_H && (!dx || !dy || dx * dx + dy * dy <= reach * reach);
}

// Whether a box with corners of radius r lies on the glass.
static bool shape_on_glass(const lv_area_t *a, int r)
{
    int most = (a->x2 - a->x1 + 1) / 2 < (a->y2 - a->y1 + 1) / 2 ? (a->x2 - a->x1 + 1) / 2 : (a->y2 - a->y1 + 1) / 2;
    if (r > most) r = most;
    for (int i = 0; i < 4; i++) {
        int cx = i & 1 ? a->x2 + 1 - r : a->x1 + r, cy = i & 2 ? a->y2 + 1 - r : a->y1 + r;
        // the point of this corner's arc that is furthest towards the glass's corner
        double gx = i & 1 ? SCREEN_W - CORNER : CORNER, gy = i & 2 ? SCREEN_H - CORNER : CORNER;
        bool outward = (i & 1 ? cx > gx : cx < gx) && (i & 2 ? cy > gy : cy < gy);
        if (outward && hypot(cx - gx, cy - gy) + r > CORNER - MARGIN + .5) return false;
    }
    return a->x1 >= 0 && a->y1 >= 0 && a->x2 < SCREEN_W && a->y2 < SCREEN_H;
}

static void usable(const char *screen);

#define CHECK(ok, ...) do { if (!(ok)) { printf("%s: ", screen); printf(__VA_ARGS__); puts(""); bad++; } } while (0)

static int check_label(const char *screen, int i)
{
    int bad = 0;
    lv_obj_t *o = objects[i].obj;
    const char *text = lv_label_get_text(o);
    const lv_font_t *font = lv_obj_get_style_text_font(o, LV_PART_MAIN);
    int letter = lv_obj_get_style_text_letter_space(o, LV_PART_MAIN);
    int line = lv_obj_get_style_text_line_space(o, LV_PART_MAIN);
    lv_area_t a;
    lv_obj_get_content_coords(o, &a);
    int width = lv_area_get_width(&a), height = lv_area_get_height(&a);
    lv_point_t size;
    lv_text_get_size(&size, text, font, letter, line, width, LV_TEXT_FLAG_NONE);
    bool dots = lv_label_get_long_mode(o) == LV_LABEL_LONG_MODE_DOTS;
    // a shortened name still shows whole lines, inside whatever holds it
    if (dots) {
        lv_area_t box, parent;
        lv_obj_get_coords(o, &box);
        lv_obj_get_coords(lv_obj_get_parent(o), &parent);
        CHECK(height >= lv_font_get_line_height(font) && height % lv_font_get_line_height(font) == 0 &&
              box.x1 >= parent.x1 && box.x2 <= parent.x2 && box.y1 >= parent.y1 &&
              (objects[i].scrolls || box.y2 <= parent.y2), "'%s' is clipped", text);
    }
    CHECK(lv_font_get_line_height(font) >= 24, "'%s' is smaller than 24 px", text);
    if (!dots) {
        CHECK(size.x <= width && size.y <= height, "'%s' is clipped: %dx%d in %dx%d", text, (int)size.x,
              (int)size.y, width, height);
        char word[128];
        for (const char *p = text; *p; p += strcspn(p, " \n"), p += strspn(p, " \n")) {
            snprintf(word, sizeof word, "%.*s", (int)strcspn(p, " \n"), p);
            lv_point_t w;
            lv_text_get_size(&w, word, font, letter, line, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            CHECK(w.x <= width, "'%s' breaks inside a word", text);
        }
    }
    uint32_t at = 0, c;
    while ((c = lv_text_encoded_next(text, &at))) {
        lv_font_glyph_dsc_t glyph;
        if (c != '\n') CHECK(lv_font_get_glyph_dsc(font, &glyph, c, 0) && !glyph.is_placeholder, "'%s' lacks a glyph", text);
    }
    int x = (a.x1 + a.x2 + 1 - (size.x < width ? size.x : width)) / 2, right = x + (size.x < width ? size.x : width);
    int y2 = a.y1 + (size.y < height ? size.y : height);
    if (!objects[i].scrolls)
        CHECK(on_glass(x, a.y1 + 6) && on_glass(right, a.y1 + 6) && on_glass(x, y2 - 6) && on_glass(right, y2 - 6),
              "'%s' runs off the glass", text);
    double ratio = contrast(lv_obj_get_style_text_color(o, LV_PART_MAIN), behind(i));
    CHECK(ratio >= 4.5, "'%s' has contrast %.2f", text, ratio);
    return bad;
}

static bool in_button(lv_obj_t *o)
{
    for (; o != lv_screen_active(); o = lv_obj_get_parent(o))
        if (lv_obj_is_clickable(o)) return true;
    return false;
}

// Titles, notices and messages keep their distance from the buttons in the top bar.
#define BAR_CHECK 60
static bool intersect(lv_area_t *a, const lv_area_t *b);
static int check_bar(const char *screen, int i)
{
    int bad = 0;
    const lv_area_t *p = &objects[i].seen;
    lv_obj_t *o = objects[i].obj;
    if (objects[i].scrolls || p->y1 >= BAR_CHECK || in_button(o) ||
        !(lv_obj_check_type(o, &lv_label_class) || opaque(o))) return 0;
    for (int j = i + 1; j < object_count; j++) {
        lv_obj_t *other = objects[j].obj;
        const lv_area_t *q = &objects[j].seen;
        if (other == o || lv_obj_get_parent(other) == o || q->y1 >= BAR_CHECK ||
            !(lv_obj_check_type(other, &lv_label_class) || opaque(other)) || in_button(other)) continue;
        lv_area_t a = *p;
        CHECK(!intersect(&a, q), "%d,%d and %d,%d overlap in the bar", (int)p->x1, (int)p->y1, (int)q->x1, (int)q->y1);
    }
    for (int j = 1; j < object_count; j++) {
        if (!lv_obj_is_clickable(objects[j].obj)) continue;
        const lv_area_t *q = &objects[j].seen;
        CHECK(q->x1 - p->x2 - 1 >= 8 || p->x1 - q->x2 - 1 >= 8 || q->y1 - p->y2 - 1 >= 8 || p->y1 - q->y2 - 1 >= 8,
              "something at %d,%d crowds the button at %d,%d", (int)p->x1, (int)p->y1, (int)q->x1, (int)q->y1);
    }
    return bad;
}

// Every colour on screen is one of the skin's. A tile of the skin page wears its own skin.
#define SKIN_TILE LV_STATE_USER_3
#define JOINED LV_STATE_USER_4   // half a rocker that is drawn as one shape with the other: shape, sign, small sign

static bool skin_has(const Skin *s, uint32_t c)
{
    const uint32_t all[] = {s->bg, s->text, s->muted, s->key, s->quiet, s->tint, s->tint_text, s->accent,
                            s->second, s->blue, s->red, s->mark_text, s->blue_pushed, s->red_pushed,
                            s->mark_pushed_text, s->green, s->yellow};
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++)
        if (all[i] == c) return true;
    return false;
}

static int check_colour(const char *screen, lv_obj_t *o, const char *what, lv_color_t colour)
{
    int bad = 0;
    uint32_t c = lv_color_to_u32(colour) & 0xFFFFFF;
    bool tile = false, found = false;
    for (lv_obj_t *p = o; p; p = lv_obj_get_parent(p)) tile |= lv_obj_has_state(p, SKIN_TILE);
    for (int i = 0; i < SKIN_COUNT; i++)
        if (&SKINS[i] == skin || tile) found |= skin_has(&SKINS[i], c);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    CHECK(found, "%s %06X at %d,%d is not a colour of %s", what, (unsigned)c, (int)a.x1, (int)a.y1, skin->name);
    return bad;
}

static void check(const char *screen)
{
    int bad = 0;
    memory_left();
    lv_obj_update_layout(lv_screen_active());
    object_count = 0;
    collect(lv_screen_active(), (lv_area_t){0, 0, SCREEN_W - 1, SCREEN_H - 1}, false);
    CHECK(lv_color_eq(lv_obj_get_style_bg_color(lv_screen_active(), 0), lv_color_hex(skin->bg)), "the glass is not %s's",
          skin->name);
    for (int i = 1; i < object_count; i++) {
        lv_obj_t *o = objects[i].obj, *parent = lv_obj_get_parent(o);
        if (opaque(o)) bad += check_colour(screen, o, "fill", lv_obj_get_style_bg_color(o, 0));
        if (lv_obj_get_style_border_width(o, 0) > 0)
            bad += check_colour(screen, o, "rim", lv_obj_get_style_border_color(o, 0));
        if (lv_obj_check_type(o, &lv_label_class))
            bad += check_colour(screen, o, "text", lv_obj_get_style_text_color(o, 0));
        if (lv_obj_check_type(o, &lv_image_class))
            bad += check_colour(screen, o, "icon", lv_obj_get_style_image_recolor(o, 0));
        if (lv_obj_check_type(o, &lv_line_class))
            bad += check_colour(screen, o, "line", lv_obj_get_style_line_color(o, 0));
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        // outlines say where the D-pad is, and which theme is in use; nothing else has one
        CHECK(!lv_obj_get_style_border_width(o, 0) || lv_obj_has_state(o, LV_STATE_CHECKED) ||
              lv_obj_has_state(o, LV_STATE_USER_2), "an outline at %d,%d", (int)a.x1, (int)a.y1);
        if (lv_obj_check_type(o, &lv_label_class)) bad += check_label(screen, i);
        bad += check_bar(screen, i);
        lv_area_t whole;
        lv_obj_get_coords(o, &whole);
        bool cut = objects[i].scrolls && lv_memcmp(&whole, &objects[i].seen, sizeof whole);   // by scrolling
        if (!cut && (opaque(o) || lv_obj_get_style_border_width(o, LV_PART_MAIN) > 0))
            CHECK(shape_on_glass(&whole, lv_obj_get_style_radius(o, LV_PART_MAIN)), "shape at %d,%d is near the curve",
                  (int)whole.x1, (int)whole.y1);
        if (lv_obj_check_type(o, &lv_image_class)) {
            double ratio = contrast(lv_obj_get_style_image_recolor(o, LV_PART_MAIN), behind(i));
            CHECK(ratio >= 4.5, "an icon at %d,%d has contrast %.2f", (int)a.x1, (int)a.y1, ratio);
        }
        // the shape of a joined rocker is told from the glass; its small sign, cut in two, stays clear of the sign
        if (lv_obj_has_state(o, JOINED) && lv_obj_is_clickable(o)) {
            lv_obj_t *shape = lv_obj_get_child(o, 0), *sign = lv_obj_get_child(o, 1), *small = small_sign(o);
            bool there = small != NULL && !lv_obj_is_hidden(small);   // left off while a half is lit or picked
            double tone = contrast(lv_obj_get_style_bg_color(shape, 0), lv_color_hex(skin->bg));
            double need = lv_color_eq(lv_obj_get_style_bg_color(shape, 0), lv_color_hex(skin->quiet)) ? 1.095 : 1.175;
            CHECK(tone >= need, "rocker at %d,%d has a tone of %.3f", (int)a.x1, (int)a.y1, tone);
            lv_area_t whole_shape, big, little;
            lv_obj_get_coords(shape, &whole_shape);
            lv_obj_get_coords(sign, &big);
            if (there) lv_obj_get_coords(small, &little);
            // a word has room of its own above and below its letters
            int apart = there && lv_obj_check_type(small, &lv_label_class) ? 1 : 8;
            CHECK(!there || little.y1 > big.y2 + apart || little.y2 < big.y1 - apart, "the small sign crowds at %d,%d: %d..%d, sign %d..%d",
                  (int)a.x1, (int)a.y1, there ? (int)little.y1 : 0, there ? (int)little.y2 : 0, (int)big.y1, (int)big.y2);
            CHECK(!there || (little.x1 >= whole_shape.x1 && little.x2 <= whole_shape.x2), "the small sign is cut at %d,%d",
                  (int)a.x1, (int)a.y1);
        }
        // a label or an icon stays inside the button it names
        bool part = lv_obj_has_state(parent, JOINED) && lv_obj_get_index(o) != 1;   // the shape and small sign overhang
        if (lv_obj_is_clickable(parent) && parent != lv_screen_active() && !part) {
            lv_area_t p;
            lv_obj_get_coords(parent, &p);
            CHECK(a.x1 >= p.x1 && a.y1 >= p.y1 && a.x2 <= p.x2 && a.y2 <= p.y2,
                  "something sticks out of the button at %d,%d", (int)p.x1, (int)p.y1);
        }
        if (!lv_obj_is_clickable(o)) continue;
        int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
        // A keyboard cannot have 88 px keys. Ten have to fit in a row, so QWERTY keys are about 42 px wide
        // and 4 px apart; all are at least 44 high.
        bool key = lv_obj_has_state(o, KEY_STATE);
        if (key) CHECK(w >= 40 && h >= 44, "key at %d,%d is %dx%d", (int)a.x1, (int)a.y1, w, h);
        else CHECK(w >= 88 && (h >= 88 || (a.y1 == 0 && h == 60)), "target at %d,%d is %dx%d", (int)a.x1, (int)a.y1, w, h);
        for (int j = i + 1; j < object_count; j++) {
            if (!lv_obj_is_clickable(objects[j].obj)) continue;
            const lv_area_t *p = &objects[i].seen, *q = &objects[j].seen;
            // the two halves of a joined rocker touch: they are one key
            if (lv_obj_has_state(o, JOINED) && lv_obj_has_state(objects[j].obj, JOINED) && p->x1 == q->x1 &&
                (q->y1 == p->y2 + 1 || p->y1 == q->y2 + 1)) continue;
            int dx = q->x1 - p->x2 - 1 > p->x1 - q->x2 - 1 ? q->x1 - p->x2 - 1 : p->x1 - q->x2 - 1;
            int dy = q->y1 - p->y2 - 1 > p->y1 - q->y2 - 1 ? q->y1 - p->y2 - 1 : p->y1 - q->y2 - 1;
            int gap = key && lv_obj_has_state(objects[j].obj, KEY_STATE) ? 4 : 8;
            CHECK(dx >= gap || dy >= gap, "targets at %d,%d and %d,%d are too close", (int)p->x1, (int)p->y1,
                  (int)q->x1, (int)q->y1);
        }
        // solid: told from the glass by its tone. A tile of the theme page is in another theme's colour.
        if (!opaque(o) || lv_obj_has_state(o, SKIN_TILE)) continue;
        lv_color_t face = lv_obj_get_style_bg_color(o, LV_PART_MAIN);
        double need = lv_color_eq(face, lv_color_hex(skin->quiet)) ? 1.095 : 1.175, tone = contrast(face, behind(i));
        CHECK(tone >= need, "button at %d,%d has a tone of %.3f", (int)a.x1, (int)a.y1, tone);
    }
    assert(!bad);
}

// The same rules with every button held down.
static void usable_pressed(const char *screen)
{
    object_count = 0;
    collect(lv_screen_active(), (lv_area_t){0, 0, SCREEN_W - 1, SCREEN_H - 1}, false);
    static lv_obj_t *buttons[OBJECTS];
    int n = 0;
    for (int i = 1; i < object_count; i++)
        if (lv_obj_is_clickable(objects[i].obj)) buttons[n++] = objects[i].obj;
    for (int i = 0; i < n; i++) lv_obj_set_state(buttons[i], LV_STATE_PRESSED, true);
    check(screen);
    for (int i = 0; i < n; i++) lv_obj_set_state(buttons[i], LV_STATE_PRESSED, false);
}

// Where everything is. A tile of the skin page has its tick only in one skin, so its inside is left out.
typedef struct { lv_area_t at[OBJECTS]; int n; } Places;

static void places(lv_obj_t *o, Places *out);

// Draws the screen again with the clock stopped, so that nothing but the skin differs.
static void redraw(void)
{
    screen_changed();
    ui_tick();
    lv_obj_update_layout(lv_screen_active());
}

static void places(lv_obj_t *o, Places *out)
{
    assert(out->n < OBJECTS);
    lv_obj_get_coords(o, &out->at[out->n++]);
    if (lv_obj_has_state(o, SKIN_TILE)) return;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) places(lv_obj_get_child(o, (int32_t)i), out);
}

// Every screen is looked at in Black, Mint, White and Paper; the main ones in all ten.
static bool kept(const char *screen, int theme)
{
    static const char *const main_screens[] = {"home", "tv", "tv_page2", "soundbar", "fan", "lights", "teach_half_tv",
                                               "edit_menu", "named_icons", "type_keys", "test_aim", "skins"};
    for (size_t i = 0; i < sizeof main_screens / sizeof main_screens[0]; i++)
        if (!strcmp(screen, main_screens[i])) return true;
    return theme == 0 || theme == 1 || theme == 5 || theme == 8;
}

// The same screen drawn again in each of the other skins, normal and pressed. In a child process, so that
// the test carries on from a screen nobody rebuilt. keep: a screenshot of each, as name-Skin.
static void in_every_skin(const char *screen, bool keep)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        const Skin *mine = skin;
        static Places first, now;
        redraw();   // drawn afresh, so that every theme is compared alike
        places(lv_screen_active(), &first);
        for (int i = 0; i < SKIN_COUNT; i++) {
            if (&SKINS[i] == mine) continue;
            skin_use(i);
            redraw();
            char name[96];
            snprintf(name, sizeof name, "%s-%s", screen, skin->name);
            now.n = 0;
            places(lv_screen_active(), &now);
            if (now.n != first.n || lv_memcmp(now.at, first.at, (size_t)now.n * sizeof now.at[0])) {
                printf("%s: things are not where they are in %s\n", name, mine->name);
                _exit(1);
            }
            check(name);
            if (keep && kept(screen, i)) capture(name);
            usable_pressed(name);
        }
        _exit(0);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
}

static void usable(const char *screen)
{
    check(screen);
    in_every_skin(screen, false);
}

// A screen that must pass the rules and is worth looking at.
static void shot(const char *name)
{
    run(20);
    check(name);
    capture(name);
    in_every_skin(name, true);
    usable_pressed(name);
}

// ---- Fixtures ----

static void learn(Remote *r, const char *id, int count)
{
    static int next;
    Signal s[2];
    for (int i = 0; i < 2; i++) {
        uint16_t us[] = {9000, 4500, (uint16_t)(600 + next++), 560};
        bool ok = signal_set(&s[i], us, 4);
        assert(ok);
    }
    bool ok = remote_set(r, id, s, count);
    assert(ok);
}

// ids: space separated, NULL for every slot of the kind.
static Remote *make(Kind kind, const char *name, const char *ids)
{
    Remote *r = calloc(1, sizeof *r);
    assert(r);
    r->kind = kind;
    r->sends = 1;
    snprintf(r->name, sizeof r->name, "%s", name);
    if (!ids)
        for (int i = 0; i < LAYOUTS[kind].count; i++) learn(r, LAYOUTS[kind].slots[i].id, 1);
    else
        for (const char *p = ids; *p; p += strspn(p, " ")) {
            char id[LABEL_MAX + 3];
            int n = (int)strcspn(p, " ");
            snprintf(id, sizeof id, "%.*s", n, p);
            for (char *c = id; *c; c++)
                if (*c == '_' && !strncmp(id, "x:", 2)) *c = ' ';
            learn(r, id, 1);
            p += n;
        }
    return r;
}

// Restarts the app on a library.
static void boot(StoreResult store, int count, Remote **remotes)
{
    skin_use(0);
    touch(0, 0, false);
    out = false;
    ui_start();
    run(20);
    assert(last.kind == JOB_LOAD && last.library);
    for (int i = 0; i < count; i++) last.library->items[i] = remotes[i];
    last.library->count = count;
    Answer a = {.kind = JOB_LOAD, .ok = true, .store = store};
    out = false;
    ui_answer(&a);
    run(20);
    jobs = listen_cancels = 0;
    memset(feels, 0, sizeof feels);
}

static const StoreResult FINE = {.ok = true};

typedef struct { int x, y; lv_obj_t *obj; } Spot;

static lv_obj_t *object_at(lv_obj_t *from, int x, int y, int w, int h)
{
    lv_area_t a;
    lv_obj_get_coords(from, &a);
    if (lv_obj_is_clickable(from) && a.x1 == x && a.y1 == y && lv_area_get_width(&a) == w && lv_area_get_height(&a) == h)
        return from;
    for (uint32_t i = 0; i < lv_obj_get_child_count(from); i++) {
        lv_obj_t *found = object_at(lv_obj_get_child(from, (int32_t)i), x, y, w, h);
        if (found) return found;
    }
    return NULL;
}

// The button at a cell of the layout. Half a joined rocker reaches to the middle of the gap, so it is bigger.
static lv_obj_t *drawn_at(const Placed *p)
{
    lv_obj_t *obj = object_at(lv_screen_active(), p->x, p->y, p->w, p->h);
    bool up;
    for (int by = 1; !obj && p->slot && rocker(p->slot->id, &up) && by <= 4; by++)
        obj = object_at(lv_screen_active(), p->x, up ? p->y : p->y - by, p->w, p->h + by);
    return obj;
}

// The drawn button for a slot, on the page shown; NULL id is More.
static Spot spot(const Remote *r, int page, const char *id)
{
    Placed placed[PLACED_MAX];
    int n = layout_place(r, page, placed);
    for (int i = 0; i < n; i++) {
        const Placed *p = &placed[i];
        if (id ? !p->slot || strcmp(p->slot->id, id) : p->slot != NULL) continue;
        lv_obj_t *obj = drawn_at(p);
        if (!obj) printf("%s not drawn at %d,%d %dx%d, page %d\n", id ? id : "More", p->x, p->y, p->w, p->h, page);
        assert(obj);
        return (Spot){p->x + p->w / 2, p->y + p->h / 2, obj};
    }
    printf("no slot %s on page %d\n", id ? id : "More", page);
    assert(0);
    return (Spot){0};
}

static void tap_slot(const Remote *r, int page, const char *id)
{
    Spot s = spot(r, page, id);
    tap(s.x, s.y);
}

static lv_obj_t *find_label(lv_obj_t *from, const char *text)
{
    if (lv_obj_is_hidden(from)) return NULL;
    if (lv_obj_check_type(from, &lv_label_class) && !lv_obj_is_hidden(from) && strstr(lv_label_get_text(from), text))
        return from;
    for (uint32_t i = 0; i < lv_obj_get_child_count(from); i++) {
        lv_obj_t *found = find_label(lv_obj_get_child(from, (int32_t)i), text);
        if (found && !lv_obj_is_hidden(lv_obj_get_parent(found))) return found;
    }
    return NULL;
}

static lv_obj_t *find_image(lv_obj_t *from, const void *source)
{
    if (lv_obj_check_type(from, &lv_image_class) && lv_image_get_src(from) == source && !lv_obj_is_hidden(from))
        return from;
    for (uint32_t i = 0; i < lv_obj_get_child_count(from); i++) {
        lv_obj_t *found = find_image(lv_obj_get_child(from, (int32_t)i), source);
        if (found) return found;
    }
    return NULL;
}

// What says text: its label, or the icon that stands for it.
static lv_obj_t *shown(const char *text, bool to_tap)
{
    lv_obj_t *label = find_label(lv_screen_active(), text);
    if (label) return label;
    const lv_image_dsc_t *source = NULL;
    bool alone;
    if (!strcmp(text, "More")) source = icon(ICON_MORE);
    else if (!strcmp(text, "Add button")) source = icon(ICON_PLUS);
    else if (!strcmp(text, "Vol")) source = icon_for("vol_up", "", &alone);
    else if (to_tap) {   // a named button with a well-known name
        char id[64];
        snprintf(id, sizeof id, "x:%s", text);
        source = icon_for(id, text, &alone);
    }
    return source ? find_image(lv_screen_active(), source) : NULL;
}

static bool says(const char *text) { return shown(text, false) != NULL; }

static void tap_text(const char *text)
{
    lv_obj_t *label = shown(text, true);
    assert(label);
    lv_area_t a;
    lv_obj_get_coords(lv_obj_get_parent(label), &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}

static int clickables(lv_obj_t *from)
{
    int n = from != lv_screen_active() && lv_obj_is_clickable(from);
    for (uint32_t i = 0; i < lv_obj_get_child_count(from); i++) n += clickables(lv_obj_get_child(from, (int32_t)i));
    return n;
}

static bool is_colour(lv_obj_t *obj, uint32_t colour)
{
    return lv_color_eq(lv_obj_get_style_bg_color(obj, LV_PART_MAIN), lv_color_hex(colour));
}

static void go_home(void) { tap(ARROW_X, ARROW_Y); }

// ---- Tests ----

static void test_slots(void)
{
    for (int k = 0; k < OTHER; k++) {
        Remote *r = make((Kind)k, LAYOUTS[k].name, NULL);
        boot(FINE, 1, &r);
        tap_text(LAYOUTS[k].name);
        r->sends = 3;
        int seen = 0;
        for (int page = 0; page < layout_pages(r); page++) {
            char name[48];
            snprintf(name, sizeof name, "%s%s", LAYOUTS[k].id, page ? "_page2" : "");
            shot(name);
            Placed placed[PLACED_MAX];
            int n = layout_place(r, page, placed);
            for (int i = 0; i < n; i++) {
                if (!placed[i].slot) continue;
                const char *id = placed[i].slot->id;
                int before = jobs;
                tap_slot(r, page, id);
                assert(jobs == before + 1 && last.kind == JOB_SEND && last.remote == r && last.sends == 3);
                assert(last.signal == &remote_button(r, id)->signal[0]);
                const char *blue = layout_key(r, K_ACTION), *red = layout_key(r, K_BACK);
                Spot s = spot(r, page, id);
                assert(is_colour(s.obj, skin->blue) == (blue && !strcmp(blue, id)));
                assert(is_colour(s.obj, skin->red) == (red && !strcmp(red, id)));
                answer(true);
                seen++;
            }
            if (layout_pages(r) > 1) tap_slot(r, page, NULL);
        }
        int drawn = 0;
        for (int i = 0; i < LAYOUTS[k].count; i++) drawn += !LAYOUTS[k].slots[i].on_keys;
        assert(seen == drawn);
        // More came round to page 1
        if (layout_pages(r) > 1) spot(r, 0, NULL);
    }
}

static void test_keys(void)
{
    static const char *const sets[] = {NULL, "power mute vol_up", "power", "input"};
    for (int k = 0; k < OTHER; k++) {
        for (int set = 0; set < 4; set++) {
            if (set && k != TV) continue;
            for (int which = 0; which < K_NONE; which++) {
                Remote *r = make((Kind)k, "Keys", sets[set]);
                boot(FINE, 1, &r);
                tap_text("Keys");
                jobs = 0;
                const char *id = layout_key(r, (Key)which);
                key((Key)which);
                if (id) {
                    assert(jobs == 1 && last.kind == JOB_SEND && last.signal == &remote_button(r, id)->signal[0]);
                } else if (which == K_BACK) {
                    assert(jobs == 1 && last.kind == JOB_SYNC && says("Add"));
                } else assert(!jobs && says("Keys"));
            }
        }
    }
}

static void test_hold(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    tap_text("TV");
    jobs = 0;
    memset(feels, 0, sizeof feels);

    // touch: nothing until 150 ms, then one send and another after each answer
    Spot s = spot(r, 0, "vol_up");
    touch(s.x, s.y, true);
    run(100);
    assert(!jobs);
    run(80);
    assert(jobs == 1);
    const Signal *first = last.signal;
    for (int i = 0; i < 3; i++) {
        answer(true);
        assert(last.signal == first);
    }
    assert(jobs == 4);
    touch(s.x, s.y, false);
    answer(true);
    assert(jobs == 4 && feels[FEEL_PRESS] == 1 && feels[FEEL_SENT] == 1);
    run(400);
    assert(feels[FEEL_IDLE] >= 1);

    // a physical key sends on press and repeats while held
    jobs = 0;
    ui_key(K_UP, true);
    assert(jobs == 1);   // TV with arrows: Up is the arrow
    run(200);
    for (int i = 0; i < 3; i++) answer(true);
    assert(jobs == 4);
    ui_key(K_UP, false);
    answer(true);
    assert(jobs == 4);

    // a short key press is one send, even when the answer comes back first
    jobs = 0;
    ui_key(K_UP, true);
    answer(true);
    ui_key(K_UP, false);
    run(300);
    assert(jobs == 1);

    // a long one repeats even when the answer came back before 150 ms
    jobs = 0;
    ui_key(K_UP, true);
    answer(true);
    run(200);
    assert(jobs == 2);
    ui_key(K_UP, false);
    answer(true);

    // power never repeats
    jobs = 0;
    s = spot(r, 0, "power");
    touch(s.x, s.y, true);
    run(400);
    answer(true);
    run(300);
    touch(s.x, s.y, false);
    answer(true);
    assert(jobs == 1);
}

static void test_two_signals(void)
{
    Remote *r = make(TV, "TV", NULL);
    learn(r, "vol_up", 2);
    boot(FINE, 1, &r);
    tap_text("TV");
    jobs = 0;
    Button *b = remote_button(r, "vol_up");
    tap_slot(r, 0, "vol_up");
    assert(last.signal == &b->signal[0]);
    answer(true);
    tap_slot(r, 0, "vol_up");
    assert(last.signal == &b->signal[1]);
    answer(true);
    Spot s = spot(r, 0, "vol_up");
    touch(s.x, s.y, true);
    run(200);
    for (int i = 0; i < 3; i++) {
        answer(true);
        assert(last.signal == &b->signal[0]);
    }
    touch(s.x, s.y, false);
    answer(true);
}

static void test_slide_and_swipe(void)
{
    Remote *remotes[] = {make(TV, "First", NULL), make(FAN, "Second", NULL)};
    boot(FINE, 2, remotes);
    tap_text("First");
    jobs = 0;

    // sliding off a held button stops it
    Spot s = spot(remotes[0], 0, "vol_up");
    touch(s.x, s.y, true);
    run(200);
    assert(jobs == 1);
    touch(s.x + 10, s.y + 140, true);
    answer(true);
    touch(s.x + 10, s.y + 140, false);
    assert(jobs == 1);
    // and before it started, nothing is sent at all
    s = spot(remotes[0], 0, "power");
    touch(s.x, s.y, true);
    touch(s.x, s.y + 100, true);
    touch(s.x, s.y + 100, false);
    assert(jobs == 1);

    // a swipe from a button changes remote and sends nothing, however slow
    s = spot(remotes[0], 0, "vol_up");
    for (int back = 0; back < 2; back++) {
        int dx = back ? 20 : -20;
        touch(250, 200, true);
        for (int i = 1; i <= 5; i++) {
            touch(250 + i * dx, 200, true);
            run(60);
        }
        touch(250 + 5 * dx, 200, false);
        assert(jobs == 1 && says(back ? "First" : "Second"));
    }
    // a vol button too
    touch(s.x, s.y, true);
    touch(s.x + 40, s.y, true);
    touch(s.x + 80, s.y, true);
    run(300);
    touch(s.x + 80, s.y, false);
    assert(jobs == 1 && says("Second"));

    // a thumb brushing the glass by the D-pad does nothing
    touch(496, 200, true);
    for (int i = 1; i <= 6; i++) touch(496 - i * 25, 200, true);
    run(300);
    touch(346, 200, false);
    assert(jobs == 1 && says("Second"));
}

static void test_busy_and_failure(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    tap_text("TV");
    jobs = 0;
    tap_slot(r, 0, "power");
    tap_slot(r, 0, "mute");
    key(K_ACTION);
    go_home();
    answer(true);
    run(300);
    assert(jobs == 1 && !says("Add"));

    // a press that began during a send does nothing when released after it
    tap_slot(r, 0, "power");
    Spot s = spot(r, 0, "mute");
    touch(s.x, s.y, true);
    answer(true);
    touch(s.x, s.y, false);
    assert(jobs == 2);

    memset(feels, 0, sizeof feels);
    jobs = 0;
    s = spot(r, 0, "vol_down");
    touch(s.x, s.y, true);
    run(200);
    answer(false);
    assert(says("Not sent"));
    shot("failed");
    run(200);
    touch(s.x, s.y, false);
    assert(jobs == 1 && feels[FEEL_FAILED] == 1 && feels[FEEL_PRESS] == 1 && !feels[FEEL_SENT]);
    int idle = feels[FEEL_IDLE];
    run(3000);
    assert(!says("Not sent") && feels[FEEL_IDLE] > idle && says("TV"));
}

static void test_pressed_look(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    tap_text("TV");
    jobs = 0;
    static const char *const ids[] = {"vol_up", "power", "input"};
    for (int i = 0; i < 3; i++) {
        Spot s = spot(r, 0, ids[i]);
        lv_color_t rest = lv_obj_get_style_bg_color(s.obj, LV_PART_MAIN);
        lv_opa_t opa = lv_obj_get_style_bg_opa(s.obj, LV_PART_MAIN);
        touch(s.x, s.y, true);
        assert(!jobs || i);
        assert(!lv_color_eq(rest, lv_obj_get_style_bg_color(s.obj, LV_PART_MAIN)) ||
               opa != lv_obj_get_style_bg_opa(s.obj, LV_PART_MAIN));
        if (i == 0) capture("pressed");
        touch(s.x, s.y, false);
        answer(true);
        jobs = 0;
    }
    // a physical key lights its button too
    Remote *quiet = make(TV, "Quiet", "vol_up vol_down");
    boot(FINE, 1, &quiet);
    tap_text("Quiet");
    Spot s = spot(quiet, 0, "vol_up");
    ui_key(K_UP, true);
    run(10);
    assert(lv_obj_has_state(s.obj, LV_STATE_PRESSED));
    ui_key(K_UP, false);
    assert(!lv_obj_has_state(s.obj, LV_STATE_PRESSED));
    answer(true);
}

#define NAV "up down left right ok back"

// A TV's navigation is on the physical keys alone; the bar says what blue and red do.
static void test_tv_keys(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    tap_text("TV");
    Placed placed[PLACED_MAX];
    assert(clickables(lv_screen_active()) == layout_place(r, 0, placed) + 2);   // the arrow and the title; the legend is no button
    assert(says("OK") && says("Back") && says("More"));   // Input, channel and Menu are behind it
    lv_area_t ok, back;
    lv_obj_get_coords(find_label(lv_screen_active(), "OK"), &ok);
    lv_obj_get_coords(find_label(lv_screen_active(), "Back"), &back);
    assert(ok.x2 < back.x1);   // blue is left of red, as on the device

    // only what is not on the screen is named
    Remote *plain = make(TV, "TV", "power mute vol_up");
    boot(FINE, 1, &plain);
    tap_text("TV");
    assert(!says("OK") && !says("Back") && !says("Power") && !says("Mute"));

    // a room's name fits in full beside the legend, which stacks to make room
    Remote *room = make(TV, "Living room", NULL);
    boot(FINE, 1, &room);
    tap_text("Living");
    lv_point_t size;
    lv_text_get_size(&size, "Living room", &kui_font_name, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    assert(says("OK") && says("Back"));
    assert(lv_obj_get_width(find_label(lv_screen_active(), "Living")) >= size.x);
    shot("tv_room_name");

    // a long name gives way to the legend
    Remote *longer = make(TV, "Living room television 2", NULL);
    boot(FINE, 1, &longer);
    tap_text("Living");
    assert(says("OK") && says("Back"));
    shot("tv_long_name");

    Remote *nav = make(TV, "TV", NAV);
    boot(FINE, 1, &nav);
    tap_text("TV");
    assert(says("Use the D-pad") && says("OK") && says("Back") && !says("More"));
    assert(clickables(lv_screen_active()) == 2);
    shot("tv_navigation");
    jobs = 0;
    for (int k = 0; k < K_NONE; k++) {
        key((Key)k);
        assert(last.signal == &remote_button(nav, layout_key(nav, (Key)k))->signal[0]);
        answer(true);
    }
    assert(jobs == K_NONE);

    // named buttons are behind More, where the D-pad moves and red comes back
    Remote *both = make(TV, "TV", NAV " x:Netflix x:Guide");
    boot(FINE, 1, &both);
    tap_text("TV");
    assert(says("Use the D-pad"));
    jobs = 0;
    key(K_ACTION);
    assert(jobs == 1 && last.signal == &remote_button(both, "ok")->signal[0]);
    answer(true);
    shot("tv_navigation_more");
    tap_text("More");
    assert(says("Netflix") && !says("OK") && !says("Back"));
    key(K_BACK);
    assert(says("Use the D-pad"));
}

static void test_partial(void)
{
    static const struct { const char *name, *ids; } cases[] = {
        {"tv_power_volume", "power vol_up vol_down"},
        {"tv_no_arrows", "power input mute back home menu vol_up vol_down ch_up ch_down"},
        {"tv_volume", "vol_up vol_down"},
    };
    for (int i = 0; i < 3; i++) {
        Remote *r = make(TV, "TV", cases[i].ids);
        boot(FINE, 1, &r);
        tap_text("TV");
        jobs = 0;
        shot(cases[i].name);
        // only what was learned, and the arrow
        Placed placed[PLACED_MAX];
        assert(clickables(lv_screen_active()) == layout_place(r, 0, placed) + 2);
        for (int y = 100; y < 400; y += 20)
            for (int x = 20; x < 480; x += 20) {
                int hit = 0;
                for (int p = 0; p < layout_place(r, 0, placed); p++)
                    hit |= x >= placed[p].x && x < placed[p].x + placed[p].w && y >= placed[p].y &&
                           y < placed[p].y + placed[p].h;
                if (!hit) tap(x, y);
            }
        assert(!jobs);
    }
    Remote *r = make(TV, "Bedroom", "");
    boot(FINE, 1, &r);
    tap_text("Bedroom");
    assert(says("Learn buttons") && says("top edge"));
    shot("nothing_learned");
    jobs = 0;
    key(K_BACK);
    assert(says("Add") && jobs == 1 && last.kind == JOB_SYNC);
}

#define EXTRAS "x:1 x:2 x:Netflix x:Subtitles x:Sleep_timer x:Picture_mode x:Input_HDMI_2_console x:Guide x:Info"

static void test_grid(void)
{
    Remote *tv = make(TV, "TV", "power vol_up vol_down " EXTRAS);
    boot(FINE, 1, &tv);
    tap_text("TV");
    jobs = 0;
    tap_slot(tv, 0, NULL);
    assert(says("Netflix"));
    shot("grid");
    tap_text("Netflix");
    assert(jobs == 1 && last.signal == &remote_button(tv, "x:Netflix")->signal[0]);
    answer(true);
    // the D-pad moves the selection and blue sends it
    key(K_RIGHT);
    key(K_DOWN);
    key(K_DOWN);
    key(K_DOWN);
    shot("grid_scrolled");
    key(K_ACTION);
    assert(jobs == 2 && last.signal == &tv->buttons[3 + 7].signal[0]);   // the eighth: right, then three down
    answer(true);
    assert(is_colour(lv_obj_get_parent(find_label(lv_screen_active(), "Guide")), skin->blue));
    key(K_RIGHT);   // on to the last one, with the list at its end
    shot("grid_end");
    // red goes back to the main page, More does too
    key(K_BACK);
    assert(jobs == 2 && !says("Netflix"));
    tap_slot(tv, 0, NULL);
    tap_text("More");
    assert(jobs == 2 && !says("Netflix"));

    // with nothing but named buttons there is no other page to go to
    Remote *named = make(TV, "Named", "x:1 x:2");
    boot(FINE, 1, &named);
    tap_text("Named");
    assert(says("1") && !says("More"));
    shot("grid_named_only");

    Remote *other = make(OTHER, "Projector", "x:Power x:Source x:Screen_up x:Screen_down x:Menu");
    boot(FINE, 1, &other);
    tap_text("Projector");
    jobs = 0;
    shot("other");
    assert(!says("More"));
    key(K_RIGHT);
    key(K_ACTION);
    assert(jobs == 1 && last.signal == &other->buttons[1].signal[0]);
    answer(true);
    key(K_BACK);
    assert(says("Add") && last.kind == JOB_SYNC);
}

static void test_home(void)
{
    out = false;
    ui_start();
    run(20);
    shot("loading");
    jobs = 0;
    key(K_ACTION);
    tap(251, 205);
    assert(!jobs);

    boot(FINE, 0, NULL);
    assert(says("Add remote") && !says("Restore") && clickables(lv_screen_active()) == 2);   // and the palette
    shot("home_empty");
    tap_text("Add remote");
    assert(!jobs && feels[FEEL_PRESS] == 1 && says("Soundbar"));

    boot((StoreResult){.ok = true, .can_restore = true}, 0, NULL);
    assert(says("Restore from SD"));
    shot("home_restore");
    tap_text("Restore from SD");
    assert(jobs == 1 && last.kind == JOB_RESTORE && last.library);
    answer(false);
    assert(says("Restore failed"));
    shot("home_restore_failed");

    boot((StoreResult){.ok = true, .damaged = 1}, 0, NULL);
    assert(says("1 unreadable"));
    shot("home_damaged");

    Remote *four[] = {make(TV, "TV", NULL), make(SOUNDBAR, "Soundbar", NULL), make(FAN, "Fan", NULL),
                      make(LIGHTS, "Lights", NULL)};
    boot((StoreResult){.ok = true, .can_restore = true}, 4, four);
    assert(!says("Restore"));
    shot("home");

    Remote *one[] = {make(TV, "TV", NULL)};
    boot(FINE, 1, one);
    shot("home_one");

    Remote *three[] = {make(TV, "TV", NULL), make(SOUNDBAR, "Soundbar", NULL), make(FAN, "Fan", NULL)};
    boot(FINE, 3, three);
    shot("home_three");

    Remote *two[] = {make(TV, "TV", NULL), make(OTHER, "Projector", "x:Power")};
    boot(FINE, 2, two);
    shot("home_two");

    Remote *full[REMOTES_MAX];
    for (int i = 0; i < REMOTES_MAX; i++) {
        static const char *const names[] = {"TV", "Living room soundbar", "Ceiling fan", "Desk lamp", "Projector"};
        full[i] = make((Kind)(i % KIND_COUNT), names[i % 5], NULL);
    }
    boot((StoreResult){.ok = true, .damaged = 2, .backup_failed = true}, REMOTES_MAX, full);
    assert(says("2 unreadable") && says("Add\n"));
    shot("home_full");
    key(K_DOWN);
    for (int i = 0; i < 6; i++) key(K_DOWN);
    shot("home_full_scrolled");
    for (int i = 0; i < 10; i++) key(K_DOWN);
    run(300);
    shot("home_full_end");

    boot((StoreResult){.ok = true, .backup_failed = true}, 4, (Remote *[]){
        make(TV, "TV", NULL), make(SOUNDBAR, "Soundbar", NULL), make(FAN, "Fan", NULL), make(LIGHTS, "Lights", NULL)});
    assert(says("Backup failed"));
    shot("home_backup");

    // the D-pad selects and blue opens; going back asks for a sync, once nothing else is pending
    Remote *pair[] = {make(TV, "Alpha", NULL), make(TV, "Beta", NULL)};
    boot(FINE, 2, pair);
    key(K_RIGHT);
    shot("home_focus");
    key(K_RIGHT);
    key(K_ACTION);
    assert(says("Beta") && !says("Alpha") && !jobs);
    go_home();
    assert(jobs == 1 && last.kind == JOB_SYNC && last.library);
    answer(true);
}

// Home asks for a sync; a remote is opened while it is still out.
static void open_during_sync(const char *name)
{
    if (!says("Add")) go_home();
    assert(last.kind == JOB_SYNC);
    tap_text(name);
    jobs = 0;
    memset(feels, 0, sizeof feels);
}

static void test_sync_input(void)
{
    Remote *pair[] = {make(TV, "Alpha", NULL), make(TV, "Beta", NULL)};
    Remote *r = pair[0];
    boot(FINE, 2, pair);
    tap_text("Alpha");

    // a tap lights and ticks at once, and is sent when the sync answers
    open_during_sync("Alpha");
    Spot s = spot(r, 0, "power");
    tap(s.x, s.y);
    assert(!jobs && feels[FEEL_PRESS] == 1 && lv_obj_has_state(s.obj, LV_STATE_PRESSED));
    tap_slot(r, 0, "mute");   // only one waits
    run(200);
    answer(true);
    assert(jobs == 1 && last.kind == JOB_SEND && last.signal == &remote_button(r, "power")->signal[0]);
    assert(feels[FEEL_PRESS] == 1 && !lv_obj_has_state(s.obj, LV_STATE_PRESSED));
    answer(true);
    assert(jobs == 1);

    // one that has waited a second is dropped
    open_during_sync("Alpha");
    s = spot(r, 0, "power");
    tap(s.x, s.y);
    run(1100);
    answer(true);
    assert(!jobs && !lv_obj_has_state(s.obj, LV_STATE_PRESSED));

    // a finger on a second button while a press waits is dead: it starts nothing later
    open_during_sync("Alpha");
    tap_slot(r, 0, "power");
    s = spot(r, 0, "vol_up");
    touch(s.x, s.y, true);
    answer(true);
    answer(true);
    run(400);
    assert(jobs == 1);
    touch(s.x, s.y, false);
    assert(jobs == 1);

    // a finger still down carries on holding
    open_during_sync("Alpha");
    s = spot(r, 0, "vol_up");
    touch(s.x, s.y, true);
    run(200);
    assert(!jobs && feels[FEEL_PRESS] == 1);
    answer(true);
    assert(jobs == 1);
    answer(true);
    assert(jobs == 2 && feels[FEEL_PRESS] == 1);
    touch(s.x, s.y, false);
    answer(true);
    assert(jobs == 2);

    // so does a key, and a tapped one is sent once
    for (int held = 0; held < 2; held++) {
        open_during_sync("Alpha");
        ui_key(K_UP, true);
        assert(!jobs && feels[FEEL_PRESS] == 1);
        run(200);
        if (!held) ui_key(K_UP, false);
        answer(true);
        assert(jobs == 1 && last.kind == JOB_SEND);
        answer(true);
        assert(jobs == 1 + held);
        ui_key(K_UP, false);
        if (held) answer(true);
    }

    // leaving the remote forgets the press
    open_during_sync("Alpha");
    tap_slot(r, 0, "power");
    go_home();
    answer(true);
    assert(jobs == 1 && last.kind == JOB_SYNC);

    // a swipe from a button works too
    open_during_sync("Alpha");
    s = spot(r, 0, "vol_up");
    touch(s.x, s.y, true);
    touch(s.x + 40, s.y, true);
    touch(s.x + 90, s.y, true);
    touch(s.x + 90, s.y, false);
    assert(says("Beta") && !jobs);
    answer(true);
}

// Only one of the finger and the keys can have a hold.
static void test_one_owner(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    tap_text("TV");
    const Signal *up = &remote_button(r, "up")->signal[0], *vol = &remote_button(r, "vol_up")->signal[0];

    // a key press takes over from a finger that has only just landed
    jobs = 0;
    memset(feels, 0, sizeof feels);
    Spot s = spot(r, 0, "vol_up");
    touch(s.x, s.y, true);
    run(40);
    ui_key(K_UP, true);
    answer(true);
    run(300);
    assert(jobs == 2 && last.signal == up && feels[FEEL_PRESS] == 1);
    ui_key(K_UP, false);
    answer(true);
    run(300);
    assert(jobs == 2);
    touch(s.x, s.y, false);
    assert(jobs == 2);

    // even a short one, with the finger still resting there
    jobs = 0;
    touch(s.x, s.y, true);
    ui_key(K_UP, true);
    ui_key(K_UP, false);
    answer(true);
    run(400);
    touch(s.x, s.y, false);
    assert(jobs == 1 && last.signal == up);

    // a finger that holds keeps it
    jobs = 0;
    memset(feels, 0, sizeof feels);
    touch(s.x, s.y, true);
    run(200);
    ui_key(K_UP, true);
    ui_key(K_UP, false);
    answer(true);
    assert(jobs == 2 && last.signal == vol && feels[FEEL_PRESS] == 1);
    touch(s.x, s.y, false);
    answer(true);

    // a second key during a hold does nothing, pressed or released
    jobs = 0;
    ui_key(K_UP, true);
    run(200);
    ui_key(K_DOWN, true);
    answer(true);
    ui_key(K_DOWN, false);
    answer(true);
    assert(jobs == 3 && last.signal == up);
    ui_key(K_UP, false);
    answer(true);
    assert(jobs == 3);

    // a key that is not held leaves no button lit behind it
    Remote *fan = make(FAN, "Fan", NULL);
    boot(FINE, 1, &fan);
    tap_text("Fan");
    Spot power = spot(fan, 0, "power");
    ui_key(K_ACTION, true);
    answer(true);
    ui_key(K_LEFT, true);
    ui_key(K_LEFT, false);
    ui_key(K_ACTION, false);
    assert(!lv_obj_has_state(power.obj, LV_STATE_PRESSED));
    answer(true);
}

// What the load said about damaged files stays, and a restore is not read while it runs.
static void test_storage_notices(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot((StoreResult){.ok = true, .damaged = 1}, 1, &r);
    tap_text("TV");
    go_home();
    answer(true);   // a sync counts no damaged files
    assert(says("unreadable"));

    // a remote loaded from the card may be an older one: Home says so, and a sync does not take it back
    r = make(TV, "TV", NULL);
    boot((StoreResult){.ok = true, .from_card = true}, 1, &r);
    assert(says("From card.\nCheck buttons"));
    shot("home_from_card");
    tap_text("TV");
    go_home();
    answer(true);
    assert(says("From card.\nCheck buttons"));

    boot((StoreResult){.ok = true, .can_restore = true}, 0, NULL);
    half_restored = make(TV, "Half", NULL);
    tap_text("Restore from SD");
    half_restored = NULL;
    run(100);
    assert(!says("Half") && says("Restoring"));
    shot("home_restoring");
    answer(true);
    assert(says("Half"));
}

static void test_scroll_and_touch_grid(void)
{
    Remote *full[REMOTES_MAX];
    for (int i = 0; i < REMOTES_MAX; i++) full[i] = make(TV, "TV", "power");
    boot(FINE, REMOTES_MAX, full);
    // dragging the list scrolls it and opens nothing
    touch(120, 340, true);
    for (int i = 1; i <= 8; i++) touch(120, 340 - i * 20, true);
    touch(120, 180, false);
    run(500);
    assert(says("Remotes") && !jobs);

    // a grid used by touch leaves no D-pad ring behind on Home
    Remote *r = make(OTHER, "Projector", "x:Power");
    boot(FINE, 1, &r);
    tap_text("Projector");
    go_home();
    lv_obj_t *tile = lv_obj_get_parent(find_label(lv_screen_active(), "Projector"));
    assert(!lv_obj_has_state(tile, LV_STATE_CHECKED));
}

static void test_long_name(void)
{
    Remote *r = make(SOUNDBAR, "Upstairs bedroom speaker", NULL);
    boot(FINE, 1, &r);
    shot("home_long_name");
    tap_text("Upstairs");
    shot("long_name");
}

// ---- Adding and teaching ----

// An NEC frame for code, whole.
static Signal nec(uint8_t code)
{
    Signal s = {0};
    uint32_t bits = 0x0000FF00u ^ (uint32_t)code << 16 ^ (uint32_t)(uint8_t)~code << 24;
    s.us[s.n++] = 9000;
    s.us[s.n++] = 4500;
    for (int i = 0; i < 32; i++) {
        s.us[s.n++] = 560;
        s.us[s.n++] = bits >> i & 1 ? 1690 : 560;
    }
    s.us[s.n++] = 560;
    return s;
}

static void reply(Answer a)
{
    out = false;
    ui_answer(&a);
    run(10);
}

// An NEC frame for code, heard now. A valid one proves itself.
static void frame_now(uint8_t code, bool valid)
{
    assert(last.kind == JOB_LISTEN && out);
    Answer a = {.kind = JOB_LISTEN, .ok = true, .at_ms = lv_tick_get()};
    uint32_t bits = 0x0000FF00u ^ (uint32_t)code << 16 ^ (uint32_t)(uint8_t)(valid ? ~code : code ^ 0x0F) << 24;
    a.us[a.n++] = 9000;
    a.us[a.n++] = 4500;
    for (int i = 0; i < 32; i++) {
        a.us[a.n++] = 560;
        a.us[a.n++] = bits >> i & 1 ? 1690 : 560;
    }
    a.us[a.n++] = 560;
    reply(a);
}

// A press of the real remote, after a pause.
static void press(uint8_t code, bool valid)
{
    run(800);
    frame_now(code, valid);
}

static void cancelled(void)
{
    assert(last.kind == JOB_LISTEN && out);
    reply((Answer){.kind = JOB_LISTEN, .cancelled = true});
}

static void saved(bool ok)
{
    assert(last.kind == JOB_SAVE && out);
    if (ok && !last.remote->file[0]) snprintf(last.remote->file, sizeof last.remote->file, "0000abcd");
    reply((Answer){.kind = JOB_SAVE, .ok = ok, .store = {.ok = ok}});
}

static void sent(void)
{
    assert(last.kind == JOB_SEND && out);
    answer(true);
}

// Where the teaching screen puts a slot: everything taught, and one named button, whose cell is Skip.
// Only on the page shown, the one with every cell drawn: two pages share places.
static bool teach_spot(Kind kind, const char *id, Spot *found)
{
    Remote *t = make(kind, "t", NULL);
    learn(t, "x:t", 1);
    bool there = false;
    for (int page = 0; page < layout_pages_all(t) && !there; page++) {
        Placed p[PLACED_MAX];
        int n = layout_place_all(t, page, p), drawn = 0;
        for (int i = 0; i < n; i++) drawn += drawn_at(&p[i]) != NULL;
        for (int i = 0; drawn == n && i < n && !there; i++) {
            if (!p[i].slot || strcmp(p[i].slot->id, id)) continue;
            lv_obj_t *o = drawn_at(&p[i]);
            *found = (Spot){p[i].x + p[i].w / 2, p[i].y + p[i].h / 2, o}, there = true;
        }
    }
    free(t);
    return there;
}

// The id of the lit button, or NULL when none is.
static const char *lit(Kind kind)
{
    for (int i = 0; i < LAYOUTS[kind].count; i++) {
        Spot s;
        if (teach_spot(kind, LAYOUTS[kind].slots[i].id, &s) && is_colour(s.obj, skin->accent))
            return LAYOUTS[kind].slots[i].id;
    }
    return NULL;
}

#define LIT(kind, id) assert(lit(kind) && !strcmp(lit(kind), id))

static void tap_taught(Kind kind, const char *id)
{
    Spot s;
    bool there = teach_spot(kind, id, &s);
    assert(there);
    tap(s.x, s.y);
}

// From Home, without remotes unless given, to the first prompt of a new one.
static void add(const char *kind, int count, Remote **remotes)
{
    boot(FINE, count, remotes);
    tap_text(count ? "Add\n" : "Add remote");
    tap_text(kind);
    assert(last.kind == JOB_LISTEN && out);
}

static void test_add(void)
{
    boot(FINE, 0, NULL);
    tap_text("Add remote");
    assert(says("TV") && says("Soundbar") && says("Fan") && says("Lights") && says("Other") && !jobs);
    shot("add");
    key(K_RIGHT);
    key(K_RIGHT);
    shot("add_focus");
    key(K_BACK);
    assert(says("No remotes yet") && !library->count);

    add("TV", 0, NULL);
    assert(says("Press Volume up") && says("Skip") && feels[FEEL_WAITING] == 1 && jobs == 1);
    LIT(TV, "vol_up");
    shot("teach_first");

    // two buttons, saved one at a time
    press(1, true);
    assert(last.kind == JOB_SAVE && last.remote->count == 1 && feels[FEEL_LEARNED] == 1);
    Remote *r = last.remote;
    assert(r->kind == TV && !strcmp(r->name, "TV") && r->sends == 1 && !r->file[0] && !library->count);
    assert(remote_button(r, "vol_up"));
    shot("teach_saving");
    tap_text("Skip");   // nothing is touched while a save runs
    saved(true);
    assert(says("Aim the top edge"));
    tap_text("Not now");
    assert(says("Press Power"));
    LIT(TV, "power");
    press(2, true);
    assert(last.kind == JOB_SAVE && last.remote == r && r->count == 2);
    saved(true);
    assert(!says("Aim the top edge") && says("Press Input"));
    LIT(TV, "input");
    assert(listen_cancels == 0);
    for (int i = 0; i < 4; i++) {   // on to a half taught page
        press((uint8_t)(3 + i), true);
        saved(true);
    }
    shot("teach_half_tv");
    go_home();   // the arrow: Done here
    assert(listen_cancels == 1 && library->count == 1 && library->items[0] == r && says("TV") && says("Vol"));
}

static void test_presses(void)
{
    add("Fan", 0, NULL);
    // one that does not check itself is asked for twice
    press(1, false);
    assert(says("Press it again") && last.kind == JOB_LISTEN && out && feels[FEEL_AGAIN] == 1);
    shot("teach_again");
    press(2, false);
    assert(says("Press it once more") && feels[FEEL_AGAIN] == 2);
    shot("teach_once_more");
    press(3, false);
    assert(says("Unclear. Try again") && feels[FEEL_UNCLEAR] == 1 && last.kind == JOB_LISTEN && out);
    shot("teach_unclear");
    run(400);
    Answer big = {.kind = JOB_LISTEN, .ok = true, .n = SIGNAL_MAX, .at_ms = lv_tick_get()};
    for (int i = 0; i < SIGNAL_MAX; i++) big.us[i] = 500;
    reply(big);
    assert(says("Too long to copy") && feels[FEEL_UNCLEAR] == 2 && last.kind == JOB_LISTEN && out);
    shot("teach_too_long");
    press(1, false);
    press(1, false);
    assert(last.kind == JOB_SAVE && remote_button(last.remote, "speed_up")->count == 1);

    // the infrared hardware failing is not the user's doing
    add("Fan", 0, NULL);
    reply((Answer){.kind = JOB_LISTEN});
    assert(says("Infrared is not available") && says("Try again") && !out);
    shot("teach_no_ir");
    run(2000);
    assert(!out);
    tap_text("Try again");
    assert(last.kind == JOB_LISTEN && out && says("Press Speed up"));
}

static void test_skip_and_jump(void)
{
    add("TV", 0, NULL);
    // Skip leaves the slot untaught, and what was on its way for it goes nowhere
    memset(feels, 0, sizeof feels);
    tap_text("Skip");
    LIT(TV, "power");
    assert(listen_cancels == 1 && says("One moment") && !says("Press"));
    shot("teach_cancelling");
    press(1, true);   // it had already been heard
    assert(last.kind == JOB_LISTEN && out && says("Press Power") && !feels[FEEL_LEARNED]);

    // a tap moves the light, and so does another before the cancel is answered
    tap_taught(TV, "mute");
    assert(listen_cancels == 2);
    tap_taught(TV, "home");
    assert(listen_cancels == 2);
    cancelled();
    assert(says("Press Home") && out);
    press(2, true);
    Remote *r = last.remote;
    assert(r->count == 1 && remote_button(r, "home") && !remote_button(r, "vol_up") && !remote_button(r, "mute"));
    saved(true);
    tap_text("Not now");
    LIT(TV, "vol_down");

    // the D-pad goes on to the second page, whose buttons can be tapped too
    for (int i = 0; i < 12 && !(lit(TV) && !strcmp(lit(TV), "up")); i++) {
        key(K_RIGHT);
        if (says("One moment")) cancelled();
    }
    LIT(TV, "up");
    assert(says("Press Up"));
    tap_taught(TV, "left");
    cancelled();
    assert(says("Press Left"));
    press(3, true);
    assert(remote_button(r, "left") && !remote_button(r, "up"));
    saved(true);
    LIT(TV, "ok");
    shot("teach_page2");

    // a taught one can be taught again
    tap_taught(TV, "left");
    cancelled();
    LIT(TV, "left");
    shot("teach_retaught");
    const uint16_t before = remote_button(r, "left")->signal[0].us[35];   // the first bit of the code
    press(0xF0, true);
    assert(remote_button(r, "left")->signal[0].us[35] != before && r->count == 2);
    saved(true);
}

static void test_walk(void)
{
    static const char *const names[] = {"TV", "Soundbar", "Fan", "Lights"};
    for (int k = 0; k < OTHER; k++) {
        add(names[k], 0, NULL);
        char first[32];
        snprintf(first, sizeof first, "teach_start_%s", LAYOUTS[k].id);
        shot(first);
        unsigned seen = 0;
        for (int i = 0; i < LAYOUTS[k].count; i++) {
            const char *id = lit((Kind)k);
            assert(id);
            int slot = 0;
            while (strcmp(LAYOUTS[k].slots[slot].id, id)) slot++;
            assert(!(seen >> slot & 1));
            seen |= 1u << slot;
            char prompt[48];
            snprintf(prompt, sizeof prompt, "Press %s", LAYOUTS[k].slots[slot].label);
            assert(says(prompt));
            usable(prompt);
            tap_text("Skip");
            cancelled();
        }
        assert(says("All done") && says("Finish") && !says("Skip") && !lit((Kind)k) && !out);
        assert(!feels[FEEL_DONE]);   // nothing was learned
        tap_text("Finish");
        assert(says("No remotes yet") && !library->count);
    }

    // a whole layout, ending with the tune
    add("Lights", 0, NULL);
    press(1, true);
    saved(true);
    tap_text("Not now");
    press(2, true);
    saved(true);
    press(3, true);
    saved(true);
    shot("teach_half");
    for (int i = 3; i < LAYOUTS[LIGHTS].count; i++) {
        press((uint8_t)(i + 1), true);
        saved(true);
    }
    assert(says("All done") && feels[FEEL_DONE] == 1 && !out);
    tap_text("Show buttons");
    shot("teach_done");
    tap_taught(LIGHTS, "off");
    assert(last.kind == JOB_LISTEN && out && says("Press Off"));
    key(K_BACK);
    assert(library->count == 1 && library->items[0]->count == 6 && says("On"));
}

static void test_done_early(void)
{
    add("TV", 0, NULL);
    go_home();
    assert(listen_cancels == 1 && says("No remotes yet") && !library->count && jobs == 1);
    cancelled();
    assert(last.kind == JOB_SYNC && out);   // nothing was written, and Home does what it does
    answer(true);

    // the new remote opens, and a press there waits for the cancel
    add("TV", 0, NULL);
    press(1, true);
    saved(true);
    tap_text("Not now");
    key(K_BACK);
    assert(library->count == 1 && out && last.kind == JOB_LISTEN);
    int before = jobs;
    key(K_UP);
    assert(jobs == before);
    run(900);
    cancelled();
    assert(jobs == before + 1 && last.kind == JOB_SEND);
    sent();

    // an added remote with nothing learned can be taught from its own screen
    Remote *empty = make(FAN, "Bedroom", "");
    boot(FINE, 1, &empty);
    tap_text("Bedroom");
    tap_text("Learn buttons");
    assert(says("Press Speed up") && out);
    press(1, true);
    assert(last.remote == empty);
    saved(true);
    tap_text("Not now");   // its first button, so it is offered the test too
    go_home();
    assert(library->count == 1 && library->items[0] == empty && says("Bedroom"));
}

// Teaches the first button of a new TV and gets to the question.
static Remote *to_the_test(void)
{
    add("TV", 0, NULL);
    press(1, true);
    Remote *r = last.remote;
    saved(true);
    assert(says("Aim the top edge") && says("Send test") && !out);
    shot("test_aim");
    tap_text("Send test");
    assert(last.kind == JOB_SEND && last.remote == r && last.sends == 1 &&
           last.signal == &remote_button(r, "vol_up")->signal[0]);
    sent();
    assert(says("Did it react?") && says("Yes") && says("No") && says("Send again"));
    return r;
}

static void again_twice(Remote *r, int sends)
{
    const Signal *signal = last.signal;
    for (int i = 0; i < 2; i++) {
        if (i) key(K_UP);
        else tap_text("Send again");
        assert(last.kind == JOB_SEND && out && last.sends == sends && last.signal == signal && r->sends == sends);
        sent();
        assert(says("Did it react?"));
    }
}

static void open_edit(const char *name);
static void tap_row(const char *text);

// The D-pad's choice shows on an empty Home too.
static void test_empty_home_focus(void)
{
    for (int restore = 0; restore < 2; restore++) {
        boot((StoreResult){.ok = true, .can_restore = restore}, 0, NULL);
        key(K_DOWN);
        lv_obj_t *add = lv_obj_get_parent(find_label(lv_screen_active(), "Add remote"));
        assert(lv_obj_has_state(add, LV_STATE_CHECKED) && lv_obj_get_style_border_width(add, 0) > 0);
        shot(restore ? "home_empty_restore_focus" : "home_empty_focus");
        if (!restore) continue;
        key(K_DOWN);
        lv_obj_t *back = lv_obj_get_parent(find_label(lv_screen_active(), "Restore from SD"));
        assert(lv_obj_has_state(back, LV_STATE_CHECKED) && lv_obj_get_style_border_width(back, 0) > 0);
        assert(!lv_obj_has_state(lv_obj_get_parent(find_label(lv_screen_active(), "Add remote")), LV_STATE_CHECKED));
    }
}

// A press that waits for the infrared link says so, until it has gone out.
static void test_getting_ready_to_send(void)
{
    for (int ok = 0; ok < 2; ok++) {
        Remote *r = make(TV, "TV", "power");
        boot(FINE, 1, &r);
        tap_text("TV");
        radio = false;
        tap_slot(r, 0, "power");
        assert(says("Getting ready..."));
        shot("send_getting_ready");
        radio = true;
        answer(ok);
        run(40);
        assert(!says("Getting ready") && says("Not sent") == !ok);
    }
}

// Without a tag reader there is no tag to link.
static void test_no_tag_reader(void)
{
    Remote *r = make(TV, "TV", "power");
    boot(FINE, 1, &r);
    reader = false;
    open_edit("TV");
    assert(!says("Link a tag"));
    go_home();
    reader = true;
    r = make(TV, "TV", "power");
    boot(FINE, 1, &r);
    open_edit("TV");
    tap_row("Link a tag");
    assert(says("Hold a tag"));
    reader = false;   // found out while it waits
    run(100);
    assert(says("does not answer") && !says("Hold a tag"));
    shot("tag_no_reader");
    reader = true;
}

// Ten seconds of nothing: the bar says where to aim and what may be wrong, in turn with the prompt.
static void test_nothing_heard(void)
{
    Remote *amp = make(SOUNDBAR, "Soundbar", "vol_up");
    for (int copy = 0; copy < 2; copy++) {
        add("TV", copy, &amp);
        const char *prompt = copy ? "Press\nVolume up" : "Press Volume up";
        const char *aim = copy ? "Aim at the\ntop edge" : "Aim at the top edge";
        run(9500);
        assert(says(prompt) && !says("Aim at") && !says("infrared"));
        run(1000);
        assert(says(aim));
        usable("teach_aim_edge");
        run(2500);
        assert(says("Nothing heard.\nIs it infrared?"));
        shot(copy ? "teach_nothing_beside_copy" : "teach_nothing_heard");
        run(2500);
        assert(says(prompt));
        run(2500);
        assert(says(aim));
        // any signal ends it, and the wait starts again
        press(7, false);
        assert(says("Press it again"));
        run(8000);
        assert(says("Press it again"));
        run(2500);
        assert(says(aim));
        go_home();
        cancelled();
        if (!copy) amp = make(SOUNDBAR, "Soundbar", "vol_up");
    }
}

// "3 times" that could not be saved is not left on.
static void test_sends_not_saved(void)
{
    Remote *r = to_the_test();
    tap_text("No");
    sent();
    tap_text("Yes");
    saved(false);
    assert(says("Could not save") && r->sends == 3);
    go_home();
    assert(r->sends == 1);
}

static void test_first_test(void)
{
    // Yes
    Remote *r = to_the_test();
    shot("test_ask");
    again_twice(r, 1);
    key(K_ACTION);
    assert(last.kind == JOB_SAVE && r->sends == 1);
    saved(true);
    assert(says("Press Power") && out);

    // No, then Yes
    r = to_the_test();
    again_twice(r, 1);
    tap_text("No");
    assert(last.kind == JOB_SEND && last.sends == 3 && r->sends == 3);
    sent();
    shot("test_ask_thrice");
    again_twice(r, 3);
    tap_text("Yes");
    assert(last.kind == JOB_SAVE && r->sends == 3);
    saved(true);
    assert(says("Press Power"));

    // No, No
    r = to_the_test();
    again_twice(r, 1);
    key(K_BACK);
    sent();
    again_twice(r, 3);
    key(K_BACK);
    assert(r->sends == 1 && !out && says("Learn it again"));
    shot("test_offer");
    tap_text("Learn it again");
    assert(says("Press Volume up") && out && last.kind == JOB_LISTEN);
    LIT(TV, "vol_up");
    press(2, true);
    saved(true);
    assert(says("Aim the top edge"));   // the new one is tested too
    key(K_BACK);
    assert(says("Press Power"));

    // a send that fails can be tried again, and leaving in the middle keeps one send a press
    add("TV", 0, NULL);
    press(1, true);
    r = last.remote;
    saved(true);
    key(K_ACTION);
    answer(false);
    assert(says("Not sent") && says("Send test"));
    shot("test_failed");
    key(K_ACTION);
    sent();
    tap_text("No");
    sent();
    go_home();
    assert(r->sends == 1 && library->count == 1);
}

static void test_save_failed(void)
{
    add("TV", 0, NULL);
    press(1, true);
    Remote *r = last.remote;
    saved(false);
    assert(says("Could not save") && says("Try again") && !out && r->count == 1);
    shot("teach_save_failed");
    tap_text("Try again");
    assert(last.kind == JOB_SAVE && last.remote == r && remote_button(r, "vol_up"));
    saved(false);
    key(K_ACTION);
    saved(true);
    assert(says("Aim the top edge"));

    // given up on, it is not left looking learned
    add("TV", 0, NULL);
    press(1, true);
    saved(false);
    go_home();
    assert(!library->count && says("No remotes yet"));
    add("TV", 0, NULL);
    press(1, true);
    saved(true);
    tap_text("Not now");
    press(2, true);
    r = last.remote;
    saved(false);
    key(K_BACK);
    assert(library->count == 1 && r->count == 1 && remote_button(r, "vol_up"));
}

// The button goes on being held: a TV remote that repeats all of its signal every 210 ms.
static void hold_on(uint8_t code, bool valid, int frames)
{
    for (int i = 0; i < frames; i++) {
        run(200);
        frame_now(code, valid);
        assert(last.kind == JOB_LISTEN && out);
    }
}

// A new TV with Volume up taught as 9, and Power next.
static Remote *second_button(void)
{
    add("TV", 0, NULL);
    press(9, true);
    Remote *r = last.remote;
    saved(true);
    tap_text("Not now");
    LIT(TV, "power");
    return r;
}

static void test_held_through_save(void)
{
    static const int saves[] = {0, 400, 1500};
    for (int i = 0; i < 3; i++) {
        Remote *r = second_button();
        press(1, true);
        run((uint32_t)saves[i]);
        saved(true);
        LIT(TV, "input");
        hold_on(1, true, 8);
        assert(r->count == 2 && says("Press Input") && !says("Same as"));
    }
}

static void test_held_through_skip(void)
{
    Remote *r = second_button();
    press(1, true);
    saved(true);
    hold_on(1, true, 2);
    tap_text("Skip");
    run(900);   // a cancel takes up to a second, and nobody listens meanwhile
    cancelled();
    LIT(TV, "home");
    hold_on(1, true, 6);
    assert(r->count == 2 && says("Press Home") && !says("Same as"));

    // one that was only heard once is held just as well
    press(7, false);
    assert(says("Press it again"));
    tap_text("Skip");
    run(900);   // a cancel takes up to a second, and nobody listens meanwhile
    cancelled();
    hold_on(7, false, 6);
    assert(r->count == 2 && says("Press Volume down"));

    // and through a tap on another button
    press(6, false);
    tap_taught(TV, "mute");
    run(900);   // a cancel takes up to a second, and nobody listens meanwhile
    cancelled();
    hold_on(6, false, 6);
    assert(r->count == 2 && says("Press Mute"));
}

static void test_next_button_at_once(void)
{
    Remote *r = second_button();
    press(1, true);
    saved(true);
    frame_now(2, true);   // a different one, straight away
    assert(last.kind == JOB_SAVE && r->count == 3 && remote_button(r, "input"));
    saved(true);
    hold_on(2, true, 4);
    assert(r->count == 3);
}

static void test_same_as(void)
{
    Remote *r = second_button();
    press(1, true);
    saved(true);
    LIT(TV, "input");
    memset(feels, 0, sizeof feels);
    press(1, true);   // Power again, on purpose
    assert(says("Same as Power") && last.kind == JOB_LISTEN && out && r->count == 2 && feels[FEEL_UNCLEAR] == 1);
    LIT(TV, "input");
    shot("teach_same");
    hold_on(1, true, 4);   // still the same press
    assert(r->count == 2 && says("Same as Power"));
    press(1, true);
    assert(last.kind == JOB_SAVE && r->count == 3);
    assert(signal_match(&remote_button(r, "input")->signal[0], &remote_button(r, "power")->signal[0]));
    saved(true);

    // anything else heard instead is a fresh start
    press(9, true);
    assert(says("Same as Volume up"));
    press(3, true);
    assert(last.kind == JOB_SAVE && r->count == 4);
    saved(true);

    // the longest label fits; one that needs two presses is accepted on the next one too
    add("TV", 0, NULL);
    for (int i = 0; i < 20 && !says("Press Channel down"); i++) {
        tap_text("Skip");
        cancelled();
    }
    press(4, false);
    press(4, false);
    r = last.remote;
    saved(true);
    run(500);   // the two presses stay up a moment first
    tap_text("Not now");
    press(4, false);
    assert(says("Press it again"));
    press(4, false);
    assert(says("Same as Channel down") && r->count == 1);
    shot("teach_same_long");
    press(4, false);
    assert(last.kind == JOB_SAVE && r->count == 2);
    saved(true);

    // the button itself, taught again, is not a duplicate of itself
    Remote *again = second_button();
    press(1, true);
    saved(true);
    tap_taught(TV, "power");
    cancelled();
    press(1, true);
    assert(last.kind == JOB_SAVE && again->count == 2);
}

// How many pixel rows of a button's wave have the colour: a row of pulses is about 11 of them.
static int ink_rows(const char *id, uint32_t colour)
{
    Spot s;
    bool there = teach_spot(TV, id, &s);
    assert(there);
    lv_area_t a;
    lv_obj_get_coords(s.obj, &a);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    int rows = 0;
    // above the round corners, where the glass shows: it is the colour of a lit button's ink
    for (int y = a.y1 + 64; y <= a.y2 - 9; y++) {
        int hits = 0;
        for (int x = a.x1 + 12; x <= a.x2 - 12; x++) hits += (pixels[y][x] & 0xFFFFFF) == colour;
        rows += hits > 8;
    }
    return rows;
}

// The press that matches is drawn under the first, and stays a moment however quick the save is.
static void test_match_shown(void)
{
    second_button();
    press(7, false);
    assert(ink_rows("power", skin->bg) < 16);   // one row of pulses and the flat line
    press(7, false);
    assert(last.kind == JOB_SAVE && ink_rows("power", skin->bg) >= 20);
    saved(true);
    LIT(TV, "input");
    assert(last.kind == JOB_LISTEN && out);   // the next one does not wait
    assert(ink_rows("power", skin->tint_text) >= 20);
    shot("teach_matched");
    run(500);
    assert(!ink_rows("power", skin->tint_text) && ink_rows("power", skin->muted) >= 8);

    // the first button's test waits for it too
    add("TV", 0, NULL);
    tap_taught(TV, "power");
    cancelled();
    press(7, false);
    press(7, false);
    saved(true);
    assert(!says("Aim the top edge") && says("Learned") && !out && ink_rows("power", skin->bg) >= 20);
    run(500);
    assert(says("Aim the top edge"));
}

static void test_redraw_before_rebuild(void)
{
    add("TV", 0, NULL);
    ui_key(K_RIGHT, true);   // the light has moved, the screen not yet
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    ui_key(K_RIGHT, false);
    run(20);
    LIT(TV, "power");
}

static void test_lights_and_waits(void)
{
    // Done turns off the light of a listen
    add("TV", 0, NULL);
    go_home();
    assert(feels[FEEL_IDLE] == 1);

    // the tune plays out before the light of a new listen
    add("Lights", 0, NULL);
    for (int i = 0; i < LAYOUTS[LIGHTS].count; i++) {
        press((uint8_t)(i + 1), true);
        saved(true);
        if (!i) tap_text("Not now");
    }
    int waiting = feels[FEEL_WAITING];
    tap_text("Show buttons");
    tap_taught(LIGHTS, "off");
    run(900);
    assert(feels[FEEL_WAITING] == waiting && out);
    run(400);
    assert(feels[FEEL_WAITING] == waiting + 1);

    // a failed send just before does not turn off the light of a listen
    Remote *two[] = {make(TV, "TV", "power"), make(FAN, "Bedroom", "")};
    boot(FINE, 2, two);
    tap_text("TV");
    key(K_ACTION);
    answer(false);
    touch(300, 200, true);
    touch(250, 200, true);
    touch(200, 200, true);
    touch(200, 200, false);
    tap_text("Learn buttons");
    memset(feels, 0, sizeof feels);
    run(3000);
    assert(!feels[FEEL_IDLE]);

    // a clock that has run for weeks
    lv_tick_inc(1u << 31);
    add("TV", 0, NULL);
    assert(feels[FEEL_WAITING] == 1);
}

static void test_sends_kept(void)
{
    // three times that cannot be sent is not asked about
    add("TV", 0, NULL);
    press(1, true);
    Remote *r = last.remote;
    saved(true);
    tap_text("Send test");
    sent();
    tap_text("No");
    answer(false);
    assert(says("Not sent") && says("Send test") && !says("Did it react") && r->sends == 3);
    tap_text("Not now");
    assert(r->sends == 1 && says("Press Power"));

    // a remote that already sends three times keeps doing so
    Remote *slow = make(FAN, "Slow", "");
    slow->sends = 3;
    boot(FINE, 1, &slow);
    tap_text("Slow");
    tap_text("Learn buttons");
    press(1, true);
    saved(true);
    tap_text("Send test");
    assert(last.sends == 3);
    sent();
    tap_text("No");
    assert(!out && slow->sends == 3 && says("Learn it again"));
    go_home();
    assert(slow->sends == 3);
    slow = make(FAN, "Slow", "");
    slow->sends = 3;
    boot(FINE, 1, &slow);
    tap_text("Slow");
    tap_text("Learn buttons");
    press(1, true);
    saved(true);
    tap_text("Not now");
    assert(slow->sends == 3);
}

static void test_kept_and_named(void)
{
    // a button taught again and not saved is what it was
    Remote *r = second_button();
    press(1, true);
    saved(true);
    const uint16_t was = remote_button(r, "power")->signal[0].us[35];
    tap_taught(TV, "power");
    cancelled();
    press(2, true);
    assert(remote_button(r, "power")->signal[0].us[35] != was);
    saved(false);
    go_home();
    assert(r->count == 2 && remote_button(r, "power")->signal[0].us[35] == was);

    // the first free name
    Remote *second = make(TV, "TV 2", NULL);
    add("TV", 1, &second);
    press(1, true);
    assert(!strcmp(last.remote->name, "TV"));
}

// A TV remote where a press is three copies of 51 durations.
static Signal tv(uint32_t code)
{
    Signal s = {0};
    for (int copy = 0; copy < 3; copy++) {
        if (copy) s.us[s.n++] = 9000;
        s.us[s.n++] = copy ? 3904 : 4011;
        s.us[s.n++] = copy ? 4106 : 4128;
        for (int i = 0; i < 24; i++) {
            s.us[s.n++] = 500;
            s.us[s.n++] = code >> i & 1 ? 1500 : 500;
        }
        s.us[s.n++] = 500;
    }
    assert(s.n == 155);
    return s;
}

// The last n durations of it, as when the receiver is armed partway through.
static Answer part_of(Signal s, int n, bool clipped)
{
    Answer a = {.kind = JOB_LISTEN, .ok = true, .n = (uint32_t)n, .at_ms = lv_tick_get()};
    memcpy(a.us, s.us + s.n - n, (size_t)n * sizeof a.us[0]);
    if (clipped) a.us[0] /= 3;
    return a;
}

static void arrives(Answer a)
{
    assert(last.kind == JOB_LISTEN && out);
    a.at_ms = lv_tick_get();
    reply(a);
}

static void test_cut_repeats(void)
{
    static const int saves[] = {0, 400, 1500}, tails[] = {103, 51, 25, 3};
    for (int i = 0; i < 3; i++)
        for (int clipped = 0; clipped < 2; clipped++) {
            Remote *r = second_button();
            arrives(part_of(tv(0x123456), 155, false));
            run((uint32_t)saves[i]);
            saved(true);
            for (int k = 0; k < 4; k++) {
                arrives(part_of(tv(0x123456), tails[k], clipped));
                assert(r->count == 2 && last.kind == JOB_LISTEN && out && says("Press Input"));
                run(200);
            }
            // a different button, though only one bit of its code differs
            run(100);
            arrives(part_of(tv(0x123457), 155, false));
            assert(last.kind == JOB_SAVE && r->count == 3);
        }

    // what was taught from a cut capture is held when the whole one follows
    Remote *r = second_button();
    arrives(part_of(tv(0x123456), 103, false));
    saved(true);
    arrives(part_of(tv(0x123456), 155, false));
    assert(r->count == 2 && says("Press Input"));
}

static void test_skip_as_a_frame_arrives(void)
{
    Remote *r = second_button();
    tap_text("Skip");
    Answer late = part_of(tv(0x123456), 155, false);
    late.ok = false;
    late.cancelled = true;
    reply(late);
    for (int i = 0; i < 4; i++) {
        run(200);
        arrives(part_of(tv(0x123456), 155, false));
        assert(r->count == 1 && last.kind == JOB_LISTEN && says("Press Input"));
    }
}

static void test_getting_ready(void)
{
    radio = false;
    add("TV", 0, NULL);
    assert(says("Getting ready...") && !says("Press") && !feels[FEEL_WAITING]);
    shot("teach_getting_ready");
    run(2000);
    assert(says("Getting ready...") && !feels[FEEL_WAITING]);
    radio = true;
    run(20);
    assert(says("Press Volume up") && feels[FEEL_WAITING] == 1);
}

static void test_names_and_limit(void)
{
    Remote *two[] = {make(TV, "TV", NULL), make(FAN, "Fan", NULL)};
    two[0]->order = 7;
    two[1]->order = 3;
    add("TV", 2, two);
    press(1, true);
    assert(!strcmp(last.remote->name, "TV 2") && last.remote->order == 8);
    saved(true);
    tap_text("Not now");
    go_home();
    assert(library->count == 3 && says("TV 2"));

    Remote *full[REMOTES_MAX];
    for (int i = 0; i < REMOTES_MAX; i++) full[i] = make(TV, "TV", "power");
    boot(FINE, REMOTES_MAX, full);
    tap_text("Add\n");
    assert(says("16 remotes is the limit") && !says("Soundbar") && !jobs);
    shot("add_full");
    key(K_ACTION);
    assert(says("Remotes") && library->count == REMOTES_MAX);
}

// ---- Extra buttons ----

static lv_obj_t *find_exact(lv_obj_t *from, const char *text)
{
    if (lv_obj_check_type(from, &lv_label_class) && !lv_obj_is_hidden(from) && !strcmp(lv_label_get_text(from), text))
        return from;
    for (uint32_t i = 0; i < lv_obj_get_child_count(from); i++) {
        lv_obj_t *found = find_exact(lv_obj_get_child(from, (int32_t)i), text);
        if (found) return found;
    }
    return NULL;
}

static lv_obj_t *kb_key(const char *label)
{
    lv_obj_t *o = find_exact(lv_screen_active(), label);
    if (!o) printf("no key %s\n", label);
    assert(o);
    lv_obj_t *key = lv_obj_get_parent(o);
    assert(lv_obj_has_state(key, KEY_STATE));
    return key;
}

static void tap_key(const char *label)
{
    lv_area_t a;
    if (!strcmp(label, "Del")) lv_obj_get_coords(lv_obj_get_parent(find_image(lv_screen_active(), icon(ICON_BACKSPACE))), &a);
    else lv_obj_get_coords(kb_key(label), &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}

static bool focused(const char *label) { return is_colour(kb_key(label), skin->blue); }

// What has been typed, or what the empty field says.
static bool field(const char *text) { return !strcmp(typing_text(), text) || find_exact(lv_screen_active(), text) != NULL; }

// Lower case letters and spaces, on the QWERTY keys.
static void type_keys(const char *text)
{
    if (find_exact(lv_screen_active(), "QWERTY")) tap_key("QWERTY");
    for (const char *c = text; *c; c++) {
        char label[2] = {*c, 0};
        tap_key(*c == ' ' ? "Space" : label);
    }
}

static const Signal *named_signal(Remote *r, const char *name)
{
    char id[LABEL_MAX + 3];
    snprintf(id, sizeof id, "x:%s", name);
    Button *b = remote_button(r, id);
    return b ? &b->signal[0] : NULL;
}

static bool selected(const char *name)
{
    lv_obj_t *label = find_exact(lv_screen_active(), name);
    if (!label) label = shown(name, true);   // a tile that shows an icon
    return label && is_colour(lv_obj_get_parent(label), skin->blue);
}

// A TV with Netflix on the named page, that page open.
static Remote *named_page(void)
{
    Remote *r = make(TV, "TV", "power vol_up x:Netflix");
    boot(FINE, 1, &r);
    tap_text("TV");
    tap_text("More");
    assert(says("Netflix") && says("Add button"));
    jobs = 0;
    return r;
}

static void test_typing(void)
{
    Remote *r = named_page();
    shot("grid_add");
    tap_text("Add button");
    assert(field("Button name") && says("2 abc") && says("Done") && !jobs);
    assert(focused("2 abc"));
    shot("type_empty");

    // no name, and a name of spaces only
    tap_key("Done");
    assert(says("Enter a name") && says("2 abc"));
    shot("type_no_name");
    tap_key("Next");
    tap_key("0 Space");
    assert(!says("Enter a name"));
    tap_key("Done");
    assert(says("Enter a name"));
    tap_key("Del");

    // the taps of a keypad cycle, and a name starts with a capital
    tap_key("2 abc");
    tap_key("2 abc");
    assert(field("B"));
    shot("type_pending");
    run(900);
    tap_key("2 abc");
    assert(field("Ba"));
    tap_key("Del");
    tap_key("Del");
    assert(field("Button name"));

    type_keys("netflix");
    assert(field("Netflix") && focused("x"));
    shot("type_qwerty");
    tap_key("Done");
    assert(says("That name is used") && !jobs);
    shot("type_name_used");
    tap_key("Del");
    assert(field("Netfli"));

    // other layers, and capitals by choice
    tap_key("123");
    shot("type_symbols");
    tap_key("7");
    assert(field("Netfli7"));
    tap_key("ABC");   // back to the letters
    tap_key("ABC");   // and to capitals
    assert(says("Q"));
    shot("type_capitals");
    tap_key("T");
    tap_key("V");
    assert(field("Netfli7TV"));
    tap_key("Clear");
    tap_key("abc");
    tap_key("a");
    assert(field("a"));   // asked for small letters, so no capital is forced
    tap_key("Keypad");
    shot("type_keypad");

    // a long name keeps its end in view
    type_keys("bcdefghijklmnopqrstuvwxyzabc");
    assert(strlen(typing_text()) == LABEL_MAX - 1);
    shot("type_long");

    // the arrow cancels, and the page is as it was
    go_home();
    assert(says("Netflix") && selected("Add button") && r->count == 3 && !jobs);
}

static void test_typing_keys(void)
{
    named_page();
    key(K_DOWN);   // Netflix, then the add tile beside it
    key(K_RIGHT);
    assert(selected("Add button"));
    shot("grid_add_focus");
    key(K_ACTION);
    assert(field("Button name"));
    key(K_ACTION);
    assert(field("A") && focused("2 abc"));
    key(K_RIGHT);
    assert(focused("3 def"));
    key(K_ACTION);
    assert(field("Ad"));
    shot("type_keys");
    key(K_DOWN);
    assert(focused("6 mno"));
    key(K_BACK);
    key(K_BACK);
    assert(field("Button name"));
    key(K_BACK);   // nothing left to delete
    assert(says("Netflix") && selected("Add button") && !jobs);
}

static void test_add_button(void)
{
    Remote *r = named_page();
    tap_text("Add button");
    type_keys("guide ");
    memset(feels, 0, sizeof feels);
    tap_key("Done");
    assert(says("Press Guide") && says("Cancel") && !says("Skip") && last.kind == JOB_LISTEN && out);
    assert(feels[FEEL_WAITING] == 1 && r->count == 3);
    shot("teach_named");
    press(1, false);
    assert(says("Press it again"));
    shot("teach_named_again");
    press(1, false);
    assert(last.kind == JOB_SAVE && last.remote == r && r->count == 4 && named_signal(r, "Guide"));
    saved(true);
    run(500);   // the two presses stay up a moment
    assert(says("Netflix") && selected("Guide") && !out && !says("Aim the top edge"));
    shot("grid_added");

    // the next one straight away; a signal another button sends is pointed out
    tap_text("Add button");
    type_keys("info");
    tap_key("Done");
    press(1, false);
    press(1, false);
    assert(says("Same as Guide") && r->count == 4);
    press(2, true);
    saved(true);
    assert(selected("Info") && r->count == 5);

    // Cancel adds nothing, by touch, key or arrow
    for (int how = 0; how < 3; how++) {
        tap_text("Add button");
        type_keys("zoom");
        tap_key("Done");
        if (!how) tap_text("Cancel");
        else if (how == 1) key(K_BACK);
        else go_home();
        assert(says("Netflix") && selected("Add button") && r->count == 5);
        cancelled();
    }

    // D-pad and blue do nothing here
    tap_text("Add button");
    type_keys("zoom");
    tap_key("Done");
    key(K_ACTION);
    key(K_UP);
    key(K_RIGHT);
    assert(says("Press Zoom") && out);
    press(3, true);
    saved(false);
    assert(says("Could not save") && says("Try again"));
    shot("teach_named_save_failed");
    go_home();
    assert(r->count == 5 && !named_signal(r, "Zoom"));

    // a long name does not fit the bar, and is still shown in full
    tap_text("Add button");
    type_keys("living room lamp on off");
    tap_key("Done");
    assert(says("Press the button") && says("Living room lamp on off"));
    shot("teach_named_long");
    press(4, true);
    saved(true);
    tap_text("Add button");
    type_keys("another long button name");
    tap_key("Done");
    press(4, true);
    assert(says("Same as another") && says("like Living room lamp on off"));
    shot("teach_named_same_long");
}

static void open_edit(const char *name);
static void tap_row(const char *text);

// Home's sync is still out: the name is typed, and listening waits for it.
static void test_add_during_sync(void)
{
    Remote *r = make(TV, "TV", "power x:Netflix");
    boot(FINE, 1, &r);
    tap_text("TV");
    go_home();
    assert(last.kind == JOB_SYNC && out);
    tap_text("TV");
    tap_text("More");
    tap_text("Add button");
    type_keys("guide");
    tap_key("Done");
    assert(last.kind == JOB_SYNC && says("One moment") && r->count == 2);
    answer(true);
    run(20);
    assert(last.kind == JOB_LISTEN && out && says("Press Guide"));
    press(1, true);
    saved(true);
    assert(selected("Guide") && r->count == 3);

    // a title too long for the bar is only what the screen is
    Remote *longer = make(TV, "Living room television 2", "power");
    boot(FINE, 1, &longer);
    open_edit("Living");
    assert(find_exact(lv_screen_active(), "Edit"));
    shot("edit_long_name");

    // and a long name that a layout's button sends is not cut in the bar
    Remote *named = make(TV, "TV", "x:Living_room_lamp_on_off");
    named->buttons[0].signal[0] = nec(9);
    boot(FINE, 1, &named);
    open_edit("TV");
    tap_row("Teach buttons");
    press(9, true);
    assert(says("Same as a named one"));
    shot("teach_same_named");
}

// A remote without named buttons has no page of them: the title opens Edit, which adds one.
static void test_edit_add(void)
{
    Remote *r = make(TV, "TV", "power vol_up");
    boot(FINE, 1, &r);
    tap_text("TV");
    assert(!says("More"));
    tap_text("TV");
    assert(says("Add button") && !jobs);
    shot("edit_add_only");
    key(K_BACK);
    assert(says("Vol") && !says("Add button"));

    tap_text("TV");
    tap_text("Add button");
    assert(field("Button name"));
    go_home();   // back to Edit
    assert(says("Add button") && says("Edit"));
    tap_text("Add button");
    type_keys("sleep");
    tap_key("Done");
    tap_text("Cancel");
    assert(says("Edit") && says("Add button"));
    cancelled();
    tap_text("Add button");
    type_keys("sleep");
    tap_key("Done");
    press(1, true);
    saved(true);
    assert(selected("Sleep") && says("More"));
    tap_text("More");
    assert(says("Vol"));

    // a slot's name is taken too
    tap_text("TV");
    tap_text("Add button");
    type_keys("power");
    tap_key("Done");
    assert(says("That name is used"));

    // an Other remote with nothing on it is offered a named button
    Remote *empty = make(OTHER, "Heater", "");
    boot(FINE, 1, &empty);
    tap_text("Heater");
    assert(says("Add button") && !says("Learn buttons"));
    shot("other_empty");
    tap_text("Add button");
    type_keys("on");
    tap_key("Done");
    press(1, true);
    saved(true);
    assert(says("Aim the top edge"));
    tap_text("Not now");
    assert(selected("On") && empty->count == 1);

    // and no more than fit
    Remote *full = make(TV, "TV", "power");
    for (int i = 0; i < BUTTONS_MAX - LAYOUTS[TV].count; i++) {
        char id[16];
        snprintf(id, sizeof id, "x:%d", i);
        learn(full, id, 1);
    }
    boot(FINE, 1, &full);
    tap_text("TV");
    tap_text("TV");
    tap_text("Add button");
    assert(says("No room for more buttons") && !says("2 abc"));
    shot("buttons_full");
    tap_text("OK");
    assert(says("Add button") && says("Edit"));
}

static void test_done_add(void)
{
    add("Lights", 0, NULL);
    for (int i = 0; i < LAYOUTS[LIGHTS].count; i++) {
        press((uint8_t)(i + 1), true);
        saved(true);
        if (!i) tap_text("Not now");
    }
    assert(says("All done") && says("Add button") && says("Finish") && says("6 buttons learned") && !out);
    shot("done_choice");
    key(K_UP);   // the first press only shows where the D-pad is
    assert(says("All done") && !out);
    shot("done_choice_focus");
    key(K_DOWN);
    assert(says("All done") && !out);
    key(K_UP);
    key(K_RIGHT);
    assert(says("All done"));
    key(K_ACTION);
    assert(field("Button name"));
    assert(library->count == 1);
    go_home();
    assert(says("Warm"));   // the remote itself

    add("Lights", 0, NULL);
    for (int i = 0; i < LAYOUTS[LIGHTS].count; i++) {
        tap_text("Skip");
        cancelled();
    }
    assert(says("No buttons learned"));
    shot("done_nothing");
    tap_text("Add button");
    type_keys("night");
    tap_key("Done");
    assert(!library->count);
    press(9, true);
    Remote *r = last.remote;
    saved(true);
    tap_text("Not now");
    assert(library->count == 1 && library->items[0] == r && selected("Night"));

    // given up on, nothing is left
    add("Lights", 0, NULL);
    for (int i = 0; i < LAYOUTS[LIGHTS].count; i++) {
        tap_text("Skip");
        cancelled();
    }
    tap_text("Add button");
    go_home();
    assert(says("No remotes yet") && !library->count);
}

static void test_other(void)
{
    Remote *tv = make(TV, "TV", "power");
    boot(FINE, 1, &tv);
    tap_text("Add\n");
    shot("add_five");
    tap_text("Other");
    assert(field("Remote name") && !jobs);
    shot("type_remote");
    type_keys("tv");
    tap_key("Done");
    assert(says("That name is used"));
    tap_key("Del");
    tap_key("Del");
    go_home();
    assert(says("Soundbar") && says("Other"));

    // the D-pad reaches it, to the right of the four, under Mix
    key(K_RIGHT);
    key(K_RIGHT);
    key(K_RIGHT);
    key(K_DOWN);
    shot("add_other_focus");
    key(K_ACTION);
    assert(field("Remote name"));
    type_keys("projector");
    tap_key("Done");
    tap_text("From your");
    assert(field("Button name"));
    go_home();   // back to the question, then to the remote's name, which is still there
    go_home();
    assert(field("Projector"));
    tap_key("Done");
    tap_text("From your");
    type_keys("power");
    tap_key("Done");
    assert(says("Press Power") && library->count == 1);
    press(1, true);
    Remote *r = last.remote;
    assert(r->kind == OTHER && !strcmp(r->name, "Projector") && r->order == 1);
    saved(true);
    assert(says("Aim the top edge"));
    shot("test_named");
    tap_text("Send test");
    assert(last.kind == JOB_SEND && last.signal == named_signal(r, "Power"));
    sent();
    tap_text("Yes");
    saved(true);
    assert(selected("Power") && library->count == 2 && library->items[1] == r);
    shot("other_added");

    // left before anything is learned, it was never there
    tap_text("Add button");
    go_home();
    go_home();
    answer(true);   // Home's sync, which a listen would wait for
    tap_text("Add\n");
    tap_text("Other");
    type_keys("amp");
    tap_key("Done");
    tap_text("From your");
    type_keys("on");
    tap_key("Done");
    tap_text("Cancel");
    assert(field("On"));   // one step back at a time, with what was typed
    cancelled();
    go_home();
    assert(says("From another"));
    go_home();
    assert(field("Amp"));
    go_home();
    assert(says("Soundbar"));
    go_home();
    assert(says("Remotes") && library->count == 2);
}

// ---- Teaching again ----

static void open_teach(const char *name)
{
    tap_text(name);
    tap_text("Teach buttons");
}

static void test_teach_again(void)
{
    // everything taught: nothing is lit until a button is tapped
    Remote *r = make(TV, "TV", NULL);
    r->sends = 3;
    boot(FINE, 1, &r);
    tap_text("TV");
    tap_text("TV");
    assert(says("Teach buttons") && says("Add button") && !jobs);
    shot("edit");
    key(K_DOWN);
    shot("edit_focus");
    key(K_UP);
    key(K_ACTION);
    assert(says("Tap one to change it") && !lit(TV) && !out && !feels[FEEL_DONE]);
    shot("teach_change");

    static Signal old[BUTTONS_MAX];
    for (int i = 0; i < r->count; i++) old[i] = r->buttons[i].signal[0];
    const int count = r->count;
    tap_taught(TV, "power");
    assert(says("Press Power") && out && last.kind == JOB_LISTEN);
    LIT(TV, "power");
    shot("teach_change_lit");
    // its own old signal is not "Same as"; a whole frame, as a shorter one is never compared
    const Signal own = nec(200);
    remote_button(r, "power")->signal[0] = own;
    Answer a = {.kind = JOB_LISTEN, .ok = true, .n = own.n, .at_ms = lv_tick_get()};
    memcpy(a.us, own.us, own.n * sizeof a.us[0]);
    reply(a);
    assert(last.kind == JOB_SAVE && !says("Same as"));
    saved(true);
    tap_taught(TV, "power");
    press(7, true);
    assert(last.kind == JOB_SAVE);
    saved(true);
    assert(says("Tap one to change it") && !out && !says("Aim the top edge") && r->sends == 3 && r->count == count);
    for (int i = 0; i < r->count; i++)
        assert(signal_match(&r->buttons[i].signal[0], &old[i]) == (strcmp(r->buttons[i].id, "power") != 0));

    // the second page is a tap away
    tap_text("More");
    tap_taught(TV, "left");
    assert(says("Press Left") && out);
    press(9, false);
    assert(says("Press it again"));
    go_home();   // Done: back to the remote, with the old signal
    assert(says("Vol") && says("OK"));
    for (int i = 0; i < r->count; i++)
        if (!strcmp(r->buttons[i].id, "left")) assert(signal_match(&r->buttons[i].signal[0], &old[i]));
    assert(r->sends == 3);
    cancelled();

    // the D-pad's blue turns the page too, and red is Done
    open_teach("TV");
    key(K_ACTION);
    assert(says("Menu") && !out);
    key(K_BACK);
    assert(says("Vol"));

    // a new signal that cannot be saved leaves the old one
    Remote *fan = make(FAN, "Fan", NULL);
    boot(FINE, 1, &fan);
    tap_text("Fan");
    open_teach("Fan");
    assert(says("Finish"));
    const Signal was = remote_button(fan, "swing")->signal[0];
    tap_taught(FAN, "swing");
    press(8, true);
    saved(false);
    go_home();
    assert(signal_match(&remote_button(fan, "swing")->signal[0], &was));

    // some untaught: the first of them is lit, and no test is asked for
    Remote *some = make(LIGHTS, "Lights", "on off");
    boot(FINE, 1, &some);
    tap_text("Lights");
    open_teach("Lights");
    LIT(LIGHTS, "brighter");
    assert(out);
    press(1, true);
    saved(true);
    assert(!says("Aim the top edge") && some->count == 3);
    go_home();

    // a remote with no layout has only the one row
    Remote *other = make(OTHER, "Heater", "x:On");
    boot(FINE, 1, &other);
    tap_text("Heater");
    tap_text("Heater");
    assert(says("Add button") && !says("Teach buttons"));
}

// ---- Edit ----

// From Home or from the remote's own screen.
static void open_edit(const char *name)
{
    tap_text(name);
    if (!says("Delete remote")) tap_text(name);
    assert(says("Delete remote"));
}

// A row of Edit or of a list, scrolled into view and tapped.
static void tap_row(const char *text)
{
    lv_obj_t *label = find_label(lv_screen_active(), text);
    if (!label) printf("no row %s\n", text);
    assert(label);
    lv_obj_scroll_to_view(lv_obj_get_parent(label), LV_ANIM_OFF);
    run(20);
    tap_text(text);
}

static void done(bool ok)
{
    assert(out && (last.kind == JOB_SAVE || last.kind == JOB_DELETE || last.kind == JOB_RESTORE));
    answer(ok);
}

static void test_edit_menu(void)
{
    Remote *r = make(TV, "TV", "power vol_up x:Netflix");
    boot(FINE, 1, &r);
    open_edit("TV");
    shot("edit_menu");
    static const char *const rows[] = {"Teach buttons", "Add button", "Named buttons", "D-pad and buttons",
                                       "Rename remote",
                                       "Send each press", "Delete a button", "Restore from SD", "Delete remote"};
    for (int i = 0; i < 9; i++) assert(says(rows[i]));
    // the D-pad walks the rows in this order, and never starts on the last one
    key(K_UP);
    shot("edit_menu_focus");
    for (int i = 0; i < 8; i++) key(K_DOWN);
    shot("edit_menu_end");
    key(K_DOWN);
    key(K_ACTION);
    assert(says("Delete TV and its SD backup?") && !jobs);
    key(K_BACK);
    // dragging scrolls and opens nothing
    touch(250, 330, true);
    for (int i = 1; i <= 8; i++) touch(250, 330 - i * 30, true);
    touch(250, 90, false);
    run(500);
    assert(says("Teach buttons") && !jobs);
    key(K_BACK);
    assert(says("Vol"));

    // a remote with nothing learned has nothing to delete or name
    Remote *empty = make(FAN, "Fan", "");
    boot(FINE, 1, &empty);
    open_edit("Fan");
    assert(!says("Named buttons") && !says("Delete a button") && says("Delete remote"));
    shot("edit_menu_empty");
}

static void test_rename(void)
{
    Remote *two[] = {make(TV, "TV", NULL), make(FAN, "Fan", NULL)};
    boot(FINE, 2, two);
    open_edit("TV");
    tap_row("Rename remote");
    assert(field("TV") && !jobs);
    shot("rename_remote");
    go_home();   // the arrow: back to Edit, nothing saved
    assert(says("Rename remote") && !jobs && !strcmp(two[0]->name, "TV"));
    tap_row("Rename remote");
    tap_key("Done");   // unchanged: nothing to save
    assert(says("Rename remote") && !jobs);

    tap_row("Rename remote");
    tap_key("Del");
    tap_key("Del");
    type_keys("fan");
    tap_key("Done");
    assert(says("That name is used") && !jobs);
    tap_key("Clear");
    type_keys("den");
    tap_key("Done");
    assert(last.kind == JOB_SAVE && last.remote == two[0] && !strcmp(two[0]->name, "den") && says("Saving..."));
    done(true);
    assert(says("Edit den"));

    // a save that fails puts the name back, and can be tried again
    tap_row("Rename remote");
    type_keys("x");
    memset(feels, 0, sizeof feels);
    tap_key("Done");
    done(false);
    assert(says("Could not save") && !strcmp(two[0]->name, "den") && feels[FEEL_FAILED] == 1);
    shot("save_failed");
    tap_text("Try again");
    assert(last.kind == JOB_SAVE && !strcmp(two[0]->name, "denx"));
    done(false);
    go_home();   // given up
    assert(says("Edit den") && !strcmp(two[0]->name, "den"));
}

static void test_sends_row(void)
{
    Remote *r = make(TV, "TV", "power");
    boot(FINE, 1, &r);
    open_edit("TV");
    assert(says("Send each press: once") && says("3 times if presses are missed"));
    tap_row("Send each press");
    assert(last.kind == JOB_SAVE && r->sends == 3);
    done(true);
    assert(says("Send each press: 3 times"));
    shot("edit_thrice");
    tap_row("Send each press");
    done(false);
    assert(says("Could not save") && r->sends == 3);
    key(K_BACK);
    assert(says("Send each press: 3 times"));
}

static void test_named_buttons(void)
{
    Remote *r = make(TV, "TV", "power x:Netflix x:Guide");
    boot(FINE, 1, &r);
    open_edit("TV");
    tap_row("Named buttons");
    assert(says("Netflix") && says("Guide") && !jobs);
    shot("named_list");
    tap_text("Netflix");
    assert(says("Teach again") && says("Rename") && says("Delete"));
    shot("named_button");

    // teaching it again: only a new signal that is saved replaces the old
    const Signal was = *named_signal(r, "Netflix"), other = *named_signal(r, "Guide");
    tap_text("Teach again");
    assert(says("Press Netflix") && out && last.kind == JOB_LISTEN);
    shot("teach_named_retaught");
    press(6, false);
    assert(says("Press it again"));
    tap_text("Cancel");
    assert(says("Teach again") && signal_match(named_signal(r, "Netflix"), &was));
    cancelled();
    tap_text("Teach again");
    press(5, true);
    saved(false);
    go_home();
    assert(says("Teach again") && signal_match(named_signal(r, "Netflix"), &was));
    tap_text("Teach again");
    press(5, true);
    saved(true);
    assert(selected("Netflix") && !signal_match(named_signal(r, "Netflix"), &was) &&
           signal_match(named_signal(r, "Guide"), &other) && r->count == 3 && r->sends == 1 && !out);

    // renaming keeps its place and its signal
    open_edit("TV");
    tap_row("Named buttons");
    tap_text("Netflix");
    jobs = 0;
    tap_text("Rename");
    assert(field("Netflix"));
    go_home();
    assert(says("Teach again") && !jobs && named_signal(r, "Netflix"));
    tap_text("Rename");
    tap_key("Clear");
    type_keys("guide");
    tap_key("Done");
    assert(says("That name is used"));
    tap_key("Clear");
    type_keys("films");
    tap_key("Done");
    assert(last.kind == JOB_SAVE && !strcmp(r->buttons[1].id, "x:films") && r->count == 3);
    done(false);
    assert(!strcmp(r->buttons[1].id, "x:Netflix"));
    tap_text("Try again");
    done(true);
    assert(says("Teach again") && says("films"));

    // a change of case only is a change
    tap_text("Rename");
    tap_key("Del");
    tap_key("ABC");
    tap_key("S");
    tap_key("Done");
    assert(last.kind == JOB_SAVE && !strcmp(r->buttons[1].id, "x:filmS"));
    done(true);

    // deleting asks, with Cancel selected
    jobs = 0;
    tap_text("Delete");
    assert(says("Delete filmS?") && says("Cancel"));
    assert(is_colour(lv_obj_get_parent(find_label(lv_screen_active(), "Cancel")), skin->blue));
    shot("delete_button");
    key(K_ACTION);
    assert(says("Teach again") && !jobs && r->count == 3);
    tap_text("Delete");
    key(K_RIGHT);
    shot("delete_button_chosen");
    key(K_LEFT);
    key(K_BACK);
    assert(says("Teach again") && !jobs && r->count == 3);
    tap_text("Delete");
    key(K_RIGHT);
    key(K_ACTION);
    assert(last.kind == JOB_SAVE && r->count == 2);
    done(false);
    assert(says("Could not save") && r->count == 3 && !strcmp(r->buttons[1].id, "x:filmS"));
    tap_text("Try again");
    done(true);
    assert(says("Named buttons") && says("Guide") && !says("filmS") && r->count == 2);

    // the last one: nothing left to list
    tap_text("Guide");
    tap_text("Delete");
    tap_text("Delete");
    done(true);
    assert(says("Edit TV") && !says("Named buttons") && r->count == 1);
    go_home();
    assert(!says("More"));
}

static void test_delete_buttons(void)
{
    Remote *r = make(TV, "TV", "power vol_up x:Netflix");
    boot(FINE, 1, &r);
    open_edit("TV");
    tap_row("Delete a button");
    assert(says("Power") && says("Volume up") && says("Netflix"));
    shot("delete_list");
    tap_text("Volume up");
    assert(says("Delete Volume up?"));
    tap_text("Cancel");
    assert(says("Netflix") && r->count == 3);
    key(K_RIGHT);
    key(K_ACTION);
    assert(says("Delete Volume up?"));
    tap_text("Delete");
    assert(last.kind == JOB_SAVE && r->count == 2 && !remote_button(r, "vol_up"));
    done(true);
    assert(says("Delete a button") && !says("Volume up") && says("Netflix"));
    tap_text("Netflix");
    tap_text("Delete");
    done(true);
    tap_text("Power");
    tap_text("Delete");
    done(true);
    assert(says("Edit TV") && !says("Delete a button") && !r->count);
    go_home();
    assert(says("No buttons yet") && says("Learn buttons"));
    shot("all_deleted");

    Remote *heater = make(OTHER, "Heater", "x:On");
    boot(FINE, 1, &heater);
    open_edit("Heater");
    tap_row("Delete a button");
    tap_text("On");
    tap_text("Delete");
    done(true);
    go_home();
    assert(says("No buttons yet") && says("Add button"));
}

static void test_delete_remote(void)
{
    Remote *two[] = {make(TV, "Living room", NULL), make(FAN, "Fan", NULL)};
    boot(FINE, 2, two);
    open_edit("Living room");
    tap_row("Delete remote");
    assert(says("Delete Living room and its SD backup?") && !jobs);
    assert(is_colour(lv_obj_get_parent(find_label(lv_screen_active(), "Cancel")), skin->blue));
    shot("delete_remote");
    tap_text("Cancel");
    assert(says("Delete remote") && library->count == 2 && !jobs);
    tap_row("Delete remote");
    key(K_ACTION);
    assert(says("Delete remote") && !jobs);

    tap_row("Delete remote");
    tap_text("Delete");
    assert(last.kind == JOB_DELETE && last.remote == two[0] && says("Deleting...") && library->count == 2);
    done(false);
    assert(says("Could not delete") && library->count == 2);
    shot("delete_failed");
    tap_text("Try again");
    assert(last.kind == JOB_DELETE && last.remote == two[0]);
    done(true);
    assert(library->count == 1 && library->items[0] == two[1] && says("Living room deleted") && !says("backup"));
    shot("deleted");
    tap_text("OK");
    assert(says("Remotes") && says("Fan") && !says("Living"));

    // without a card the backup stays
    answer(true);
    open_edit("Fan");
    tap_row("Delete remote");
    tap_text("Delete");
    assert(last.kind == JOB_DELETE);
    Answer a = {.kind = JOB_DELETE, .ok = true, .store = {.ok = true, .backup_kept = true}};
    reply(a);
    assert(says("Fan deleted") && says("The backup on the card was not deleted.") && !library->count);
    shot("deleted_backup_kept");
    key(K_ACTION);
    assert(says("No remotes yet"));
}

// Edit changes nothing while a job may be reading the remotes.
static void test_edit_waits(void)
{
    Remote *r = make(TV, "TV", "power");
    boot(FINE, 1, &r);
    tap_text("TV");
    go_home();
    assert(last.kind == JOB_SYNC && out);
    open_edit("TV");
    tap_row("Send each press");
    assert(r->sends == 1 && last.kind == JOB_SYNC && says("One moment"));
    answer(true);
    run(20);
    assert(r->sends == 3 && last.kind == JOB_SAVE);
    done(true);

    go_home();
    go_home();
    open_edit("TV");
    tap_row("Delete remote");
    tap_text("Delete");
    assert(last.kind == JOB_SYNC && library->count == 1 && !says("deleted"));
    answer(true);
    run(20);
    assert(last.kind == JOB_DELETE);
    done(true);
}

static void restore_answer(bool ok, bool backup_failed, Remote *found)
{
    assert(last.kind == JOB_RESTORE && out);
    if (found) library->items[library->count++] = found;
    StoreResult store = {.ok = ok, .backup_failed = backup_failed, .no_card = !ok && !backup_failed};
    reply((Answer){.kind = JOB_RESTORE, .ok = ok, .store = store});
}

static void test_edit_restore(void)
{
    Remote *r = make(TV, "TV", "power");
    r->order = 5;
    boot(FINE, 1, &r);
    open_edit("TV");
    static const struct { bool ok, failed; const char *says, *shot; } cases[] = {
        {true, false, "Nothing to restore", "restore_nothing"},
        {false, false, "No card found", "restore_no_card"},
        {false, true, "Restore failed. Check SD card", "restore_failed"},
    };
    for (int i = 0; i < 3; i++) {
        tap_row("Restore from SD");
        assert(says("Restoring from SD..."));
        restore_answer(cases[i].ok, cases[i].failed, NULL);
        assert(says(cases[i].says));
        shot(cases[i].shot);
        tap_text("OK");
        assert(says("Edit TV"));
    }
    tap_row("Restore from SD");
    restore_answer(true, false, make(FAN, "Fan", NULL));
    assert(says("Restored 1 remote") && !says("remotes"));
    key(K_BACK);
    tap_row("Restore from SD");
    // two more, one of them sorting before the remote being edited
    Remote *first = make(LIGHTS, "Lamp", NULL);
    library->items[2] = library->items[1];
    library->items[1] = library->items[0];
    library->items[0] = first;
    library->count = 3;
    restore_answer(true, false, make(SOUNDBAR, "Bar", NULL));
    assert(says("Restored 2 remotes"));
    shot("restore_done");
    key(K_ACTION);
    assert(says("Edit TV"));
    go_home();
    assert(says("TV") && !says("Lamp"));
    jobs = 0;
    tap_slot(r, 0, "power");
    assert(last.kind == JOB_SEND && last.remote == r);   // still the same remote
    sent();
}

// The faces of the playback buttons, drawn like the play and pause the soundbar has.
static void test_playback_icons(void)
{
    static const Slot slots[] = {{"rewind", "Rewind", true, false}, {"play", "Play/Pause", false, false},
                                 {"forward", "Forward", true, false}, {"pause", "Pause", false, false}};
    boot(FINE, 0, NULL);
    lv_obj_clean(lv_screen_active());
    lv_obj_t *keys[4];
    for (int i = 0; i < 4; i++) {
        keys[i] = box(lv_screen_active(), 37 + i * 108, 150, 100, 100);
        fill(keys[i], skin->key, 28);
        lv_obj_set_style_text_color(keys[i], lv_color_hex(skin->text), 0);
        face(keys[i], &slots[i]);
    }
    for (int i = 0; i < 4; i++) assert(lv_obj_check_type(lv_obj_get_child(keys[i], 0), &lv_image_class));
    usable("playback_icons");
    capture("playback_icons");
}

// ---- Icons ----

static void test_icons(void)
{
    // everyone knows these: icon alone
    static const char *const universal[] = {"power", "mute", "home", "play", "pause", "rewind", "forward", "up",
                                            "down", "left", "right", "timer"};
    // and these have the small sign between a rocker's + and -; every other key says its word
    static const char *const signs[] = {"vol_up", "vol_down", "speed_up", "speed_down", "brighter", "dimmer"};
    for (int k = 0; k < KIND_COUNT; k++)
        for (int i = 0; i < LAYOUTS[k].count; i++) {
            const Slot *slot = &LAYOUTS[k].slots[i];
            bool alone, expected = false, sign = false;
            for (size_t u = 0; u < sizeof universal / sizeof universal[0]; u++) expected |= !strcmp(slot->id, universal[u]);
            for (size_t u = 0; u < sizeof signs / sizeof signs[0]; u++) sign |= !strcmp(slot->id, signs[u]);
            const lv_image_dsc_t *source = icon_for(slot->id, slot->label, &alone);
            if (!source == (expected || sign)) printf("icon of %s\n", slot->id);
            assert(!source != (expected || sign) && alone == expected);
            if (source) assert((int)source->header.w == (alone ? 48 : 40));
        }
    static const char *const names[] = {
        "Power", "Mute", "Play", "Pause", "Play/Pause", "Rewind", "Fast forward", "Home", "Stop", "Next",
        "Previous", "Record", "Eject", "Search", "Settings", "Info", "Subtitles", "CC", "Volume up",
        "Volume down", "Timer", "subtitles", "  cc ", " STOP"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char id[LABEL_MAX + 3];
        snprintf(id, sizeof id, "x:%s", names[i]);
        bool alone = false;
        if (!icon_for(id, names[i], &alone)) printf("no icon for '%s'\n", names[i]);
        assert(icon_for(id, names[i], &alone) && alone);
    }
    assert(icon_sign("Volume up") == 1 && icon_sign(" volume DOWN") == -1 && !icon_sign("Mute"));
    // when in doubt, the word
    static const char *const none[] = {"Netflix", "Guide", "Sleep", "HDMI", "HDMI 1", "Picture", "Night", "Lock",
                                       "Bluetooth", "USB", "Back", "Input", "Menu", "On", "Stop it", "Red", "",
                                       "   ", "Sto"};
    for (size_t i = 0; i < sizeof none / sizeof none[0]; i++) {
        char id[LABEL_MAX + 3];
        snprintf(id, sizeof id, "x:%s", none[i]);
        bool alone;
        assert(!icon_for(id, none[i], &alone));
    }
}

// Every mask says which file it came from, the file is here with its licence, and no file is kept unused.
static void test_icon_sources(void)
{
    static char header[1 << 21];
    FILE *f = fopen("main/icon_masks.h", "r");
    assert(f);
    size_t n = fread(header, 1, sizeof header - 1, f);
    fclose(f);
    assert(n && n < sizeof header - 1);
    header[n] = 0;
    int sources = 0, masks = 0;
    for (const char *p = header; (p = strstr(p, "lv_image_dsc_t ")); p++) masks++;
    for (const char *p = header; (p = strstr(p, "// source: ")); p++, sources++) {
        char path[128] = "tools/";
        size_t length = strcspn(p + 11, "\n");
        assert(!strncmp(p + 11, "phosphor/", 9) && length < sizeof path - 7);
        strncat(path, p + 11, length);
        FILE *source = fopen(path, "r");
        if (!source) printf("no file %s\n", path);
        assert(source);
        fclose(source);
    }
    assert(masks && sources == masks);
    FILE *licence = fopen("tools/phosphor/LICENSE", "r");
    assert(licence);
    fclose(licence);
    DIR *folder = opendir("tools/phosphor");
    assert(folder);
    for (struct dirent *e; (e = readdir(folder));) {
        if (!strstr(e->d_name, ".svg")) continue;
        char line[300];
        snprintf(line, sizeof line, "// source: phosphor/%s\n", e->d_name);
        if (!strstr(header, line)) printf("%s is not used\n", e->d_name);
        assert(strstr(header, line));
    }
    closedir(folder);
}

// ---- One thing per key ----

// The labels and icons on a button.
static int things(lv_obj_t *o)
{
    int n = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *child = lv_obj_get_child(o, (int32_t)i);
        n += lv_obj_check_type(child, &lv_label_class) || lv_obj_check_type(child, &lv_image_class);
    }
    return n;
}

static void test_one_thing(void)
{
    for (int k = 0; k < OTHER; k++) {
        Remote *r = make((Kind)k, "Keys", NULL);
        boot(FINE, 1, &r);
        tap_text("Keys");
        for (int page = 0; page < layout_pages(r); page++) {
            Placed p[PLACED_MAX];
            int n = layout_place(r, page, p);
            for (int i = 0; i < n; i++) {
                Spot s = spot(r, page, p[i].slot ? p[i].slot->id : NULL);
                bool up;
                // half a rocker: its shape, its sign and the small one between
                int want = p[i].slot && rocker(p[i].slot->id, &up) ? 2 : 1;
                if (things(s.obj) != want) printf("%s: %d things\n", p[i].slot ? p[i].slot->id : "More", things(s.obj));
                assert(things(s.obj) == want);
            }
            if (layout_pages(r) > 1) tap_slot(r, page, NULL);
        }
    }
}

static const Signal *signal_of(Remote *r, const char *id) { return &remote_button(r, id)->signal[0]; }

static void test_rockers(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    tap_text("TV");
    Placed p[PLACED_MAX];
    int n = layout_place(r, 0, p);
    const Placed *up = &p[find(p, n, "vol_up")], *down = &p[find(p, n, "vol_down")];
    int x = up->x + up->w / 2, top = up->y, bottom = down->y + down->h, mid = (up->y + up->h + down->y) / 2;
    assert(down->y - (up->y + up->h) == 8);
    // which half sends what, to the edges, and the gap goes to the nearer one
    const struct { int y; const char *id; } taps[] = {{top + 2, "vol_up"},    {up->y + up->h / 2, "vol_up"},
                                                      {mid - 1, "vol_up"},    {mid + 1, "vol_down"},
                                                      {bottom - 3, "vol_down"}};
    jobs = 0;
    for (size_t i = 0; i < sizeof taps / sizeof taps[0]; i++) {
        tap(x, taps[i].y);
        assert(jobs == (int)i + 1 && last.signal == signal_of(r, taps[i].id));
        answer(true);
    }
    // a slide onto the other half ends the hold, and presses nothing there
    jobs = 0;
    touch(x, top + 40, true);
    run(200);
    assert(jobs == 1 && last.signal == signal_of(r, "vol_up"));
    touch(x, bottom - 40, true);
    answer(true);
    run(500);
    touch(x, bottom - 40, false);
    assert(jobs == 1);
    // one drawn shape, and only the half under the finger lights
    lv_obj_t *a = spot(r, 0, "vol_up").obj, *b = spot(r, 0, "vol_down").obj;
    lv_obj_t *shape_a = lv_obj_get_child(a, 0), *shape_b = lv_obj_get_child(b, 0);
    lv_area_t first, second;
    lv_obj_get_coords(shape_a, &first);
    lv_obj_get_coords(shape_b, &second);
    assert(!lv_memcmp(&first, &second, sizeof first) && first.y1 == top && first.y2 == bottom - 1);
    lv_obj_set_state(a, LV_STATE_PRESSED, true);
    assert(is_colour(shape_a, skin->text) && is_colour(shape_b, skin->tint));
    lv_obj_set_state(a, LV_STATE_PRESSED, false);
    // the small sign is the same in both, so that each half shows its part of it
    lv_obj_t *mid_a = find_image(a, icon_for("vol_up", "", &(bool){0})),
             *mid_b = find_image(b, icon_for("vol_down", "", &(bool){0}));
    assert(mid_a && mid_b);
    lv_obj_get_coords(mid_a, &first);
    lv_obj_get_coords(mid_b, &second);
    assert(!lv_memcmp(&first, &second, sizeof first));

    // a lone half is an ordinary key: the sign beside + or -
    Remote *lone = make(TV, "TV", "vol_up mute");
    boot(FINE, 1, &lone);
    tap_text("TV");
    Spot s = spot(lone, 0, "vol_up");
    assert(things(s.obj) == 2 && find_image(s.obj, icon(ICON_PLUS_SIGN)) && is_colour(s.obj, skin->tint) &&
           lv_obj_get_style_bg_opa(s.obj, 0) == LV_OPA_COVER);
    usable("lone_rocker");
    Remote *ch = make(TV, "TV", "ch_down");
    boot(FINE, 1, &ch);
    tap_text("TV");
    assert(says("CH"));
    usable("lone_channel");

    // teaching lights and fills the halves apart, and they still make one shape
    add("TV", 0, NULL);
    lv_obj_t *lit_half = NULL, *other = NULL;
    Spot found;
    bool there = teach_spot(TV, "vol_up", &found);
    assert(there);
    lit_half = found.obj;
    there = teach_spot(TV, "vol_down", &found);
    assert(there);
    other = found.obj;
    assert(is_colour(lv_obj_get_child(lit_half, 0), skin->accent) && is_colour(lv_obj_get_child(other, 0), skin->quiet));
    lv_obj_get_coords(lv_obj_get_child(lit_half, 0), &first);
    lv_obj_get_coords(lv_obj_get_child(other, 0), &second);
    assert(!lv_memcmp(&first, &second, sizeof first));
    // while a half is lit a short rocker has no small sign; only that half has a wave, in the free space
    // under its sign
    assert(!small_sign(lit_half) && !small_sign(other));
    assert(lv_obj_get_child_count(lit_half) == 3 && lv_obj_get_child_count(other) == 2);
    lv_area_t half, sign, wave;
    lv_obj_get_coords(lit_half, &half);
    lv_obj_get_coords(lv_obj_get_child(lit_half, 1), &sign);
    lv_obj_get_coords(lv_obj_get_child(lit_half, 2), &wave);
    int ink = (sign.y1 + sign.y2) / 2 + 19;   // where the + ends
    assert(wave.y1 >= ink && wave.y2 <= half.y2 && abs((wave.y1 - ink) - (half.y2 - wave.y2)) <= 2);
    // two presses that match are drawn on that half for a moment
    press(7, false);
    press(7, false);
    there = teach_spot(TV, "vol_up", &found);
    assert(there && lv_obj_get_child_count(found.obj) == 3 && ink_rows("vol_up", skin->bg) >= 0);
    lv_obj_get_coords(found.obj, &half);
    lv_obj_get_coords(lv_obj_get_child(found.obj, 2), &wave);
    assert(wave.y1 >= half.y1 && wave.y2 <= half.y2 && wave.y2 - wave.y1 >= 27);
    usable("teach_rocker_echo");
    capture("teach_rocker_echo");
    saved(true);
    run(600);
    tap_text("Not now");   // the first button's test
    run(20);
    // once taught, its tint says so: no wave
    there = teach_spot(TV, "vol_up", &found);
    assert(there && is_colour(lv_obj_get_child(found.obj, 0), skin->tint) && !small_sign(found.obj));
    assert(lv_obj_get_child_count(found.obj) == 2);
    usable("teach_rocker_taught");
    capture("teach_rocker_taught");
    tap(found.x, found.y + 110);   // its other half
    cancelled();
    there = teach_spot(TV, "vol_down", &found);
    assert(there && is_colour(lv_obj_get_child(found.obj, 0), skin->accent) && lv_obj_get_child_count(found.obj) == 3);
    lv_obj_get_coords(found.obj, &half);
    lv_obj_get_coords(lv_obj_get_child(found.obj, 2), &wave);
    assert(wave.y1 >= half.y1 && wave.y2 <= half.y2 - 44);
    usable("teach_rocker_minus");
    capture("teach_rocker_minus");
    press(9, true);
    saved(true);
    run(600);
    // both taught and neither lit or waving: alike, so the small sign is back
    there = teach_spot(TV, "vol_up", &found);
    assert(there && small_sign(found.obj));
    usable("teach_rocker_both");
    capture("teach_rocker_both");

    // two halves alike keep it, short or tall
    add("TV", 0, NULL);
    tap_taught(TV, "power");
    cancelled();
    there = teach_spot(TV, "vol_up", &found);
    assert(there && small_sign(found.obj));
    // a tall one keeps it when the halves differ too, wholly in the quieter one
    add("Fan", 0, NULL);
    there = teach_spot(FAN, "speed_up", &found);
    assert(there && lv_obj_get_height(found.obj) > 130 && !small_sign(found.obj));
    lv_obj_get_coords(found.obj, &half);
    there = teach_spot(FAN, "speed_down", &found);
    assert(there && small_sign(found.obj));
    lv_obj_get_coords(small_sign(found.obj), &sign);
    assert(sign.y1 >= half.y2 + 1);
    usable("teach_rocker_tall");
    capture("teach_rocker_tall");
    add("Soundbar", 0, NULL);
    there = teach_spot(SOUNDBAR, "bass_up", &found);
    assert(there && small_sign(found.obj) && find_label(found.obj, "Bass"));
}

// A pressed half fills without drawing in, and nothing changes in the other one.
static void test_pressed_half(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    tap_text("TV");
    lv_obj_t *a = spot(r, 0, "vol_up").obj, *b = spot(r, 0, "vol_down").obj;
    lv_area_t high, low;
    lv_obj_get_coords(a, &high);
    lv_obj_get_coords(b, &low);
    lv_refr_now(NULL);
    static uint32_t before[SCREEN_H][SCREEN_W];
    lv_memcpy(before, pixels, sizeof before);
    lv_obj_set_state(a, LV_STATE_PRESSED, true);
    run(40);
    lv_refr_now(NULL);
    assert(!lv_obj_get_style_transform_width(a, 0) && !lv_obj_get_style_transform_height(a, 0));
    for (int y = low.y1; y <= low.y2; y++)
        for (int x = low.x1; x <= low.x2; x++) assert(pixels[y][x] == before[y][x]);
    assert(pixels[high.y1 + 12][(high.x1 + high.x2) / 2] != before[high.y1 + 12][(high.x1 + high.x2) / 2]);
    lv_obj_set_state(a, LV_STATE_PRESSED, false);
}

// Half a rocker by itself in little room: what it changes stays clear of its sign.
static void test_short_lone_halves(void)
{
    static const Slot slots[] = {{"bass_down", "Bass down", true, false}, {"speed_up", "Speed up", true, false},
                                 {"dimmer", "Dimmer", true, false},       {"ch_up", "Channel up", true, false}};
    for (int high = 64; high <= 104; high += 40) {
        boot(FINE, 0, NULL);
        lv_obj_clean(lv_screen_active());
        for (int i = 0; i < 4; i++) {
            lv_obj_t *o = box(lv_screen_active(), 63 + i * 96, 150, 88, high);
            fill(o, skin->tint, 28);
            lv_obj_set_style_text_color(o, lv_color_hex(skin->tint_text), 0);
            face(o, &slots[i]);
            lv_obj_update_layout(o);
            lv_area_t cell, a, b;
            lv_obj_get_coords(o, &cell);
            lv_obj_t *sign = find_image(o, icon(i == 1 || i == 3 ? ICON_PLUS_SIGN : ICON_MINUS_SIGN));
            assert(sign);
            assert(lv_obj_get_child_count(o) >= 2);   // the quantity is drawn beside it
            lv_obj_get_coords(sign, &b);
            for (uint32_t c = 0; c < lv_obj_get_child_count(o); c++) {
                lv_obj_t *other = lv_obj_get_child(o, (int32_t)c);
                if (other == sign) continue;
                lv_obj_get_coords(other, &a);
                // inside the key, and clear of the sign's 38 px of ink
                int cx = (b.x1 + b.x2 + 1) / 2, cy = (b.y1 + b.y2 + 1) / 2;
                assert(a.x1 >= cell.x1 && a.x2 <= cell.x2 && a.y1 >= cell.y1 && a.y2 <= cell.y2);
                assert(a.x2 < cx - 19 || a.x1 > cx + 19 || a.y2 - 5 < cy - (i == 1 || i == 3 ? 19 : 5));
            }
        }
    }
}

static lv_obj_t *find_exact(lv_obj_t *from, const char *text);

static lv_obj_t *named_tile(int i) { return lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(shown("Netflix", false))), i); }

static void test_named_faces(void)
{
    Remote *r = make(OTHER, "Projector", "x:Power x:Netflix x:Red x:Blue x:Subtitles x:CC x:Volume_up x:Stop "
                                         "x:HDMI_1 x:Green x:Yellow");
    boot(FINE, 1, &r);
    tap_text("Projector");
    bool alone;
    assert(things(named_tile(0)) == 1 && find_image(named_tile(0), icon_for("x:Power", "Power", &alone)));
    assert(things(named_tile(1)) == 1 && says("Netflix"));
    // a coloured key is its colour with its initial, readable on it: colour is never the only signal
    const uint32_t colours[] = {skin->red, skin->blue, skin->green, skin->yellow};
    const char *const initials[] = {"R", "B", "G", "Y"};
    const int at[] = {2, 3, 9, 10};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *o = named_tile(at[i]), *letter = find_exact(o, initials[i]);
        assert(things(o) == 1 && letter && is_colour(lv_obj_get_child(o, 0), colours[i]));
    }
    // the choice is a ring here, not the blue fill
    key(K_RIGHT);
    key(K_LEFT);
    assert(is_colour(named_tile(0), skin->key) && lv_obj_has_state(named_tile(0), LV_STATE_CHECKED) &&
           lv_obj_get_style_border_width(named_tile(0), 0) > 0);
    // on a coloured key the ring stands off, with glass between, in every theme
    key(K_RIGHT);
    key(K_DOWN);
    lv_obj_t *red = named_tile(2);
    if (!lv_obj_has_state(red, LV_STATE_CHECKED)) key(K_LEFT);
    assert(lv_obj_has_state(red, LV_STATE_CHECKED));
    lv_area_t cell;
    lv_obj_get_coords(red, &cell);
    const Skin *mine = skin;
    for (int theme = 0; theme < SKIN_COUNT; theme++) {
        skin_use(theme);
        screen_changed();
        run(20);
        for (int i = 0; i < 4; i++) {
            const uint32_t fills[] = {skin->red, skin->blue, skin->green, skin->yellow};
            lv_obj_t *o = named_tile(at[i]), *face = lv_obj_get_child(o, 0), *letter = find_exact(o, initials[i]);
            assert(contrast(lv_obj_get_style_text_color(letter, 0), lv_color_hex(fills[i])) >= 4.5);
            lv_obj_set_state(o, LV_STATE_CHECKED, true);
            run(100);   // the key draws in as it is chosen
            int in = -lv_obj_get_style_transform_width(face, 0), ring = lv_obj_get_style_border_width(o, 0);
            double ring_to_glass = contrast(lv_obj_get_style_border_color(o, 0), lv_color_hex(skin->bg)),
                   glass_to_fill = contrast(lv_color_hex(skin->bg), lv_color_hex(fills[i]));
            if (ring_to_glass < 3) printf("%s %s: ring %.2f fill %.2f\n", skin->name, initials[i], ring_to_glass, glass_to_fill);
            assert(ring >= 4 && in - ring >= 3 && lv_obj_get_style_bg_opa(o, 0) == LV_OPA_TRANSP && ring_to_glass >= 3);
        }
        lv_refr_now(NULL);
        lv_obj_get_coords(named_tile(2), &cell);
        // the pixel between the ring and the key is glass
        lv_obj_set_state(named_tile(2), LV_STATE_CHECKED, true);
        run(100);
        lv_refr_now(NULL);
        assert((pixels[(cell.y1 + cell.y2) / 2][cell.x1 + 6] & 0xFFFFFF) == skin->bg);
    }
    skin_use((int)(mine - SKINS));
    screen_changed();
    run(20);
    // two that would look alike both say their names; a volume by itself has its sign
    assert(says("Subtitles") && says("CC"));
    assert(things(named_tile(6)) == 2 && find_image(named_tile(6), icon(ICON_PLUS_SIGN)) && !says("Volume"));
    assert(things(named_tile(7)) == 1 && find_image(named_tile(7), icon_for("x:Stop", "Stop", &alone)));
    assert(says("HDMI 1") && things(named_tile(8)) == 1);
    // and the one that adds is a plus
    assert(things(named_tile(11)) == 1 && find_image(named_tile(11), icon(ICON_PLUS)));
    jobs = 0;
    lv_area_t a;
    lv_obj_get_coords(named_tile(2), &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
    assert(jobs == 1 && last.signal == signal_of(r, "x:Red"));
    answer(true);
    shot("named_faces");
}

// ---- Polish ----

static lv_obj_t *button_of(const char *label) { return lv_obj_get_parent(find_label(lv_screen_active(), label)); }

// The widest mask on a button, and how many it has.
static int biggest_icon(lv_obj_t *o, int *count)
{
    int most = 0;
    *count = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *child = lv_obj_get_child(o, (int32_t)i);
        if (!lv_obj_check_type(child, &lv_image_class)) continue;
        (*count)++;
        lv_obj_update_layout(child);
        if (lv_obj_get_width(child) > most) most = lv_obj_get_width(child);
    }
    return most;
}

static void test_polish(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    int icons;
    // a tile with few neighbours is told at a glance
    assert(biggest_icon(button_of("TV"), &icons) == 96);
    tap_text("TV");

    Spot vol = spot(r, 0, "vol_up");
    // the keys used less step back; the ones used most do not
    Spot input = spot(r, 0, "input"), power = spot(r, 0, "power");
    assert(is_colour(input.obj, skin->quiet) && is_colour(power.obj, skin->key) &&
           is_colour(lv_obj_get_child(vol.obj, 0), skin->tint));
    assert(lv_color_eq(lv_obj_get_style_text_color(input.obj, 0), lv_color_hex(skin->muted)));

    // a key gives way at once under the finger, once it has been drawn, and eases back
    lv_refr_now(NULL);
    assert(!lv_obj_get_style_transform_width(power.obj, 0));
    lv_obj_set_state(power.obj, LV_STATE_PRESSED, true);
    run(40);   // one turn of the animations
    assert(lv_obj_get_style_transform_width(power.obj, 0) == -3 && lv_obj_get_style_transform_height(power.obj, 0) == -3);
    lv_refr_now(NULL);
    lv_obj_set_state(power.obj, LV_STATE_PRESSED, false);
    run(30);
    assert(lv_obj_get_style_transform_width(power.obj, 0) < 0);
    run(100);
    assert(!lv_obj_get_style_transform_width(power.obj, 0));

    // one or two named buttons are large
    Remote *lamp = make(OTHER, "Lamp", "x:Warm x:Red");
    boot(FINE, 1, &lamp);
    tap_text("Lamp");
    assert(lv_obj_get_height(button_of("Warm")) >= 150);

    // the second choice is a dark or pale red, so that the main one wins
    add("TV", 0, NULL);
    press(1, true);
    saved(true);
    assert(says("Not now"));
    lv_obj_t *later = button_of("Not now");
    assert(is_colour(later, skin->second));
    assert(is_colour(button_of("Send test"), skin->blue));
}

// ---- Themes ----

static double tones(uint32_t a, uint32_t b) { return contrast(lv_color_hex(a), lv_color_hex(b)); }

static void test_skins(void)
{
    static const char *const names[] = {"Black", "Mint",  "Ocean", "Amber", "Violet",
                                        "White", "Sage",  "Sky",   "Paper", "Rose"};
    assert(SKIN_COUNT == 10);
    // a stored number that no longer exists gives Black
    skin_use(10);
    assert(skin == &SKINS[0]);
    skin_use(-1);
    assert(skin == &SKINS[0]);
    skin_use(9);
    assert(!strcmp(skin->name, "Rose"));
    for (int i = 0; i < SKIN_COUNT; i++) {
        const Skin *s = &SKINS[i];
        assert(!strcmp(s->name, names[i]));
        assert((tones(s->bg, 0x000000) < tones(s->bg, 0xFFFFFF)) == (i < 5));   // dark, then light
        // what is written, and on what
        const uint32_t pairs[][2] = {{s->text, s->bg},       {s->muted, s->bg},        {s->text, s->key},
                                     {s->muted, s->key},     {s->muted, s->quiet},     {s->tint_text, s->tint},
                                     {s->bg, s->accent},     {s->accent, s->bg},       {s->accent, s->key},
                                     {s->text, s->second},   {s->bg, s->text},         {s->mark_text, s->blue},
                                     {s->mark_text, s->red}, {s->mark_pushed_text, s->blue_pushed},
                                     {s->mark_pushed_text, s->red_pushed}};
        for (size_t p = 0; p < sizeof pairs / sizeof pairs[0]; p++) {
            if (tones(pairs[p][0], pairs[p][1]) < 4.5) printf("%s: pair %d\n", s->name, (int)p);
            assert(tones(pairs[p][0], pairs[p][1]) >= 4.5);
        }
        // and every button from the glass
        const uint32_t buttons[] = {s->key, s->tint, s->accent, s->second, s->blue, s->red};
        for (size_t b = 0; b < sizeof buttons / sizeof buttons[0]; b++) assert(tones(buttons[b], s->bg) >= 1.175);
        assert(tones(s->quiet, s->bg) >= 1.095);
        assert(tones(s->tint, s->key) >= 1.175);   // the keys used most stand out from the others
        assert((s->blue & 255) > (s->blue >> 16) && (s->red >> 16) > (s->red & 255));
    }
}

static void test_skin_page(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    tap(PALETTE_X, ARROW_Y);
    assert(says("Themes") && !says("Skins") && !jobs);
    for (int i = 0; i < SKIN_COUNT; i++) assert(says(SKINS[i].name));
    // two rows of five, dark above light
    for (int i = 0; i < SKIN_COUNT; i++) {
        lv_area_t a, above;
        lv_obj_get_coords(button_of(SKINS[i].name), &a);
        lv_obj_get_coords(button_of(SKINS[i % 5].name), &above);
        assert(a.x1 == above.x1 && (i < 5 ? a.y1 == above.y1 : a.y1 > above.y2));
    }
    shot("skins");
    tap_text("Amber");
    assert(skin == &SKINS[3] && last.kind == JOB_SETTING && last.skin == 3 && jobs == 1);
    shot("skins_chosen");
    // another, chosen before the first is stored
    tap_text("Rose");
    assert(skin == &SKINS[9] && jobs == 1);
    answer(true);
    assert(last.kind == JOB_SETTING && last.skin == 9 && jobs == 2);
    // not stored: it applies all the same, and nothing is said
    answer(false);
    assert(skin == &SKINS[9] && jobs == 2 && says("Themes") && !says("fail") && !feels[FEEL_FAILED]);
    key(K_LEFT);
    assert(skin == &SKINS[8] && last.kind == JOB_SETTING && last.skin == 8);
    answer(true);
    key(K_UP);
    assert(skin == &SKINS[3]);
    answer(true);
    key(K_DOWN);
    assert(skin == &SKINS[8]);
    answer(true);
    int before = jobs;
    key(K_DOWN);   // nothing below
    assert(skin == &SKINS[8] && jobs == before);
    key(K_BACK);
    assert(says("Remotes") && !says("Themes"));
    // the D-pad reaches the button too
    answer(true);
    key(K_UP);
    key(K_UP);
    key(K_ACTION);
    assert(says("Themes"));
    tap(ARROW_X, ARROW_Y);
    assert(says("Remotes"));
}

static void test_skin_switching(void)
{
    Remote *r = make(TV, "TV", NULL);
    boot(FINE, 1, &r);
    tap_text("TV");
    // during a send: the job is left alone, and the choice is stored after it
    tap_slot(r, 0, "power");
    assert(last.kind == JOB_SEND && out && jobs == 1);
    ui_skin(2);
    run(20);
    assert(skin == &SKINS[2] && out && jobs == 1);
    check("switched while sending");
    answer(true);
    assert(last.kind == JOB_SETTING && last.skin == 2 && jobs == 2);
    answer(true);
    // during a hold by finger, whose button goes: it repeats no more
    Spot s = spot(r, 0, "vol_up");
    touch(s.x, s.y, true);
    run(300);
    assert(last.kind == JOB_SEND && out && jobs == 3);
    ui_skin(3);
    run(20);
    assert(jobs == 3);
    answer(true);
    assert(last.kind == JOB_SETTING && jobs == 4);
    answer(true);
    run(500);
    assert(jobs == 4);
    touch(s.x, s.y, false);
    assert(jobs == 4);
    // a press while the choice is being stored goes out after it
    ui_skin(1);
    run(20);
    tap_slot(r, 0, "power");
    assert(last.kind == JOB_SETTING && jobs == 5);
    answer(true);
    assert(last.kind == JOB_SEND && jobs == 6);
    answer(true);
    // during a sync
    go_home();
    assert(last.kind == JOB_SYNC && out && jobs == 7);
    ui_skin(4);
    run(20);
    assert(skin == &SKINS[4] && jobs == 7);
    answer(true);
    assert(last.kind == JOB_SETTING && last.skin == 4 && jobs == 8);
    answer(true);
    assert(jobs == 8);
}

// ---- Playback ----

#define OLD_TV "power input mute back up home left ok right menu down vol_up vol_down ch_up ch_down"

// A TV saved before it had playback buttons.
static void test_old_tv(void)
{
    Remote *old = make(TV, "TV", OLD_TV);
    static char saved_text[64 * 1024];
    size_t len = remote_format(old, saved_text, sizeof saved_text);
    assert(len);
    Remote *r = calloc(1, sizeof *r);
    bool loaded = remote_parse(r, saved_text, len);
    assert(loaded && r->count == 15);
    free(old);
    boot(FINE, 1, &r);
    tap_text("TV");
    Placed p[PLACED_MAX];
    for (int page = 0; page < layout_pages(r); page++) {
        int n = layout_place(r, page, p);
        assert(find(p, n, "rewind") < 0 && find(p, n, "play") < 0 && find(p, n, "forward") < 0 &&
               find(p, n, "pause") < 0);
    }
    shot("tv_without_playback");
    tap_text("TV");
    tap_text("Teach buttons");
    assert(says("Press Rewind") && out);
    LIT(TV, "rewind");
    shot("teach_rewind");
}

// ---- What the review asked for ----

static void find_key(void *context, const dk_item *item)
{
    struct { const char *label; int x, y; } *at = context;
    if ((item->role == DK_KEY || item->role == DK_PRIMARY) && !strcmp(item->label, at->label))
        at->x = item->x, at->y = item->y;
}

static void test_names_case(void)
{
    Remote *r = make(TV, "TV", "power x:NETFLIX");
    boot(FINE, 1, &r);
    tap_text("TV");
    tap_text("More");
    tap_text("Add button");
    type_keys("netflix");
    tap_key("Done");
    assert(says("That name is used") && !jobs);
    // a name the kind has a button for, taught or not
    tap_key("Clear");
    type_keys("menu");
    tap_key("Done");
    assert(says("That name is used") && !jobs);

    // the symbols' way back to the letters is not the case key
    tap_key("Clear");
    tap_key("123");
    tap_key("ABC");
    tap_key("a");
    assert(field("A"));

    // automatic remote names too
    Remote *lower = make(TV, "tv", "power");
    add("TV", 1, &lower);
    press(1, true);
    assert(!strcmp(last.remote->name, "TV 2"));
}

// What the layout in typing.c relies on: where the keyboard has its rows and what it calls its keys.
typedef struct { char text[512]; int row, left[5], right[5]; } Keys;

static void note_key(void *context, const dk_item *item)
{
    Keys *keys = context;
    if (item->role != DK_KEY && item->role != DK_PRIMARY) return;
    int row = (item->y - 98) / 73;
    assert(item->y == 134 + 73 * row);
    size_t n = strlen(keys->text);
    if (row != keys->row) n += (size_t)sprintf(keys->text + n, "|"), keys->row = row;
    sprintf(keys->text + n, "%s ", item->label);
    int from = item->x - item->width / 2, to = item->x + item->width / 2;
    if (!keys->right[row] || from < keys->left[row]) keys->left[row] = from;
    if (to > keys->right[row]) keys->right[row] = to;
}

static void test_keyboard_pinned(void)
{
    static dot_keyboard kb;
    static char value[LABEL_MAX];
    static const dk_config config = {.mode = DK_MESSAGE, .submit = "Done", .shortcuts = {".", "-", "+", "/"},
                                     .lowercase = true};
    bool ok = dk_open(&kb, &config, value, sizeof value);
    assert(ok);
    static const struct { const char *tap, *keys; } layers[] = {
        {NULL, "ABC 2 abc 3 def |4 ghi 5 jkl 6 mno |7 pqrs 8 tuv 9 wxyz |Clear 0 Space 123 |Del Next QWERTY Done "},
        {"ABC", "abc 2 ABC 3 DEF |4 GHI 5 JKL 6 MNO |7 PQRS 8 TUV 9 WXYZ |Clear 0 Space 123 |Del Next QWERTY Done "},
        {"123", "1 2 3 4 5 6 7 8 9 0 |. , : ; / ? & = + - |@ _ # ! % ( ) ' * $ |. - + / ABC |Del Space QWERTY Done "},
        {"ABC", "abc 2 ABC 3 DEF |4 GHI 5 JKL 6 MNO |7 PQRS 8 TUV 9 WXYZ |Clear 0 Space 123 |Del Next QWERTY Done "},
        {"QWERTY", "Q W E R T Y U I O P |A S D F G H J K L |abc Z X C V B N M Clear |. - + / 123 |Del Space Keypad Done "},
        {"abc", "q w e r t y u i o p |a s d f g h j k l |ABC z x c v b n m Clear |. - + / 123 |Del Space Keypad Done "},
    };
    for (size_t i = 0; i < sizeof layers / sizeof layers[0]; i++) {
        static Keys keys;
        if (layers[i].tap) {   // by the key's own place, as typing.c taps it
            struct { const char *label; int x, y; } at = {layers[i].tap, -1, -1};
            dk_draw(&kb, 0, NULL, find_key, &at);
            assert(at.x >= 0);
            dk_tap(&kb, at.x, at.y, 0);
        }
        keys = (Keys){0};
        dk_draw(&kb, 0, NULL, note_key, &keys);
        if (strcmp(keys.text, layers[i].keys)) printf("layer %d is '%s'\n", (int)i, keys.text);
        assert(!strcmp(keys.text, layers[i].keys));
        for (int row = 0; row < 5; row++) assert(abs(keys.left[row] + keys.right[row] - 410) <= 2);
    }
}

// ---- Motion ----

static bool sends_mute(const Remote *r)
{
    return out && last.kind == JOB_SEND && last.remote == r && last.signal->n &&
           last.signal == &remote_button((Remote *)r, "mute")->signal[0];
}

static Remote *flipping(void)
{
    Remote *r = make(TV, "TV", "power mute vol_up");
    r->flip_mute = true;
    boot(FINE, 1, &r);
    assert(!ui_wants_motion());   // nothing on Home cares
    tap_text("TV");
    jobs = 0;
    assert(ui_wants_motion());
    return r;
}

static void turn_over(Motion what)
{
    ui_motion(what);
    run(20);
}

static void test_face_down_mutes(void)
{
    Remote *r = flipping();
    turn_over(MOTION_FACE_UP);   // nothing was muted
    turn_over(MOTION_PICKED_UP);
    assert(!jobs);
    turn_over(MOTION_FACE_DOWN);
    assert(jobs == 1 && sends_mute(r));
    sent();
    turn_over(MOTION_FACE_UP);
    assert(jobs == 2 && sends_mute(r));
    sent();
    turn_over(MOTION_FACE_UP);
    assert(jobs == 2);

    // turned back while the first is still going out: the second follows it
    r = flipping();
    turn_over(MOTION_FACE_DOWN);
    turn_over(MOTION_FACE_UP);
    assert(jobs == 1);
    sent();
    run(20);
    assert(jobs == 2 && sends_mute(r));
    sent();

    // one that did not go out is not taken back
    r = flipping();
    turn_over(MOTION_FACE_DOWN);
    answer(false);
    assert(says("Not sent"));
    turn_over(MOTION_FACE_UP);
    assert(jobs == 1);

    // Mute pressed by hand in between: the TV is as the user wants it
    r = flipping();
    turn_over(MOTION_FACE_DOWN);
    sent();
    key(K_BACK);   // TV: red is Back, which was not learned, so Mute
    sent();
    turn_over(MOTION_FACE_UP);
    assert(jobs == 2);

    // gone Home meanwhile: the TV still gets its sound back
    r = flipping();
    turn_over(MOTION_FACE_DOWN);
    sent();
    go_home();
    answer(true);   // the sync
    jobs = 0;
    assert(ui_wants_motion());
    turn_over(MOTION_FACE_UP);
    assert(jobs == 1 && sends_mute(r));
    sent();
    assert(!ui_wants_motion());
}

static void test_face_down_ignored(void)
{
    // another job is running
    Remote *r = flipping();
    tap_slot(r, 0, "vol_up");
    turn_over(MOTION_FACE_DOWN);
    assert(jobs == 1);
    sent();
    run(2000);
    turn_over(MOTION_FACE_UP);
    assert(jobs == 1);

    // off, or Mute not taught
    r = make(TV, "TV", "power mute");
    Remote *mute_less = make(TV, "Other TV", "power");
    mute_less->flip_mute = true;
    Remote *both[] = {r, mute_less};
    boot(FINE, 2, both);
    turn_over(MOTION_FACE_DOWN);   // on Home
    tap_text("TV");
    jobs = 0;
    assert(!ui_wants_motion());
    turn_over(MOTION_FACE_DOWN);
    go_home();
    answer(true);
    tap_text("Other TV");
    jobs = 0;
    turn_over(MOTION_FACE_DOWN);
    turn_over(MOTION_FACE_UP);
    assert(!jobs);

    // in Edit, on the skins and while teaching
    r = flipping();
    open_edit("TV");
    assert(!ui_wants_motion());
    turn_over(MOTION_FACE_DOWN);
    tap_row("Teach buttons");
    jobs = 0;
    turn_over(MOTION_FACE_DOWN);
    assert(!jobs && last.kind == JOB_LISTEN);

    // and a teaching walk is not interrupted to take a mute back
    r = flipping();
    turn_over(MOTION_FACE_DOWN);
    sent();
    open_edit("TV");
    tap_row("Teach buttons");
    jobs = 0;
    turn_over(MOTION_FACE_UP);
    run(5000);
    assert(!jobs);
    key(K_BACK);
    cancelled();
    run(100);
    assert(!jobs);
}

static void test_flip_row(void)
{
    Remote *quiet = make(TV, "TV", "power vol_up");
    boot(FINE, 1, &quiet);
    open_edit("TV");
    assert(!says("face down"));

    Remote *r = make(TV, "TV", "power mute");
    boot(FINE, 1, &r);
    open_edit("TV");
    assert(says("Mute when face down: off") && !r->flip_mute);
    lv_obj_scroll_to_view(lv_obj_get_parent(find_label(lv_screen_active(), "face down")), LV_ANIM_OFF);
    shot("edit_flip_off");
    tap_row("Mute when face down");
    assert(last.kind == JOB_SAVE && last.remote == r && r->flip_mute);
    done(true);
    assert(says("Mute when face down: on"));
    shot("edit_flip_on");
    tap_row("Mute when face down");
    done(false);
    assert(says("Could not save") && r->flip_mute);
    key(K_BACK);
    assert(says("Mute when face down: on"));

    // the D-pad reaches it, after the send count
    go_home();
    open_edit("TV");
    for (int i = 0; i < 6; i++) key(K_DOWN);   // Teach, Add, Keys, Rename, Send, this
    key(K_ACTION);
    assert(last.kind == JOB_SAVE && !r->flip_mute);
    done(true);
}

// ---- NFC tags ----

#define TAG_A "04:A2:3B:91"
#define TAG_B "04:A2:3B:91:5C:12:80"
#define TAG_C "01:02:03:04"
#define PHONE "08:A2:3B:91"

static Remote *tagged_tv, *tagged_fan;

static void boot_tagged(void)
{
    tagged_tv = make(TV, "TV", "power mute vol_up x:Netflix");
    tagged_fan = make(FAN, "Fan", "power speed_up");
    bool ok = remote_link(tagged_tv, TAG_A) && remote_link(tagged_fan, TAG_B);
    assert(ok);
    Remote *both[] = {tagged_tv, tagged_fan};
    boot(FINE, 2, both);
}

static void near(const char *tag)
{
    ui_tag(tag);
    run(20);
}

static bool on_fan(void) { return says("Fan") && !says("TV") && !says("Edit") && !says("Add"); }
static bool on_tv(void) { return says("TV") && !says("Fan") && !says("Edit") && !says("Add"); }

static void test_tag_opens(void)
{
    boot_tagged();
    near(TAG_B);   // from Home
    assert(on_fan() && feels[FEEL_HEARD] == 1 && !feels[FEEL_HERE]);
    near(TAG_B);   // open already: felt, not heard
    assert(on_fan() && feels[FEEL_HEARD] == 1 && feels[FEEL_HERE] == 1);
    near(TAG_A);   // from another remote
    assert(on_tv() && feels[FEEL_HEARD] == 2);
    tap_text("More");
    near(TAG_A);
    assert(says("Netflix"));   // the page stays
    near(TAG_B);
    assert(on_fan() && !jobs);

    // from Edit's menu and the skins
    boot_tagged();
    open_edit("TV");
    near(TAG_B);
    assert(on_fan());
    boot_tagged();
    tap(PALETTE_X, ARROW_Y);
    near(TAG_B);
    assert(on_fan());

    // a finger that was down acts on nothing
    boot_tagged();
    tap_text("TV");
    jobs = 0;
    Spot s = spot(tagged_tv, 0, "power");
    touch(s.x, s.y, true);
    near(TAG_B);
    touch(s.x, s.y, false);
    assert(!jobs && on_fan());
}

static void test_tag_waits(void)
{
    // however it waited, one kept too long is forgotten: here behind a button held for six seconds
    boot_tagged();
    tap_text("TV");
    Spot held = spot(tagged_tv, 0, "vol_up");
    touch(held.x, held.y, true);
    run(200);
    near(TAG_B);
    for (int i = 0; i < 10; i++) {
        sent();
        run(600);
    }
    touch(held.x, held.y, false);
    sent();
    run(100);
    assert(on_tv() && !out);

    // a send answers first
    boot_tagged();
    tap_text("TV");
    jobs = 0;
    tap_slot(tagged_tv, 0, "vol_up");
    near(TAG_B);
    assert(on_tv());
    sent();
    assert(on_fan() && jobs == 1);

    // a held button finishes first
    boot_tagged();
    tap_text("TV");
    Spot s = spot(tagged_tv, 0, "vol_up");
    touch(s.x, s.y, true);
    run(200);
    near(TAG_B);
    sent();
    assert(on_tv() && out);
    touch(s.x, s.y, false);
    sent();
    assert(on_fan());

    // and Home's sync
    boot_tagged();
    tap_text("TV");
    go_home();
    assert(last.kind == JOB_SYNC && out);
    near(TAG_C);
    assert(!says("New tag"));
    answer(true);
    run(20);
    assert(says("New tag"));
}

static void test_tag_never_interrupts(void)
{
    // teaching
    boot_tagged();
    tap_text("Add\nremote");
    near(TAG_B);
    assert(!on_fan());
    boot_tagged();
    open_edit("TV");
    tap_row("Teach buttons");
    assert(last.kind == JOB_LISTEN);
    near(TAG_B);
    near(TAG_C);
    assert(last.kind == JOB_LISTEN && out && !listen_cancels && !says("New tag") && !on_fan());

    // typing
    boot_tagged();
    open_edit("TV");
    tap_row("Rename remote");
    near(TAG_B);
    near(TAG_C);
    assert(field("TV"));
    go_home();
    assert(says("Rename remote"));   // and it does not turn up later

    // a delete question
    tap_row("Delete remote");
    near(TAG_B);
    near(TAG_C);
    assert(says("Delete TV and its SD backup?"));
    tap_text("Cancel");
    assert(says("Rename remote"));
}

static void test_tag_offer(void)
{
    boot_tagged();
    near(PHONE);   // a phone's made-up ID is not offered
    assert(says("Remotes") && !says("New tag"));
    near(TAG_C);
    assert(says("New tag. Link it") && says("TV") && says("Fan") && says("Not now") && feels[FEEL_HEARD] == 1);
    shot("tag_new");
    tap_text("Not now");
    assert(says("Remotes") && !says("New tag") && !jobs);
    near(TAG_C);
    assert(!says("New tag"));

    // Not now goes back to where it came from: by the arrow and by red too
    boot_tagged();
    open_edit("TV");
    near(TAG_C);
    go_home();
    assert(says("Edit TV") && says("Named buttons"));
    near("05:05:05:05");
    key(K_BACK);
    assert(says("Edit TV") && !says("New tag"));
    near("06:06:06:06");
    near("07:07:07:07");   // one question at a time
    tap_text("Not now");
    assert(says("Edit TV") && !says("New tag"));

    // linking it: saved, said, and the remote opens
    boot_tagged();
    near(TAG_C);
    tap_text("Fan");
    assert(last.kind == JOB_SAVE && last.remote == tagged_fan && remote_linked(tagged_fan, TAG_C));
    done(true);
    assert(says("Tag linked") && !says("moved"));
    shot("tag_linked_offer");
    tap_text("OK");
    assert(on_fan());

    // by the D-pad: the second remote, then down to Not now and back
    boot_tagged();
    near(TAG_C);
    key(K_RIGHT);
    shot("tag_new_second");
    key(K_DOWN);
    shot("tag_new_not_now");
    key(K_UP);
    key(K_ACTION);
    assert(last.kind == JOB_SAVE && last.remote == tagged_fan);
    done(false);
    assert(says("Could not save") && !remote_linked(tagged_fan, TAG_C));
    tap_text("Try again");
    done(true);
    assert(remote_linked(tagged_fan, TAG_C) && says("Tag linked"));
    key(K_BACK);
    assert(on_fan());
    boot_tagged();
    near(TAG_C);
    key(K_DOWN);
    key(K_ACTION);
    assert(says("Remotes") && !jobs);

    // with nothing to link it to, it is not asked
    boot(FINE, 0, NULL);
    near(TAG_C);
    assert(says("No remotes yet") && !says("New tag"));
}

// A full house of long names, on the question.
static void test_tag_offer_full(void)
{
    static Remote *many[REMOTES_MAX];
    for (int i = 0; i < REMOTES_MAX; i++) {
        char name[LABEL_MAX];
        snprintf(name, sizeof name, i ? "Remote %d" : "Living room television", i);
        many[i] = make((Kind)(i % KIND_COUNT == OTHER ? TV : i % KIND_COUNT), name, i % KIND_COUNT == LIGHTS ? "on" : "power");   // lights have no Power
    }
    boot(FINE, REMOTES_MAX, many);
    near(TAG_C);
    shot("tag_new_many");
    for (int i = 0; i < 8; i++) key(K_DOWN);
    shot("tag_new_many_end");
}

static void link_row(const char *remote)
{
    if (!says("Delete remote")) open_edit(remote);
    tap_row("Link a tag");
    assert(says("Hold a tag"));
}

static void test_tag_link(void)
{
    boot_tagged();
    open_edit("TV");
    lv_obj_scroll_to_view(lv_obj_get_parent(find_label(lv_screen_active(), "Unlink tags")), LV_ANIM_OFF);
    shot("edit_tag_rows");
    tap_row("Link a tag");
    assert(says("Hold a tag") && !jobs);
    shot("tag_waiting");
    go_home();
    assert(says("Link a tag"));   // back in Edit
    tap_row("Link a tag");
    key(K_BACK);
    assert(says("Link a tag") && !jobs);

    tap_row("Link a tag");
    near(TAG_C);
    assert(last.kind == JOB_SAVE && last.remote == tagged_tv && remote_linked(tagged_tv, TAG_C));
    done(true);
    assert(says("Tag linked") && !says("moved") && !out);
    shot("tag_linked");
    tap_text("OK");
    assert(says("Edit TV"));

    // moving: the new one is saved, then the old one
    link_row("TV");
    near(TAG_B);
    assert(last.kind == JOB_SAVE && last.remote == tagged_tv && remote_linked(tagged_tv, TAG_B));
    done(true);
    assert(last.kind == JOB_SAVE && last.remote == tagged_fan && !remote_linked(tagged_fan, TAG_B) && out);
    done(true);
    assert(says("Tag moved from Fan") && !out);
    shot("tag_moved");
    key(K_ACTION);
    assert(says("Edit TV"));

    // the old one's save fails: the tag stays moved, and can be saved again
    boot_tagged();
    link_row("Fan");
    near(TAG_A);
    done(true);
    done(false);
    assert(says("Could not save") && !remote_linked(tagged_tv, TAG_A) && remote_linked(tagged_fan, TAG_A));
    tap_text("Try again");
    assert(last.kind == JOB_SAVE && last.remote == tagged_tv);
    done(true);
    assert(says("Tag moved from TV"));

    // the new one's save fails: nothing changed
    boot_tagged();
    link_row("Fan");
    near(TAG_A);
    done(false);
    assert(says("Could not save") && remote_linked(tagged_tv, TAG_A) && !remote_linked(tagged_fan, TAG_A));
    key(K_BACK);
    assert(says("Edit Fan"));

    // what cannot be done
    boot_tagged();
    link_row("TV");
    near(TAG_A);
    assert(says("Already linked") && !jobs);
    shot("tag_already");
    tap_text("OK");
    link_row("TV");
    near(PHONE);
    assert(says("This tag cannot be linked") && !jobs && !remote_linked(tagged_tv, PHONE));
    shot("tag_cannot");
    tap_text("OK");
    bool full = remote_link(tagged_tv, "0A:00:00:01") && remote_link(tagged_tv, "0A:00:00:02") &&
                remote_link(tagged_tv, "0A:00:00:03");
    assert(full);
    link_row("TV");
    near(TAG_B);
    assert(says("4 tags is the limit") && !jobs && remote_linked(tagged_fan, TAG_B));
    shot("tag_full");

    // a job still out when the tag arrives: handled after it
    boot_tagged();
    tap_text("TV");
    go_home();
    assert(last.kind == JOB_SYNC && out);
    link_row("TV");
    near(TAG_C);
    assert(last.kind == JOB_SYNC && says("Hold a tag"));
    answer(true);
    run(20);
    assert(last.kind == JOB_SAVE && remote_linked(tagged_tv, TAG_C));
    done(true);
}

static void test_tag_unlink(void)
{
    Remote *r = make(TV, "TV", "power");
    boot(FINE, 1, &r);
    open_edit("TV");
    assert(says("Link a tag") && !says("Unlink"));
    bool ok = remote_link(r, TAG_A) && remote_link(r, TAG_C);
    assert(ok);
    go_home();
    answer(true);
    open_edit("TV");
    tap_row("Unlink tags");
    assert(says("Unlink all tags from TV?") && says("Cancel") && !jobs);
    assert(is_colour(lv_obj_get_parent(find_label(lv_screen_active(), "Cancel")), skin->blue));
    shot("tag_unlink");
    key(K_ACTION);
    assert(says("Unlink tags") && remote_linked(r, TAG_A));
    tap_row("Unlink tags");
    near(TAG_B);   // a question is not interrupted
    tap_text("Unlink");
    assert(last.kind == JOB_SAVE && !remote_linked(r, TAG_A) && !remote_linked(r, TAG_C));
    done(false);
    assert(says("Could not save") && remote_linked(r, TAG_A) && remote_linked(r, TAG_C));
    tap_text("Try again");
    done(true);
    assert(says("Edit TV") && !says("Unlink") && !*r->tags[0] && !*r->tags[1]);
}

// ---- Where a tag may act ----

#define TAG_D "09:09:09:09"

static void labels(lv_obj_t *from, char *out, size_t cap)
{
    if (lv_obj_is_hidden(from)) return;
    if (lv_obj_check_type(from, &lv_label_class))
        snprintf(out + strlen(out), cap - strlen(out), "%s|", lv_label_get_text(from));
    for (uint32_t i = 0; i < lv_obj_get_child_count(from); i++) labels(lv_obj_get_child(from, (int32_t)i), out, cap);
}

static void open_tv(void) { tap_text("TV"); }
static void open_more(void) { open_tv(); tap_text("More"); }
static void open_skins(void) { tap(PALETTE_X, ARROW_Y); }
static void open_menu(void) { open_edit("TV"); }
static void open_waiting(void) { open_menu(); tap_row("Link a tag"); }
static void open_named(void) { open_menu(); tap_row("Named buttons"); }
static void open_one(void) { open_named(); tap_text("Netflix"); }
static void open_pick(void) { open_menu(); tap_row("Delete a button"); }
static void open_rename(void) { open_menu(); tap_row("Rename remote"); }
static void open_rename_button(void) { open_one(); tap_text("Rename"); }
static void open_button_name(void) { open_menu(); tap_row("Add button"); }
static void ask_delete(void) { open_menu(); tap_row("Delete remote"); }
static void ask_delete_button(void) { open_one(); tap_text("Delete"); }
static void ask_unlink(void) { open_menu(); tap_row("Unlink tags"); }
static void open_offer(void) { near(TAG_D); }
static void busy_saving(void) { open_menu(); tap_row("Send each press"); }
static void busy_deleting(void) { ask_delete(); tap_text("Delete"); }
static void save_failed(void) { busy_saving(); done(false); }
static void delete_failed(void) { busy_deleting(); done(false); }
static void deleted(void) { busy_deleting(); done(true); }
static void restore_result(void) { open_menu(); tap_row("Restore from SD"); restore_answer(true, false, NULL); }
static void link_shown(void) { open_waiting(); near("0B:0B:0B:0B"); done(true); }
static void queued_delete(void)   // behind Home's sync
{
    open_tv();
    go_home();
    open_menu();
    tap_row("Delete remote");
    tap_text("Delete");
    assert(last.kind == JOB_SYNC && says("One moment"));
}
static void add_kind(void) { tap_text("Add\nremote"); }
static void open_keys(void) { open_menu(); tap_row("D-pad and buttons"); }
static void open_key_list(void) { open_keys(); key(K_UP); }
static void copy_remote(void) { open_button_name(); tap_text("From another"); }
static void copy_button(void) { copy_remote(); tap_text("Fan"); }
static void tick_list(void) { add_kind(); tap_text("Mix"); type_keys("all"); tap_key("Done"); }
static void teach_walk(void) { open_menu(); tap_row("Teach buttons"); }
static void teach_copy(void) { teach_walk(); tap_text("Copy"); }
static void teach_copy_keys(void) { teach_copy(); tap_text("Fan"); }
static void teach_again(void) { open_one(); tap_text("Teach again"); }
static void teach_pressed(void) { teach_walk(); press(3, false); }
static void teach_save_out(void) { teach_again(); press(3, true); }
static void teach_save_failed(void) { teach_save_out(); saved(false); }
static void new_name(void) { add_kind(); tap_text("Other"); }

typedef enum { ACTS, WAITS, NEVER } Mood;

static const struct { const char *name; void (*reach)(void); Mood mood; } STATES[] = {
    {"Home", NULL, ACTS},                 {"a remote", open_tv, ACTS},
    {"More", open_more, ACTS},            {"skins", open_skins, ACTS},
    {"Edit", open_menu, ACTS},            {"Link a tag", open_waiting, ACTS},
    {"named list", open_named, WAITS},    {"one button", open_one, WAITS},
    {"delete list", open_pick, WAITS},    {"rename", open_rename, NEVER},
    {"rename button", open_rename_button, NEVER}, {"button name", open_button_name, NEVER},
    {"delete remote?", ask_delete, NEVER},        {"delete button?", ask_delete_button, NEVER},
    {"unlink?", ask_unlink, NEVER},       {"new tag?", open_offer, NEVER},
    {"saving", busy_saving, WAITS},       {"deleting", busy_deleting, WAITS},
    {"delete queued", queued_delete, WAITS},      {"save failed", save_failed, WAITS},
    {"delete failed", delete_failed, WAITS},      {"deleted", deleted, WAITS},
    {"restore result", restore_result, WAITS},    {"linked", link_shown, WAITS},
    {"choose a remote", copy_remote, NEVER},      {"choose its button", copy_button, NEVER},
    {"tick list", tick_list, NEVER},
    {"the Dot's buttons", open_keys, NEVER},      {"what one sends", open_key_list, NEVER},
    {"teach: copy from", teach_copy, NEVER},      {"teach: its button", teach_copy_keys, NEVER},
    {"add: kind", add_kind, NEVER},       {"add: name", new_name, NEVER},
    {"teaching", teach_walk, NEVER},      {"teaching one", teach_again, NEVER},
    {"press again", teach_pressed, NEVER},        {"teach: saving", teach_save_out, NEVER},
    {"teach: save failed", teach_save_failed, NEVER},
};

static void test_tag_states(void)
{
    static char before[4096], after[4096];
    for (size_t i = 0; i < sizeof STATES / sizeof STATES[0]; i++) {
        for (int unknown = 0; unknown < 2; unknown++) {
            const char *tag = unknown ? TAG_C : TAG_B;
            boot_tagged();
            if (STATES[i].reach) STATES[i].reach();
            *before = *after = 0;
            labels(lv_screen_active(), before, sizeof before);
            int had = jobs;
            near(tag);
            labels(lv_screen_active(), after, sizeof after);
            bool moved = strcmp(before, after) || jobs != had;
            if (moved != (STATES[i].mood == ACTS)) {
                printf("%s, %s tag: was %s\n  now %s\n", STATES[i].name, unknown ? "unknown" : "linked", before, after);
                assert(0);
            }
            if (STATES[i].mood == ACTS) continue;
            // nothing is queued for later either, once the screen has stood a while
            run(6000);
            *after = 0;
            labels(lv_screen_active(), after, sizeof after);
            assert(!strcmp(before, after) && jobs == had);
        }
    }
}

static bool wake_sleep(bool off) { (void)off; return true; }
static bool wake_brightness(uint8_t pct) { (void)pct; return true; }
static void wake_dark(void) {}
static void wake_key(int which, bool pressed) { ui_key((Key)which, pressed), run(10); }
static bool wake_sends(int which) { return ui_key_sends((Key)which); }
static const Panel WAKE = {wake_sleep, wake_brightness, wake_dark, wake_key, wake_sends};

// Blue on a panel that is off, as the device hands it on.
static void blue_in_the_dark(void)
{
    static Saver saver;
    saver_start(&saver, &WAKE, 100, 0);
    saver_step(&saver, false, false, DIM_AFTER_MS);
    saver_step(&saver, false, false, OFF_AFTER_MS);
    assert(saver.off);
    saver_key(&saver, K_ACTION, true, OFF_AFTER_MS + 100);
    saver_key(&saver, K_ACTION, false, OFF_AFTER_MS + 200);
    assert(!saver.off);
}

// A button that wakes a dark screen answers no question and chooses nothing: only a remote's page sends.
static void test_wake_answers_nothing(void)
{
    static char before[4096], after[4096];
    for (size_t i = 0; i < sizeof STATES / sizeof STATES[0]; i++) {
        boot_tagged();
        if (STATES[i].reach) STATES[i].reach();
        if (ui_key_sends(K_ACTION)) continue;
        key(K_RIGHT);   // onto Delete, Unlink or whatever is there
        *before = *after = 0;
        labels(lv_screen_active(), before, sizeof before);
        int had = jobs;
        blue_in_the_dark();
        labels(lv_screen_active(), after, sizeof after);
        if (strcmp(before, after) || jobs != had) {
            printf("%s: was %s\n  now %s\n", STATES[i].name, before, after);
            assert(0);
        }
    }
    // on a remote's page only a key that sends acts in the dark: blue on "+" opens nothing
    Remote *grid = make(OTHER, "Mix", "x:Netflix");
    boot(FINE, 1, &grid);
    tap_text("Mix");
    key(K_RIGHT);
    *before = *after = 0;
    labels(lv_screen_active(), before, sizeof before);
    int was = jobs;
    blue_in_the_dark();
    labels(lv_screen_active(), after, sizeof after);
    assert(!strcmp(before, after) && jobs == was);
    key(K_LEFT);
    blue_in_the_dark();
    assert(jobs == was + 1 && last.kind == JOB_SEND);
    // on a remote's page it sends, lit or not
    boot_tagged();
    open_tv();
    int had = jobs;
    blue_in_the_dark();
    assert(jobs == had + 1 && last.kind == JOB_SEND);
}

// The two that wedged and crashed, step by step.
static void test_tag_over_changes(void)
{
    // a delete that waits for Home's sync goes through, whatever tag arrives meanwhile
    for (int unknown = 0; unknown < 2; unknown++) {
        boot_tagged();
        queued_delete();
        near(unknown ? TAG_C : TAG_B);
        answer(true);
        run(20);
        assert(last.kind == JOB_DELETE && last.remote == tagged_tv && out);
        done(true);
        assert(library->count == 1 && says("TV deleted") && !says("New tag"));
        // still due: acted on as soon as the screen is left
        tap_text("OK");
        assert(last.kind == JOB_SYNC && out);
        answer(true);   // Home's
        run(20);
        assert(unknown ? says("New tag") : on_fan());
    }

    // over a result screen nothing jumps, and a full remote can be picked afterwards
    boot_tagged();
    bool full = remote_link(tagged_fan, "0A:00:00:01") && remote_link(tagged_fan, "0A:00:00:02") &&
                remote_link(tagged_fan, "0A:00:00:03");
    assert(full);
    deleted();
    near(TAG_C);
    assert(says("TV deleted") && !says("New tag"));
    tap_text("OK");
    answer(true);
    run(20);
    assert(says("New tag"));
    tap_text("Fan");
    assert(says("4 tags is the limit"));
    tap_text("OK");
    assert(says("Remotes") || says("Fan"));
    assert(!says("Edit"));

    // and one kept too long is forgotten
    boot_tagged();
    deleted();
    near(TAG_C);
    run(6000);
    tap_text("OK");
    answer(true);
    run(20);
    assert(!says("New tag"));
}

static void test_tag_from_skins(void)
{
    boot_tagged();
    open_skins();
    near(TAG_C);
    tap_text("Fan");
    done(true);
    tap_text("OK");
    assert(on_fan() && !says("Skins"));
}

// A tag left on several remotes, as after a restore, comes off all of them.
static void test_tag_duplicates(void)
{
    for (int already = 0; already < 2; already++) {
        Remote *three[] = {make(TV, "TV", "power"), make(FAN, "Fan", "power"), make(LIGHTS, "Lamp", "on")};
        bool ok = remote_link(three[1], TAG_C) && remote_link(three[2], TAG_C) &&
                  (!already || remote_link(three[0], TAG_C));
        assert(ok);
        boot(FINE, 3, three);
        link_row("TV");
        near(TAG_C);
        if (!already) {
            assert(last.remote == three[0]);
            done(true);
        }
        assert(last.kind == JOB_SAVE && last.remote == three[1] && out);
        done(true);
        assert(last.kind == JOB_SAVE && last.remote == three[2] && out);
        done(true);
        assert(!out && remote_linked(three[0], TAG_C) && !remote_linked(three[1], TAG_C) &&
               !remote_linked(three[2], TAG_C));
        assert(says(already ? "Already linked" : "Tag moved from Fan"));
    }
}

// ---- Buttons from other remotes ----

// A copied button goes out as the remote it came from sends, and repeats as it did there.
static void test_copied_send(void)
{
    Remote *amp = make(SOUNDBAR, "Soundbar", "vol_up mute");
    amp->sends = 3;
    Remote *r = make(TV, "TV", "power");
    bool ok = remote_copy(r, "vol_up", amp, 0) && remote_copy(r, "mute", amp, 1) &&
              remote_copy(r, "x:Volume up", amp, 0) && remote_copy(r, "x:Mute", amp, 1);
    assert(ok);
    r->flip_mute = true;
    boot(FINE, 1, &r);
    tap_text("TV");
    jobs = 0;
    tap_slot(r, 0, "vol_up");
    assert(last.kind == JOB_SEND && last.sends == 3);
    sent();
    tap_slot(r, 0, "power");
    assert(last.sends == 1);
    sent();
    key(K_UP);   // the D-pad sends the copy too
    assert(last.sends == 3 && last.signal == &remote_button(r, "vol_up")->signal[0]);
    sent();
    turn_over(MOTION_FACE_DOWN);
    assert(last.sends == 3);
    sent();
    turn_over(MOTION_FACE_UP);
    assert(last.sends == 3);
    sent();

    // among the named ones: held, the volume goes on and the mute does not; blue holds too
    tap_text("More");
    for (int by_key = 0; by_key < 2; by_key++)
        for (int i = 0; i < 2; i++) {
            const char *name = i ? "Mute" : "Volume up";
            jobs = 0;
            lv_obj_t *o = lv_obj_get_parent(shown(name, true));
            lv_area_t a;
            lv_obj_get_coords(o, &a);
            if (by_key) {
                if (i != (int)selected("Mute"))
                    key(i ? K_RIGHT : K_LEFT);
                ui_key(K_ACTION, true);
            } else touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, true);
            run(200);
            for (int n = 0; n < 3 && out; n++) answer(true), run(200);
            assert(jobs == (i ? by_key : 4));   // a finger sends a button that does not repeat when it lifts
            assert(last.sends == 3);
            if (by_key) ui_key(K_ACTION, false);
            else touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, false);
            if (out) answer(true);
            assert(jobs == (i ? 1 : 4));
        }
}

static bool same_bytes(const Signal *a, const Signal *b) { return a->n == b->n && !memcmp(a->us, b->us, a->n * sizeof a->us[0]); }

// Taps the i-th tile of a list to choose from, scrolled into view.
static void tap_pick(int i)
{
    lv_obj_t *o = pick_show(i);
    assert(o);
    run(20);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}

// Scrolls a tile into view and taps it: the i-th of the list on screen, headings not counted.
static void tap_tile(lv_obj_t *column, int i)
{
    int seen = -1;
    for (uint32_t c = 0; c < lv_obj_get_child_count(column); c++) {
        lv_obj_t *o = lv_obj_get_child(column, (int32_t)c);
        if (!lv_obj_is_clickable(o) || ++seen != i) continue;
        lv_obj_scroll_to_view(o, LV_ANIM_OFF);
        run(20);
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
        return;
    }
    assert(0);
}

// The list that holds the tile or heading with this text.
static lv_obj_t *column_of(const char *s)
{
    lv_obj_t *label = find_label(lv_screen_active(), s);
    assert(label);
    lv_obj_t *o = lv_obj_get_parent(label);
    while (!lv_obj_is_scrollable(o) || o == lv_screen_active()) o = lv_obj_get_parent(o);
    return o;
}

static bool chosen(const char *name) { return is_colour(lv_obj_get_parent(find_label(lv_screen_active(), name)), skin->blue); }

static Remote *amp_remote(void)
{
    Remote *amp = make(SOUNDBAR, "Soundbar", "vol_up power x:Night");
    amp->sends = 3;
    return amp;
}

// "Add button" when another remote has something to copy.
static void test_copy_added(void)
{
    Remote *two[] = {make(TV, "TV", "power x:Netflix"), amp_remote()};
    boot(FINE, 2, two);
    tap_text("TV");
    tap_text("More");
    jobs = 0;
    tap_text("Add button");
    assert(says("From your\nold remote") && says("From another\nremote") && !jobs);
    shot("add_how");
    tap_text("From your");
    assert(field("Button name"));
    go_home();
    assert(says("From another"));
    go_home();
    assert(says("Netflix") && selected("Add button"));
    tap_text("Add button");
    key(K_RIGHT);
    shot("add_how_focus");
    key(K_ACTION);
    assert(says("Copy from") && says("Soundbar") && !says("TV"));
    shot("copy_from");
    key(K_ACTION);
    assert(says("Soundbar") && says("Volume up") && says("Power") && says("Night"));
    shot("copy_keys");
    key(K_BACK);
    assert(says("Copy from"));
    key(K_BACK);
    assert(says("From another"));
    tap_text("From another");
    tap_text("Soundbar");
    assert(!jobs);

    // a name the TV has already: the remote's goes in front; a failed save leaves nothing
    tap_text("Power");
    assert(last.kind == JOB_SAVE && last.remote == two[0] && says("Saving..."));
    assert(two[0]->count == 3 && remote_button(two[0], "x:Soundbar Power"));
    done(false);
    assert(says("Could not save") && two[0]->count == 2 && !remote_button(two[0], "x:Soundbar Power"));
    shot("copy_failed");
    go_home();
    assert(says("Night") && two[0]->count == 2);
    tap_text("Power");
    done(false);
    tap_text("Try again");
    done(true);
    Button *b = remote_button(two[0], "x:Soundbar Power");
    assert(two[0]->count == 3 && b && b->sends == 3 && same_bytes(&b->signal[0], &two[1]->buttons[1].signal[0]));
    assert(selected("Soundbar Power") && says("Netflix"));
    shot("copy_added");

    // from Edit, and while Home's sync is out: the copy waits for it
    go_home();
    go_home();
    assert(last.kind == JOB_SYNC && out);
    open_edit("TV");
    tap_row("Add button");
    tap_text("From another");
    tap_text("Soundbar");
    tap_text("Night");
    assert(says("One moment") && two[0]->count == 3);
    answer(true);
    run(20);
    assert(last.kind == JOB_SAVE && two[0]->count == 4 && remote_button(two[0], "x:Night"));
    done(true);
    assert(selected("Night"));

    // nothing to copy: the name is asked at once
    Remote *bare[] = {make(TV, "TV", "power x:Netflix"), make(FAN, "Fan", "")};
    boot(FINE, 2, bare);
    tap_text("TV");
    tap_text("More");
    tap_text("Add button");
    assert(field("Button name"));

    // a new remote of one's own: its name, then the question
    Remote *amp = amp_remote();
    boot(FINE, 1, &amp);
    tap_text("Add\nremote");
    tap_text("Other");
    type_keys("den");
    tap_key("Done");
    assert(says("From another") && library->count == 1);
    go_home();
    assert(field("Den"));
    tap_key("Done");
    tap_text("From another");
    tap_text("Soundbar");
    tap_text("Volume up");
    assert(last.kind == JOB_SAVE && library->count == 1);
    done(true);
    assert(library->count == 2 && library->items[1]->count == 1 && shown("Volume up", true));
}

// "Mix": a remote filled with ticked buttons.
static void test_mix(void)
{
    Remote *bare = make(FAN, "Fan", "");
    boot(FINE, 1, &bare);
    tap_text("Add\nremote");
    assert(says("Other") && !says("Mix"));

    Remote *three[] = {make(TV, "TV", "power vol_up"), amp_remote(), make(FAN, "Fan", "power swing")};
    boot(FINE, 3, three);
    tap_text("Add\nremote");
    assert(says("Mix") && says("Other") && says("Lights"));
    shot("add_mix");
    key(K_RIGHT);   // the D-pad reaches it
    key(K_RIGHT);
    key(K_RIGHT);
    shot("add_mix_focus");
    key(K_ACTION);
    assert(field("Remote name"));
    go_home();
    tap_text("Mix");
    type_keys("sofa");
    tap_key("Done");
    assert(says("Tick buttons") && !says("Done") && says("TV") && says("Soundbar") && !jobs);
    shot("tick");

    // ticked in the order tapped; tapping again takes it out, and the rest close up
    tap_pick(2);   // Soundbar Power: the soundbar's slots come in its own order
    tap_pick(0);
    tap_pick(3);
    assert(says("3 chosen") && says("Done"));
    tap_pick(2);
    assert(says("2 chosen"));
    tap_pick(6);   // Fan Power
    tap_pick(2);
    assert(says("4 chosen"));
    run(20);
    shot("tick_four");

    // back: nothing is made
    go_home();
    assert(field("Sofa") && library->count == 3 && !jobs);
    go_home();
    assert(says("Mix"));
    tap_text("Mix");
    type_keys("sofa");
    tap_key("Done");
    assert(says("Tick buttons"));

    // with the D-pad: blue ticks, and up from the first row reaches Done
    key(K_DOWN);
    key(K_ACTION);
    key(K_RIGHT);
    key(K_DOWN);
    key(K_ACTION);
    assert(says("2 chosen"));
    shot("tick_keys");
    for (int i = 0; i < 6; i++) key(K_DOWN);
    shot("tick_end");
    for (int i = 0; i < 6; i++) key(K_UP);
    shot("tick_done_focus");
    key(K_ACTION);
    assert(last.kind == JOB_SAVE && says("Saving...") && library->count == 3);
    Remote *sofa = last.remote;
    done(false);
    assert(says("Could not save") && library->count == 3 && !sofa->count);
    go_home();
    assert(says("2 chosen"));
    tap_text("Done");
    done(false);
    tap_text("Try again");
    done(true);
    assert(library->count == 4 && library->items[3] == sofa && sofa->kind == OTHER && !strcmp(sofa->name, "Sofa"));
    assert(sofa->count == 2 && !strcmp(sofa->buttons[0].id, "x:Power") &&
           !strcmp(sofa->buttons[1].id, "x:Volume up") && sofa->order > three[2]->order);
    assert(sofa->buttons[0].sends == 1 && sofa->buttons[1].sends == 3 && says("Sofa"));
    shot("mix_two");
    // the next remote of one's own is not a mix
    go_home();
    answer(true);   // Home's sync
    tap_text("Add\n");
    tap_text("Other");
    type_keys("den");
    tap_key("Done");
    assert(says("From another") && !says("Tick buttons"));

    // one label twice: the second is told apart by its remote
    Remote *again[] = {make(TV, "TV", "power vol_up"), amp_remote(), make(FAN, "Fan", "power swing")};
    boot(FINE, 3, again);
    tap_text("Add\nremote");
    tap_text("Mix");
    type_keys("sofa");
    tap_key("Done");
    static const int order[] = {3, 2, 5, 0, 1, 4};   // amp volume, amp power, fan power, TV power, TV volume, amp night
    for (int i = 0; i < 6; i++) tap_pick(order[i]);
    shot("tick_clash");
    tap_text("Done");
    done(true);
    sofa = library->items[3];
    static const char *const names[] = {"x:Volume up", "x:Power", "x:Fan Power", "x:TV Power", "x:TV Volume up",
                                        "x:Night"};
    assert(sofa->count == 6);
    for (int i = 0; i < 6; i++) assert(!strcmp(sofa->buttons[i].id, names[i]));
    assert(sofa->buttons[0].sends == 3 && sofa->buttons[0].repeats && sofa->buttons[3].sends == 1);
    shot("mix_page");
}

// One other remote, four, and as many as there can be beside a new one; and more than a remote holds.
// A list of hundreds is not all made, and a tick or a step of the D-pad changes it where it stands.
static void only_the_near_are_built(void)
{
    lv_obj_t *column = column_of("TV");
    int made = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(column); i++)
        made += lv_obj_is_clickable(lv_obj_get_child(column, (int32_t)i));
    if (made > 24) printf("%d tiles made\n", made);
    assert(made <= 24);
}

static void test_tick_in_place(void)
{
    Remote *r[] = {make(TV, "TV", NULL), make(TV, "Bedroom TV", NULL), make(TV, "Kitchen", NULL)};
    boot(FINE, 3, r);
    tap_text("Add\nremote");
    tap_text("Mix");
    type_keys("all");
    tap_key("Done");
    lv_obj_t *column = column_of("TV");
    lv_obj_set_user_data(column, (void *)1);   // a new one would not have it
    tap_pick(1);
    assert(says("1 chosen") && says("Done"));
    key(K_DOWN);
    key(K_DOWN);
    key(K_ACTION);
    key(K_DOWN);
    assert(says("2 chosen"));
    tap_pick(1);
    for (int i = 0; i < 40; i++) key(K_DOWN);
    assert(says("Kitchen") && says("1 chosen"));
    assert(column_of("TV") == column && lv_obj_get_user_data(column));
    // dragged back to the top, what was ticked there still is
    lv_obj_scroll_to_y(column, 0, LV_ANIM_OFF);
    run(20);
    // by the scrolling alone, before anything asks for it: the tile under the first name shows
    lv_obj_t *shown = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_count(column); i++) {
        lv_obj_t *o = lv_obj_get_child(column, (int32_t)i);
        if (!lv_obj_is_hidden(o) && lv_obj_is_clickable(o) && !lv_obj_get_x(o) && lv_obj_get_y(o) == 36) shown = o;
    }
    assert(shown && find_label(shown, "Power"));
    lv_obj_t *first = pick_show(0);
    assert(first && lv_obj_get_user_data(column));
    shot("tick_in_place");
}

static void test_mix_many(void)
{
    static const char *const names[] = {"TV", "Soundbar", "Fan", "Lights", "Bedroom TV", "Projector",
                                        "Living room television", "Heater", "Kitchen", "Office fan", "Desk lamp",
                                        "Hall", "Receiver", "Blinds", "Cooler"};
    Remote *r[REMOTES_MAX];
    boot(FINE, 0, NULL);
    r[0] = make(TV, "TV", NULL);
    boot(FINE, 1, r);
    tap_text("Add\nremote");
    tap_text("Mix");
    type_keys("all");
    tap_key("Done");
    shot("tick_one_remote");

    for (int count = 4; count <= 15; count += 11) {
        for (int i = 0; i < count; i++) {
            r[i] = make((Kind)(i % 4), names[i], i % 4 == 0 ? "power vol_up vol_down mute" : i % 4 == 1 ? "vol_up x:Night" : i % 4 == 2 ? "power swing" : "on off");
        }
        boot(FINE, count, r);
        tap_text("Add\n");
        tap_text("Mix");
        type_keys("all");
        tap_key("Done");
        tap_pick(0);
        only_the_near_are_built();
        shot(count == 4 ? "tick_four_remotes" : "tick_sixteen");
    }

    // 48 is all a remote holds
    for (int i = 0; i < 3; i++) r[i] = make(TV, names[i], NULL);
    boot(FINE, 3, r);
    tap_text("Add\nremote");
    tap_text("Mix");
    type_keys("all");
    tap_key("Done");
    only_the_near_are_built();
    for (int i = 0; i < 49; i++) tap_pick(i);
    assert(says("48 is the limit"));
    shot("tick_full");
    tap_pick(0);
    assert(says("47 chosen"));
    tap_pick(48);
    assert(says("48 chosen"));
    tap_text("Done");
    done(true);
    assert(library->count == 4 && library->items[3]->count == BUTTONS_MAX);
}

// "Copy" beside Skip, while a layout is taught.
static void test_copy_taught(void)
{
    add("TV", 0, NULL);
    assert(!says("Copy"));
    Remote *bare = make(FAN, "Fan", "");
    add("TV", 1, &bare);
    assert(!says("Copy"));

    Remote *amp = amp_remote();
    add("TV", 1, &amp);
    assert(says("Press\nVolume up") && says("Skip") && says("Copy"));
    shot("teach_copy");
    tap_text("Copy");
    assert(listen_cancels == 1 && says("Copy from"));
    shot("teach_copy_from");
    go_home();
    cancelled();
    assert(says("Press\nVolume up") && last.kind == JOB_LISTEN && out);
    tap_text("Copy");
    tap_text("Soundbar");
    tap_text("Volume up");
    assert(says("Saving...") && last.kind == JOB_LISTEN);   // once the listen has ended
    jobs = 0;
    cancelled();
    assert(jobs == 1 && last.kind == JOB_SAVE && last.remote->count == 1);
    Remote *r = last.remote;
    Button *b = remote_button(r, "vol_up");
    assert(b && b->sends == 3 && !b->repeats && same_bytes(&b->signal[0], &amp->buttons[0].signal[0]));
    saved(true);
    assert(says("Press Power") && last.kind == JOB_LISTEN);
    LIT(TV, "power");

    // one that could not be saved: tried again, or given up
    tap_text("Copy");
    cancelled();
    tap_text("Soundbar");
    tap_text("Power");
    saved(false);
    assert(says("Could not save") && says("Power is not stored yet"));
    tap_text("Try again");
    assert(last.kind == JOB_SAVE);
    saved(false);
    go_home();
    assert(r->count == 1 && !remote_button(r, "power") && library->count == 1 + 1);

    // over a button that was taught: given up, the old one is back
    const Signal was = remote_button(r, "vol_up")->signal[0];
    open_edit("TV");
    tap_row("Teach buttons");
    cancelled();
    tap_taught(TV, "vol_up");
    tap_text("Copy");
    cancelled();
    tap_text("Soundbar");
    tap_text("Night");
    saved(false);
    go_home();
    assert(same_bytes(&remote_button(r, "vol_up")->signal[0], &was) && remote_button(r, "vol_up")->sends == 3);

    // the D-pad: up from the top row is Copy
    amp = amp_remote();
    add("TV", 1, &amp);
    key(K_UP);
    shot("teach_copy_focus");
    key(K_DOWN);
    assert(says("Press\nVolume up"));
    key(K_UP);
    key(K_ACTION);
    assert(says("Copy from"));
    key(K_ACTION);
    key(K_ACTION);
    cancelled();
    assert(last.kind == JOB_SAVE);
    saved(true);
}

static const char *order_of(const Remote *r)
{
    static char out_ids[256];
    *out_ids = 0;
    for (int i = 0; i < r->count; i++) strcat(out_ids, r->buttons[i].id + (strncmp(r->buttons[i].id, "x:", 2) ? 0 : 2));
    return out_ids;
}

// Named buttons in another order.
static void test_move(void)
{
    Remote *one = make(TV, "TV", "power x:A");
    boot(FINE, 1, &one);
    open_edit("TV");
    tap_row("Named buttons");
    tap_text("A");
    assert(says("Teach again") && !says("Move"));

    Remote *r = make(TV, "TV", "x:Aa power x:Bb x:Cc x:Dd x:Ee");
    boot(FINE, 1, &r);
    open_edit("TV");
    tap_row("Named buttons");
    tap_text("Cc");
    assert(says("Teach again") && says("Rename") && says("Move") && says("Delete"));
    shot("named_four");
    // the D-pad moves among the four as they look
    key(K_DOWN);
    key(K_DOWN);
    shot("named_four_focus");
    key(K_ACTION);
    assert(says("Tap its new place") && !jobs);
    shot("move");
    key(K_LEFT);
    assert(!strcmp(order_of(r), "AapowerBbCcDdEe") && !jobs);   // only shown, until it is put down
    shot("move_left");
    near("0C:0C:0C:0C");   // a tag is dropped
    assert(says("Tap its new place"));
    key(K_UP);
    key(K_BACK);
    assert(says("Teach again") && !jobs && !strcmp(order_of(r), "AapowerBbCcDdEe"));
    tap_text("Move");
    go_home();
    assert(says("Teach again") && !jobs);
    tap_text("Move");
    key(K_ACTION);   // where it was
    assert(says("Named buttons") && !jobs);

    tap_text("Cc");
    tap_text("Move");
    key(K_LEFT);
    key(K_LEFT);
    key(K_ACTION);
    assert(last.kind == JOB_SAVE && !strcmp(order_of(r), "CcpowerAaBbDdEe"));
    done(false);
    assert(says("Could not save") && !strcmp(order_of(r), "AapowerBbCcDdEe"));
    tap_text("Try again");
    done(false);
    go_home();
    assert(says("Named buttons") && !strcmp(order_of(r), "AapowerBbCcDdEe"));

    // by tapping the new place: the last, then the first
    tap_text("Aa");
    tap_text("Move");
    tap_tile(column_of("Ee"), 4);
    assert(last.kind == JOB_SAVE && !strcmp(order_of(r), "BbpowerCcDdEeAa"));
    done(true);
    assert(says("Named buttons") && chosen("Aa"));
    tap_row("Aa");
    tap_text("Move");
    tap_tile(column_of("Ee"), 0);
    done(true);
    assert(!strcmp(order_of(r), "AapowerBbCcDdEe"));
    tap_row("Aa");
    tap_text("Move");
    jobs = 0;
    tap_tile(column_of("Ee"), 0);   // itself
    assert(says("Named buttons") && !jobs);
    // and the remote's page has the new order
    go_home();
    go_home();
    tap_text("More");
    assert(says("Aa"));
}

// ---- Points left over ----

static bool pill_chosen(void) { return chosen("Copy"); }

// Up from the top of the second page goes to the first, not to "Copy".
static void test_up_from_page_two(void)
{
    Remote *amp = amp_remote();
    add("TV", 1, &amp);
    key(K_LEFT);   // round to the last button, on the second page
    cancelled();
    assert(says("Menu") && !pill_chosen());
    for (int i = 0; i < 4 && says("Menu"); i++) {
        key(K_UP);
        cancelled();
        assert(!pill_chosen());
    }
    assert(!says("Menu"));
    go_home();
    cancelled();
}

// The D-pad is off "Copy" again once the walk has moved on, also when there is nowhere to go.
static void test_copy_focus_left_behind(void)
{
    Remote *two[] = {make(TV, "TV", NULL), amp_remote()};
    boot(FINE, 2, two);
    open_edit("TV");
    tap_row("Teach buttons");
    tap_taught(TV, "power");
    key(K_UP);
    assert(pill_chosen());
    press(9, true);
    saved(true);
    run(500);
    assert(says("Tap one to change it") && !says("Copy") && !says("Menu"));
    key(K_ACTION);   // More, as ever
    assert(says("Menu"));
    go_home();
}

// A remote with nothing but copies still has its first taught button tried.
static void test_copies_still_tried(void)
{
    Remote *amp = amp_remote();
    Remote *tv = make(TV, "TV", "");
    bool ok = remote_copy(tv, "vol_up", amp, 0);
    assert(ok);
    Remote *two[] = {tv, amp};
    boot(FINE, 2, two);
    open_edit("TV");
    tap_row("Teach buttons");
    press(1, true);
    saved(true);
    assert(says("Aim the top edge"));
    tap_text("Not now");
    cancelled();
    go_home();
}

// Beside "Copy" the other button's name has less room.
static void test_same_as_beside_copy(void)
{
    const char *name = "Kitchen radio 2";
    lv_point_t size;
    lv_text_get_size(&size, name, &kui_font_button, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    char whole[48];
    snprintf(whole, sizeof whole, "Same as %s", name);
    lv_point_t all;
    lv_text_get_size(&all, whole, &kui_font_button, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    assert(size.x > 168 && all.x - (int)strlen(whole) <= 266);   // fits the whole bar after "Same as", not the part beside "Copy"
    Remote *tv = make(TV, "TV", "");
    Signal heard = nec(7);
    char id[LABEL_MAX + 3];
    snprintf(id, sizeof id, "x:%s", name);
    bool ok = remote_set(tv, id, &heard, 1);
    assert(ok);
    Remote *two[] = {tv, amp_remote()};
    boot(FINE, 2, two);
    open_edit("TV");
    tap_row("Teach buttons");
    press(7, true);
    assert(says("Same as a named one") && says("Copy"));
    usable("teach_same_beside_copy");
    go_home();
    cancelled();
}

// A button's own screen has its whole name in the bar.
static void test_long_title(void)
{
    static const char *const names[] = {"Living room lamp on off", "WWWWWWWWWWWWWWWWWWWWWWWW"};
    for (int i = 0; i < 2; i++) {
        char id[LABEL_MAX + 3];
        snprintf(id, sizeof id, "x:%s", names[i]);
        Remote *r = make(TV, "TV", "power");
        learn(r, id, 1);
        boot(FINE, 1, &r);
        open_edit("TV");
        tap_row("Named buttons");
        tap_text(i ? "WWW" : "Living room");   // its tile may have cut the name
        assert(says("Teach again"));
        if (!i) assert(find_exact(lv_screen_active(), names[i]));
        shot(i ? "long_title_wide" : "long_title");
    }
}

// What a restore that failed says, in Edit and on Home.
static void test_restore_trouble(void)
{
    static const struct { StoreResult store; const char *says, *shot; } cases[] = {
        {{.no_card = true}, "No card found", "home_no_card"},
        {{.backup_failed = true}, "Check SD card", "home_card_failed"},
        {{0}, "Storage error", "home_flash_failed"},
        {{.ok = true, .backup_failed = true}, "Check SD card", "home_card_unread"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        boot((StoreResult){.ok = true, .can_restore = true}, 0, NULL);
        tap_text("Restore from SD");
        reply((Answer){.kind = JOB_RESTORE, .ok = cases[i].store.ok, .store = cases[i].store});
        assert(says(cases[i].says));
        shot(cases[i].shot);

        Remote *r = make(TV, "TV", "power");
        boot(FINE, 1, &r);
        open_edit("TV");
        tap_row("Restore from SD");
        reply((Answer){.kind = JOB_RESTORE, .ok = cases[i].store.ok, .store = cases[i].store});
        assert(says(cases[i].says));
        usable("edit_restore_trouble");
    }
    // sixteen is all there can be
    Remote *full[REMOTES_MAX];
    for (int i = 0; i < REMOTES_MAX; i++) full[i] = make(TV, "TV", "power");
    boot(FINE, REMOTES_MAX, full);
    open_edit("TV");
    tap_row("Restore from SD");
    reply((Answer){.kind = JOB_RESTORE, .ok = true, .store = {.ok = true, .can_restore = true}});
    assert(says("16 remotes is the limit"));
    shot("restore_limit");
}

// Copies keep their own count and their two signals, whatever the remote is then set to.
static void test_copies_after(void)
{
    Remote *amp = make(SOUNDBAR, "Soundbar", "");
    learn(amp, "vol_up", 2);
    amp->sends = 3;
    Remote *fan = make(FAN, "Fan", "power");
    Remote *tv = make(TV, "TV", "mute");
    bool ok = remote_copy(tv, "vol_up", amp, 0) && remote_copy(tv, "power", fan, 0);
    assert(ok);
    Remote *three[] = {tv, amp, fan};
    boot(FINE, 3, three);
    tap_text("TV");
    const Button *copy = remote_button(tv, "vol_up");
    for (int i = 0; i < 3; i++) {
        tap_slot(tv, 0, "vol_up");
        assert(last.signal == &copy->signal[i % 2] && last.sends == 3);
        sent();
    }
    for (int now = 3; now >= 1; now -= 2) {
        go_home();
        answer(true);   // Home's sync
        open_edit("TV");
        tap_row("Send each press");
        done(true);
        assert(tv->sends == now);
        go_home();
        static const struct { const char *id; int sends; } own[] = {{"mute", 0}, {"vol_up", 3}, {"power", 1}};
        for (int i = 0; i < 3; i++) {
            tap_slot(tv, 0, own[i].id);
            assert(last.kind == JOB_SEND && last.sends == (own[i].sends ? own[i].sends : now));
            sent();
        }
    }
}

// A copy onto a remote that is not saved yet, when that save fails; and keys pressed while it is out.
static void test_copy_to_unsaved(void)
{
    Remote *amp = amp_remote();
    boot(FINE, 1, &amp);
    tap_text("Add\nremote");
    tap_text("Other");
    type_keys("den");
    tap_key("Done");
    tap_text("From another");
    tap_text("Soundbar");
    tap_text("Volume up");
    Remote *den = last.remote;
    assert(last.kind == JOB_SAVE && den->count == 1);
    key(K_BACK);   // nothing while it is being saved
    key(K_ACTION);
    assert(says("Saving...") && den->count == 1 && out);
    done(false);
    assert(says("Could not save") && !den->count && library->count == 1);
    key(K_BACK);
    key(K_BACK);
    key(K_BACK);
    key(K_BACK);
    assert(field("Den") && library->count == 1);
    go_home();
    go_home();
    assert(library->count == 1);
}

// A coloured key draws in under the finger as every key does, also inside the D-pad's ring.
static void test_coloured_press(void)
{
    Remote *r = make(OTHER, "Projector", "x:Red x:Green");   // the first is the D-pad's choice
    boot(FINE, 1, &r);
    tap_text("Projector");
    for (int i = 0; i < 2; i++) {
        lv_obj_t *letter = find_exact(lv_screen_active(), i ? "G" : "R");
        assert(letter);
        lv_obj_t *tile = lv_obj_get_parent(letter), *face = lv_obj_get_child(tile, 0);
        assert(lv_obj_has_state(tile, LV_STATE_CHECKED) == !i);
        run(200);
        int at_rest = lv_obj_get_style_transform_width(face, 0);
        lv_area_t a;
        lv_obj_get_coords(tile, &a);
        touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, true);
        run(20);
        assert(lv_obj_get_style_transform_width(face, 0) == at_rest - 3);
        assert(lv_obj_get_style_transform_height(face, 0) == at_rest - 3);
        touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, false);
        sent();
        run(400);
        assert(lv_obj_get_style_transform_width(face, 0) == at_rest);
    }
}

// ---- Saving the screen: what the UI says about itself ----

static void test_working(void)
{
    boot_tagged();
    assert(!ui_working() && !ui_teaching());
    tap_text("TV");
    jobs = 0;
    tap_slot(tagged_tv, 0, "power");
    assert(ui_working());
    sent();
    assert(!ui_working());

    // held for two minutes, between sends as well
    Spot s = spot(tagged_tv, 0, "vol_up");
    touch(s.x, s.y, true);
    run(200);
    for (int i = 0; i < 200; i++) {
        assert(ui_working());
        sent();
        run(600);
        assert(ui_working());
    }
    touch(s.x, s.y, false);
    sent();
    assert(!ui_working());

    // a save, and waiting for a tag or a remote
    open_edit("TV");
    tap_row("Send each press");
    assert(ui_working());
    done(true);
    tap_row("Link a tag");
    assert(!ui_working() && ui_teaching());
    key(K_BACK);
    assert(!ui_teaching());
    tap_row("Teach buttons");
    assert(ui_teaching() && !ui_working());

    // a notice that ends while the screen is off is gone when it wakes: the clock does not need the screen
    Remote *r = make(TV, "TV", "power");
    boot(FINE, 1, &r);
    tap_text("TV");
    tap_slot(r, 0, "power");
    answer(false);
    assert(says("Not sent"));
    for (int i = 0; i < 400; i++) {
        lv_tick_inc(10);
        ui_tick();
    }
    assert(!says("Not sent"));
}

// ---- Pairs ----

// The example to look hard at: two volumes, a channel, two Powers, a film service and a lamp's light.
#define SOFA "x:TV_Volume_up x:TV_Volume_down x:Soundbar_Volume_up x:Soundbar_Volume_down x:Channel_up " \
             "x:Channel_down x:Power x:Soundbar_Power x:Netflix x:Brighter x:Dimmer"

// The button of a named one on the page shown, scrolled into view: the items are in the grid's order.
static lv_obj_t *grid_tile(const Remote *r, const char *id)
{
    GridCell cell[BUTTONS_MAX + 1];
    int n = grid_cells(r, cell);
    lv_obj_t *column = NULL;
    for (uint32_t i = 0; !column && i < lv_obj_get_child_count(lv_screen_active()); i++) {
        lv_obj_t *o = lv_obj_get_child(lv_screen_active(), (int32_t)i);
        if (lv_obj_is_scrollable(o)) column = o;
    }
    assert(column);
    for (int i = 0; i < n; i++) {
        if (cell[i].at < 0 ? id != NULL : !id || strcmp(r->buttons[cell[i].at].id, id)) continue;
        lv_obj_t *o = lv_obj_get_child(column, i);
        lv_obj_scroll_to_view(o, LV_ANIM_OFF);
        lv_obj_update_layout(column);
        return o;
    }
    printf("no tile %s\n", id ? id : "add");
    assert(0);
    return NULL;
}

// from_top: pixels below the tile's top, or above its bottom when negative.
static void tap_tile_at(const Remote *r, const char *id, int from_top)
{
    lv_obj_t *o = grid_tile(r, id);
    run(20);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    tap((a.x1 + a.x2) / 2, from_top < 0 ? a.y2 + from_top : a.y1 + from_top);
}

static bool chosen_tile(const Remote *r, const char *id) { return lv_obj_has_state(grid_tile(r, id), LV_STATE_CHECKED); }

// What a half says between + and -, or NULL for an icon.
static const char *middle_word(const Remote *r, const char *id)
{
    lv_obj_t *small = small_sign(grid_tile(r, id));
    assert(small);
    return lv_obj_check_type(small, &lv_label_class) ? lv_label_get_text(small) : NULL;
}

static void test_pair_grid(void)
{
    Remote *r = make(OTHER, "Sofa", SOFA);
    boot(FINE, 1, &r);
    tap_text("Sofa");
    // each pair is one shape, + above, and each half sends its own, to the edges
    static const char *const pairs[][2] = {{"x:TV Volume up", "x:TV Volume down"},
                                           {"x:Soundbar Volume up", "x:Soundbar Volume down"},
                                           {"x:Channel up", "x:Channel down"}, {"x:Brighter", "x:Dimmer"}};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *up = grid_tile(r, pairs[i][0]), *down = grid_tile(r, pairs[i][1]);
        lv_area_t a, b, top, bottom;
        lv_obj_get_coords(up, &a);
        lv_obj_get_coords(down, &b);
        assert(a.x1 == b.x1 && b.y1 == a.y2 + 1);
        lv_obj_get_coords(lv_obj_get_child(up, 0), &top);
        lv_obj_get_coords(lv_obj_get_child(down, 0), &bottom);
        assert(!lv_memcmp(&top, &bottom, sizeof top) && top.y1 == a.y1 && top.y2 == b.y2);
        assert(find_image(up, icon(ICON_PLUS_SIGN)) && find_image(down, icon(ICON_MINUS_SIGN)));
        jobs = 0;
        tap_tile_at(r, pairs[i][0], -1);
        assert(jobs == 1 && last.signal == signal_of(r, pairs[i][0]));
        answer(true);
        tap_tile_at(r, pairs[i][1], 1);
        assert(jobs == 2 && last.signal == signal_of(r, pairs[i][1]));
        answer(true);
    }
    // the sign between: two volumes say whose they are
    assert(!strcmp(middle_word(r, "x:TV Volume up"), "TV"));
    assert(!strcmp(middle_word(r, "x:Soundbar Volume up"), "Soundbar"));
    assert(!strcmp(middle_word(r, "x:Channel up"), "CH") && !middle_word(r, "x:Brighter"));
    shot("pairs_grid");
    // a picked half would cut the sign between in two colours: a word moves into the other half, an icon
    // goes where there is no room for it
    lv_obj_t *picked = grid_tile(r, "x:TV Volume up"), *rest = grid_tile(r, "x:TV Volume down");
    lv_area_t edge, word;
    assert(chosen_tile(r, "x:TV Volume up"));
    lv_obj_get_coords(rest, &edge);
    lv_obj_get_coords(small_sign(rest), &word);
    assert(word.y1 >= edge.y1 && !lv_obj_is_hidden(small_sign(picked)));
    key(K_RIGHT);   // and back when the choice has gone on
    lv_obj_get_coords(grid_tile(r, "x:TV Volume down"), &edge);
    lv_obj_get_coords(small_sign(grid_tile(r, "x:TV Volume down")), &word);
    assert(word.y1 < edge.y1);
    key(K_LEFT);
    lv_obj_scroll_to_view(grid_tile(r, NULL), LV_ANIM_OFF);
    shot("pairs_grid_end");

    // the D-pad reaches every cell, each half by itself, and blue holds what it is on
    r = make(OTHER, "Sofa", SOFA);
    r->buttons[1].repeats = true;   // TV Volume down, as a copy of a volume is
    boot(FINE, 1, &r);
    tap_text("Sofa");
    GridCell cell[BUTTONS_MAX + 1];
    int n = grid_cells(r, cell);
    for (int i = 1; i < n; i++) {
        key(K_RIGHT);
        assert(chosen_tile(r, cell[i].at < 0 ? NULL : r->buttons[cell[i].at].id));
    }
    for (int i = n - 2; i >= 0; i--) key(K_LEFT);
    key(K_DOWN);   // the - of the first pair, straight below
    assert(chosen_tile(r, "x:TV Volume down"));
    jobs = 0;
    ui_key(K_ACTION, true);
    run(200);
    answer(true);
    assert(jobs == 2 && last.signal == signal_of(r, "x:TV Volume down"));
    ui_key(K_ACTION, false);
    answer(true);
    key(K_UP);
    assert(chosen_tile(r, "x:TV Volume up"));

    // names of their own: the shared part; and one of a kind has its sign
    Remote *other = make(OTHER, "Mix", "x:Screen_up x:Screen_down x:Vol_+ x:Vol_-");
    boot(FINE, 1, &other);
    tap_text("Mix");
    assert(!strcmp(middle_word(other, "x:Screen up"), "Screen") && !middle_word(other, "x:Vol +"));
    assert(lv_obj_is_hidden(small_sign(grid_tile(other, "x:Screen up"))) == false);
    key(K_RIGHT);
    shot("pairs_two");
    // with a coloured key about, a half is still picked in blue
    Remote *coloured = make(OTHER, "Mix", "x:Red x:Vol_up x:Vol_down");
    boot(FINE, 1, &coloured);
    tap_text("Mix");
    key(K_RIGHT);
    assert(chosen_tile(coloured, "x:Vol up"));
    assert(is_colour(lv_obj_get_child(grid_tile(coloured, "x:Vol up"), 0), skin->blue));
    shot("pairs_coloured");

    // moving carries a pair, which is one tile there
    Remote *moved = make(OTHER, "Mix", "x:Aa x:Vol_up x:Vol_down x:Bb");
    boot(FINE, 1, &moved);
    open_edit("Mix");
    tap_row("Named buttons");
    tap_text("Vol down");
    tap_text("Move");
    assert(says("Vol + -") && !says("Vol down"));
    shot("pairs_move");
    key(K_LEFT);
    key(K_ACTION);
    done(true);
    assert(!strcmp(order_of(moved), "Vol upVol downAaBb"));
    // a new name keeps the key, a failed delete gives it back
    Remote *keyed = make(OTHER, "Mix", "x:Aa x:Bb");
    bool ok = remote_key(keyed, K_UP, "x:Aa");
    assert(ok);
    boot(FINE, 1, &keyed);
    open_edit("Mix");
    tap_row("Named buttons");
    tap_text("Aa");
    tap_text("Rename");
    tap_key("Del");
    tap_key("Del");
    type_keys("z");
    tap_key("Done");
    done(false);
    assert(!strcmp(keyed->keys[K_UP], "x:Aa"));
    tap_text("Try again");
    done(true);
    assert(!strcmp(keyed->keys[K_UP], "x:z"));
    tap_text("Delete");
    tap_text("Delete");
    done(false);
    assert(!strcmp(keyed->keys[K_UP], "x:z") && keyed->count == 2);
    tap_text("Try again");
    done(true);
    assert(!*keyed->keys[K_UP] && keyed->count == 1);
}

// Ticking for a mix takes a pair with one tap, names both alike, and puts volume and channel on the D-pad.
static void test_pair_mix(void)
{
    Remote *three[] = {make(TV, "TV", "vol_up vol_down ch_up ch_down power"), make(SOUNDBAR, "Soundbar", "vol_up vol_down"),
                       make(OTHER, "Lamp", "x:Film x:Brighter x:Dimmer")};
    boot(FINE, 3, three);
    tap_text("Add\nremote");
    tap_text("Mix");
    type_keys("sofa");
    tap_key("Done");
    // TV: Power, Volume, Channel. Soundbar: Volume. Lamp: Film, Light.
    assert(says("Volume + -") && says("Channel + -") && says("Light + -") && !says("Volume up") && !says("Brighter"));
    shot("tick_pairs");
    tap_pick(1);
    assert(says("2 chosen"));
    tap_pick(1);
    assert(says("Tick buttons"));
    static const int order[] = {0, 1, 3, 2, 5};   // TV Power and Volume, Soundbar Volume, TV Channel, the light
    for (int i = 0; i < 5; i++) tap_pick(order[i]);
    assert(says("9 chosen"));
    shot("tick_pairs_chosen");
    tap_text("Done");
    done(true);
    Remote *sofa = library->items[3];
    static const char *const names[] = {"x:Power",         "x:TV Volume up",       "x:TV Volume down",
                                        "x:Soundbar Volume up", "x:Soundbar Volume down", "x:Channel up",
                                        "x:Channel down",  "x:Brighter",           "x:Dimmer"};
    assert(sofa->count == 9);
    for (int i = 0; i < 9; i++) assert(!strcmp(sofa->buttons[i].id, names[i]));
    assert(!strcmp(sofa->keys[K_UP], "x:TV Volume up") && !strcmp(sofa->keys[K_DOWN], "x:TV Volume down") &&
           !strcmp(sofa->keys[K_RIGHT], "x:Channel up") && !strcmp(sofa->keys[K_LEFT], "x:Channel down") &&
           !*sofa->keys[K_ACTION] && !*sofa->keys[K_BACK]);
    assert(says("Sofa") && !strcmp(middle_word(sofa, "x:TV Volume up"), "TV"));
    shot("mix_pairs");
}

// ---- What the Dot's own buttons send ----

// The tile of the page of keys, by where it lies: 0 to 5 as Key has them.
static lv_obj_t *key_tile(int which)
{
    static const int AT[K_NONE][2] = {{186, 120}, {186, 344}, {86, 232}, {286, 232}, {395, 152}, {395, 304}};
    for (uint32_t i = 0; i < lv_obj_get_child_count(lv_screen_active()); i++) {
        lv_obj_t *o = lv_obj_get_child(lv_screen_active(), (int32_t)i);
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        if (lv_obj_is_clickable(o) && a.x1 <= AT[which][0] && a.x2 >= AT[which][0] && a.y1 <= AT[which][1] &&
            a.y2 >= AT[which][1])
            return o;
    }
    printf("no tile for key %d\n", which);
    assert(0);
    return NULL;
}

static bool tile_says(int which, const char *text) { return find_label(key_tile(which), text) != NULL; }

static void tap_key_tile(int which)
{
    lv_area_t a;
    lv_obj_get_coords(key_tile(which), &a);
    tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}

static void test_key_page(void)
{
    Remote *r = make(OTHER, "Sofa", "x:Netflix x:Vol_up x:Vol_down x:Info x:A_rather_long_name_here");
    boot(FINE, 1, &r);
    open_edit("Sofa");
    tap_row("D-pad and buttons");
    // the six, where they lie on the Dot, each saying its usual
    for (int k = 0; k < K_NONE; k++) assert(tile_says(k, "Usual"));
    assert(is_colour(key_tile(K_ACTION), skin->blue) && is_colour(key_tile(K_BACK), skin->red));
    assert(is_colour(key_tile(K_UP), skin->quiet));
    lv_area_t a, b;
    lv_obj_get_coords(key_tile(K_LEFT), &a);
    lv_obj_get_coords(key_tile(K_ACTION), &b);
    assert(a.x2 < b.x1);
    shot("keys_usual");

    // a press on the Dot picks its tile, red and blue too
    static const char *const titles[] = {"Up sends", "Down sends", "Left sends", "Right sends", "Blue sends", "Red sends"};
    for (int k = 0; k < K_NONE; k++) {
        key((Key)k);
        assert(says(titles[k]) && says("Usual") && says("Netflix") && !jobs);
        tap(ARROW_X, ARROW_Y);
        assert(says("D-pad and buttons") || tile_says(K_UP, "Usual"));
    }
    // words only, Usual first and chosen; the D-pad moves, blue takes, red goes back
    tap_key_tile(K_UP);
    assert(says("Up sends"));
    lv_obj_t *usual = lv_obj_get_parent(find_label(lv_screen_active(), "Usual"));
    assert(lv_obj_has_state(usual, LV_STATE_CHECKED) && find_image(lv_screen_active(), icon(ICON_PLUS_SIGN)) == NULL);
    shot("keys_choose");
    key(K_BACK);
    assert(tile_says(K_UP, "Usual") && !jobs);
    key(K_UP);
    key(K_RIGHT);   // Netflix
    key(K_ACTION);
    assert(last.kind == JOB_SAVE && !strcmp(r->keys[K_UP], "x:Netflix"));
    done(false);
    assert(says("Could not save") && !*r->keys[K_UP]);
    tap_text("Try again");
    done(true);
    assert(!strcmp(r->keys[K_UP], "x:Netflix") && tile_says(K_UP, "Netflix") && is_colour(key_tile(K_UP), skin->key));
    // the one it has is marked; taking it again saves nothing
    int had = jobs;
    key(K_UP);
    assert(lv_obj_has_state(lv_obj_get_parent(find_label(lv_screen_active(), "Netflix")), LV_STATE_CHECKED));
    key(K_ACTION);
    assert(tile_says(K_UP, "Netflix") && jobs == had);
    for (int k = K_DOWN; k <= K_BACK; k++) {
        tap_key_tile(k);
        static const char *const takes[] = {NULL, "Vol down", "Vol up", "Vol down", "A rather long name here", "Info"};
        tap_row(takes[k]);
        done(true);
    }
    shot("keys_chosen");
    key(K_BACK);   // red picks its tile still
    assert(says("Red sends"));
    tap(ARROW_X, ARROW_Y);
    tap(ARROW_X, ARROW_Y);
    assert(says("Delete remote"));
}

static void chosen_keys(Remote *r, const char *const ids[K_NONE])
{
    for (int k = 0; k < K_NONE; k++) {
        bool ok = !ids[k] || remote_key(r, (Key)k, ids[k]);
        assert(ok);
    }
}

static void sends(Key which, const Remote *r, const char *id)
{
    int had = jobs;
    ui_key(which, true);
    run(10);
    ui_key(which, false);
    assert(jobs == had + 1 && last.kind == JOB_SEND && last.signal == &remote_button((Remote *)r, id)->signal[0]);
    answer(true);
}

static void test_chosen_keys(void)
{
    // on the page of named buttons: what is chosen is sent, the rest does as before
    Remote *r = make(OTHER, "Sofa", "x:Netflix x:Vol_up x:Vol_down x:Info x:Up x:OK");
    r->buttons[1].repeats = true;
    chosen_keys(r, (const char *const[K_NONE]){"x:Vol up", "x:Vol down", NULL, NULL, NULL, NULL});
    boot(FINE, 1, &r);
    tap_text("Sofa");
    sends(K_UP, r, "x:Vol up");
    sends(K_DOWN, r, "x:Vol down");
    // Left and Right read through them all while Up and Down send
    GridCell cell[BUTTONS_MAX + 1];
    int n = grid_cells(r, cell);
    for (int i = 1; i < n; i++) {
        key(K_RIGHT);
        assert(chosen_tile(r, cell[i].at < 0 ? NULL : r->buttons[cell[i].at].id));
    }
    for (int i = 1; i < n; i++) key(K_LEFT);
    sends(K_ACTION, r, "x:Netflix");
    // held, it repeats as the button does
    int had = jobs;
    ui_key(K_UP, true);
    run(200);
    answer(true);
    assert(jobs == had + 2);
    ui_key(K_UP, false);
    answer(true);

    // all six taken: nothing is selected, red sends and the arrow goes back
    r = make(OTHER, "Sofa", "x:Netflix x:Vol_up x:Vol_down x:A_rather_long_name_here x:Another_long_name_there x:OK");
    chosen_keys(r, (const char *const[K_NONE]){"x:Vol up", "x:Vol down", "x:Netflix", "x:OK",
                                               "x:A rather long name here", "x:Another long name there"});
    boot(FINE, 1, &r);
    tap_text("Sofa");
    assert(!chosen_tile(r, "x:Netflix") && !chosen_tile(r, "x:Vol up") && !chosen_tile(r, NULL));
    static const char *const own[] = {"x:Vol up", "x:Vol down", "x:Netflix", "x:OK", "x:A rather long name here",
                                      "x:Another long name there"};
    for (int k = 0; k < K_NONE; k++) sends((Key)k, r, own[k]);
    // OK is on a key: not on the screen; and the bar says what blue and red send, cut where it must
    assert(grid_cells(r, cell) == 6 && says("A rather") && says("Another"));
    shot("keys_all_grid");
    had = jobs;
    tap(ARROW_X, ARROW_Y);
    assert(says("Remotes") && jobs == had + 1 && last.kind == JOB_SYNC);
    answer(true);

    // blue chosen alone: there is nothing to select with it
    r = make(OTHER, "Sofa", "x:Netflix x:Info");
    chosen_keys(r, (const char *const[K_NONE]){NULL, NULL, NULL, NULL, "x:Info", NULL});
    boot(FINE, 1, &r);
    tap_text("Sofa");
    assert(!chosen_tile(r, "x:Netflix"));
    sends(K_ACTION, r, "x:Info");
    had = jobs;
    key(K_RIGHT);
    assert(!chosen_tile(r, "x:Info") && jobs == had);

    // on a layout's page: the choice comes before the usual, for every kind, and lights what is drawn
    for (Kind kind = TV; kind <= LIGHTS; kind++) {
        r = make(kind, "Mine", NULL);
        const char *const first = LAYOUTS[kind].slots[0].id, *const second = LAYOUTS[kind].slots[1].id;
        learn(r, "x:Film", 1);
        chosen_keys(r, (const char *const[K_NONE]){"x:Film", NULL, NULL, NULL, first, second});
        boot(FINE, 1, &r);
        tap_text("Mine");
        for (int page = 0; page < layout_pages(r); page++) {
            sends(K_UP, r, "x:Film");
            sends(K_ACTION, r, first);
            sends(K_BACK, r, second);
            if (layout_pages(r) > 1) tap_slot(r, page, NULL);
        }
        shot(kind == TV ? "keys_tv" : kind == SOUNDBAR ? "keys_soundbar" : kind == FAN ? "keys_fan" : "keys_lights");
        // red sends, so the arrow is the way back
        tap(ARROW_X, ARROW_Y);
        assert(says("Remotes"));
        answer(true);
    }

    // with the screen off, a chosen key still sends at once
    r = make(OTHER, "Sofa", "x:Netflix");
    chosen_keys(r, (const char *const[K_NONE]){NULL, NULL, NULL, NULL, "x:Netflix", NULL});
    boot(FINE, 1, &r);
    tap_text("Sofa");
    had = jobs;
    blue_in_the_dark();
    assert(jobs == had + 1 && last.signal == &r->buttons[0].signal[0]);
}

// A TV's arrows, OK and Back that other choices have taken off the keys are buttons on its pages.
static void test_displaced_slots(void)
{
    static const char *const nav[K_NONE] = {"up", "down", "left", "right", "ok", "back"};
    for (int taken = 1; taken <= K_NONE; taken++) {
        Remote *r = make(TV, "TV", NULL);
        for (int k = 0; k < taken; k++) {
            bool ok = remote_key(r, (Key)k, "power");
            assert(ok);
        }
        boot(FINE, 1, &r);
        tap_text("TV");
        char name[48];
        for (int page = 0, found = 0; page < layout_pages(r); page++) {
            snprintf(name, sizeof name, "displaced_%d_%d", taken, page + 1);
            shot(name);
            Placed p[PLACED_MAX];
            int n = layout_place(r, page, p);
            for (int i = 0; i < n; i++)
                for (int k = 0; p[i].slot && k < K_NONE; k++) {
                    if (strcmp(p[i].slot->id, nav[k])) continue;
                    assert(k < taken);
                    int had = jobs;
                    tap_slot(r, page, nav[k]);
                    assert(jobs == had + 1 && last.signal == signal_of(r, nav[k]));
                    answer(true);
                    found++;
                }
            if (page + 1 < layout_pages(r)) tap_slot(r, page, NULL);
            else assert(found == taken);
        }
    }
    // only Up left on the D-pad: it is not said to be the way when it is not
    Remote *r = make(TV, "TV", "up x:Film");
    bool ok = remote_key(r, K_UP, "x:Film");
    assert(ok);
    boot(FINE, 1, &r);
    tap_text("TV");
    assert(!says("Use the D-pad") && find_image(lv_screen_active(), icon_for("up", "Up", &ok)));
    // when no arrow sends anything, only the buttons that do are named
    static const struct { const char *ids, *says; } ONLY[] = {
        {"ok", "Use blue"}, {"back", "Use red"}, {"ok back", "Use blue or red"}, {"up ok", "Use the D-pad"}};
    for (int i = 0; i < 4; i++) {
        r = make(TV, "TV", ONLY[i].ids);
        boot(FINE, 1, &r);
        tap_text("TV");
        assert(says(ONLY[i].says) && says("Use the D-pad") == (i == 3));
        usable("keys_only_colour");
    }
}

// The ways round the named buttons when few arrows are free.
static void test_few_arrows(void)
{
    static const Key free_one[] = {K_UP, K_DOWN, K_LEFT, K_RIGHT};
    for (int f = 0; f < 4; f++) {
        Remote *r = make(OTHER, "Mix", "x:Aa x:Bb x:Cc x:Dd x:Ee");
        for (int k = K_UP; k <= K_RIGHT; k++) {
            bool ok = k == (int)free_one[f] || remote_key(r, (Key)k, "x:Aa");
            assert(ok);
        }
        boot(FINE, 1, &r);
        tap_text("Mix");
        GridCell cell[BUTTONS_MAX + 1];
        int n = grid_cells(r, cell);
        int step = free_one[f] == K_UP || free_one[f] == K_LEFT ? -1 : 1;
        for (int i = 1; i <= n; i++) {   // all of them, and round again
            key(free_one[f]);
            int at = cell[((i * step) % n + n) % n].at;
            assert(chosen_tile(r, at < 0 ? NULL : r->buttons[at].id));
        }
    }
    // nothing is under the last pair of a column: Down stays where it is, and Up finds its way back
    Remote *r = make(OTHER, "Mix", "x:V_up x:V_down x:C_up x:C_down");
    boot(FINE, 1, &r);
    tap_text("Mix");
    key(K_RIGHT);   // C +
    key(K_DOWN);    // C -
    assert(chosen_tile(r, "x:C down"));
    key(K_DOWN);    // the cell below is empty
    assert(chosen_tile(r, "x:C down"));
    key(K_RIGHT);   // Add, in the other column of that row
    assert(chosen_tile(r, NULL));
    key(K_UP);
    assert(chosen_tile(r, "x:V down"));
    // the one just added is shown, whether or not anything can be selected
    for (int blue = 0; blue < 2; blue++) {
        r = make(OTHER, "Mix", "x:Aa x:Bb x:Cc x:Dd x:Ee x:Ff x:Gg x:Hh x:Ii x:Jj x:Kk x:Ll");
        for (int k = blue ? K_ACTION : K_UP; k <= (blue ? K_ACTION : K_RIGHT); k++) {
            bool ok = remote_key(r, (Key)k, "x:Aa");
            assert(ok);
        }
        boot(FINE, 1, &r);
        screen_named(0, "x:Ll");
        run(20);
        screen_changed();
        run(20);
        lv_obj_t *column = lv_obj_get_parent(find_label(lv_screen_active(), "Ll"));
        while (!lv_obj_is_clickable(column)) column = lv_obj_get_parent(column);
        lv_obj_t *tile = column;
        column = lv_obj_get_parent(tile);
        lv_area_t a, b;
        lv_obj_get_coords(tile, &a);
        lv_obj_get_coords(column, &b);
        assert(a.y1 >= b.y1 && a.y2 <= b.y2 && !lv_obj_has_state(tile, LV_STATE_CHECKED));
    }
}

int main(int argc, char **argv)
{
    dir = argc > 1 ? argv[1] : "build-sim";
    setvbuf(stdout, NULL, _IONBF, 0);
    lv_init();
    lv_display_t *display = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(display, pixels, NULL, sizeof pixels, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, flush);
    pointer = lv_indev_create();
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer, read_touch);
    lv_indev_set_mode(pointer, LV_INDEV_MODE_EVENT);

    test_icons();
    test_icon_sources();
    test_one_thing();
    test_rockers();
    test_pressed_half();
    test_short_lone_halves();
    test_named_faces();
    test_polish();
    test_skins();
    test_skin_page();
    test_skin_switching();
    test_playback_icons();
    test_home();
    test_slots();
    test_keys();
    test_hold();
    test_one_owner();
    test_sync_input();
    test_storage_notices();
    test_two_signals();
    test_slide_and_swipe();
    test_busy_and_failure();
    test_pressed_look();
    test_partial();
    test_tv_keys();
    test_grid();
    test_scroll_and_touch_grid();
    test_long_name();
    test_add();
    test_presses();
    test_skip_and_jump();
    test_walk();
    test_done_early();
    test_first_test();
    test_nothing_heard();
    test_empty_home_focus();
    test_getting_ready_to_send();
    test_no_tag_reader();
    test_sends_not_saved();
    test_save_failed();
    test_names_and_limit();
    test_held_through_save();
    test_held_through_skip();
    test_next_button_at_once();
    test_same_as();
    test_match_shown();
    test_redraw_before_rebuild();
    test_lights_and_waits();
    test_sends_kept();
    test_kept_and_named();
    test_cut_repeats();
    test_skip_as_a_frame_arrives();
    test_getting_ready();
    test_typing();
    test_typing_keys();
    test_add_button();
    test_edit_add();
    test_done_add();
    test_other();
    test_teach_again();
    test_edit_menu();
    test_rename();
    test_sends_row();
    test_named_buttons();
    test_delete_buttons();
    test_delete_remote();
    test_edit_waits();
    test_edit_restore();
    test_old_tv();
    test_keyboard_pinned();
    test_names_case();
    test_add_during_sync();
    test_face_down_mutes();
    test_face_down_ignored();
    test_flip_row();
    test_tag_opens();
    test_tag_waits();
    test_tag_never_interrupts();
    test_tag_offer();
    test_tag_offer_full();
    test_tag_link();
    test_tag_unlink();
    test_working();
    test_tag_states();
    test_tag_over_changes();
    test_wake_answers_nothing();
    test_tag_from_skins();
    test_tag_duplicates();
    test_copied_send();
    test_copy_added();
    test_mix();
    test_mix_many();
    test_tick_in_place();
    test_copy_taught();
    test_move();
    test_pair_grid();
    test_pair_mix();
    test_key_page();
    test_chosen_keys();
    test_displaced_slots();
    test_few_arrows();
    test_up_from_page_two();
    test_copy_focus_left_behind();
    test_copies_still_tried();
    test_same_as_beside_copy();
    test_long_title();
    test_restore_trouble();
    test_copies_after();
    test_copy_to_unsaved();
    test_coloured_press();

    puts("UI tests passed");
    lv_deinit();
    return 0;
}
