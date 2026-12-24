// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define SLOTS(a) a, sizeof a / sizeof a[0]

// The screen is 410 x 502 with 114 px corners; the title has y < 76.

static const Slot TV_SLOTS[] = {
    {"power",    "Power",         14,  84, 122,  68, K_NONE,   false},
    {"input",    "Input",        144,  84, 122,  68, K_NONE,   false},
    {"mute",     "Mute",         274,  84, 122,  68, K_NONE,   false},
    {"back",     "Back",          80, 166,  78,  88, K_NONE,   false},
    {"up",       "Up",           166, 166,  78,  88, K_UP,     true},
    {"home",     "Home",         252, 166,  78,  88, K_NONE,   false},
    {"left",     "Left",          80, 264,  78,  88, K_LEFT,   true},
    {"ok",       "OK",           166, 264,  78,  88, K_ACTION, false},
    {"right",    "Right",        252, 264,  78,  88, K_RIGHT,  true},
    {"menu",     "Menu",          80, 362,  78,  88, K_NONE,   false},
    {"down",     "Down",         166, 362,  78,  88, K_DOWN,   true},
    {"vol_up",   "Volume up",     10, 166,  60, 128, K_NONE,   true},
    {"vol_down", "Volume down",   10, 302,  60, 128, K_NONE,   true},
    {"ch_up",    "Channel up",   340, 166,  60, 128, K_NONE,   true},
    {"ch_down",  "Channel down", 340, 302,  60, 128, K_NONE,   true},
};

// Volume above and below, bass to the sides, as on the D-pad.
static const Slot SOUNDBAR_SLOTS[] = {
    {"power",     "Power",        14,  84,  89,  68, K_ACTION, false},
    {"input",     "Input",       111,  84,  89,  68, K_NONE,   false},
    {"mute",      "Mute",        208,  84,  89,  68, K_NONE,   false},
    {"vol_up",    "Volume up",    60, 166, 290,  96, K_UP,     true},
    {"vol_down",  "Volume down",  60, 370, 290,  96, K_DOWN,   true},
    {"bass_up",   "Bass up",     274, 270, 122,  92, K_RIGHT,  true},
    {"bass_down", "Bass down",    14, 270, 122,  92, K_LEFT,   true},
    {"play",      "Play/Pause",  144, 270, 122,  92, K_NONE,   false},
};

// Power under the left of the screen, speed up and down on the right.
static const Slot FAN_SLOTS[] = {
    {"power",      "Power",       14, 252, 186, 184, K_ACTION, false},
    {"speed_up",   "Speed up",   210, 252, 186,  88, K_UP,     true},
    {"speed_down", "Speed down", 210, 348, 186,  88, K_DOWN,   true},
    {"speed_1",    "Speed 1",     14, 160, 122,  84, K_NONE,   false},
    {"speed_2",    "Speed 2",    144, 160, 122,  84, K_NONE,   false},
    {"speed_3",    "Speed 3",    274, 160, 122,  84, K_NONE,   false},
    {"swing",      "Swing",       14,  84, 122,  68, K_NONE,   false},
    {"timer",      "Timer",      144,  84, 122,  68, K_NONE,   false},
};

static const Slot LIGHTS_SLOTS[] = {
    {"on",       "On",        14,  84, 186, 100, K_ACTION, false},
    {"off",      "Off",      210,  84, 186, 100, K_NONE,   false},
    {"brighter", "Brighter",  60, 196, 290,  84, K_UP,     true},
    {"dimmer",   "Dimmer",    60, 380, 290,  84, K_DOWN,   true},
    {"warmer",   "Warmer",    14, 288, 122,  84, K_LEFT,   true},
    {"cooler",   "Cooler",   274, 288, 122,  84, K_RIGHT,  true},
};

const Layout LAYOUTS[KIND_COUNT] = {
    [TV]       = {"tv",       "TV",       SLOTS(TV_SLOTS)},
    [SOUNDBAR] = {"soundbar", "Soundbar", SLOTS(SOUNDBAR_SLOTS)},
    [FAN]      = {"fan",      "Fan",      SLOTS(FAN_SLOTS)},
    [LIGHTS]   = {"lights",   "Lights",   SLOTS(LIGHTS_SLOTS)},
    [OTHER]    = {"other",    "Other",    NULL, 0},
};

#define MORE(x, y, w, h) {"more", "More", x, y, w, h, K_NONE, false}

const Slot LAYOUT_MORE[KIND_COUNT] = {
    [TV]       = MORE(252, 362,  78, 88),
    [SOUNDBAR] = MORE(305,  84,  89, 68),
    [FAN]      = MORE(274,  84, 122, 68),
    [LIGHTS]   = MORE(144, 288, 122, 84),
    [OTHER]    = MORE(0, 0, 0, 0),
};

Button *remote_button(Remote *r, const char *id)
{
    for (int i = 0; i < r->count; i++)
        if (!strcmp(r->buttons[i].id, id)) return &r->buttons[i];
    return NULL;
}

bool remote_set(Remote *r, const char *id, const Signal *s, int count)
{
    if (count < 1 || count > 2 || strlen(id) >= sizeof r->buttons[0].id) return false;
    Button *b = remote_button(r, id);
    if (!b) {
        if (r->count >= BUTTONS_MAX) return false;
        b = &r->buttons[r->count++];
        strcpy(b->id, id);
    }
    b->count = (uint8_t)count;
    b->next = 0;
    for (int i = 0; i < count; i++) b->signal[i] = s[i];
    return true;
}

bool remote_remove(Remote *r, const char *id)
{
    Button *b = remote_button(r, id);
    if (!b) return false;
    r->count--;
    memmove(b, b + 1, (size_t)(&r->buttons[r->count] - b) * sizeof *b);
    return true;
}

const Signal *button_next(Button *b)
{
    const Signal *s = &b->signal[b->next];
    if (b->count == 2) b->next ^= 1;
    return s;
}

typedef struct { char *out; size_t cap, len; bool full; } Writer;

__attribute__((format(printf, 2, 3)))
static void put(Writer *w, const char *format, ...)
{
    if (w->full) return;
    va_list args;
    va_start(args, format);
    int n = vsnprintf(w->out + w->len, w->cap - w->len, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= w->cap - w->len) w->full = true;
    else w->len += (size_t)n;
}

size_t remote_format(const Remote *r, char *out, size_t cap)
{
    Writer w = {out, cap, 0, false};
    put(&w, "remote-dot 1\nkind %s\nname %s\norder %lu\nsends %d\n",
        LAYOUTS[r->kind].id, r->name, (unsigned long)r->order, r->sends);
    for (int i = 0; i < r->count; i++) {
        const Button *b = &r->buttons[i];
        put(&w, "button %s\n", b->id);
        for (int j = 0; j < b->count; j++) {
            put(&w, "raw");
            for (int k = 0; k < b->signal[j].n; k++) put(&w, " %u", (unsigned)b->signal[j].us[k]);
            put(&w, "\n");
        }
    }
    put(&w, "end\n");
    return w.full ? 0 : w.len;
}

// Some bytes of the file text; not NUL-terminated.
typedef struct { const char *p; size_t len; } Span;

// Takes the next line, without its newline. false if no newline is left.
static bool next_line(Span *text, Span *line)
{
    const char *end = text->len ? memchr(text->p, '\n', text->len) : NULL;
    if (!end) return false;
    *line = (Span){text->p, (size_t)(end - text->p)};
    text->p = end + 1;
    text->len -= line->len + 1;
    return true;
}

static bool skip(Span *line, const char *prefix)
{
    size_t n = strlen(prefix);
    if (line->len < n || memcmp(line->p, prefix, n)) return false;
    line->p += n;
    line->len -= n;
    return true;
}

static bool is(Span line, const char *word) { return skip(&line, word) && !line.len; }

// The next line must start with key; value gets the rest.
static bool field(Span *text, const char *key, Span *value)
{
    return next_line(text, value) && skip(value, key);
}

// Takes a decimal number no larger than max from the front of line.
static bool number(Span *line, uint32_t max, uint32_t *out)
{
    uint32_t value = 0;
    size_t i = 0;
    for (; i < line->len && line->p[i] >= '0' && line->p[i] <= '9'; i++) {
        uint32_t digit = (uint32_t)(line->p[i] - '0');
        if (value > (max - digit) / 10) return false;
        value = value * 10 + digit;
    }
    if (!i) return false;
    line->p += i;
    line->len -= i;
    *out = value;
    return true;
}

// 1 to 24 bytes of printable ASCII
static bool is_label(Span s)
{
    if (!s.len || s.len >= LABEL_MAX) return false;
    for (size_t i = 0; i < s.len; i++)
        if (s.p[i] < 0x20 || s.p[i] > 0x7E) return false;
    return true;
}

static bool parse_header(Remote *r, Span *text)
{
    Span value;
    if (!next_line(text, &value) || !is(value, "remote-dot 1")) return false;

    if (!field(text, "kind ", &value)) return false;
    int kind = 0;
    while (kind < KIND_COUNT && !is(value, LAYOUTS[kind].id)) kind++;
    if (kind == KIND_COUNT) return false;
    r->kind = (Kind)kind;

    if (!field(text, "name ", &value) || !is_label(value)) return false;
    memcpy(r->name, value.p, value.len);

    if (!field(text, "order ", &value) || !number(&value, UINT32_MAX, &r->order) || value.len) return false;

    uint32_t sends;
    if (!field(text, "sends ", &value) || !number(&value, 3, &sends) || value.len) return false;
    if (sends != 1 && sends != 3) return false;
    r->sends = (uint8_t)sends;
    return true;
}

// Adds an empty button for a line's id, if it is one this kind of remote can have.
static Button *parse_button(Remote *r, Span id)
{
    Span name = id;
    bool known = skip(&name, "x:") && is_label(name);
    for (int i = 0; !known && i < LAYOUTS[r->kind].count; i++) known = is(id, LAYOUTS[r->kind].slots[i].id);
    if (!known || r->count >= BUTTONS_MAX) return NULL;

    Button *b = &r->buttons[r->count];
    memcpy(b->id, id.p, id.len);   // fits, and the zeroed button terminates it
    if (remote_button(r, b->id)) return NULL;
    r->count++;
    return b;
}

// " 9000 4500 560": each duration after a single space
static bool parse_raw(Signal *s, Span line)
{
    while (line.len) {
        uint32_t us;
        if (s->n >= SIGNAL_MAX || !skip(&line, " ") || !number(&line, UINT16_MAX, &us) || !us) return false;
        s->us[s->n++] = (uint16_t)us;
    }
    return s->n > 0;
}

static bool parse(Remote *r, Span text)
{
    if (!parse_header(r, &text)) return false;
    Button *b = NULL;
    Span line;
    while (next_line(&text, &line)) {
        if (skip(&line, "raw")) {
            if (!b || b->count >= 2 || !parse_raw(&b->signal[b->count], line)) return false;
            b->count++;
            continue;
        }
        if (b && !b->count) return false;
        if (is(line, "end")) return !text.len;
        if (!skip(&line, "button ") || !(b = parse_button(r, line))) return false;
    }
    return false;
}

bool remote_parse(Remote *r, const char *text, size_t len)
{
    memset(r, 0, sizeof *r);
    if (parse(r, (Span){text, len})) return true;
    memset(r, 0, sizeof *r);
    return false;
}
