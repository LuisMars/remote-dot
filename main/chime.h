// SPDX-License-Identifier: GPL-3.0-or-later
// Short soft chimes: a cue's notes in one buffer, so that nothing starts, stops or overlaps hard.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define CHIME_RATE  48000
#define CHIME_NOTES 4
#define CHIME_STEP  (CHIME_RATE / 11)       // from one note's start to the next, about 90 ms
#define CHIME_RING  (CHIME_RATE * 26 / 100) // how long a note rings
#define CHIME_MAX   ((CHIME_NOTES - 1) * CHIME_STEP + CHIME_RING)
#define CHIME_PEAK  7000                    // of 32767: the notes that ring together stay under it

// Renders notes, in Hz and ended by 0, into out, which holds CHIME_MAX samples. Returns how many it filled.
size_t chime_render(const uint16_t *notes, int16_t *out);
