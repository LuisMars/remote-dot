// SPDX-License-Identifier: GPL-3.0-or-later
// Choosing buttons of the other remotes: one, for "Add button" and "Copy", or several in order, for
// "Mix". ui.c lends the screen, as to typing.c.
#pragma once

#include "app.h"
#include "lvgl.h"

#include <stdbool.h>

#define PICK_BACK   (-1)   // what the arrow sends to pick_tap; a tile sends its place, from 0
#define PICK_FINISH (-2)   // and Done

typedef enum { PICK_GOES_ON, PICK_DONE, PICK_CANCEL } Pick;

bool pick_any(const Remote *except);     // whether another remote of the library has a button
void pick_start(const Remote *except, bool many);
void pick_build(void);
Pick pick_tap(int what);
Pick pick_key(Key key);
lv_obj_t *pick_show(int cell);   // scrolls to the cell-th tile of the list shown, and returns it
// After PICK_DONE, until the next pick_start: what was chosen, in the order it was.
int pick_count(void);
const Remote *pick_chosen(int i, int *at);   // and *at, which of that remote's buttons
