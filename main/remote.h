// SPDX-License-Identifier: GPL-3.0-or-later
// A saved remote, its text file, and where its learned buttons go on screen.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "ir_signal.h"

typedef enum { TV, SOUNDBAR, FAN, LIGHTS, OTHER, KIND_COUNT } Kind;

#define REMOTES_MAX 16
#define BUTTONS_MAX 48
#define LABEL_MAX 25   // bytes, NUL included
#define TAGS_MAX 4
#define TAG_MAX  32    // bytes of a tag's ID, NUL included, as KODE_TAG_ID_MAX
#define TAG_GONE_MS 2000   // away this long, a tag counts again

typedef enum { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_ACTION, K_BACK, K_NONE } Key;   // back is red, action is blue

// A slot id, or "x:" and the name the user gave it. count is 1 or 2; next is not saved. A copied button
// keeps how the remote it came from sent it (sends 1 or 3; 0: as its own remote does) and whether holding
// it repeats, which matters for a named one: a slot says that itself.
typedef struct { char id[LABEL_MAX + 2]; uint8_t count, next, sends; bool repeats; Signal signal[2]; } Button;
// About 100 KB: keep it static or on the heap.
typedef struct { char file[9]; Kind kind; char name[LABEL_MAX]; uint32_t order; uint8_t sends;
    bool flip_mute;                // laid face down it sends Mute, and again turned back
    char tags[TAGS_MAX][TAG_MAX];   // "" when free
    // the button each of the Dot's six sends, by Key; "" for what it does without a choice
    char keys[K_NONE][LABEL_MAX + 2];
    int count; Button buttons[BUTTONS_MAX]; } Remote;

// on_keys: a physical key sends it, so a remote's screen does not draw it.
typedef struct { const char *id, *label; bool repeats, on_keys; } Slot;
typedef struct { const char *id, *name; const Slot *slots; int count; } Layout;
extern const Layout LAYOUTS[KIND_COUNT];

#define PLACED_MAX 16
#define PLACED_RADIUS 28   // the buttons are drawn with corners at least this round
typedef struct { const Slot *slot; int16_t x, y, w, h; } Placed;     // x, y: top left; slot NULL: the More button
// More is on every page when there are two, and on the last when named buttons follow it.
int layout_pages(const Remote *r);                                   // pages of standard slots: 0, 1 or 2
int layout_place(const Remote *r, int page, Placed out[PLACED_MAX]); // that page; More last, when anything else is there
// The same two with the on_keys slots too, for teaching them.
int layout_pages_all(const Remote *r);
int layout_place_all(const Remote *r, int page, Placed out[PLACED_MAX]);
const char *layout_key(const Remote *r, Key key);                    // the button id a physical key sends, or NULL

Button *remote_button(Remote *r, const char *id);                    // NULL when not learned
static inline int remote_index(const Remote *r, const char *id)     // its place among r's buttons, or -1
{
    const Button *b = remote_button((Remote *)r, id);
    return b ? (int)(b - r->buttons) : -1;
}
// Adds or replaces. false when full, or when id is too long or count is not 1 or 2.
bool remote_set(Remote *r, const char *id, const Signal *s, int count);
bool remote_remove(Remote *r, const char *id);
int button_sends(const Remote *r, const Button *b);                  // how often a press of it goes out
// What a button is called: its slot's label, or the name the user gave it.
const char *button_label(Kind kind, const char *id);
// Copies from->buttons[at] into r as id, replacing what had it. false when r is full or id is not one r
// can have.
bool remote_copy(Remote *r, const char *id, const Remote *from, int at);
// Whether another named button than own (an id) has the name, or a button of r's kind has it from the start.
bool remote_name_taken(const Remote *r, const char *name, const char *own);
// A free name for a copy of from->buttons[at]: its label, else "<remote> <label>", cut to fit, else
// with a number.
void copy_name(const Remote *r, const Remote *from, int at, char out[LABEL_MAX]);
// The named buttons a pair counts as one among: the index of each one's first, in order. Returns how many.
int named_units(const Remote *r, int unit[BUTTONS_MAX]);
// Puts the named button id, and its other half with it, at that place among them. false when it is not one,
// or there is no such place.
bool remote_move(Remote *r, const char *id, int place);

// Two names that differ only in "up" and "down", "+" and "-" or "brighter" and "dimmer" are a pair's.
typedef enum { Q_NONE, Q_VOLUME, Q_CHANNEL, Q_BASS, Q_SPEED, Q_LIGHT, Q_OTHER } Quantity;
// What the name is half of a pair of, Q_NONE when it cannot be; stem: the rest of the name.
Quantity pair_stem(const char *name, char stem[LABEL_MAX]);
// The other half of the pair of r->buttons[at], or -1; *up: whether at is the + one. Named buttons pair with
// named ones, slots with slots.
int button_pair(const Remote *r, int at, bool *up);
// Free names for copies of both halves of a pair, alike: their labels, else both behind the remote's name,
// else with a number. remote_named: behind the name at once.
void copy_pair_names(const Remote *r, const Remote *from, int at, int other, bool remote_named, char a[LABEL_MAX],
                     char b[LABEL_MAX]);
// Has key send the button id; "" gives it back its usual meaning. false when r has no such button.
bool remote_key(Remote *r, Key key, const char *id);
// What a new mix starts with: its arrows, OK and Back, else the first volume pair on Up and Down and the
// first channel pair on Left and Right.
void mix_keys(Remote *r);
bool remote_rename(Remote *r, const char *id, const char *to);   // of a named button; its keys follow

// A cell of the page of named buttons, two to a row: a button, or -1 for the one that adds. A pair takes
// two above each other; an arrow, OK or Back that a key sends is not there.
typedef struct { int8_t at, row, col; } GridCell;
int grid_cells(const Remote *r, GridCell out[BUTTONS_MAX + 1]);   // in reading order

const Signal *button_next(Button *b);                                // alternates when count is 2
// An NFC tag's ID as "04:A2:3B:91": 4, 7 or 10 bytes. A 4-byte one that starts 08 is random, and not valid.
bool tag_valid(const char *tag);
bool remote_link(Remote *r, const char *tag);     // false when full or not valid
bool remote_unlink(Remote *r, const char *tag);   // false when it was not linked
bool remote_linked(const Remote *r, const char *tag);

// What a scan for tags has seen. Zero to start.
typedef struct { char id[TAG_MAX]; uint32_t seen_ms, looked_ms; uint8_t misses; } TagSeen;
// One look of the scan, which found tag, or "" for none. true when the tag has just come near.
bool tag_look(TagSeen *s, const char *tag, uint32_t now_ms);
// Writes NUL-terminated text and returns its length without the NUL; 0 if it does not fit.
size_t remote_format(const Remote *r, char *out, size_t cap);
// false for anything damaged, leaving r cleared. r->file is cleared too: set it afterwards.
bool remote_parse(Remote *r, const char *text, size_t len);
