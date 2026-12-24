// SPDX-License-Identifier: GPL-3.0-or-later
#include "rest.h"

Glass rest_step(Rest *r, bool busy, bool teaching, uint32_t now_ms)
{
    if (busy) r->used_ms = now_ms;   // the count starts when the work ends
    uint32_t idle = now_ms - r->used_ms;
    Glass due = idle >= OFF_AFTER_MS && !teaching          ? GLASS_OFF
              : idle >= (teaching ? OFF_AFTER_MS : DIM_AFTER_MS) ? GLASS_DIM
                                                           : GLASS_FULL;
    if (due > r->glass) r->glass = due;   // only a use brightens it
    return r->glass;
}

bool rest_use(Rest *r, Use use, uint32_t now_ms)
{
    r->used_ms = now_ms;
    if (use == USE_TOUCH) {
        if (r->glass == GLASS_OFF) r->eat_touch = true;   // nobody can see what they touch
        r->glass = GLASS_FULL;
        return !r->eat_touch;
    }
    // a button on a dark screen has done its work already: the room is dark too, so it wakes softly
    r->glass = use == USE_KEY && r->glass == GLASS_OFF ? GLASS_DIM : GLASS_FULL;
    return true;
}

bool rest_lift(Rest *r, uint32_t now_ms)
{
    bool forward = !r->eat_touch;
    r->eat_touch = false;
    r->used_ms = now_ms;
    return forward;
}
