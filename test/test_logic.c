// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stdio.h>

#include "ir_signal.h"

#define feed(X, t) learner_feed(&l, (X).us, (X).n, (t))

// Leader, address, command and its inverse, stop mark: 67 durations.
static Signal nec(uint8_t cmd)
{
    Signal s = {67, {9000, 4500}};
    uint32_t bits = 0x00FFu | (uint32_t)cmd << 16 | (uint32_t)(uint8_t)~cmd << 24;
    for (int i = 0; i < 32; i++) {
        s.us[2 + 2 * i] = 560;
        s.us[3 + 2 * i] = (bits >> i & 1) ? 1690 : 560;
    }
    s.us[66] = 560;
    return s;
}

// A toggle bit: one address bit and its neighbour trade places, so the total length stays.
static Signal toggled(Signal s)
{
    uint16_t space = s.us[17];
    s.us[17] = s.us[19];
    s.us[19] = space;
    return s;
}

static void test_signals(void)
{
    Signal s;
    // matching: larger of 25% and 150 us
    assert(signal_match(&(Signal){3,{560,560,560}}, &(Signal){3,{700,420,560}}));
    assert(!signal_match(&(Signal){3,{560,560,560}}, &(Signal){3,{560,1690,560}}));
    assert(!signal_match(&(Signal){3,{560,560,560}}, &(Signal){1,{560}}));
    assert(signal_match(&(Signal){1,{2000}}, &(Signal){1,{2500}}));
    assert(signal_match(&(Signal){1,{2500}}, &(Signal){1,{2000}}));
    assert(!signal_match(&(Signal){1,{2000}}, &(Signal){1,{2700}}));
    // below 600 us the 150 us floor applies
    assert(signal_match(&(Signal){1,{300}}, &(Signal){1,{450}}));
    assert(!signal_match(&(Signal){1,{300}}, &(Signal){1,{451}}));
    // trailing space dropped
    assert(signal_set(&s, (uint16_t[]){560,560,560,40000}, 4) && s.n == 3);
    assert(signal_length_us(&s) == 1680);
    assert(signal_set(&s, (uint16_t[]){560,560,560}, 3) && s.n == 3);
    assert(!signal_set(&s, (uint16_t[]){560}, 0));
    uint16_t over[SIGNAL_MAX + 1] = {0};
    assert(!signal_set(&s, over, SIGNAL_MAX + 1));
}

static void test_learning(void)
{
    Learner l;
    Signal A = nec(0x10), B = toggled(A), C = nec(0x5A);
    Signal CUT = A;
    CUT.n = 41;
    assert(!signal_match(&A, &B) && !signal_match(&A, &C) && !signal_match(&B, &C));
    assert(signal_length_us(&A) == signal_length_us(&B));

    // two equal presses save one signal, and later frames change nothing
    learner_start(&l, false);
    assert(feed(A, 0) == LEARN_AGAIN);
    assert(feed(A, 1000) == LEARN_SAVED && l.count == 1);
    assert(feed(B, 2000) == LEARN_SAVED && l.count == 1 && signal_match(&l.heard[0], &A));

    // held button: frames under 300 ms apart are one press, measured from the last frame
    learner_start(&l, false);
    assert(feed(A, 0) == LEARN_AGAIN && feed(A, 110) == LEARN_AGAIN);
    assert(feed(A, 220) == LEARN_AGAIN && feed(A, 330) == LEARN_AGAIN);
    assert(feed(A, 1000) == LEARN_SAVED);

    // toggle bit: A B A saves both, in the order first heard
    learner_start(&l, false);
    assert(feed(A, 0) == LEARN_AGAIN && feed(B, 1000) == LEARN_THIRD);
    assert(feed(A, 2000) == LEARN_SAVED && l.count == 2);
    assert(signal_match(&l.heard[0], &A) && signal_match(&l.heard[1], &B));
    learner_start(&l, false);
    assert(feed(A, 0) == LEARN_AGAIN && feed(B, 1000) == LEARN_THIRD);
    assert(feed(B, 2000) == LEARN_SAVED && l.count == 2);
    assert(signal_match(&l.heard[0], &A) && signal_match(&l.heard[1], &B));

    // misread: total length differs by more than 10%, so only the matching signal is kept
    learner_start(&l, false);
    assert(feed(A, 0) == LEARN_AGAIN && feed(CUT, 1000) == LEARN_THIRD);
    assert(feed(A, 2000) == LEARN_SAVED && l.count == 1 && signal_match(&l.heard[0], &A));
    learner_start(&l, false);
    assert(feed(CUT, 0) == LEARN_AGAIN && feed(A, 1000) == LEARN_THIRD);
    assert(feed(A, 2000) == LEARN_SAVED && l.count == 1 && signal_match(&l.heard[0], &A));

    // the limit is 10% of the matching signal: 11000 us here, so 1100 us
    Signal BASE = {11, {1000,1000,1000,1000,1000,1000,1000,1000,1000,1000,1000}};
    Signal UNDER = BASE, OVER = BASE;
    UNDER.us[0] = 2099;
    OVER.us[0] = 2101;
    learner_start(&l, false);
    assert(feed(BASE, 0) == LEARN_AGAIN && feed(UNDER, 1000) == LEARN_THIRD);
    assert(feed(BASE, 2000) == LEARN_SAVED && l.count == 2);
    learner_start(&l, false);
    assert(feed(BASE, 0) == LEARN_AGAIN && feed(OVER, 1000) == LEARN_THIRD);
    assert(feed(BASE, 2000) == LEARN_SAVED && l.count == 1);

    // nothing matches: unclear, and the next press starts over
    learner_start(&l, false);
    assert(feed(A, 0) == LEARN_AGAIN && feed(B, 1000) == LEARN_THIRD && feed(C, 2000) == LEARN_UNCLEAR);
    assert(feed(A, 2100) == LEARN_UNCLEAR);
    assert(feed(A, 3000) == LEARN_AGAIN);
    assert(feed(A, 4000) == LEARN_SAVED && l.count == 1);

    // under 6 symbols (12 durations) ignored; 512 durations refused; single needs one press
    uint16_t SHORT[3] = {9000, 2250, 560};
    uint16_t FULL[SIGNAL_MAX];
    for (int i = 0; i < SIGNAL_MAX; i++) FULL[i] = 560;
    learner_start(&l, false);
    assert(learner_feed(&l, SHORT, 3, 0) == LEARN_FIRST);
    learner_start(&l, false);
    assert(learner_feed(&l, FULL, 10, 0) == LEARN_FIRST);
    assert(learner_feed(&l, FULL, 12, 1000) == LEARN_AGAIN);
    learner_start(&l, false);
    assert(learner_feed(&l, FULL, 512, 0) == LEARN_TOO_LONG);
    assert(feed(A, 1000) == LEARN_AGAIN);
    assert(learner_feed(&l, FULL, 512, 2000) == LEARN_TOO_LONG);
    assert(feed(A, 3000) == LEARN_AGAIN);
    learner_start(&l, true);
    assert(feed(A, 0) == LEARN_SAVED && l.count == 1);
    learner_start(&l, false);
    assert(learner_feed(&l, FULL, 511, 0) == LEARN_AGAIN && l.heard[0].n == 511);

    // an ignored short frame still restarts the quiet time
    learner_start(&l, false);
    assert(feed(A, 0) == LEARN_AGAIN);
    assert(learner_feed(&l, SHORT, 3, 250) == LEARN_AGAIN);
    assert(feed(A, 500) == LEARN_AGAIN);
    assert(feed(A, 800) == LEARN_SAVED);

    // the millisecond clock wraps
    learner_start(&l, false);
    assert(feed(A, UINT32_MAX - 50) == LEARN_AGAIN);
    assert(feed(A, 100) == LEARN_AGAIN);
    assert(feed(A, 400) == LEARN_SAVED);
    learner_start(&l, false);
    assert(feed(A, UINT32_MAX - 100) == LEARN_AGAIN);
    assert(feed(A, UINT32_MAX - 50) == LEARN_AGAIN);
}

int main(void)
{
    test_signals();
    test_learning();
    puts("logic ok");
    return 0;
}
