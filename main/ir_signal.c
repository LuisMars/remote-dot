// SPDX-License-Identifier: GPL-3.0-or-later
#include "ir_signal.h"

#include <stdlib.h>
#include <string.h>

#define MATCH_PERCENT 25
#define MATCH_US 150
#define QUIET_MS 300
#define MIN_DURATIONS 11   // 6 symbols without the trailing space
#define MISREAD_PERCENT 10
#define PART_US 6000        // a longer space separates the copies in one capture
#define NEC_DURATIONS 67    // header, 32 bits, stop mark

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

static bool near(int a, int b)
{
    int longer = a > b ? a : b;
    int allowed = longer * MATCH_PERCENT / 100;
    if (allowed < MATCH_US) allowed = MATCH_US;
    return abs(a - b) <= allowed;
}

static bool all_near(const uint16_t *a, const uint16_t *b, int n)
{
    for (int i = 0; i < n; i++)
        if (!near(a[i], b[i])) return false;
    return true;
}

bool signal_match(const Signal *a, const Signal *b)
{
    return a->n == b->n && all_near(a->us, b->us, a->n);
}

bool signal_is_tail(const Signal *part, const Signal *whole)
{
    int from = whole->n - part->n;
    if (part->n < 3 || from <= 0 || from % 2) return false;   // it begins on a later mark
    return (part->us[0] < whole->us[from] || near(part->us[0], whole->us[from])) &&
           all_near(part->us + 1, whole->us + from + 1, part->n - 1);
}

// Two or more copies of one code, split at long spaces.
static bool repeats(const Signal *s)
{
    int first = 0, parts = 0;
    for (int start = 0; start < s->n; parts++) {
        int end = start + 1;   // spaces are at odd indexes
        while (end < s->n && s->us[end] <= PART_US) end += 2;
        int length = (end < s->n ? end : s->n) - start;
        if (parts == 0) first = length;
        if (length < MIN_DURATIONS || length != first || !all_near(s->us, s->us + start, length)) return false;
        start = end + 1;
    }
    return parts >= 2;
}

// A whole NEC frame whose fourth byte is the inverse of the third.
static bool nec_checked(const Signal *s)
{
    if (s->n != NEC_DURATIONS || !near(s->us[0], 9000) || !near(s->us[1], 4500) || !near(s->us[66], 560))
        return false;
    uint32_t bits = 0;
    for (int i = 0; i < 32; i++) {
        uint16_t mark = s->us[2 + 2 * i], space = s->us[3 + 2 * i];
        if (!near(mark, 560) || (!near(space, 560) && !near(space, 1690))) return false;
        bits |= (uint32_t)near(space, 1690) << i;
    }
    return (uint8_t)(bits >> 16 ^ bits >> 24) == 0xFF;
}

bool signal_self_checked(const Signal *s)
{
    return repeats(s) || nec_checked(s);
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
        bool proven = l->count == 1 && !matched && signal_self_checked(&s);   // first press only
        if (matched || l->single || proven) return l->state = LEARN_SAVED;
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
