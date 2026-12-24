// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "kui_multitap.h"

typedef enum { DK_TEXT, DK_INTEGER, DK_DECIMAL, DK_SIGNED_DECIMAL, DK_URL, DK_SEARCH,
               DK_MESSAGE } dk_mode;
typedef enum { DK_LEFT, DK_RIGHT, DK_UP, DK_DOWN, DK_ACCEPT, DK_BACK } dk_button;
typedef enum { DK_IDLE, DK_REDRAW, DK_SUBMIT, DK_CANCEL } dk_result;

// A validated, borrowed UTF-8 word list. Keep the bytes immutable while in use.
typedef struct {
    const char *data;
    size_t offsets[65];
    bool ranked; // DK2 packs use the first two keypad digits as a bucket.
} dk_dictionary;
bool dk_dictionary_open(dk_dictionary *out, const void *data, size_t length);

#define DK_LISTS 4
#define DK_SUGGESTIONS 3
#define DK_WORD_BYTES 40

typedef struct {
    dk_mode mode;
    const char *title, *hint, *submit;
    const char *shortcuts[4]; // Null slots use punctuation. Up to eight printable ASCII bytes each.
    bool qwerty, lowercase;
    // Optional, highest priority first. Only DK_TEXT and DK_SEARCH use these.
    const dk_dictionary *lists[DK_LISTS];
    // Optional 2-9 digit matching on the keypad. Next pages through matches.
    bool one_tap;
} dk_config;

typedef enum { DK_TITLE, DK_CAPTION, DK_VALUE, DK_ERROR, DK_TIMER,
               DK_KEY, DK_PRIMARY, DK_NUMBER_KEY, DK_COMPACT, DK_MODIFIER,
               DK_EXIT, DK_ERASE, DK_SWITCH, DK_SUFFIX, DK_SUGGESTION } dk_role;
typedef struct {
    dk_role role;
    int x, y, width, height; // Center and dimensions in 410 x 502 display pixels.
    int font;
    const char *label; // Valid during the paint call. Empty for DK_TIMER.
    bool focused, pending;
} dk_item;
typedef void (*dk_paint)(void *context, const dk_item *item);

#define DK_MAX_KEYS (38 + DK_SUGGESTIONS)
// Caller-owned storage. Treat the fields as private.
typedef struct {
    dk_config config;
    char *value;
    size_t capacity, cursor;
    uint32_t press_ms, revision;
    bool symbols, endings;
    uint8_t layer, cycle;
    int count, focus, column_x, pending;
    size_t word_start, skip;
    char suggestions[DK_SUGGESTIONS][DK_WORD_BYTES];
    struct dk_cap {
        int16_t x, y, width;
        uint8_t row, action, digit;
        const char *label;
    } caps[DK_MAX_KEYS];
} dot_keyboard;

// Opens an empty field. Keep buffer and config strings alive until editing ends.
// Capacity includes the terminating NUL. The caller validates on DK_SUBMIT.
bool dk_open(dot_keyboard *kb, const dk_config *config, char *buffer, size_t capacity);
bool dk_is_qwerty(const dot_keyboard *kb);
dk_result dk_press(dot_keyboard *kb, dk_button button, uint32_t now_ms);
dk_result dk_tap(dot_keyboard *kb, int x, int y, uint32_t now_ms);
// True when the timeout indicator needs repainting, including its final removal.
bool dk_tick(dot_keyboard *kb, uint32_t now_ms);
void dk_draw(dot_keyboard *kb, uint32_t now_ms, const char *error, dk_paint paint, void *context);

// A retained renderer can reuse key widgets until this changes within an edit.
uint32_t dk_layout_revision(const dot_keyboard *kb);

// DK_URL, DK_SEARCH and DK_MESSAGE support host-rendered fields. Moving the cursor commits
// the pending letter. Positions count Unicode characters, clamped to the field.
size_t dk_cursor(const dot_keyboard *kb);
void dk_set_cursor(dot_keyboard *kb, size_t position);
// Open the digits and punctuation layer of DK_MESSAGE, e.g. for phone numbers.
dk_result dk_show_symbols(dot_keyboard *kb);
bool dk_suffix_focused(const dot_keyboard *kb);
dk_result dk_show_endings(dot_keyboard *kb);
// Zero-based grid selection, or -1 while closed. Drag from the initial index.
int dk_ending_index(const dot_keyboard *kb);
dk_result dk_drag_endings(dot_keyboard *kb, int start, int columns, int rows);
