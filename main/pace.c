// SPDX-License-Identifier: GPL-3.0-or-later
#include "pace.h"

static bool dark(const Watch *w) { return w->parked || w->glass == GLASS_OFF; }

uint32_t motion_every(const Watch *w)
{
    bool waiting = w->glass != GLASS_FULL && w->idle_ms < SLEEP_AFTER_MS;   // to be picked up
    if (!w->muted && !waiting && !(w->wanted && !dark(w))) return 0;
    return dark(w) ? MOTION_DARK_MS : MOTION_MS;
}

uint32_t tag_every(const Watch *w)
{
    if (w->listening) return 0;
    if (!dark(w)) return TAG_REST_MS;
    // on a dark screen only for a tag that would wake it, and not for ever
    return w->tags && w->idle_ms < SLEEP_AFTER_MS ? TAG_DARK_REST_MS : 0;
}

uint32_t tag_window(const Watch *w) { return dark(w) ? TAG_DARK_WINDOW_MS : TAG_WINDOW_MS; }

bool pace_due(const Pace *p, uint32_t every_ms, uint32_t now_ms)
{
    return every_ms && !p->asked && !p->gone && now_ms - p->at_ms >= every_ms;
}

void pace_asked(Pace *p, bool accepted, uint32_t now_ms)
{
    p->asked = accepted;
    p->at_ms = now_ms;
}

void pace_answered(Pace *p, bool gone, uint32_t from_ms)
{
    p->asked = false;
    p->gone = gone;
    p->at_ms = from_ms;
}
