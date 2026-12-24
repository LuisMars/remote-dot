// SPDX-License-Identifier: GPL-3.0-or-later
// The icons: which one a button gets, and how it is coloured. tools/make_icons.py makes them.
#pragma once

#include "remote.h"
#include "lvgl.h"

// The icon of a slot id, or of a named button ("x:..." and its name); NULL when the key says a word.
// alone: the icon is all the key shows. Else it is a rocker's small sign.
const lv_image_dsc_t *icon_for(const char *id, const char *label, bool *alone);
const lv_image_dsc_t *kind_icon(Kind kind, bool large);   // large: for a tile with few neighbours

// The icons that are not a button's.
typedef enum { ICON_PLUS, ICON_PLUS_SIGN, ICON_MINUS_SIGN, ICON_BACK, ICON_PALETTE, ICON_CHECK, ICON_MORE,
               ICON_TAG_LARGE, ICON_BACKSPACE,
               ICON_UP, ICON_DOWN, ICON_LEFT, ICON_RIGHT,   // small, above a name; in Key's order
               ICON_COUNT } Icon;
const lv_image_dsc_t *icon(Icon which);

// 1 or -1 for "Volume up" and "Volume down", whose speaker has a sign beside it; else 0.
int icon_sign(const char *name);

// Which coloured key a name stands for: such a button is filled with the colour and says nothing.
typedef enum { DOT_NONE, DOT_RED, DOT_GREEN, DOT_YELLOW, DOT_BLUE } Dot;
Dot icon_dot(const char *name);

// An icon in the colour of the text around it, which follows the button's pressed and checked looks.
lv_obj_t *icon_on(lv_obj_t *parent, const lv_image_dsc_t *source);
