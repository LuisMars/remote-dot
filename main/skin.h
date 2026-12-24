// SPDX-License-Identifier: GPL-3.0-or-later
// The colours of the app. A skin changes these and nothing else.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SKIN_COUNT 5

typedef struct {
    const char *name;
    uint32_t bg, text, muted;                    // the glass and what is written on it
    uint32_t key, key_text, key_muted;           // an occasional key: with a rim
    uint32_t rim;
    uint32_t solid, solid_text, solid_muted;     // rockers and taught keys: the ones used most
    uint32_t action, action_text;                // the one thing to do, and messages
    uint32_t pushed, pushed_text;                // any of those while pressed
    uint32_t blue, red, mark_text;               // the buttons that match the two physical ones
    uint32_t blue_pushed, red_pushed, mark_pushed_text;
    uint32_t notice, key_notice;                 // a warning or the focus ring, on the glass and on a key
    uint32_t green, yellow;                      // the dots of buttons named after coloured keys
    bool outlined;                               // solid and action keys need the rim to be seen
} Skin;

extern const Skin SKINS[SKIN_COUNT];
extern const Skin *skin;     // the one in use
void skin_use(int index);    // out of range: the first
