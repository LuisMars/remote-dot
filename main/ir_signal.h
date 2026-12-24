// SPDX-License-Identifier: GPL-3.0-or-later
// Captured IR signals and the rules for learning a button.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SIGNAL_MAX 512
typedef struct { uint16_t n; uint16_t us[SIGNAL_MAX]; } Signal;   // mark first, no trailing space

bool signal_set(Signal *out, const uint16_t *us, uint32_t n);     // drops a trailing space; false if n is 0 or > 512
uint32_t signal_length_us(const Signal *s);
bool signal_match(const Signal *a, const Signal *b);
// True when part is what a receiver armed partway through whole would hear: its end, from a later mark on,
// the first duration maybe clipped.
bool signal_is_tail(const Signal *part, const Signal *whole);
// True when one capture proves itself: it repeats the same code, or it is a valid NEC frame.
bool signal_self_checked(const Signal *s);

typedef enum { LEARN_FIRST, LEARN_AGAIN, LEARN_THIRD, LEARN_SAVED, LEARN_UNCLEAR, LEARN_TOO_LONG } LearnState;
typedef struct { LearnState state; bool single, seen; int count; Signal heard[2]; uint32_t last_ms; } Learner;

void learner_start(Learner *l, bool single);                      // single: one capture is enough (AC)
// On LEARN_SAVED, heard[0..count) holds one or two signals.
LearnState learner_feed(Learner *l, const uint16_t *us, uint32_t n, uint32_t now_ms);
