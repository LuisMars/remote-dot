// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ir_signal.h"
#include "motion.h"
#include "pace.h"
#include "kode.h"
#include "remote.h"
#include "rest.h"
#include "chime.h"
#include "store.h"

// fake_kode.c
void fake_reset(void);
void fake_card(bool in);
void fake_fail(int n, bool forever);
int fake_calls(void);
void fake_unreadable(const char *path);
void fake_bad_table(bool on);
void fake_card_short(bool on);
void fake_oom(bool on);
void fake_full(bool on);
void fake_no_move(bool on);
void fake_real(const char *path, char *out, size_t cap);

#define feed(X, t) learner_feed(&l, (X).us, (X).n, (t))

// Leader, 32 bits least significant first, stop mark: 67 durations.
static Signal pulses(uint32_t bits)
{
    Signal s = {67, {9000, 4500}};
    for (int i = 0; i < 32; i++) {
        s.us[2 + 2 * i] = 560;
        s.us[3 + 2 * i] = (bits >> i & 1) ? 1690 : 560;
    }
    s.us[66] = 560;
    return s;
}

// Address, command and its inverse: checks itself.
static Signal nec(uint8_t cmd)
{
    return pulses(0x00FFu | (uint32_t)cmd << 16 | (uint32_t)(uint8_t)~cmd << 24);
}

// The same with one bit of the inverse wrong, so one press proves nothing.
static Signal unchecked(uint8_t cmd)
{
    Signal s = nec(cmd);
    s.us[65] = s.us[65] == 560 ? 1690 : 560;
    return s;
}

// One press of a real TV remote's OK button: parts of header, 24 bits and stop mark, 8494 us apart.
static Signal tv_ok(int parts)
{
    Signal s = {0};
    for (int p = 0; p < parts; p++) {
        int jitter = p * 29 % 31 - 15;   // copies differ by up to about 30 us
        if (p) s.us[s.n++] = 8494 + p * 3;
        s.us[s.n++] = 4011 + jitter;
        s.us[s.n++] = 4026 - jitter;
        for (int bit = 23; bit >= 0; bit--) {
            s.us[s.n++] = 515 + jitter;
            s.us[s.n++] = ((0xFF400Bu >> bit & 1) ? 1989 : 992) - jitter;
        }
        s.us[s.n++] = 515 + jitter;
    }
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
    // a capture that began partway: the end of the whole, its first duration maybe clipped
    const Signal whole = {7, {4000, 4000, 500, 1500, 500, 500, 600}};
    assert(signal_is_tail(&(Signal){5, {500, 1500, 500, 500, 600}}, &whole));
    assert(signal_is_tail(&(Signal){5, {90, 1500, 500, 500, 600}}, &whole));
    assert(signal_is_tail(&(Signal){3, {500, 500, 600}}, &whole));
    assert(!signal_is_tail(&(Signal){5, {900, 1500, 500, 500, 600}}, &whole));   // longer is not clipped
    assert(!signal_is_tail(&(Signal){5, {500, 500, 500, 500, 600}}, &whole));
    assert(!signal_is_tail(&(Signal){4, {1500, 500, 500, 600}}, &whole));        // begins on a space
    assert(!signal_is_tail(&(Signal){1, {600}}, &whole));
    assert(!signal_is_tail(&whole, &whole));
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

// One press saves only a signal that proves itself.
static void expect_first(const Signal *s, bool checked)
{
    Learner l;
    assert(signal_self_checked(s) == checked);
    learner_start(&l, false);
    assert(learner_feed(&l, s->us, s->n, 0) == (checked ? LEARN_SAVED : LEARN_AGAIN));
    assert(l.count == 1);
}

static void test_self_checked(void)
{
    // three identical copies, and two
    Signal tv = tv_ok(3), two = tv_ok(2), one = tv_ok(1);
    assert(tv.n == 3 * 51 + 2);
    expect_first(&tv, true);
    expect_first(&two, true);
    expect_first(&one, false);

    // one bit of the second copy differs
    Signal s = tv;
    s.us[52 + 3] = 992;   // the first bit of 0xFF400B is a 1
    expect_first(&s, false);
    // the second copy is cut short
    s = tv;
    memmove(&s.us[52 + 21], &s.us[103], (tv.n - 103) * sizeof s.us[0]);
    s.n -= 103 - (52 + 21);
    expect_first(&s, false);
    // the last copy is cut short
    s = tv;
    s.n -= 2;
    expect_first(&s, false);
    // equal parts need 11 durations each
    Signal small = {19, {500,500,500,500,500,500,500,500,500,8000,500,500,500,500,500,500,500,500,500}};
    expect_first(&small, false);
    small = (Signal){23, {500,500,500,500,500,500,500,500,500,500,500,8000,500,500,500,500,500,500,500,500,500,500,500}};
    expect_first(&small, true);
    small.us[11] = 6000;   // not over 6000, so one part
    expect_first(&small, false);

    // NEC: command and inverse agree
    Signal good = nec(0x10), bad = unchecked(0x10);
    expect_first(&good, true);
    expect_first(&bad, false);
    good = nec(0xA5);
    for (int i = 0; i < good.n; i++) good.us[i] += i % 2 ? -60 : 60;
    expect_first(&good, true);
    for (int i = 0; i < 67; i++) {   // every duration has to fit
        s = nec(0x10);
        s.us[i] = 3000;
        assert(!signal_self_checked(&s));
    }
    s = nec(0x10);
    s.n = 65;
    expect_first(&s, false);
    // a repeat frame in the same capture makes two unequal parts
    s = nec(0x10);
    memcpy(&s.us[67], (uint16_t[]){40000, 9000, 2250, 560}, 4 * sizeof s.us[0]);
    s.n = 71;
    expect_first(&s, false);

    // safe at the edges
    assert(!signal_self_checked(&(Signal){0, {0}}));
    assert(!signal_self_checked(&(Signal){1, {560}}));
    for (int value = 560; value <= 9000; value += 8440) {
        s.n = SIGNAL_MAX;
        for (int i = 0; i < SIGNAL_MAX; i++) s.us[i] = value;
        assert(!signal_self_checked(&s));
    }

    // the first press after an unclear signal counts too; later presses keep their rules
    Learner l;
    Signal A = unchecked(0x10), B = toggled(A), C = unchecked(0x5A);
    learner_start(&l, false);
    assert(feed(A, 0) == LEARN_AGAIN && feed(tv, 1000) == LEARN_THIRD && l.count == 2);
    assert(feed(C, 2000) == LEARN_UNCLEAR);
    assert(feed(tv, 3000) == LEARN_SAVED && l.count == 1 && signal_match(&l.heard[0], &tv));
    learner_start(&l, false);
    assert(feed(A, 0) == LEARN_AGAIN && feed(B, 1000) == LEARN_THIRD && feed(tv, 2000) == LEARN_UNCLEAR);
}

static void test_learning(void)
{
    Learner l;
    Signal A = unchecked(0x10), B = toggled(A), C = unchecked(0x5A);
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

static void test_copy_files(void)
{
    static char text[1024];
    const char *want = HEAD "button vol_up\nsends 3\nraw 9000 4500 560\n"
                       "button x:Volume up\nsends 1 repeat\nraw 9000 4500 1690\n"
                       "button x:Power\nsends 3\nraw 1\nraw 2\nbutton mute\nraw 3\nend\n";
    assert(text_ok(want) && got.count == 4);
    assert(got.buttons[0].sends == 3 && !got.buttons[0].repeats);
    assert(got.buttons[1].sends == 1 && got.buttons[1].repeats);
    assert(got.buttons[2].sends == 3 && got.buttons[2].count == 2 && !got.buttons[3].sends);
    assert(remote_format(&got, text, sizeof text) && !strcmp(text, want));
    for (size_t n = 0; n < strlen(want); n++) assert(!parses(want, n));
    static const char *const bad[] = {"sends 0\n", "sends 2\n", "sends 4\n", "sends \n", "sends\n", "sends 1 \n",
                                      "sends 13\n", "sends 1 repeats\n", "sends 1repeat\n", "sends 1 repeat \n",
                                      "repeat\n", "sends 1\nsends 1\n"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        snprintf(text, sizeof text, "%sbutton ok\n%sraw 1\nend\n", HEAD, bad[i]);
        assert(!text_ok(text));
    }
    assert(!text_ok(HEAD "button ok\nraw 1\nsends 1\nend\n"));
    assert(!text_ok(HEAD "button ok\nsends 1\nend\n"));
    assert(!text_ok(HEAD "sends 1\nbutton ok\nraw 1\nend\n"));
}

static Remote bar, tv, mix;

static void test_copy(void)
{
    Signal two[2] = {nec(1), nec(2)}, other = nec(9);
    bar = (Remote){.kind = SOUNDBAR, .name = "Soundbar", .sends = 3};
    tv = (Remote){.kind = TV, .name = "TV", .sends = 1};
    assert(remote_set(&bar, "vol_up", two, 2) && remote_set(&bar, "power", two, 1));
    assert(remote_set(&bar, "x:Night", two, 1));
    bar.buttons[0].next = 1;

    // into a slot: both signals, the source's count as it is now, from the first signal on
    assert(remote_copy(&tv, "vol_up", &bar, 0));
    Button *b = remote_button(&tv, "vol_up");
    assert(b && b->count == 2 && !b->next && b->sends == 3 && button_sends(&tv, b) == 3);
    assert(same_signal(&b->signal[0], &two[0]) && same_signal(&b->signal[1], &two[1]));
    // as a named one: it repeats as its slot did
    assert(remote_copy(&tv, "x:Volume up", &bar, 0) && remote_button(&tv, "x:Volume up")->repeats);
    assert(remote_copy(&tv, "x:Soundbar power", &bar, 1) && !remote_button(&tv, "x:Soundbar power")->repeats);
    assert(remote_copy(&tv, "x:Night", &bar, 2) && !remote_button(&tv, "x:Night")->repeats);

    // changing and deleting the source leave the copies alone
    bar.sends = 1;
    assert(remote_set(&bar, "vol_up", &other, 1) && remote_remove(&bar, "vol_up") && remote_remove(&bar, "power"));
    b = remote_button(&tv, "vol_up");
    assert(b->count == 2 && same_signal(&b->signal[0], &two[0]) && button_sends(&tv, b) == 3);
    // a copy of a copy is sent and held as the first was
    mix = (Remote){.kind = OTHER, .name = "Mix", .sends = 1};
    assert(remote_copy(&mix, "x:Volume up", &tv, 1));
    assert(mix.buttons[0].sends == 3 && mix.buttons[0].repeats);
    // taught again, it is the remote's own, and a button in a freed place keeps nothing
    assert(remote_set(&tv, "vol_up", &other, 1));
    b = remote_button(&tv, "vol_up");
    assert(!b->sends && !b->repeats && button_sends(&tv, b) == 1);
    tv.sends = 3;
    assert(button_sends(&tv, b) == 3);
    assert(remote_remove(&mix, "x:Volume up") && remote_set(&mix, "x:New", &other, 1));
    assert(!mix.buttons[0].sends && !mix.buttons[0].repeats);

    // ids
    static const char *const bad[] = {"", "x:", "nope", "swing", "x:abcdefghijklmnopqrstuvwxy", "x:a\tb"};
    mix.count = 0;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) assert(!remote_copy(&tv, bad[i], &bar, 0));
    assert(!remote_copy(&mix, "vol_up", &bar, 0) && !mix.count);
    assert(!remote_copy(&mix, "x:a", &bar, -1) && !remote_copy(&mix, "x:a", &bar, bar.count));
    assert(remote_copy(&mix, "x:abcdefghijklmnopqrstuvwx", &bar, 0));
    // full: nothing new, but one that is there is replaced
    mix.count = 0;
    char id[8];
    for (int i = 0; i < BUTTONS_MAX; i++) {
        snprintf(id, sizeof id, "x:%d", i);
        assert(remote_set(&mix, id, &other, 1));
    }
    assert(!remote_copy(&mix, "x:one more", &bar, 0) && mix.count == BUTTONS_MAX);
    assert(remote_copy(&mix, "x:7", &bar, 0) && mix.count == BUTTONS_MAX && mix.buttons[7].sends == 1);
}

static void named_as(const Remote *r, const Remote *from, int at, const char *want)
{
    char out[LABEL_MAX];
    copy_name(r, from, at, out);
    if (strcmp(out, want)) printf("copy_name: '%s', not '%s'\n", out, want);
    assert(!strcmp(out, want));
}

static void test_copy_names(void)
{
    Signal s = nec(1);
    bar = (Remote){.kind = SOUNDBAR, .name = "Soundbar", .sends = 1};
    assert(remote_set(&bar, "power", &s, 1) && remote_set(&bar, "vol_up", &s, 1) && remote_set(&bar, "x:Night", &s, 1));
    mix = (Remote){.kind = OTHER, .name = "Mix", .sends = 1};
    named_as(&mix, &bar, 0, "Power");
    named_as(&mix, &bar, 1, "Volume up");
    named_as(&mix, &bar, 2, "Night");
    assert(remote_set(&mix, "x:POWER", &s, 1));   // whatever the case
    named_as(&mix, &bar, 0, "Soundbar Power");
    assert(remote_set(&mix, "x:soundbar power", &s, 1));
    named_as(&mix, &bar, 0, "Soundbar Power 2");
    assert(remote_set(&mix, "x:Soundbar Power 2", &s, 1));
    named_as(&mix, &bar, 0, "Soundbar Power 3");
    // a name the kind has from the start is taken too
    tv = (Remote){.kind = TV, .name = "TV", .sends = 1};
    named_as(&tv, &bar, 0, "Soundbar Power");
    named_as(&tv, &bar, 2, "Night");

    // 24 characters: the remote's name gives way, not what the button does
    snprintf(bar.name, sizeof bar.name, "abcdefghijklmnopqrstuvwx");
    named_as(&tv, &bar, 0, "abcdefghijklmnopqr Power");
    assert(remote_set(&tv, "x:abcdefghijklmnopqr Power", &s, 1));
    named_as(&tv, &bar, 0, "abcdefghijklmnop Power 2");
    assert(remote_set(&bar, "x:ABCDEFGHIJKLMNOPQRSTUVWX", &s, 1));
    named_as(&mix, &bar, 3, "ABCDEFGHIJKLMNOPQRSTUVWX");
    assert(remote_set(&mix, "x:ABCDEFGHIJKLMNOPQRSTUVWX", &s, 1));
    named_as(&mix, &bar, 3, "ABCDEFGHIJKLMNOPQRSTUV 2");
    // no space at the end of a cut name
    snprintf(bar.name, sizeof bar.name, "Living room and kitchen");
    assert(remote_set(&bar, "x:Ambient light", &s, 1));   // 13: ten are left for the remote
    assert(remote_set(&mix, "x:Ambient light", &s, 1));
    named_as(&mix, &bar, 4, "Living roo Ambient light");
    assert(remote_set(&bar, "x:Ambient lights", &s, 1));   // 14: nine, and the ninth is a space
    snprintf(bar.name, sizeof bar.name, "Old room TV");
    assert(remote_set(&mix, "x:Ambient lights", &s, 1));
    named_as(&mix, &bar, 5, "Old room Ambient lights");
    for (int i = 2; i < 40; i++) {   // every one handed out is free
        char out[LABEL_MAX], id[LABEL_MAX + 2];
        copy_name(&mix, &bar, 0, out);
        assert(strlen(out) < LABEL_MAX && !remote_name_taken(&mix, out, ""));
        snprintf(id, sizeof id, "x:%s", out);
        assert(remote_set(&mix, id, &s, 1));
    }
}

static void order_is(const Remote *r, const char *want)
{
    char got_ids[256] = "";
    for (int i = 0; i < r->count; i++) {
        if (i) strcat(got_ids, " ");
        strcat(got_ids, r->buttons[i].id);
    }
    assert(!strcmp(got_ids, want));
}

static void test_move(void)
{
    Signal s = nec(1);
    tv = (Remote){.kind = TV, .name = "TV", .sends = 1};
    static const char *const ids[] = {"x:a", "power", "x:b", "mute", "x:c"};
    for (int i = 0; i < 5; i++) assert(remote_set(&tv, ids[i], &s, 1));
    assert(remote_move(&tv, "x:c", 0));
    order_is(&tv, "x:c power x:a mute x:b");
    assert(remote_move(&tv, "x:c", 2));
    order_is(&tv, "x:a power x:b mute x:c");
    assert(remote_move(&tv, "x:b", 1));
    order_is(&tv, "x:a power x:b mute x:c");
    assert(remote_move(&tv, "x:a", 1));
    order_is(&tv, "x:b power x:a mute x:c");
    assert(!remote_move(&tv, "x:a", -1) && !remote_move(&tv, "x:a", 3) && !remote_move(&tv, "power", 0) &&
           !remote_move(&tv, "x:z", 0));
    order_is(&tv, "x:b power x:a mute x:c");
}

#define TAG4 "04:A2:3B:91"
#define TAG7 "04:A2:3B:91:5C:12:80"
#define TAG10 "04:A2:3B:91:5C:12:80:01:FF:00"

static void test_tags(void)
{
    assert(tag_valid(TAG4) && tag_valid(TAG7) && tag_valid(TAG10) && tag_valid("08:A2:3B:91:5C:12:80"));
    static const char *const bad[] = {"", "04", "04:A2:3B", "04:A2:3B:91:5C", "04:A2:3B:91:", ":04:A2:3B:91",
                                      "04-A2-3B-91", "04:A2:3B:9", "04:A2:3B:9G", "04:a2:3b:91", "04A23B91",
                                      "08:A2:3B:91", TAG10 ":11", "04:A2:3B:91 "};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) assert(!tag_valid(bad[i]));

    made = (Remote){.kind = TV, .name = "TV", .sends = 1};
    assert(!remote_link(&made, "08:00:00:01") && !remote_linked(&made, "08:00:00:01"));
    static const char *const four[] = {TAG4, TAG7, TAG10, "01:02:03:04"};
    for (int i = 0; i < 4; i++) assert(remote_link(&made, four[i]) && remote_linked(&made, four[i]));
    assert(remote_link(&made, TAG7));   // linked already
    assert(!remote_link(&made, "05:06:07:08"));
    assert(remote_unlink(&made, TAG7) && !remote_linked(&made, TAG7) && !remote_unlink(&made, TAG7));
    assert(remote_linked(&made, TAG10) && !remote_linked(&made, ""));
    assert(remote_link(&made, "05:06:07:08"));
}

static void test_flip_and_tag_files(void)
{
    static char text[1024];
    // a file of the version before: flip off and no tags, and written as it was
    assert(text_ok(HEAD VOL "end\n") && !got.flip_mute && !*got.tags[0]);
    assert(remote_format(&got, text, sizeof text) && !strcmp(text, HEAD VOL "end\n"));

    assert(text_ok(HEAD "flip 0\n" VOL "end\n") && !got.flip_mute);
    assert(remote_format(&got, text, sizeof text) && !strcmp(text, HEAD VOL "end\n"));
    assert(text_ok(HEAD "flip 1\n" VOL "end\n") && got.flip_mute);
    assert(remote_format(&got, text, sizeof text) && !strcmp(text, HEAD "flip 1\n" VOL "end\n"));
    static const char *const flips[] = {"flip 2\n", "flip \n", "flip 01\n", "flip 1 \n", "flip\n", "flip 1\nflip 1\n"};
    for (size_t i = 0; i < sizeof flips / sizeof flips[0]; i++) {
        snprintf(text, sizeof text, "%s%s" VOL "end\n", HEAD, flips[i]);
        assert(!text_ok(text));
    }

    const char *one = HEAD "tag " TAG4 "\n" VOL "end\n";
    assert(text_ok(one) && !got.flip_mute && !strcmp(got.tags[0], TAG4) && !*got.tags[1]);
    assert(remote_format(&got, text, sizeof text) && !strcmp(text, one));
    const char *all = HEAD "flip 1\ntag " TAG4 "\ntag " TAG7 "\ntag " TAG10 "\ntag 01:02:03:04\n" VOL "end\n";
    assert(text_ok(all) && got.flip_mute && !strcmp(got.tags[2], TAG10) && !strcmp(got.tags[3], "01:02:03:04"));
    assert(remote_format(&got, text, sizeof text) && !strcmp(text, all));
    for (size_t n = 0; n < strlen(all); n++) assert(!parses(all, n));

    assert(!text_ok(HEAD "tag 01:02:03:04\ntag 01:02:03:05\ntag 01:02:03:06\ntag 01:02:03:07\ntag 01:02:03:08\nend\n"));
    assert(!text_ok(HEAD "tag " TAG4 "\ntag " TAG4 "\nend\n"));
    assert(!text_ok(HEAD "tag 08:A2:3B:91\nend\n"));
    assert(!text_ok(HEAD "tag 04:A2\nend\n"));
    assert(!text_ok(HEAD "tag \nend\n"));
    assert(!text_ok(HEAD "tag " TAG10 ":11:22:33\nend\n"));
    assert(!text_ok(HEAD "tag " TAG4 "\nflip 1\nend\n"));
    assert(!text_ok(HEAD VOL "tag " TAG4 "\nend\n"));
    assert(!text_ok(HEAD VOL "flip 1\nend\n"));
}

static void test_tag_scan(void)
{
    TagSeen s = {0};
    assert(!tag_look(&s, "", 100));
    assert(tag_look(&s, TAG4, 200));
    // left there, it is one approach, however long the scan was paused
    assert(!tag_look(&s, TAG4, 1400) && !tag_look(&s, TAG4, 60000));
    // gone for less than 2 s is no new approach
    assert(!tag_look(&s, "", 61000) && !tag_look(&s, TAG4, 61999));
    assert(!tag_look(&s, "", 63998) && !tag_look(&s, TAG4, 63999));
    // one empty look never makes it gone, however long it took
    assert(!tag_look(&s, "", 65999) && !tag_look(&s, TAG4, 66000));
    assert(!tag_look(&s, "", 67200) && !tag_look(&s, TAG4, 68400));
    // the screen off for long, no looks at all, and one miss as the reader starts again
    assert(!tag_look(&s, TAG4, 900000) && !tag_look(&s, "", 901200) && !tag_look(&s, TAG4, 902400));
    // two in a row, over 2 s: gone
    assert(!tag_look(&s, "", 903600) && !tag_look(&s, "", 904800) && tag_look(&s, TAG4, 906000));
    assert(!tag_look(&s, "", 907000) && !tag_look(&s, "", 907500) && !tag_look(&s, TAG4, 907600));
    // another tag is new at once
    assert(tag_look(&s, TAG7, 66100) && tag_look(&s, TAG4, 66200));
    // one miss before the screen goes off and one after it wakes are not two in a row
    s = (TagSeen){0};
    assert(tag_look(&s, TAG4, 1000) && !tag_look(&s, "", 2200) && !tag_look(&s, "", 300000));
    assert(!tag_look(&s, TAG4, 301200));
    // the clock wraps
    assert(!tag_look(&s, TAG4, UINT32_MAX - 500) && !tag_look(&s, "", 500) && !tag_look(&s, "", 1000));
    assert(!tag_look(&s, TAG4, 1100));
}

// Samples every 100 ms from *now for ms; returns what was said, which is at most one thing.
static Motion hold(MotionState *m, uint32_t *now, uint32_t ms, float x, float y, float z)
{
    Motion said = MOTION_NONE;
    for (uint32_t t = 0; t < ms; t += 100) {
        *now += 100;
        Motion got_now = motion_feed(m, x, y, z, *now);
        if (got_now) {
            assert(!said);
            said = got_now;
        }
    }
    return said;
}

static void test_motion(void)
{
    MotionState m = {0};
    uint32_t now = 1000;
    // face up and at rest
    assert(!hold(&m, &now, 2000, 0, 0, 1) && !m.face_down);
    // 500 ms face down, and no less
    assert(!motion_feed(&m, 0, 0, -1, now += 100));
    assert(!motion_feed(&m, 0, 0, -1, now + 490));
    assert(motion_feed(&m, 0, 0, -1, now += 500) == MOTION_FACE_DOWN && m.face_down);
    assert(!hold(&m, &now, 2000, 0, 0, -1));
    // back: over -0.3 g for 300 ms
    assert(!hold(&m, &now, 2000, 0, .95f, -.31f));
    assert(!motion_feed(&m, 0, .95f, -.29f, now += 100));
    assert(!motion_feed(&m, 0, .95f, -.29f, now + 290));
    assert(motion_feed(&m, 0, .95f, -.29f, now += 300) == MOTION_FACE_UP && !m.face_down);

    // just not enough of the face, or of one g
    static const struct { float x, z; bool down; } poses[] = {
        {.6f, -.79f, false}, {.58f, -.81f, true}, {0, -1.16f, false}, {0, -1.14f, true},
        {0, -.84f, false}, {0, -.86f, true}, {0, 1, false},
    };
    for (size_t i = 0; i < sizeof poses / sizeof poses[0]; i++) {
        m = (MotionState){0};
        hold(&m, &now, 1000, 0, 0, 1);
        hold(&m, &now, 1000, poses[i].x, 0, poses[i].z);
        assert(m.face_down == poses[i].down);
    }

    // a shake, a knock and a slow turn lay it on no face
    m = (MotionState){0};
    hold(&m, &now, 1000, 0, 0, 1);
    for (int i = 0; i < 40; i++) {
        Motion said = motion_feed(&m, 0, 0, i / 3 % 2 ? -1 : 1, now += 100);
        assert(said != MOTION_FACE_DOWN);
    }
    m = (MotionState){0};
    hold(&m, &now, 1000, 0, 0, 1);
    assert(hold(&m, &now, 400, 0, 0, -1) != MOTION_FACE_DOWN && hold(&m, &now, 1000, 0, 0, 1) != MOTION_FACE_DOWN);
    m = (MotionState){0};
    for (int deg = 0; deg <= 360; deg += 6) {   // 60 degrees a second: under -0.8 g for under a second...
        float z = (float)cos(deg * 3.14159265 / 180), y = (float)sin(deg * 3.14159265 / 180);
        if (deg < 144 || deg > 216) assert(motion_feed(&m, 0, y, z, now += 100) != MOTION_FACE_DOWN);
        else motion_feed(&m, 0, y, z, now += 20);   // ...and passing straight through the bottom
    }
    assert(!m.face_down);

    // starting face down says nothing, and neither does staying there
    m = (MotionState){0};
    assert(!hold(&m, &now, 5000, 0, 0, -1) && m.face_down);

    // picked up: a change of more than .15 g, in two samples in a row, after 3 s of stillness
    m = (MotionState){0};
    assert(!motion_feed(&m, 0, 0, 1, now));
    assert(!motion_feed(&m, .14f, 0, 1, now += 4000) && !motion_feed(&m, .14f, 0, 1, now += 100));
    m = (MotionState){0};
    assert(!motion_feed(&m, 0, 0, 1, now));
    assert(!motion_feed(&m, .16f, 0, 1, now += 4000));
    assert(motion_feed(&m, .16f, 0, 1, now += 100) == MOTION_PICKED_UP);
    // only once: it has to rest again
    assert(!motion_feed(&m, .5f, 0, 1, now += 100) && !motion_feed(&m, .5f, 0, 1, now += 100));
    assert(!motion_feed(&m, .1f, 0, 1, now += 100) && !motion_feed(&m, .1f, 0, 1, now += 100));
    assert(!motion_feed(&m, .1f, 0, 1, now += 3000));
    assert(!motion_feed(&m, .5f, 0, 1, now += 100) && motion_feed(&m, .5f, 0, 1, now += 100) == MOTION_PICKED_UP);
    // one knock is not a hand
    m = (MotionState){0};
    hold(&m, &now, 4000, 0, 0, 1);
    assert(!motion_feed(&m, .6f, 0, 1.4f, now += 100) && !hold(&m, &now, 1000, 0, 0, 1));
    assert(!motion_feed(&m, .6f, 0, 1.4f, now += 100) && !hold(&m, &now, 4000, 0, 0, 1));
    // nor is a creep on a cushion: half a g over 25 s
    m = (MotionState){0};
    hold(&m, &now, 4000, 0, 0, 1);
    for (int i = 1; i <= 250; i++) assert(!motion_feed(&m, .002f * i, 0, 1, now += 100));
    // while a lift, a quick change, still counts
    hold(&m, &now, 4000, .5f, 0, 1);
    assert(hold(&m, &now, 300, .5f, .4f, .8f) == MOTION_PICKED_UP);
    // the millisecond clock wraps
    m = (MotionState){0};
    now = UINT32_MAX - 200;
    assert(!hold(&m, &now, 100, 0, 0, 1) && hold(&m, &now, 800, 0, 0, -1) == MOTION_FACE_DOWN);
}

static void test_rest(void)
{
    Rest r = {0};
    assert(rest_step(&r, false, false, 14999) == GLASS_FULL);
    assert(rest_step(&r, false, false, 15000) == GLASS_DIM);
    assert(rest_step(&r, false, false, 59999) == GLASS_DIM);
    assert(rest_step(&r, false, false, 60000) == GLASS_OFF);
    assert(rest_step(&r, false, false, 9000000) == GLASS_OFF);

    // a key on a dark screen goes on, and wakes it dimmed; the next one brightens it
    assert(rest_use(&r, USE_KEY, 100000) && r.glass == GLASS_DIM);
    assert(rest_step(&r, false, false, 100000) == GLASS_DIM);
    assert(rest_use(&r, USE_KEY, 100500) && r.glass == GLASS_FULL);
    // left alone after one key, it goes dark again in a minute
    rest_step(&r, false, false, 200000);
    rest_use(&r, USE_KEY, 200000);
    assert(rest_step(&r, false, false, 259999) == GLASS_DIM && rest_step(&r, false, false, 260000) == GLASS_OFF);

    // a touch on a dark screen only wakes it, all the while the finger stays
    assert(!rest_use(&r, USE_TOUCH, 300000) && r.glass == GLASS_FULL);
    assert(!rest_use(&r, USE_TOUCH, 300100) && !rest_use(&r, USE_TOUCH, 302000));
    assert(!rest_lift(&r, 302100));
    assert(rest_use(&r, USE_TOUCH, 302200) && rest_lift(&r, 302300));

    // on a dimmed one it works as usual
    assert(rest_step(&r, false, false, 302300 + 15000) == GLASS_DIM);
    assert(rest_use(&r, USE_TOUCH, 320000) && r.glass == GLASS_FULL);
    assert(rest_lift(&r, 320100));

    // the count starts again when the finger leaves
    assert(rest_use(&r, USE_TOUCH, 400000) && rest_lift(&r, 420000));
    assert(rest_step(&r, false, false, 434999) == GLASS_FULL);

    // picking it up and a tag wake it fully
    for (Use use = USE_MOVE; use <= USE_TAG; use++) {
        assert(rest_step(&r, false, false, r.used_ms + 60000) == GLASS_OFF);
        assert(rest_use(&r, use, r.used_ms + 70000) && r.glass == GLASS_FULL);
    }

    // woken by motion alone and left: dark again after 15 s
    r = (Rest){.glass = GLASS_OFF};
    assert(rest_use(&r, USE_MOVE, 1000000) && r.glass == GLASS_FULL);
    assert(rest_step(&r, false, false, 1014999) == GLASS_FULL && rest_step(&r, false, false, 1015000) == GLASS_OFF);
    // used after all: the usual times
    rest_use(&r, USE_MOVE, 1100000);
    assert(rest_use(&r, USE_KEY, 1101000));
    assert(rest_step(&r, false, false, 1116000) == GLASS_DIM && rest_step(&r, false, false, 1160999) == GLASS_DIM);
    // moved while lit: nothing changes
    rest_use(&r, USE_TOUCH, 1200000), rest_lift(&r, 1200000);
    rest_use(&r, USE_MOVE, 1200100);
    assert(rest_step(&r, false, false, 1215100) == GLASS_DIM);

    rest_use(&r, USE_KEY, 1300000);

    // busy, as while volume is held for two minutes, it never dims
    uint32_t now = r.used_ms;
    for (int i = 0; i < 1200; i++) assert(rest_step(&r, true, false, now += 100) == GLASS_FULL);
    assert(rest_step(&r, false, false, now + 14999) == GLASS_FULL && rest_step(&r, false, false, now + 15000) == GLASS_DIM);
    // and work does not brighten a screen
    assert(rest_step(&r, true, false, now + 20000) == GLASS_DIM);

    // teaching dims late, and never turns off
    r = (Rest){0};
    assert(rest_step(&r, false, true, 59999) == GLASS_FULL);
    assert(rest_step(&r, false, true, 60000) == GLASS_DIM);
    assert(rest_step(&r, false, true, 900000) == GLASS_DIM);

    // the millisecond clock wraps
    r = (Rest){0};
    rest_use(&r, USE_MOVE, UINT32_MAX - 1000);
    assert(rest_step(&r, false, false, 13998) == GLASS_FULL);
    assert(rest_step(&r, false, false, 13999) == GLASS_DIM);
    assert(rest_step(&r, false, false, 59000) == GLASS_OFF);
}

static void test_motion_pause(void)
{
    MotionState m = {0};
    uint32_t now = 1000;
    hold(&m, &now, 1000, 0, 0, 1);
    assert(hold(&m, &now, 1000, 0, 0, -1) == MOTION_FACE_DOWN);
    // turned back while nothing was read
    motion_pause(&m);
    assert(m.face_down && hold(&m, &now, 1000, 0, 0, 1) == MOTION_FACE_UP);
    // laid on its face while nothing was read: how it is found is no event
    motion_pause(&m);
    assert(!hold(&m, &now, 2000, 0, 0, -1) && m.face_down);
}

static void test_pace(void)
{
    const Watch on = {.glass = GLASS_FULL};
    Watch w = on;
    // on a lit screen nothing reads the accelerometer unless it is wanted
    assert(!motion_every(&w));
    w.wanted = true;
    assert(motion_every(&w) == MOTION_MS);
    w.parked = true;
    assert(!motion_every(&w));
    // dimmed and dark it waits to be picked up, for ten minutes
    w = (Watch){.glass = GLASS_DIM, .idle_ms = DIM_AFTER_MS};
    assert(motion_every(&w) == MOTION_MS);
    w.glass = GLASS_OFF;
    assert(motion_every(&w) == MOTION_DARK_MS);
    w.idle_ms = SLEEP_AFTER_MS - 1;
    assert(motion_every(&w) == MOTION_DARK_MS);
    // and nothing keeps it going after that, muted or not
    w.idle_ms = SLEEP_AFTER_MS, w.wanted = true;
    assert(!motion_every(&w));
    w.glass = GLASS_DIM;
    assert(!motion_every(&w));

    w = on;
    assert(tag_every(&w) == TAG_REST_MS);
    w.listening = true;
    assert(!tag_every(&w));
    // no tags are looked for with the screen off
    w = (Watch){.glass = GLASS_OFF, .idle_ms = OFF_AFTER_MS};
    assert(!tag_every(&w));
    w = (Watch){.glass = GLASS_FULL, .parked = true};
    assert(!tag_every(&w));

    // one request out at a time, a rest after each, and none without the hardware
    Pace p = {0};
    assert(!pace_due(&p, 0, 5000) && !pace_due(&p, 100, 99) && pace_due(&p, 100, 100));
    pace_asked(&p, false, 100);   // refused: after the same wait again
    assert(!pace_due(&p, 100, 199) && pace_due(&p, 100, 200));
    pace_asked(&p, true, 200);
    assert(!pace_due(&p, 100, 100000));
    pace_answered(&p, false, 450);
    assert(!pace_due(&p, 100, 549) && pace_due(&p, 100, 550));
    pace_asked(&p, true, UINT32_MAX - 10);
    pace_answered(&p, false, UINT32_MAX - 10);
    assert(!pace_due(&p, 100, 88) && pace_due(&p, 100, 89));
    pace_asked(&p, true, 89);
    pace_answered(&p, true, 90);
    assert(!pace_due(&p, 100, 100000));
}

// What the saver did, in order.
static char did[256];
static bool refuse;
static void note(const char *what, int value) { snprintf(did + strlen(did), sizeof did - strlen(did), "%s%d ", what, value); }
static bool fake_sleep(bool off) { note("sleep", off); return !refuse; }
static bool fake_brightness(uint8_t pct) { note("bright", pct); return !refuse; }
static void fake_dark(void) { note("dark", 0); }
static void fake_ui_key(int key, bool pressed) { note(pressed ? "press" : "release", key); }
static bool remote_shown = true;
static bool fake_sends(int key) { (void)key; return remote_shown; }
static const Panel FAKE = {fake_sleep, fake_brightness, fake_dark, fake_ui_key, fake_sends};

static bool said(const char *want)
{
    bool same = !strcmp(did, want);
    if (!same) printf("did '%s', not '%s'\n", did, want);
    *did = 0;
    return same;
}

static void test_saver(void)
{
    Saver s;
    refuse = false;
    saver_start(&s, &FAKE, 80, 1000);
    saver_step(&s, false, false, 1100);
    assert(said(""));
    saver_step(&s, false, false, 1000 + DIM_AFTER_MS);
    assert(said("bright16 "));
    saver_step(&s, false, false, 1000 + OFF_AFTER_MS);
    assert(said("sleep1 dark0 "));
    saver_step(&s, false, false, 2000 + OFF_AFTER_MS);
    assert(said(""));

    // a button goes to the UI first, and then the screen wakes, dimmed
    saver_key(&s, 4, true, 100000);
    assert(said("press4 sleep0 "));
    saver_key(&s, 4, false, 100100);
    assert(said("release4 "));
    // the next brightens to the level KodeOS has
    saver_key(&s, 4, true, 101000);
    assert(said("press4 bright80 "));
    // and held it counts as busy
    for (uint32_t t = 101000; t < 300000; t += 1000) saver_step(&s, false, false, t);
    assert(said(""));
    saver_key(&s, 4, false, 300000);
    assert(said("release4 "));

    // so does a finger left on the glass
    assert(saver_touch(&s, true, 300000));
    for (uint32_t t = 300000; t < 500000; t += 1000) saver_step(&s, false, false, t);
    assert(saver_touch(&s, false, 500000) && said(""));
    // and what the UI is busy with
    for (uint32_t t = 500000; t < 700000; t += 1000) saver_step(&s, true, false, t);
    assert(said(""));

    // a touch on a dark screen wakes it and goes no further, until the finger has lifted
    saver_step(&s, false, false, 700000 + OFF_AFTER_MS);
    assert(said("sleep1 dark0 "));
    assert(!saver_touch(&s, true, 800000));
    assert(said("sleep0 "));   // it slept at full, and wakes so
    assert(!saver_touch(&s, true, 800100) && !saver_touch(&s, false, 800200));
    assert(saver_touch(&s, true, 800300) && saver_touch(&s, false, 800400) && said(""));
    // a lift of nothing is passed on
    assert(saver_touch(&s, false, 800500));

    // picking it up wakes it to full
    saver_step(&s, false, false, 800500 + DIM_AFTER_MS);
    saver_step(&s, false, false, 800500 + OFF_AFTER_MS);
    *did = 0;
    assert(saver_use(&s, USE_MOVE, 900000) && said("sleep0 bright80 "));

    // a sleep that was not accepted is asked again at the next step; the panel is lit, so a touch works
    saver_step(&s, false, false, 900000 + DIM_AFTER_MS - 1);
    *did = 0;
    refuse = true;
    saver_step(&s, false, false, 900000 + DIM_AFTER_MS);
    assert(said("sleep1 "));
    assert(saver_touch(&s, true, 916000) && saver_touch(&s, false, 916100));
    refuse = false;
    saver_step(&s, false, false, 1000000);
    saver_step(&s, false, false, 1100000);
    *did = 0;

    // one accepted and then refused: asked again after half a second, and till then a touch works
    saver_use(&s, USE_KEY, 1200000);
    saver_use(&s, USE_KEY, 1200001);
    saver_step(&s, false, false, 1200001 + OFF_AFTER_MS);
    *did = 0;
    saver_refused(&s, 1270000);
    saver_step(&s, false, false, 1270400);
    assert(said(""));
    assert(saver_touch(&s, true, 1270450) && saver_touch(&s, false, 1270460));
    saver_step(&s, false, false, 1270460 + OFF_AFTER_MS);
    assert(strstr(did, "sleep1 "));
    *did = 0;
    saver_refused(&s, 1400000);
    saver_step(&s, false, false, 1400600);
    assert(said("sleep1 dark0 "));

    // a wake that was refused is asked again, and the level is right when it comes
    assert(!saver_touch(&s, true, 1500000));
    saver_touch(&s, false, 1500100);
    *did = 0;
    saver_refused(&s, 1500200);
    saver_step(&s, false, false, 1500800);
    assert(said("sleep0 "));
    // and a use does not wait for the half second
    saver_refused(&s, 1501000);
    saver_use(&s, USE_KEY, 1501001);
    assert(said("sleep0 "));

    // a wake that is not accepted: the panel is dark, so every touch only asks for the wake again
    saver_start(&s, &FAKE, 80, 0);
    saver_step(&s, false, false, DIM_AFTER_MS);
    saver_step(&s, false, false, OFF_AFTER_MS);
    *did = 0;
    refuse = true;
    assert(!saver_touch(&s, true, 100000) && said("sleep0 "));
    saver_touch(&s, false, 100100);
    assert(!saver_touch(&s, true, 100200));
    saver_touch(&s, false, 100300);
    saver_step(&s, false, false, 100400);
    *did = 0;
    refuse = false;
    saver_step(&s, false, false, 101000);
    assert(said("sleep0 bright80 "));
    assert(saver_touch(&s, true, 101100) && saver_touch(&s, false, 101200));

    // with the panel off and no remote's page shown, a button only wakes: nobody can see what it would do
    saver_start(&s, &FAKE, 80, 0);
    saver_step(&s, false, false, DIM_AFTER_MS);
    saver_step(&s, false, false, OFF_AFTER_MS);
    *did = 0;
    remote_shown = false;
    saver_key(&s, 4, true, 100000);
    assert(said("sleep0 "));
    saver_key(&s, 4, false, 100100);
    assert(said("release4 "));
    saver_key(&s, 4, true, 100200);   // lit now, so it acts
    assert(said("press4 bright80 "));
    saver_key(&s, 4, false, 100300);
    // dimmed it can be seen
    saver_step(&s, false, false, 100300 + DIM_AFTER_MS);
    *did = 0;
    saver_key(&s, 4, true, 200000);
    assert(said("press4 bright80 "));
    remote_shown = true;

    // a level under the lowest is not asked for
    saver_start(&s, &FAKE, 10, 0);
    saver_step(&s, false, false, DIM_AFTER_MS);
    assert(said("bright5 "));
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
    assert(!BYTES(HEAD "end\0\n"));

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
        char id[16];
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

#define GRID_ROWS 3

// The back arrow's target, in the 60 px bar above the buttons. It draws nothing up to the edge.
static const Placed ARROW = {NULL, 68, 0, 88, 60};

// On the 502 x 410 canvas, and everywhere at least 10 px inside the arcs of its 114 px corners, with the
// button's own rounded corners taken into account.
static bool inside(const Placed *a)
{
    if (a->x < 10 || a->y < 0 || a->x + a->w > 492 || a->y + a->h > 400) return false;
    int reach = 114 - 10 - PLACED_RADIUS;
    for (int i = 0; i < 4; i++) {
        // how far the centre of this corner's arc is beyond the centre of the glass's
        int dx = i & 1 ? a->x + a->w - PLACED_RADIUS - 388 : 114 - a->x - PLACED_RADIUS;
        int dy = i & 2 ? a->y + a->h - PLACED_RADIUS - 296 : 114 - a->y - PLACED_RADIUS;
        if (dx > 0 && dy > 0 && dx * dx + dy * dy > reach * reach) return false;
    }
    return true;
}

static bool spaced(const Placed *a, const Placed *b)
{
    return a->x + a->w + 8 <= b->x || b->x + b->w + 8 <= a->x ||
           a->y + a->h + 8 <= b->y || b->y + b->h + 8 <= a->y;
}

// What a placed button is to a rocker. ROCKER tells which pair, from 1.
enum { LEFT_SIDE = 1, RIGHT_SIDE = 2, PLUS = 4, MINUS = 8, ROCKER = 16 };

// Worked out once for each slot: the checks ask millions of times.
static int role(const Placed *p)
{
    static const char *const ids[5][2] = {{"vol_up", "vol_down"}, {"speed_up", "speed_down"},
                                          {"brighter", "dimmer"}, {"ch_up", "ch_down"}, {"bass_up", "bass_down"}};
    static struct { const Slot *slot; int role; } known[64];
    if (!p->slot) return 0;
    size_t at = 0;
    for (; known[at].slot; at++)
        if (known[at].slot == p->slot) return known[at].role;
    known[at].slot = p->slot;
    for (int pair = 0; pair < 5; pair++)
        for (int half = 0; half < 2; half++)
            if (!strcmp(p->slot->id, ids[pair][half]))
                known[at].role = (pair < 3 ? LEFT_SIDE : RIGHT_SIDE) | (half ? MINUS : PLUS) | ROCKER * (pair + 1);
    return known[at].role;
}

static bool in_rocker(const Placed *p) { return role(p) != 0; }

// Mute under a volume rocker: part of that column.
static bool under_rocker(const Placed *p, int n, const Placed *mute)
{
    if (!mute->slot || strcmp(mute->slot->id, "mute")) return false;
    for (int i = 0; i < n; i++)
        if (role(&p[i]) & LEFT_SIDE && p[i].x == mute->x) return true;
    return false;
}

// Volume, speed and brightness are left of everything else and channel and bass right of it, each with
// its plus above its minus.
static void check_rockers(const Placed *p, int n)
{
    for (int i = 0; i < n; i++) {
        int a = role(&p[i]);
        for (int j = 0; a && j < n; j++) {
            int b = role(&p[j]);
            if (a & LEFT_SIDE && !(b & LEFT_SIDE) && !under_rocker(p, n, &p[j])) assert(p[i].x + p[i].w < p[j].x);
            if (a & RIGHT_SIDE && !(b & RIGHT_SIDE)) assert(p[j].x + p[j].w < p[i].x);
            // the two halves of one rocker share a column, plus above minus
            if (a / ROCKER == b / ROCKER) assert(p[i].x == p[j].x);
            if (a / ROCKER == b / ROCKER && a & PLUS && b & MINUS) assert(p[i].y + p[i].h < p[j].y);
        }
    }
}

// Big enough to touch, below the title, on the glass and apart from the others and the arrow.
static void check_page(const Placed *p, int n)
{
    for (int i = 0; i < n; i++) {
        const Placed *a = &p[i];
        // half a rocker fills half the height of the content
        assert(a->w >= 88 && a->h >= 88 && a->w <= 304 && a->h <= 160);
        assert(a->y >= 68 && a->y + a->h <= 396);
        assert(inside(a) && spaced(a, &ARROW));
        for (int j = 0; j < i; j++) assert(spaced(a, &p[j]));
        // only a button with no other in its row is wider than 190; the rockers are columns, not rows
        for (int j = 0; a->w > 190 && j < n; j++)
            assert(j == i || in_rocker(&p[j]) || under_rocker(p, n, &p[j]) || a->y + a->h <= p[j].y || p[j].y + p[j].h <= a->y);
    }
    check_rockers(p, n);
}

// Makes r a remote with the slots in mask, and one named button if extra. Signals stay empty.
static void learn(Remote *r, Kind kind, unsigned mask, bool extra)
{
    r->kind = kind;
    r->count = 0;
    for (int i = 0; i < LAYOUTS[kind].count; i++)
        if (mask >> i & 1) strcpy(r->buttons[r->count++].id, LAYOUTS[kind].slots[i].id);
    if (extra) strcpy(r->buttons[r->count++].id, "x:1");
}

// A mask from slot ids, each between spaces.
static unsigned mask_of(Kind kind, const char *ids)
{
    char all[256], word[LABEL_MAX + 2];
    snprintf(all, sizeof all, " %s ", ids);
    unsigned mask = 0;
    for (int i = 0; i < LAYOUTS[kind].count; i++) {
        snprintf(word, sizeof word, " %s ", LAYOUTS[kind].slots[i].id);
        if (strstr(all, word)) mask |= 1u << i;
    }
    return mask;
}

static void test_slots(void)
{
    // ids, with * for the ones that repeat while held
    static const char *const slots[KIND_COUNT] = {
        "power input mute back up* home rewind* play forward* pause left* ok right* menu down* vol_up* vol_down* "
        "ch_up* ch_down* ",
        "power input mute vol_up* vol_down* bass_up* bass_down* play ",
        "power speed_up* speed_down* speed_1 speed_2 speed_3 swing timer ",
        "on off brighter* dimmer* warmer* cooler* ",
        "",
    };
    static const char *const ids[KIND_COUNT] = {"tv", "soundbar", "fan", "lights", "other"};
    for (int k = 0; k < KIND_COUNT; k++) {
        const Layout *l = &LAYOUTS[k];
        assert(!strcmp(l->id, ids[k]) && l->name[0]);
        char seen[256] = "";
        size_t len = 0;
        for (int i = 0; i < l->count; i++) {
            const Slot *s = &l->slots[i];
            len += (size_t)snprintf(seen + len, sizeof seen - len, "%s%s ", s->id, s->repeats ? "*" : "");
            assert(strlen(s->label) > 0 && strlen(s->label) < LABEL_MAX);
            // a TV's navigation is not drawn: the D-pad, blue and red send it
            char word[LABEL_MAX + 4];
            snprintf(word, sizeof word, " %s ", s->id);
            assert(s->on_keys == (k == TV && strstr(" up down left right ok back ", word) != NULL));
        }
        assert(!strcmp(seen, slots[k]));
    }
}

// Whether what a TV draws fits one page of 4 columns by 3 rows.
static bool tv_fits(unsigned mask, bool extra)
{
    // worked out once: the loop asks for every set
    static unsigned vol, ch, mute, play, rest;
    if (!vol) {
        vol = mask_of(TV, "vol_up vol_down");
        ch = mask_of(TV, "ch_up ch_down");
        mute = mask_of(TV, "mute");
        play = mask_of(TV, "rewind play forward");
        rest = mask_of(TV, "power input home pause menu");
    }
    bool volume = mask & vol;
    int rockers = volume + !!(mask & ch);
    int playback = __builtin_popcount(mask & play);
    int single = __builtin_popcount(mask & rest) + extra;   // More is one
    if (!volume) single += !!(mask & mute);   // else it is in the volume column
    int room = 4 - rockers < 3 ? 4 - rockers : 3;   // buttons in a row
    // Playback always has a row of its own, even with one key, so that it stays where people look for
    // it, and that row never splits.
    return playback <= room && (playback > 0) + (single + room - 1) / room <= GRID_ROWS;
}

// Where a TV's slots were placed, by slot: the page from 1, or 0 when not taught.
typedef struct { int page[32]; Placed at[32]; } Where;

// What is taught of rewind, play and forward is in one row, in that order, side by side; and no button
// on page 2 comes before one on page 1. The ranks are written out here, not read from the app's table.
static void check_tv_order(const Where *w)
{
    static const char *const order[] = {   // first to last; a slot's rank is its line
        "vol_up vol_down", "power", "mute", "home", "rewind play forward", "pause", "input",
        "ch_up ch_down", "menu",
    };
    static const char *const row[] = {"rewind", "play", "forward"};
    static unsigned rank[sizeof order / sizeof order[0]];
    static int playback[3];
    if (!rank[0]) {
        for (size_t i = 0; i < sizeof order / sizeof order[0]; i++) rank[i] = mask_of(TV, order[i]);
        for (int i = 0; i < 3; i++) playback[i] = __builtin_ctz(mask_of(TV, row[i]));
    }
    int before = -1;
    for (int i = 0; i < 3; i++) {
        int slot = playback[i];
        if (!w->page[slot]) continue;
        if (before >= 0) {
            const Placed *a = &w->at[before], *b = &w->at[slot];
            assert(w->page[before] == w->page[slot] && a->y == b->y && a->x + a->w + 8 == b->x);
        }
        before = slot;
    }
    unsigned first = 0, second = 0;   // the slots on each page
    for (int i = 0; i < LAYOUTS[TV].count; i++) {
        if (w->page[i] == 1) first |= 1u << i;
        if (w->page[i] == 2) second |= 1u << i;
    }
    bool later = false;   // a rank has been seen on page 2
    for (size_t i = 0; i < sizeof order / sizeof order[0]; i++) {
        assert(!later || !(first & rank[i]));
        later |= (second & rank[i]) != 0;
    }
    // every drawn slot has a rank
    unsigned ranked = 0;
    for (size_t i = 0; i < sizeof order / sizeof order[0]; i++) ranked |= rank[i];
    assert(!((first | second) & ~ranked));
}

static void check_mute(const Remote *r, const Placed *p, int n)
{
    const Placed *mute = NULL;
    for (int i = 0; i < n; i++)
        if (p[i].slot && !strcmp(p[i].slot->id, "mute")) mute = &p[i];
    bool volume = false;
    for (int i = 0; i < r->count; i++) volume |= !strncmp(r->buttons[i].id, "vol_", 4);
    if (!volume) return;
    int seen = 0;
    for (int i = 0; i < n; i++) {
        if (!p[i].slot || strncmp(p[i].slot->id, "vol_", 4)) continue;
        assert(mute && mute->x == p[i].x && mute->w == p[i].w && p[i].y + p[i].h + 8 <= mute->y);
        seen++;
    }
    assert(seen);
}

// Every set of learned buttons that a remote's screen draws, of every kind, with and without a named one.
static void test_layouts(void)
{
    Placed p[PLACED_MAX];
    for (int k = 0; k < KIND_COUNT; k++) {
        const Layout *l = &LAYOUTS[k];
        unsigned hidden = 0;
        for (int i = 0; i < l->count; i++) hidden |= (unsigned)l->slots[i].on_keys << i;
        unsigned mute = k == TV || k == SOUNDBAR ? mask_of((Kind)k, "mute") : 0;
        for (unsigned mask = 0; mask < 1u << l->count; mask++) {
            if (mask & hidden) continue;   // the same screen as without them
            for (int extra = 0; extra < 2; extra++) {
                learn(&made, (Kind)k, mask, extra);
                int pages = layout_pages(&made);
                assert(mask ? pages == 1 || pages == 2 : pages == 0);
                // page 2 only for buttons that do not fit
                if (k == TV && mask) assert(pages == (tv_fits(mask, extra) ? 1 : 2));
                unsigned seen = 0;
                Where where = {0};
                for (int page = 0; page < pages; page++) {
                    int n = layout_place(&made, page, p);
                    bool more = extra || pages > 1;   // every page leads on, so touch can get round
                    assert(n > more && n <= PLACED_MAX);   // never a page with only More
                    assert(!p[n - 1].slot == more);
                    for (int i = 0; i < n - more; i++) {
                        assert(p[i].slot >= l->slots && p[i].slot < l->slots + l->count);
                        unsigned bit = 1u << (p[i].slot - l->slots);
                        assert((mask & bit) && !(seen & bit));
                        seen |= bit;
                        where.page[p[i].slot - l->slots] = page + 1;
                        where.at[p[i].slot - l->slots] = p[i];
                    }
                    // Apart from the columns at the sides, More is lowest and nothing is to its right
                    if (more)
                        for (int i = 0; i < n - 1; i++) {
                            if (in_rocker(&p[i]) || under_rocker(p, n, &p[i])) continue;
                            assert(p[i].y + p[i].h <= p[n - 1].y + p[n - 1].h);
                            if (p[i].y + p[i].h > p[n - 1].y) assert(p[i].x < p[n - 1].x);
                        }
                    check_page(p, n);
                    if (mute & mask && !page) check_mute(&made, p, n);
                }
                assert(seen == mask);
                if (k == TV) check_tv_order(&where);
                assert(k == TV || pages <= 1);
                if (!(mask & 7)) assert(!layout_place(&made, pages, p) && !layout_place(&made, -1, p));   // a sample
            }
        }
    }
}

// TV buttons with each set of those the keys send: what is not drawn is sent by a key, and nothing else
// is left out.
static void test_on_keys(void)
{
    static const char *const drawn[] = {
        "", "power mute", "vol_up vol_down ch_up ch_down", "rewind play forward",
        "power input mute home rewind play forward pause menu vol_up vol_down ch_up ch_down",
    };
    const Layout *l = &LAYOUTS[TV];
    Placed p[PLACED_MAX];
    unsigned keys = mask_of(TV, "up down left right ok back");
    for (unsigned set = 0; set < 64; set++) {
        for (size_t d = 0; d < sizeof drawn / sizeof drawn[0]; d++) {
            unsigned mask = mask_of(TV, drawn[d]), bit = 1;
            for (int i = 0, at = 0; i < l->count; i++)
                if (l->slots[i].on_keys) {
                    if (set >> at++ & 1) mask |= bit << i;
                }
            learn(&made, TV, mask, false);
            unsigned sent = 0;
            for (Key key = K_UP; key < K_NONE; key++) {
                const char *id = layout_key(&made, key);
                for (int i = 0; id && i < l->count; i++) sent |= (unsigned)!strcmp(id, l->slots[i].id) << i;
            }
            assert((sent & mask & keys) == (mask & keys));
            unsigned seen = 0;
            for (int page = 0; page < layout_pages(&made); page++) {
                int n = layout_place(&made, page, p);
                for (int i = 0; i < n; i++)
                    if (p[i].slot) seen |= 1u << (p[i].slot - l->slots);
            }
            assert(seen == (mask & ~keys));
        }
    }
}

// A choice can take an arrow, OK or Back off every key: it is then a button of the page like any other.
static void test_displaced(void)
{
    static const char *const nav[K_NONE] = {"up", "down", "left", "right", "ok", "back"};
    const Layout *l = &LAYOUTS[TV];
    Placed p[PLACED_MAX];
    unsigned keys = mask_of(TV, "up down left right ok back");
    for (unsigned taken = 0; taken < 64; taken++) {
        learn(&made, TV, (1u << l->count) - 1, false);
        memset(made.keys, 0, sizeof made.keys);
        unsigned want = ((1u << l->count) - 1) & ~keys;
        for (int k = 0; k < K_NONE; k++) {
            if (!(taken >> k & 1)) continue;
            bool ok = remote_key(&made, (Key)k, "power");
            assert(ok);
            want |= mask_of(TV, nav[k]);
        }
        unsigned seen = 0;
        for (int page = 0; page < layout_pages(&made); page++) {
            int n = layout_place(&made, page, p);
            for (int i = 0; i < n; i++)
                if (p[i].slot) seen |= 1u << (p[i].slot - l->slots);
        }
        if (seen != want) printf("taken %u: seen %x, not %x\n", taken, seen, want);
        assert(seen == want);
    }
    // sent by another key, it stays off the screen
    memset(made.keys, 0, sizeof made.keys);
    bool ok = remote_key(&made, K_UP, "vol_up") && remote_key(&made, K_DOWN, "up");
    assert(ok);
    unsigned seen = 0;
    for (int page = 0; page < layout_pages(&made); page++) {
        int n = layout_place(&made, page, p);
        for (int i = 0; i < n; i++)
            if (p[i].slot) seen |= 1u << (p[i].slot - l->slots);
    }
    assert(!(seen & mask_of(TV, "up")) && seen & mask_of(TV, "down"));
    memset(made.keys, 0, sizeof made.keys);
}

static const Placed *placed(const Placed *p, int n, const char *id)
{
    for (int i = 0; i < n; i++)
        if (p[i].slot && !strcmp(p[i].slot->id, id)) return &p[i];
    return NULL;
}

// The page of the sketch: every listed id on it, and nothing else but More.
static int page_of(Kind kind, const char *learned, int page, const char *ids, Placed p[PLACED_MAX])
{
    learn(&made, kind, mask_of(kind, learned), false);
    int n = layout_place(&made, page, p), slots = 0;
    for (int i = 0; i < n; i++) slots += p[i].slot != NULL;
    char all[256];
    snprintf(all, sizeof all, "%s", ids);
    for (char *id = strtok(all, " "); id; id = strtok(NULL, " "), slots--)
        assert(placed(p, n, id));
    assert(!slots);
    return n;
}

#define LEFT_OF(a, b) assert(placed(p, n, a)->x + placed(p, n, a)->w < placed(p, n, b)->x)
#define ABOVE(a, b) assert(placed(p, n, a)->y + placed(p, n, a)->h < placed(p, n, b)->y)

static const Placed *more_of(const Placed *p, int n) { assert(!p[n - 1].slot); return &p[n - 1]; }

#define AT(id) placed(p, n, id)
#define SAME_X(a, b) assert(AT(a)->x == AT(b)->x)
#define SAME_Y(a, b) assert(AT(a)->y == AT(b)->y)
// a column from the top of the content to its bottom
#define TALL(up, down) do { SAME_X(up, down); ABOVE(up, down); \
    assert(AT(up)->y == 68 && AT(down)->y + AT(down)->h == 396); } while (0)
// the volume column: the rocker joined, mute apart below it, three equal rows
#define VOLUME_AND_MUTE do { SAME_X("vol_up", "vol_down"); SAME_X("vol_up", "mute"); \
    assert(AT("vol_up")->y == 68 && AT("vol_down")->y == AT("vol_up")->y + AT("vol_up")->h + 8); \
    assert(AT("mute")->y == AT("vol_down")->y + AT("vol_down")->h + 8 && AT("mute")->y + AT("mute")->h == 396); \
    assert(AT("mute")->h >= 100 && AT("mute")->h == AT("vol_up")->h); } while (0)

#define TV_DRAWN "power input mute home rewind play forward pause menu vol_up vol_down ch_up ch_down"
#define TV_NAV " back up down left right ok"
#define TV_FIRST "vol_up vol_down mute power input home rewind play forward pause"
#define PLAYBACK_ROW do { LEFT_OF("rewind", "play"); LEFT_OF("play", "forward"); \
    SAME_Y("rewind", "play"); SAME_Y("play", "forward"); } while (0)

static void test_tv(void)
{
    Placed p[PLACED_MAX], q[PLACED_MAX];
    int n = page_of(TV, TV_DRAWN TV_NAV, 0, TV_FIRST, p);
    assert(layout_pages(&made) == 2 && n == 11);
    VOLUME_AND_MUTE; PLAYBACK_ROW;
    LEFT_OF("vol_up", "rewind"); ABOVE("power", "play"); ABOVE("play", "pause");
    assert(more_of(p, n)->x > AT("pause")->x && more_of(p, n)->y == AT("pause")->y);

    n = page_of(TV, TV_DRAWN TV_NAV, 1, "ch_up ch_down menu", p);
    TALL("ch_up", "ch_down"); LEFT_OF("menu", "ch_up");
    assert(more_of(p, n)->y + more_of(p, n)->h == 396);   // at the bottom, as on page 1

    // without channel it is all on one page
    n = page_of(TV, "power input mute home rewind play forward pause menu vol_up vol_down", 0,
                "power input mute home rewind play forward pause menu vol_up vol_down", p);
    assert(layout_pages(&made) == 1);
    VOLUME_AND_MUTE; PLAYBACK_ROW;

    // a remote without playback keys keeps channel on its only page
    n = page_of(TV, "power input mute home menu vol_up vol_down ch_up ch_down", 0,
                "power input mute home menu vol_up vol_down ch_up ch_down", p);
    assert(layout_pages(&made) == 1);
    VOLUME_AND_MUTE; TALL("ch_up", "ch_down"); LEFT_OF("power", "input"); ABOVE("power", "home");
    ABOVE("home", "menu");

    // two playback buttons stay in order and share the row
    n = page_of(TV, "vol_up vol_down power rewind forward", 0, "vol_up vol_down power rewind forward", p);
    SAME_Y("rewind", "forward"); LEFT_OF("rewind", "forward");
    n = page_of(TV, "rewind play forward", 0, "rewind play forward", p);
    PLAYBACK_ROW;

    // one volume button: mute goes under it, in the same place as under two
    n = page_of(TV, "vol_down mute power", 0, "vol_down mute power", p);
    SAME_X("vol_down", "mute"); ABOVE("vol_down", "mute"); assert(AT("mute")->y + AT("mute")->h == 396);
    // without volume, mute is a button like the others
    n = page_of(TV, "power mute", 0, "power mute", p);
    ABOVE("power", "mute");
    assert(AT("power")->x == AT("mute")->x);

    // teaching: the first page is the remote's own, so nothing moves; the keys' buttons are together after it
    learn(&made, TV, mask_of(TV, TV_DRAWN TV_NAV), true);   // a named one makes room for Skip
    assert(layout_pages_all(&made) == 2);
    n = layout_place_all(&made, 0, p);
    assert(layout_place(&made, 0, q) == n);
    for (int i = 0; i < n; i++)
        assert(p[i].slot == q[i].slot && p[i].x == q[i].x && p[i].y == q[i].y && p[i].w == q[i].w && p[i].h == q[i].h);
    n = layout_place_all(&made, 1, p);
    assert(n == 10);
    ABOVE("up", "ok"); ABOVE("ok", "down"); LEFT_OF("left", "ok"); LEFT_OF("ok", "right");
    SAME_X("back", "left"); SAME_Y("back", "up"); SAME_X("menu", "left"); SAME_Y("menu", "down");
    TALL("ch_up", "ch_down"); LEFT_OF("right", "ch_up");
    more_of(p, n);
    check_page(p, n);
    assert(!layout_place_all(&made, 2, p));

    // the order in which buttons were learned does not move them
    learn(&made, TV, mask_of(TV, TV_DRAWN), true);
    for (int i = 0; i < made.count / 2; i++) {
        Button t = made.buttons[i];
        made.buttons[i] = made.buttons[made.count - 1 - i];
        made.buttons[made.count - 1 - i] = t;
    }
    for (int page = 0; page < 2; page++) {
        n = layout_place(&made, page, q);
        learn(&got, TV, mask_of(TV, TV_DRAWN), true);
        assert(layout_place(&got, page, p) == n);
        for (int i = 0; i < n; i++)
            assert(p[i].slot == q[i].slot && p[i].x == q[i].x && p[i].y == q[i].y && p[i].w == q[i].w && p[i].h == q[i].h);
    }

    // nothing to draw when only navigation was taught
    learn(&made, TV, mask_of(TV, TV_NAV), false);
    assert(!layout_pages(&made) && !layout_place(&made, 0, p) && layout_pages_all(&made) == 1);
}

static void test_arrangement(void)
{
    Placed p[PLACED_MAX];
    // volume alone is a large rocker in the middle
    int n = page_of(TV, "vol_up vol_down", 0, "vol_up vol_down", p);
    TALL("vol_up", "vol_down");
    assert(AT("vol_up")->w >= 160 && AT("vol_up")->x + AT("vol_up")->w / 2 == 251);

    // a single button sits in the middle
    n = page_of(TV, "power", 0, "power", p);
    assert(abs(2 * p[0].x + p[0].w - 502) <= 1 && abs(2 * p[0].y + p[0].h - 464) <= 1);

    n = page_of(SOUNDBAR, "power input mute vol_up vol_down bass_up bass_down play", 0,
                "power input mute vol_up vol_down bass_up bass_down play", p);
    VOLUME_AND_MUTE; TALL("bass_up", "bass_down"); LEFT_OF("vol_up", "play"); LEFT_OF("play", "bass_up");
    assert(AT("play")->w >= 170);   // "Play/Pause" fits
    n = page_of(FAN, "power speed_up speed_down speed_1 speed_2 speed_3 swing timer", 0,
                "power speed_up speed_down speed_1 speed_2 speed_3 swing timer", p);
    TALL("speed_up", "speed_down"); LEFT_OF("speed_up", "speed_1");
    LEFT_OF("speed_1", "speed_2"); LEFT_OF("speed_2", "speed_3");
    n = page_of(LIGHTS, "on off brighter dimmer warmer cooler", 0, "on off brighter dimmer warmer cooler", p);
    TALL("brighter", "dimmer"); LEFT_OF("brighter", "on"); LEFT_OF("on", "off"); LEFT_OF("warmer", "cooler");
    assert(AT("warmer")->w >= 120 && AT("cooler")->w >= 120 && AT("brighter")->w >= 120);

    // with a named button, the other kinds still keep everything on one page
    static const struct { Kind kind; const char *ids; } named[] = {
        {FAN, "power speed_up speed_down speed_1 speed_2 speed_3 swing timer"},
        {SOUNDBAR, "power input mute vol_up vol_down bass_up bass_down play"},
        {LIGHTS, "on off brighter dimmer warmer cooler"},
    };
    for (size_t i = 0; i < sizeof named / sizeof named[0]; i++) {
        unsigned mask = mask_of(named[i].kind, named[i].ids), seen = 0;
        learn(&made, named[i].kind, mask, true);
        assert(layout_pages(&made) == 1);
        n = layout_place(&made, 0, p);
        more_of(p, n);
        for (int j = 0; j < n - 1; j++) seen |= 1u << (p[j].slot - LAYOUTS[named[i].kind].slots);
        assert(seen == mask && p[n - 1].y + p[n - 1].h == 396);
        // More does not squeeze the grid into more columns, so long labels still fit
        if (named[i].kind == LIGHTS)
            assert(AT("warmer")->w >= 120 && AT("cooler")->w >= 120 && AT("brighter")->w >= 120);
    }
}

static void keys(Kind kind, const char *learned, const char *up, const char *down, const char *left,
                 const char *right, const char *action, const char *back)
{
    const char *want[] = {up, down, left, right, action, back, NULL};
    learn(&made, kind, mask_of(kind, learned), true);
    for (int key = K_UP; key <= K_NONE; key++) {
        const char *got_id = layout_key(&made, (Key)key);
        assert(want[key] ? got_id && !strcmp(got_id, want[key]) : !got_id);
    }
}

static void test_keys(void)
{
    keys(TV, TV_DRAWN TV_NAV, "up", "down", "left", "right", "ok", "back");
    // left and right: arrows, else channel, else rewind and fast forward, never two kinds
    keys(TV, "rewind play forward", NULL, NULL, "rewind", "forward", NULL, NULL);
    keys(TV, "vol_up vol_down rewind forward", "vol_up", "vol_down", "rewind", "forward", NULL, NULL);
    keys(TV, "ch_up ch_down rewind forward", NULL, NULL, "ch_down", "ch_up", NULL, NULL);
    keys(TV, "ch_up rewind forward", NULL, NULL, NULL, "ch_up", NULL, NULL);
    keys(TV, "left rewind forward", NULL, NULL, "left", NULL, NULL, NULL);
    keys(TV, "up rewind forward", "up", NULL, NULL, NULL, NULL, NULL);
    keys(TV, "vol_up vol_down ch_up ch_down power mute", "vol_up", "vol_down", "ch_down", "ch_up", "power", "mute");
    keys(TV, "up vol_up vol_down ch_up ch_down", "up", NULL, NULL, NULL, NULL, NULL);
    keys(TV, "left vol_up vol_down ch_up ch_down", NULL, NULL, "left", NULL, NULL, NULL);
    keys(TV, "", NULL, NULL, NULL, NULL, NULL, NULL);

    keys(SOUNDBAR, "power input mute vol_up vol_down bass_up bass_down play",
         "vol_up", "vol_down", "bass_down", "bass_up", "power", "mute");
    keys(SOUNDBAR, "input play", NULL, NULL, NULL, NULL, "play", "input");
    keys(SOUNDBAR, "", NULL, NULL, NULL, NULL, NULL, NULL);

    keys(FAN, "power speed_up speed_down speed_1 speed_2 speed_3 swing timer",
         "speed_up", "speed_down", "speed_1", "speed_3", "power", "swing");
    keys(FAN, "speed_1 speed_3 timer", "speed_3", "speed_1", "speed_1", "speed_3", NULL, "timer");
    keys(FAN, "speed_down speed_1 speed_3", NULL, "speed_down", "speed_1", "speed_3", NULL, NULL);
    keys(FAN, "", NULL, NULL, NULL, NULL, NULL, NULL);

    keys(LIGHTS, "on off brighter dimmer warmer cooler", "brighter", "dimmer", "warmer", "cooler", "on", "off");
    keys(LIGHTS, "", NULL, NULL, NULL, NULL, NULL, NULL);

    keys(OTHER, "", NULL, NULL, NULL, NULL, NULL, NULL);
}

static void put_file(const char *path, const char *text)
{
    char real[256];
    fake_real(path, real, sizeof real);
    FILE *f = fopen(real, "wb");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}

// The file's text, or NULL when there is none. Good until the next call.
static const char *file_text(const char *path)
{
    static char text[4096];
    char real[256];
    fake_real(path, real, sizeof real);
    FILE *f = fopen(real, "rb");
    if (!f) return NULL;
    text[fread(text, 1, sizeof text - 1, f)] = 0;
    fclose(f);
    return text;
}

static bool has(const char *path) { return file_text(path) != NULL; }

static bool holds(const char *path, const char *text)
{
    const char *found = file_text(path);
    return found && !strcmp(found, text);
}

static void make_folders(void)
{
    assert(kode_file_create_folder("flash/remote_dot"));
    kode_file_create_folder("sd/remote_dot");
}

static void fresh(void)
{
    fake_reset();
    make_folders();
}

#define F(n) "flash/remote_dot/" n
#define S(n) "sd/remote_dot/" n
#define A "0000000a"
#define B "0000000b"
#define TEXT(name, order) "remote-dot 1\nkind tv\nname " name "\norder " order "\nsends 1\n" VOL "end\n"
#define CUT "remote-dot 1\nkind tv\nname Cut\n"
#define OLD TEXT("Old", "1")
#define NEW TEXT("New", "1")

static const Remote *sample(const char *file, const char *name, uint32_t order)
{
    static Remote r;
    Signal s = {3, {9000, 4500, 560}};
    r = (Remote){.kind = TV, .order = order, .sends = 1};
    strcpy(r.file, file);
    strcpy(r.name, name);
    assert(remote_set(&r, "vol_up", &s, 1));
    return &r;
}

static void drop(Library *lib)
{
    for (int i = 0; i < lib->count; i++) free(lib->items[i]);
    memset(lib, 0, sizeof *lib);
}

static StoreResult reload(Library *lib)
{
    drop(lib);
    return store_load(lib);
}

static void wipe_card(const char *file)
{
    char path[64], real[256];
    snprintf(path, sizeof path, "sd/remote_dot/%s.txt", file);
    fake_real(path, real, sizeof real);
    remove(real);
}

static void wipe_flash(const char *file)
{
    char path[64], real[256];
    const char *const ends[] = {"txt", "tmp"};
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof path, "flash/remote_dot/%s.%s", file, ends[i]);
        fake_real(path, real, sizeof real);
        remove(real);
    }
}

// Exactly one remote, called Old or New, with its button.
static void old_or_new(const Library *lib)
{
    assert(lib->count == 1 && !strcmp(lib->items[0]->file, A) && lib->items[0]->count == 1);
    assert(!strcmp(lib->items[0]->name, "Old") || !strcmp(lib->items[0]->name, "New"));
}

static void test_store_basics(void)
{
    static Library lib;
    fake_reset();
    StoreResult result = store_load(&lib);
    assert(result.ok && !result.damaged && !result.backup_failed && !result.can_restore && !lib.count);

    result = store_save(sample(A, "Old", 1));
    assert(result.ok && !result.backup_failed);
    assert(holds(F(A ".txt"), OLD) && holds(S(A ".txt"), OLD));
    assert(!has(F(A ".tmp")) && !has(S(A ".tmp")));
    assert(reload(&lib).ok);
    old_or_new(&lib);
    assert(lib.items[0]->order == 1 && lib.items[0]->kind == TV && lib.items[0]->sends == 1);

    // a remote that could not be loaded again is not saved over the good one
    Remote *bad = lib.items[0];
    bad->name[0] = 0;
    assert(!store_save(bad).ok);
    assert(holds(F(A ".txt"), OLD) && holds(S(A ".txt"), OLD));
    strcpy(bad->name, "Old");
    strcpy(bad->file, "../x");
    assert(!store_save(bad).ok);

    // sorted by order, then file
    assert(store_save(sample(B, "Two", 1)).ok && store_save(sample("0000000c", "Zero", 0)).ok);
    assert(reload(&lib).ok && lib.count == 3);
    assert(!strcmp(lib.items[0]->name, "Zero") && !strcmp(lib.items[1]->file, A) && !strcmp(lib.items[2]->file, B));
    drop(&lib);

    char file[9];
    store_new_file(file);
    assert(strlen(file) == 8 && strspn(file, "0123456789abcdef") == 8);
}

static void test_store_recovery(void)
{
    static Library lib;
    const char *const dirs[] = {"flash/remote_dot/", "sd/remote_dot/"};
    for (int d = 0; d < 2; d++) {
        char txt[64], tmp[64];
        snprintf(txt, sizeof txt, "%s" A ".txt", dirs[d]);
        snprintf(tmp, sizeof tmp, "%s" A ".tmp", dirs[d]);

        fresh();
        put_file(tmp, OLD);
        assert(reload(&lib).ok);
        assert(holds(txt, OLD) && !has(tmp) && lib.count == !d);

        fresh();
        put_file(tmp, CUT);
        assert(reload(&lib).ok && !lib.count && !has(tmp) && !has(txt));

        fresh();
        put_file(txt, OLD);
        put_file(tmp, NEW);
        assert(reload(&lib).ok && !has(tmp));
        if (!d) assert(holds(txt, OLD));

        // a complete tmp beside a damaged txt is the only good copy: it takes its place
        fresh();
        put_file(txt, CUT);
        put_file(tmp, NEW);
        assert(reload(&lib).ok && holds(txt, NEW) && !has(tmp));
    }

    // only our own names are touched
    const char *const other[] = {F("notes.tmp"), F("0000000A.tmp"), F("0000000a.bak"), F("00000000a.txt"), S("x.tmp")};
    fresh();
    for (int i = 0; i < 5; i++) put_file(other[i], "junk");
    StoreResult result = reload(&lib);
    assert(result.ok && !result.damaged && !lib.count);
    for (int i = 0; i < 5; i++) assert(holds(other[i], "junk"));
    drop(&lib);
}

static void test_store_damaged(void)
{
    static Library lib;
    fresh();
    put_file(F(A ".txt"), CUT);
    put_file(F(B ".txt"), OLD);
    put_file(S(A ".txt"), CUT);
    StoreResult result = reload(&lib);
    assert(result.ok && result.damaged == 1 && lib.count == 1 && !strcmp(lib.items[0]->file, B));
    assert(holds(F(A ".txt"), CUT) && holds(S(A ".txt"), CUT));
    // with a whole copy on the card, that one is loaded, and neither file changes
    put_file(S(A ".txt"), NEW);
    result = reload(&lib);
    assert(result.ok && !result.damaged && !result.can_restore && lib.count == 2);
    assert(holds(F(A ".txt"), CUT) && holds(S(A ".txt"), NEW));
    assert(store_sync(&lib).ok && holds(S(A ".txt"), NEW));

    // even a library entry whose flash file went bad does not replace its backup
    put_file(F(B ".txt"), CUT);
    assert(!store_sync(&lib).backup_failed && holds(S(B ".txt"), OLD));
    drop(&lib);
}

// A damaged flash file beside a good backup.
static void damage(void)
{
    fresh();
    put_file(F(A ".txt"), CUT);
    put_file(S(A ".txt"), OLD);
}

static void test_store_repair(void)
{
    static Library lib;
    damage();
    StoreResult result;
    drop(&lib);
    result = store_restore(&lib);
    assert(result.ok && !result.backup_failed && !result.can_restore && lib.count == 1);
    assert(holds(F(A ".txt"), OLD) && !has(F(A ".tmp")) && holds(S(A ".txt"), OLD));
    result = reload(&lib);
    assert(!result.damaged && lib.count == 1);

    // interrupted anywhere, the remote can still be loaded or restored, with or without a load in between
    for (int forever = 0; forever < 2; forever++) {
        for (int load = 0; load < 2; load++) {
            for (int n = 1;; n++) {
                drop(&lib);
                damage();
                fake_fail(n, forever);
                store_restore(&lib);
                bool reached = fake_calls() >= n;
                fake_fail(0, false);
                assert(holds(S(A ".txt"), OLD));
                if (load) reload(&lib);
                if (!lib.count) assert(store_restore(&lib).ok);
                // restored, or loaded from the card with the damaged file left for a save to replace
                assert(lib.count == 1 && (holds(F(A ".txt"), OLD) || (load && holds(F(A ".txt"), CUT))));
                assert(reload(&lib).ok && lib.count == 1);
                if (!reached) break;
                assert(n < 100);
            }
        }
    }

    // a flash file that cannot be read is not taken for a damaged one: it is only kept aside
    drop(&lib);
    damage();
    put_file(F(A ".txt"), NEW);
    fake_unreadable(F(A ".txt"));
    result = store_restore(&lib);
    fake_unreadable(NULL);
    assert(result.ok && lib.count == 1 && !strcmp(lib.items[0]->name, "Old"));
    assert(holds(F(A ".old"), NEW) && holds(S(A ".txt"), OLD));
    // and with no whole copy on the card it stays where it is
    drop(&lib);
    damage();
    put_file(F(A ".txt"), NEW);
    put_file(S(A ".txt"), CUT);
    fake_unreadable(F(A ".txt"));
    result = store_restore(&lib);
    fake_unreadable(NULL);
    assert(!result.ok && !lib.count && holds(F(A ".txt"), NEW) && !has(F(A ".tmp")));

    // a flash file that parses is never replaced
    drop(&lib);
    damage();
    put_file(F(A ".txt"), NEW);
    assert(store_restore(&lib).ok && holds(F(A ".txt"), NEW) && holds(S(A ".txt"), OLD));

    // a complete .tmp beside a damaged .txt is newer than the backup: it is the one put in place
    drop(&lib);
    damage();
    put_file(F(A ".tmp"), NEW);
    assert(store_restore(&lib).ok && lib.count == 1 && !strcmp(lib.items[0]->name, "New"));
    assert(holds(F(A ".txt"), NEW) && !has(F(A ".tmp")));

    // without a valid backup a damaged file stays as it is
    drop(&lib);
    damage();
    put_file(S(A ".txt"), CUT);
    result = store_restore(&lib);
    assert(result.ok && !result.can_restore && !lib.count && holds(F(A ".txt"), CUT));
    drop(&lib);
}

static void test_store_card(void)
{
    static Library lib;
    fake_reset();
    fake_card(false);
    StoreResult result = store_load(&lib);
    assert(result.ok && !result.backup_failed && !result.can_restore);
    result = store_save(sample(A, "Old", 1));
    assert(result.ok && !result.backup_failed);
    assert(!store_restore(&lib).ok);
    assert(reload(&lib).ok && lib.count == 1);
    fake_card(true);
    result = store_sync(&lib);
    assert(result.ok && !result.backup_failed && !result.can_restore && holds(S(A ".txt"), OLD));

    // an outdated copy is replaced
    put_file(S(A ".txt"), NEW);
    assert(!store_sync(&lib).backup_failed && holds(S(A ".txt"), OLD));

    // delete removes both copies
    result = store_delete(lib.items[0]);
    assert(result.ok && !result.backup_failed && !result.backup_kept && !has(F(A ".txt")) && !has(S(A ".txt")));
    drop(&lib);

    // without a card the backup stays, and is offered once the card is back
    fresh();
    assert(store_save(sample(A, "Old", 1)).ok);
    fake_card(false);
    result = store_delete(sample(A, "Old", 1));
    assert(result.ok && !result.backup_failed && result.backup_kept && !has(F(A ".txt")) && holds(S(A ".txt"), OLD));
    fake_card(true);
    result = reload(&lib);
    assert(result.ok && result.can_restore && !lib.count);
    drop(&lib);
}

static void test_store_restore(void)
{
    static Library lib;
    fresh();
    put_file(S(A ".txt"), OLD);
    put_file(S(B ".txt"), TEXT("Two", "2"));
    put_file(S("0000000c.txt"), CUT);
    StoreResult result = reload(&lib);
    assert(result.ok && result.can_restore && !lib.count);

    char file[9];
    store_new_file(file);
    assert(strcmp(file, A) && strcmp(file, B));
    assert(store_save(sample("0000000d", "Mine", 3)).ok);
    assert(holds(S(A ".txt"), OLD) && holds(S(B ".txt"), TEXT("Two", "2")) && holds(S("0000000c.txt"), CUT));

    assert(reload(&lib).can_restore && lib.count == 1);
    result = store_restore(&lib);
    assert(result.ok && !result.can_restore && lib.count == 3);
    assert(!strcmp(lib.items[0]->file, A) && !strcmp(lib.items[1]->file, B) && !strcmp(lib.items[2]->name, "Mine"));
    assert(holds(F(A ".txt"), OLD) && !has(F("0000000c.txt")) && holds(S("0000000c.txt"), CUT));

    // what is on flash is never changed, in the library or not
    put_file(S(A ".txt"), NEW);
    drop(&lib);
    assert(store_restore(&lib).ok && holds(F(A ".txt"), OLD));
    drop(&lib);

    // 30 backups: the listing takes two pages, and restore stops at 16, lowest order first
    fresh();
    for (int i = 0; i < 30; i++) {
        char path[64], text[256];
        snprintf(path, sizeof path, S("%08x.txt"), i);
        snprintf(text, sizeof text, "remote-dot 1\nkind tv\nname R\norder %d\nsends 1\nend\n", 29 - i);
        put_file(path, text);
    }
    assert(store_restore(&lib).ok && lib.count == 16);
    for (int i = 0; i < 16; i++) assert(lib.items[i]->order == (uint32_t)i);
    assert(reload(&lib).can_restore && lib.count == 16);
    assert(store_restore(&lib).ok && lib.count == 16 && !has(F("00000000.txt")));
    drop(&lib);
}

static void test_store_many(void)
{
    static Library lib;
    fresh();
    for (int i = 0; i < 30; i++) {
        char path[64], text[256];
        snprintf(path, sizeof path, F("%08x.txt"), i);
        snprintf(text, sizeof text, "remote-dot 1\nkind tv\nname R\norder %d\nsends 1\nend\n", i < 10 ? 100 : i);
        put_file(path, text);
    }
    assert(reload(&lib).ok && lib.count == 16);
    // orders 10..25, then nothing of order 100
    for (int i = 0; i < 16; i++) assert(lib.items[i]->order == (uint32_t)(10 + i));
    for (int i = 0; i < 30; i++) {
        char path[64];
        snprintf(path, sizeof path, F("%08x.txt"), i);
        assert(has(path));
    }
    // 30 damaged files are all seen
    for (int i = 0; i < 30; i++) {
        char path[64];
        snprintf(path, sizeof path, F("%08x.txt"), i);
        put_file(path, CUT);
    }
    fake_card(false);   // or the card's copies would stand in
    assert(reload(&lib).damaged == 30 && !lib.count);
}

typedef enum { SAVE, SYNC, LOAD, DELETE, RESTORE, OPS } Op;

// The state each operation starts from: the one remote, somewhere.
static void prepare(Op op)
{
    fresh();
    put_file(F(A ".txt"), OLD);
    put_file(S(A ".txt"), OLD);
    if (op == SYNC) put_file(F(A ".txt"), NEW);
    if (op == LOAD) {
        wipe_flash(A);
        put_file(F(A ".tmp"), NEW);
    }
    if (op == DELETE) put_file(F(A ".tmp"), NEW);
    if (op == RESTORE) wipe_flash(A);
}

static StoreResult run(Op op, Library *lib)
{
    static Remote kept;
    static Library mine;
    drop(&mine);
    switch (op) {
    case SAVE: return store_save(sample(A, "New", 1));
    case SYNC:
        kept = *sample(A, "New", 1);
        return store_sync(&(Library){1, {&kept}});
    case LOAD: return reload(lib);
    case DELETE: return store_delete(sample(A, "Old", 1));
    default: return store_restore(&mine);
    }
}

// What a clean start finds after op was interrupted.
static void check_flash(Op op, StoreResult result)
{
    static Library lib;
    StoreResult clean = reload(&lib);
    assert(clean.ok && !clean.damaged);
    if (op == DELETE && result.ok) assert(!lib.count);
    else if (op == DELETE && !lib.count) assert(true);
    else if (op == RESTORE && !lib.count) assert((!result.ok || result.backup_failed) && clean.can_restore);
    else old_or_new(&lib);
    if (op == SAVE && result.ok) assert(!strcmp(lib.items[0]->name, "New"));
    drop(&lib);
}

// The card alone still brings the remote back.
static void check_card(Op op, StoreResult result)
{
    static Library lib;
    if (op == DELETE && result.ok) return;   // a delete that left flash in place keeps the backup
    wipe_flash(A);
    drop(&lib);
    assert(store_restore(&lib).ok);
    old_or_new(&lib);
    drop(&lib);
}

static void test_store_failures(void)
{
    static Library lib;
    for (int op = 0; op < OPS; op++) {
        for (int forever = 0; forever < 2; forever++) {
            for (int n = 1;; n++) {
                StoreResult result = {0};
                bool reached = false;
                for (int side = 0; side < 2; side++) {
                    drop(&lib);
                    prepare((Op)op);
                    fake_fail(n, forever);
                    result = run((Op)op, &lib);
                    reached = fake_calls() >= n;
                    fake_fail(0, false);
                    if (side) check_card((Op)op, result);
                    else check_flash((Op)op, result);
                }
                if (!reached) {
                    assert(result.ok && !result.backup_failed && n > 3);
                    break;
                }
                assert(n < 100);
            }
        }
    }

    // a failed save, then another that loses power: still one good copy on each side
    for (int n = 1; n < 25; n++) {
        for (int m = 1; m < 25; m++) {
            for (int side = 0; side < 2; side++) {
                prepare(SAVE);
                fake_fail(n, false);
                run(SAVE, &lib);
                fake_fail(m, true);
                run(SAVE, &lib);
                fake_fail(0, false);
                if (side) check_card(SAVE, (StoreResult){0});
                else check_flash(SAVE, (StoreResult){0});
            }
        }
    }

    // a first save that fails leaves nothing, or the whole remote
    for (int forever = 0; forever < 2; forever++) {
        for (int n = 1; n < 25; n++) {
            fresh();
            fake_fail(n, forever);
            StoreResult result = store_save(sample(A, "New", 1));
            fake_fail(0, false);
            StoreResult clean = reload(&lib);
            assert(clean.ok && !clean.damaged);
            if (result.ok || lib.count) old_or_new(&lib);
        }
    }

    // a failed copy with the card in is reported
    fresh();
    bool reported = false;
    for (int n = 1; n < 25; n++) {
        fake_fail(n, true);
        StoreResult result = store_save(sample(A, "New", 1));
        fake_fail(0, false);
        if (result.ok && result.backup_failed) reported = true;
    }
    assert(reported);
    drop(&lib);
}

// A job that writes to the card waits for it to come back once the link has been asked for.
static void test_card_away(void)
{
    CardAway c = {0};
    assert(!card_to_wait(&c, false, 15000, 100));   // nothing was asked
    card_asked(&c, true, 1000);
    card_asked(&c, false, 1100);   // asked again while it is away: still waited for
    assert(card_to_wait(&c, false, 15000, 1200) && card_to_wait(&c, false, 15000, 15999));
    assert(!card_to_wait(&c, true, 15000, 3000) && !card_to_wait(&c, false, 15000, 3100));
    card_asked(&c, true, 20000);
    assert(!card_to_wait(&c, false, 15000, 35000));   // not for ever
    card_asked(&c, false, 40000);   // there was none
    assert(!card_to_wait(&c, false, 15000, 40100));
}

// The link: asked for once, then waited for.
static uint32_t link_now, link_up_at;
static int link_asked;
static bool link_given_up;
static bool fake_ready(void) { return link_now >= link_up_at; }
static void fake_ask(void) { link_asked++; }
static bool fake_stop(void) { return link_given_up; }
static uint32_t fake_now(void) { return link_now; }
static void fake_pause(uint32_t ms) { link_now += ms; }
static const Link LINK = {fake_ready, fake_ask, fake_stop, fake_now, fake_pause};

static bool card_there(void) { return link_now >= link_up_at; }

static void test_card_wait(void)
{
    CardAway c = {0};
    link_now = 100, link_up_at = 0;
    card_wait(&c, card_there, &LINK, 15000, 100);   // nothing was asked: no waiting
    assert(link_now == 100);
    card_asked(&c, true, link_now);
    link_up_at = 3000;
    card_wait(&c, card_there, &LINK, 15000, 100);
    assert(link_now == 3000);
    card_asked(&c, true, link_now);
    link_up_at = UINT32_MAX;
    card_wait(&c, card_there, &LINK, 15000, 100);
    assert(link_now == 18000);
}

static void test_link_wait(void)
{
    // there already: nothing is asked
    link_now = 100, link_up_at = 0, link_asked = 0, link_given_up = false;
    assert(link_wait(&LINK, 15000, 100) && !link_asked && link_now == 100);
    // one request, however long it takes to come
    link_up_at = 3000;
    assert(link_wait(&LINK, 15000, 100) && link_asked == 1 && link_now == 3000);
    // one that does not come is given up after the limit, and asked for again the next time
    link_now = 100, link_up_at = UINT32_MAX, link_asked = 0;
    assert(!link_wait(&LINK, 15000, 100) && link_asked == 1 && link_now == 15100);
    assert(!link_wait(&LINK, 15000, 100) && link_asked == 2);
    // nobody waits any more
    link_given_up = true;
    link_now = 100;
    assert(!link_wait(&LINK, 15000, 100) && link_now == 100);
}

// What a file could not hold is refused when it is set, and never written.
static void test_refused(void)
{
    static char text[4096];
    Signal s = nec(1);
    made = (Remote){.kind = TV, .name = "TV", .sends = 1};
    static const char *const bad[] = {"", "x:", "swing", "nope", "x:a\nb", "x:abcdefghijklmnopqrstuvwxy"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) assert(!remote_set(&made, bad[i], &s, 1));
    Signal empty = {0};
    assert(!remote_set(&made, "power", &empty, 1) && !made.count);
    assert(remote_set(&made, "power", &s, 1) && remote_format(&made, text, sizeof text));
    got = made;
    made.sends = 2;
    assert(!remote_format(&made, text, sizeof text));
    made = got;
    made.name[0] = 0;
    assert(!remote_format(&made, text, sizeof text));
    made = got;
    strcpy(made.name, "a\nkind fan");
    assert(!remote_format(&made, text, sizeof text));
    made = got;
    strcpy(made.buttons[0].id, "x:a\nb");
    assert(!remote_format(&made, text, sizeof text));
    made = got;
    made.buttons[0].sends = 2;
    assert(!remote_format(&made, text, sizeof text));
    made = got;
    made.buttons[0].count = 0;
    assert(!remote_format(&made, text, sizeof text));
}

static void test_store_leftovers(void)
{
    static Library lib;
    // a good .tmp beside a damaged .txt is used, with no card at all
    fresh();
    put_file(F(A ".txt"), CUT);
    put_file(F(A ".tmp"), NEW);
    StoreResult result = reload(&lib);
    assert(result.ok && !result.damaged && lib.count == 1 && !strcmp(lib.items[0]->name, "New"));
    assert(holds(F(A ".txt"), NEW) && !has(F(A ".tmp")));
    // and on the card
    drop(&lib);
    fresh();
    put_file(S(A ".txt"), CUT);
    put_file(S(A ".tmp"), NEW);
    assert(store_restore(&lib).ok && lib.count == 1 && !strcmp(lib.items[0]->name, "New"));
    assert(holds(S(A ".txt"), NEW) && !has(S(A ".tmp")));
    // a .txt that only cannot be read is left alone
    drop(&lib);
    fresh();
    put_file(F(A ".txt"), OLD);
    put_file(F(A ".tmp"), NEW);
    fake_unreadable(F(A ".txt"));
    reload(&lib);
    fake_unreadable(NULL);
    assert(holds(F(A ".txt"), OLD));

    // what stopped a restore is told apart: no card, and a card that cannot be listed
    drop(&lib);
    fresh();
    put_file(S(A ".txt"), OLD);
    fake_card(false);
    result = store_restore(&lib);
    assert(!result.ok && result.no_card && !result.backup_failed);
    fake_card(true);
    fake_fail(3, false);   // the listing
    result = store_restore(&lib);
    fake_fail(0, false);
    assert(!result.ok && !result.no_card && result.backup_failed && !lib.count);
    // and storage of its own that does not take it: some one failed call shows as that
    bool told = false;
    for (int n = 4; n < 30; n++) {
        drop(&lib);
        fresh();
        put_file(S(A ".txt"), OLD);
        fake_fail(n, false);
        result = store_restore(&lib);
        fake_fail(0, false);
        assert(!result.no_card);
        told |= !result.ok && !result.backup_failed;
    }
    assert(told);

    // a restored remote does not repeat a name or a place on Home
    drop(&lib);
    fresh();
    put_file(F(B ".txt"), TEXT("Old", "1"));
    put_file(S(A ".txt"), TEXT("old", "1"));
    put_file(S("0000000c.txt"), TEXT("Old 2", "1"));
    assert(reload(&lib).ok && lib.count == 1);
    assert(store_restore(&lib).ok && lib.count == 3);
    assert(!strcmp(lib.items[0]->name, "Old") && lib.items[0]->order == 1);
    assert(!strcmp(lib.items[1]->name, "old 2") && lib.items[1]->order == 2);
    assert(!strcmp(lib.items[2]->name, "Old 2 2") && lib.items[2]->order == 3);
    assert(holds(F(A ".txt"), TEXT("old 2", "2")) && holds(S(A ".txt"), TEXT("old 2", "2")));
    assert(reload(&lib).ok && lib.count == 3 && !strcmp(lib.items[2]->name, "Old 2 2"));
    // a long name gives way to the number
    drop(&lib);
    fresh();
    put_file(F(B ".txt"), TEXT("abcdefghijklmnopqrstuvwx", "1"));
    put_file(S(A ".txt"), TEXT("abcdefghijklmnopqrstuvwx", "2"));
    assert(reload(&lib).ok && store_restore(&lib).ok && lib.count == 2);
    assert(!strcmp(lib.items[1]->name, "abcdefghijklmnopqrstuv 2") && lib.items[1]->order == 2);
    drop(&lib);

    // no name is handed out when none can be told to be free
    fresh();
    char file[9] = "x";
    fake_fail(1, true);
    bool ok = store_new_file(file);
    fake_fail(0, false);
    assert(!ok && !*file);
    assert(store_new_file(file) && strlen(file) == 8);
}

// The whole of a file that file_text has no room for; good until the next call.
static const char *long_text(const char *path, size_t *len)
{
    static char text[16384];
    char real[256];
    fake_real(path, real, sizeof real);
    FILE *f = fopen(real, "rb");
    assert(f);
    *len = fread(text, 1, sizeof text - 1, f);
    text[*len] = 0;
    fclose(f);
    return text;
}

// Over 4 KB: two signals of 512 durations.
static const Remote *big(const char *name)
{
    static Remote r;
    Signal two[2] = {{.n = 511}, {.n = 511}};
    for (int i = 0; i < 511; i++) two[0].us[i] = two[1].us[i] = 560;
    r = *sample(A, name, 1);
    assert(remote_set(&r, "vol_up", two, 2));
    return &r;
}

#define OTHER_FILE "0000000e"

static const Remote *named(const Library *lib, const char *name)
{
    for (int i = 0; i < lib->count; i++)
        if (!strcmp(lib->items[i]->name, name)) return lib->items[i];
    return NULL;
}

// Internal storage that lists a file over 4 KB and cannot read it, or takes nothing more.
static void test_store_faults(void)
{
    static Library lib;
    static char was[16384], newer[16384];
    size_t len;
    // a save that cannot be read back says so, and leaves nothing that would be in the way later
    for (int card = 0; card < 2; card++) {
        drop(&lib);
        fresh();
        fake_card(card);
        assert(store_save(sample(A, "Old", 1)).ok);
        fake_bad_table(true);
        assert(!store_save(big("Grown")).ok);
        Remote added = *big("Added");
        strcpy(added.file, OTHER_FILE);
        assert(!store_save(&added).ok);
        assert(!has(F(A ".tmp")) && !has(F(OTHER_FILE ".tmp")) && !has(F(OTHER_FILE ".txt")));
        StoreResult result = reload(&lib);
        assert(result.ok && !result.damaged && !result.from_card && lib.count == 1 && named(&lib, "Old"));
    }

    // a leftover .tmp that cannot be read, alone and with no card, holds nobody up and is not complained of
    drop(&lib);
    fresh();
    fake_card(false);
    assert(store_save(big("Big")).ok);
    strcpy(was, long_text(F(A ".txt"), &len));
    wipe_flash(A);
    put_file(F(A ".tmp"), was);
    put_file(F(B ".txt"), OLD);
    fake_bad_table(true);
    StoreResult result = reload(&lib);
    assert(result.ok && !result.damaged && lib.count == 1 && named(&lib, "Old"));
    assert(!strcmp(long_text(F(A ".tmp"), &len), was));
    fake_bad_table(false);
    assert(reload(&lib).ok && lib.count == 2 && named(&lib, "Big"));   // it was worth keeping

    // a .txt that cannot be read gives way to a good .tmp before the card's copy
    drop(&lib);
    fresh();
    assert(store_save(big("Card")).ok);
    strcpy(was, long_text(F(A ".txt"), &len));
    put_file(F(A ".tmp"), NEW);
    fake_bad_table(true);
    result = reload(&lib);
    assert(result.ok && !result.damaged && !result.from_card && lib.count == 1 && named(&lib, "New"));
    // and the next save puts that .txt out of the way rather than destroy it
    assert(store_save(sample(A, "Newer", 1)).ok);
    assert(!strcmp(long_text(F(A ".old"), &len), was) && !has(F(A ".tmp")));
    assert(reload(&lib).ok && lib.count == 1 && named(&lib, "Newer"));

    // the card's copy stands in, which is told, as it may be older
    drop(&lib);
    fresh();
    assert(store_save(big("Old")).ok);
    strcpy(was, long_text(F(A ".txt"), &len));
    fake_card(false);
    assert(store_save(big("Newest")).ok);
    strcpy(newer, long_text(F(A ".txt"), &len));
    fake_card(true);
    fake_bad_table(true);
    result = reload(&lib);
    assert(result.ok && result.from_card && !result.damaged && !result.backup_failed && !result.can_restore);
    assert(lib.count == 1 && named(&lib, "Old"));
    result = store_sync(&lib);
    assert(result.ok && !result.backup_failed);
    // a change then keeps the newer file under one other name, which the scan does not see
    assert(store_save(sample(A, "Changed", 1)).ok);
    assert(!strcmp(long_text(F(A ".old"), &len), newer));
    fake_bad_table(false);
    result = reload(&lib);
    assert(result.ok && !result.from_card && lib.count == 1 && named(&lib, "Changed"));
    // one of an earlier time makes way, and a delete takes it too
    assert(store_save(big("Again")).ok);
    strcpy(was, long_text(F(A ".txt"), &len));
    fake_bad_table(true);
    assert(store_save(sample(A, "Last", 1)).ok && !strcmp(long_text(F(A ".old"), &len), was));
    assert(store_delete(sample(A, "Last", 1)).ok);
    assert(!has(F(A ".old")) && !has(F(A ".txt")) && !has(S(A ".txt")));

    // a card that holds only a good .tmp serves too
    drop(&lib);
    fresh();
    assert(store_save(big("Old")).ok);
    put_file(S(A ".tmp"), NEW);
    wipe_card(A);
    fake_bad_table(true);
    result = reload(&lib);
    assert(result.ok && result.from_card && lib.count == 1 && named(&lib, "New"));

    // the card put in after the start: Restore brings back what internal storage cannot read
    drop(&lib);
    fresh();
    assert(store_save(big("Kept")).ok);
    strcpy(was, long_text(F(A ".txt"), &len));
    fake_bad_table(true);
    fake_card(false);
    result = reload(&lib);
    assert(!result.ok && !lib.count);
    fake_card(true);
    result = store_sync(&lib);
    assert(result.can_restore);
    fake_bad_table(false);   // as repaired, or the copy put back could not be read either
    fake_unreadable(F(A ".txt"));
    result = store_restore(&lib);
    fake_unreadable(NULL);
    assert(result.ok && !result.can_restore && lib.count == 1 && named(&lib, "Kept"));
    assert(!strcmp(long_text(F(A ".old"), &len), was));

    // full
    drop(&lib);
    fresh();
    assert(store_save(big("Old")).ok);
    strcpy(was, long_text(F(A ".txt"), &len));
    fake_full(true);
    assert(!store_save(big("New")).ok);
    assert(!strcmp(long_text(F(A ".txt"), &len), was) && !strcmp(long_text(S(A ".txt"), &len), was));
    assert(!has(F(A ".tmp")));
    fake_full(false);

    // a card that does not give a new file back whole keeps the old one
    fake_card_short(true);
    result = store_save(big("New"));
    assert(result.ok && result.backup_failed);
    assert(!strcmp(long_text(S(A ".txt"), &len), was) && !has(S(A ".tmp")));
    fake_card_short(false);

    // out of memory while listing is a failure, never an empty library, and deletes nothing
    drop(&lib);
    fake_oom(true);
    result = reload(&lib);
    assert(!result.ok && !lib.count && !result.damaged);
    assert(!store_restore(&lib).ok && !lib.count);
    fake_oom(false);
    assert(reload(&lib).ok && lib.count == 1 && named(&lib, "New"));

    // without a whole copy on the card a damaged file is still told as that
    drop(&lib);
    fresh();
    put_file(F(A ".txt"), CUT);
    result = reload(&lib);
    assert(result.damaged == 1 && !lib.count);
    drop(&lib);
}

// What moving aside must not cost, and what is left when it is all there is.
static void test_store_aside(void)
{
    static Library lib;
    static char was[16384];
    size_t len;
    // a move that fails never ends in an unreadable .txt being deleted: the save, or the restore, fails
    for (int with_tmp = 0; with_tmp < 2; with_tmp++) {
        drop(&lib);
        fresh();
        assert(store_save(big("Kept")).ok);
        strcpy(was, long_text(F(A ".txt"), &len));
        if (with_tmp) put_file(F(A ".tmp"), NEW);
        fake_bad_table(true);
        fake_no_move(true);
        assert(!store_save(sample(A, "Over", 1)).ok);
        assert(!strcmp(long_text(F(A ".txt"), &len), was));
        assert(!with_tmp == !has(F(A ".tmp")));
        assert(!store_restore(&lib).ok && !lib.count);
        assert(!strcmp(long_text(F(A ".txt"), &len), was));
        fake_no_move(false);
        fake_bad_table(false);
    }
    // a .bak is what a power cut left: with no .old beside it, it is all there is of one put aside before
    drop(&lib);
    fresh();
    assert(store_save(big("Kept")).ok);
    put_file(F(A ".bak"), NEW);
    fake_bad_table(true);
    assert(store_save(sample(A, "Over", 1)).ok && holds(F(A ".bak"), NEW));
    fake_bad_table(false);
    // and it goes with its remote
    assert(store_delete(sample(A, "Over", 1)).ok && !has(F(A ".bak")) && !has(F(A ".old")) && !has(F(A ".txt")));

    // and one put aside before is not lost to a move that then fails
    drop(&lib);
    fresh();
    assert(store_save(big("Kept")).ok);
    put_file(F(A ".old"), NEW);
    fake_bad_table(true);
    fake_no_move(true);
    assert(!store_save(sample(A, "Over", 1)).ok && holds(F(A ".old"), NEW));
    fake_no_move(false);
    fake_bad_table(false);

    // a damaged one, which was read and is no remote, is still replaced
    drop(&lib);
    fresh();
    put_file(F(A ".txt"), CUT);
    fake_card(false);
    fake_no_move(true);
    assert(!store_save(sample(A, "New", 1)).ok);   // nothing can be put in place at all
    fake_no_move(false);
    assert(store_save(sample(A, "New", 1)).ok && holds(F(A ".txt"), NEW));

    // only the .old is left: the card's copy is loaded, and said to be that
    drop(&lib);
    fresh();
    put_file(F(A ".old"), NEW);
    put_file(S(A ".txt"), OLD);
    StoreResult result = reload(&lib);
    assert(result.ok && result.from_card && !result.damaged && lib.count == 1 && named(&lib, "Old"));
    assert(holds(F(A ".old"), NEW));
    // with no card there is nothing to load and nothing to complain of
    fake_card(false);
    result = reload(&lib);
    assert(result.ok && !result.from_card && !result.damaged && !lib.count);
    drop(&lib);

    // of a card's two copies the .txt stands in, as it does when the card is read for itself
    fresh();
    assert(store_save(big("Big")).ok);
    put_file(S(A ".txt"), OLD);
    put_file(S(A ".tmp"), NEW);
    fake_bad_table(true);
    result = reload(&lib);
    assert(result.ok && result.from_card && lib.count == 1 && named(&lib, "Old"));
    drop(&lib);
}

// A cue must not clip, start or stop hard, or jump between samples: all of that is heard as a click.
static void test_chimes(void)
{
    static int16_t out[CHIME_MAX];
    static const uint16_t cues[][CHIME_NOTES + 1] = {
        {784}, {1047}, {988, 784}, {1047, 1568}, {1047, 1319, 1568}, {1047, 1319, 1047, 1568}, {1568, 1568, 1568, 1568}};
    for (size_t c = 0; c < sizeof cues / sizeof cues[0]; c++) {
        size_t n = chime_render(cues[c], out);
        assert(n > 0 && n <= CHIME_MAX);
        int peak = 0;
        for (size_t i = 0; i < n; i++) peak = abs(out[i]) > peak ? abs(out[i]) : peak;
        assert(peak > CHIME_PEAK / 4 && peak <= CHIME_PEAK);
        // soft for the first and last millisecond, not only at the very ends
        for (size_t i = 0; i < CHIME_RATE / 1000; i++)
            assert(abs(out[i]) < CHIME_PEAK / 15 && abs(out[n - 1 - i]) < CHIME_PEAK / 15);
        // no steeper than the highest note at full height
        for (size_t i = 1; i < n; i++) assert(abs(out[i] - out[i - 1]) <= CHIME_PEAK * 22 / 100);
    }
    assert(chime_render((const uint16_t[]){0}, out) == 0);
}

// ---- pairs, and what the Dot's buttons send ----

// A remote of named buttons, one signal each, named by "a|b|c".
static void named_remote(Remote *r, const char *names)
{
    Signal s = nec(1);
    *r = (Remote){.kind = OTHER, .name = "Mix", .sends = 1};
    for (const char *p = names; *p;) {
        char id[LABEL_MAX + 2];
        int n = (int)strcspn(p, "|");
        snprintf(id, sizeof id, "x:%.*s", n, p);
        bool ok = remote_set(r, id, &s, 1);
        assert(ok);
        p += n + (p[n] == '|');
    }
}

static void pairs_are(const char *names, const char *want)
{
    named_remote(&mix, names);
    char got_pairs[256] = "";
    for (int i = 0; i < mix.count; i++) {
        bool up = false;
        int j = button_pair(&mix, i, &up);
        char one[12];
        snprintf(one, sizeof one, "%s%d%s", i ? " " : "", j, j < 0 ? "" : up ? "+" : "-");
        strcat(got_pairs, one);
    }
    if (strcmp(got_pairs, want)) printf("pairs of '%s': '%s', not '%s'\n", names, got_pairs, want);
    assert(!strcmp(got_pairs, want));
}

static void test_pairs(void)
{
    pairs_are("Volume up|Volume down", "1+ 0-");
    pairs_are("VOL DOWN|vol Up", "1- 0+");
    pairs_are("Vol +|vol -", "1+ 0-");
    pairs_are("CH+|CH-", "1+ 0-");
    pairs_are("Up volume|Down volume", "1+ 0-");
    pairs_are("Volume up|Netflix|Volume down", "2+ -1 0-");
    // a lone half, a third of the same stem, and the arrows, which have no stem
    pairs_are("Volume up|Power", "-1 -1");
    pairs_are("Vol up|Vol down|Vol  Up 2", "1+ 0- -1");
    pairs_are("Up|Down|+|-", "-1 -1 -1 -1");
    // a word in a word is not a sign, and the two ways of writing do not mix
    pairs_are("Upstairs|Downstairs|Blu-ray|Blu+ray", "-1 -1 -1 -1");
    pairs_are("Vol up|Vol -", "-1 -1");
    // lights
    pairs_are("Brighter|Dimmer", "1+ 0-");
    pairs_are("Desk brighter|Desk dimmer", "1+ 0-");
    // prefixes on both after a clash, and two pairs apart
    pairs_are("Volume up|Volume down|Soundbar Volume down|Soundbar Volume up", "1+ 0- 3- 2+");
    pairs_are("TV Volume up 2|TV Volume down 2|TV Volume up", "1+ 0- -1");
    // a layout's own slots pair as their labels say
    tv = (Remote){.kind = TV, .name = "TV", .sends = 1};
    Signal s = nec(1);
    assert(remote_set(&tv, "vol_up", &s, 1) && remote_set(&tv, "up", &s, 1) && remote_set(&tv, "vol_down", &s, 1) &&
           remote_set(&tv, "down", &s, 1) && remote_set(&tv, "x:Volume down", &s, 1));
    bool up;
    assert(button_pair(&tv, 0, &up) == 2 && up && button_pair(&tv, 1, &up) == -1 && button_pair(&tv, 4, &up) == -1);

    // what they are pairs of
    static const struct { const char *up, *down, *word; Quantity what; } WHAT[] = {
        {"Volume up", "Volume down", "Volume", Q_VOLUME},      {"TV Vol +", "TV Vol -", "TV Vol", Q_VOLUME},
        {"Channel up", "Channel down", "Channel", Q_CHANNEL},  {"CH+", "CH-", "CH", Q_CHANNEL},
        {"Bass up", "Bass down", "Bass", Q_BASS},              {"Speed up", "Speed down", "Speed", Q_SPEED},
        {"Brighter", "Dimmer", "", Q_LIGHT},                   {"Screen up", "Screen down", "Screen", Q_OTHER},
        {"Chime up", "Chime down", "Chime", Q_OTHER}};
    for (size_t i = 0; i < sizeof WHAT / sizeof WHAT[0]; i++) {
        char stem[LABEL_MAX];
        named_remote(&mix, "a");
        snprintf(mix.buttons[0].id, sizeof mix.buttons[0].id, "x:%s", WHAT[i].up);
        assert(pair_stem(WHAT[i].up, stem) == WHAT[i].what && !strcmp(stem, WHAT[i].word));
        assert(pair_stem(WHAT[i].down, stem) == WHAT[i].what);
    }
}

static void test_pair_names(void)
{
    Signal s = nec(1);
    bar = (Remote){.kind = SOUNDBAR, .name = "Living room soundbar", .sends = 1};
    assert(remote_set(&bar, "vol_up", &s, 1) && remote_set(&bar, "vol_down", &s, 1));
    char a[LABEL_MAX], b[LABEL_MAX];
    mix = (Remote){.kind = OTHER, .name = "Mix", .sends = 1};
    copy_pair_names(&mix, &bar, 0, 1, false, a, b);
    assert(!strcmp(a, "Volume up") && !strcmp(b, "Volume down"));
    // one of the two names is taken: both take the remote's, cut alike
    assert(remote_set(&mix, "x:volume down", &s, 1));
    copy_pair_names(&mix, &bar, 0, 1, false, a, b);
    assert(!strcmp(a, "Living room Volume up") && !strcmp(b, "Living room Volume down"));
    // asked for outright, and numbered when that is taken too
    copy_pair_names(&tv, &bar, 1, 0, true, a, b);
    assert(!strcmp(a, "Living room Volume down") && !strcmp(b, "Living room Volume up"));
    assert(remote_set(&mix, "x:Living room Volume up", &s, 1));
    copy_pair_names(&mix, &bar, 0, 1, false, a, b);
    assert(!strcmp(a, "Living roo Volume up 2") && !strcmp(b, "Living roo Volume down 2"));
    // copied one at a time, the second half takes the form of the first
    named_remote(&mix, "Living room Volume up");
    named_as(&mix, &bar, 1, "Living room Volume down");
}

static void keys_are(const Remote *r, const char *want)
{
    static const char *const NAMES[] = {"up", "down", "left", "right", "blue", "red"};
    char chosen[256] = "";
    for (int k = 0; k < K_NONE; k++) {
        if (!*r->keys[k]) continue;
        char one[64];
        snprintf(one, sizeof one, "%s%s=%s", *chosen ? " " : "", NAMES[k], r->keys[k]);
        strcat(chosen, one);
    }
    if (strcmp(chosen, want)) printf("keys: '%s', not '%s'\n", chosen, want);
    assert(!strcmp(chosen, want));
}

static void test_key_choices(void)
{
    Signal s = nec(1);
    tv = (Remote){.kind = TV, .name = "TV", .sends = 1};
    assert(remote_set(&tv, "up", &s, 1) && remote_set(&tv, "vol_up", &s, 1) && remote_set(&tv, "power", &s, 1) &&
           remote_set(&tv, "x:Netflix", &s, 1));
    assert(!strcmp(layout_key(&tv, K_UP), "up"));
    // the choice comes first, on every kind, and clearing it gives the usual back
    assert(remote_key(&tv, K_UP, "x:Netflix") && !strcmp(layout_key(&tv, K_UP), "x:Netflix"));
    assert(remote_key(&tv, K_BACK, "power") && !strcmp(layout_key(&tv, K_BACK), "power"));
    assert(!remote_key(&tv, K_DOWN, "nope") && !remote_key(&tv, K_NONE, "up") && !layout_key(&tv, K_DOWN));
    assert(remote_key(&tv, K_UP, "") && !strcmp(layout_key(&tv, K_UP), "up"));
    assert(remote_key(&tv, K_UP, "x:Netflix"));
    // renamed it stays, deleted it goes
    assert(remote_rename(&tv, "x:Netflix", "x:Films"));
    keys_are(&tv, "up=x:Films red=power");
    assert(!remote_rename(&tv, "x:Netflix", "x:a") && !remote_rename(&tv, "x:Films", "x:"));
    assert(remote_remove(&tv, "power"));
    keys_are(&tv, "up=x:Films");
    assert(remote_move(&tv, "x:Films", 0) && remote_set(&tv, "x:Films", &s, 1));
    keys_are(&tv, "up=x:Films");

    named_remote(&mix, "Netflix|Power");
    assert(remote_key(&mix, K_ACTION, "x:Power") && !strcmp(layout_key(&mix, K_ACTION), "x:Power"));

    // what a new mix starts with: arrows, OK and Back, when ticked
    named_remote(&mix, "Volume up|Volume down|Up|Down|Left|Right|OK|Back|Channel up|Channel down");
    mix_keys(&mix);
    keys_are(&mix, "up=x:Up down=x:Down left=x:Left right=x:Right blue=x:OK red=x:Back");
    // else the first volume pair on Up and Down, the first channel pair on Left and Right
    named_remote(&mix, "Power|CH-|TV Vol up|TV Vol down|CH+|Volume up|Volume down");
    mix_keys(&mix);
    keys_are(&mix, "up=x:TV Vol up down=x:TV Vol down left=x:CH- right=x:CH+");
    named_remote(&mix, "Power|Netflix|Volume up|OK");
    mix_keys(&mix);
    keys_are(&mix, "blue=x:OK");

    // in the file, only when chosen, after the tags
    static char text[4096];
    const char *one = HEAD "tag " TAG4 "\nkey up x:a\nkey red x:b\nbutton x:a\nraw 100 200\nbutton x:b\nraw 100 200\nend\n";
    assert(text_ok(one));
    keys_are(&got, "up=x:a red=x:b");
    assert(remote_format(&got, text, sizeof text) && !strcmp(text, one));
    for (size_t n = 0; n < strlen(one); n++) assert(!parses(one, n));
    // a choice of a button that is not there is dropped, not an error
    assert(text_ok(HEAD "key down x:gone\nkey left x:a\nbutton x:a\nraw 100 200\nend\n"));
    keys_are(&got, "left=x:a");
    static const char *const bad[] = {"key up\n", "key up \n", "key top x:a\n", "key up x:a\nkey up x:a\n",
                                      "key up x:abcdefghijklmnopqrstuvwxy\n", "key up x:a\tb\n"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        snprintf(text, sizeof text, "%s%sbutton x:a\nraw 100 200\nend\n", HEAD, bad[i]);
        assert(!text_ok(text));
    }
    assert(!text_ok(HEAD "button x:a\nraw 100 200\nkey up x:a\nend\n"));
}

// A name cut to fit keeps the word or the character that makes it half of a pair.
static void test_long_pair_names(void)
{
    Signal s = nec(1);
    static const struct { const char *up, *down; } NAMES[] = {
        {"Bedroom speaker volume +", "Bedroom speaker volume -"}, {"Living room Channel up", "Living room Channel down"},
        {"Kitchen speaker vol up", "Kitchen speaker vol down"}, {"Downstairs hall vol+", "Downstairs hall vol-"},
        {"Up in the attic volume", "Down in the attic volume"}, {"Reading lamp brighter", "Reading lamp dimmer"}};
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        bar = (Remote){.kind = OTHER, .name = "Living room soundbar", .sends = 1};
        char id[LABEL_MAX + 2];
        snprintf(id, sizeof id, "x:%s", NAMES[i].up);
        bool ok = remote_set(&bar, id, &s, 1);
        snprintf(id, sizeof id, "x:%s", NAMES[i].down);
        ok = ok && remote_set(&bar, id, &s, 1);
        assert(ok);
        mix = (Remote){.kind = OTHER, .name = "Mix", .sends = 1};
        for (int copy = 0; copy < 4; copy++) {   // as named, then three clashes
            char name[2][LABEL_MAX];
            copy_pair_names(&mix, &bar, 0, 1, false, name[0], name[1]);
            assert(strcasecmp(name[0], name[1]));
            for (int half = 0; half < 2; half++) {
                snprintf(id, sizeof id, "x:%s", name[half]);
                assert(!remote_button(&mix, id));
                ok = remote_set(&mix, id, &s, 1);
                assert(ok);
            }
            bool up;
            int other = button_pair(&mix, mix.count - 2, &up);
            if (other != mix.count - 1 || !up) printf("copy %d: '%s' and '%s'\n", copy, name[0], name[1]);
            assert(other == mix.count - 1 && up);
        }
        // one at a time: the halves still find each other
        mix = (Remote){.kind = OTHER, .name = "Mix", .sends = 1};
        for (int copy = 0; copy < 3; copy++)
            for (int half = 0; half < 2; half++) {
                char name[LABEL_MAX];
                copy_name(&mix, &bar, half, name);
                snprintf(id, sizeof id, "x:%s", name);
                assert(!remote_button(&mix, id));
                ok = remote_set(&mix, id, &s, 1);
                assert(ok);
                bool up;
                if (!half) continue;
                int other = button_pair(&mix, mix.count - 1, &up);
                if (other != mix.count - 2 || up) printf("single %d: '%s' after '%s'\n", copy, name, mix.buttons[mix.count - 2].id);
                assert(other == mix.count - 2 && !up);
            }
    }
}

// A cut never makes a sign word of a longer one, and a whole one in a remote's name is not put in front: the
// halves still pair after three clashes.
static void test_cut_names_pair(void)
{
    Signal s = nec(1);
    static const char *const REMOTES[] = {"Upstairs TV", "Downstairs", "Upper room", "Up TV", "TV +", "Brighterness",
                                          "X Upside", "Ab+c-d"};
    static const char *const STEMS[] = {"Bedroom speaker vol", "Downy Upx speaker vol", "Kitchen Upper Dimmers",
                                        "Aaaaaaaaaaaaaaaaaaaaaaaa"};
    static const char *const SIGNED[][2] = {{" +", " -"}, {"+", "-"}, {" up", " down"}, {" brighter", " dimmer"}};
    for (size_t f = 0; f < sizeof REMOTES / sizeof REMOTES[0]; f++)
        for (size_t m = 0; m < sizeof STEMS / sizeof STEMS[0]; m++)
            for (size_t w = 0; w < sizeof SIGNED / sizeof SIGNED[0]; w++)
                for (int length = 1; length <= 24; length++) {
                    char id[2][LABEL_MAX + 2];
                    int stem = length - (int)strlen(SIGNED[w][1]);
                    if (stem < 1 || stem > (int)strlen(STEMS[m])) continue;
                    bar = (Remote){.kind = OTHER, .sends = 1};
                    snprintf(bar.name, sizeof bar.name, "%s", REMOTES[f]);
                    bool ok = true, up;
                    for (int half = 0; half < 2; half++) {
                        snprintf(id[half], sizeof id[half], "x:%.*s%s", stem, STEMS[m], SIGNED[w][half]);
                        ok = ok && remote_set(&bar, id[half], &s, 1);
                    }
                    assert(ok);
                    if (button_pair(&bar, 0, &up) != 1) continue;
                    for (int single = 0; single < 2; single++) {
                        mix = (Remote){.kind = OTHER, .name = "Mix", .sends = 1};
                        for (int copy = 0; copy < 4; copy++) {
                            char name[2][LABEL_MAX], made_id[LABEL_MAX + 2];
                            if (!single) copy_pair_names(&mix, &bar, 0, 1, false, name[0], name[1]);
                            for (int half = 0; half < 2; half++) {
                                if (single) copy_name(&mix, &bar, half, name[half]);
                                snprintf(made_id, sizeof made_id, "x:%s", name[half]);
                                ok = !remote_button(&mix, made_id) && remote_set(&mix, made_id, &s, 1);
                                assert(ok);
                            }
                            int other = button_pair(&mix, mix.count - 2, &up);
                            if (other != mix.count - 1)
                                printf("'%s', %s copy %d: '%s' and '%s'\n", bar.name, single ? "single" : "pair", copy,
                                       name[0], name[1]);
                            assert(other == mix.count - 1);
                        }
                    }
                }
}

// The grid as text: a row a line, "." for an empty cell, a pair's halves marked + and -.
static void grid_is(const char *names, const char *want)
{
    named_remote(&mix, names);
    GridCell cell[BUTTONS_MAX + 1];
    int n = grid_cells(&mix, cell), rows = 0;
    static char drawn[2048];
    for (int i = 0; i < n; i++) {
        if (i) assert(cell[i].row * 2 + cell[i].col > cell[i - 1].row * 2 + cell[i - 1].col);   // in reading order
        if (cell[i].row + 1 > rows) rows = cell[i].row + 1;
    }
    *drawn = 0;
    for (int row = 0; row < rows; row++)
        for (int col = 0; col < 2; col++) {
            const char *name = ".";
            char one[64], mark[2] = "";
            for (int i = 0; i < n; i++) {
                if (cell[i].row != row || cell[i].col != col) continue;
                name = cell[i].at < 0 ? "add" : mix.buttons[cell[i].at].id + 2;
                bool up;
                if (cell[i].at >= 0 && button_pair(&mix, cell[i].at, &up) >= 0) strcpy(mark, up ? "+" : "-");
            }
            snprintf(one, sizeof one, "%s%s%s", name, mark, col ? "\n" : " ");
            strcat(drawn, one);
        }
    if (strcmp(drawn, want)) printf("grid of '%s':\n%s", names, drawn);
    assert(!strcmp(drawn, want));
}

static void test_grid_cells(void)
{
    grid_is("A|B|C", "A B\nC add\n");
    // a pair is one above the other, + on top, and the others fill the gaps in order
    grid_is("V down|V up|A|B", "V up+ A\nV down- B\nadd .\n");
    grid_is("A|V up|B|V down|C", "A V up+\nB V down-\nC add\n");
    grid_is("V up|V down|C up|C down", "V up+ C up+\nV down- C down-\nadd .\n");
    grid_is("A|V up|V down", "A V up+\nadd V down-\n");

    // every mix of up to three pairs and five others, in every order of kinds: all there once, pairs whole
    for (int pairs = 0; pairs <= 3; pairs++)
        for (int others = 0; others <= 5; others++)
            for (unsigned order = 0; order < 1u << (pairs + others); order++) {
                char names[256] = "";
                int p = 0, o = 0;
                for (int i = 0; i < pairs + others; i++) {
                    bool pair = order >> i & 1;
                    if (pair ? p == pairs : o == others) goto next;
                    char one[48];
                    if (pair) snprintf(one, sizeof one, "%sP%d up|P%d down", i ? "|" : "", p, p), p++;
                    else snprintf(one, sizeof one, "%sN%d", i ? "|" : "", o++);
                    strcat(names, one);
                }
                named_remote(&mix, names);
                GridCell cell[BUTTONS_MAX + 1];
                int n = grid_cells(&mix, cell), seen[BUTTONS_MAX + 1] = {0};
                assert(n == mix.count + 1);
                for (int i = 0; i < n; i++) {
                    assert(cell[i].col >= 0 && cell[i].col < 2 && !seen[cell[i].at + 1]++);
                    for (int j = 0; j < i; j++) assert(cell[j].row != cell[i].row || cell[j].col != cell[i].col);
                    bool up;
                    int other = cell[i].at < 0 ? -1 : button_pair(&mix, cell[i].at, &up);
                    for (int j = 0; other >= 0 && j < n; j++)
                        if (cell[j].at == other)
                            assert(cell[j].col == cell[i].col && cell[j].row == cell[i].row + (up ? 1 : -1));
                }
            next:;
            }

    // an arrow, OK or Back that a key sends is not drawn
    named_remote(&mix, "Up|OK|Back|Netflix|Power");
    assert(remote_key(&mix, K_UP, "x:Up") && remote_key(&mix, K_ACTION, "x:OK") && remote_key(&mix, K_LEFT, "x:Netflix"));
    GridCell cell[BUTTONS_MAX + 1];
    assert(grid_cells(&mix, cell) == 4 && cell[0].at == 2 && cell[1].at == 3 && cell[2].at == 4 && cell[3].at == -1);
}

// Moving carries a pair, and counts it once.
static void test_move_pairs(void)
{
    named_remote(&mix, "A|V down|B|V up|C");
    int unit[BUTTONS_MAX];
    assert(named_units(&mix, unit) == 4 && unit[0] == 0 && unit[1] == 1 && unit[2] == 2 && unit[3] == 4);
    assert(remote_key(&mix, K_UP, "x:V up"));
    assert(remote_move(&mix, "x:V up", 0));
    order_is(&mix, "x:V down x:V up x:A x:B x:C");
    assert(remote_move(&mix, "x:V down", 3));
    order_is(&mix, "x:A x:B x:C x:V down x:V up");
    assert(remote_move(&mix, "x:A", 3));
    order_is(&mix, "x:B x:C x:V down x:V up x:A");
    assert(!remote_move(&mix, "x:A", 4));
    keys_are(&mix, "up=x:V up");
}

int main(void)
{
    test_self_checked();
    test_signals();
    test_learning();
    test_files();
    test_damaged();
    test_copy_files();
    test_copy();
    test_copy_names();
    test_move();
    test_pairs();
    test_pair_names();
    test_long_pair_names();
    test_cut_names_pair();
    test_key_choices();
    test_grid_cells();
    test_move_pairs();
    test_hostile();
    test_tags();
    test_flip_and_tag_files();
    test_tag_scan();
    test_motion();
    test_rest();
    test_motion_pause();
    test_pace();
    test_saver();
    test_buttons();
    test_slots();
    test_layouts();
    test_on_keys();
    test_displaced();
    test_tv();
    test_arrangement();
    test_keys();
    test_store_basics();
    test_store_recovery();
    test_store_damaged();
    test_store_repair();
    test_store_card();
    test_store_restore();
    test_store_many();
    test_store_failures();
    test_link_wait();
    test_card_away();
    test_card_wait();
    test_refused();
    test_store_leftovers();
    test_store_faults();
    test_store_aside();
    test_chimes();
    puts("logic ok");
    return 0;
}
