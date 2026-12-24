// SPDX-License-Identifier: GPL-3.0-or-later
// Add remote and the teaching walk. ui.c owns the screen, the finger and the one job, and lends them here.
#pragma once

#include "app.h"
#include "lvgl.h"

typedef enum { LOOK_KEY, LOOK_SOLID, LOOK_CLEAR, LOOK_BLUE, LOOK_RED, LOOK_ACTION,
               LOOK_QUIET, LOOK_SECOND } Look;
// QUIET: a key used less. SECOND: the other choice, red at its edge only.

// What teach.c gets from ui.c.
lv_obj_t *screen_button(int what, Look look, int x, int y, int w, int h);   // a tap calls teach_tap(what)
void screen_arrow(int what);        // the arrow at the top left, which does the same
// A word at the right end of the bar, in the accent when it is the screen's one thing to do; CHECKED:
// the D-pad is on it.
lv_obj_t *screen_pill(int what, const char *word, bool main_one);
lv_obj_t *screen_list(int x, int width);   // a column below the bar that scrolls, and a button in one
lv_obj_t *screen_item(lv_obj_t *column, int what, Look look, int x, int y, int w, int h);
void screen_changed(void);          // draws it again at the next tick, or at once after an answer
void screen_submit(Job job);
int screen_busy(void);              // the JobKind outstanding, or -1
Library *screen_library(void);
// Whether a remote of the library other than except has the name, in either case.
bool screen_has_name(const char *name, const Remote *except);
void screen_home(void);
void screen_open(int remote);
void screen_named(int remote, const char *id);   // its named buttons, id selected; NULL: the one that adds

// What ui.c and edit.c call. teach_build, teach_tap, teach_key and teach_tick only while teach_on(); teach_answer
// also after, for a listen that was still out.
void teach_reset(void);
bool teach_on(void);
void teach_add(void);                       // the Add remote screen
void teach_learn(Remote *r, int index);     // teaches the library's remote at index
// Teaches one named button, then shows it among the others. fresh: r is new and not in the library.
void teach_button(Remote *r, bool fresh, int index, const char *name, bool from_menu);
void teach_build(void);
void teach_tap(int what);
void teach_key(Key key);
void teach_answer(const Answer *answer);    // to JOB_LISTEN, JOB_SAVE, and JOB_SEND while teaching
void teach_tick(void);
