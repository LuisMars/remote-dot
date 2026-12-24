// SPDX-License-Identifier: GPL-3.0-or-later
// How things look: colours, icons, plain widgets and the faces of a remote's buttons.
#pragma once

#include "app.h"
#include "icons.h"
#include "skin.h"
#include "kui_glyphs.h"
#include "lvgl.h"
#include <string.h>

// Kode's faces, linked by name: kui.h needs the board's headers, which the simulator has not got.
LV_FONT_DECLARE(kui_font_title)
LV_FONT_DECLARE(kui_font_name)
LV_FONT_DECLARE(kui_font_button)

static inline bool is(const char *a, const char *b) { return !strcmp(a, b); }

lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h);
void fill(lv_obj_t *o, uint32_t colour, int radius);
// The D-pad's choice in a list: blue, with a light edge and what is on it light too. Before its face is put on.
void choosable(lv_obj_t *o);
lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, int width);
// A name the user chose: at most `lines` lines, then an ellipsis. Returns its height.
int name_text(lv_obj_t *parent, const char *s, const lv_font_t *font, int width, int lines, lv_obj_t **out);
// What a page says first: always at the same height, in one or two lines.
void headline(const char *s);
// Text on the page, centred on (x, y).
lv_obj_t *words(const char *s, const lv_font_t *font, uint32_t colour, int x, int y, int width);
// A button's icon or word in its middle.
void put_icon(lv_obj_t *o, const lv_image_dsc_t *source);
void put_word(lv_obj_t *o, const char *s, const lv_font_t *font);
// An icon above its word in the middle of a button.
void icon_word(lv_obj_t *o, const lv_image_dsc_t *source, const char *word, const lv_font_t *font);
void more_face(lv_obj_t *o);   // for the button that opens the next page
// A button named in at most two lines, or in one under the icon its name has.
void named_face(lv_obj_t *o, const char *id, const char *name, int width);
// The quantity a rocker changes, or NULL; up is its top half.
const char *rocker(const char *id, bool *up);
// The end of a rocker that meets its other half is squared off, so the two read as one control.
void square_end(lv_event_t *e);
void face(lv_obj_t *o, const Slot *slot);
int find(const Placed *p, int n, const char *id);
// The arrows and OK sit on one cross-shaped plate.
bool pad(const Placed *p, int n);
// What the D-pad has selected on Home: a thick border, which the list and the glass cannot cut off.
void focusable(lv_obj_t *o);
