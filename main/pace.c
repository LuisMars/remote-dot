// SPDX-License-Identifier: GPL-3.0-or-later
#include "pace.h"

static bool dark(const Watch *w) { return w->parked || w->glass == GLASS_OFF; }

uint32_t motion_every(const Watch *w)
{
    if (w->idle_ms >= SLEEP_AFTER_MS) return 0;   // after ten minutes it takes a touch or a button
    // dimmed and dark it waits to be picked up
    if (w->glass == GLASS_FULL && !(w->wanted && !dark(w))) return 0;
    return dark(w) ? MOTION_DARK_MS : MOTION_MS;
}

uint32_t tag_every(const Watch *w) { return w->listening || dark(w) ? 0 : TAG_REST_MS; }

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

bool link_wait(const Link *link, uint32_t limit_ms, uint32_t step_ms)
{
    if (link->ready()) return true;
    link->ask();
    for (uint32_t start = link->now(); !link->ready(); link->pause(step_ms))
        if (link->stop() || link->now() - start >= limit_ms) return false;
    return true;
}

void card_asked(CardAway *c, bool there, uint32_t now_ms)
{
    if (there) *c = (CardAway){.had = true, .since = now_ms};
}

bool card_to_wait(CardAway *c, bool there, uint32_t limit_ms, uint32_t now_ms)
{
    if (c->had && (there || now_ms - c->since >= limit_ms)) c->had = false;
    return c->had;
}

void card_wait(CardAway *c, bool (*there)(void), const Link *link, uint32_t limit_ms, uint32_t step_ms)
{
    while (card_to_wait(c, there(), limit_ms, link->now())) link->pause(step_ms);
}
