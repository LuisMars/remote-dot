// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ir_signal.h"
#include "remote.h"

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

#define HEAD "remote-dot 1\nkind tv\nname Living room\norder 3\nsends 1\n"
#define VOL "button vol_up\nraw 9000 4500 560\n"

static Remote made, got;   // too big to keep on the stack

// Parse from a buffer of exactly len bytes, so the sanitizer sees any read past it.
static bool parses(const char *text, size_t len)
{
    char *copy = malloc(len ? len : 1);
    assert(copy);
    memcpy(copy, text, len);
    bool ok = remote_parse(&got, copy, len);
    free(copy);
    // a rejected file leaves nothing behind that looks like a remote
    if (!ok) assert(!got.name[0] && !got.sends && !got.count);
    return ok;
}

static bool text_ok(const char *text) { return parses(text, strlen(text)); }

static bool same_signal(const Signal *a, const Signal *b)
{
    return a->n == b->n && !memcmp(a->us, b->us, a->n * sizeof a->us[0]);
}

// head, then n copies of unit separated by sep, then tail
static const char *repeated(const char *head, const char *unit, const char *sep, int n, const char *tail)
{
    static char text[16384];
    size_t len = (size_t)snprintf(text, sizeof text, "%s", head);
    for (int i = 0; i < n; i++)
        len += (size_t)snprintf(text + len, sizeof text - len, "%s%s", i ? sep : "", unit);
    snprintf(text + len, sizeof text - len, "%s", tail);
    return text;
}

static void test_files(void)
{
    static char text[4096];
    Signal two[2] = {{3, {9000, 4500, 560}}, {3, {9000, 4500, 1690}}};
    made = (Remote){.kind = TV, .name = "Living room", .order = 3, .sends = 1};
    assert(remote_set(&made, "vol_up", two, 1));
    assert(remote_set(&made, "x:Netflix", two, 2));

    const char *want = HEAD VOL "button x:Netflix\nraw 9000 4500 560\nraw 9000 4500 1690\nend\n";
    size_t len = remote_format(&made, text, sizeof text);
    assert(len == strlen(want) && !strcmp(text, want));
    assert(remote_format(&made, text, len + 1) == len);
    for (size_t cap = 0; cap <= len; cap++) {
        char *small = malloc(cap ? cap : 1);
        assert(small && !remote_format(&made, small, cap));
        free(small);
    }

    assert(parses(want, len));
    assert(got.kind == TV && !strcmp(got.name, "Living room") && got.order == 3 && got.sends == 1);
    assert(!got.file[0] && got.count == 2);
    for (int i = 0; i < 2; i++) {
        Button *a = &made.buttons[i], *b = &got.buttons[i];
        assert(!strcmp(a->id, b->id) && a->count == b->count && b->next == 0);
        for (int j = 0; j < a->count; j++) assert(same_signal(&a->signal[j], &b->signal[j]));
    }

    for (size_t n = 0; n < len; n++) assert(!parses(want, n));
    assert(!text_ok(HEAD VOL "end\nx"));
    assert(!text_ok(HEAD VOL "end\n\n"));
    assert(!parses(HEAD VOL "end\n", sizeof(HEAD VOL "end\n")));   // one trailing NUL
}

static void test_damaged(void)
{
    assert(text_ok(HEAD "end\n") && text_ok(HEAD VOL "end\n"));
#define FILE_WITH(version, kind, name, order, sends) \
    "remote-dot " version "\nkind " kind "\nname " name "\norder " order "\nsends " sends "\nend\n"
    assert(text_ok(FILE_WITH("1", "other", "abcdefghijklmnopqrstuvwx", "4294967295", "3")));
    assert(got.kind == OTHER && got.order == UINT32_MAX && got.sends == 3 && strlen(got.name) == 24);
    assert(!text_ok(FILE_WITH("2", "tv", "TV", "0", "1")));
    assert(!text_ok(FILE_WITH("1", "ac", "TV", "0", "1")));
    assert(!text_ok(FILE_WITH("1", "t", "TV", "0", "1")));
    assert(!text_ok(FILE_WITH("1", "tvx", "TV", "0", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "abcdefghijklmnopqrstuvwxy", "0", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "", "0", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "a\tb", "0", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "a\x7f", "0", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "caf\xc3\xa9", "0", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "TV", "4294967296", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "TV", "99999999999999999999", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "TV", "", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "TV", "-1", "1")));
    assert(!text_ok(FILE_WITH("1", "tv", "TV", "0", "2")));
    assert(!text_ok(FILE_WITH("1", "tv", "TV", "0", "13")));

    // durations
    assert(text_ok(HEAD "button ok\nraw 1 65535\nend\n"));
    assert(!text_ok(HEAD "button ok\nraw 0\nend\n"));
    assert(!text_ok(HEAD "button ok\nraw 65536\nend\n"));
    assert(!text_ok(HEAD "button ok\nraw 4294967297\nend\n"));
    assert(!text_ok(HEAD "button ok\nraw \nend\n"));
    assert(!text_ok(HEAD "button ok\nraw 560 \nend\n"));
    assert(!text_ok(HEAD "button ok\nraw  560\nend\n"));
    assert(!text_ok(HEAD "button ok\nraw 560  560\nend\n"));
    assert(!text_ok(HEAD "button ok\nraw 560,560\nend\n"));
    assert(!text_ok(HEAD "button ok\nraw -560\nend\n"));
    assert(text_ok(repeated(HEAD "button ok\nraw ", "560", " ", 512, "\nend\n")));
    assert(got.buttons[0].signal[0].n == 512);
    assert(!text_ok(repeated(HEAD "button ok\nraw ", "560", " ", 513, "\nend\n")));

    // buttons
    assert(!text_ok(HEAD VOL VOL "end\n"));
    assert(text_ok(HEAD "button ok\nraw 1\nraw 2\nend\n"));
    assert(!text_ok(HEAD "button ok\nraw 1\nraw 2\nraw 3\nend\n"));
    assert(!text_ok(HEAD "button ok\nend\n"));
    assert(!text_ok(HEAD "button ok\n" VOL "end\n"));
    assert(!text_ok(HEAD "raw 1\nend\n"));
    assert(!text_ok(HEAD "button nope\nraw 1\nend\n"));
    assert(!text_ok(HEAD "button more\nraw 1\nend\n"));
    assert(!text_ok(HEAD "button swing\nraw 1\nend\n"));   // a fan slot, not a TV one
    assert(!text_ok(HEAD "button \nraw 1\nend\n"));
    assert(!text_ok(HEAD "button x:\nraw 1\nend\n"));
    assert(!text_ok(HEAD "button x:a\tb\nraw 1\nend\n"));
    assert(text_ok(HEAD "button x:abcdefghijklmnopqrstuvwx\nraw 1\nend\n"));
    assert(!text_ok(HEAD "button x:abcdefghijklmnopqrstuvwxy\nraw 1\nend\n"));
    assert(!text_ok("remote-dot 1\nkind other\nname O\norder 0\nsends 1\n" VOL "end\n"));

    for (int n = 48; n <= 49; n++) {
        static char text[4096];
        size_t len = (size_t)snprintf(text, sizeof text, "%s", HEAD);
        for (int i = 0; i < n; i++)
            len += (size_t)snprintf(text + len, sizeof text - len, "button x:%d\nraw 1\n", i);
        snprintf(text + len, sizeof text - len, "end\n");
        assert(text_ok(text) == (n == 48));
    }
}

static void test_hostile(void)
{
    // embedded NULs
#define BYTES(s) parses(s, sizeof(s) - 1)
    assert(!BYTES("remote-dot 1\nkind tv\0\nname TV\norder 0\nsends 1\nend\n"));
    assert(!BYTES("remote-dot 1\nkind tv\nname T\0V\norder 0\nsends 1\nend\n"));
    assert(!BYTES(HEAD "button ok\0\nraw 1\nend\n"));
    assert(!BYTES(HEAD "button x:a\0b\nraw 1\nend\n"));
    assert(!BYTES(HEAD "button ok\nraw 1\0\nend\n"));
    assert(!BYTES(HEAD "end\0"));

    // very long lines
    static char longline[200000];
    const char *starts[] = {"", "remote-dot 1\nkind ", "remote-dot 1\nkind tv\nname ",
                            "remote-dot 1\nkind tv\nname a\norder ", HEAD "button x:",
                            HEAD "button ok\nraw ", HEAD "button ok\nraw 1"};
    for (size_t i = 0; i < sizeof starts / sizeof *starts; i++) {
        size_t n = strlen(starts[i]);
        memcpy(longline, starts[i], n);
        memset(longline + n, '1', sizeof longline - n);
        assert(!parses(longline, sizeof longline));
    }

    // random damage to a valid file: whatever is accepted must be in range
    static const char good[] = HEAD VOL "button x:N\nraw 1 2\nraw 3\nend\n";
    uint32_t seed = 1;
    for (int round = 0; round < 3000; round++) {
        char text[sizeof good];
        memcpy(text, good, sizeof good);
        for (int i = 0; i < 1 + round % 3; i++) {
            seed = seed * 1103515245u + 12345u;
            text[(seed >> 8) % (sizeof good - 1)] = (char)(seed >> 16);
        }
        if (!parses(text, sizeof good - 1)) continue;
        assert(got.count <= BUTTONS_MAX && (got.sends == 1 || got.sends == 3) && got.name[0]);
        for (int i = 0; i < got.count; i++) assert(got.buttons[i].count == 1 || got.buttons[i].count == 2);
    }
}

static void test_buttons(void)
{
    Signal s[2] = {{1, {100}}, {1, {200}}}, other = {1, {300}};
    made = (Remote){.kind = OTHER, .name = "O", .sends = 1};
    assert(!remote_button(&made, "x:1"));
    for (int i = 0; i < BUTTONS_MAX; i++) {
        char id[8];
        snprintf(id, sizeof id, "x:%d", i);
        assert(remote_set(&made, id, s, 2));
    }
    assert(!remote_set(&made, "x:new", s, 1) && made.count == BUTTONS_MAX);

    Button *b = remote_button(&made, "x:7");
    assert(b && same_signal(button_next(b), &s[0]));
    assert(same_signal(button_next(b), &s[1]) && same_signal(button_next(b), &s[0]));

    // replacing works when full, and starts again from the first signal
    assert(remote_set(&made, "x:7", &other, 1) && made.count == BUTTONS_MAX);
    assert(remote_button(&made, "x:7") == b);
    for (int i = 0; i < 3; i++) assert(same_signal(button_next(b), &other));

    assert(remote_remove(&made, "x:7") && made.count == BUTTONS_MAX - 1);
    assert(!remote_button(&made, "x:7") && !remote_remove(&made, "x:7"));
    assert(!strcmp(made.buttons[6].id, "x:6") && !strcmp(made.buttons[7].id, "x:8"));

    // nothing that would not fit a button is stored
    assert(!remote_set(&made, "x:abcdefghijklmnopqrstuvwxy", s, 1));
    assert(!remote_set(&made, "x:a", s, 0) && !remote_set(&made, "x:a", s, 3));
    assert(made.count == BUTTONS_MAX - 1);
}

// On the 410 x 502 screen and inside the arcs of its 114 px corners.
static bool in_glass(int x, int y)
{
    if (x < 0 || x > 410 || y < 0 || y > 502) return false;
    int dx = x < 114 ? 114 - x : x > 296 ? x - 296 : 0;
    int dy = y < 114 ? 114 - y : y > 388 ? y - 388 : 0;
    return !dx || !dy || dx * dx + dy * dy <= 114 * 114;
}

static void check_slot(const Slot *s)
{
    assert(s->w >= 56 && s->h >= 48 && s->y >= 76);
    assert(in_glass(s->x, s->y) && in_glass(s->x + s->w, s->y));
    assert(in_glass(s->x, s->y + s->h) && in_glass(s->x + s->w, s->y + s->h));
}

static bool apart(const Slot *a, const Slot *b)
{
    return a->x + a->w <= b->x || b->x + b->w <= a->x || a->y + a->h <= b->y || b->y + b->h <= a->y;
}

static void test_layouts(void)
{
    // ids, with * for the ones that repeat while held
    static const char *const slots[KIND_COUNT] = {
        "power input mute back up* home left* ok right* menu down* vol_up* vol_down* ch_up* ch_down* ",
        "power input mute vol_up* vol_down* bass_up* bass_down* play ",
        "power speed_up* speed_down* speed_1 speed_2 speed_3 swing timer ",
        "on off brighter* dimmer* warmer* cooler* ",
        "",
    };
    // slot ids for up, down, left, right, action
    static const char *const keys[KIND_COUNT][5] = {
        {"up", "down", "left", "right", "ok"},
        {"vol_up", "vol_down", "bass_down", "bass_up", "power"},
        {"speed_up", "speed_down", NULL, NULL, "power"},
        {"brighter", "dimmer", "warmer", "cooler", "on"},
    };
    static const char *const ids[KIND_COUNT] = {"tv", "soundbar", "fan", "lights", "other"};
    for (int k = 0; k < KIND_COUNT; k++) {
        const Layout *l = &LAYOUTS[k];
        const Slot *more = &LAYOUT_MORE[k];
        assert(!strcmp(l->id, ids[k]) && l->name[0]);
        char seen[256] = "";
        size_t len = 0;
        for (int i = 0; i < l->count; i++) {
            const Slot *s = &l->slots[i];
            len += (size_t)snprintf(seen + len, sizeof seen - len, "%s%s ", s->id, s->repeats ? "*" : "");
            assert(strlen(s->label) > 0 && strlen(s->label) < LABEL_MAX);
            check_slot(s);
            for (int j = 0; j < i; j++) assert(apart(s, &l->slots[j]));
            if (more->w) assert(apart(s, more));
            const char *want = NULL;
            for (int key = 0; key < 5; key++)
                if (keys[k][key] && !strcmp(keys[k][key], s->id)) want = s->id;
            assert(want ? s->key <= K_ACTION && !strcmp(keys[k][s->key], s->id) : s->key == K_NONE);
        }
        assert(!strcmp(seen, slots[k]));
        if (k == OTHER) assert(!l->slots && !l->count && !more->w);
        else check_slot(more);
    }
}

int main(void)
{
    test_signals();
    test_learning();
    test_files();
    test_damaged();
    test_hostile();
    test_buttons();
    test_layouts();
    puts("logic ok");
    return 0;
}
