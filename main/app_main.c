// SPDX-License-Identifier: GPL-3.0-or-later
// Placeholder until the device glue is written: enough to configure, compile and link.
#include "app.h"
#include "kode.h"

KODE_APP_MANIFEST("Remote Dot", "tools");

void submit(Job job) { (void)job; }
void cancel_listen(void) {}
void feel(Feel what) { (void)what; }

void app_main(void)
{
    // Nothing drives the UI yet; holding these keeps the linker checking everything it needs.
    static const void *volatile keep[] = {ui_start, ui_tick, ui_key, ui_answer};
    (void)keep;
    kode_init();
}
