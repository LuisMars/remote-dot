// SPDX-License-Identifier: GPL-3.0-or-later
#include "rest.h"

Glass rest_step(Rest *r, bool busy, bool teaching, uint32_t now_ms)
{
    if (busy) r->used_ms = now_ms;   // the count starts when the work ends
    uint32_t idle = now_ms - r->used_ms;
    // woken by motion that nothing followed: it was not meant
    uint32_t off_after = r->stirred ? DIM_AFTER_MS : OFF_AFTER_MS;
    Glass due = idle >= off_after && !teaching             ? GLASS_OFF
              : idle >= (teaching ? OFF_AFTER_MS : DIM_AFTER_MS) ? GLASS_DIM
                                                           : GLASS_FULL;
    if (due > r->glass) r->glass = due;   // only a use brightens it
    return r->glass;
}

bool rest_use(Rest *r, Use use, uint32_t now_ms)
{
    r->used_ms = now_ms;
    if (use != USE_MOVE) r->stirred = false;
    else if (r->glass != GLASS_FULL) r->stirred = true;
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

// Asks for what the rest wants; what is refused is asked again, and every request can safely be repeated.
static void apply(Saver *s, uint32_t now_ms)
{
    if (s->retry_at && (int32_t)(now_ms - s->retry_at) < 0) return;
    s->retry_at = 0;
    bool off = s->rest.glass == GLASS_OFF;
    if (off != s->off) {
        if (!s->panel->sleep(off)) return;   // again at the next step
        s->off = off;
        if (off) s->panel->dark();
    }
    int dim = s->bright / DIM_SHARE;
    uint8_t pct = s->rest.glass == GLASS_FULL ? s->bright : (uint8_t)(dim < DIM_MIN ? DIM_MIN : dim);
    // Asked right behind a wake, so that the panel lights once, at this level.
    if (!off && pct != s->pct && s->panel->brightness(pct)) s->pct = pct;
}

void saver_start(Saver *s, const Panel *panel, uint8_t bright, uint32_t now_ms)
{
    *s = (Saver){.rest = {.used_ms = now_ms}, .panel = panel, .bright = bright, .pct = bright};
}

bool saver_use(Saver *s, Use use, uint32_t now_ms)
{
    bool forward = rest_use(&s->rest, use, now_ms);
    s->retry_at = 0;     // no waiting to wake
    apply(s, now_ms);    // at once, not at the next step
    return forward;
}

bool saver_touch(Saver *s, bool pressed, uint32_t now_ms)
{
    if (pressed) {
        s->finger = true;
        // only a panel that is off hides what is touched: not one whose sleep was not accepted
        if (!s->off && s->rest.glass == GLASS_OFF) s->rest.glass = GLASS_DIM;
        // and one whose wake was not accepted still does, whatever the glass is wanted to be
        if (s->off) s->rest.eat_touch = true;
        return saver_use(s, USE_TOUCH, now_ms);
    }
    if (!s->finger) return true;
    s->finger = false;
    return rest_lift(&s->rest, now_ms);
}

void saver_key(Saver *s, int key, bool pressed, uint32_t now_ms)
{
    // First, so that a press is never held back by the screen. But one on a panel that is off can only wake
    // it, unless a remote's page is shown: nobody can see what else it would answer.
    if (!pressed || !s->off || s->panel->on_remote()) s->panel->key(key, pressed);
    if (!pressed) {
        s->keys &= ~(1u << key);
        return;
    }
    s->keys |= 1u << key;
    saver_use(s, USE_KEY, now_ms);
}

void saver_step(Saver *s, bool working, bool teaching, uint32_t now_ms)
{
    rest_step(&s->rest, working || s->finger || s->keys, teaching, now_ms);
    apply(s, now_ms);
}

void saver_refused(Saver *s, uint32_t now_ms)
{
    s->off = !s->off;
    s->retry_at = (now_ms + ASK_AGAIN_MS) | 1;
}
