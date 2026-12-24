// SPDX-License-Identifier: GPL-3.0-or-later
// The icons: which one a button gets, and how it is coloured. The drawings are in tools/make_icons.py.
#pragma once

#include "remote.h"
#include "lvgl.h"

// The icon of a slot id, or of a named button ("x:..." and its name); NULL when there is none.
// alone says that the word is not needed: such icons are drawn larger.
const lv_image_dsc_t *icon_for(const char *id, const char *label, bool *alone);
const lv_image_dsc_t *kind_icon(Kind kind, bool large);   // large: for a tile with few neighbours

// The icons that are not a button's.
typedef enum { ICON_PLUS, ICON_ADD, ICON_PLUS_SIGN, ICON_MINUS_SIGN, ICON_MINUS_SMALL, ICON_BACK,
               ICON_UP, ICON_EDIT, ICON_RENAME, ICON_LIST, ICON_SD, ICON_TRASH, ICON_PALETTE, ICON_CHECK, ICON_MORE,
               ICON_TAG, ICON_TAG_LARGE, ICON_COUNT } Icon;
const lv_image_dsc_t *icon(Icon which);

// Which coloured key a name stands for: its icon is a ring, to be filled with that colour.
typedef enum { DOT_NONE, DOT_RED, DOT_GREEN, DOT_YELLOW, DOT_BLUE } Dot;
Dot icon_dot(const char *name);

// An icon in the colour of the text around it, which follows the button's pressed and checked looks.
lv_obj_t *icon_on(lv_obj_t *parent, const lv_image_dsc_t *source);
