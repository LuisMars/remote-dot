// SPDX-License-Identifier: GPL-3.0-or-later
// Typing a name: the Dot Keyboard's keys, laid out for the Dot held sideways. The keyboard itself does
// the editing; this only draws its keys in other places and tells it which one was used.
#pragma once

#include "app.h"
#include "lvgl.h"

#define KEY_STATE LV_STATE_USER_1      // marks the keys, which are smaller than other buttons
#define TYPING_BACK 100                // what the arrow sends to typing_tap; the keys send less

typedef enum { TYPING_GOES_ON, TYPING_DONE, TYPING_CANCEL } Typing;

void typing_reset(void);                                 // forgets which keys were chosen
void typing_start(const char *hint, const char *text);   // text: what is in the field to begin with
void typing_build(void);
Typing typing_tap(int what);                             // a key, or TYPING_BACK
Typing typing_key(Key key);                              // the D-pad moves, blue types, red deletes
void typing_tick(void);
const char *typing_text(void);                           // without spaces at either end
void typing_error(const char *message);                  // shown in the field until the next input
