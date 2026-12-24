// SPDX-License-Identifier: GPL-3.0-or-later
// The colours of the app. A theme changes these and nothing else.
#pragma once

#include <stdint.h>

#define SKIN_COUNT 10   // the first five are dark, the rest light

typedef struct {
    const char *name;
    uint32_t bg, text, muted;                    // the glass and what is written on it
    uint32_t key, quiet;                         // an ordinary key, and one used less
    uint32_t tint, tint_text;                    // the keys used most, and taught ones
    uint32_t accent;                             // the lit key, the one thing to do, focus and notices
    uint32_t second;                             // the other choice of a question, a dark or pale red
    uint32_t blue, red, mark_text;               // the buttons that match the two physical ones
    uint32_t blue_pushed, red_pushed, mark_pushed_text;
    uint32_t green, yellow;                      // the dots of buttons named after coloured keys
} Skin;                                          // pressed, a key takes the text's colour and writes in the glass's

extern const Skin SKINS[SKIN_COUNT];
extern const Skin *skin;     // the one in use
void skin_use(int index);    // out of range: the first
