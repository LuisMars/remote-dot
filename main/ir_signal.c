// SPDX-License-Identifier: GPL-3.0-or-later
#include "ir_signal.h"

#include <stdlib.h>
#include <string.h>

#define MATCH_PERCENT 25
#define MATCH_US 150
#define QUIET_MS 300
#define MIN_DURATIONS 11   // 6 symbols without the trailing space
#define MISREAD_PERCENT 10

bool signal_set(Signal *out, const uint16_t *us, uint32_t n)
{
    if (n == 0 || n > SIGNAL_MAX) return false;
    if (n % 2 == 0) n--;   // an even count ends in a space
    out->n = n;
    memcpy(out->us, us, n * sizeof us[0]);
    return true;
}

uint32_t signal_length_us(const Signal *s)
{
    uint32_t total = 0;
    for (int i = 0; i < s->n; i++) total += s->us[i];
    return total;
}

bool signal_match(const Signal *a, const Signal *b)
{
    if (a->n != b->n) return false;
    for (int i = 0; i < a->n; i++) {
        int longer = a->us[i] > b->us[i] ? a->us[i] : b->us[i];
        int allowed = longer * MATCH_PERCENT / 100;
        if (allowed < MATCH_US) allowed = MATCH_US;
        if (abs(a->us[i] - b->us[i]) > allowed) return false;
    }
    return true;
}

void learner_start(Learner *l, bool single)
{
    memset(l, 0, sizeof *l);
    l->state = LEARN_FIRST;
    l->single = single;
}

// The third press matched heard[match]. Keep the other one too unless it looks like a misread.
static void keep_matching(Learner *l, int match)
{
    uint32_t good = signal_length_us(&l->heard[match]);
    uint32_t other = signal_length_us(&l->heard[1 - match]);
    uint32_t difference = other > good ? other - good : good - other;
    if (difference * 100 > good * MISREAD_PERCENT) {
        l->heard[0] = l->heard[match];
        l->count = 1;
    }
}

LearnState learner_feed(Learner *l, const uint16_t *us, uint32_t n, uint32_t now_ms)
{
    bool same_press = l->seen && now_ms - l->last_ms < QUIET_MS;
    l->seen = true;
    l->last_ms = now_ms;
    if (same_press || l->state == LEARN_SAVED) return l->state;

    if (n >= SIGNAL_MAX) {   // a full buffer may be cut off
        l->count = 0;
        return l->state = LEARN_TOO_LONG;
    }
    Signal s;
    if (!signal_set(&s, us, n) || s.n < MIN_DURATIONS) return l->state;

    if (l->count < 2) {
        bool matched = l->count == 1 && signal_match(&s, &l->heard[0]);
        if (!matched) l->heard[l->count++] = s;
        if (matched || l->single) return l->state = LEARN_SAVED;
        return l->state = l->count == 1 ? LEARN_AGAIN : LEARN_THIRD;
    }
    for (int i = 0; i < 2; i++) {
        if (signal_match(&s, &l->heard[i])) {
            keep_matching(l, i);
            return l->state = LEARN_SAVED;
        }
    }
    l->count = 0;
    return l->state = LEARN_UNCLEAR;
}
