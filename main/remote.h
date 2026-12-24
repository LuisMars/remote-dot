// SPDX-License-Identifier: GPL-3.0-or-later
// A saved remote, its text file, and where each device type puts its buttons.
#pragma once

#include <stddef.h>

#include "ir_signal.h"

typedef enum { TV, SOUNDBAR, FAN, LIGHTS, OTHER, KIND_COUNT } Kind;   // AC is added in Task 9

#define REMOTES_MAX 16
#define BUTTONS_MAX 48
#define LABEL_MAX 25   // bytes, NUL included

// A slot id, or "x:" and the name the user gave it. count is 1 or 2; next is not saved.
typedef struct { char id[LABEL_MAX + 2]; uint8_t count, next; Signal signal[2]; } Button;
// About 100 KB: keep it static or on the heap.
typedef struct { char file[9]; Kind kind; char name[LABEL_MAX]; uint32_t order; uint8_t sends; int count; Button buttons[BUTTONS_MAX]; } Remote;

typedef enum { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_ACTION, K_BACK, K_NONE } Key;
typedef struct { const char *id, *label; int16_t x, y, w, h; Key key; bool repeats; } Slot;  // x, y: top left
typedef struct { const char *id, *name; const Slot *slots; int count; } Layout;
extern const Layout LAYOUTS[KIND_COUNT];
extern const Slot LAYOUT_MORE[KIND_COUNT];   // opens the extra named buttons; zero width for OTHER

Button *remote_button(Remote *r, const char *id);                    // NULL when not learned
// Adds or replaces. false when full, or when id is too long or count is not 1 or 2.
bool remote_set(Remote *r, const char *id, const Signal *s, int count);
bool remote_remove(Remote *r, const char *id);
const Signal *button_next(Button *b);                                // alternates when count is 2
// Writes NUL-terminated text and returns its length without the NUL; 0 if it does not fit.
size_t remote_format(const Remote *r, char *out, size_t cap);
// false for anything damaged, leaving r cleared. r->file is cleared too: set it afterwards.
bool remote_parse(Remote *r, const char *text, size_t len);
