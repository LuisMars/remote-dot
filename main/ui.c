// SPDX-License-Identifier: GPL-3.0-or-later
#include "app.h"
#include "lvgl.h"

static struct { Library library; } ui;

void ui_start(void)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);
    submit((Job){.kind = JOB_LOAD, .library = &ui.library});
}

void ui_tick(void) {}
void ui_key(Key key, bool pressed) { (void)key, (void)pressed; }
void ui_answer(const Answer *answer) { (void)answer; }
