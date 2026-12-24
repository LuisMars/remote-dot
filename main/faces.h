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
void give(lv_obj_t *o);   // it draws in at once under the finger, and eases back
// The D-pad's choice in a list: blue, with a light edge and what is on it light too. Before its face is put on.
void choosable(lv_obj_t *o);
lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, int width);
int text_width(const char *s, const lv_font_t *font);   // on one line
// A name the user chose: at most `lines` lines, then an ellipsis. Returns its height.
int name_text(lv_obj_t *parent, const char *s, const lv_font_t *font, int width, int lines, lv_obj_t **out);
// What a page says first: always at the same height, in one or two lines.
void headline(const char *s);
// Text on the page, centred on (x, y).
lv_obj_t *words(const char *s, const lv_font_t *font, uint32_t colour, int x, int y, int width);
// A button's icon or word in its middle.
void put_icon(lv_obj_t *o, const lv_image_dsc_t *source);
void put_word(lv_obj_t *o, const char *s, const lv_font_t *font);
void more_face(lv_obj_t *o);   // for the button that opens the next page
// A button by its name, in at most two lines: where the name is what matters, as in lists.
void named_face(lv_obj_t *o, const char *name, int width);
// The same button on its remote: a colour and its initial, a well-known icon, or else the name.
void named_key(lv_obj_t *o, const Remote *r, const char *id, int width);
// The quantity a rocker changes, or NULL; up is its top half.
const char *rocker(const char *id, bool *up);
// Makes the button o, a cell of the page of named buttons at mine, one half of r->buttons[at]'s pair, whose
// other half is the cell at other.
void pair_face(lv_obj_t *o, const Remote *r, int at, const Placed *mine, const Placed *other);
void pair_label(const Remote *r, int at, char out[LABEL_MAX + 4]);   // the pair as one: "Volume + -"
// After the D-pad's choice moved: what a pair changes stays clear of a picked half, which would cut it in
// two colours.
void pair_settle(lv_obj_t *plus, lv_obj_t *minus);
// The sign between + and - on a half of a joined rocker, or NULL.
lv_obj_t *small_sign(lv_obj_t *half);
// A rocker's other half on the page, or NULL.
const Placed *other_half(const Placed *p, int n, const Placed *mine);
// Makes the button o, already at mine, one half of a rocker drawn as one shape with the other.
void rocker_half(lv_obj_t *o, const Placed *mine, const Placed *other);
void face(lv_obj_t *o, const Slot *slot);
int find(const Placed *p, int n, const char *id);
// What the D-pad has selected on Home: a thick ring, which the list and the glass cannot cut off.
void focusable(lv_obj_t *o);
